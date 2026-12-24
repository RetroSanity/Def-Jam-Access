@echo off
rem Def Jam Access: puts the mod into your own copy of Def Jam Recompiled.
rem Double-click this. Run it again after Def Jam Recompiled updates itself.
setlocal
cd /d "%~dp0"
title Def Jam Access - install
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\install.ps1" %*
echo.
echo Press any key to close this window.
pause >nul
