# Ambi-Lightin

A Windows desktop wallpaper that makes the area around each window glow in that window's content colors, like Ambilight.

- Plan: [plan/PLAN.md](plan/PLAN.md) (reference image: [plan/example.jpg](plan/example.jpg))
- Toolchain: C++20 · Win32 · Direct3D 11 · HLSL · CMake + Ninja (VS2022-bundled MSVC)

## Progress
| Stage | Status |
|---|---|
| M0 Spikes (wallpaper layer attach, Desktop Duplication) | ✅ passed — [spikes/m0/README.md](spikes/m0/README.md) |
| M1 MVP (window tracking + glow, primary monitor, tray) | ✅ done |
| M2 Quality (pause conditions, recovery, settings, resource targets) | in progress |

## Build / Run
```powershell
.\build.cmd                                   # Release (.\build.cmd Debug), runs vcvars64.bat internally
.\build\Release\ambi-lightin.exe              # tray icon: right-click menu (on/off, exit), double-click to toggle
.\build\Release\ambi-lightin.exe --log stats.log --seconds 20   # debug: stats log, auto-exit
```
