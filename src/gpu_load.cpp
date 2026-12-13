#include "gpu_load.h"

#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <map>
#include <utility>
#include <vector>

#include "log.h"

namespace {

constexpr auto kInterval = std::chrono::seconds(2);
// Lines of the rule, % of the busiest 3D engine (M22: ~99% under a GPU-bound game or load; 11-15% for the desktop
// with us on an RTX 5070 Ti).
constexpr double kBusyTotal = 95, kCalmTotal = 85;
constexpr int kBusySamples = 2;

std::mutex g_tableMutex;
std::map<ULONGLONG, bool> g_busy;  // adapter LUID -> busy

ULONGLONG Key(const LUID& l) {
    return (static_cast<ULONGLONG>(static_cast<DWORD>(l.HighPart)) << 32) | l.LowPart;
}

double Ms(LARGE_INTEGER a, LARGE_INTEGER b) {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    return 1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(freq.QuadPart);
}

struct Sample {  // one adapter
    std::map<std::pair<unsigned, unsigned>, double> engines;  // (phys, eng) -> use of all processes
    double own = 0;                                           // ours (for the log)
};

struct State {
    bool busy = false;
    int run = 0;  // samples in a row past the line that changes the state
};

}  // namespace

bool GpuLoad::Busy(const LUID& adapter) {
    std::lock_guard lock(g_tableMutex);
    const auto it = g_busy.find(Key(adapter));
    return it != g_busy.end() && it->second;
}

void GpuLoad::Start() {
    if (thread_.joinable()) return;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void GpuLoad::Stop() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
    std::lock_guard lock(g_tableMutex);
    g_busy.clear();
}

void GpuLoad::Run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    PDH_STATUS st = PdhOpenQueryW(nullptr, 0, &query);
    // English path: counter names are localized on non-English Windows. The wildcard is expanded again at every
    // collect, so processes started later show up.
    if (st == ERROR_SUCCESS)
        st = PdhAddEnglishCounterW(query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &counter);
    if (st == ERROR_SUCCESS) st = PdhCollectQueryData(query);  // primes the rate counter
    if (st != ERROR_SUCCESS) {
        Log("[gpu] no GPU engine counters (0x%08lx): busy detection off", static_cast<unsigned long>(st));
        if (query) PdhCloseQuery(query);
        return;
    }
    Log("[gpu] watching 3D engine use every %lld s", static_cast<long long>(kInterval.count()));

    const DWORD self = GetCurrentProcessId();
    std::map<ULONGLONG, State> states;
    std::vector<unsigned char> buffer;
    int sampleCount = 0;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            if (wake_.wait_for(lock, kInterval, [this] { return stop_; })) break;
        }
        ++sampleCount;
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        st = PdhCollectQueryData(query);
        DWORD size = 0, count = 0;
        if (st == ERROR_SUCCESS) {
            st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
            if (st == PDH_MORE_DATA) {
                buffer.resize(size);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
                st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items);
            }
        }
        if (st != ERROR_SUCCESS) {
            Log("[gpu] sample failed: 0x%08lx", static_cast<unsigned long>(st));
            continue;
        }

        // Instances are per process: pid_<pid>_luid_0x<hi>_0x<lo>_phys_<n>_eng_<n>_engtype_3D
        std::map<ULONGLONG, Sample> samples;
        const auto* items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        for (DWORD i = 0; i < count; ++i) {
            const PDH_FMT_COUNTERVALUE& v = items[i].FmtValue;
            if (v.CStatus != PDH_CSTATUS_VALID_DATA && v.CStatus != PDH_CSTATUS_NEW_DATA) continue;
            unsigned long pid = 0, hi = 0, lo = 0;
            unsigned phys = 0, eng = 0;
            if (swscanf_s(items[i].szName, L"pid_%lu_luid_0x%lx_0x%lx_phys_%u_eng_%u", &pid, &hi, &lo, &phys, &eng) != 5)
                continue;
            Sample& s = samples[(static_cast<ULONGLONG>(hi) << 32) | lo];
            s.engines[{phys, eng}] += std::max(v.doubleValue, 0.0);
            if (pid == self) s.own += std::max(v.doubleValue, 0.0);
        }
        QueryPerformanceCounter(&t1);

        // Adapters gone from the sample (no 3D instance) count as calm.
        for (auto& [luid, state] : states) samples.try_emplace(luid);
        const int calmSamples = calmSamples_;
        for (auto& [luid, s] : samples) {
            double total = 0;
            for (const auto& [id, use] : s.engines) total = std::max(total, use);
            total = std::min(total, 100.0);
            State& state = states[luid];
            const bool past = state.busy ? total < kCalmTotal : total >= kBusyTotal;
            state.run = past ? state.run + 1 : 0;
            if (state.run >= (state.busy ? calmSamples : kBusySamples)) {
                state.busy = !state.busy;
                state.run = 0;
                std::lock_guard lock(g_tableMutex);
                g_busy[luid] = state.busy;
            }
            if (LogEnabled() && !s.engines.empty())
                Log("[gpu] t=%d s, luid %08lx_%08lx: 3D %5.1f%% (own %.1f%%; %lu instances, %.2f ms): %s%s",
                    sampleCount * static_cast<int>(kInterval.count()), static_cast<unsigned long>(luid >> 32),
                    static_cast<unsigned long>(luid & 0xffffffff), total, s.own, count, Ms(t0, t1),
                    state.busy ? "busy" : "calm", state.run ? " (changing)" : "");
        }
    }
    PdhCloseQuery(query);
}
