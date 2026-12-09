// HaloWall: desktop wallpaper that glows around windows in their content colors.
//
// Debug flags: --log <file>  write periodic stats (frames, GPU time, memory)
//              --seconds <n> exit automatically after n seconds
#include <windows.h>
#include <appmodel.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <share.h>
#include <memory>
#include <vector>

#include "about.h"
#include "autostart.h"
#include "config.h"
#include "display_worker.h"
#include "log.h"
#include "settings_window.h"
#include "version.h"

namespace {

using Clock = std::chrono::steady_clock;

constexpr UINT kTrayMessage = WM_APP + 1;
enum : UINT { kCmdToggle = 1, kCmdSettings, kCmdOpenConfig, kCmdAutostart, kCmdAbout, kCmdExit, kCmdPreset0 = 100 };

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

// Monitor layout (position, size, DPI); workers are rebuilt whenever it changes.
struct MonitorInfo {
    HMONITOR handle;
    RECT rect;
    UINT dpi;
    bool operator==(const MonitorInfo& o) const {
        return EqualRect(&rect, &o.rect) && dpi == o.dpi;  // handles may be reissued for the same monitor
    }
};

BOOL CALLBACK AddMonitor(HMONITOR m, HDC, LPRECT r, LPARAM lp) {
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    reinterpret_cast<std::vector<MonitorInfo>*>(lp)->push_back({m, *r, dpiX});
    return TRUE;
}

std::vector<MonitorInfo> Monitors() {
    std::vector<MonitorInfo> list;
    EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(&list));
    return list;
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
    void OpenSettings();
    void SetEnabled(bool on, bool persist);
    void ApplyConfig();
    void PushState();
    void StartWorkers();

    HWND tray_ = nullptr;
    NOTIFYICONDATAW icon_{};
    HPOWERNOTIFY powerNotify_ = nullptr;
    ConfigFile configFile_;
    Config config_;
    SettingsWindow settings_;

    std::vector<MonitorInfo> monitors_;
    std::vector<std::unique_ptr<DisplayWorker>> workers_;

    bool enabled_ = true;
    bool locked_ = false;
    bool displayOff_ = false;
    bool restartWorkers_ = false;  // display mode changed: rebuild every monitor
    bool checkMonitors_ = false;   // layout may have changed: compare and rebuild if so
};

App* g_app = nullptr;

bool App::Init(HINSTANCE inst) {
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (configFile_.Open()) Log("config: %ls%ls", configFile_.Path().c_str(), IsPackaged() ? L" (packaged)" : L"");
    else Log("config: could not open %%APPDATA%%\\HaloWall (using defaults)");
    config_ = configFile_.Load();
    enabled_ = config_.enabled;

    WNDCLASSW wc{};
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"HaloWallTray";
    RegisterClassW(&wc);
    tray_ = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"HaloWall", WS_OVERLAPPED, 0, 0, 0, 0, nullptr,
                            nullptr, inst, nullptr);
    if (!tray_) return false;
    AddTrayIcon();
    WTSRegisterSessionNotification(tray_, NOTIFY_FOR_THIS_SESSION);
    powerNotify_ = RegisterPowerSettingNotification(tray_, &kDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);

    StartWorkers();
    return true;
}

void App::AddTrayIcon() {
    icon_ = {};
    icon_.cbSize = sizeof icon_;
    icon_.hWnd = tray_;
    icon_.uID = 1;
    icon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon_.uCallbackMessage = kTrayMessage;
    // Tray-sized image from the app icon (the resource holds 16-256 px).
    icon_.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(AMBI_ICON_ID), IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (!icon_.hIcon) icon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(icon_.szTip, L"HaloWall " AMBI_VERSION_WSTRING);
    Shell_NotifyIconW(NIM_ADD, &icon_);
}

