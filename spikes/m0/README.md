# M0 Spikes

Throwaway verification code. The real implementation (M1) lives in a separate `src/`.

## Build / Run
```powershell
.\spikes\m0\build.cmd                                   # VS2022 MSVC (vcvars64) + bundled CMake/Ninja
.\spikes\m0\build\spike_wallpaper.exe --seconds 20      # [--gdi] [--layered]
.\spikes\m0\build\spike_capture.exe --seconds 8 --out capture.png
```

## Results (2026-11-29, Windows 10.0.26300, RTX 5070 Ti, 3840×2160 single monitor)

### #1 Wallpaper attach — passed
- Window structure after `0x052C`: **the 24H2+ layout** (top-level WorkerW is not used)
  ```
  Progman (ex=0x00200080: WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW)
    ├ SHELLDLL_DefView → SysListView32   (icons)
    ├ ← our window goes here (SetParent(Progman) + SetWindowPos(insertAfter=DefView))
    └ WorkerW (new, visible, full screen) (wallpaper)
  ```
- A D3D11 flip-discard swap chain works on the child window, **without needing `WS_EX_LAYERED`**
- Presented at 59.9 fps; desktop icons draw correctly on top
- Desktop pixel (2000,300): spike off (0,0,0) → spike on (0,91,100) (matches the animated color)
- After the process exits, the original wallpaper comes back immediately (no leftover image)

### #2 Desktop Duplication — passed
- `IDXGIOutput5::DuplicateOutput1(B8G8R8A8)` succeeded, 3840×2160, GPU memory (not system memory)
- Device created on the adapter that owns the output (NVIDIA) with no issues
- **Our wallpaper window is included in the capture** → it can be sampled; translucent windows may feed it back (PLAN §5.6)
- Content frames are 67–77 fps (a video was playing during the test, so the screen kept changing)

### Not verified (carried to M1/M2)
- 0 fps at idle (no frames when the screen doesn't change): the test environment had a playing video, so not confirmed
- Reattach after an Explorer restart (`TaskbarCreated`)
- The classic (pre-24H2) path: the code exists but there is no environment to test it
