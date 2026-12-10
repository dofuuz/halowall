#include "autostart.h"

#include <windows.h>
#include <appmodel.h>
#include <objbase.h>
#include <shellapi.h>
#include <string>
#include <thread>

#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>

#include "config.h"
#include "log.h"

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"HaloWall";
constexpr wchar_t kApprovedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
constexpr wchar_t kTaskId[] = L"HaloWallStartup";  // AppxManifest.xml.in
// PKG_NAME and the hash of PKG_PUBLISHER (CMakeLists.txt), and where Windows keeps the state of its startup task.
constexpr wchar_t kPackageFamily[] = L"KEUMMyungchul.HaloWall_ctz3ry538ke5r";
constexpr wchar_t kAppDataKey[] =
    L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData\\";

using winrt::Windows::ApplicationModel::StartupTask;
using winrt::Windows::ApplicationModel::StartupTaskState;

// Runs f on its own thread in the MTA and waits: blocking on WinRT async calls is not allowed on an STA, and
// the UI thread's apartment is not ours to choose. The MTA is kept alive for the whole process: C++/WinRT
// caches activation factories, and one cached in an MTA that was torn down crashes the next call.
// Errors are logged and leave the fallback value.
template <class T, class F>
T OnMta(T fallback, F f) {
    static const bool mta = [] {
        CO_MTA_USAGE_COOKIE cookie;  // never released
        return SUCCEEDED(CoIncrementMTAUsage(&cookie));
    }();
    T result = fallback;
    if (!mta) return result;
    std::thread([&] {  // no CoInitializeEx: a thread without one is in the implicit MTA
        try {
            result = f();
        } catch (const winrt::hresult_error& e) {
            Log("autostart: error 0x%08X %ls", static_cast<unsigned>(e.code()), e.message().c_str());
        }
    }).join();
    return result;
}

StartupTaskState TaskState() {
    return OnMta(StartupTaskState::Disabled, [] { return StartupTask::GetAsync(kTaskId).get().State(); });
}

// The portable version's Run command, if it is set and not turned off in Settings > Apps > Startup (which
// keeps the Run value and marks it in StartupApproved: an odd first byte means off). A packaged app reads the
// real values here (checked 2026-12-05); only its writes go to a private copy.
std::wstring ActiveRunCommand() {
    wchar_t command[1024];
    DWORD size = sizeof command;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, command, &size) != ERROR_SUCCESS)
        return {};
    BYTE approved[12]{};
    size = sizeof approved;
    if (RegGetValueW(HKEY_CURRENT_USER, kApprovedKey, kRunValue, RRF_RT_REG_BINARY, nullptr, approved, &size) ==
            ERROR_SUCCESS && size > 0 && (approved[0] & 1))
        return {};
    return command;
}

// The exe a Run command starts, or empty.
std::wstring ExeOf(const std::wstring& command) {
    if (command.empty()) return {};  // CommandLineToArgvW would give this exe
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(command.c_str(), &argc);
    std::wstring exe = argv && argc > 0 ? argv[0] : L"";
    LocalFree(argv);
    return exe;
}

std::wstring ThisExe() {
    wchar_t path[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    return len == 0 || len == MAX_PATH ? std::wstring() : std::wstring(path, len);
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    return !a.empty() && CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// Read by the portable version, which has no package identity to ask StartupTask: whether the Store version is
// installed and its startup task on. The State value is a StartupTaskState (checked 2026-12-10).
bool StoreTaskOn() {
    UINT32 count = 0, len = 0;
    if (GetPackagesByPackageFamily(kPackageFamily, &count, nullptr, &len, nullptr) != ERROR_INSUFFICIENT_BUFFER ||
        count == 0)
        return false;  // not installed: its state may be left behind
    const std::wstring key = std::wstring(kAppDataKey) + kPackageFamily + L"\\" + kTaskId;
    DWORD state = 0, size = sizeof state;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"State", RRF_RT_REG_DWORD, nullptr, &state, &size) !=
        ERROR_SUCCESS)
        return false;
    return state == static_cast<DWORD>(StartupTaskState::Enabled) ||
           state == static_cast<DWORD>(StartupTaskState::EnabledByPolicy);
}

