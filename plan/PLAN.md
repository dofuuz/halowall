# HaloWall Plan

> Named **Ambi-Lightin** until 2026-12-01 (renamed in M6, §8.4 item 4); older sections keep the old name.

A desktop wallpaper for Windows that makes the area around each window glow in that window's content colors, like a TV's Ambilight.

- Written: 2026-11-29
- Target OS: Windows 11 (dev machine 10.0.26300), x64
- Decisions already made
  - Background: **black only**, drawing just the glow (same as the reference image)
  - Glow sources: **all visible windows**
  - Monitors: **design for multi-monitor, but the MVP ships primary-monitor only**
  - Language/toolchain: delegated → **C++20 / Win32 / Direct3D 11** chosen (§3)

---

## 1. Blueprint Analysis (`plan/example.jpg`)

| Observation | Meaning for the implementation |
|---|---|
| The background is solid black, and only the window surroundings glow | The wallpaper is "black + additive glow". There is no wallpaper image to composite |
| The terminal (white background) emits a strong white glow | Glow brightness comes from **the brightness of the content near the edges**. No separate weighting needed |
| The video player glows yellow at the bottom and brown/green on the right | Color is sampled **per edge position**, not as one averaged color. Each edge segment gives a different color |
| The dark Explorer window barely glows | Dark content → weak glow. A natural result of linear sampling |
| The glow is strongest at the window edge and fades smoothly outward over a few hundred px | Falloff function (exponential/inverse square) + low-frequency blur |
| The glow is visible only where windows overlap the desktop | The wallpaper is behind every window, so **no occlusion handling is needed**; the glow is simply hidden under other windows |
| The desktop icons and the left vertical taskbar sit above the glow | The rendering surface must sit **between the desktop icon layer and the wallpaper layer** (WorkerW) |

---

## 2. Requirements

### Functional
1. Render as the desktop wallpaper (behind the icons, and the glow stays visible while desktop icons are shown)
2. Track the position, size and z-order of every visible top-level window in real time
3. Sample the colors near each window's edges and draw an outward glow
4. Follow window moves and resizes immediately (no glow lag)
5. Smooth content-color changes over time (suppress flicker)
6. Tray icon: on/off, intensity presets, open settings file, exit
7. Recover automatically after an Explorer restart or a resolution/DPI change

### Non-functional (always running, so resource usage is the top priority)
| Item | Target |
|---|---|
| GPU time | < 1 ms/frame at 4K |
| CPU | < 1% average (idle ≈ 0%) |
| Memory | < 50 MB |
| Frame rate | Default 30 fps, option for 60 fps; **0 fps with no screen change** |
| Input latency | Glow follows window drags within 1–2 frames |

---

## 3. Toolchain Selection

### Candidate comparison

