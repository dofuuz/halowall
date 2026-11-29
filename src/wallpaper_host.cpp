#include "wallpaper_host.h"

namespace {

constexpr wchar_t kClassName[] = L"AmbiLightinWallpaper";

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProcW(h, m, w, l);
}

BOOL CALLBACK FindDefViewHost(HWND h, LPARAM lp) {
    if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr)) {
        *reinterpret_cast<HWND*>(lp) = h;
        return FALSE;
    }
    return TRUE;
}

}  // namespace

bool WallpaperHost::Attach(const RECT& screen) {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return false;

    // Undocumented: asks Explorer to put the wallpaper into its own WorkerW.
    DWORD_PTR result = 0;
    SendMessageTimeoutW(progman, 0x052C, 0xD, 0x1, SMTO_NORMAL, 1000, &result);

    HWND insertAfter = nullptr;
    HWND defView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr);
    if (defView && FindWindowExW(progman, nullptr, L"WorkerW", nullptr)) {
        // 24H2+: Progman { SHELLDLL_DefView (icons), WorkerW (wallpaper) } -> go between them.
        parent_ = progman;
        insertAfter = defView;
        mode_ = "24H2+ (Progman child below SHELLDLL_DefView)";
    } else {
        // Classic: top-level host of SHELLDLL_DefView, followed by the wallpaper WorkerW.
        HWND host = nullptr;
        EnumWindows(FindDefViewHost, reinterpret_cast<LPARAM>(&host));
        HWND worker = host ? FindWindowExW(nullptr, host, L"WorkerW", nullptr) : nullptr;
        if (!worker) return false;
        parent_ = worker;
        insertAfter = HWND_TOP;
        mode_ = "classic (WorkerW child)";
    }

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClassName;
    RegisterClassW(&wc);  // fails harmlessly on re-attach

    const int w = screen.right - screen.left;
    const int h = screen.bottom - screen.top;
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, kClassName, L"",
                            WS_POPUP, screen.left, screen.top, w, h, nullptr, nullptr, inst, nullptr);
    if (!hwnd_) return false;

    // Docs: switch WS_POPUP -> WS_CHILD before SetParent.
    const LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
    SetWindowLongPtrW(hwnd_, GWL_STYLE, (style & ~WS_POPUP) | WS_CHILD);
    if (!SetParent(hwnd_, parent_)) {
        Detach();
        return false;
    }
    POINT origin{screen.left, screen.top};
    ScreenToClient(parent_, &origin);
    SetWindowPos(hwnd_, insertAfter, origin.x, origin.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    return true;
}

void WallpaperHost::Show(bool visible) {
    if (hwnd_) ShowWindow(hwnd_, visible ? SW_SHOWNA : SW_HIDE);
}

void WallpaperHost::Detach() {
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    if (parent_) RedrawWindow(parent_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    parent_ = nullptr;
}
