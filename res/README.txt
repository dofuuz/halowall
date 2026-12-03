HaloWall
========

A desktop wallpaper for Windows that makes the area around each window glow in
that window's colors, like a TV's ambient light. The wallpaper behind the glow
is black.

Requirements
------------
- Windows 11, x64 (developed and tested on Windows 11 24H2 and later).
  Windows 10 may work but is untested.
- A GPU with Direct3D 11.

Running
-------
1. Put halowall.exe in any folder and run it. Nothing is installed.
2. A tray icon appears (look in the hidden icons area if you don't see it).
   - Right-click: settings, turn the light on/off, brightness, open the
     settings file, start with Windows, exit.
   - Double-click: open the settings window.
   Your normal wallpaper comes back as soon as the app exits.

Settings
--------
Tray menu -> Settings... (or a double-click on the icon). Changes show at once;
OK or Apply saves them, Cancel takes them back.
Closing the window (or exiting) with unsaved changes asks first.

They are kept in %APPDATA%\HaloWall\config.ini, which is created with defaults
on the first run and can also be edited directly (tray menu -> Open settings
file); it is applied as soon as you save it. Each setting is explained there.

Notes
-----
- Only the desktop around windows is lit; the light never covers windows.
- While windows cover the whole screen (maximized or fullscreen apps), the
  locked screen or a sleeping display, the app stops capturing and idles.
- Content protected against capture (e.g. some video players and streaming
  sites) cannot be seen by the app, so those windows give no light.

Removing it
-----------
1. Tray menu: uncheck "Start with Windows" if you checked it, then Exit.
2. Delete halowall.exe and the folder %APPDATA%\HaloWall.
