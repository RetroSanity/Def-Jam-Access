@echo off
rem Takes Def Jam Access out of Def Jam Recompiled. Your saves and the game are not touched.
setlocal
cd /d "%~dp0"
title Def Jam Access - uninstall
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\install.ps1" -Uninstall
echo.
echo Press any key to close this window.
pause >nul