void App::StartWorkers() {
    workers_.clear();  // joins the old threads first: never two workers on one monitor
    monitors_ = Monitors();
    Log("monitors: %zu", monitors_.size());
    for (size_t i = 0; i < monitors_.size(); ++i) {
        const MonitorInfo& m = monitors_[i];
        Log("  [%zu] %ld,%ld %ldx%ld dpi %u", i, m.rect.left, m.rect.top, m.rect.right - m.rect.left,
            m.rect.bottom - m.rect.top, m.dpi);
        workers_.push_back(
            std::make_unique<DisplayWorker>(static_cast<int>(i), m.handle, config_, enabled_, locked_ || displayOff_));
    }
}

void App::PushState() {
    for (auto& w : workers_) w->SetState(enabled_, locked_ || displayOff_);
}

void App::ApplyConfig() {
    if (config_.enabled != enabled_) SetEnabled(config_.enabled, false);
    for (auto& w : workers_) w->SetConfig(config_);
}

void App::SetEnabled(bool on, bool persist) {
    enabled_ = on;
    PushState();
    if (persist) {
        config_.enabled = on;
        configFile_.Set(L"enabled", on ? L"1" : L"0");
        settings_.Sync(config_);
    }
}

void App::OpenSettings() {
    settings_.Open(GetModuleHandleW(nullptr), configFile_, config_, [this](const Config& c) {
        config_ = c;
        ApplyConfig();
    });
}

int App::Run(double maxSeconds) {
    const auto start = Clock::now();
    auto lastMonitorCheck = start;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            if (settings_.IsOpen() && IsDialogMessageW(settings_.Window(), &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const auto now = Clock::now();
        if (maxSeconds > 0 && std::chrono::duration<double>(now - start).count() >= maxSeconds) return 0;

        if (configFile_.Changed()) {
            config_ = configFile_.Load();
            if (settings_.IsOpen()) config_ = settings_.FileChanged(config_);
            ApplyConfig();
            Log("config reloaded");
        }

        // Scaling changes don't always reach a hidden window, so also compare the layout every few seconds.
        if (checkMonitors_ || now - lastMonitorCheck >= std::chrono::seconds(3)) {
            checkMonitors_ = false;
            lastMonitorCheck = now;
            if (Monitors() != monitors_) restartWorkers_ = true;
        }
        if (restartWorkers_) {
            restartWorkers_ = false;
            Log("display layout changed: restarting monitors");
            StartWorkers();
        }

        HANDLE watch = configFile_.WaitHandle();
        const bool hasWatch = watch != INVALID_HANDLE_VALUE && watch != nullptr;
        MsgWaitForMultipleObjects(hasWatch ? 1 : 0, hasWatch ? &watch : nullptr, FALSE, 3000, QS_ALLINPUT);
    }
}

void App::Shutdown() {
    settings_.Close();
    workers_.clear();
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
    AppendMenuW(menu, MF_STRING, kCmdAbout, L"About HaloWall " AMBI_VERSION_WSTRING L"...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (enabled_ ? MF_CHECKED : MF_UNCHECKED), kCmdToggle, L"Ambient light");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(presets), L"Brightness");
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING, kCmdOpenConfig, L"Open settings file");
    const AutostartState autostart = GetAutostart();
    AppendMenuW(menu, MF_STRING | (autostart.on ? MF_CHECKED : MF_UNCHECKED) | (autostart.locked ? MF_GRAYED : 0),
                kCmdAutostart, L"Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    SetMenuDefaultItem(menu, kCmdSettings, FALSE);  // what a double-click does

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(tray_);  // so the menu closes when clicking elsewhere
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, tray_, nullptr);
    PostMessageW(tray_, WM_NULL, 0, 0);
    DestroyMenu(menu);  // also destroys the submenu

    if (cmd == kCmdToggle) {
        SetEnabled(!enabled_, true);
    } else if (cmd == kCmdSettings) {
        OpenSettings();
    } else if (cmd == kCmdOpenConfig) {
        ShellExecuteW(nullptr, L"open", configFile_.Path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (cmd == kCmdAutostart) {
        ToggleAutostart(tray_);
    } else if (cmd == kCmdAbout) {
        ShowAbout();
    } else if (cmd == kCmdExit) {
        if (settings_.AskClose()) PostQuitMessage(0);
    } else if (cmd >= kCmdPreset0 && cmd < kCmdPreset0 + std::size(kPresets)) {
        const Preset& p = kPresets[cmd - kCmdPreset0];
        configFile_.Set(L"intensity", p.value);
        config_.intensity = p.intensity;  // apply now; the file watcher reloads the same value
        ApplyConfig();
        settings_.Sync(config_);
    }
}

LRESULT CALLBACK App::TrayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    App* app = g_app;
    if (!app) return DefWindowProcW(h, m, w, l);
    if (m == kTrayMessage) {
        if (l == WM_RBUTTONUP) app->ShowMenu();
        if (l == WM_LBUTTONDBLCLK) app->OpenSettings();
        return 0;
    }
    if (m == g_taskbarCreated) {  // Explorer restarted: tray icon and wallpaper layer are gone
        app->AddTrayIcon();
        for (auto& worker : app->workers_) worker->RequestRebuild();
        return 0;
    }
    switch (m) {
    case WM_DISPLAYCHANGE:
        app->restartWorkers_ = true;
        break;
    case WM_DPICHANGED:
    case WM_SETTINGCHANGE:
        app->checkMonitors_ = true;
        break;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) app->locked_ = true;
        if (w == WTS_SESSION_UNLOCK) app->locked_ = false;
        app->PushState();
        break;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE) {
            const auto* s = reinterpret_cast<const POWERBROADCAST_SETTING*>(l);
            if (s->PowerSetting == kDisplayState && s->DataLength >= sizeof(DWORD)) {
                app->displayOff_ = *reinterpret_cast<const DWORD*>(s->Data) == 0;  // 0 off, 1 on, 2 dimmed
                app->PushState();
            }
        }
        return TRUE;
    }
    return DefWindowProcW(h, m, w, l);
}

