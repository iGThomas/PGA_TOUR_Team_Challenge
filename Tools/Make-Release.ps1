# Builds the one-file download: dist\PGA-TOUR-Team-Challenge-<version>-Setup.exe. Run src\build.cmd first.
#   .\Tools\Make-Release.ps1 -Version 0.1
param([Parameter(Mandatory = $true)][string]$Version)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$out = "$repo\dist"
$stub = "$repo\src\Setup\build\Setup.exe"
# Keep in step with $ReleaseFiles in Install-PGA-GVR-Portable.ps1.
$files = 'Install.bat', 'Install-PGA-GVR-Portable.ps1', 'pga_settings.ini', 'Tools\unshield.exe', 'Deploy\PgaLaunch.exe', 'Deploy\PgaShim.dll',
         'Deploy\GvrSqlite.dll', 'Deploy\PLUSDE.dll', 'Deploy\sqlite3.dll', 'Deploy\game.db', 'Patches\scenes.txt', 'Patches\pictures.txt',
         'Dependencies\DotNet11\dotnetfx.exe', 'Dependencies\DotNet11\NDP1.1sp1-KB867460-X86.exe'
foreach ($f in $files) { if (!(Test-Path "$repo\$f")) { throw "missing: $f" } }
if (!(Test-Path $stub)) { throw 'missing: src\Setup\build\Setup.exe (run src\build.cmd)' }
New-Item -ItemType Directory -Force $out | Out-Null
$zip = "$out\package.zip"; $setup = "$out\PGA-TOUR-Team-Challenge-$Version-Setup.exe"
Remove-Item $zip, $setup -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$a = [IO.Compression.ZipFile]::Open($zip, 'Create')
try {
    foreach ($f in $files) { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($a, "$repo\$f", $f.Replace('\', '/'), 'Optimal') }
    $w = New-Object IO.StreamWriter($a.CreateEntry('README.txt').Open())   # the installer reads the version from its first line
    $w.Write("PGA TOUR Team Challenge $Version`r`nDouble-click Install.bat.`r`n"); $w.Close()
} finally { $a.Dispose() }
$s = [IO.File]::ReadAllBytes($stub); $o = [IO.File]::Create($setup)
try {
    $o.Write($s, 0, $s.Length)
    $z = [IO.File]::OpenRead($zip); try { $z.CopyTo($o) } finally { $z.Close() }
    $t = [BitConverter]::GetBytes([long]$s.Length) + [Text.Encoding]::ASCII.GetBytes('PGVRSFX1')
    $o.Write($t, 0, $t.Length)
} finally { $o.Close() }
Remove-Item $zip
'{0:N1} MB  {1}' -f ((Get-Item $setup).Length / 1MB), $setup
