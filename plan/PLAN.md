# HaloWall Plan

A desktop wallpaper for Windows that makes the area around each window glow in that window's content colors, like a TV's bias lighting (reference: `plan/example.jpg`).

- Target: Windows 10 2004 (19041) or later and Windows 11, x64 (dev machine 10.0.26300, Insider; no Windows 10 test PC)
- Fixed decisions: black background with only the glow; every visible window is a light source; multi-monitor; C++20 / Win32 / Direct3D 11 / HLSL, CMake + Ninja with the VS2022 MSVC (no runtime, no dependencies beyond the Windows SDK)
- History of each milestone (measurements, rejected approaches) is in the git log; §7 keeps the decisions and lessons

---

## 1. Requirements

1. Draw as the wallpaper: behind the desktop icons, glow hidden under windows (no occlusion handling needed)
2. Follow window moves, resizes and z-order within 1–2 frames; smooth content-color changes
3. Tray: settings window, on/off, brightness presets, open settings file, start with Windows, exit
4. Recover from Explorer restarts, display changes and device loss

Resource targets (always running): GPU < 1 ms/frame at 4K, CPU < 1% (0 when idle), memory < 50 MB, **0 fps while the screen is static**.
Measured 2026-12-08: RTX 5070 Ti at 4K upload ~0.06 ms, render ~0.04 ms; Intel N100 at 2560×1600 HaloWall ~11% GPU while rendering (DWM ~60%). Working set ~49 MB with one monitor (private ~78 MB, ~98 MB with two, see §6).

---

## 2. Architecture

```
main thread: tray, config.ini watch, lock / display-off notifications, monitor layout
   └─ one DisplayWorker thread per monitor (own D3D11 device on the adapter driving it)
        DesktopCapture (DXGI Desktop Duplication; FP16 scRGB in HDR mode) → WindowTracker → Renderer → WallpaperHost (child window + flip swap chain)

Renderer
  upload:  content        full-res frame averaged per 8×8 px inside windows (see-through pixels dropped) → content [1/8 res + margin]
  render:  EMA            content → smoothed content, per texel (blend of its topmost window: fresh/moving as is, frozen 0, otherwise `smoothing_ms`)
           emit           windows as light sources (their content, tone compression, × intensity), 1/8 res + 32-texel margin, front-to-back analytic coverage
           blur           levels filtered down [1 3 3 1] (`down_ps`), then a separable Gaussian (σ = 2 texels) on each level the weights use
           glow           weighted sum of levels (B-spline upsampling), 1/4 res
           composite      bilinear upscale, sRGB encode, dither → back buffer at 1/2 res (B8G8R8A8; 10-bit in HDR mode), scaled up by DWM
```

Frame loop of a worker:
1. Idle: wait in `AcquireNextFrame` for a desktop change. Rendering: one step per render on the due-time grid (a
   high-resolution timer wakes the worker): take the latest accumulated frame if there is one (`Acquire(0)`), enumerate
   the windows (no WinEvent hooks), upload, render. Frames are released right after the upload
2. Window set or rects changed → render; uploaded at the next captured frame (at once for a new window, dark until then)
3. Dirty rects touch a window → upload (only those rects if the windows haven't changed) and run a GPU probe (the
   content texture's 64×64 px blocks vs. those behind the last glow, 2/255 threshold, counted by an occlusion query,
   no readback). Our own wallpaper is part of the capture, so dirty rects alone would feed back into themselves; the
   coarse blocks let a blinking caret pass
4. After a change keep rendering at `fps` (due times on their own grid; colors and fades follow elapsed time) for
   5 × `smoothing_ms` (plus the settle time after moves), then stop

---

## 3. Technical Details

### Wallpaper layer (`wallpaper_host`)
- `SendMessageTimeout(Progman, 0x052C, 0xD, 1)`, then on 24H2+ (Progman has a WorkerW child): `SetParent(Progman)` and place below `SHELLDLL_DefView`. The flip swap chain works without `WS_EX_LAYERED` (verified on 26300)
- Classic path (top-level WorkerW after the `SHELLDLL_DefView` host, Windows 10 and 11 before 24H2) is kept; attach and capture run in CI (Windows Server 2022, software rendering), which also saves a screenshot to check by eye
- Explorer restart (`TaskbarCreated`) or a lost window → rebuild that worker

