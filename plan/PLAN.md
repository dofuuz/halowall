# HaloWall Plan

A desktop wallpaper for Windows that makes the area around each window glow in that window's content colors, like a TV's bias lighting (reference: `plan/example.jpg`).

- Target: Windows 11 x64 (dev machine 10.0.26300, Insider)
- Fixed decisions: black background with only the glow; every visible window is a light source; multi-monitor; C++20 / Win32 / Direct3D 11 / HLSL, CMake + Ninja with the VS2022 MSVC (no runtime, no dependencies beyond the Windows SDK)
- Detailed history of each milestone (measurements, rejected approaches) is in the git log; §7 keeps the lessons

---

## 1. Requirements

1. Draw as the wallpaper: behind the desktop icons, glow hidden under windows (no occlusion handling needed)
2. Follow window moves, resizes and z-order within 1–2 frames; smooth content-color changes
3. Tray: on/off, brightness presets, open settings file, start with Windows, exit
4. Recover from Explorer restarts, display changes and device loss

Resource targets (always running): GPU < 1 ms/frame at 4K, CPU < 1% (0 when idle), memory < 50 MB, **0 fps while the screen is static**.
Measured (4K + 1080p): GPU upload ~0.07 ms, render ~0.10 ms; working set ~49 MB with one monitor (private ~78 MB, ~98 MB with two, see §6).

---

## 2. Architecture

```
main thread: tray, config.ini watch, lock / display-off notifications, monitor layout
   └─ one DisplayWorker thread per monitor (own D3D11 device on the adapter driving it)
        DesktopCapture (DXGI Desktop Duplication; FP16 scRGB in HDR mode) → WindowTracker → Renderer → WallpaperHost (child window + flip swap chain)

Renderer
  upload:  edge samples   full-res frame, 128 window-aligned samples per window → samples [128 × 32 slots]
  render:  EMA            samples → atlas (per-slot blend: fresh 1, frozen 0, otherwise smoothing_ms)
           emit           windows as light sources, 1/8 res + 32-texel margin, front-to-back analytic coverage
           blur           GenerateMips, then a separable Gaussian (σ = 2 texels) on each of 7 levels
           glow           weighted sum of levels (B-spline upsampling), × intensity, tone compression, 1/4 res
           composite      bilinear upscale, sRGB encode, dither → back buffer (B8G8R8A8; 10-bit in HDR mode)
```

Frame loop of a worker:
1. Wait in `AcquireNextFrame`. Windows are enumerated only when a frame arrives (no WinEvent hooks or polling)
2. Window set or rects changed → upload and render
3. Dirty rects touch a window → upload and run a GPU probe (edge samples vs. those behind the last glow, 2/255 threshold, counted by an occlusion query, no readback). Our own wallpaper is part of the capture, so dirty rects alone would feed back into themselves
4. After a change keep rendering at `fps` for 5 × `smoothing_ms` (plus the settle time after moves), then stop

---

## 3. Technical Details

### Wallpaper layer (`wallpaper_host`)
- `SendMessageTimeout(Progman, 0x052C, 0xD, 1)`, then on 24H2+ (Progman has a WorkerW child): `SetParent(Progman)` and place below `SHELLDLL_DefView`. The flip swap chain works without `WS_EX_LAYERED` (verified on 26300)
- Classic path (top-level WorkerW after the `SHELLDLL_DefView` host) is kept but untested
- Explorer restart (`TaskbarCreated`) or a lost window → rebuild that worker

### Window tracking (`window_tracker`)
- Glow sources: visible, not minimized, not cloaked, not tool windows (unless `WS_EX_APPWINDOW`), not click-through or fully transparent layered windows, ≥ 64×64, not shell windows, not in `exclude`. Bounds = `DWMWA_EXTENDED_FRAME_BOUNDS`
- Up to 32 windows (topmost first); each HWND keeps a slot (= atlas row) for its lifetime
- Vanished windows stay as ghosts (last rect, frozen colors) until faded out over `fade_ms`; reappearing windows fade back in. A fading window also lets the windows below it shine through

### Edge sampling (`edge_sample_ps`)
- Per sample: 256 taps on a Fibonacci lattice in a box (2 × sample spacing, at least `inset`, along the edge) × (`inset` … 2·`inset` deep), each tap the linear-light average of 2×2 pixels, kept inside the window
- HDR mode: FP16 scRGB pixels × 80 / SDR white, negatives clipped, highlights above SDR white scaled down to it; the SDR white level and the color mode are polled once a second (a mode change rebuilds the worker)
- All tap positions are whole pixels relative to the window's top-left corner: a window that only moves reads exactly the same pixels, so dragging can't change its colors
- While dragging, the rect queried after a frame is often a few px ahead of where DWM drew the window. Samples of a window that moved within the last 50 ms are therefore not used (colors frozen); the first frame after it settles is resampled

