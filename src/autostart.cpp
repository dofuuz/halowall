#include "autostart.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <string>
#include <thread>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>

#include "config.h"
#include "log.h"

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"HaloWall";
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

bool RunValueSet() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

void SetRunValue(bool on) {
    if (!on) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return;
    }
    wchar_t path[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len == MAX_PATH) return;
    std::wstring command = L"\"" + std::wstring(path) + L"\"";
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, command.c_str(),
                    static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
}

}  // namespace

AutostartState GetAutostart() {
    if (!IsPackaged()) return {RunValueSet(), false};
    switch (TaskState()) {
    case StartupTaskState::Enabled: return {true, false};
    case StartupTaskState::EnabledByPolicy: return {true, true};
    case StartupTaskState::DisabledByPolicy: return {false, true};
    default: return {false, false};  // Disabled, DisabledByUser
    }
}

void ToggleAutostart() {
    if (!IsPackaged()) {
        SetRunValue(!RunValueSet());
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
}
