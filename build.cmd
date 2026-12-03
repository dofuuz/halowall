@echo off
rem Builds HaloWall with VS2022 MSVC + bundled CMake/Ninja.   usage: build.cmd [Release^|Debug] [target]
rem   build.cmd Release dist  ->  dist/halowall-<version>-win64.zip
setlocal
set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release
rem An x64 VS environment that is already set up is used as is (CI).
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
cmake -S "%~dp0." -B "%~dp0build\%CONFIG%" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% || exit /b 1
if "%~2"=="" (cmake --build "%~dp0build\%CONFIG%") else (cmake --build "%~dp0build\%CONFIG%" --target %~2)
