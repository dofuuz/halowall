# HaloWall Plan

A desktop wallpaper for Windows that makes the area around each window glow in that window's content colors, like a TV's bias lighting (reference: `plan/example.jpg`).

- Target: Windows 10 2004 (19041) or later and Windows 11, x64 (dev machine 10.0.26300, Insider; no Windows 10 test PC)
- Fixed decisions: black background with only the glow; every visible window is a light source; multi-monitor; C++20 / Win32 / Direct3D 11 / HLSL, CMake + Ninja with the VS2022 MSVC (no runtime, no dependencies beyond the Windows SDK)
- Detailed history of each milestone (measurements, rejected approaches) is in the git log; §7 keeps the lessons

---

## 1. Requirements

1. Draw as the wallpaper: behind the desktop icons, glow hidden under windows (no occlusion handling needed)
2. Follow window moves, resizes and z-order within 1–2 frames; smooth content-color changes
3. Tray: settings window, on/off, brightness presets, open settings file, start with Windows, exit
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
- `emit_ps` lights the whole window with its inner part (without the band) stretched over it: each texel reads the same place relative to the window in the inner rect as of the last upload, bilinear between the centers of the texels that rect touches (a nearest read jumped a texel as the stretch moved against the grid: M18), clamped into its on-screen part (parts off the screen extend the nearest content)
- HDR mode: FP16 scRGB pixels × 80 / SDR white, negatives clipped, highlights above SDR white scaled down to it; the SDR white level and the color mode are polled once a second (a mode change rebuilds the worker)
- Pixels that match the last rendered glow (within 3/255 sRGB) show our wallpaper through the window (not drawn yet,
  fully transparent areas) and are dropped; a texel with none left keeps its color (fresh windows: black)
- A window that moved within the last 50 ms takes its new colors as they are (its content moves with it; smoothing
  would smear the old position's colors); the first frame after it settles is uploaded again (the rect queried while
  dragging is often a few px ahead of where DWM drew it)

