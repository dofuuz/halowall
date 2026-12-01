// Ambi-Lightin: desktop wallpaper that glows around windows in their content colors.
//
// Debug flags: --log <file>  write periodic stats (frames, GPU time, memory)
//              --seconds <n> exit automatically after n seconds
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <vector>

#include "config.h"
#include "desktop_capture.h"
#include "renderer.h"
#include "wallpaper_host.h"
#include "window_tracker.h"

namespace {

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double, std::milli>;

constexpr UINT kTrayMessage = WM_APP + 1;
enum : UINT { kCmdToggle = 1, kCmdOpenConfig, kCmdExit, kCmdPreset0 = 100 };

struct Preset {
    const wchar_t* label;
    const wchar_t* value;
    float intensity;
};
constexpr Preset kPresets[] = {{L"Low", L"0.6", 0.6f}, {L"Normal", L"1.0", 1.0f}, {L"High", L"1.5", 1.5f}};

// GUID_CONSOLE_DISPLAY_STATE (defined here to avoid pulling in initguid.h)
constexpr GUID kDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

FILE* g_log = nullptr;
UINT g_taskbarCreated = 0;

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
    void AddTrayIcon();
    void ShowMenu();
    void SetEnabled(bool on, bool persist);
    void ApplyConfig();
    bool Build();
    void Teardown();
    void Idle(DWORD ms);

    HWND tray_ = nullptr;
    NOTIFYICONDATAW icon_{};
    HPOWERNOTIFY powerNotify_ = nullptr;
    ConfigFile configFile_;
    Config config_;

    WallpaperHost host_;
    DesktopCapture capture_;
    Renderer renderer_;
    WindowTracker tracker_;
    GlowSettings glow_;
    RECT output_{};
    float dpiScale_ = 1;

    bool built_ = false;
    bool rebuild_ = false;        // display/shell changed: tear down and build again
    bool enabled_ = true;
    bool locked_ = false;
    bool displayOff_ = false;
    bool desktopHidden_ = false;  // windows cover the whole desktop: capture is stopped
    bool forceUpload_ = true;     // treat the next frame as changed
    bool restyle_ = false;        // settings changed: re-render even without a new frame
};

App* g_app = nullptr;

bool App::Init(HINSTANCE inst) {
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (!configFile_.Open()) Log("config: could not open %%APPDATA%%\\Ambi-Lightin (using defaults)");
    config_ = configFile_.Load();
    enabled_ = config_.enabled;

    WNDCLASSW wc{};
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"AmbiLightinTray";
    RegisterClassW(&wc);
    tray_ = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Ambi-Lightin", WS_OVERLAPPED, 0, 0, 0, 0, nullptr,
                            nullptr, inst, nullptr);
    if (!tray_) return false;
    AddTrayIcon();
    WTSRegisterSessionNotification(tray_, NOTIFY_FOR_THIS_SESSION);
    powerNotify_ = RegisterPowerSettingNotification(tray_, &kDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);

    built_ = Build();  // retried by Run() if the shell isn't ready yet
    return true;
}

void App::AddTrayIcon() {
    icon_ = {};
    icon_.cbSize = sizeof icon_;
    icon_.hWnd = tray_;
    icon_.uID = 1;
    icon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon_.uCallbackMessage = kTrayMessage;
    icon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(icon_.szTip, L"Ambi-Lightin");
    Shell_NotifyIconW(NIM_ADD, &icon_);
}

bool App::Build() {
    if (!capture_.Init()) {
        Log("build: no D3D11 device / primary output");
        capture_ = DesktopCapture{};
        return false;
    }
    output_ = capture_.OutputRect();
    if (!host_.Attach(output_)) {
        Log("build: could not attach to the desktop wallpaper layer");
        capture_ = DesktopCapture{};
        return false;
    }
    if (!renderer_.Init(capture_.Device(), capture_.Context(), host_.Window(), output_)) {
        Log("build: renderer init failed");
        Teardown();
        return false;
    }
    renderer_.EnableProfiling(g_log != nullptr);
    host_.Show(enabled_);

    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(MonitorFromPoint({output_.left, output_.top}, MONITOR_DEFAULTTOPRIMARY), MDT_EFFECTIVE_DPI,
                     &dpiX, &dpiY);
    dpiScale_ = dpiX / 96.0f;
    tracker_ = WindowTracker{};  // new atlas: every slot starts fresh
    ApplyConfig();
    desktopHidden_ = false;
    forceUpload_ = true;
    Log("built: %s, output %ldx%ld, dpi scale %.2f", host_.Mode(), output_.right - output_.left,
        output_.bottom - output_.top, dpiScale_);
    return true;
}