### Bloom (`emit_ps`, `blur_ps`, `glow_ps`)
- The whole window interior emits the color of its nearest edge point (saturation applied there), so the glow is continuous across the edge and light from neighbouring windows blends
- Level weights are fitted on the CPU when `radius`/`falloff` change: non-negative least squares so that a straight edge fades like `1/(1+x²)` or `exp(-x)` over 0–6 radii, weighted toward the dim tail
- Tone compression `c / (1 + k · luma(c))` keeps hue and stops bright windows and overlaps from blowing out
- Small windows glow weaker and shorter (little emitting area; accepted)

### Window Peek
- While Peek runs, `dwm.exe` owns a hidden top-level window of class `LivePreview` (no window attribute marks Peek). The peeked-away windows turn to glass that shows our own glow, so sampling them would feed the glow back into itself
- Each worker loop checks `FindWindowW(L"LivePreview", nullptr)`. Peek counts as on while it exists and for 500 ms after (it is recreated between thumbnails); every window's colors are frozen and thaw with the first upload after that

### Pause, recovery, multi-monitor
- Windows and taskbars cover ≥ 99.5% of a monitor → release that monitor's duplication; re-check the layout at 4 Hz
- Locked session, display off, or turned off → release capture
- `DXGI_ERROR_ACCESS_LOST` → recreate the duplication; device removed / lost window → rebuild the worker (retry every 1 s)
- `WM_DISPLAYCHANGE` → restart all workers; `WM_DPICHANGED`/`WM_SETTINGCHANGE` and a 3 s check compare the layout (rects + DPI) since scaling changes don't reliably reach a hidden window
- `radius` and `inset` scale with each monitor's DPI
- Glow doesn't cross monitor boundaries (a monitor's capture only holds its own windows' colors)

### Known side effects
- See-through windows (acrylic, transparent terminals) can sample our own glow back (feedback); `exclude` works around it
- DRM-protected content is captured black → no glow from that window

---

## 4. Settings (`%APPDATA%\HaloWall\config.ini`, UTF-16, created with comments on first run, applied on save)

| Key | Default | Description |
|---|---|---|
| `enabled` | 1 | On/off |
| `fps` | 60 | Render rate while something changes (at 30 the glow visibly lags drags) |
| `intensity` | 1.0 | Glow strength (tray presets 0.6 / 1.0 / 1.5) |
| `radius` | 140 | Glow spread, px at 100% scaling |
| `falloff` | `inv_square` | `inv_square` / `exp` |
| `inset` | 24 | Sampling depth inside the edge, px at 100% |
| `saturation` | 1.2 | Color saturation boost |
| `compression` | 1.0 | Tone compression of bright light (0 = linear) |
| `smoothing_ms` | 150 | Color smoothing time constant (0 = off) |
| `fade_ms` | 200 | Glow fade when a window appears/disappears (0 = off) |
| `exclude` | (empty) | Process names that never glow, comma-separated |

Start with Windows: HKCU `Run` value `HaloWall` (quoted exe path), toggled from the tray.

---

## 5. Source Layout

```
build.cmd, CMakeLists.txt     # vcvars64 + CMake/Ninja; `build.cmd Release dist` → dist/halowall-<ver>-win64.zip
res/                          # manifest (PerMonitorV2), icon, version resource, end-user README.txt
shaders/                      # compiled by fxc at build time into headers; shared.h = constants shared with C++
src/main.cpp                  # entry, tray, config reload, monitor layout, autostart, --log/--seconds
src/display_worker.*          # per-monitor thread: capture → track → render loop, Peek, pause, fades
src/desktop_capture.*         # Desktop Duplication, D3D11 device, display (HDR) info
src/window_tracker.*          # window enumeration, slots, ghosts, exclusion, desktop-covered test
src/renderer.*                # D3D11 pipeline, level-weight fit, GPU probe, GPU timers
src/wallpaper_host.*          # wallpaper-layer child window
src/config.*                  # INI read, defaults, change watch
tools/make_icon.py            # renders res/app.ico (Pillow + NumPy)
```

---