### Window tracking (`window_tracker`)
- Glow sources: visible, not minimized, not cloaked, not tool windows (unless `WS_EX_APPWINDOW`), not click-through or fully transparent layered windows, ≥ 64×64, not shell windows, not in `exclude`. Bounds = `DWMWA_EXTENDED_FRAME_BOUNDS`
- Up to 32 windows (topmost first); each HWND keeps a slot for its lifetime
- Vanished windows stay as ghosts (last rect, frozen colors) until faded out over `fade_ms`; reappearing windows fade back in. A fading window also lets the windows below it shine through

### Window content (`content_ps`, `content_ema_ps`, `content_diff_ps`)
- Every emission texel (8×8 px) averages, in linear light, the pixels that lie inside some window, outside the band of `inset` px along its edges (title bars, scroll bars; the topmost window at a pixel decides), and don't show our wallpaper; alpha = their share of the texel. Texels are on the screen grid, emission-sized (1/8 res + margin). Inside a window one bilinear tap per 2×2 px (averaged in sRGB: 0.2% off on text), per pixel on window borders
- Uploads redo only the dirty rects (scissor) when the windows and the frame format match the last upload; the probe averages 8×8-texel blocks of the content texture
- Smoothing per texel (ping-pong): the topmost window there picks the blend; alpha stores which window that was, and a texel that now belongs to another window takes the new color as is. A texel without valid pixels keeps its color
- `emit_ps` lights the whole window with its inner part (without the band) stretched over it: each texel reads the same place relative to the window in the inner rect as of the last upload (renders without a new frame use the new rect for the light, the old one for the content), bilinear between the centers of the texels that rect touches, clamped into its on-screen part (parts off the screen extend the nearest content)
- HDR mode: FP16 scRGB pixels × 80 / SDR white, negatives clipped, highlights above SDR white scaled down to it; the SDR white level and the color mode are polled once a second (a mode change rebuilds the worker)
- Pixels that match the last rendered glow (within 3/255 sRGB) show our wallpaper through the window (not drawn yet,
  fully transparent areas) and are dropped; a texel with none left keeps its color (fresh windows: black)
- A window that moved within the last 50 ms takes its new colors as they are (its content moves with it; smoothing
  would smear the old position's colors); the first frame after it settles is uploaded again (the rect queried while
  dragging is often a few px ahead of where DWM drew it)

### Bloom (`emit_ps`, `down_ps`, `blur_ps`, `glow_ps`)
- The whole window interior emits its own content (saturation applied there), so light from neighbouring windows blends
- Each level is the one above it filtered [1 3 3 1] / 8 per axis (4 bilinear taps), not a 2×2 average (see §7); only the levels with weight are blurred (usually 2: levels 3, 4 at radius 140)
- Level weights are fitted on the CPU when `radius` changes: non-negative least squares so that a straight edge fades like `1/(1+x²)` (inverse square), cut smoothly to 0 between 2.5 and 4 radii (fitted over 0–6 radii), weighted toward the dim tail
- Tone compression of each window's color before the blur, `c · (1 + 0.18k) / (1 + k · luma(c))` with k = 2^`compression` − 1: evens brightness out toward middle gray, keeps hue, and scales the whole glow, tail included (compressing after the blur only dimmed the bright core, not the reach)
- Small windows glow weaker and shorter (little emitting area; accepted)

### Window Peek and Snap Layouts
- While Peek runs, `dwm.exe` owns a hidden top-level window of class `LivePreview` (no window attribute marks Peek). The peeked-away windows turn to glass that shows our own glow, so sampling them would feed the glow back into itself
- Each worker loop checks `FindWindowW(L"LivePreview", nullptr)`. Peek counts as on while it exists and for 500 ms after (it is recreated between thumbnails); every window's colors are frozen and thaw with the first upload after that
- Snap Layouts bar (a window dragged to the top edge) and Snap Assist: their acrylic and the zone previews blur our glow into the windows under them, the same feedback. `explorer.exe` shows them in `XamlExplorerHostIslandWindow` windows (measured 2026-12-04, Windows 11 26300). Every drag shows a small hint at the top in a visible, topmost one (2560×360 at the top of a 4K screen); when the cursor reaches the top edge and the bar opens, that window loses `WS_EX_TOPMOST`. Snap Assist is visible and not topmost too; hidden or cloaked ones are always there. A visible, uncloaked, non-topmost one counts as Peek, with the same hold, so plain drags don't freeze the other windows

