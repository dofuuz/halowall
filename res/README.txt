HaloWall
========

A desktop wallpaper for Windows that makes the area around each window glow in
that window's colors, like a TV's ambient light. The wallpaper behind the glow
is black.

Requirements
------------
- Windows 10 version 2004 or later, or Windows 11; x64.
  Developed and tested on Windows 11 24H2 and later; Windows 10 is untested.
- A GPU with Direct3D 11.

Running
-------
1. Put halowall.exe in any folder and run it. Nothing is installed.
2. A tray icon appears (look in the hidden icons area if you don't see it).
   - Click: open the settings window.
   - Right-click: about, settings, open the settings file, exit.
   Your normal wallpaper comes back as soon as the app exits.

Settings
--------
Click the tray icon (or tray menu -> Settings...). Changes show at once
and are saved right away. Revert takes them back to how they were when the
window opened; Defaults resets them (except the excluded apps).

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

Store and portable versions
---------------------------
HaloWall comes as a portable zip and from the Microsoft Store. The tray menu
and the settings window say which one is running. They are separate installs:
- Only one runs at a time. Starting the other one shows a message.
- The Store version keeps its own settings. On its first run it copies the
  portable version's config.ini, if there is one; after that they are apart.
- Each has its own "Start with Windows". Turn on only one of them: with both
  on, either may be the one that starts. Turning on the Store version's tells
  you if the portable one is on too.

Removing it
-----------
1. Settings window: uncheck "Start with Windows" if you checked it; then
   tray menu -> Exit.
2. Delete halowall.exe and the folder %APPDATA%\HaloWall.
The Store version is removed like any Store app (Settings -> Apps); its
settings go with it.
