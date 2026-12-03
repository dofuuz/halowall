#include "window_tracker.h"

#include <dwmapi.h>
#include <algorithm>
#include <cwchar>
#include <utility>

namespace {

struct EnumContext {
    WindowTracker* tracker;
    RECT area;
    std::vector<std::pair<HWND, RECT>> found;
};

bool IsGlowSource(HWND h, const RECT& area, RECT& bounds) {
    if (!IsWindowVisible(h) || IsIconic(h)) return false;

    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
    if (ex & WS_EX_TRANSPARENT) return false;  // click-through overlays
    if (ex & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(h, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) return false;
    }

    DWORD cloaked = 0;  // other virtual desktops, suspended UWP apps, ...
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return false;

    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    for (const wchar_t* skip : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"#32768"})
        if (!wcscmp(cls, skip)) return false;

    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof bounds))) return false;
    if (bounds.right - bounds.left < 64 || bounds.bottom - bounds.top < 64) return false;
    RECT overlap;
    return IntersectRect(&overlap, &bounds, &area) != FALSE;
}

}  // namespace

BOOL CALLBACK WindowTracker::EnumProc(HWND h, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumContext*>(lp);
    RECT bounds;
    if (IsGlowSource(h, ctx->area, bounds) && !ctx->tracker->IsExcluded(h)) ctx->found.emplace_back(h, bounds);
    return ctx->found.size() < AMBI_MAX_WINDOWS;  // EnumWindows is top-down: keep the topmost ones
}

bool WindowTracker::Update(const RECT& area) {
    EnumContext ctx{this, area, {}};
    ctx.found.reserve(AMBI_MAX_WINDOWS);
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));

    bool changed = false;
    for (WindowSlot& s : slots_) {
        if (!s.hwnd || s.gone) continue;
        const bool alive = std::any_of(ctx.found.begin(), ctx.found.end(), [&](auto& f) { return f.first == s.hwnd; });
        if (!alive) {
            s.gone = true;  // fades out where it was
            changed = true;
        }
    }
    for (int z = 0; z < static_cast<int>(ctx.found.size()); ++z) {
        const auto& [hwnd, rect] = ctx.found[z];
        auto it = std::find_if(slots_.begin(), slots_.end(), [&](auto& s) { return s.hwnd == hwnd; });
        if (it != slots_.end() && it->gone) {  // came back (restored) while still fading out: fade back in
            it->gone = false;
            changed = true;
        }
        if (it == slots_.end()) {
            it = std::find_if(slots_.begin(), slots_.end(), [](auto& s) { return !s.hwnd; });
            if (it == slots_.end())  // all taken: reuse the most faded ghost (found.size() <= slot count)
                it = std::min_element(slots_.begin(), slots_.end(), [](auto& a, auto& b) {
                    return (a.gone ? a.presence : 2.0f) < (b.gone ? b.presence : 2.0f);
                });
            *it = {};
            it->hwnd = hwnd;
            it->rect = rect;
            it->z = z;
            it->fresh = true;
            changed = true;
        } else if (!EqualRect(&it->rect, &rect) || it->z != z) {
            if (!EqualRect(&it->rect, &rect)) it->movedAt = GetTickCount64();
            it->rect = rect;
            it->z = z;
            changed = true;
        }
    }
    return changed;
}

void WindowTracker::MarkRendered() {
    for (WindowSlot& s : slots_)
        if (s.sampled) s.fresh = false;
}

void WindowTracker::MarkSampled() {
    for (WindowSlot& s : slots_) s.sampled |= s.hwnd && !s.gone;
}

bool WindowTracker::NeedsSamples() const {
    return std::any_of(slots_.begin(), slots_.end(), [](auto& s) { return s.hwnd && !s.gone && !s.sampled; });
}

int WindowTracker::Count() const {
    return static_cast<int>(std::count_if(slots_.begin(), slots_.end(), [](auto& s) { return s.hwnd && !s.gone; }));
}

void WindowTracker::ReleaseFaded() {
    for (WindowSlot& s : slots_)
        if (s.hwnd && s.gone && s.presence <= 0) s = {};
}

void WindowTracker::SetExclude(const std::vector<std::wstring>& processNames) {
    if (processNames == exclude_) return;
    exclude_ = processNames;
    excludedPids_.clear();
}

bool WindowTracker::IsExcluded(HWND h) {
    if (exclude_.empty()) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (auto it = excludedPids_.find(pid); it != excludedPids_.end()) return it->second;

    bool excluded = false;
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH];
        DWORD len = MAX_PATH;
        if (QueryFullProcessImageNameW(process, 0, path, &len)) {
            const wchar_t* slash = wcsrchr(path, L'\\');
            const wchar_t* name = slash ? slash + 1 : path;
            excluded = std::any_of(exclude_.begin(), exclude_.end(),
                                   [&](const std::wstring& e) { return _wcsicmp(name, e.c_str()) == 0; });
        }
        CloseHandle(process);
    }
    if (excludedPids_.size() > 512) excludedPids_.clear();  // bound it; pids get reused
    excludedPids_[pid] = excluded;
    return excluded;
}

bool WindowTracker::DesktopVisible(const RECT& area) const {
    HRGN visible = CreateRectRgnIndirect(&area);
    auto subtract = [&](const RECT& r) {
        HRGN cut = CreateRectRgnIndirect(&r);
        CombineRgn(visible, visible, cut, RGN_DIFF);
        DeleteObject(cut);
    };
    for (const WindowSlot& s : slots_)
        if (s.hwnd && !s.gone) subtract(s.rect);
    RECT r;
    HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (bar && IsWindowVisible(bar) && GetWindowRect(bar, &r)) subtract(r);
    for (bar = nullptr; (bar = FindWindowExW(nullptr, bar, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr;)
        if (IsWindowVisible(bar) && GetWindowRect(bar, &r)) subtract(r);

    long long remaining = 0;
    const DWORD size = GetRegionData(visible, 0, nullptr);
    std::vector<BYTE> buf(size);
    if (size && GetRegionData(visible, size, reinterpret_cast<RGNDATA*>(buf.data()))) {
        const auto* data = reinterpret_cast<const RGNDATA*>(buf.data());
        const auto* rects = reinterpret_cast<const RECT*>(data->Buffer);
        for (DWORD i = 0; i < data->rdh.nCount; ++i)
            remaining += static_cast<long long>(rects[i].right - rects[i].left) * (rects[i].bottom - rects[i].top);
    }
    DeleteObject(visible);
    // Ignore slivers such as the edge an auto-hidden taskbar leaves.
    const long long total = static_cast<long long>(area.right - area.left) * (area.bottom - area.top);
    return remaining * 200 > total;
}
