// Keeps the NVIDIA overlay (NVIDIA App / GeForce Experience) from taking HaloWall for a game, and turns G-SYNC off for
// it, through a driver profile.
#pragma once
#include <windows.h>
#include <optional>

// Whether the driver profile holding halowall.exe hides it from the overlay and turns G-SYNC off.
// nullopt: no NVIDIA driver (NVAPI).
std::optional<bool> NvidiaOverlayHidden();

// Writes the profile (creates one if needed); needs admin. false on failure.
bool SetNvidiaOverlayHidden(bool hide);

// Runs this exe elevated with --nvidia-overlay hide|default and waits for it. false if declined or failed.
bool SetNvidiaOverlayHiddenElevated(HWND owner, bool hide);

// The command-line switch handled by wWinMain, before anything else.
inline constexpr wchar_t kNvidiaOverlayArg[] = L"--nvidia-overlay";