void App::Teardown() {
    renderer_.Shutdown();
    renderer_ = Renderer{};
    host_.Detach();
    capture_ = DesktopCapture{};
    built_ = false;
}

void App::ApplyConfig() {
    glow_.radius = config_.radius * dpiScale_;
    glow_.inset = config_.inset * dpiScale_;
    glow_.intensity = config_.intensity;
    glow_.saturation = config_.saturation;
    glow_.compression = config_.compression;
    glow_.expFalloff = config_.expFalloff;
    const double frameMs = 1000.0 / config_.fps;
    glow_.emaAlpha = config_.smoothingMs > 0 ? static_cast<float>(1.0 - std::exp(-frameMs / config_.smoothingMs)) : 1.0f;
    tracker_.SetExclude(config_.exclude);
    if (config_.enabled != enabled_) SetEnabled(config_.enabled, false);
    restyle_ = true;
}

void App::SetEnabled(bool on, bool persist) {
    enabled_ = on;
    if (built_) host_.Show(on);
    if (!on) capture_.ResetDuplication();  // stop capturing entirely while off
    forceUpload_ = true;
    if (persist) {
        config_.enabled = on;
        configFile_.Set(L"enabled", on ? L"1" : L"0");
    }
}

void App::Idle(DWORD ms) {
    HANDLE watch = configFile_.WaitHandle();
    const bool hasWatch = watch != INVALID_HANDLE_VALUE && watch != nullptr;
    MsgWaitForMultipleObjects(hasWatch ? 1 : 0, hasWatch ? &watch : nullptr, FALSE, ms, QS_ALLINPUT);
}

int App::Run(double maxSeconds) {
    const auto start = Clock::now();
    auto lastRender = start - std::chrono::seconds(1);
    auto settleUntil = start;
    auto lastStats = start;
    auto nextBuild = start;
    bool haveFrame = false;    // the renderer holds a desktop frame
    bool pending = false;      // the glow is out of date
    bool probeWanted = false;  // window content may have changed; ask the GPU
    unsigned content = 0, uploads = 0, probes = 0, probeHits = 0, renders = 0;
    std::vector<RECT> dirty;

    // Render now, then keep rendering for a while so the color smoothing converges.
    auto invalidate = [&] {
        pending = true;
        settleUntil = Clock::now() + std::chrono::duration_cast<Clock::duration>(Ms(5.0 * config_.smoothingMs));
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

        if (configFile_.Changed()) {
            config_ = configFile_.Load();
            ApplyConfig();
            Log("config reloaded");
        }

        // (Re)build: after display or Explorer changes, or when the wallpaper window died with Explorer.
        if (built_ && (rebuild_ || !IsWindow(host_.Window()))) {
            Log("rebuilding: %s", rebuild_ ? "display or shell changed" : "wallpaper window lost");
            Teardown();
            nextBuild = now;
        }
        rebuild_ = false;
        if (!built_) {
            if (now >= nextBuild) {
                built_ = Build();
                nextBuild = now + std::chrono::seconds(1);
                haveFrame = pending = probeWanted = false;
            }
            if (!built_) {
                Idle(250);
                continue;
            }
        }

        if (!enabled_ || locked_ || displayOff_) {
            capture_.ResetDuplication();
            forceUpload_ = true;
            Idle(500);
            continue;
        }

        // Nothing of the desktop visible (maximized/fullscreen apps): capture stays off; just watch the windows.
        if (desktopHidden_) {
            tracker_.Update(output_);
            if (!tracker_.DesktopVisible(output_)) {
                Idle(250);
                continue;
            }
            desktopHidden_ = false;
            forceUpload_ = true;
            Log("desktop visible again: resuming");
        }

        if (restyle_) {  // new settings: re-render the frame we have
            restyle_ = false;
            if (haveFrame) invalidate();
        }

        if (!capture_.HasDuplication() && !capture_.Duplicate()) {
            forceUpload_ = true;
            Idle(500);
            continue;
        }

        // Wait for a new desktop frame, but not past the next render slot or a probe result.
        const Ms interval(1000.0 / config_.fps);
        UINT timeout = 100;
        if (renderer_.ProbePending()) {
            timeout = 1;
        } else if (haveFrame && (pending || now < settleUntil)) {
            const double left = (interval - (now - lastRender)).count();
            timeout = left > 0 ? static_cast<UINT>(std::ceil(left)) : 0;
        }

        if (capture_.Acquire(timeout, dirty) == DesktopCapture::Result::Content) {
            ++content;
            const bool moved = tracker_.Update(output_);
            if (moved && !tracker_.DesktopVisible(output_)) {
                desktopHidden_ = true;
                capture_.ResetDuplication();
                Log("desktop covered: pausing capture");
                continue;
            }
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
            forceUpload_ = true;  // lost (mode change, secure desktop); recreated next iteration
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
            const HRESULT hr = renderer_.Present();
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) rebuild_ = true;
            tracker_.ClearFresh();
            lastRender = now;
            pending = false;
            ++renders;
        }

        if (g_log && now - lastStats >= std::chrono::seconds(2)) {
            const GpuTimeStats up = renderer_.TakeUploadTimes();
            const GpuTimeStats rd = renderer_.TakeRenderTimes();
            PROCESS_MEMORY_COUNTERS_EX mem{};
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof mem);
            Log("2s: content=%u uploads=%u probes=%u hits=%u renders=%u windows=%d | gpu upload %.3f/%.3f "
                "render %.3f/%.3f ms (avg/max) | mem ws %.1f private %.1f MB",
                content, uploads, probes, probeHits, renders, tracker_.Count(), up.avgMs, up.maxMs, rd.avgMs,
                rd.maxMs, mem.WorkingSetSize / 1048576.0, mem.PrivateUsage / 1048576.0);
            content = uploads = probes = probeHits = renders = 0;
            lastStats = now;
        }
    }
}

