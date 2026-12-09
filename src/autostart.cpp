#include "autostart.h"

#include <windows.h>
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

void SetRunValue(bool on) {
    if (!on) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return;
    }
    wchar_t path[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len == MAX_PATH) return;
    std::wstring command = L"\"" + std::wstring(path) + L"\" " + kAutostartArg;
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, command.c_str(),
                    static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    // Turned on here after being turned off in Settings: clear that mark too, or Windows still skips it.
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApprovedKey, kRunValue);
}

// Store copy turned on: the portable version may still start at sign-in too, and then either copy may win.
void WarnPortableAutostart(HWND owner) {
    const std::wstring command = ActiveRunCommand();
    if (command.empty()) return;
    const std::wstring text =
        L"The portable version of HaloWall is also set to start with Windows:\n" + command +
        L"\n\nOnly one copy runs at a time, and either may start first. To start this Store version only, turn "
        L"the portable one's autostart off:\n"
        L"• Settings > Apps > Startup: switch off the HaloWall entry of the portable version, or\n"
        L"• exit this copy, run the portable halowall.exe and uncheck \"Start with Windows\" in its settings window.\n\n"
        L"Open Settings > Apps > Startup now?";
    if (MessageBoxW(owner, text.c_str(), L"HaloWall", MB_YESNO | MB_ICONINFORMATION) == IDYES)
        ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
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
    if (!IsPackaged()) return {!ActiveRunCommand().empty(), false};
    switch (TaskState()) {
    case StartupTaskState::Enabled: return {true, false};
    case StartupTaskState::EnabledByPolicy: return {true, true};
    case StartupTaskState::DisabledByPolicy: return {false, true};
    default: return {false, false};  // Disabled, DisabledByUser
    }
}

void ToggleAutostart(HWND owner) {
    if (!IsPackaged()) {
        SetRunValue(ActiveRunCommand().empty());
        return;
    }
    const StartupTaskState state = OnMta(StartupTaskState::Disabled, [] {
        StartupTask task = StartupTask::GetAsync(kTaskId).get();
        switch (task.State()) {
        case StartupTaskState::Enabled: task.Disable(); return task.State();
        case StartupTaskState::Disabled: return task.RequestEnableAsync().get();
        default: return task.State();
        }
    });
    Log("autostart: task state %d", static_cast<int>(state));
    if (state == StartupTaskState::DisabledByUser)
        ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
    else if (state == StartupTaskState::Enabled || state == StartupTaskState::EnabledByPolicy)
        WarnPortableAutostart(owner);
}
