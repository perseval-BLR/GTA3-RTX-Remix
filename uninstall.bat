@echo off
rem GTA III (3) RTX Remix - uninstaller.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\uninstall.ps1" %*
echo.
pause