### Bloom (`emit_ps`, `down_ps`, `blur_ps`, `glow_ps`)
- The whole window interior emits its own content (saturation applied there), so light from neighbouring windows blends
- Each level is the one above it filtered [1 3 3 1] / 8 per axis (4 bilinear taps), not a 2×2 average: fine patterns across a moving window (text lines in a vertical drag) aliased into the coarse levels and made the glow rise and fall with the window's position (M18)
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
src/settings_window.*         # settings dialog (template in res/app.rc.in, IDs in src/resource.h)
src/config.*                  # INI read, defaults, change watch
tools/make_icon.py            # renders res/app.ico (Pillow + NumPy)
tools/glow_probe.py           # glow steadiness of a dragged test window, from screenshots
tools/remote/                 # remote bench on a test PC (bench.py, agent.ps1, setup_target.ps1)
```

---

## 6. Status and Remaining Work

| Stage | Status |
|---|---|
| M0 spikes, M1 MVP, M2 quality, M2.5 bloom, M3 multi-monitor, M3.5 drag flicker | ✅ done |
| M4 distribution (static CRT, icon, portable zip 0.2.1) | 🔶 zip built 2026-12-03 with M5 and M6; awaiting a run on another PC (this PC has no Windows Sandbox) |
| M5 behaviour fixes: fade, Window Peek, HDR | ✅ done |
| M6 product: name (HaloWall), settings window | ✅ done |
| M7 release: CI/CD, signing, Microsoft Store | 🔶 public under MIT, CI done; release workflow next |
| M8 low-end GPUs (Intel N100) | ✅ done 2026-12-03; see below |
| M9 glow of a window dragged to another monitor | ✅ done 2026-12-05; see below |
| M10 windows that show our wallpaper through | ✅ done 2026-12-05 (hold); see below |
| M11 edge sampling geometry: corners, small windows | ✅ done 2026-12-05; see below |
| M12 tone compression of window colors | ✅ done 2026-12-05; see below |
| M13 experiment: whole window content as the light source | ✅ measured 2026-12-07 (branch `exp/content-source`); adopted in M15 |
| M14 spike: per-window capture (WGC) | ⏸ measured 2026-12-07 (branch `exp/wgc-spike`); deferred until Windows 10 is out of servicing |
| M15 whole windows as the light source, Windows 10 and 11 | 🔶 steps 1-8 done 2026-12-08 on branch `content-glow`; awaiting the user's checks by eye (see step 7) |
| M16 window edge band (title bar, scroll bars) left out of the light source | ✅ done 2026-12-08 (variant D: inner part stretched); next: drag flicker of the stretched read (see M16) |

Work one item at a time: finish, verify with the user, commit, then the next.

### M8: low-end GPUs
Test PC: Intel N100 (UHD Graphics), one 4K 60 Hz SDR monitor at 150%, Windows 11 22631, driven by `tools/remote/bench.py`
(`setup_target.ps1` prepares a PC; connection data stays in the uncommitted `tools/remote/local/`).

Baseline (4 test windows, default settings; GPU % depends on the clock, so small differences mean little):

| Scene | HaloWall | HaloWall fps | DWM fps | GPU total | GPU HaloWall | GPU DWM |
|---|---|---|---|---|---|---|
| idle | off / on | 0 | 0 | 0% | 0% | 0% |
| drag | off / on | – / 38 | 60 / 43 | 14 / 91% | – / 19% | 14 / 72% |
| edge colors change | off / on | – / 38 | 60 / 41 | 17 / 93% | – / 19% | 7 / 70% |
| only a window's center changes | off / on | – / 0 | 60 / 60 | 5 / 17% | – / 11% | 2 / 4% |

Upload ~0.6 ms, render ~4.5-5 ms, DWM ~17 ms per composed frame (over a 60 Hz frame). Experiments, drag scene:
- Capture without rendering: DWM 31%. Rendering without capture: 35%. Both: 72%
- No effect: releasing the frame only before the next acquire; blt swap chain (no overlay plane; worse)
- Swap chain at 1/2 res: HaloWall 19 → 12%, DWM unchanged. Sampling at 20 Hz: DWM 72 → 64%. Both: total 72%
- `fps=30` → 23 fps, total 68%; `fps=15` → 14 fps, total 54%. The real rate falls short of the setting

Partial presents (experiment, 2026-12-03; `FLIP_SEQUENTIAL` + `Present1`; the changing window was hard-coded):

| Variant (drag / color) | HaloWall fps | DWM fps | GPU total | GPU DWM |
|---|---|---|---|---|
| full dirty rect (control) | 39 / 39 | 43 / 41 | 90 / 94% | 71 / 70% |
| 64×64 px (lower bound) | 43 / 46 | 60 / 60 | 61 / 63% | 34 / 23% |
| changed window + 840 px | 42 / 43 | 60 / 60 | 64 / 71% | 42 / 40% |
| + 840 px, 1/2 res, sampling at 20 Hz, window interiors cut out | 35 / 35 | 60 / 60 | 49 / 61% | 36 / 36% |
| + 420 px, whole screen every 4th frame | 41 / 40 | 52 / 50 | 68 / 70% | 46 / 43% |
| the same, 1/2 res, 20 Hz, no zero-weight levels | 35 / 35 | 52 / 52 | 48 / 51% | 39 / 37% |

- Works: DWM is back at 60 fps. Cutting window interiors out of the dirty region doesn't help
- Not shippable as is: 4 radii (840 px) from a bright window's edge the glow is still ~25/255 (R = 210), 6 radii ~4/255,
  so a fixed cut can leave a visible seam. The test windows were small enough for the rect to stay well below the screen;
  bigger or several changing windows gain less. Whole screen every 4th frame: far glow up to ~4 frames stale, not judged by eye
- Content changes don't tell which window changed yet (the probe counts over all windows)
- Blur runs on all 7 levels, though the fit gives weight 0 to most (R = 210: levels 4 and 5 only). Skipping those:
  render ~4.5-5 → ~3.7 ms, with 1/2 res ~1.8 ms (one skip-only drag GPU % reading, 53%, is an unexplained outlier)

Steps 2-4. One 6 s run each, drag / color:

| Build | HaloWall fps | DWM fps | GPU total | GPU HaloWall | GPU DWM | center scene: GPU total |
|---|---|---|---|---|---|---|
| before | 34 / 37 | 43 / 41 | 84 / 91% | 17 / 18% | 66 / 68% | 18% |
| 2 | 40 / 39 | 45 / 41 | 89 / 91% | 17 / 16% | 72 / 70% | 18% |
| 2+3 | 38 / 39 | 43 / 40 | 79 / 80% | 9 / 9% | 70 / 67% | 18% |
| 2+4 | 43 / 40 | 47 / 43 | 89 / 89% | 18 / 16% | 71 / 68% | 6% |
| 2+3+4 | 51 / 49 | 55 / 50 | 89 / 86% | 11 / 10% | 78 / 71% | 6% |

- Static picture against "before" (screenshots, icons and taskbar left out): 2 and 4 identical, 3 differs by at most 2/255
- 4 samples at ~16 Hz (50 ms rounded up to frames). Waits use a high-resolution timer. A new window is sampled at once
  and stays dark until then
- User decision: 1/2 res on every PC; 50 ms sampling limit only on slow GPUs, others at most at the render rate. Slow = most renders take over 1 ms of GPU time
  (the slow-GPU limit was removed again on 2026-12-04 to simplify the loop, see "Render loop" below)
  (30 votes, measured all the time). N100: detected, 51-52 / 47-49 fps; RTX 5070 Ti 4K: 0.05 ms, not limited. The edge-band
  test stays on everywhere
- The GPU total stays high because more frames are drawn; only partial presents or a lower rate would change that

Frame pacing (step 6): due times on their own grid (2 ms tolerance), smoothing and fades by
elapsed time, frame latency 1, windows tracked right before a render. With 2+3, mean of 3 runs, drag / color
(nominal limits; N100 counts come from the log variant, which was slower: its HDR sample readback stalled every
upload, removed 2026-12-04):

| PC | Sampling | HaloWall fps | DWM fps | GPU total | GPU HaloWall | uploads/s |
|---|---|---|---|---|---|---|
| N100 | not limited | 43 / 40 | 46 / 41 | 82 / 81% | 10 / 9% | 28 |
| N100 | 30 ms | 45 / 40 | 48 / 41 | 84 / 81% | 10 / 9% | 25 |
| N100 | 50 ms | 53 / 52 | 54 / 53 | 90 / 88% | 11 / 11% | 14 |
| RTX 5070 Ti 4K 120 Hz | not limited | 60 / 60 | - | 9.5 / 11.3% | 2.3 / 2.3% | ~120 |
| RTX 5070 Ti 4K 120 Hz | 30 ms | 60 / 60 | - | 8.0 / 9.9% | 1.1 / 1.2% | ~30 |
| RTX 5070 Ti 4K 120 Hz | 50 ms | 60 / 60 | - | 8.1 / 9.8% | 0.9 / 1.0% | ~17 |

Before the pacing change the RTX PC reached 49-50 fps (57 with the limit, whose waits were precise).

Final build (2 runs): N100 52 / 52 fps (DWM 53 / 53, total 88 / 88%), detected as slow; RTX 60 / 60 fps, HaloWall 1.7 / 1.9%.
A fixed 60 Hz cap changes nothing on the N100 (it never gets there).

Steps (one at a time, measured on the N100):
1. ~~Experiment: partial presents~~, 2. ~~skip zero-weight levels~~, 3. ~~1/2 res swap chain~~, 4. ~~sampling limit~~,
   6. ~~frame pacing, smoothing by elapsed time~~ (done, above)
Not done (user decision, 2026-12-03; the N100 at ~52 fps is good enough):
- Partial presents: per-window change detection, near region every frame and the whole screen at a lower rate (seam risk)
- 30 fps when only colors change; lowering the rate automatically on slow GPUs

### M9: glow of a window dragged to another monitor
Reported 2026-12-03: a window dragged onto another monitor doesn't glow properly there until it stops moving.

Cause (confirmed 2026-12-04 with a build without the freeze, which glows at once): on the new monitor the window gets a
new slot (`movedAt` = 0, so its first samples count as settled), taken while only a sliver of it is on that monitor
(`edge_sample_ps` clamps taps to the screen). The next move sets `movedAt` and the freeze (`settleMs` = 50, alpha 0) keeps
those colors until the window stands still.

Options weighed: carrying the colors over from the old monitor's worker (works, atlas rows are perimeter-relative and
in normalized linear light, but needs a shared store and readbacks); freezing only after a sample with most of the
window on the monitor; dimming the glow during drags. Taken: no freeze, slow smoothing instead.

Compare builds (120 Hz, `fps` 60, `smoothing_ms` 0; `build/compare_m9b`):
- No freeze: flicker during drags is back, though much weaker than when the freeze was added (judged by eye)
- glow_probe can't tell: its side bands mix color errors with placement errors (the frozen base showed rms 0.13 in one
  run and 4 in the next at 2000 px/s), so only the user's eye decided
- Moving windows blend toward their samples with time constant τ instead of freezing: τ 100 ms leaves slight flicker,
  from τ 200 ms none is seen; a window dragged onto another monitor glows properly (user, 2026-12-05)

Done:
- Windows that moved within `settleMs` blend with alpha `1 - exp(-step / τ)` (never faster than `smoothing_ms`),
  τ = `fade_ms` (default 200; 0 = no smoothing while moving). Ghosts, Peek and Snap Layouts stay frozen
- The config file's comment says `fade_ms` also sets this; the settings window keeps its "Fade" label
- Checked by eye (user, 2026-12-05): drags to another monitor and within one, Window Peek, Snap Layouts, windows
  straddling two monitors at rest

### Glow pulses while a window moves at low fps
Reported 2026-12-04 with 15 and 20 added to the settings window's fps list: at 15 fps the glow brightens
and dims while a window is dragged, not while it stands still.

Measured with `tools/glow_probe.py` (solid or color-block test window dragged by the title bar at 600 px/s, screenshots at
~120/s, the window found in each screenshot). Monitor at 30 Hz (set by the user for the test), smoothing_ms 30. Mean
brightness of bands 30-150 px outside the window, sRGB 0-255; flicker = rms after removing a 0.2 s moving average:

| fps | renders/s | top / bottom flicker | left / right (leading/trailing) std | flicker |
|---|---|---|---|---|
| 15 | 15 | ≤ 0.04 | 6.8 | 3.3 |
| 30 | 30 | ≤ 0.04 | 6.0 | 1.8 |
| 60 | 30 | ≤ 0.04 | 14.9 | 3.7 |

- Colors: no flicker above/below the window at any rate, and no dependence on the position (static scan, std 0.02).
  The color freeze works
- Leading/trailing sides: the glow is placed where the window was at the last render, so their brightness is a sawtooth
  at the render rate (glow hidden under the window on the leading side, uncovered on the trailing side). At 15 Hz that
  is visible flicker
- The user confirms the leading/trailing sawtooth is what they see
- fps above the refresh rate (60 on 30 Hz) lags more than fps = refresh: renders 30/s, but only 15 captured frames/s.
  Cause 1 (fixed): windows were tracked only with a captured frame. The presents keep the loop behind, the
  acquire gives up (timeout 0) before DWM composes, and every other render used the old rects (counted: 30 of ~60
  renders/2 s; 0 at fps 30). Now windows are also tracked when a render is due without a frame: 0 stale renders,
  flicker 3.6 → 2.4, side std 15 → 12.4
- Cause 2 (fixed): still worse than fps = refresh (flicker 1.9, std 5.4). With fps above the refresh rate
  the present queue is always full, so each frame shows one refresh later. The render rate is now capped at the
  monitor's refresh rate (DisplayConfig target rate, read at build; a mode change rebuilds the worker). fps 60 on 30 Hz
  afterwards: 30 captures and renders/s, flicker 1.85, side std 6.0, the same as fps 30 (1.98 / 5.4-7.3 between runs)

### Render loop: one capture per render
User decision 2026-12-04: drop the 50 ms sampling limit of slow GPUs and simplify the loop. Three clocks (render due
time, sample interval, track due time) needed `skipCapture`, the acquire timeout arithmetic and the
track-without-frame exception; cause 1 above came from them drifting apart.

Done:
- Idle (nothing to render): block in `AcquireNextFrame` (100 ms, 1 ms while a probe is pending); a frame → track,
  upload (moved / forced) or upload + probe (dirty edge band)
- Rendering: one step per render on the due-time grid: `WaitPrecise` until due, `Acquire(0)` (the latest accumulated
  frame, if any), track, upload as above, render, present. Messages and wake events during the wait go round the loop
- Removed: slow-GPU votes and `SlowGpu()`, render timer outside `--log`, `kSlowSampleInterval`, `lastSample` /
  `sampleInterval` / `skipCapture`, `trackDue`, the acquire timeout arithmetic
- Kept: due-time grid (a render may start `kEarly` = 1 ms before it is due, was 2 ms), refresh-rate cap, high-resolution timer (an acquire timeout waits on the 15.6 ms tick), dirty
  edge filter and probe, resample after moves, Peek, new windows sampled at once
- Fully frame-driven rendering (render per captured frame) was not taken: our own presents make frames, fps below the
  refresh rate still needs a timer. `Present(N)` pacing would round fps to refresh / N
- The user accepts the low-end loss (N100 below)

The first version captured only every other step: updates that come while a frame is held show up in a frame only
after the next composition, so `Acquire(0)` right after the release found nothing. The frame is now released right
after the upload; captures = renders. glow_probe, flicker rms of the sides (run-to-run ±0.3):

| Monitor | fps | renders/s | captures/s | flicker |
|---|---|---|---|---|
| 30 Hz | 60 (capped to 30) | 30 | 30 | 2.00 |
| 30 Hz | 30 | 30 | 30 | 1.53 |
| 30 Hz | 15 | 15 | 15 | 3.52 |
| 120 Hz | 60 | ~45-60 | = renders | 0.70 |
| 120 Hz | 120 | ~85-105 | = renders | 0.21 |

- Static desktop, with and without a window: 0 renders, 0 captures
- Idle (not rendering) captures follow the desktop again, at up to the refresh rate (before: at most the render rate),
  e.g. a video inside a window on a 120 Hz monitor with fps 60. Only the dirty-rect test runs on them
- Peek and drags were checked by eye with M9 (2026-12-05)

Bench (agent.ps1, default settings, one run each; before = e68d00f, after = this loop). halo/DWM fps from PresentMon (N100
only), the rest as in M8; on / log variant:

| PC | Scene | HaloWall fps | DWM fps | test app fps | GPU total | GPU HaloWall | GPU DWM |
|---|---|---|---|---|---|---|---|
| N100 60 Hz | drag | 50 / 50 → 43 / 43 | 53 / 54 → 52 / 47 | 60 → 60 | 88 → 86% | 11 → 10% | 77 → 76% |
| N100 60 Hz | color | 44 / 43 → 40 / 39 | 46 / 45 → 41 / 41 | 58 / 57 → 53 / 51 | 83 → 84% | 9 → 9% | 69 → 70% |
| N100 60 Hz | center | 0 → 0 | 60 → 60 | 60 → 60 | 6.3 → 6.9% | 0 | 3.4 → 4.1% |
| RTX 4K 120 Hz | drag | 60 → 60 (log) | - | 120 → 120 | 8.2 → 8.0% | 1.6 → 1.4% | 5.7 → 5.8% |
| RTX 4K 120 Hz | color | 60 → 60 (log) | - | 120 → 120 | 10.2 → 9.9% | 1.8 → 1.4% | 5.1 → 5.2% |
| RTX 4K 120 Hz | center | 0 → 0 | - | 120 → 120 | 4.3 → 4.7% | 0 | 2.3 → 2.5% |

- N100: as expected from M8, drags 50 → 43 fps; colors 44 → 40 fps, and the app being watched drops 58 → 53 fps. The
  center scene costs less than feared (+0.6% GPU, captures 15 → 60/s). Captures on the N100 are about half the renders
  (DWM composes late), so the refresh-cap/release fixes don't give one capture per render there
- RTX: no difference beyond noise; the center scene captures 60 → 120/s, GPU +0.2-0.4%

### M10: windows that show our wallpaper through
Requested 2026-12-05: a window that has appeared but hasn't drawn yet, or that has fully transparent areas, shows the
wallpaper as is. Its edge samples then read our own glow and the colors saturate (feedback). Semi-transparent
windows (acrylic, tinted terminals) mix their own color in and look fine: out of scope. Simple detection only.

Design ("hold"):
- `edge_sample_ps` also reads the last glow (`glowTex_`, what the wallpaper shows now) and drops taps whose captured
  color matches it within 3/255 sRGB (HDR mode compares with the composite's `pow(c, 2.2)`). The sample averages the
  taps left; alpha = their share
- `ema_ps` blends with `blend × alpha`: see-through samples keep their color, and false matches only hold the color
  they already have. A fresh window (slot blend 2) takes its samples as they are, see-through parts black (the atlas
  row may still hold the previous window's colors)
- HDR mode is not measured

Result: test window 900×600, left 40% red, the rest a color-key hole (`-transparentcolor`),
other windows minimized; mean sRGB 6 s after it opens:

| | band left of the window | band right of it (beyond the hole) | inside the hole |
|---|---|---|---|
| before | 162, 0, 0 | 194, 0, 0 | 255, 0, 0 (saturated) |
| after | 161, 0, 0 | 4, 5, 3 | 51, 27, 18 (only the red part's glow) |

Variants compared 2026-12-05 (solid test windows, band left of the window, sRGB mean over 3 s):

| window | before / hold | black | black, blend × share | black + fade_ms |
|---|---|---|---|---|
| `#202020` | 10.5 | 2.2-10.3 oscillating | 8.1 ±0.4 | 8.1 steady |
| `#2b2b2b` | 15.5 | 5.4-15.4 oscillating | 12.8 ±0.6 | 12.6 steady |
| `#e02020`, `#f3f3f3` | 37.3, 104.8 | same | same | same |

