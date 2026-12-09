# HaloWall

A desktop wallpaper for Windows that makes the area around each window glow in that window's colors, like the bias lighting behind a TV.

![HaloWall: windows glowing in their own colors on a black desktop](docs/screenshot.png)

- The glow follows each window's content as it changes, moves and resizes
- Multiple monitors and HDR supported
- Idle while the screen is still; one portable exe, nothing installed

## Download

Get the zip from [Releases](https://github.com/dofuuz/halowall/releases), extract it anywhere and run `halowall.exe`.

Requires Windows 10 (2004 or later) or 11, x64, with a Direct3D 11 GPU.

**Not code-signed yet**: SmartScreen may warn about it (*More info → Run anyway*). Each release lists its SHA-256 and a build attestation.

## Usage

Use the tray icon: right-click for the menu, double-click for settings. Your normal wallpaper comes back when HaloWall exits.

Settings are saved in `%APPDATA%\HaloWall\config.ini`, which explains each one.

| Setting | Default | |
|---|---|---|
| `intensity` | 1.0 | Glow strength |
| `radius` | 100 | How far the glow spreads, in px at 100% scaling |
| `saturation` | 1.0 | Color saturation boost |
| `compression` | 1.0 | Evens out bright and dark windows, 0–6 (0 = off) |
| `inset` | 24 | Band along window edges left out of the colors (title bars, scroll bars), px |
| `smoothing_ms` | 150 | How smoothly colors follow content changes (0 = off) |
| `fade_ms` | 200 | Fade when a window appears or disappears (0 = off) |
| `fps` | 60 | Frame rate while something changes, at most the display's refresh rate |
| `exclude` | | Process names that never glow, comma-separated (e.g. `obs64.exe`) |

- Windows with protected content (some video players and streaming sites) give no light
- See-through windows may pick up their own glow; add them to `exclude` in the settings
- HaloWall has no network code; the screen is read only in memory

To remove it: uncheck *Start with Windows* in the tray menu, exit, then delete `halowall.exe` and `%APPDATA%\HaloWall`.

## Development

See [DEVELOPMENT.md](DEVELOPMENT.md).

## License

[MIT](LICENSE)
