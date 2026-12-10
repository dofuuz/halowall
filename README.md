# HaloWall

A desktop wallpaper for Windows that makes the area around each window glow in that window's colors, like the bias lighting behind a TV.

![HaloWall glowing around a video player](docs/screenshot.jpg)

https://github.com/user-attachments/assets/9951d2d7-aafc-459c-acc7-defffdc80963

- The glow follows each window's content as it changes, moves and resizes
- Multiple monitors and HDR supported
- Idle while the screen is still; one portable exe, nothing installed

## Download

Get the zip from [Releases](https://github.com/dofuuz/halowall/releases), extract it anywhere and run `halowall.exe`.

Requires Windows 10 (2004 or later) or 11, x64, with a Direct3D 11 GPU.

**Not code-signed yet**: SmartScreen may warn about it (*More info → Run anyway*). Each release lists its SHA-256 and a build attestation.

## Usage

Use the tray icon: click for settings, right-click for the menu. Your normal wallpaper comes back when HaloWall exits.

Settings are saved in `%APPDATA%\HaloWall\config.ini`, which explains each one.

| Setting | Default | |
|---|---|---|
| Brightness | 1.0 | Glow strength |
| Spread | 75 | How far the glow spreads, in px at 100% scaling |
| Edge trim | 24 | Width of the window border kept out of the light source, px (0 = off) |
| Saturation | 1.0 | Color saturation boost |
| Compression | 1.0 | Evens out bright and dark windows, 0–6 (0 = off) |
| Smoothing | 150 | How smoothly colors follow content changes, ms (0 = off) |
| Fade | 200 | Fade when a window appears or disappears, ms (0 = off) |
| Frame rate | 60 | Renders per second while something changes, at most the display's refresh rate |
| Excluded apps | | Process names that never glow, comma-separated (e.g. `obs64.exe`) |

- Windows with protected content (some video players and streaming sites) give no light
- See-through windows may pick up their own glow; add them to *Excluded apps* in the settings
- NVIDIA App takes HaloWall for a game (Alt+Z notice, capture and filters aim at it): check *Hide from NVIDIA overlay* in the settings (asks for admin rights). The Store version can't change it itself: run the portable `halowall.exe --nvidia-overlay hide` once as administrator (`default` undoes it); it applies to both versions
- HaloWall has no network code; the screen is read only in memory

To remove it: uncheck *Start with Windows* in the settings, exit, then delete `halowall.exe` and `%APPDATA%\HaloWall`.

## Development

See [DEVELOPMENT.md](DEVELOPMENT.md).

## License

[MIT](LICENSE)
