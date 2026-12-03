# HaloWall

A Windows desktop wallpaper that makes the area around each window glow in that window's content colors, like a TV's bias lighting.

- Plan, design and status: [plan/PLAN.md](plan/PLAN.md)
- Toolchain: C++20 · Win32 · Direct3D 11 · HLSL · CMake + Ninja (VS2022-bundled MSVC)
- Settings: `%APPDATA%\HaloWall\config.ini` (tray → Settings..., or Open settings file; saved changes apply immediately)

## Build / Run
```powershell
.\build.cmd                                   # Release (.\build.cmd Debug), runs vcvars64.bat internally
.\build.cmd Release dist                      # portable zip: dist\halowall-<version>-win64.zip
.\build\Release\halowall.exe                  # tray icon: right-click for the menu, double-click for settings
.\build\Release\halowall.exe --log stats.log --seconds 20   # debug: stats log (GPU time, memory, edge-sample luma), auto-exit
```

## License
[MIT](LICENSE). [Privacy policy](PRIVACY.md): nothing is collected or transmitted.
