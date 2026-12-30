@echo off
REM Builds build\GvrSetup.exe, the front part of every title's one-file Setup.exe.
REM Make-GvrSetup.ps1 copies it, adds the game's icon and attaches the release package.
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set VSPATH=%%i
if not defined VSPATH ( echo VISUAL STUDIO NOT FOUND & exit /b 1 )
call "%VSPATH%\VC\Auxiliary\Build\vcvars32.bat" >nul 2>&1
cd /d "%~dp0"
if not exist build mkdir build
rc /nologo /fo build\GvrSetup.res GvrSetup.rc
if errorlevel 1 ( echo RESOURCE COMPILE FAILED & exit /b 1 )
cl /nologo /MT /EHsc /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /Fo:build\ /Fd:build\ GvrSetup.cpp /link /OUT:build\GvrSetup.exe /SUBSYSTEM:CONSOLE /MANIFEST:NO build\GvrSetup.res
if errorlevel 1 ( echo BUILD FAILED & exit /b 1 )
echo BUILD_OK
