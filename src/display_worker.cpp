#include "display_worker.h"

#include <dwmapi.h>
#include <psapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "gpu_load.h"
#include "log.h"

BenchMode g_benchMode = BenchMode::Normal;
int g_benchFps = 0;

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;

// A render may start this much before it is due, rather than wait for a moment.
constexpr auto kEarly = std::chrono::milliseconds(1);

// Our own wallpaper shows up in the capture too; only changes inside a window matter.
bool DirtyTouchesWindow(const std::vector<RECT>& dirty, const WindowTracker::Slots& slots) {
    RECT part;
    for (const RECT& d : dirty)
        for (const WindowSlot& s : slots)
            if (s.hwnd && IntersectRect(&part, &d, &s.rect)) return true;
    return false;
}

// Snap Layouts: Explorer shows its UI in XAML island windows. Their acrylic and the zone previews blur what lies
// behind, our glow included. Every window drag shows a small hint at the top in one of them (topmost); only when the
// cursor reaches the top edge and the bar opens does that window lose WS_EX_TOPMOST. Snap Assist after a snap (window
// thumbnails in the space left) is also a visible, non-topmost one. Hidden or cloaked ones are always there.
bool SnapLayoutsOpen() {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"XamlExplorerHostIslandWindow", nullptr));) {
        DWORD cloaked = 0;
        if (IsWindowVisible(h) && !(GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) &&
            !(SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked))
            return true;
    }
    return false;
}

}  // namespace

DisplayWorker::DisplayWorker(int index, HMONITOR monitor, const Config& config, bool suspended)
    : index_(index), monitor_(monitor), suspended_(suspended), newConfig_(config) {
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    thread_ = std::thread(&DisplayWorker::Run, this);
}

DisplayWorker::~DisplayWorker() {
    stop_ = true;
    SetEvent(wake_);
    if (thread_.joinable()) thread_.join();
    CloseHandle(wake_);
    if (timer_) CloseHandle(timer_);
}

void DisplayWorker::SetConfig(const Config& config) {
    {
        std::lock_guard lock(configMutex_);
        newConfig_ = config;
    }
    ++configVersion_;
    SetEvent(wake_);
}

void DisplayWorker::SetSuspended(bool suspended) {
    suspended_ = suspended;
    SetEvent(wake_);
}

void DisplayWorker::RequestRebuild() {
    rebuild_ = true;
    SetEvent(wake_);
}

void DisplayWorker::Wait(DWORD ms) {
    // Also wakes for messages: the wallpaper window belongs to this thread.
    MsgWaitForMultipleObjects(1, &wake_, FALSE, ms, QS_ALLINPUT);
}

void DisplayWorker::WaitPrecise(double ms) {
    if (ms <= 0) return;
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(ms * 10000);  // relative, 100 ns units
    if (!timer_ || !SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) return Wait(static_cast<DWORD>(ms) + 1);
    const HANDLE handles[] = {wake_, timer_};
    MsgWaitForMultipleObjects(2, handles, FALSE, INFINITE, QS_ALLINPUT);
}

bool DisplayWorker::Build() {
    if (!capture_.Init(monitor_)) {
        Log("[%d] build: no D3D11 device / output for this monitor", index_);
        capture_ = DesktopCapture{};
        return false;
    }
    output_ = capture_.OutputRect();
    if (!host_.Attach(output_)) {
        Log("[%d] build: could not attach to the desktop wallpaper layer", index_);
        capture_ = DesktopCapture{};
        return false;
    }
    if (!renderer_.Init(capture_.Device(), capture_.Context(), host_.Window(), output_, capture_.Display().hdr)) {
        Log("[%d] build: renderer init failed", index_);
        Teardown();
        return false;
    }
    renderer_.EnableProfiling(LogEnabled());
    host_.Show(true);

    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor_, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    dpiScale_ = dpiX / 96.0f;
    tracker_ = WindowTracker{};  // new content textures: every slot starts fresh
    ApplyConfig();
    desktopHidden_ = false;
    forceUpload_ = true;
    Log("[%d] built: %s, output %ld,%ld %ldx%ld, dpi scale %.2f, adapter luid %08lx_%08lx", index_, host_.Mode(),
        output_.left, output_.top, output_.right - output_.left, output_.bottom - output_.top, dpiScale_,
        static_cast<unsigned long>(capture_.AdapterLuid().HighPart), capture_.AdapterLuid().LowPart);
    const DesktopCapture::DisplayInfo& di = capture_.Display();
    glow_.sdrWhiteNits = di.sdrWhiteNits;
    Log("[%d] display: %.2f Hz, HDR %s, %u bits per color, peak %.0f nits, SDR content white %.0f nits", index_,
        di.refreshHz, di.hdr ? "on" : "off", di.bitsPerColor, di.maxNits, di.sdrWhiteNits);
    return true;
}

