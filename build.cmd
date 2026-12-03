@echo off
rem Builds HaloWall with VS2022 MSVC + bundled CMake/Ninja.   usage: build.cmd [Release^|Debug] [target]
rem   build.cmd Release dist  ->  dist/halowall-<version>-win64.zip
setlocal
set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release
rem An x64 VS environment that is already set up is used as is (CI).
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
rem English compiler messages: Ninja finds header dependencies in them, and misses them when localized messages change
rem with the console code page. A build folder set up with other messages is set up again.
set VSLANG=1033
set FRESH=
rem (backslashes: findstr takes slashes for options)
set "RULES=%~dp0build\%CONFIG%\CMakeFiles\rules.ninja"
if exist "%RULES%" findstr /c:"Note: including file" "%RULES%" >nul || set FRESH=--fresh
cmake %FRESH% -S "%~dp0." -B "%~dp0build\%CONFIG%" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% || exit /b 1
if "%~2"=="" (cmake --build "%~dp0build\%CONFIG%") else (cmake --build "%~dp0build\%CONFIG%" --target %~2)
