# HaloWall: ambient lighting for your desktop

A live wallpaper that casts a glow around windows in their own colors.

![Halowall Startup](docs/anim.webp)

![HaloWall Screenshots](docs/screenshots.webp)

https://github.com/user-attachments/assets/53917912-4264-4b9e-b28e-ac652fac96ec

- The glow follows each window's content as it changes, moves and resizes
- Multiple monitors and HDR supported
- Idle while the screen is still; one portable exe, nothing installed

## Download

Get the zip from [Releases](https://github.com/dofuuz/halowall/releases), extract it anywhere and run `halowall.exe`.

Requires Windows 10 (2004 or later) or 11, x64, with a Direct3D 11 GPU.

## Usage

Use the tray icon: click for settings, right-click for the menu. Your normal wallpaper comes back when HaloWall exits.

Settings are saved in `%APPDATA%\HaloWall\config.ini`.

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
| When GPU busy | 30 fps | While other programs keep the GPU busy (e.g. a game in a window): a lower frame rate, *Pause* (glow off until the GPU is free) or *No change* |
| Excluded apps | | Process names that never glow, comma-separated (e.g. `obs64.exe`) |

- When windows cover a whole monitor (a fullscreen or borderless game, a maximized window), HaloWall pauses on that monitor and costs nothing there. *When GPU busy* only matters for games and other GPU-heavy programs in a window
- Windows with protected content (some video players and streaming sites) give no light
- See-through windows may pick up their own glow; add them to *Excluded apps* in the settings
- NVIDIA App takes HaloWall for a game (Alt+Z notice, capture and filters aim at it): check *NVIDIA: no overlay, no G-SYNC* in the settings (asks for admin rights). The Store version can't change it itself: run the portable `halowall.exe --nvidia-overlay hide` once as administrator (`default` undoes it); it applies to both versions
- HaloWall has no network code; the screen is read only in memory

To remove it: uncheck *Start with Windows* in the settings, exit, then delete `halowall.exe`.

## Development

See [DEVELOPMENT.md](DEVELOPMENT.md).

## License

[MIT](LICENSE)