### HDR
- Capture: see window content. An 8-bit duplication of an HDR desktop maps SDR content brighter and clips it (gray 128 → 165, red 200,40,40 → 255,16,16); FP16 samples equal SDR-mode ones within 0.02/255 (static solid-color windows)
- Output: DWM decodes our sRGB back buffer with the piecewise sRGB curve, an SDR monitor shows it with ~2.2 gamma, so the dim tail looked lifted. `composite_ps` writes `LinearToSrgb(pow(srgb, 2.2))` to a 10-bit sRGB swap chain, dithered by 1/255 before the curve and 1/1023 after
- Saturation is not adjusted: in HDR mode the glow and the windows look alike (user); how SDR mode may stretch colors on a wide-gamut panel is not reproduced

### Settings window (`settings_window`)
- Modeless Win32 dialog (English, comctl32 v6, one page with groups), opened from the tray menu or by a double-click. Covers every config key
- Edits are previewed in memory; OK/Apply write only the keys that changed, Cancel/Esc restore; closing the window or tray Exit with unapplied edits asks (Yes/No/Cancel). A slider changes only its own key, so file values outside its range or grid survive
- File edits while it is open are merged: keys that changed in the file win, other unsaved edits stay. An empty or missing file is ignored (editors truncate it before writing; the write that follows signals again). Tray commands update it too. "Defaults" leaves on/off and `exclude`

### Pause, recovery, multi-monitor
- Windows and taskbars cover ≥ 99.5% of a monitor → release that monitor's duplication; re-check the layout at 4 Hz
- Locked session, display off, or turned off → release capture
- `DXGI_ERROR_ACCESS_LOST` → recreate the duplication; device removed / lost window → rebuild the worker (retry every 1 s)
- `WM_DISPLAYCHANGE` → restart all workers; `WM_DPICHANGED`/`WM_SETTINGCHANGE` and a 3 s check compare the layout (rects + DPI) since scaling changes don't reliably reach a hidden window
- `radius` scales with each monitor's DPI
- Glow doesn't cross monitor boundaries (a monitor's capture only holds its own windows' colors)

### Known side effects
- See-through windows (acrylic, transparent terminals) can capture our own glow back (feedback); fully see-through
  parts are detected (M10), and for the rest, or a glow that drifts while the content changes, `exclude` works around it
- DRM-protected content is captured black → no glow from that window

---

## 4. Settings (`%APPDATA%\HaloWall\config.ini`, UTF-16, created with comments on first run, applied on save)

| Key | Default | Description |
|---|---|---|
| `enabled` | 1 | On/off |
| `fps` | 60 | Render rate while something changes, at most the refresh rate (at 30 the glow visibly lags drags) |
| `intensity` | 1.0 | Glow strength (tray presets 0.6 / 1.0 / 1.5) |
| `radius` | 140 | Glow spread, px at 100% scaling |
| `inset` | 24 | Band along window edges left out of the colors (title bar, scroll bars), px at 100% scaling (0 = none); the inner part is stretched over the band |
| `saturation` | 1.2 | Color saturation boost |
| `compression` | 1.0 | Tone compression of window colors, 0–6: k = 2^value − 1 (0 = linear) |
| `smoothing_ms` | 150 | Color smoothing time constant (0 = off) |
| `fade_ms` | 200 | Glow fade when a window appears/disappears (0 = off) |
| `exclude` | (empty) | Process names that never glow, comma-separated |

Start with Windows, toggled from the tray: portable copy HKCU `Run` value `HaloWall` (quoted exe path); Store copy its `StartupTask`. The Store copy keeps its own config and imports the portable one on first run.

---

## 5. Source Layout

