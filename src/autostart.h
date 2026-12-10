#pragma once
#include <windows.h>

// "Start with Windows". Portable: an HKCU Run value. Packaged (Store): the manifest's StartupTask, since a
// packaged app's registry writes go to a private copy that Windows doesn't read at sign-in.
struct AutostartState {
    bool on = false;      // this copy starts with Windows
    bool locked = false;  // set by policy: shown, not changeable
    bool other = false;   // another copy (Store, or portable elsewhere) is set to start with Windows
};

// Argument the portable version's Run value starts it with.
constexpr wchar_t kAutostartArg[] = L"--autostart";

AutostartState GetAutostart();

// Turns autostart on or off. Turning on while another copy is set to start, shows which and asks whether to start
// this one instead (owner: parent of the message box). Yes replaces a portable copy's Run value from the portable
// version; another copy that this one cannot switch off is left to Settings > Apps > Startup, opened for it.
// Packaged and turned off in Windows Settings, only the user can turn it back on there: opens that page instead.
void ToggleAutostart(HWND owner);

// Whether this run was started by autostart: packaged, from the activation kind; portable, from kAutostartArg.
bool StartedAtSignIn(bool autostartArg);
