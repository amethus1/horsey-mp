@echo off
rem Double-click this file to play Horsey MP on Windows.
rem
rem It starts Horsey Game from your Steam install (which it never changes) with the
rem mod loaded. Your ranch in the mod starts as a copy of your real save, kept in
rem run\play\save. In the game press Tab (or click "MP") to host a game or join one
rem with its code. Set PLAY_AS=NAME first for a copy with another name.
setlocal
cd /d "%~dp0"
if "%PLAY_AS%"=="" set PLAY_AS=play
hmp_launch.exe %PLAY_AS%
if errorlevel 1 (
  echo.
  echo Horsey MP did not start. See the message above, and README.txt.
  pause
  exit /b 1
)
echo Have fun! This window closes by itself.
timeout /t 5 >nul
