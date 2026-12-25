@echo off
rem Double-click this file to install, update or repair PGA TOUR Golf Team Challenge.
rem Windows asks for administrator rights once. Nothing else is needed.
setlocal
cd /d "%~dp0"

fltmc >nul 2>&1
if errorlevel 1 (
    echo Asking Windows for administrator rights...
    set "SELF=%~f0"
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath $env:SELF -Verb RunAs"
    exit /b
)

powershell -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Install-PGA-GVR-Portable.ps1" %*
echo.
echo You can close this window.
pause >nul
