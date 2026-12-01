# HaloWall

A Windows desktop wallpaper that makes the area around each window glow in that window's content colors, like a TV's bias lighting. (Named Ambi-Lightin before 0.1.0.)

- Plan: [plan/PLAN.md](plan/PLAN.md) (reference image: [plan/example.jpg](plan/example.jpg))
- Toolchain: C++20 · Win32 · Direct3D 11 · HLSL · CMake + Ninja (VS2022-bundled MSVC)

## Progress
| Stage | Status |
|---|---|
| M0 Spikes (wallpaper layer attach, Desktop Duplication) | ✅ passed — [spikes/m0/README.md](spikes/m0/README.md) |
| M1 MVP (window tracking + glow, primary monitor, tray) | ✅ done |
| M2 Quality (pause conditions, recovery, settings, resource targets) | ✅ done |
| M2.5 Glow look (light spread, edge gaps, brightness compression) | ✅ done |
| M3 Expansion (multi-monitor, start with Windows) | ✅ done — [PLAN §5.4.2](plan/PLAN.md) |
| M3.5 Drag flicker (window-aligned edge sampling) | ✅ done — [PLAN §8.2](plan/PLAN.md) |
| M4 Distribution (static CRT, icon, portable zip 0.1.0) | 🔶 implemented, awaiting a run on another PC — [PLAN §8.3](plan/PLAN.md) |
| M5 Behaviour fixes (fade on show/hide, Window Peek, HDR) | 🔶 fade done; Window Peek under investigation; HDR planned — [PLAN §8.5](plan/PLAN.md) |

Settings: `%APPDATA%\HaloWall\config.ini` (tray → Open settings file; saved changes apply immediately)

## Build / Run
```powershell
.\build.cmd                                   # Release (.\build.cmd Debug), runs vcvars64.bat internally
.\build.cmd Release dist                      # portable zip: dist\halowall-<version>-win64.zip
.\build\Release\halowall.exe                  # tray icon: right-click menu (on/off, brightness, settings, start with Windows, exit), double-click to toggle
.\build\Release\halowall.exe --log stats.log --seconds 20   # debug: stats log (GPU time, memory, edge-sample changes), auto-exit
```
