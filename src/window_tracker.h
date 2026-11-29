#pragma once
#include <windows.h>
#include <array>
#include "shared.h"

struct WindowSlot {
    HWND hwnd = nullptr;  // nullptr = empty slot
    RECT rect{};          // visible bounds (DWM extended frame), screen px
    bool fresh = false;   // newly assigned: edge colors must not be blended with the slot's old contents
};

// Visible top-level windows, each pinned to a stable slot (= edge atlas row) for as long as it lives.
class WindowTracker {
public:
    using Slots = std::array<WindowSlot, AMBI_MAX_WINDOWS>;

    // Re-enumerates windows touching `area`. Returns true if any window appeared, vanished or moved.
    bool Update(const RECT& area);
    void ClearFresh();
    const Slots& Get() const { return slots_; }
    int Count() const;

private:
    Slots slots_{};
};
