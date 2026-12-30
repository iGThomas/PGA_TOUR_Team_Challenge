@echo off
rem Double-click to install, update or repair PGA TOUR Team Challenge. Windows asks for administrator rights once.
powershell -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Install-PGA-GVR-Portable.ps1" %*
echo.
echo You can close this window.
pause >nul
