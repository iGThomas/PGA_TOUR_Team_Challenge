@echo off
REM Builds PgaShim.dll, PgaLaunch.exe, GvrSqlite.dll and Setup.exe (32-bit). Needs Visual Studio with C++.
REM GvrSqlite.dll needs the .NET 1.1 compiler. Pass the Runtime folder of an installed game:
REM   build.cmd "C:\Games\PGA_GVR\Runtime"
REM Without it, the GvrSqlite.dll in Deploy stays as it is.
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set VSPATH=%%i
if not defined VSPATH ( echo VISUAL STUDIO NOT FOUND & exit /b 1 )
call "%VSPATH%\VC\Auxiliary\Build\vcvars32.bat" >nul 2>&1
cd /d "%~dp0"
if not exist build mkdir build

cl /nologo /LD /MT /EHsc /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /Fo:build\ /Fd:build\ ^
   PgaShim\PgaShim.cpp GvrPrivReg\GvrPrivReg.cpp /IGvrPrivReg /IPgaShim ^
   /link /OUT:build\PgaShim.dll /IMPLIB:build\PgaShim.lib user32.lib advapi32.lib ws2_32.lib
if errorlevel 1 ( echo BUILD FAILED: PgaShim.dll & exit /b 1 )

cl /nologo /MT /EHsc /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /Fo:build\ /Fd:build\ PgaLaunch\PgaLaunch.cpp ^
   /link /SUBSYSTEM:WINDOWS /OUT:build\PgaLaunch.exe user32.lib gdi32.lib
if errorlevel 1 ( echo BUILD FAILED: PgaLaunch.exe & exit /b 1 )
copy /y build\PgaShim.dll ..\Deploy >nul
copy /y build\PgaLaunch.exe ..\Deploy >nul

set COMPLUS_InstallRoot=%~1
set COMPLUS_Version=v1.1.4322
if "%~1"=="" ( echo GvrSqlite.dll skipped, no .NET 1.1 folder given & goto setup )
"%~1\v1.1.4322\csc.exe" /nologo /nowarn:649 /target:library /out:build\GvrSqlite.dll GvrSqlite\GvrSqlite.cs
if errorlevel 1 ( echo BUILD FAILED: GvrSqlite.dll & exit /b 1 )
copy /y build\GvrSqlite.dll ..\Deploy >nul

:setup
call ..\setup\src\build.cmd