## 6. Status and Remaining Work

| Stage | Status |
|---|---|
| M0 spikes, M1 MVP, M2 quality, M2.5 bloom, M3 multi-monitor, M3.5 drag flicker | ✅ done |
| M4 distribution (static CRT, icon, portable zip 0.1.0) | 🔶 awaiting a run on another PC (this PC has no Windows Sandbox) |
| M5 behaviour fixes: fade ✅, Window Peek ✅, HDR | 🔶 HDR next |
| M6 product: name ✅ (HaloWall), settings window | ⬜ |

Work one item at a time: finish, verify with the user, commit, then the next.

### M5-3 HDR (next)
- Confirmed (user screenshots): with Windows HDR on, the glow is brighter and less saturated
- Log (`display:` line per monitor build, mean edge-sample luma in `--log`): HDR on → SDR content white 240 nits (SDR mode: 80). Edge samples of the same windows: sRGB luma 37–51 with HDR off, **77–82 with HDR on**: the 8-bit duplication of the HDR desktop maps SDR content brighter (and clips highlights), so the input already differs. The output side (DWM showing our 8-bit SDR glow at 240 nits with the piecewise sRGB curve) likely adds to it
- Steps:
  1. ✅ Capture: in HDR mode duplicate as FP16 scRGB, scale by 80 / SDR white, clip negatives, scale highlights above SDR white down to it. HDR on/off and SDR white are polled once a second
     - Six static solid-color windows, SDR white 240 nits: HDR samples equal the SDR ones within 0.02 of 255. User: saturation better, color holds while the SDR brightness slider moves, HDR video glows well, HDR on/off switches smoothly; glow still brighter than in SDR mode (step 2)
     - The 8-bit mapping that caused the problem, seen in one leftover frame while HDR was switched off: gray 128 → 165, red 200,40,40 → 255,16,16
  2. ✅ Output: `composite_ps` pre-compensates for DWM's piecewise sRGB decoding (`LinearToSrgb(pow(srgb, 2.2))`) into a 10-bit sRGB swap chain, dithered by 1/255 before the curve and 1/1023 after
     - User: closer to SDR mode with the curve; FP16 and this look about the same on screen. The first version (10-bit, dither only 1/1023) showed banding; FP16 scRGB did not
     - Why not FP16 scRGB (the planned one): GPU memory 283 vs 202 MB and render 0.22 vs 0.11 ms, brightness slider lag, and Win+PrintScreen saves its glow 3× too bright (240 / 80). On screen both give the same light (within 0.02% over 8931 points); step 1 only gives the dim tail 1.5–3.8× too bright
  3. Saturation: HDR mode shows sRGB colors accurately, SDR mode on a wide-gamut panel stretches them; decide with the user whether to match that

### M6 settings window
- Native Win32 dialog in English (trackbars, combo boxes, edit for `exclude`; comctl32 v6), opened from the tray. Changes apply live through the existing hot reload; OK/Apply saves, Cancel restores. Covers every config key

### Known items
- Memory with two monitors exceeds the target (private ~98 MB): each monitor has its own D3D11 device. Sharing one device per adapter needs a multithreaded device/context design
- Not implemented: battery-saver fps cap

---

## 7. Decisions and Lessons

- **Capture**: Desktop Duplication (one stream per monitor, built-in change detection, no capture border) over Windows.Graphics.Capture. Sampling what is actually visible is enough because the glow only shows on visible desktop
- **Glow model**: the first version (nearest-edge SDF per pixel at 1/4 res) gave ray/seam patterns and a dark band at window edges → replaced by bloom
- **Drag flicker** had three causes, fixed in order: sampling a fixed-grid mip (texels moved relative to content), averaging in sRGB before linearizing, and the rect running ahead of the drawn frame (→ 50 ms freeze). Motion-aware smoothing was tried and removed once colors froze during moves
- **Window Peek**: a capture fingerprint of our own dithered output was tried and dropped (peeked windows are tinted glass and never match). Freeze only; a fade-out mode was removed (user decision)
- **Name**: HaloWall; the former name was too close to Philips' "Ambilight" trademark. Internal `AMBI_*` prefixes stay
- **Distribution**: portable zip only, no installer (settings live in `%APPDATA%`, autostart is a tray toggle); static CRT, exe depends on system DLLs only
- **Risk**: the wallpaper attach depends on undocumented Explorer window structure, which may change in Insider builds; the attach code is isolated in `wallpaper_host` and logs its mode
