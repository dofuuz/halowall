#pragma once
#include <windows.h>
#include <array>
#include <string>
#include <unordered_map>
#include <vector>
#include "shared.h"

struct WindowSlot {
    HWND hwnd = nullptr;  // nullptr = empty slot
    RECT rect{};          // visible bounds (DWM extended frame), screen px
    int z = 0;            // stacking position among tracked windows, 0 = topmost
    bool fresh = false;   // newly assigned: edge colors must not be blended with the slot's old contents
    ULONGLONG movedAt = 0;  // GetTickCount64() of the last move or resize (0 = never)
    bool gone = false;      // closed/minimized/hidden: kept as a ghost (last rect, frozen colors) while it fades out
    bool seeThrough = false;  // shows our own glow through it (e.g. Window Peek): treated as hidden
    float presence = 0;     // 0..1, animated toward Visible() ? 1 : 0 (fade in/out)

    bool Visible() const { return hwnd && !gone && !seeThrough; }
};

// Visible top-level windows, each pinned to a stable slot (= edge atlas row) for as long as it lives.
class WindowTracker {
public:
    using Slots = std::array<WindowSlot, AMBI_MAX_WINDOWS>;

    // Re-enumerates windows touching `area`. Returns true if any window appeared, vanished, moved or restacked.
    // Vanished windows stay as ghosts (gone) until ReleaseFaded() finds them faded out.
    bool Update(const RECT& area);
    void MarkRendered();  // clears fresh
    const Slots& Get() const { return slots_; }
    Slots& GetMutable() { return slots_; }  // presence and see-through state
    void ReleaseFaded();
    int Count() const;  // windows that are not ghosts

    void SetExclude(const std::vector<std::wstring>& processNames);

    // False when windows and taskbars leave (almost) nothing of `area` visible,
    // e.g. a maximized or fullscreen app: nothing to light up, so capturing can stop.
    bool DesktopVisible(const RECT& area) const;

private:
    static BOOL CALLBACK EnumProc(HWND h, LPARAM lp);
    bool IsExcluded(HWND h);

    Slots slots_{};
    std::vector<std::wstring> exclude_;
    std::unordered_map<DWORD, bool> excludedPids_;
};
