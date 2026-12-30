# Builds the one-file download: dist\PGA-TOUR-Team-Challenge-<version>-Setup.exe. Run src\build.cmd first.
#   .\Tools\Make-Release.ps1 -Version 0.1
param([Parameter(Mandatory = $true)][string]$Version)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
# Keep in step with ReleaseFiles in Install-PGA-GVR-Portable.ps1.
$files = 'Install.bat', 'Install-PGA-GVR-Portable.ps1', 'GvrSetup.ps1', 'pga_settings.ini', 'Tools\unshield.exe', 'Deploy\PgaLaunch.exe', 'Deploy\PgaShim.dll',
         'Deploy\GvrSqlite.dll', 'Deploy\PLUSDE.dll', 'Deploy\sqlite3.dll', 'Deploy\game.db', 'Patches\scenes.txt', 'Patches\pictures.txt',
         'Dependencies\DotNet11\dotnetfx.exe', 'Dependencies\DotNet11\NDP1.1sp1-KB867460-X86.exe'
foreach ($f in $files) { if (!(Test-Path "$repo\$f")) { throw "missing: $f" } }
$package = "$repo\dist\package"
if (Test-Path $package) { Remove-Item $package -Recurse -Force }
foreach ($f in $files) {
    New-Item -ItemType Directory -Force (Split-Path -Parent "$package\$f") | Out-Null
    Copy-Item "$repo\$f" "$package\$f"
}
# the installer reads the version from the first line
[IO.File]::WriteAllLines("$package\README.txt", @("PGA TOUR Team Challenge $Version", "Double-click Install.bat."))
& "$repo\setup\Make-GvrSetup.ps1" -Package $package -Out "$repo\dist\PGA-TOUR-Team-Challenge-$Version-Setup.exe" -Title "PGA TOUR Team Challenge setup" `
    -TempName "PGA_GVR_Setup" -Script "Install-PGA-GVR-Portable.ps1" -Admin -IconFile "$repo\setup\PGA_GVR.ico"
Remove-Item $package -Recurse -Force
