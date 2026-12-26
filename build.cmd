@echo off
rem Builds "Game Library.exe" with MinGW g++.   build.cmd test   runs the checks as well.
setlocal
cd /d "%~dp0src"
set FLAGS=-std=gnu++14 -O2 -Wall -Wno-parentheses -Wno-switch -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -ffunction-sections -fdata-sections -static -s -Wl,--gc-sections -Wl,--nxcompat
if "%1"=="test" (
  g++ %FLAGS% library.cpp tests.cpp -ladvapi32 -o "%TEMP%\game-library-tests.exe" || exit /b 1
  "%TEMP%\game-library-tests.exe" || exit /b 1
)
windres app.rc -O coff -o "%TEMP%\game-library-res.o" || exit /b 1
g++ %FLAGS% -mwindows main.cpp library.cpp "%TEMP%\game-library-res.o" -lgdiplus -lgdi32 -luser32 -ladvapi32 -o "..\Game Library.exe" || exit /b 1
echo Built "Game Library.exe"