void App::Shutdown() {
    Teardown();
    if (tray_) {
        Shell_NotifyIconW(NIM_DELETE, &icon_);
        WTSUnRegisterSessionNotification(tray_);
        if (powerNotify_) UnregisterPowerSettingNotification(powerNotify_);
        DestroyWindow(tray_);
        tray_ = nullptr;
    }
}

void App::ShowMenu() {
    HMENU presets = CreatePopupMenu();
    for (UINT i = 0; i < std::size(kPresets); ++i) {
        const bool current = std::fabs(config_.intensity - kPresets[i].intensity) < 0.01f;
        AppendMenuW(presets, MF_STRING | (current ? MF_CHECKED : MF_UNCHECKED), kCmdPreset0 + i, kPresets[i].label);
    }
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (enabled_ ? MF_CHECKED : MF_UNCHECKED), kCmdToggle, L"Ambient light");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(presets), L"Brightness");
    AppendMenuW(menu, MF_STRING, kCmdOpenConfig, L"Open settings file");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(tray_);  // so the menu closes when clicking elsewhere
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, tray_, nullptr);
    PostMessageW(tray_, WM_NULL, 0, 0);
    DestroyMenu(menu);  // also destroys the submenu

    if (cmd == kCmdToggle) {
        SetEnabled(!enabled_, true);
    } else if (cmd == kCmdOpenConfig) {
        ShellExecuteW(nullptr, L"open", configFile_.Path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (cmd == kCmdExit) {
        PostQuitMessage(0);
    } else if (cmd >= kCmdPreset0 && cmd < kCmdPreset0 + std::size(kPresets)) {
        const Preset& p = kPresets[cmd - kCmdPreset0];
        configFile_.Set(L"intensity", p.value);
        config_.intensity = p.intensity;  // apply now; the file watcher reloads the same value
        ApplyConfig();
    }
}

LRESULT CALLBACK App::TrayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    App* app = g_app;
    if (!app) return DefWindowProcW(h, m, w, l);
    if (m == kTrayMessage) {
        if (l == WM_RBUTTONUP) app->ShowMenu();
        if (l == WM_LBUTTONDBLCLK) app->SetEnabled(!app->enabled_, true);
        return 0;
    }
    if (m == g_taskbarCreated) {  // Explorer restarted: tray icon and wallpaper layer are gone
        app->AddTrayIcon();
        app->rebuild_ = true;
        return 0;
    }
    switch (m) {
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        app->rebuild_ = true;
        break;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) app->locked_ = true;
        if (w == WTS_SESSION_UNLOCK) app->locked_ = false;
        break;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE) {
            const auto* s = reinterpret_cast<const POWERBROADCAST_SETTING*>(l);
            if (s->PowerSetting == kDisplayState && s->DataLength >= sizeof(DWORD))
                app->displayOff_ = *reinterpret_cast<const DWORD*>(s->Data) == 0;  // 0 off, 1 on, 2 dimmed
        }
        return TRUE;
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