- black (see-through taps count as black): the user liked it better than hold, but dark windows flicker. Their edge
  color is close to their own glow behind them → false match → black → the glow drops → no match → back (~200 ms
  cycle, with the 1-2 frame capture lag). A single-frame comparison can't tell the two apart
- Blending by the share of window taps, or fading at `fade_ms`, damps it in the test, and dark windows' glow ends
  ~20% dimmer (stops at the match boundary). The user still saw some flicker with real apps
- hold: when the window's content changes, the glow changes, the capture lags, see-through taps don't match for a
  frame or two and get through; averaged over the few window taps left they weigh a lot, so the color drifts off
  (user report)
- A real fix would remember per sample the last captured color and glow (did the capture follow the glow?): state
  textures, ping-pong, MRT. Too much work for now

Decision (user, 2026-12-05): keep hold; apps whose glow drifts go into `exclude`.
Mistake made while measuring: HaloWall allows one instance (mutex), and a renamed exe left running made the later
runs measure that one. Test scripts must stop `halowall*` and check that the launched process is alive.

Known limits: a glow that is still changing (capture lags 1-2 frames) or desktop icons behind the hole can let a
few samples through.

### M11: edge sampling geometry
Found 2026-12-05 by re-running `edge_sample_ps`'s math in Python and drawing the pixels it reads
(scratchpad scripts, not committed). d = `inset` × DPI scale.

