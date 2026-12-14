@echo off
rem GTA III (3) RTX Remix - installer (double-click). Arguments go to installer\install.ps1.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\install.ps1" %*
echo.
pause
