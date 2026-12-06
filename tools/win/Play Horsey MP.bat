@echo off
rem Double-click this file to play Horsey MP on Windows.
rem
rem It first brings the mod up to the newest Windows build on GitHub (update.ps1;
rem set HMP_NO_UPDATE=1 to skip that), then starts Horsey Game from your Steam
rem install (which it never changes) with the mod loaded. Your ranch in the mod
rem starts as a copy of your real save, kept in run\play\save. In the game press Tab
rem (or click "MP") to host a game or join one with its code. Set PLAY_AS=NAME first
rem for a copy with another name.
setlocal
cd /d "%~dp0"
if "%PLAY_AS%"=="" set PLAY_AS=play
rem One block, read whole before it runs: the update may replace this file.
(
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0update.ps1"
  "%~dp0hmp_launch.exe" %PLAY_AS%
  if errorlevel 1 (
    echo.
    echo Horsey MP did not start. See the message above, and README.txt.
    pause
    exit /b 1
  )
  echo Have fun! This window closes by itself.
  timeout /t 5 >nul
  exit /b 0
)