Problems:
1. **Small windows**: the band d … 2d needs a short side of at least 3d + 2. Below that the taps of opposite
   edges are clamped onto each other; below 2d + 2 `keepOut` shrinks to (short side / 2 − 1) and every sample
   reads the same strip in the middle. d = 24: a 90×70 window reads a 42×22 box (924 px) for all 128 samples;
   a 50×40 one 12×2 px. The tracker's 64×64 minimum still hits this at 150% (d = 36: 64 < 74 → a 2 px strip)
   or with a large `inset`
2. **Corners**: the part of a box past the corner is clamped onto the line x = d (or y = d): the corner samples
   (≈ box length / spacing per corner) read a 2 px wide line instead of a box. The shader comment says "corners
   fold inward", which is not what happens

Design (user, 2026-12-05):
- 1 → per-window depth: d_w = min(d, (short side − 2) / 4), computed on the CPU into `slotInfo.z`. The bands of
  opposite edges then never overlap: a 64 px window reads 15.5 … 31 px deep. `DirtyTouchesEdges` keeps the
  global d (a superset)
- 2 → the box slides back along its edge near a corner (box center clamped to [lo + L/2, hi − L/2], centered
  when the box is longer than that): corner samples read a whole box on their own edge, not a line. Two lines
  in `edge_sample_ps`
  - Tried first: wrapping the box around the corner along the inner rectangle (a corner sample reads an L of both
    edges, ~20 shader lines). Simulation as intended, but in the app the user saw little difference against the
    old build → decision changed to the simpler slide (user, 2026-12-05)

Steps (one at a time, user verifies each, commit on request):
1. Small windows: `renderer.cpp` d_w ✅ simulated (d = 24 / 36, sizes 64–160: 64×64 at d = 36 reads 1023 px
   instead of 4)
2. Corners: slide ✅ simulated; in-app check with `build/compare/` (before = 9f50676, after = working tree;
   `run-before.cmd` / `run-after.cmd` switch, one instance at a time)
3. Update §3 Edge sampling

### M12: tone compression of window colors
User, 2026-12-05: white glows reach much farther than dark ones (like real light); the gap should be smaller,
with a stronger `compression` than before.

- The blur is linear: every color fades by the same ratio to its own edge brightness, and a dim one drops below
  what shows on black sooner. Compressing after the blur (as before) dims the bright core but not the tail, so it
  can't change the reach; blurring in a gamma space doesn't either
- Done: `emit_ps` compresses each window's color before the blur, so its whole glow scales, anchored at middle
  gray: color · (1 + k·m) / (1 + k · luma), m = 0.18 (linear). Brighter colors are dimmed and dimmer ones lifted,
  all toward m; `intensity` multiplies after it. s = 6: white 1 → 0.19, luma 0.05 → 0.15