// Edition of the copy already running, found through its tray window; null while it has none yet.
const wchar_t* RunningEdition() {
    const HWND tray = FindWindowW(L"HaloWallTray", nullptr);
    DWORD pid = 0;
    if (!tray || !GetWindowThreadProcessId(tray, &pid)) return nullptr;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return nullptr;
    UINT32 len = 0;
    const LONG rc = GetPackageFamilyName(process, &len, nullptr);
    CloseHandle(process);
    if (rc == APPMODEL_ERROR_NO_PACKAGE) return L"Portable version";
    return rc == ERROR_INSUFFICIENT_BUFFER ? L"Store version" : nullptr;
}

}  // namespace

void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    _lock_file(g_log);  // one line at a time across threads
    vfprintf(g_log, fmt, ap);
    fputc('\n', g_log);
    fflush(g_log);
    _unlock_file(g_log);
    va_end(ap);
}

bool LogEnabled() {
    return g_log != nullptr;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    const wchar_t* logPath = nullptr;
    double maxSeconds = 0;
    bool autostartArg = false;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        if (!wcscmp(argv[i], kAutostartArg)) autostartArg = true;
        else if (i + 1 == argc) break;
        else if (!wcscmp(argv[i], L"--log")) logPath = argv[++i];
        else if (!wcscmp(argv[i], L"--seconds")) maxSeconds = _wtof(argv[++i]);
    }

    // One copy at a time, Store and portable versions together. Started by hand, say which one already runs;
    // at sign-in (both versions may be set to start) the later one leaves quietly.
    HANDLE instance = CreateMutexW(nullptr, TRUE, L"Local\\HaloWall.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!StartedAtSignIn(autostartArg)) {
            const wchar_t* running = RunningEdition();
            const std::wstring text = std::wstring(L"HaloWall is already running") +
                                      (running ? std::wstring(L" (") + running + L")" : std::wstring()) +
                                      L".\nIts icon is in the notification area of the taskbar.";
            MessageBoxW(nullptr, text.c_str(), L"HaloWall", MB_ICONINFORMATION);
        }
        LocalFree(argv);
        return 0;
    }
    if (logPath) g_log = _wfsopen(logPath, L"w", _SH_DENYWR);  // readable while running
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