```
build.cmd, CMakeLists.txt     # vcvars64 + CMake/Ninja; `build.cmd Release dist` → zip; target `package` → Store msix
.github/                      # CI (build, smoke test, screenshot of the classic attach path), release workflow, privacy policy
res/                          # manifest (PerMonitorV2), icon, version resource, end-user README.txt, Store manifest + logos
shaders/                      # compiled by fxc at build time into headers; shared.h = constants shared with C++
src/main.cpp                  # entry, tray, config reload, monitor layout, autostart, --log/--seconds
src/display_worker.*          # per-monitor thread: capture → track → render loop, Peek, pause, fades
src/desktop_capture.*         # Desktop Duplication, D3D11 device, display (HDR) info
src/window_tracker.*          # window enumeration, slots, ghosts, exclusion, desktop-covered test
src/renderer.*                # D3D11 pipeline, level-weight fit, GPU probe, GPU timers
src/wallpaper_host.*          # wallpaper-layer child window
src/settings_window.*         # settings dialog (template in res/app.rc.in, IDs in src/resource.h)
src/config.*                  # INI read, defaults, change watch
tools/make_icon.py            # renders res/app.ico (Pillow + NumPy)
tools/glow_probe.py           # glow of a moved / dragged test window from screenshots (scan, drag, profile; --axis, --color dark)
tools/glow_model.py           # 1D model of the glow pipeline: position dependence of mips / content reads
tools/remote/                 # remote bench on a test PC (bench.py, agent.ps1, setup_target.ps1)
```

---

## 6. Status and Remaining Work

Work one item at a time: plan here, build, verify with the user, commit, then the next.

| Stage | Status |
|---|---|
| M0-M3.5 spikes, MVP, bloom, multi-monitor, drag flicker | ✅ |
| M4 distribution (static CRT, icon, portable zip) | ✅ ran on the N100 |
| M5 fade, Window Peek, HDR; M6 name, settings window | ✅ |
| M7 release: CI/CD, signing, Microsoft Store | 🔶 MIT, CI done; Store msix builds and runs packaged; next: msix job in release.yml and first Store submission; signing (SignPath) postponed |
| M8 low-end GPUs (N100); render loop; low-fps drags | ✅ |
| M9-M12 edge sampling era (drags across monitors, see-through windows, geometry, tone compression) | ✅ edge sampling replaced in M15; M10 and M12 carried over |
| M13 / M14 experiments: whole-window content / per-window WGC capture | ✅ M13 adopted in M15; ⏸ M14 deferred (§7) |
| M15 whole windows as the light source, Windows 10 2004+ | ✅ user checked by eye 2026-12-08 (Window Peek, Snap Layouts, drag onto another monitor, see-through windows, HDR) |
| M16 band along window edges (`inset`) left out, inner part stretched | ✅ default 24 kept (not decided vs. a value covering whole title bars) |
| M17 experiment: glass look (dispersion, refraction, lens rim) | ❌ rejected by the user, nothing kept |
| M18 glow following the grid in drags (tent downsample, bilinear content read) | ✅ |

### Open items
- Drag lag: the leading / trailing glow of a dragged window wavers (~2 rms sRGB at 600 px/s) and sits where the window
  was at the last render: the capture lags the rect by 1-2 frames. WGC (M14) would fix it
- See-through detection (M10 "hold"): dark windows close to their own glow can be misread as see-through, and a
  glow that changes while the capture lags lets see-through pixels through (colors drift). A real fix remembers per
  texel the last captured color and glow (state textures). Workaround: `exclude`
- N100 GPU, untried ideas: swap chain at 1/4 res (1/2 cut HaloWall 19 → 12% in M8); why PresentMon shows DWM at
  0-6 fps with HaloWall on under 26300 (60 with it off); a swap chain format / alpha mode DWM can put on an overlay
  plane; a lower render rate while dragging (needs a user decision)
- Brightness-dependent spread (dim glows reach less far than bright ones even after M12 compression): mix short and
  long level weights by luma; untried
- Memory with two monitors exceeds the target (private ~98 MB): each monitor has its own D3D11 device; sharing one per
  adapter needs a multithreaded device / context design
- Not implemented: battery-saver fps cap
- Switching HDR off can let a few 8-bit frames of the still-HDR desktop through before the rebuild (wrong colors for a
  moment; user saw no flicker)

