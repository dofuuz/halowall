#pragma once
#include <windows.h>

// "Start with Windows". Portable: an HKCU Run value. Packaged (Store): the manifest's StartupTask, since a
// packaged app's registry writes go to a private copy that Windows doesn't read at sign-in.
struct AutostartState {
    bool on = false;
    bool locked = false;  // set by policy: shown, not changeable
};

// Argument the portable version's Run value starts it with.
constexpr wchar_t kAutostartArg[] = L"--autostart";

AutostartState GetAutostart();

// Turns autostart on or off. Packaged and turned off in Windows Settings, only the user can turn it back on
// there: opens Settings > Apps > Startup instead. Packaged and turned on while the portable version also starts
// with Windows, says so and how to turn that off (owner: parent of the message box).
void ToggleAutostart(HWND owner);

// Whether this run was started by autostart: packaged, from the activation kind; portable, from kAutostartArg.
bool StartedAtSignIn(bool autostartArg);