void SetRunValue(bool on) {
    if (!on) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return;
    }
    const std::wstring path = ThisExe();
    if (path.empty()) return;
    std::wstring command = L"\"" + path + L"\" " + kAutostartArg;
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, command.c_str(),
                    static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    // Turned on here after being turned off in Settings: clear that mark too, or Windows still skips it.
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApprovedKey, kRunValue);
}

void OpenStartupSettings() {
    ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
}

// Turning this copy on while others are set to start (one line each): start this one instead, or keep them?
// viaSettings: one of them can only be switched off in Settings > Apps > Startup (Yes opens it).
bool AskReplace(HWND owner, const std::wstring& others, bool viaSettings) {
    const std::wstring text =
        L"HaloWall is already set to start with Windows:\n" + others + L"\n\nStart this copy instead?\n" + ThisExe() +
        L"\n\n• Yes: start this copy" +
        (viaSettings ? L". Then switch the other one off in Settings > Apps > Startup, which opens now." : L".") +
        L"\n• No: keep the current one.";
    return MessageBoxW(owner, text.c_str(), L"HaloWall", MB_YESNO | MB_ICONQUESTION) == IDYES;
}

}  // namespace

bool StartedAtSignIn(bool autostartArg) {
    if (!IsPackaged()) return autostartArg;
    return OnMta(false, [] {
        const auto args = winrt::Windows::ApplicationModel::AppInstance::GetActivatedEventArgs();
        return args && args.Kind() == winrt::Windows::ApplicationModel::Activation::ActivationKind::StartupTask;
    });
}

AutostartState GetAutostart() {
    AutostartState s;
    const std::wstring run = ExeOf(ActiveRunCommand());
    if (!IsPackaged()) {
        s.on = SamePath(run, ThisExe());
        s.other = (!run.empty() && !s.on) || StoreTaskOn();
        return s;
    }
    s.other = !run.empty();  // any portable copy
    switch (TaskState()) {
    case StartupTaskState::Enabled: s.on = true; break;
    case StartupTaskState::EnabledByPolicy: s.on = s.locked = true; break;
    case StartupTaskState::DisabledByPolicy: s.locked = true; break;
    default: break;  // Disabled, DisabledByUser
    }
    return s;
}

void ToggleAutostart(HWND owner) {
    if (!IsPackaged()) {
        const std::wstring run = ExeOf(ActiveRunCommand()), self = ThisExe();
        if (SamePath(run, self)) {
            SetRunValue(false);
            return;
        }
        const bool store = StoreTaskOn();
        std::wstring others = run;  // the Run value is this copy's to replace; the Store task is not
        if (store) others += (others.empty() ? L"" : L"\n") + std::wstring(L"the Store version");
        if (!others.empty() && !AskReplace(owner, others, store)) return;
        SetRunValue(true);
        if (store) OpenStartupSettings();
        return;
    }
    // Enabling: the portable version's Run value is not this copy's to change (writes go to a private copy).
    const std::wstring portable = ExeOf(ActiveRunCommand());
    if (TaskState() == StartupTaskState::Disabled && !portable.empty() && !AskReplace(owner, portable, true)) return;
    const StartupTaskState state = OnMta(StartupTaskState::Disabled, [] {
        StartupTask task = StartupTask::GetAsync(kTaskId).get();
        switch (task.State()) {
        case StartupTaskState::Enabled: task.Disable(); return task.State();
        case StartupTaskState::Disabled: return task.RequestEnableAsync().get();
        default: return task.State();
        }
    });
    Log("autostart: task state %d", static_cast<int>(state));
    if (state == StartupTaskState::DisabledByUser ||
        (!portable.empty() && (state == StartupTaskState::Enabled || state == StartupTaskState::EnabledByPolicy)))
        OpenStartupSettings();
}
