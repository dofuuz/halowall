#pragma once
#include <windows.h>

// Owns a child window placed between the desktop icons and the wallpaper.
class WallpaperHost {
public:
    bool Attach(const RECT& screenRect);  // screenRect: area to cover, in screen px
    void Show(bool visible);
    void Detach();
    HWND Window() const { return hwnd_; }
    const char* Mode() const { return mode_; }

private:
    HWND hwnd_ = nullptr;
    HWND parent_ = nullptr;
    const char* mode_ = "none";
};