- Setting s = `compression` 0–6 on an exponential scale, k = 2^s − 1 (default 1 → k = 1; 6 → 63). At the
  default the glow looks close to the old one (white's edge 0.33 → 0.30)
- Overlapping glows now add up uncompressed (no complaints in the A/B)
- Untried, if the reach gap still shows: brightness-dependent spread (short/long level weights mixed by the luma
  of the normalized color, coverage carried in the alpha channel)

### M13 (experiment): whole window content as the light source
User, 2026-12-07: instead of edge samples, blur each window's whole content. Built as an A/B switch, not yet a
decision. Expected costs (before measuring): every content change inside a window renders (edge mode: only the
edge bands), the glow follows the window's average color rather than its edges, see-through/drag mask errors.

- Switch: `source=content` in config.ini (hidden key, default `edges`; applies on save, so A/B by editing it).
  Bench: `bench.py run --set "source=content"`
- Upload (`content_ps`): the frame averaged into an emission-sized texture (8×8 px per texel, linear light), only
  pixels inside some window rect that don't show our wallpaper (as `edge_sample_ps`); alpha = their share.
  Edge samples are still taken (window bookkeeping, switching back)
- Render: `content_ema_ps` smooths it per texel (ping-pong): the topmost window at the texel picks the blend
  (fresh or moving: as is, frozen: keep, else `smoothing_ms`); a texel whose topmost window changed takes the new
  color as is; no valid pixels: keeps its color. `emit_ps` reads it instead of the edge atlas, at the texel
  clamped into the on-screen part of the window (off-screen parts extend the nearest on-screen content)
- Change detection: dirty rects anywhere inside a window; the probe compares content texels instead of edge samples
- To compare: look (documents, video, dark/bright windows, drags), N100 bench (scenes idle, drag, color, center)

N100 bench 2026-12-07 (now 1920×1080 60 Hz; variant `on`, edges → content; results `*-m13-edges`, `*-m13-content`):

| Scene | HaloWall fps | DWM fps | GPU total | GPU HaloWall | GPU DWM |
|---|---|---|---|---|---|
| idle | – | – | 0 / 0% | 0 / 0% | 0 / 0% |
| drag | 57 / 54 | 58 / 54 | 86 / 85% | 19 / 32% | 67 / 53% |
| edge colors change | 58 / 55 | 59 / 55 | 81 / 86% | 21 / 32% | 57 / 52% |
| only a window's center changes | 0 / 55 | 59 / 55 | 7 / 86% | 0.2 / 35% | 4.5 / 50% |

- As expected: a change in the middle of a window now renders at full rate (GPU 7 → 86%)
- Upload 1.7 → ~6-7 ms GPU (`content_ps`: 64 loads + 64 glow compares per texel; unoptimized)
- Screenshots there show no glow (a maximized browser covers that desktop): the look is still to be judged here

N100 again 2026-12-07 after its move to Windows 26300 at 3840×2160 60 Hz (Desktop Duplication, no WGC; exe from
`exp/content-source`; results `*-m13-4k-edges`, `*-m13-4k-content`). Variant `on`, edges / content:

| Scene | HaloWall fps | GPU total | GPU HaloWall | GPU DWM |
|---|---|---|---|---|
| idle | 0 / 0 | 0.1 / 0.3% | 0 / 0.2% | 0 / 0% |
| drag | 35 / 36 | 86 / 92% | 9 / 19% | 77 / 73% |
| edge colors change | 39 / 35 | 84 / 89% | 10 / 18% | 69 / 66% |
| only a window's center changes | 0 / 39 | 8 / 86% | 0 / 21% | 5 / 64% |

- GPU upload per frame ~0.85 → ~5 ms (content). Render GPU times ~20-35 ms in both modes (shared with DWM)
- Content without the see-through check (`ShowsWallpaper` off in `content_ps`, bench only; `*-m13-4k-content-nowp`):
  upload ~5.0 → ~3.6 ms, GPU HaloWall 18-21 → 16-17%, total 83-90%. So `content_ps` is ~4.1 ms, ~1.4 ms of it the
  check; the rest (~2.7 ms) is reading and linearizing every frame pixel
- PresentMon counts DWM at 0-6 fps with HaloWall on in both modes (60 with it off), unlike on 22631: not looked into
- With HaloWall off, DWM alone: drag 13-16%, color 17%, center 5%

This PC 2026-12-07 (RTX 5070 Ti, 1920×1080 120 Hz; `agent.ps1` run locally, `exclude=Code.exe` for both modes:
the test windows' changing boxes lay in VS Code's edge band behind them, so edges mode rendered every frame too).
GPU total / DWM, variants on and log (GPU % is noisy here):

| Scene | off | edges | content |
|---|---|---|---|
| drag | 8 / 4% | 15, 12 / 8, 6% | 14, 15 / 8, 9% |
| edge colors change | 9 / 3% | 11, 23 / 6, 13% | 20, 23 / 11, 13% |
| only a window's center changes | 5 / 2% | 11, 7 / 4, 4% (0 renders) | 23, 26 / 13, 14% (120 renders/s) |

- GPU times are small in both modes: upload ~0.2-0.3 ms, render < 0.1 ms. The cost is the renders themselves (DWM)

### M14 (spike): per-window capture with Windows.Graphics.Capture — deferred
Spike 2026-12-07, branch `exp/wgc-spike` (`spike/wgc_spike.cpp`: tracks windows like HaloWall, captures each with
WGC or only runs Desktop Duplication, no rendering; full notes and logs in that branch's PLAN).
**Decision (user, 2026-12-07): not now; use WGC once Windows 10 is out of all servicing (ESU included)**, since its
useful options need Windows 11 24H2.

What WGC would fix: it hands out each window's own content, so no feedback from our wallpaper (see-through
windows, Window Peek, Snap Layouts), covered and off-monitor parts are real content, nothing lags while dragging
(window-local), and per-window dirty rects replace the probe.

Findings:
- Portable build: borderless capture allowed without a prompt (`RequestAccessAsync(Borderless)` = 4); elevated
  windows (Task Manager) captured; layered-alpha and Mica windows come out opaque; frame size = extended frame
  bounds. Packaged: `graphicsCaptureProgrammatic` / `graphicsCaptureWithoutBorder` (uap11) are general-use
  capabilities, borderless needs the user's consent; the "Screenshots and screen recording" privacy toggle or
  policy can deny capture. No Store policy against screen capture found
- 23H2 (22631): every session gets a frame on every composition, changed or not (N100: DWM ~37%). 24H2+ (26300):
  only changed windows; `DirtyRegions` accurate; `MinUpdateInterval` works; `ReportAndRender` keeps the rest intact
  and makes DWM copy only the dirty rects
- N100 at 4K on 26300, capture only, GPU total / DWM:

| Capture | drag | color | center |
|---|---|---|---|
| none | 13.4 / 13.4% | 17.0 / 6.5% | 5.0 / 2.3% |
| Desktop Duplication | 30.6 / 30.6% | 26.9 / 16.5% | 8.0 / 5.3% |
| WGC | 13.5 / 13.4% | 25.0 / 14.6% | 13.8 / 11.1% |
| WGC + `ReportAndRender` + 33 ms | 13.4 / 13.4% | 19.7 / 9.3% | 5.8 / 3.2% |

  (`ReportOnly` no gain; `ReportAndRender` or the 30 Hz cap alone in between.) On the RTX 5070 Ti every variant is
  within noise of no capture
- Cost of adopting: C++/WinRT, a session per window and monitor, async frames, permission handling (denied →
  glow off; borderless denied → capture with border), SDK 10.0.26100

### N100 GPU: candidates to lower it (listed 2026-12-07, none tried yet)
Starting point: N100 bench at 4K / 26300 (M13 tables above): while something changes GPU total 84-92%, DWM 64-77%,
HaloWall 9-21%; HaloWall 35-39 fps. DWM is most of it, so HaloWall-only savings barely move the fps (the see-through
check off: −1.4 ms upload, same fps). 1-3 are M15 step 3.

HaloWall side:
1. `content_ps` see-through check per 2×2 or 4×4 block instead of per pixel (≤ ~1.4 ms)
2. `content_ps` reads: bilinear taps (2×2 px each, 64 → 16 loads) where one window covers the whole texel, per pixel
   only on window borders (part of the remaining ~2.7 ms)
3. Downsample only Desktop Duplication's dirty rects (scissor, grown to the 8 px grid)
4. Swap chain at 1/4 res (now 1/2; in M8 1/2 cut HaloWall 19 → 12%, DWM unchanged)

DWM side (the bulk):
5. Find out why PresentMon shows DWM at 0-6 fps with HaloWall on under 26300 (60 with it off; not so on 22631): how
   our wallpaper swap chain is composed now (composition mode / MPO in PresentMon, GPUView) may explain DWM's cost
6. (Done: WGC capture cost, M14; deferred)
7. Lower render rate while dragging (user decision needed)
8. Swap chain format / alpha mode (now `B8G8R8A8_UNORM` SDR, `R10G10B10A2_UNORM` HDR, `FLIP_DISCARD`, stretch):
   whether another combination lets DWM put it on an overlay plane; unverified idea

Excluded (tried or closed by the user): partial presents and 30 fps when only colors change (M8, closed),
blt swap chain (worse), releasing the frame only before the next acquire (no effect); zero-weight levels, 1/2 res
swap chain, sampling limit and frame pacing are done (M8).

### M15: whole windows as the light source (content only), Windows 10 and 11
User decisions 2026-12-07: glow with each window's whole content, blurred (M13 `source=content`), as the only
source: the `source` switch and edge sampling go. WGC per-window capture (M14) deferred: capture stays Desktop
Duplication. Support widened from Windows 11 to Windows 10 (2004+). Accepted cost: a change inside a window re-renders
(M13). Branch `content-glow` (from main).

Steps (one at a time: build, verify with the user, commit):
1. **Bring M13 over** from `exp/content-source` (9415795) onto this branch, the `source` switch still in, so the
   next steps can be compared against edge mode
2. **Content only.** Remove the switch and the edge path: `edge_sample_ps`, `ema_ps`, `diff_ps`, the edge atlas
   and its textures, `PerimeterParam`, the M11 geometry, `slotInfo.zw`, the `inset` setting (config template,
   settings window control; an old key is ignored). Kept, now for the content texture: see-through detection
   (M10 `ShowsWallpaper`: our wallpaper is still in the capture), Window Peek / Snap Layouts freezing, fades,
   ghosts. `DirtyTouchesEdges` becomes "touches a window". PLAN §3 edge sampling section rewritten.
   Done 2026-12-07 (4fd39a9): `DirtyTouchesWindow`; `fade_ms` no longer smooths
   moving windows (`moveAlpha` gone); `capture.hlsli` kept for `content_ps`
3. **Upload cost.** `content_ps` is ~4.1 ms on the N100 at 4K (M13: ~1.4 ms the per-pixel see-through check,
   ~2.7 ms reading and linearizing every pixel). Candidates 1-3 of "N100 GPU: candidates to lower it" (check per
   2×2 or 4×4 block; bilinear taps where one window covers the texel; only dirty rects). Target: upload no
   dearer than edge mode's.
   Done 2026-12-08: where one window covers the whole texel, one bilinear tap per 2×2 px (averages in sRGB, not
   linear: on a desktop screenshot with text the source changes by 0.2% overall, 1/255 per texel at the 99th
   percentile; 4×4 would be 0.6% / 3/255) and the see-through check per tap, compared in sRGB without a round trip;
   window borders stay per pixel. Uploads with the same windows and frame format as the last one redo only the
   dirty rects (scissor, grown to texels; > 8 rects → their bounding box).
   N100 (now 2560×1600 60 Hz, 26300), variant `log`, step 2 → 2×2 taps → + dirty rects; results `*-m15-s2`,
   `*-m15-s3taps`, `*-m15-s3dirty`:

| Scene | upload GPU ms | GPU HaloWall | GPU total |
|---|---|---|---|
| drag | 2.2 → 0.75 → 0.74 | 18.7 → 10.9 → 11.0% | 83 → 74 → 75% |
| color | 2.2 → 0.75 → 0.55-0.75 | 17.6 → 11.9 → 10.8% | 85 → 78 → 77% |
| center | 2.2 → 0.75 → 0.5-0.6 | 19.2 → 12.4 → 11.6% | 78 → 72 → 72% |
| caret (step 4) | 2.4 → – → 1.0 | 20.9 → – → 16.9% | 62 → – → 63% |

   This PC (RTX 5070 Ti, 4K): upload 0.185 → 0.055 ms. DWM is still most of the GPU; the caret keeps HaloWall
   rendering at 60 fps (step 4)
4. **Small changes inside windows** (caret blink, spinners, hover): M13 renders for every visible content texel
   change, and a caret blinking every ~0.5 s keeps it rendering (smoothing time 5 × 150 ms). Measure with a
   caret-blink test; if so, let the probe compare at a coarse level (a blur level the weights use) so changes
   too small to show in the glow don't render.
   Done 2026-12-08: confirmed (N100 `caret` scene: 60 fps renders, GPU total 62%; `agent.ps1` scene `caret`, a
   2×20 px bar at 100% blinking every 530 ms). `content_diff_ps` compares the averages of 8×8-texel blocks
   (`AMBI_PROBE_LEVEL` = 3, 64×64 px), same 2/255 threshold. First built with mips of the content texture: on the
   N100 `GenerateMips` raised the upload from ~0.6 to 1.3-1.9 ms (peaks 6 ms), so the probe averages the blocks
   itself. The baseline only moves on renders, so small changes that add up (typing) still render once they
   show. This PC: caret 0 renders (was 120/s), color / center scenes unchanged
5. **Moving windows.** Content texels sit on the screen grid; M13 takes moving windows' samples as is (alpha 1),
   no longer `fade_ms` smoothing. Check drags by eye and with `tools/glow_probe.py` (pulsing, M3.5/M9), Window Peek,
   Snap Layouts, a window dragged to another monitor (M9), see-through windows (M10). Fix what shows.
   2026-12-08, glow_probe drag (600 px/s by the title bar, 4K 120 Hz, flicker rms of the bands, sRGB 0-255):
   the side facing the motion dipped by 2-3 every few shots (solid window: 0.37 → 0.74 vs main). Cause: renders
   without a new frame in between use the new rect, and its texels not captured yet were black (`content_ema_ps`
   takes a texel whose window changed as is). Fix: `emit_ps` clamps its content reads into the window's rect as of
   the last upload (`contentRects`), the light still covers the current rect. Skipping the edge texels (2 deep)
   was tried first: no effect, removed. After, two runs each: solid sides main 0.98-1.13 (single-shot outliers in
   both builds come and go between runs: screenshot timing), M15 0.56-0.71; color blocks top/bottom 0.25 (main
   0.05-0.08, edge mode smoothed moving windows), sides 2.0-2.1 (main 1.9-2.2).
   Not checked by script (user's eye): Window Peek, Snap Layouts, a drag onto the other monitor, see-through windows
6. **Windows 10.** Minimum Windows 10 2004 (build 19041; user decision 2026-12-07; 22H2 is the only Windows 10
   still serviced, ESU). Audit 2026-12-07: everything newer already has a fallback or is met by 19041:
   `DuplicateOutput1` → `DuplicateOutput`, `IDXGIOutput6` / DisplayConfig advanced color and SDR white (1703-1709)
   fail soft, the high-resolution timer (1803) falls back, the classic wallpaper path (top-level WorkerW) exists,
   Snap Layouts windows are simply never found, `StartupTask` needs 1607. Changes: Store manifest MinVersion
   10.0.19041.0, README / PLAN target. No version check in the portable exe. No Windows 10 PC or VM here: check the
   classic attach by a screenshot from CI (Windows Server 2022, Windows 10 based, WARP): test windows + HaloWall,
   saved as an artifact.
   Done 2026-12-08: Store MinVersion 10.0.19041.0; README.txt, release notes and §1 name Windows 10 2004+ (Windows
   10 untested); `app.manifest` already lists the Windows 10 GUID; the exe imports nothing newer. CI runs
   `.github/screenshot.ps1` after the smoke test (two colored test windows, HaloWall, PNG of the primary screen,
   artifact `screenshot`, with HaloWall's log in the step output; on the runner the agent's windows are minimized
   first). User checked the runner's screenshot 2026-12-08: the glow shows on the classic attach path
7. **Measure**: N100 bench `main` vs this branch (idle, drag, color, center, caret if added), this PC A/B by eye
   (`build/compare`), HDR on this PC.
   2026-12-08, N100 2560×1600 60 Hz, variant `on` / `log`, main (3adddc6, edges) → M15; results `*-m15-main`,
   `*-m15-final2`:

| Scene | HaloWall fps | GPU total | GPU HaloWall | GPU DWM | upload GPU ms |
|---|---|---|---|---|---|
| idle | 0 → 0 | 0 → 0.1% | 0 → 0% | 0 → 0% | – |
| drag | 57 → 57 | 75 → 76% | 10.6 → 11.0% | 64 → 65% | 0.7 → 0.74 |
| color | 56 → 55 | 77 → 77% | 11.0 → 11.0% | 62 → 62% | 0.7 → 0.55-0.66 |
| only a window's center changes | 0 → 57 | 13 → 72% | 0.1 → 12.4% | 9 → 58% | – → 0.55-0.78 |
| caret | 0 → 0 | 0.3 → 0.5% | 0 → 0.2% | 0.2 → 0.2% | – → 0.1 (dirty rect only) |

   The only change in cost is the accepted one: a change inside a window renders. Not done here: A/B by eye
   (`build/compare/run-before.cmd` = main, `run-after.cmd` = M15) and HDR (switching HDR is the user's call)
8. **Docs**: PLAN §1-§5, README, settings window, privacy policy wording if needed.
   Done 2026-12-08: PLAN §1-§5 describe content only (§2 frame loop, §3 window content); README.txt and release notes
   name Windows 10; the settings window lost "Edge depth" (step 2); the privacy policy already says "screen content",
   unchanged

### M16: leave a band along window edges out of the light source
User request 2026-12-08: title bars, scroll bars and frames tint the glow; leave the outer `inset` px (at 100%
scaling, × DPI) of every window, all four sides alike, out of the colors. User decisions: one value for all sides;
the old `inset` key comes back with this meaning (default 24 as before, 0 = off; old config files keep their value).
- Inner rect = window rect shrunk by `inset` per side; a window narrower than 2 × `inset` + 8 px keeps 8 px in the middle
- `content_ps`: a pixel counts if the topmost window holding it holds it in its inner rect (a band also hides the
  windows below it). Texels wholly in a band get alpha 0: smoothing keeps their color, the probe sees no change
  (title bar changes no longer render)
- `emit_ps`: the whole window still emits; it reads its inner part stretched over the whole window (each emission
  texel reads the same place relative to the window in the inner rect of its last-upload rect). Factor 1.04 for a
  1920 px window and 40 px, 1.67 for 500 px and 100 px. Cost unchanged: one content read per window per texel
- Variants compared by the user (temporary key `inset_light`, pictures from a Python model of the texels; removed):
  band dark (only the inner rect emits: weaker, smaller glow), nearest inner color (an edge row smeared over the
  band), inner strip moved outward by the band width (patterns near the edge repeat), inner part stretched (chosen)
- A band narrower than the title bar (24 px vs ~32 px at 100%) leaves the rest of the title bar in the colors, and
  stretching spreads it; apps with tabs or ribbons have taller title areas. Default left at 24 (not decided)
- Settings window: slider "Edge trim" 0-100 px in the Glow group
- Side effect: content reads follow the window (relative to it) instead of the screen position clamped into the
  last-upload rect
- Drag check 2026-12-08, `tools/glow_probe.py drag --mouse` (600×300 window, 600 px/s, 1920×1080, user config
  `inset=24`, `radius=75`, `smoothing_ms=10`), HEAD 696608e → M16, two runs each, flicker rms (sRGB 0-255):

| Window | Sides | Before | After |
|---|---|---|---|
| solid | top / bottom | 0.02-0.03 | 0.02-0.03 |
| solid | left / right | 0.31-0.92 | 0.60-0.86 |
| color blocks | top / bottom | 0.25-0.29 | 0.36-0.45 |
| color blocks | left / right | 2.15-2.31 | 2.27-2.36 |

  Solid: no change (sides vary ±0.3 between runs). Top mean 75 → 80 on the solid window: the title bar left the colors.
  **Next:** blocks top/bottom rose a little in both runs. Suspected cause (not verified): the stretched read takes
  whole 8 px texels, so with a factor of 1.09 some texel is read twice and where depends on the window's position.
  Check by eye, then try a bilinear read (still one tap; keep it inside the inner texel centers). Done in M18 step 2

### M18: glow that follows the grid while a window is dragged
User report 2026-12-08: since M15 a dragged window's glow shrinks at some positions and grows at others, as if it
reacted to a grid much coarser than 8 px. Only vertical drags, and mostly dark-mode windows (#191919 / #272727
backgrounds with text); the 48 px color-block test window hardly shows it.

Measured (this PC, 4K, user config `inset=0`, `radius=75`; `glow_probe.py --axis y --color dark`: #191919 page,
#272727 bars, gray text lines 8 px every 22 px; scan = step 4 px, settle, band means; peak-to-peak sRGB):
- Vertical scan, dark window: top / bottom / left / right 3.3 / 4.5 / 0.6 / 1.6; horizontal scan ≤ 0.2 on the sides
  parallel to the motion. Color blocks: about 1.4 both ways. Static, so it isn't drag lag
- Not the see-through check (M10): with `ShowsWallpaper` forced off the numbers stay the same
- Cause: text lines are a fine pattern across the motion only for vertical moves (22 px period); the box mips alias
  it into slow beats at the coarse levels. The 1D model with that content gives the same size (p-p 3.5-4.7) and
  ~0 with a Gaussian pyramid

Step 1 built 2026-12-08 (uncommitted): `down_ps` averages blurred level k 2×2 into emission level k+1
(`GenerateMips` gone, emission texture has an RTV per level), `FitLevelWeights` takes per-level sigma from the
variance recurrence (level 0: 4 + 1/12; next: (v + 1/4)/4 + 4; + 1/3 for the B-spline; → 2.10, 2.32, 2.37...).
- Vertical scan, dark window: 3.3 / 4.5 / 0.6 / 1.6 → 0.4 / 1.4 / 0.1 / 0.4
- Vertical mouse drag, dark window, sides (rms flicker): 0.56 / 0.99 → 0.51 / 0.92 (unchanged: capture lag shifts
  the text lines under the rect; a horizontal drag doesn't change horizontal lines)
- Falloff, solid #b0b0b0 window, right of it at 5 / 50 / 100 / 150 / 200 / 300 / 400 px: before 142 / 130 / 95 / 68
  / 47 / 16 / 1.4, after 146 / 132 / 93 / 63 / 42 / 16 / 2.8 (mid range up to 5 dimmer, tail a little longer)
- A/B: `build/compare/run-before.cmd` = b3f7893, `run-after.cmd` = step 1. User checked by eye 2026-12-08: improved
- GPU: only 2 levels carry weight (radius 75: levels 2, 3; default 140: 3, 4), so before only those were blurred;
  the Gaussian pyramid also blurs every level above them, level 0 included (blur work ~17× at radius 75). This PC
  (RTX 5070 Ti, 4K, `--log`, dark window dragged): render 0.049 → 0.054 ms avg. N100 not measured
- Cheaper alternative (model, `tools/glow_model.py`): level k+1 = raw level k filtered [1 3 3 1] / 8 per axis
  (4 bilinear taps), blur only weighted levels as before. Text content p-p 4.7 → 0.3 (Gaussian pyramid: 0.3), and
  level sigma stays ~2.14 (box 2.10, Gaussian 2.33) so the falloff hardly changes (weights 1.13 / 1.16 vs box
  1.02 / 1.25, Gaussian 1.70 / 0.71)
- **Switched to tent** (user decision 2026-12-08): `down_ps` reads one level through its own SRV (`emitLevelSrvs_`)
  with 4 bilinear taps at ±0.75 texel; only weighted levels are blurred again; `FitLevelWeights` variance recurrence
  v' = (v + 3/4) / 4 before each blur (level sigma 2.10, 2.13, 2.14...). `MakeTarget` lost its unused `mips` flag.
  This PC, b3f7893 → tent:
  - vertical scan, dark window, p-p top / bottom / left / right: 3.3 / 4.6 / 0.6 / 1.6 → 0.5 / 1.5 / 0.1 / 0.4
  - falloff right of a #b0b0b0 window at 5 / 50 / 100 / 150 / 250 px: 142 / 130 / 95 / 68 / 30 → 142 / 130 / 95 /
    67 / 29 (unchanged)
  - render GPU 0.045 → 0.040 ms avg (dark window dragged, `--log`)
  - N100 (2560×1600 119 Hz, 26300, variants on / log, results `*-m18-before`, `*-m18-tent`): HaloWall GPU % drag
    11.8 / 11.7 → 11.3 / 11.4, color 11.1 / 11.5 → 10.1 / 11.7, center 12.2 / 12.7 → 10.8 / 11.7; GPU total within
    ±5 (DWM varies); render ms on the N100 swing 1.2-7 ms per 2 s in both (queued behind DWM): no increase seen
- Tools kept: `glow_probe.py --axis y`, `--color dark`, mode `profile` (falloff beside a still window);
  `glow_model.py` (the 1D model: content, mips box / gauss / tent, nearest / bilinear read, inset, radius)

1D model of the pipeline (emission with exact coverage, box mips, blur sigma 2 per level, B-spline upsampling,
weights fitted for `radius` 75, inset 24; a 600 px window moved through 64 px positions; glow beside the window at
10-250 px; std over positions, sRGB 0-255; script only in the session scratchpad, `grid_sim.py` / `grid_sim2.py`):

| Window | Mips | Content read | std near (10-30 px) | std far (150-250 px) | peak-to-peak far |
|---|---|---|---|---|---|
| solid | box (now) | – | 0.1-0.2 | 0.65-0.8 | 2.3-2.7 |
| 12 px stripes | box (now) | nearest (now) | 1.3-1.5 | 1.0-1.2 | 3.5-4.5 |
| 12 px stripes | box (now) | bilinear | 0.4-0.95 | 1.0-1.1 | 3.4-3.8 |
| 12 px stripes | box (now) | window-aligned texels + bilinear | 0.5-1.0 | 1.0-1.1 | 3.6-3.9 |
| solid | chained | – | 0.00-0.01 | 0.01-0.02 | 0.1 |
| 12 px stripes | chained | nearest | 0.8-1.3 | 0.3-0.7 | 0.9-1.8 |
| 12 px stripes | chained | bilinear | 0.03-0.04 | 0.01 | 0.0-0.1 |

Two causes, both shift-variant sampling on the 8 px screen grid:
- **Mips (far glow, every window, also before M15)**: `GenerateMips` box-averages the unblurred emission; the coarse
  levels alias, so the far glow rises and falls with the window's position against the 2^k texel grid (period up
  to 512 px). Fix: a Gaussian pyramid, level k+1 = 2×2 average of *blurred* level k (the blur results exist
  already; one small downsample pass per level replaces `GenerateMips`). Level sigma becomes ~2.3 texels instead of
  ~2.1: `kLevelSigma` in `FitLevelWeights` is refitted so the falloff stays `1/(1+x²)`
- **Content read (near glow, since M15/M16)**: `emit_ps` reads the stretched content with `Load` (nearest texel);
  which texel an emission texel reads jumps with the window's position. Fix: a bilinear read (still one tap),
  clamped between the centers of the inner rect's first and last texels (M16 "Next")
- Aligning content texels with each window (per-window phase) was modelled too: no gain over bilinear, dropped

Steps (one at a time: build, verify with the user, commit):
1. **Gaussian pyramid** (blurred level k → level k+1), refit `kLevelSigma`; check the falloff shape and the N100
   GPU cost (bench `drag`, `color`). Done 2026-12-08 as the tent filter instead (above); user checked by eye
2. **Bilinear content read** in `emit_ps`. Done 2026-12-08, user checked by eye. User report 2026-12-08: with `inset=24` the glow's brightness wavers in
   drags. Built (uncommitted): `SampleLevel` between texel centers, clamped between the centers of the first and
   last texels the inner rect touches. This PC (4K, radius 75), 5e4df06 → bilinear:
   - scan 2 px steps over 128 px, p-p top / bottom / left / right: dark vertical 1.83 / 1.02 / 1.00 / 2.07 →
     0.43 / 1.18 / 0.11 / 0.47; dark horizontal ≤ 0.34 → ≤ 0.29; blocks ≤ 0.63 → ≤ 0.56
   - mouse drag 600 px/s, flicker rms, two runs: sides along the motion: dark horizontal drag 1.9-2.0 → 1.6 (inset 0:
     1.5), dark vertical drag 0.85 / 1.3 → 0.67 / 1.08; blocks, solid unchanged. Leading / trailing bands of a dark
     vertical drag 1.4-1.8 → 1.8-2.2, within what inset 0 gave (1.7-2.4): capture lag, not the read
   - Tried and dropped: moving windows taking any valid content color as is (instead of `lerp(old, raw, raw.a)`, the
     inner edge texels have a small share): no change
3. Measure: `tools/glow_probe.py drag --mouse` before/after (solid, color blocks), user's eye check. Done with steps 1-2.
   Left open: the leading / trailing bands of a drag waver by ~2 rms (capture lag, also with `inset=0`)

### Known items
- Memory with two monitors exceeds the target (private ~98 MB): each monitor has its own D3D11 device. Sharing one device per adapter needs a multithreaded device/context design
- Not implemented: battery-saver fps cap
- Switching HDR off can let a few 8-bit frames of the still-HDR desktop through before the rebuild (wrong colors for a moment; user saw no flicker)

---

## 7. Decisions and Lessons

- **Capture**: Desktop Duplication (one stream per monitor, built-in change detection, no capture border) over Windows.Graphics.Capture. Sampling what is actually visible is enough because the glow only shows on visible desktop. Revisited 2026-12-07 (M14): WGC per window fixes feedback and drag lag and costs less on 24H2+ with `ReportAndRender`, but those options need Windows 11 24H2 → deferred until Windows 10 is out of all servicing (user decision)
- **Glow model**: the first version (nearest-edge SDF per pixel at 1/4 res) gave ray/seam patterns and a dark band at window edges → replaced by bloom
- **Drag flicker** had three causes, fixed in order: sampling a fixed-grid mip (texels moved relative to content), averaging in sRGB before linearizing, and the rect running ahead of the drawn frame (→ 50 ms freeze; since M9 slow smoothing with τ = `fade_ms` instead). Motion-aware smoothing was tried and removed once colors froze during moves
- **Window Peek**: a capture fingerprint of our own dithered output was tried and dropped (peeked windows are tinted glass and never match). Freeze only; a fade-out mode was removed (user decision)
- **HDR output**: FP16 scRGB was built and dropped: same light on screen (within 0.02%), but GPU memory 283 vs 202 MB (4K + 1080p), render 0.22 vs 0.11 ms, brightness-slider lag, and Win+PrintScreen saves its glow 3× too bright (240 / 80). 10-bit with only 1/1023 dither showed banding
- **Name**: HaloWall; the former name was too close to Philips' "Ambilight" trademark. Internal `AMBI_*` prefixes stay
- **Distribution**: portable zip only, no installer (settings live in `%APPDATA%`, autostart is a tray toggle); static CRT, exe depends on system DLLs only
- **Risk**: the wallpaper attach depends on undocumented Explorer window structure, which may change in Insider builds; the attach code is isolated in `wallpaper_host` and logs its mode
