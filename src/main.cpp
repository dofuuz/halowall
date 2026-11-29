// Ambi-Lightin: desktop wallpaper that glows around windows in their content colors.
//
// Debug flags: --log <file>  write periodic stats
//              --seconds <n> exit automatically after n seconds
#include <windows.h>
#include <shellapi.h>
#include <shellscalingapi.h>

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <vector>

#include "desktop_capture.h"
#include "renderer.h"
#include "wallpaper_host.h"
#include "window_tracker.h"

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kCmdToggle = 1;
constexpr UINT kCmdExit = 2;
constexpr double kFps = 60.0;
constexpr double kSmoothingMs = 150.0;           // time constant of edge color smoothing
constexpr double kSettleMs = 5 * kSmoothingMs;   // keep rendering after a change until smoothing converges

FILE* g_log = nullptr;

void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

// Our own wallpaper shows up in the capture too; only changes inside windows matter.
bool DirtyTouchesWindows(const std::vector<RECT>& dirty, const WindowTracker::Slots& slots) {
    RECT overlap;
    for (const RECT& d : dirty)
        for (const WindowSlot& s : slots)
            if (s.hwnd && IntersectRect(&overlap, &d, &s.rect)) return true;
    return false;
}

class App {
public:
    bool Init(HINSTANCE inst);
    int Run(double maxSeconds);
    void Shutdown();

private:
    static LRESULT CALLBACK TrayProc(HWND h, UINT m, WPARAM w, LPARAM l);
    void ShowMenu();
    void SetEnabled(bool on);

    HWND tray_ = nullptr;
    NOTIFYICONDATAW icon_{};
    WallpaperHost host_;
    DesktopCapture capture_;
    Renderer renderer_;
    WindowTracker tracker_;
    GlowSettings glow_;
    bool enabled_ = true;
    bool forceUpload_ = true;
};

App* g_app = nullptr;

bool App::Init(HINSTANCE inst) {
    if (!capture_.Init()) {
        Log("FAIL: no D3D11 device / primary output");
        return false;
    }
    const RECT out = capture_.OutputRect();
    if (!host_.Attach(out)) {
        Log("FAIL: could not attach to the desktop wallpaper layer");
        return false;
    }
    if (!renderer_.Init(capture_.Device(), capture_.Context(), host_.Window(), out)) {
        Log("FAIL: renderer init");
        return false;
    }

    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(MonitorFromPoint({out.left, out.top}, MONITOR_DEFAULTTOPRIMARY), MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    const float scale = dpiX / 96.0f;
    glow_.radius = 140 * scale;
    glow_.cornerRadius = 8 * scale;
    glow_.inset = 24 * scale;
    glow_.emaAlpha = static_cast<float>(1.0 - std::exp(-(1000.0 / kFps) / kSmoothingMs));
    Log("attached: %s, output %ldx%ld, dpi scale %.2f", host_.Mode(), out.right - out.left, out.bottom - out.top,
        scale);

    WNDCLASSW wc{};
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"AmbiLightinTray";
    RegisterClassW(&wc);
    tray_ = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Ambi-Lightin", WS_OVERLAPPED, 0, 0, 0, 0, nullptr,
                            nullptr, inst, nullptr);
    icon_.cbSize = sizeof icon_;
    icon_.hWnd = tray_;
    icon_.uID = 1;
    icon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon_.uCallbackMessage = kTrayMessage;
    icon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(icon_.szTip, L"Ambi-Lightin");
    Shell_NotifyIconW(NIM_ADD, &icon_);
    return true;
}

