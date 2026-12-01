Ambi-Lightin
============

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
1. Put ambi-lightin.exe in any folder and run it. Nothing is installed.
2. A tray icon appears (look in the hidden icons area if you don't see it).
   - Right-click: turn the light on/off, brightness, open the settings file,
     start with Windows, exit.
   - Double-click: turn the light on/off.
   Your normal wallpaper comes back as soon as the app exits.

Settings
--------
The settings file is %APPDATA%\Ambi-Lightin\config.ini. It is created with
defaults on the first run and applied as soon as you save it (tray menu ->
Open settings file). Each setting is explained in the file.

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
2. Delete ambi-lightin.exe and the folder %APPDATA%\Ambi-Lightin.
