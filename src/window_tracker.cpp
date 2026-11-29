#include "window_tracker.h"

#include <dwmapi.h>
#include <algorithm>
#include <cwchar>
#include <utility>
#include <vector>

namespace {

using Found = std::vector<std::pair<HWND, RECT>>;

struct EnumContext {
    RECT area;
    Found found;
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

BOOL CALLBACK EnumProc(HWND h, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumContext*>(lp);
    RECT bounds;
    if (IsGlowSource(h, ctx->area, bounds)) ctx->found.emplace_back(h, bounds);
    return ctx->found.size() < AMBI_MAX_WINDOWS;  // EnumWindows is top-down: keep the topmost ones
}

}  // namespace

bool WindowTracker::Update(const RECT& area) {
    EnumContext ctx{area, {}};
    ctx.found.reserve(AMBI_MAX_WINDOWS);
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));

    bool changed = false;
    for (WindowSlot& s : slots_) {
        if (!s.hwnd) continue;
        const bool alive = std::any_of(ctx.found.begin(), ctx.found.end(), [&](auto& f) { return f.first == s.hwnd; });
        if (!alive) {
            s = {};
            changed = true;
        }
    }
    for (const auto& [hwnd, rect] : ctx.found) {
        auto it = std::find_if(slots_.begin(), slots_.end(), [&](auto& s) { return s.hwnd == hwnd; });
        if (it == slots_.end()) {
            it = std::find_if(slots_.begin(), slots_.end(), [](auto& s) { return !s.hwnd; });
            *it = {hwnd, rect, true};  // found.size() <= slot count, so a free slot exists
            changed = true;
        } else if (!EqualRect(&it->rect, &rect)) {
            it->rect = rect;
            changed = true;
        }
    }
    return changed;
}

void WindowTracker::ClearFresh() {
    for (WindowSlot& s : slots_) s.fresh = false;
}

int WindowTracker::Count() const {
    return static_cast<int>(std::count_if(slots_.begin(), slots_.end(), [](auto& s) { return s.hwnd != nullptr; }));
}