int App::Run(double maxSeconds) {
    const Ms interval(1000.0 / kFps);
    const auto start = Clock::now();
    auto lastRender = start - std::chrono::seconds(1);
    auto settleUntil = start;
    auto lastStats = start;
    bool haveFrame = false;    // the renderer holds a desktop frame
    bool pending = false;      // the glow is out of date
    bool probeWanted = false;  // window content may have changed; ask the GPU
    unsigned content = 0, uploads = 0, probes = 0, probeHits = 0, renders = 0;
    std::vector<RECT> dirty;

    // Render now, then keep rendering for a while so the color smoothing converges.
    auto invalidate = [&] {
        pending = true;
        settleUntil = Clock::now() + std::chrono::duration_cast<Clock::duration>(Ms(kSettleMs));
    };

    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        auto now = Clock::now();
        if (maxSeconds > 0 && std::chrono::duration<double>(now - start).count() >= maxSeconds) return 0;

        if (!enabled_ || (!capture_.HasDuplication() && !capture_.Duplicate())) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 500, QS_ALLINPUT);
            forceUpload_ = true;
            continue;
        }

        // Wait for a new desktop frame, but not past the next render slot or a probe result.
        UINT timeout = 100;
        if (renderer_.ProbePending()) {
            timeout = 1;
        } else if (haveFrame && (pending || now < settleUntil)) {
            const double left = (interval - (now - lastRender)).count();
            timeout = left > 0 ? static_cast<UINT>(std::ceil(left)) : 0;
        }

        if (capture_.Acquire(timeout, dirty) == DesktopCapture::Result::Content) {
            ++content;
            const bool moved = tracker_.Update(capture_.OutputRect());
            if (moved || forceUpload_) {
                renderer_.UploadFrame(capture_.Frame());
                haveFrame = true;
                forceUpload_ = false;
                invalidate();
                ++uploads;
            } else if (DirtyTouchesWindows(dirty, tracker_.Get())) {
                // Dirty rects also cover our own wallpaper, so they only say "maybe".
                renderer_.UploadFrame(capture_.Frame());
                haveFrame = probeWanted = true;
                ++uploads;
            }
        } else if (!capture_.HasDuplication()) {
            forceUpload_ = true;  // lost; recreated next iteration
        }
        capture_.Release();

        if (const auto changed = renderer_.PollProbe()) {
            ++probes;
            if (*changed) {
                ++probeHits;
                invalidate();
            }
        }
        if (probeWanted && !renderer_.ProbePending()) {
            renderer_.Probe(tracker_.Get(), glow_);
            probeWanted = false;
        }

        now = Clock::now();
        if (haveFrame && (pending || now < settleUntil) && now - lastRender >= interval) {
            renderer_.Render(tracker_.Get(), glow_);
            renderer_.Present();
            tracker_.ClearFresh();
            lastRender = now;
            pending = false;
            ++renders;
        }

        if (g_log && now - lastStats >= std::chrono::seconds(2)) {
            Log("2s: content=%u uploads=%u probes=%u probeHits=%u renders=%u windows=%d", content, uploads, probes,
                probeHits, renders, tracker_.Count());
            content = uploads = probes = probeHits = renders = 0;
            lastStats = now;
        }
    }
}

void App::Shutdown() {
    if (tray_) {
        Shell_NotifyIconW(NIM_DELETE, &icon_);
        DestroyWindow(tray_);
        tray_ = nullptr;
    }
    renderer_.Shutdown();
    host_.Detach();
}

void App::SetEnabled(bool on) {
    enabled_ = on;
    host_.Show(on);
    if (!on) capture_.ResetDuplication();  // stop capturing entirely while off
    forceUpload_ = true;
}

void App::ShowMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (enabled_ ? MF_CHECKED : MF_UNCHECKED), kCmdToggle, L"Ambient light");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(tray_);  // so the menu closes when clicking elsewhere
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, tray_, nullptr);
    PostMessageW(tray_, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (cmd == kCmdToggle) SetEnabled(!enabled_);
    if (cmd == kCmdExit) PostQuitMessage(0);
}

LRESULT CALLBACK App::TrayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == kTrayMessage && g_app) {
        if (l == WM_RBUTTONUP) g_app->ShowMenu();
        if (l == WM_LBUTTONDBLCLK) g_app->SetEnabled(!g_app->enabled_);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE instance = CreateMutexW(nullptr, TRUE, L"Local\\AmbiLightin.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    double maxSeconds = 0;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i + 1 < argc; ++i) {
        if (!wcscmp(argv[i], L"--log")) _wfopen_s(&g_log, argv[++i], L"w");
        else if (!wcscmp(argv[i], L"--seconds")) maxSeconds = _wtof(argv[++i]);
    }
    LocalFree(argv);

    App app;
    g_app = &app;
    const int rc = app.Init(inst) ? app.Run(maxSeconds) : 1;
    app.Shutdown();
    g_app = nullptr;
    Log("exit %d", rc);
    if (g_log) fclose(g_log);
    ReleaseMutex(instance);
    CloseHandle(instance);
    return rc;
}
