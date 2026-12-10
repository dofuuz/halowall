#pragma once
#include <windows.h>
#include <functional>

#include "config.h"

// The settings dialog (modeless). Edits apply at once and are written to the file shortly after (only the keys
// that changed); Revert goes back to the settings as they were when the window opened. Moving a slider changes only
// its own key, so a value set in the file outside a slider's range or grid survives.
class SettingsWindow {
public:
    using Preview = std::function<void(const Config&)>;

    // Opens the window, or brings it to the front. `current` is the config in effect.
    void Open(HINSTANCE inst, ConfigFile& file, const Config& current, Preview preview);
    bool IsOpen() const { return hwnd_ != nullptr; }
    HWND Window() const { return hwnd_; }
    bool TryClose();  // false while a message box is open (brought to the front)
    void Close();     // saves pending edits first

    // The file was edited: keys that changed in it replace the edits, other unsaved edits stay. Returns the config
    // to apply.
    Config FileChanged(const Config& loaded);
    void Sync(const Config& applied);  // a tray command changed the config in effect

private:
    static INT_PTR CALLBACK DialogProc(HWND h, UINT m, WPARAM w, LPARAM l);
    INT_PTR Handle(UINT m, WPARAM w, LPARAM l);
    void InitControls();
    void UpdateControls();  // draft_ -> controls
    void UpdateAutostart(); // checkbox <- the current state (may change outside the app)
    void UpdateNvidiaOverlay();  // checkbox <- the driver profile; disabled without an NVIDIA driver
    void SliderMoved(HWND slider);
    void Changed();         // draft_ was edited: apply it, save soon
    bool Save();            // writes pending edits

    HWND hwnd_ = nullptr;
    ConfigFile* file_ = nullptr;
    Preview preview_;
    Config opened_;          // when the window opened: what Revert restores
    Config initial_;         // as saved
    Config draft_;           // as shown
    bool updating_ = false;  // UpdateControls running: ignore the notifications it causes
};
