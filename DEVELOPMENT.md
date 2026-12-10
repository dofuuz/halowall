# Developing HaloWall

## How it works

HaloWall puts its own window into Explorer's wallpaper layer, behind the desktop icons. One thread per monitor captures the screen with DXGI Desktop Duplication, averages each window's content down to a coarse grid, and treats every window as a light source. The light is blurred through a pyramid of levels whose weights give a soft, far-reaching falloff, then drawn at reduced resolution and scaled up. Rendering runs only while windows or their contents change; otherwise the GPU is idle.

On an RTX 5070 Ti at 4K a frame costs about 0.1 ms of GPU time; memory is about 50 MB with one monitor.

## Building

Requirements: Visual Studio 2022 (MSVC, the Windows SDK, and the bundled CMake and Ninja). No other dependencies.

```powershell
.\build.cmd                    # Release build: build\Release\halowall.exe (.\build.cmd Debug for Debug)
.\build.cmd Release dist       # portable zip: dist\halowall-<version>-win64.zip
.\build.cmd Release package    # Store package (unsigned): dist\halowall-<version>-x64.msix
.\build\Release\halowall.exe --log stats.log --seconds 20   # stats log (frame counts, GPU time, memory), auto-exit
```

Measurement flags (not for normal use): `--fps N` overrides `frame_rate`; `--bench capture` only captures, `--bench nopresent` renders without presenting; `--capture-fps N` takes desktop frames at most N times a second; `--quarter 1` makes the swap chain 1/4 res instead of 1/2.

`tools/game_bench.py` measures what HaloWall costs a game: it records PresentMon and per-process GPU use while you run the game's benchmark, and switches HaloWall between such states with hotkeys from inside the game (see its docstring).

`build.cmd` calls `vcvars64.bat` from the default VS 2022 Community folder; with another edition, run it from an *x64 Native Tools Command Prompt*.

To run the Store package layout locally (needs developer mode):

```powershell
Add-AppxPackage -Register .\build\Release\package\AppxManifest.xml
```

## Source layout

- `src/`: C++20, Win32, Direct3D 11
- `shaders/`: HLSL
- `res/`: icon, manifests, the zip's README
- `tools/`: icon generator, test probes, game benchmark recorder
