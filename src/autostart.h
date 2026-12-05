#pragma once

// "Start with Windows". Portable: an HKCU Run value. Packaged (Store): the manifest's StartupTask, since a
// packaged app's registry writes go to a private copy that Windows doesn't read at sign-in.
struct AutostartState {
    bool on = false;
    bool locked = false;  // set by policy: shown, not changeable
};

AutostartState GetAutostart();

// Turns autostart on or off. Packaged and turned off in Windows Settings, only the user can turn it back on
// there: opens Settings > Apps > Startup instead.
void ToggleAutostart();