---

## 7. Decisions and Lessons

Product and platform
- **Capture**: Desktop Duplication (one stream per monitor, built-in change detection, no capture border). WGC per
  window (M14 spike, 2026-12-07) fixes feedback and drag lag and costs less on 24H2+ with `ReportAndRender`, but its
  useful options need Windows 11 24H2 → deferred until Windows 10 is out of all servicing (user decision). On 23H2
  every WGC session gets a frame on every composition
- **Light source**: each window's whole content (M15), not samples along its edges; a change inside a window renders
  (accepted). Support: Windows 10 2004+ (no version check; everything newer fails soft)
- **Name**: HaloWall; the former name was too close to Philips' "Ambilight" trademark. Internal `AMBI_*` prefixes stay
- **Distribution**: portable zip (no installer; settings in `%APPDATA%`, autostart a tray toggle; static CRT, system
  DLLs only) and the Microsoft Store; free only
- **Risk**: the wallpaper attach depends on undocumented Explorer window structure, which may change in Insider builds;
  the attach code is isolated in `wallpaper_host` and logs its mode

Glow
- **Glow model**: the first version (nearest-edge SDF per pixel at 1/4 res) gave ray / seam patterns and a dark band at
  window edges → bloom
- **Shift-variant sampling** shows as glow that changes with the window's position: sampling a fixed-grid mip (old
  drag flicker), 2×2-averaged mips (text lines in a vertical drag aliased into slow beats, p-p ~4.5/255 → 0.5 with
  the tent, M18), a nearest read of the stretched content (M18). Check with `glow_probe.py scan` and `glow_model.py`.
  A Gaussian pyramid worked as well as the tent but blurred every level (GPU), and shifted the falloff
- **Tone compression** before the blur, anchored at middle gray (M12): compressing after the blur only dimmed the core,
  not the reach; blurring in a gamma space doesn't change the reach either
- **Edge band** (M16): variants compared were a dark band (weaker, smaller glow), the nearest inner color smeared over
  it, the inner strip moved outward (repeating patterns) and the inner part stretched (chosen)
- **HDR output**: FP16 scRGB was built and dropped (same light, more memory and GPU, brightness-slider lag,
  Win+PrintScreen 3× too bright); 10-bit with only 1/1023 dither showed banding
- **Rejected looks**: glass (M17: dispersion, refraction, lens rim)

Moving windows and timing
- A moving window takes its new colors as they are (content moves with it); smoothing smears the old position's
  colors, a freeze kept wrong colors after a drag onto another monitor (M9)
- Renders without a new frame must read content from the rect of the last upload, or the side facing the motion dips
- The render rate is capped at the refresh rate (above it the present queue adds a frame of lag), windows are tracked
  right before each render, and the captured frame is released right after the upload (held frames hid updates)
- At low fps the leading / trailing glow is a sawtooth at the render rate (visible at 15 fps)

Feedback (our wallpaper is in the capture)
- **Window Peek**: detected by DWM's hidden `LivePreview` window, colors frozen; a capture fingerprint of our own output
  was tried and dropped (peeked windows are tinted glass). Snap Layouts the same way (§3)
- **See-through pixels** (M10): "hold" kept; counting them as black flickered on dark windows (~200 ms cycle)
- **Change detection**: dirty rects alone would feed back, so a GPU probe compares 64×64 px blocks with what the last
  glow was made from; mips for it were too slow on the N100 (`GenerateMips` 0.6 → 1.3-1.9 ms)

Cost (N100: DWM, not our shaders, dominates GPU)
- Done: swap chain at 1/2 res, skip zero-weight levels, one bilinear tap per 2×2 px inside windows, dirty-rect uploads
- Closed by the user: partial presents (seam risk at a fixed cut) and 30 fps when only colors change; a 50 ms sampling
  limit on slow GPUs was built and removed for a simpler loop
- No effect or worse: blt swap chain, releasing the frame only before the next acquire

Testing
- HaloWall allows one instance (mutex): test scripts stop every `halowall*` and check the launched one is alive
- GPU % on the N100 depends on the clock and on DWM: compare runs of the same day, look at HaloWall's share