void DisplayWorker::Teardown() {
    renderer_.Shutdown();
    renderer_ = Renderer{};
    host_.Detach();
    capture_ = DesktopCapture{};
    built_ = false;
}

void DisplayWorker::ApplyConfig() {
    glow_.radius = config_.radius * dpiScale_;
    glow_.inset = config_.inset * dpiScale_;
    glow_.intensity = config_.intensity;
    glow_.saturation = config_.saturation;
    glow_.compression = config_.compression;
    tracker_.SetExclude(config_.exclude);
    restyle_ = true;
    forceUpload_ = true;  // excluded apps may have changed; content is only uploaded from new frames
}

void DisplayWorker::Run() {
    const auto start = Clock::now();
    auto lastRender = start - std::chrono::seconds(1);
    auto nextRender = start;   // when the next render is due, if one is needed
    auto settleUntil = start;
    auto lastStats = start;
    auto nextBuild = start;
    auto lastDisplayCheck = start;
    bool haveFrame = false;    // the renderer holds a desktop frame
    bool pending = false;      // the glow is out of date
    bool probeWanted = false;  // window content may have changed; ask the GPU
    bool resampleAfterMove = false;  // a window moved: upload the first frame after it has settled
    auto lastMove = start;
    auto lastPeek = start;     // LivePreview window or Snap Layouts last seen
    constexpr auto kPeekHold = std::chrono::milliseconds(500);  // measured gaps between thumbnails: 0.3-0.4 s
    unsigned content = 0, uploads = 0, probes = 0, probeHits = 0, renders = 0;
    std::vector<RECT> dirty;

    // Not above the refresh rate: the extra presents only fill the present queue, and every frame then shows one
    // refresh later (measured on a 30 Hz monitor: fps 60 lagged twice as far behind a dragged window as fps 30).
    auto renderRate = [&] {
        double fps = g_benchFps > 0 ? g_benchFps : config_.fps;
        if (gpuBusy_ && config_.gpuBusy > 0) fps = std::min<double>(fps, config_.gpuBusy);
        const double hz = capture_.Display().refreshHz;
        return hz > 0 ? std::min(fps, hz) : fps;
    };

    // Render now, then keep rendering for a while so the color smoothing converges. After moves also past the
    // settle time: our own presents keep frames coming, so the resample of the settled window happens.
    auto invalidate = [&](bool moved) {
        pending = true;
        const double ms = 5.0 * config_.smoothingMs + (moved ? glow_.settleMs + 2 * 1000.0 / renderRate() : 0);
        settleUntil = std::max(settleUntil, Clock::now() + std::chrono::duration_cast<Clock::duration>(Ms(ms)));
    };

    while (!stop_) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        auto now = Clock::now();

        if (const unsigned v = configVersion_; v != seenConfigVersion_) {
            {
                std::lock_guard lock(configMutex_);
                config_ = newConfig_;
            }
            seenConfigVersion_ = v;
            ApplyConfig();
        }

        // (Re)build: after Explorer restarts, a lost device, or when the wallpaper window died with Explorer.
        const bool rebuild = rebuild_.exchange(false);
        if (built_ && (rebuild || !IsWindow(host_.Window()))) {
            Log("[%d] rebuilding: %s", index_, rebuild ? "shell or device reset" : "wallpaper window lost");
            Teardown();
            nextBuild = now;
        }
        if (!built_) {
            if (now >= nextBuild) {
                built_ = Build();
                nextBuild = now + std::chrono::seconds(1);
                haveFrame = pending = probeWanted = false;
            }
            if (!built_) {
                Wait(250);
                continue;
            }
        }

        if (suspended_) {
            capture_.ResetDuplication();
            forceUpload_ = true;
            Wait(500);
            continue;
        }

        // Other programs keep the GPU busy (M22): a lower render rate (renderRate) or, with gpu_busy=pause, the glow
        // fades out (every window's presence goes to 0, as if closed), then the capture stops and the worker sleeps.
        // Calm again: no render until a fresh upload, which brings the glow back with a fade in.
        if (const bool busy = config_.gpuBusy != kGpuBusyOff && GpuLoad::Busy(capture_.AdapterLuid());
            busy != gpuBusy_) {
            gpuBusy_ = busy;
            Log("[%d] GPU %s", index_, busy ? "busy" : "calm");
            if (haveFrame) invalidate(false);  // renders at the new rate, or the fade out
        }
        gpuPause_ = gpuBusy_ && config_.gpuBusy == kGpuBusyPause;
        if (gpuPause_ && !haveFrame && !gpuAsleep_) {  // nothing shown to fade out
            gpuAsleep_ = true;
            capture_.ResetDuplication();
        }
        if (gpuAsleep_ && !gpuPause_) {
            gpuAsleep_ = false;
            haveFrame = false;
            forceUpload_ = true;
            Log("[%d] GPU pause over: capture resumes", index_);
        }
        if (gpuAsleep_) {
            Wait(500);
            continue;
        }

        // Window Peek: while it runs, DWM owns a hidden window of class LivePreview (no API reports it). The other
        // windows turn to glass, so their samples would show our own glow and feed it back into itself. All colors
        // are frozen (the glow stays as it was). Peek stays on for a moment after the window goes: it is recreated
        // when the cursor moves to another thumbnail, and DWM is still animating the windows back. The colors thaw
        // only with the first upload after that, so no glass sample reaches the glow. An open Snap Layouts bar and
        // Snap Assist are handled the same way: they blur our glow into the windows under them.
        const bool peekNow = FindWindowW(L"LivePreview", nullptr) != nullptr || SnapLayoutsOpen();
        if (peekNow) lastPeek = now;
        if (const bool peek = peekNow || (peek_ && now - lastPeek < kPeekHold); peek != peek_) {
            peek_ = peek;
            Log("[%d] Window Peek / Snap Layouts %s", index_, peek ? "on" : "off");
            if (peek) {
                glow_.freezeColors = true;
            } else {
                forceUpload_ = true;  // fresh samples, then the colors thaw
                invalidate(false);    // our presents bring the frame for that
            }
        }

        // HDR switched on or off, or the "SDR content brightness" slider moved: no message reports these reliably.
        if (now - lastDisplayCheck >= std::chrono::seconds(1)) {
            lastDisplayCheck = now;
            if (!capture_.RefreshDisplay()) {
                rebuild_ = true;
                continue;
            }
            if (const float nits = capture_.Display().sdrWhiteNits; nits != glow_.sdrWhiteNits) {
                Log("[%d] SDR content white %.0f -> %.0f nits", index_, glow_.sdrWhiteNits, nits);
                glow_.sdrWhiteNits = nits;
                forceUpload_ = true;
                if (haveFrame) invalidate(false);  // our presents bring the frame for that
            }
        }

        // Nothing of this monitor's desktop visible (maximized/fullscreen apps): capture stays off; just watch the windows.
        if (desktopHidden_) {
            tracker_.Update(output_);
            if (!tracker_.DesktopVisible(output_)) {
                Wait(250);
                continue;
            }
            desktopHidden_ = false;
            forceUpload_ = true;
            Log("[%d] desktop visible again: resuming", index_);
        }

        if (restyle_) {  // new settings: re-render the frame we have
            restyle_ = false;
            if (haveFrame) invalidate(false);
        }

        if (!capture_.HasDuplication() && !capture_.Duplicate()) {
            forceUpload_ = true;
            Wait(500);
            continue;
        }

        // Uploads taken while a window moved may be a few px off its rect; take a clean one once it has settled.
        if (resampleAfterMove && now - lastMove >= std::chrono::milliseconds(glow_.settleMs)) {
            resampleAfterMove = false;
            forceUpload_ = true;
        }

        // Rendering: one step per render on the due-time grid. Wait until it is due, take the latest desktop frame (if
        // the desktop changed since the last one), follow the windows and render with both. Idle: sleep until the
        // desktop changes.
        const Ms interval(1000.0 / renderRate());
        const bool rendering = haveFrame && (pending || now < settleUntil);
        if (rendering && now < nextRender - kEarly) {
            WaitPrecise(Ms(nextRender - now).count());
            continue;  // early on messages and wake events; the step runs at the top of the next turn
        }
        const UINT timeout = rendering ? 0 : renderer_.ProbePending() ? 1 : 100;
        const bool captured = capture_.Acquire(timeout, dirty) == DesktopCapture::Result::Content;
        bool moved = false;
        if (captured || rendering) {
            moved = tracker_.Update(output_);
            if (moved) {
                lastMove = Clock::now();
                resampleAfterMove = true;
                if (!tracker_.DesktopVisible(output_)) {
                    desktopHidden_ = true;
                    capture_.ResetDuplication();
                    Log("[%d] desktop covered: pausing capture", index_);
                    continue;
                }
                if (tracker_.NeedsSamples()) forceUpload_ = true;  // new window: don't wait
            }
        }
        if (captured) {
            ++content;
            if (g_benchMode == BenchMode::CaptureOnly) {
                // nothing but the capture
            } else if (moved || forceUpload_) {
                renderer_.UploadFrame(capture_.Frame(), tracker_.Get(), glow_);
                haveFrame = true;
                forceUpload_ = false;
                tracker_.MarkSampled();
                if (!peek_) glow_.freezeColors = false;  // after a Peek: these samples are clean again
                invalidate(moved);
                ++uploads;
            } else if (DirtyTouchesWindow(dirty, tracker_.Get())) {
                // Dirty rects also cover our own wallpaper, so they only say "maybe".
                renderer_.UploadFrame(capture_.Frame(), tracker_.Get(), glow_, &dirty);
                haveFrame = probeWanted = true;
                ++uploads;
            }
        } else if (!capture_.HasDuplication()) {
            forceUpload_ = true;  // lost (mode change, secure desktop); recreated next iteration
        } else if (moved) {
            invalidate(true);
        }
        // Updates that come while a frame is held only show up in a frame after the next composition, so holding it
        // until the next step would leave every other step without one.
        capture_.Release();

        if (const auto changed = renderer_.PollProbe()) {
            ++probes;
            if (*changed) {
                ++probeHits;
                invalidate(false);
            }
        }
        if (probeWanted && !renderer_.ProbePending()) {
            renderer_.Probe();
            probeWanted = false;
        }

        now = Clock::now();
        if (haveFrame && (pending || now < settleUntil) && now >= nextRender - kEarly) {
            // Due times keep their own grid, so wakeups that come late (or just miss a frame) don't lower the rate.
            // Too far behind (idle until now, or a slow GPU): start over.
            nextRender += std::chrono::duration_cast<Clock::duration>(interval);
            if (nextRender < now) nextRender = now + std::chrono::duration_cast<Clock::duration>(interval);
            // Time this render advances colors and fades by. After an idle time one frame's worth, so a change then
            // is still smooth.
            const double sinceLast = Ms(now - lastRender).count();
            const double stepMs = sinceLast > std::max(100.0, 2 * interval.count()) ? interval.count() : sinceLast;
            glow_.emaAlpha =
                config_.smoothingMs > 0 ? static_cast<float>(1.0 - std::exp(-stepMs / config_.smoothingMs)) : 1.0f;
            const float step = config_.fadeMs > 0 ? static_cast<float>(stepMs / config_.fadeMs) : 1.0f;
            bool fading = false;
            for (WindowSlot& s : tracker_.GetMutable()) {
                if (!s.hwnd || (!s.sampled && !s.gone)) continue;  // no colors yet: dark until sampled
                const float target = s.gone || gpuPause_ ? 0.0f : 1.0f;
                s.presence = s.presence < target ? std::min(target, s.presence + step) : std::max(target, s.presence - step);
                fading |= s.presence != target;
            }
            renderer_.Render(tracker_.Get(), glow_);
            HRESULT hr = S_OK;
            if (g_benchMode == BenchMode::NoPresent) {
                renderer_.Flush();
            } else {
                hr = renderer_.Present();
            }
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) rebuild_ = true;
            tracker_.MarkRendered();
            tracker_.ReleaseFaded();
            lastRender = now;
            pending = fading;  // keep rendering until every fade is done
            ++renders;
            if (gpuPause_ && !fading) {
                gpuAsleep_ = true;
                capture_.ResetDuplication();
                Log("[%d] GPU pause: glow faded out, capture stopped", index_);
            }
        }

        if (LogEnabled() && now - lastStats >= std::chrono::seconds(2)) {
            const GpuTimeStats up = renderer_.TakeUploadTimes();
            const GpuTimeStats rd = renderer_.TakeRenderTimes();
            PROCESS_MEMORY_COUNTERS_EX mem{};
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof mem);
            Log("[%d] 2s: content=%u uploads=%u probes=%u hits=%u renders=%u windows=%d | gpu upload %.3f/%.3f "
                "render %.3f/%.3f ms (avg/max) | process mem ws %.1f private %.1f MB",
                index_, content, uploads, probes, probeHits, renders, tracker_.Count(), up.avgMs, up.maxMs, rd.avgMs,
                rd.maxMs, mem.WorkingSetSize / 1048576.0, mem.PrivateUsage / 1048576.0);
            content = uploads = probes = probeHits = renders = 0;
            lastStats = now;
        }
    }
    Teardown();
}
