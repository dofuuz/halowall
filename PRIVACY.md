# HaloWall Privacy Policy

Effective 2026-12-03.

HaloWall does not collect, store or transmit personal information. This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it. It has no networking code, accounts, ads, analytics or update checks.

## What it uses on your PC

- **Screen content**: captured only to compute the glow colors, on the GPU. Frames are never written to disk or sent anywhere. Capture stops while the light is off, the screen is locked, the display is off, or windows cover the whole screen
- **Windows on the desktop**: position, size and visibility, and, only if you list excluded apps, the process names of open windows. Kept in memory only

## What it writes on your PC

- `%APPDATA%\HaloWall\config.ini`: your settings, including the excluded apps you enter
- The `HaloWall` value under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`: only if you turn on "Start with Windows"
- A debug log: only if you start the program with `--log <file>`. It holds monitor size and display information, performance counters and the average brightness of window edges; no images, window titles or process names

To remove everything, turn off "Start with Windows", exit, and delete the program and `%APPDATA%\HaloWall`.

## Contact

Questions: https://github.com/dofuuz/halowall/issues