| Criterion | **C++20 + Win32 + D3D11** | Rust + windows-rs + D3D11 | C# .NET + Vortice/CsWin32 | Web wallpaper (Lively/Wallpaper Engine) |
|---|---|---|---|---|
| Access to WorkerW / DWM / DXGI | Direct, plenty of samples | Direct (official bindings), more verbose | P/Invoke and COM wrappers | **Impossible** (no access to other windows' info) |
| Resident memory | ~20 MB | ~20 MB | 60–120 MB (runtime) | 150 MB+ |
| GPU pipeline | Native | Native | Wrapper | WebGL, no access to capture textures |
| Development speed | Medium | Medium–slow | Fast | — |
| Ready on the dev machine | ✅ VS2022 (MSVC 14.43, CMake, Ninja), SDK 22621 | ❌ needs Rust installed | ✅ dotnet | — |
| Reference code (Lively, DDA samples, etc.) | Mostly C++/C# | Few | Many (Lively is C#) | — |

### Choice: **C++20 / Win32 / Direct3D 11 / HLSL / CMake + Ninja (MSVC)**

Reasons
1. **Interop overhead with the core APIs is zero**: the WorkerW trick, DXGI Desktop Duplication, DWM attributes and WinEvent hooks are all C APIs/COM. Every sample is written against this stack.
2. **Fits an always-running program**: no runtime or GC, so memory and CPU stay minimal.
3. **D3D11 fits naturally**: Desktop Duplication hands over frames as `ID3D11Texture2D`, so capture → shader → output runs as a GPU-only pipeline with no CPU copies. The workload is small, so D3D12/Vulkan's complexity buys nothing.
4. **No additional installs**: the VS2022-bundled CMake and Ninja are used as-is.
5. **Minimal external dependencies**: for the MVP, nothing beyond the Windows SDK. Settings use INI (`GetPrivateProfileString`) to start; if a settings UI is needed later, consider Dear ImGui (`FetchContent`).

Build environment
- `build.cmd [Release|Debug]`: runs `vcvars64.bat` and then CMake + Ninja in the same cmd session
- Shaders are compiled at build time with `fxc` (SDK) and embedded as headers (no runtime compile)
- The manifest declares `PerMonitorV2` DPI awareness → window coordinates and capture coordinates are both physical pixels

---

## 4. Architecture

```
┌─────────────────────────── Ambi-Lightin.exe (single process) ───────────────────────────┐
│                                                                                       │
│  [WindowTracker]                 [DesktopCapture]              [WallpaperHost]        │
│  EnumWindows + DWM attributes    DXGI Desktop Duplication      WorkerW/Progman attach │
│  WinEvent hooks (move/z-order)   AcquireNextFrame → GPU tex    D3D11 swap chain       │
│        │ window list (rect,z,id)       │ desktop texture               ▲              │
│        ▼                               ▼                               │              │
│  ┌──────────────────────────── Renderer (D3D11) ─────────────────────────────┐        │
│  │ ① Downscale  desktop → mip chain (GenerateMips)                           │        │
│  │ ② EdgeSample (CS) per window, K perimeter samples → edge atlas [N×K]      │        │
│  │ ③ Temporal EMA (CS) atlas_prev ↔ atlas_new, slot = per-HWND fixed index   │        │
│  │ ④ Bloom: emit windows (1/8 res) → mips → blur each level → weighted sum   │        │
│  │ ⑤ Composite (PS, full res) bilinear upscale + dithering → swap chain      │ ───────┘
│  └───────────────────────────────────────────────────────────────────────────┘
│                                                                                       │
│  [Tray/Config] Shell_NotifyIcon, config.ini (hot reload), pause conditions            │
└───────────────────────────────────────────────────────────────────────────────────────┘
```

### Frame loop (as implemented in M1)
1. Wait on `AcquireNextFrame(timeout)`. Windows can't move without the screen changing, so **window enumeration also runs only when a frame arrives** (no WinEvent hooks or polling)
2. Window set or positions changed → upload the frame and render immediately
3. Dirty rects overlap a window → upload the frame and run a **GPU probe**: compare the current edge samples with the samples behind the last rendered glow (2/255 threshold) and count the changed samples with an occlusion query (async, no CPU readback). Render only if something changed
   - Why: in M1 testing, DWM reported the dirty rects for our own wallpaper Present **without excluding some windows** (e.g. `(0,0)-(3840,744)`), so dirty rects alone caused a feedback loop
   - Side benefit: changes that don't reach the edges (typing text in the middle of a window, etc.) trigger no render either
4. After a change, keep rendering at the FPS cap for 5τ (750 ms) until the color smoothing converges, then stop → **0 fps when the screen is static**

---

## 5. Core Technical Details

### 5.1 Attaching to the wallpaper layer (WallpaperHost)
- Classic approach: send `SendMessageTimeout(Progman, 0x052C, 0xD, 1)` to Progman to create a WorkerW, find the WorkerW **after** the top-level window that contains `SHELLDLL_DefView`, then `SetParent(ourWnd, workerW)`
- **Windows 11 24H2+ (build 26100+) changes**: WorkerW became a child of Progman, so the classic approach fails. Adopt Lively Wallpaper's 24H2 handling (become a child of Progman, place below `SHELLDLL_DefView` in z-order, `WS_EX_LAYERED` …).
  → The dev machine is 26300, so **M0 must verify this on the real machine first**. Keep both paths and branch on the build number or by detecting the window structure
  → **M0 result (verified on 26300)**: after `0x052C`, if Progman has a WorkerW child, use `SetParent(Progman)` + `SetWindowPos(insertAfter=SHELLDLL_DefView)`. The D3D11 flip swap chain works without `WS_EX_LAYERED`. Details: [spikes/m0/README.md](../spikes/m0/README.md)
- Explorer restart: receive the `RegisterWindowMessage(L"TaskbarCreated")` message and reattach
- Output window = one child per monitor, covering that monitor (M3); the MVP covered only the primary monitor

### 5.2 Window tracking (WindowTracker)
- Inclusion conditions: `IsWindowVisible` ∧ `!IsIconic` ∧ `DWMWA_CLOAKED == 0` (other virtual desktops, hidden UWP) ∧ not `WS_EX_TOOLWINDOW` ∧ minimum size (e.g. 64×64) ∧ not our own window, the taskbar or Progman
- Bounds: `DWMWA_EXTENDED_FRAME_BOUNDS` (visible bounds without the invisible resize border)
- z-order: `EnumWindows` order (top to bottom). Maximum N = 32 windows (unlikely to have more visible at once)
- Change detection: `SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_SYSTEM_FOREGROUND, EVENT_OBJECT_SHOW/HIDE, EVENT_SYSTEM_MINIMIZESTART/END …)` → set a dirty flag
- Each window gets a fixed slot (HWND → slot map) so the temporal smoothing (③) is not broken by z-order changes
- Win11 rounded corners: radius 8px × DPI scale

### 5.3 Capture (DesktopCapture): **DXGI Desktop Duplication chosen**
| | Desktop Duplication (chosen) | Windows.Graphics.Capture (per window) |
|---|---|---|
| Number of streams | **1 per monitor** regardless of window count | N sessions for N windows |
| Yellow capture border / permission | None | Removal needs Win11 + access request |
| Hidden (occluded) window content | Not available (the occluding window's color is sampled) | Available |
| Change detection | Built in (no frame when nothing changed) | Per-window frame events |

- The glow only shows in visible desktop areas, so "sampling the colors of what is actually visible" is physically natural too → Desktop Duplication is enough
- Handle `DXGI_ERROR_ACCESS_LOST` (resolution change, UAC secure desktop, etc.) → recreate the duplication
- Create the D3D11 device on the adapter that owns the output (the error case on hybrid-GPU laptops)
- HDR: later, support FP16 frames with `IDXGIOutput5::DuplicateOutput1` (deferred from M3 to the backlog: the user doesn't use Windows HDR; with HDR on, the B8G8R8A8 duplication still gets DWM's SDR conversion)
- Keep WGC as a fallback option (M3+, only if needed)

### 5.4 Glow algorithm (Renderer)
1. **Downscale**: copy the captured frame into a mip-enabled texture → `GenerateMips`. Use mip level 3–4 (1/8–1/16) as the blurred color source
2. **EdgeSample (CS)**: for each window, take K = 64 samples evenly spaced along the perimeter, each from a point `inset` px (default 24) inside the edge → edge atlas `R16G16B16A16F [32 × 64]`
3. **Temporal EMA (CS)**: `atlas = lerp(prev, new, 1 - exp(-dt/τ))`, τ ≈ 150 ms. **Smooth only the colors, not the image**, so moving a window never leaves trails
4. **Glow (PS, render at 1/4 resolution)**: for each pixel p, for every window i
   - `d = sdRoundRect(p, rect_i, r)`; skip if d ≤ 0 (inside)
   - Nearest boundary point q → perimeter parameter t ∈ [0,1) → `color = atlas[i, t]` (linear interpolation)
   - `w = intensity · falloff(d)`, `falloff(d) = 1 / (1 + (d/R)²)` or `exp(-d/R)`, R default 140px × DPI
   - Accumulate: `acc = 1 - (1-acc)·(1-color·w)` (screen blend; avoids blowout where glows overlap)
   - Post-processing: saturation and gamma adjustments (config)
   - The glow is low-frequency, so 1/4 resolution is plenty: 4K → 960×540, a 32-window loop is still well under 1 ms
5. **Composite (PS)**: bilinear upscale to full resolution + **dithering** (blue-noise/ordered) → prevents banding in dark gradients on a black background. Choose between an R10G10B10A2 swap chain and 8-bit + dithering in M2 after visual checks

> **Step 4 was replaced by bloom in M2.5** (see §5.4.1). Steps 1–3 and 5 are unchanged.

### 5.4.1 Bloom glow (as implemented in M2.5)
1. **Emit (PS, 1/8 res + 32-texel margin)**: each window is a light source filling its **whole interior** (not just a strip) with the atlas color of the nearest edge point. Windows are processed front to back (z-order from `EnumWindows`), each lighting the part of the texel the windows above it left uncovered; coverage is analytic (texel ∩ rect area), so glow position is sub-texel exact and doesn't snap to a grid. Saturation is applied here. The margin lets off-screen parts of windows still emit. Size is rounded up to a multiple of 64 texels so every level halves exactly (4K: 576×384)
2. **Levels**: `GenerateMips` on the emission, then for each of 7 levels a separable Gaussian (σ = 2 texels, 13 taps) → level i ≈ Gaussian with σᵢ ≈ 2.1 · 8 · 2ⁱ px (17 … 1075 px)
3. **Sum (PS, 1/4 res)**: `glow = Σ aᵢ · level_i` (cubic B-spline upsampling of each level, so magnified coarse levels show no bilinear kinks), then `× intensity` and tone compression `c / (1 + k · luminance(c))` (`compression`, default 1) — keeps the hue; bright windows and overlapping glows stop blowing out
4. **Level weights aᵢ**: fitted on the CPU whenever `radius` or `falloff` change: non-negative least squares so that a straight window edge (half-plane emitter, response ½·erfc(d / σᵢ√2)) fades like the configured falloff `f(d/R)` over 0–6R, weighted toward the dim tail. Result: inv_square overshoots by ~0.18 only right at the edge, elsewhere within ~0.04; exp within ~0.04
5. Consequences: light spreads in every direction (no seams from the SDF medial axis), neighbouring windows' light blends, the glow is continuous across the window edge (no dark band), and **small windows glow physically weaker and shorter** (little emitting area; agreed as desired)
- Rounded corners are no longer modelled (8 px ≪ the smallest blur σ)
- Cost at 4K: render 0.13–0.5 ms GPU (avg per 2 s window), +~7 MB GPU textures (emission, horizontal temp and blurred levels, FP16 with mips)

### 5.5 Pause and save conditions (as implemented in M2)
- Window rects + taskbars cover ≥ 99.5% of the desktop (maximized/full-screen apps, games) → **release the Desktop Duplication itself** (removes the DWM duplication overhead too); re-check the window layout at 4 Hz and resume once the desktop is visible
- Session locked (`WTSRegisterSessionNotification`), display off (`GUID_CONSOLE_DISPLAY_STATE`), user turned it off → release capture
- Battery saver fps cap: not implemented (low value on the desktop dev machine; revisit if needed)

### 5.4.2 Multi-monitor (as implemented in M3)
- **One worker thread per monitor** (`DisplayWorker`), each with its own D3D11 device on the adapter driving that monitor, Desktop Duplication, wallpaper child window, window tracker and renderer — the structure of Microsoft's DDA sample. An idle monitor sleeps in `AcquireNextFrame`, a busy one never delays another, and a single-monitor setup behaves exactly as before
- The main thread keeps the tray, config file, lock/display-off notifications and the monitor layout. Config and on/off/suspend state are pushed to the workers (mutex + version counter, wake event)
- Per-monitor DPI: `radius` and `inset` are scaled by each monitor's own DPI
- Layout changes: `WM_DISPLAYCHANGE` → restart every worker; `WM_DPICHANGED`/`WM_SETTINGCHANGE` and a 3 s check compare the layout (rects + DPI, `EnumDisplayMonitors`) and restart on a difference (scaling changes don't reliably reach a hidden window)
- Explorer restart → each worker rebuilds; device removal / lost wallpaper window → only that worker rebuilds
- Pause when covered (§5.5) is per monitor: a maximized window stops only its monitor's capture
- **Limitation**: glow doesn't cross monitor boundaries. A window near the edge of monitor A doesn't light up monitor B, since B's capture doesn't contain that window's colors (sampling there would pick up our own glow). A window spanning both monitors glows on each from its visible part
- Memory: each extra monitor adds a D3D11 device and its textures (1920×1080 second monitor: private memory 78 → ~100 MB, working set unchanged at ~49 MB)

### 5.5.1 Recovery (as implemented in M2)
- `TaskbarCreated` (Explorer restart), `WM_DISPLAYCHANGE`/`WM_DPICHANGED`, lost wallpaper window (`!IsWindow`), `DXGI_ERROR_DEVICE_REMOVED/RESET` → tear down device, capture, wallpaper window and renderer, rebuild them (retry every 1 s on failure)

### 5.5.2 Resource savings (as implemented in M2)
- Downscale the captured frame to 1/4 resolution in linear light right away (4×4 box filter), then build mips on that → the 44 MB full-res 4K copy and its mips are gone (M3.5 step C removed the 1/4-res copy as well: edge colors are now read from the captured frame while it is held, §8.2)
- Glow spreads diffusely: the farther a pixel is from the edge, the wider the span of edge colors it averages (5 taps, spread ∝ distance) → no rays from the nearest edge point (superseded by bloom in M2.5)

### 5.6 Known side effects
- **Feedback loop**: in translucent (acrylic) windows the wallpaper shows through, so our glow can get sampled back. Mitigate with gain < 1 and EMA; add an exclusion list by process name if needed
- DRM-protected video is captured as black → no glow from that window (an OS limitation, documented)

---

## 6. Settings (`%APPDATA%\Ambi-Lightin\config.ini`, hot reload)

| Key | Default | Description |
|---|---|---|
| `enabled` | 1 | On/off |
| `fps` | 60 | 30 / 60 (at 30, the glow visibly lags window drags, so the default is 60) |
| `intensity` | 1.0 | Overall glow strength |
| `radius` | 140 | Glow spread distance (px at 100% DPI) |
| `falloff` | `inv_square` | `inv_square` / `exp` |
| `inset` | 24 | Sampling depth inside the edge (px) |
| `saturation` | 1.2 | Color saturation boost |
| `compression` | 1.0 | Tone compression of bright light, `L / (1 + k·L)` (0 = linear). Added in M2.5 |
| `smoothing_ms` | 150 | Color-change smoothing time constant |
| `exclude` | (empty) | Process names to exclude (comma-separated) |

> `pause_fullscreen` was dropped in M2: when windows and taskbars cover the desktop (≥ 99.5%), there's nothing to light up, so capture always stops. The file is UTF-16 (BOM) and is created with defaults and comments on first run.

Tray menu: on/off · intensity presets (low/medium/high) · open settings file · start with Windows (HKCU `Run` value `Ambi-Lightin` = quoted exe path; off by default, the check mark reflects the registry) · exit

---

## 7. Project Structure

```
ambi-lightin/
├─ CMakeLists.txt
├─ CMakePresets.json          # x64-debug / x64-release (Ninja + MSVC)
├─ res/
│  ├─ app.manifest            # PerMonitorV2, Win10/11 supportedOS
│  ├─ app.rc / app.ico
├─ shaders/
│  ├─ edge_sample.hlsl        # ② CS
│  ├─ temporal.hlsl           # ③ CS
│  ├─ glow.hlsl               # ④ PS
│  └─ composite.hlsl          # ⑤ PS (+ fullscreen VS)
├─ src/
│  ├─ main.cpp                # entry point, tray, config, monitor layout, autostart
│  ├─ display_worker.{h,cpp}  # per-monitor thread: capture → render loop (M3)
│  ├─ wallpaper_host.{h,cpp}  # WorkerW/Progman attach, Explorer restart recovery
│  ├─ window_tracker.{h,cpp}  # window enumeration, filtering, WinEvent hooks, slot management
│  ├─ desktop_capture.{h,cpp} # DXGI Desktop Duplication
│  ├─ renderer.{h,cpp}        # D3D11 pipeline ①–⑤
│  ├─ tray.{h,cpp}            # tray icon, menu
│  └─ config.{h,cpp}          # INI read and hot reload
└─ plan/
   ├─ PLAN.md
   └─ example.jpg
```

---

## 8. Milestones

| Stage | Scope | Done when |
|---|---|---|
| **M0 Spikes** ✅ | ① Attach to WorkerW/Progman on build 26300 and draw a solid color behind the icons ② Receive frames with Desktop Duplication | Both verified on the real machine (**the biggest technical risk**, so resolve it first) — **passed 2026-11-29** |
| **M1 MVP** ✅ | Window tracking + capture + ①②④⑤ glow, primary monitor, tray (on/off/exit) | A screen that looks like `example.jpg` — **done 2026-11-29**: glow verified in captures, tray verified manually, `renders=0` on a static screen. EMA ③, dithering and rounded corners pulled forward from M2 |
| **M2 Quality** ✅ | Temporal EMA, dithering, rounded corners, pause conditions, Explorer restart / resolution change recovery, config.ini hot reload | Meets the §2 non-functional targets after 1 hour of normal use — **done 2026-11-29**: GPU upload 0.03 / render 0.09 ms (avg), working set 46–55 MB, private memory 63–71 MB (from 103 MB). Manually verified: pause on maximize, Explorer restart, resolution change (3840×2160 → 3440×1440 rebuild), lock, tray presets / settings file |
| **M2.5 Glow look** ✅ | The 3 visual issues in §8.1 | Natural light spread, no dark gaps, bright windows don't blow out — **done 2026-12-01** (bloom, §5.4.1): in captures, light spreads smoothly in every direction with a monotonic falloff and no gap at window edges; GPU render 0.13–0.5 ms avg, working set 48–49 MB, private 78 MB (+8 MB). Visual sign-off by the user |
| **M3 Expansion** ✅ | Multi-monitor (one duplication per output, mixed DPI), start with Windows. (Process exclusion was done in M2; HDR deferred to the backlog, §5.3) | Works with 2 monitors at different DPI — **done 2026-12-01** (§5.4.2): 3840×2160 @100% + 1920×1080 @100%→150%; both monitors glow, the idle monitor renders 0 fps, the scaling change was picked up within 3 s and rebuilt the monitors (dpi scale 1.50), windows dragged across monitors look right (user check). Start with Windows writes the HKCU `Run` value (user check) |
| **M3.5 Drag flicker** ✅ | §8.2: window-aligned edge sampling (A), motion-aware smoothing (B, later removed), exact integration only if needed (C) — **A done 2026-12-01** (real content 1.5 → 0.15; slight flicker left without smoothing), **B done** (much reduced; slow drags of thin lines still flicker), **C done** (thin lines moving vertically 5.5 → 0.9) + **C2** (colors frozen while a window moves) — **done 2026-12-01**: no visible flicker in the user's drag check (dark Notepad with thin lines, slow vertical/diagonal drags) | Dragging a window with text/UI content shows no visible brightness pulsing; `tools/flicker_step.ps1` on a large real-content window: range ≤ 0.5 (sRGB 0–255, from 1.5), solid windows unchanged; GPU and memory within §2 |
| **M4 Distribution** 🔶 | Release build, portable zip (installer dropped: user decision), icon, version 0.1.0 | Runs on a clean PC — **implemented 2026-12-01** (§8.3): static CRT, exe depends on system DLLs only; the extracted zip runs from a new folder and creates a default config. **Awaiting a run on another PC** |
| **M5 Behaviour fixes** 🔶 | §8.4 items 1–3, worked one at a time (§8.5): fade on show/hide (**done**), Window Peek (**done**: DWM's `LivePreview` window, colors frozen during Peek), HDR (difference confirmed) | No glow left behind peeked-away windows; glow fades with the window animations; HDR looks like SDR mode |
| **M6 Product** 🔶 | §8.4 items 4–5: name (**done: HaloWall**), settings window (native Win32, English) | Name decided and applied (exe, config folder, autostart value, docs); settings window covers every config key with live preview |

### 8.1 M2.5 Backlog: glow look (user feedback after M2, 2026-11-29)

1. **Unnatural light spread (star/ray patterns)**
   - Symptom: around small windows like a context menu, the light only spreads outward, perpendicular to the edges, and diagonal seams fan out from the corners
   - Cause: each glow pixel takes the color of its single nearest edge point (outward-only nearest-point mapping). The SDF's medial axis (corner diagonals) shows up as seams, and the light doesn't actually spread in every direction
   - Direction: switch to an **emit + blur (bloom)** model. Draw the window edge strips (in edge colors) into a low-res emission buffer as the light source, then spread it in every direction with a multi-step mip blur (dual Kawase / gaussian pyramid). No nearest-point mapping means no seams, and nearby windows' light blends naturally. Cost: a few low-res passes, so likely similar to now
2. **Slight black gap around windows (position-dependent, grid-like)**
   - Cause: the glow buffer is 1/4 resolution, and inside the window (d ≤ 0) it is left black (`continue`). On upscale, bilinear filtering blends in that black interior to form a ~4 px dark band, which appears or disappears with the window's alignment to the 4 px grid
   - Direction: fill the inside of the window with the edge brightness as well (clamp d to 0). The window covers it, so it's never seen and the band disappears. With the bloom approach, likewise don't mask the interior
3. **Compress brightness differences (white windows are too bright)**
   - Cause: edge colors are used linearly, so a white background (1.0) emits at full strength
   - Direction: tone-compress the light amount (e.g. map luminance with `L' = L / (1 + k·L)` or a soft-knee curve while keeping the color ratios), plus a config key (e.g. `compression`)

**Resolution (2026-12-01, user decisions: replace the old glow entirely, `compression` default k = 1, small windows may glow weaker)**
1. → Bloom (§5.4.1). Instead of edge strips, the whole window interior emits, which makes the outside profile independent of a strip width
2. → The interior is part of the emitter, so the glow is continuous across the edge; analytic coverage keeps it off the 4/8 px grid
3. → `compression` (default 1.0) on the summed light, which also covers overlapping glows (the old screen blend is gone)

### 8.2 M3.5 Backlog: glow brightness flickers while dragging (user feedback after M3, 2026-12-01)

**Symptom**: dragging a window makes its glow pulse in brightness. Reproduces with complex content (text, UI); **not with solid-color windows** (user check, matches the measurements below).

**Measurements** (`tools/flicker_step.ps1`: a TopMost test window moved in 1–2 px steps, glow luma averaged over 7×7 px at fixed window-relative points, sRGB 0–255; secondary monitor at 150%, user config `smoothing_ms=0`)

| Test window | Range of the glow next to the window |
|---|---|
| Solid color, 300×150 and 1500×700, step tests and constant-speed drags (`tools/flicker_drag.ps1`, 12–30 px/frame) | 0.1–0.7: **the bloom stage (§5.4.1) is shift-invariant enough**, and no sampling leak outside the window or rect/frame mismatch showed up |
| Vertical stripes, 300×150 / 900×200 | 1.7–2.3 / 2.7–3.1 |
| Real screen content (text, UI), 1500×700 | right edge 1.5 (38.5 ↔ 40.0 ≈ ±4.5 % of the light), **periodic with ≈ 32 px** = the texel size of the mip level being sampled (lod ≈ 5.1) |

**Cause** (a second one, the sRGB-space downsample, was found during step A — see the result below): the edge sample *positions* already follow the window (perimeter positions relative to its rect), but each sample is a single bilinear tap into a mip of the 1/4-res desktop copy (§5.4 step 2, lod 3–6 = 8–64 px texels). Those texels sit on a **fixed screen grid**: as the window moves, the content inside each texel's box changes, so the sampled average swings with a period of one texel. Solid content averages the same in any box, hence no flicker. A drag at ~600 px/s across a 32 px period turns this into ~19 Hz pulsing, visible on the dark background; `smoothing_ms=0` removes the damping the EMA would give (at τ = 150 ms the pulsing would be attenuated ~15×, at the cost of color lag).

**Plan** (in order; stop when the "done when" of M3.5 is met)

| Step | What | Expected effect | Complexity |
|---|---|---|---|
| **A. Window-aligned box sampling** | Replace the single tap at lod L with a box average laid out in window coordinates: per edge sample, a grid of taps covering (sample spacing along the edge) × (depth band inside the edge, inset … inset + depth), read from a mip ≥ 2 levels finer, so the tap texel is ≤ ¼–⅛ of the box. The box edges then move with the window; only the fine texels at the box border still snap to the screen grid. Also guarantees the footprint stays inside the window (inset ≥ box half-size + 1 texel) | aliasing amplitude roughly ∝ texel / box → 4–8× smaller (target range ≤ 0.5) | **Low**: `edge_sample_ps.hlsl` plus the lod/tap-count parameters in `SetParams`. Cost: e.g. 64 taps × 128 × 32 atlas texels ≈ 0.26 M taps, negligible next to the bloom passes |
| **B. Motion-aware smoothing** | Smooth a slot's edge colors only while its window moves (rect changed since the last render, content assumed the same), e.g. τ = 100 ms; static windows keep `smoothing_ms` (0 = immediate response to content changes, as the user prefers) | removes most remaining pulsing during drags without adding lag to video/content changes | **Low**: one flag in `slotInfo`, chosen per slot in `SetParams` from the tracker's previous rect |
| **C. Exact window-aligned integration** (only if A+B fall short) | Compute the edge colors from the **full-res frame** while it is held during `UploadFrame`: a compute pass sums pixels in window-aligned bands per edge sample (or a summed-area table). Windows move in whole pixels together with their content, so the result is exactly shift-invariant | flicker from sampling gone completely | **Medium–high**: new compute pass and buffers, edge sampling moves from Render to Upload (probe/baseline logic in §4 must follow), SAT precision issues at 4K (needs tiling or integer sums), more GPU time per uploaded frame |

- Not needed (measured): changes to the bloom pyramid or sampling leak/rect-lag handling
- Verification: `tools/flicker_step.ps1 -Pattern image` (large window with real content) and `-Pattern solid` before/after, plus the user's drag check with a text-heavy window

**Step A result (2026-12-01)**. Metric: glow luma range after removing the slow drift (quadratic fit; the probe points also cross other windows' static glow while moving), sRGB levels

| Test window | Before | After A |
|---|---|---|
| Real content 1500×700 (right edge 16/40/100 px) | 1.49 / 1.42 / 1.22 | **0.14 / 0.18 / 0.49** |
| Real content 300×150 | – | 0.12–0.17 |
| Solid 300×150 (noise floor) | 0.12–0.28 | 0.09–0.43 |
| Stripes 900×200 / 300×150 (saturated 20 px bars, worst case) | 2.2–2.5 / 1.5–1.7 | 1.2–1.4 / 0.9–1.8 |

What changed, and what each step showed:
1. **Window-aligned box sampling** (`edge_sample_ps`): 64 taps in a box of max(2 × sample spacing, inset) along the edge × the band inset … 2·inset, kept ≥ 1 texel inside the window, reading the 1/4-res copy at mip `log2(inset/32)` (in practice level 0, 4 px texels). Fixed real content (1.49 → 0.15). The first version chose the tap mip from the longer box side, which left small windows with box/texel ≈ 1.5 along the edge
2. Fibonacci-lattice tap layout instead of an 8×8 grid: no measurable difference, kept (same cost, robust against regular patterns)
3. Supersampling the emission color (2×2 points per texel over the covered part, `emit_ps`): no measurable difference, kept (cheap; removes the fixed-grid point lookup there)
4. **Second cause found on stripes (exact 4 px period)**: the 1/4-res downsample averaged 2×2 pixels *in sRGB* through bilinear taps before linearizing, so the total light depended on how content edges fell on the fixed 4 px grid. Now 16 `Load`s, each linearized before averaging (`downsample_ps`): stripes 1.5–2.4 → 0.9–1.8
- Remaining on stripes: a smaller 4 px-periodic term from reading 4 px texels at sub-texel positions; only step C (full-res, window-aligned) removes it entirely. Real content is at the noise floor, so C stays on hold unless the user still sees flicker
- Cost: GPU upload 0.021 → 0.036 ms, render 0.09 → 0.10 ms (avg, 4K + 1080p)
- User check after A: slight flicker remains with `smoothing_ms=0`; it disappears with `smoothing_ms=20` → residual is small frame-to-frame jitter. Decision: do B (smooth only moving windows), keep C on hold

**Step B (2026-12-01; removed after C2, see below)**: per-slot EMA blend in `slotInfo.x` — fresh → 1, moving → `drag_smoothing_ms` (default 30 ms, never less than `smoothing_ms`), still → `smoothing_ms`. "Moving" = rect changed within the last 5 × the drag time constant (`WindowSlot::movedAt`), not just since the last render: a real mouse drag has frames without movement, and snapping to the raw samples there would bring the jitter back. After a move the worker keeps rendering for the same 5τ, so the colors converge before rendering stops (idle still 0 renders)
- Automated measurement can't isolate it: in `tools/flicker_drag.ps1` the probe beside a moving window mostly sees the glow's position lag/timing (±3 levels with B on or off), and the probe parallel to the motion was already ~0.25/frame after A. Verified by the user's drag check instead
- User check after B: flicker much reduced, but still visible when slowly dragging (vertically/diagonally) a window with thin white horizontal lines on black (e.g. dark Notepad text). Cause: the remaining 4 px-grid term of A at slow speed pulses at ~15 Hz (period 4 frames), which 30 ms smoothing only attenuates ~3×. Decision: do C

**Step C (2026-12-01)**: edge colors come straight from the full-res captured frame, in `UploadFrame` while the frame is still acquired. Per edge sample, 256 taps (Fibonacci lattice over the same box as A), each the linear-light average of 2×2 pixels at **whole-pixel offsets from the window's top-left corner** (all coordinates computed window-relative, then floored). A window that only moves reads exactly the same pixels every frame, so its edge colors can't change
- Pipeline: upload → `samples` (raw edge colors); render → atlas = EMA(samples) (`ema_ps`, per-slot blend from step B), baseline = copy of samples; probe → diff samples vs baseline only. The 1/4-res desktop copy, its mips and `downsample_ps` are gone. A settings change forces the next frame to be sampled again (samples depend on `inset`)
- Measured (`tools/flicker_step.ps1`, new `-Pattern hlines` = 1 px white lines on black every 9 px, `-Vertical`): **hlines moving vertically 2.7–5.5 → 0.4–0.9** (the case the user reported); stripes 0.9–1.7 → 0.35–0.97; real content 0.13–0.6; solid 0.17–0.68. What remains is a ±0.2-level term with a 4 px period in every direction and on every pattern: the 1/4-res glow texture being upscaled — below one 8-bit step and below the ±0.5 dither
- Cost: GPU upload 0.036 → 0.07 ms (4K; ~4 M pixel loads), render unchanged ~0.10 ms; private memory 105.7 → 98.0 MB (2 monitors)
- User check after C: flicker still visible when dragging a real window (title-bar drag); not reproducible with the test tools, even with the user's Notepad as the test window's content and mouse-like 240 Hz moves

**Step C2 (2026-12-01): rect/frame mismatch during drags**
- Diagnosis: `--log` now also reports, per 2 s, how much each window's edge samples change between consecutive uploads, split into windows that only moved vs. stood still (`SampleDiagStats`, CPU readback, debug only). Moved-only windows should read identical pixels, yet: synthetic moves 60 % changed, max 32 levels; **the user's real drags 40–75 % changed, up to 114 levels**
- Cause: while a window is dragged (modal move loop, mouse rate), the rect queried after a frame arrives is often a few pixels ahead of where DWM drew the window in that frame, so the window-aligned taps land on the wrong pixels. Not the window shadow (outside the frame bounds; samples are ≥ `inset` inside). The two can't be reliably synchronized from the outside
- Fix: samples of a window that moved within the last 50 ms (`GlowSettings::settleMs`, `WindowSlot::movedAt`) are not blended into the atlas (alpha 0: its colors freeze; fresh windows still take theirs). 50 ms after the last move the next frame is force-sampled. Trade-off: content that changes during a drag (e.g. a playing video) updates the glow only once the window stops
- **Step B removed** (after C2): with the colors frozen while a window moves there is no drag jitter left to smooth, and the catch-up after a move only matters when the content changed during the drag, where `smoothing_ms` applies like for any other change. `drag_smoothing_ms` and the per-slot moving blend are gone; what stays from B is rendering on past the settle time after a move (settle + 2 frames), so our own presents bring the frame that is resampled
- Verified: step tests still converge to the same values after each move; idle renders 0; the user's drag check shows no flicker
- `tools/flicker_drag.ps1` gained `-Vertical`, `-SubSteps` (mouse-like moves), `-Pattern image|lines2`; `tools/flicker_step.ps1` gained `-Pattern hlines` and `-Vertical`

### 8.3 M4: distribution (2026-12-01)
- User decisions: portable zip only (no installer: settings live in `%APPDATA%`, autostart is a tray toggle), an icon drawn by Claude, version 0.1.0, verification by static checks here plus a run on another PC (this PC is Windows 11 Home: no Windows Sandbox)
- Static CRT (`CMAKE_MSVC_RUNTIME_LIBRARY` = `MultiThreaded`): before, the exe needed `MSVCP140`/`VCRUNTIME140*` (VC++ Redistributable); now `dumpbin /dependents` lists only system DLLs (d3d11, dxgi, dwmapi, user32, shell32, gdi32, ole32, wtsapi32, advapi32, kernel32, the shcore API set). Exe 344 KB
- `res/app.rc.in` / `res/version.h.in` (configured from the CMake project version): icon and VERSIONINFO; tray tooltip "Ambi-Lightin 0.1.0"; the tray uses the icon's small size
- Icon: `tools/make_icon.py` (Pillow + NumPy) renders `res/app.ico` at 16–256 px, each size drawn separately: a dark window with a light border and a hue-wheel glow around it (wider glow at tray sizes)
- Packaging: `build.cmd Release dist` → `dist/ambi-lightin-0.1.0-win64.zip` (186 KB: exe + `res/README.txt`, an end-user README covering requirements, tray menu, settings, removal)
- Verified here: the zip extracted into a new folder runs with no `config.ini` present (default file created, glow on both monitors, exit 0); the user's config was restored afterwards
- Not done: memory with two monitors is above the single-monitor target (working set ~52–58 MB, private ~96–98 MB; each monitor has its own D3D11 device). Sharing one device per adapter would need a multithreaded device/context design; left as a known item

### 8.4 Backlog after M4 (user feedback 2026-12-01): inspection and plan

**1. Window Peek leaves glow behind hidden windows, drifting to primary colors** (bug, high priority)
- Inspection: during taskbar Peek, DWM only renders the other windows transparent; they stay visible and uncloaked, so `IsGlowSource` keeps them. Their samples then read the desktop behind them, i.e. our own glow, a feedback loop. Emission boosts saturation (×`saturation`, default 1.2) on every pass of that loop, so the colors drift to primaries. The same loop can happen for any see-through window (acrylic, transparent terminals; §5.6)
- Plan: (a) diagnostic first: log the window list/classes and DWM attributes while peeking, to find a reliable Peek signal (e.g. a shell window appearing, or windows getting a DWM peek attribute); (b) if there is one, treat peeked-away windows as hidden; (c) independent of Peek, add a general feedback guard: compare each window's samples with our own glow at the same pixels (we know what we rendered); if a window's interior matches our glow, it is see-through and gets excluded (or its colors frozen)
- Complexity: (a) low, (b) low, (c) medium (needs the rendered glow at full-res positions: sample the 1/4-res glow texture in the edge pass)

**2. Glow pops in/out on minimize, maximize, open and close** (polish, medium priority)
- Inspection: a window's rect changes immediately (minimized windows drop out of the tracker; a maximized window covers the desktop and capture pauses), while DWM animates the window over ~200 ms. There is no per-window fade
- Plan: a per-slot presence value animated toward 1 (shown) or 0 (gone), e.g. 150–250 ms (`fade_ms`). Vanished windows keep their slot as a "ghost" (last rect, frozen colors) until faded out, so they aren't reused at once. Emission scales both color and coverage by presence, so a fading window also stops occluding the windows below it. Rendering continues while any fade runs. On restore from minimized/maximized the glow fades in. Following DWM's actual animation geometry is not possible from outside, so the glow fades in place rather than flying to the taskbar
- Complexity: medium (tracker ghost slots, cbuffer presence in `slotInfo.y`, worker keeps rendering during fades)

**3. Glow looks brighter with Windows HDR on** (investigate first)
- Inspection: our swap chain is 8-bit SDR (`B8G8R8A8_UNORM`, sRGB-encoded values), so we render the same values either way. In HDR mode Windows composites SDR content with the piecewise sRGB curve at the "SDR content brightness" level, while SDR monitors usually behave like gamma 2.2; the difference is largest in dark tones, and the glow is mostly dark gradients on black. The capture side (DXGI converts the HDR desktop to the requested 8-bit format) could also shift the sampled colors
- Plan: (a) log the output color space (`IDXGIOutput6::GetDesc1`), max luminance and SDR white level (`DisplayConfigGetDeviceInfo`, `DISPLAYCONFIG_SDR_WHITE_LEVEL`), plus average edge-sample values, and compare HDR on/off with the same windows; (b) if it is the display path: in HDR mode present through an FP16 scRGB swap chain and write `pow(srgbValue, 2.2) × SDRwhite / 80`, which reproduces what an SDR monitor shows (optionally an `hdr_brightness` key); (c) if the capture side differs: capture FP16 (`DuplicateOutput1` with `R16G16B16A16_FLOAT`) and convert explicitly
- Complexity: (a) low, (b) medium, (c) medium

**4. Name** (decision)
- "Ambilight" is a registered Philips trademark for TV backlighting; "Ambi-Lightin" is close enough to be a risk once the app is distributed publicly. "Lightin" also reads as a clipped "lighting"
- Candidates (to be checked for existing products before deciding): a descriptive generic term such as "bias light" (the general name for TV backlighting), or a coined name around glow + window/pane
- **Decision (2026-12-01): HaloWall** (`halowall.exe`, `%APPDATA%\HaloWall`), proposed by the user after several candidate rounds (glow/pane, sync box/LED strip, bias lighting). Quick web searches found no software named HaloWall; "Halo Wall" is used for wall lamps and wall tiles (different product class), "Halo" alone by many brands (Microsoft games, Cooper Lighting). Philips holds US registrations for AMBILIGHT (#4100739) and AMBI LIGHT (#3211589), which is why the old name was dropped
- Applied: exe/zip/target name, version resource, tray and wallpaper window classes, mutex, `%APPDATA%\HaloWall` (an old `%APPDATA%\Ambi-Lightin\config.ini` is moved over once, the old folder removed if empty), HKCU `Run` value `HaloWall` (an old `Ambi-Lightin` value is replaced by one for the running exe), docs. Internal `AMBI_*` code prefixes stay
- Applying a rename (as planned): exe and zip name, window classes/mutex, `%APPDATA%` folder (migrate the old `config.ini` once), HKCU `Run` value (rename on first start if the old one exists), version resource, docs. Complexity: low–medium

**5. Settings window** (feature)
- Options: native Win32 dialog (trackbars, combo boxes, edit for the exclude list; comctl32 v6 for the modern look; no dependencies, small) vs Dear ImGui on our D3D11 device (faster to build, non-native look, +~0.3–0.5 MB). Either way: opened from the tray, changes apply live (the config hot reload already exists), OK/Apply saves, Cancel restores
- Complexity: medium (native) / low–medium (ImGui)

### 8.5 M5 progress and next steps (2026-12-01)

Work one item at a time (user request): finish, verify with the user, commit, then the next.

**M5-2 Fade on show/hide: done (user check: works)**
- Per-slot presence (0..1) animated over `fade_ms` (new key, default 200 ms). Windows that vanish (minimize, close) stay as ghosts (last rect, frozen colors) until faded out, and stop occluding the windows below as they fade; windows that appear or come back fade in; slots are released once faded. Measured with `tools/fade_test.ps1`: minimize 115 → 0 and restore 0 → 115 sRGB levels, each over ~300 ms (detection + fade)
- Bug found on the way, present since M1: the frame-wait timeout mixed `Ms` with the clock's nanosecond duration, so `.count()` was in ns and the wait ~10⁶× too long (`timeout 1312867`). Our own presents usually brought a frame and hid it; on a monitor with no other windows a fade stalled for > 1 s. Fixed (explicit `Ms(...)`)

**M5-1 Window Peek: first attempt (capture fingerprint), superseded below**
- Inspection data: no window attribute or window list change marks Peek (`peek_logger`: only 0-size XAML popups come and go), so detection has to come from the capture
- First test (colour distance between window pixels and our glow) gave false positives: the glow under a flat window has that window's colour (a solid orange test window was flagged)
- Current test: fingerprint of our own output: composite dithers with a fixed per-pixel pattern, so the exact bytes we put on screen are known; per edge sample, the share of judged pixels (brighter than 6/255) that don't match within ±1 byte is the score (0 = shows our output). Peek test: transparent windows 0–0.4, normal windows 0.87–1. Enter < 0.5, leave > 0.7; asynchronous readback (ring of 3 staging copies) to the worker
- User check: some windows behave correctly, some toggle their glow on and off, some still drift to one colour. Log: e.g. Windows Terminal alternates on (0.449) / off (0.722) every readback; Firefox and VS Code toggle 200+ times
- Suspected causes, to verify one by one:
  1. Decision ↔ measurement loop: switching a window's glow off changes the glow under it while fading; the captured frame shows an older glow than the one we compare against (glowTex is overwritten every render), so matching drops and the decision flips back
  2. Partly transparent windows (Terminal background opacity/acrylic, Mica/acrylic title bars) blend our glow with their content: scores land between the thresholds
  3. Windows that stay undetected while transparent keep the feedback loop (saturation boost each pass) → colour drift
- Next steps: (a) log per-window score with the glow state (stable vs fading) to confirm cause 1; (b) compare against the glow that is actually on screen (keep the previous glow texture(s), take the best match) and/or only judge while the glow under a window is stable, plus a minimum hold time per decision; (c) check scores of partly transparent windows and set the policy (judge only window regions without blending, or treat as opaque); (d) only if drift remains: a guard against colour runaway
- Until fixed, the see-through decision could be switched off (scores still logged) so the fade work can be committed without the toggling

**M5-1 session 2026-12-01 (late): status and handoff**
- Committed with M5-2: the decision is switched off (`kApply = false` in `DisplayWorker::Run`); the score is still computed and decisions are logged as `see-through (not applied) on/off`. In `--log` mode every readback also logs `st age=<ms since last render>: <class>=<score> ...` per live window (debug, uncommitted until this handoff)
- Step (a) data (`--log`, user: 20 s normal use, then Window Peek on Terminal/Firefox 2-3 times): **every window scored 0.88-1.00 for the whole session, including during Peek**, with the glow both changing (age 16 ms) and long stable (age > 1 s). The glow behind peeked-away windows stayed and drifted, to white this time (consistent, unlike the toggling seen while decisions were applied)
- So cause 1 (stale glow) does not explain this session; the fingerprint simply never matches during Peek. Working hypothesis: Windows 11 Peek draws the peeked-away windows as tinted/blurred "glass", so our glow shows through (feedback) but never with our exact bytes. The score-0 matches of the earlier sessions are unexplained (possibly a different situation; all windows of a monitor flipped together)
- "Peek at desktop" (far right of the taskbar) is off by default on Windows 11: Settings → Personalization → Taskbar → Taskbar behaviors → "Select the far corner of the taskbar to show the desktop", plus "Enable Peek" in System Properties → Advanced → Performance
- **Next session, in order:**
  1. See what peeked-away windows look like: run `tools/peek_shots.ps1` (screenshot every second) while the user peeks, compare a window region with the desktop around it (tint? blur? opacity?); optionally also `tools/peek_logger.ps1` again
  2. From that, pick a detection that survives the glass effect, e.g. a looser match (captured ≈ a·ours + b per window, judged on the dither/gradient structure), or a temporal probe (a tiny, invisible change of our output in a window's area and check whether the window's pixels follow), or another Peek signal (UI Automation on the taskbar thumbnails)
  3. Re-check the earlier toggling (Terminal 0.449/0.722) once a decision is applied again: minimum hold time per decision and/or judging only while the glow under the window is stable
  4. If detection stays unreliable: limit the damage of the feedback instead (e.g. no saturation boost and a brightness cap for samples that look like our own glow)
- Tools for this: `tools/peek_shots.ps1`, `tools/peek_logger.ps1`, `tools/fade_test.ps1`; analysis was done with ad-hoc Python over the `--log` output (`st age=` lines)

**M5-1 session 2026-12-02: Peek signal found, capture fingerprint dropped**
- Finding (user tip, confirmed with a probe that logs all top-level windows including hidden ones every 50 ms): while Window Peek is active, **`dwm.exe` owns a hidden, 0-size top-level window of class `LivePreview`**; it is created ~0.3-0.5 s after the thumbnail popup appears and destroyed when the Peek ends (23 Peeks in 90 s, 0.5-1.9 s each; moving between thumbnails destroys and recreates it with ~0.3-0.4 s gaps). `peek_logger` missed it because it only logged visible windows. It says that a Peek is on, not which window is peeked
- Plan:
  1. Remove the see-through experiment: fingerprint in `edge_sample_ps` (glow at t1, alpha score), `CompositeValue` (back into `composite_ps`), readback ring / `PollSeeThrough` / `SeeThroughScores` / `SeeThroughStat` / `glowAgeMs`, the logged decisions and `st age=` lines, `WindowSlot::seeThrough`, `seeThroughCandidate_`, `tools/peek_logger.ps1` and `tools/peek_shots.ps1`. Kept: the HDR luma diagnostics (M5-3) and the frozen-slot discard in `diff_ps` (ghosts, unsettled windows)
  2. Detection: each worker loop checks `FindWindowW(L"LivePreview", nullptr)`. Peek counts as on while the window exists and for 500 ms after it goes (bridges the gaps between thumbnails and DWM's restore animation); after that, colors stay frozen until the next upload, so the glass frames sampled during the Peek never reach the glow
  3. While Peek is on, every window's colors are frozen (no feedback), plus new key `peek=fade|freeze` (default `fade`): `fade` fades all window glow out and back in (`fade_ms`); `freeze` only freezes the colors (glow stays visible behind the glass windows). While the desktop is covered (capture paused), a Peek doesn't resume the capture (user decision), but fades still render from the samples we have (user check found peek=fade acting like freeze there: the paused path skipped rendering)
  4. `--log`: `peek on/off` lines
- Not covered: keeping the glow of the peeked window only (would need the Peek target)
- **Done 2026-12-02** (user check: works, both modes, also with a full-screen app). Also checked with a fake `LivePreview` window (`--log`: `Window Peek on` / `off`)
- **Simplified 2026-12-02 (user decision): freeze only.** The `peek` key and the fade mode are removed, together with what only fade needed (fade target during Peek, rendering fades while the desktop is covered). During Peek the glow stays with its colors held

**M5-3 HDR: difference confirmed (user screenshots: brighter, less saturated with HDR on)**
- Log (new `display:` line per monitor build, and mean edge-sample luma in `--log`): HDR on → SDR content white 240 nits (SDR mode: 80). Captured edge samples of the same windows: sRGB luma 37–51 with HDR off, **77–82 with HDR on**: the 8-bit duplication of the HDR desktop maps SDR content brighter (and clips highlights, which also loses saturation), so our input is already different. The output side (DWM showing our 8-bit SDR glow at 240 nits with the piecewise sRGB curve) likely adds to it
- Next steps, in order: (a) capture side: duplicate as FP16 (`DuplicateOutput1` with `R16G16B16A16_FLOAT`, scRGB) when HDR is on and normalize by SDR white / 80, so edge colours match SDR mode; compare the logged sample luma; (b) output side: FP16 scRGB swap chain in HDR mode writing `pow(srgb, 2.2) × SDRwhite / 80` (SDR-monitor look), compare screenshots; (c) saturation: HDR mode shows sRGB colours accurately, SDR mode on a wide-gamut panel stretches them; decide with the user whether to match that

---

## 9. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Changes to the Win11 24H2+ desktop window structure (WorkerW) | Wallpaper attach fails → product does not work at all | M0 verification on the real machine, reference Lively's handling, structure-detection logic plus fallback |
| Insider build (26300) changes behavior | Breaks after updates | Isolate the attach logic in a separate module and keep debug logging |
| Desktop Duplication limits (secure desktop, DRM, hybrid GPU) | Temporary capture loss | Recover on ACCESS_LOST and keep the last colors |
| Banding in dark gradients | Visual quality drop | Dithering / 10-bit swap chain |
| Feedback through translucent windows | Glow brightens gradually | gain < 1, EMA, exclusion list |

---

## 10. Open Items (decide later)
- Whether to build a settings UI (MVP uses tray + INI; consider ImGui in M3 or later)
- ~~Distribution format~~ → portable zip (M4)
- ~~Product name and icon~~ → **HaloWall** (M6, §8.4 item 4), generated icon (`tools/make_icon.py`, M4)
