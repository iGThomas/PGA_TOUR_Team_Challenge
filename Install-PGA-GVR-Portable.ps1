<#
  Install-PGA-GVR-Portable.ps1

  Installs the arcade game PGA TOUR Golf Team Challenge 4.0 into one folder, as a normal Windows game.
  Players start it with Setup.exe or Install.bat. The switches below are for support and testing.

  <install>\PGA_TOUR_GOLF_2006\   the game, with its menus in Shell\
  <install>\GvrPlus\game.db       scores and settings of the arcade (SQLite)
  <install>\Runtime\              a private .NET 1.1, nothing is installed into Windows
  <install>\PlayerData\           the game's own player files
  <install>\PgaLaunch.exe         starts the game
  <install>\pga_settings.ini      display, controls, log

  The original setup turns a PC into an arcade cabinet. It is never run here.
#>
# GvrSetup.ps1 holds the general part: folder choice, update, backups, settings, uninstall and disc reading.
# This file holds what only this game needs.
[CmdletBinding()]
param(
    [string]$InstallRoot = "",
    [string[]]$DiscPath = @(),   # drives, folders or ISO files, when the discs are not found by themselves
    [switch]$SkipFonts,
    [switch]$RepairDotNet,       # unpack the private .NET 1.1 again
    [switch]$NoShortcut,
    [switch]$Uninstall,
    [switch]$NoGui,              # no windows, questions are typed
    [switch]$DryRun,             # show what would happen, change nothing
    [switch]$ForceOverwrite,     # install again from the discs over an existing install (player data is kept)
    [switch]$Yes                 # uninstall without asking
)
$ErrorActionPreference = "Stop"
$GameScript = $PSCommandPath
$SettingsName = "pga_settings.ini"
$PrivateNetVersion = "v1.1.4322"
$PrivateNetBuild = "1.1.4322.2032"   # service pack 1
$DiscFileCount = 7798
# The unpacker writes these folder names with "_" instead of a space. The game needs the space.
$SpacedFolders = @(@("Game\Default_Files", "Default Files"), @("Game\Default Files\Course_Notes", "Course Notes"))
$BothPrograms = @("MFC71.dll", "msvcr71.dll", "msvcp71.dll", "msvcp71d.dll", "msvcr71d.dll", "msvcr70.dll", "haspms32.dll", "GVRStorageDevice.dll",
                  "DongleStorageDevice.dll", "GVRSDEmulator.dll", "GVR_Resources.dll", "Resources.dll", "PCSCSCR2.dll", "GVRSCR28.dll", "akshasp.dll")
$RoundOnly = @("USBIOExtreme.dll")

$Game = @{
    Product     = "PGA_GVR"
    Edition     = "4.0"
    Version     = "2026-12-30-pga-portable-0.9"   # 0.9: Game Face. 0.8: ISO files are read directly (no mounting), sharp picture with display scaling. 0.7: wide picture (HDPatch), quit key
    Name        = "PGA TOUR Team Challenge"
    Title       = "PGA TOUR Team Challenge (GlobalVR arcade)"
    FolderLeaf  = "PGA_GVR"
    Url         = "https://github.com/iGThomas/PGA_TOUR_Team_Challenge"
    Publisher   = "iGThomas"
    Launcher    = "PgaLaunch.exe"
    Icon        = "PGA_TOUR_GOLF_2006\Bin\PGA_TOUR_GOLF_2006.exe"
    Settings    = $SettingsName
    Processes   = @("PgaLaunch", "AMPlayer", "PGA_TOUR_GOLF_2006")
    PlayerData  = @("GvrPlus\game.db", $SettingsName, "pga_registry.ini", "PlayerData")
    OwnNames    = @("PGA_TOUR_GOLF_2006", "GvrPlus", "Hercules", "Runtime", "LOG", "Fonts", "Setup", "Backup", "PlayerData", "_unpack",
                    "PgaLaunch.exe", "PgaShim.dll", $SettingsName, "pga_registry.ini", "gvr-install.ini")
    NeedsAdmin  = $true      # the fonts go into Windows
    SpaceGB     = 5.5
    DiscText    = "the three PGA TOUR Golf Team Challenge 4.0 discs"
    BackupName  = "PGA_GVR Backup"
    DropSettings = @("general|mode")   # had no effect up to 0.2
    DiscParts   = @(
        @{ File = "data1.hdr"; Disc = 1; Size = 806713; Sha = "0F1043C3D25DD42676367755081430B6E3D21A035455456EB228D370FD506032" },
        @{ File = "data1.cab"; Disc = 1; Size = 467059 },
        @{ File = "data2.cab"; Disc = 1; Size = 679999488 },
        @{ File = "data3.cab"; Disc = 2; Size = 681984000 },
        @{ File = "data4.cab"; Disc = 3; Size = 436735152 })
    ReleaseFiles = @("Install.bat", "Deploy\PgaLaunch.exe", "Deploy\PgaShim.dll", "Deploy\GvrSqlite.dll",
                     "Deploy\PLUSDE.dll", "Deploy\sqlite3.dll", "Deploy\game.db", "Patches\scenes.txt", "Patches\pictures.txt",
                     "Dependencies\DotNet11\dotnetfx.exe", "Dependencies\DotNet11\NDP1.1sp1-KB867460-X86.exe")
}

if (-not ("GvrFontApi" -as [type])) {
Add-Type -Name GvrFontApi -Namespace "" -MemberDefinition @'
[DllImport("gdi32.dll", CharSet=CharSet.Auto)] public static extern int AddFontResource(string lpszFilename);
[DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern int SendMessageTimeout(IntPtr hWnd,int Msg,IntPtr wParam,IntPtr lParam,int flags,int timeout,out IntPtr result);
'@
}

# ================================================================ discs -> files (new install, -ForceOverwrite)
function Install-GamePayload($root, $work) {
    if ($DryRun) { Log "would read the three discs and unpack them into $root"; return }
    $cabs = Join-Path $work "discs"; $out = Join-Path $work "files"
    New-Dir $cabs; New-Dir $out
    Get-Discs $cabs
    Expand-InstallShield $cabs $out $DiscFileCount "the game (about 3 GB, this takes a few minutes)"
    foreach ($f in $SpacedFolders) {
        $bad = Join-Path $out $f[0]
        $good = Join-Path (Split-Path -Parent $bad) $f[1]
        if (Test-Path -LiteralPath $bad) { Rename-Item -LiteralPath $bad -NewName $f[1] }
        if (!(Test-Path -LiteralPath $good)) { throw "The folder '$($f[1])' is missing after unpacking." }
    }
    Remove-Item -LiteralPath $cabs -Recurse -Force
    $game = Join-Path $root "PGA_TOUR_GOLF_2006"
    Move-Tree (Join-Path $out "Game") $game
    Move-Tree (Join-Path $out "Shell") (Join-Path $game "Shell")
    Move-Tree (Join-Path $out "GvrPlus\schema") (Join-Path $root "GvrPlus\4\schema")
    Move-Tree (Join-Path $out "Hercules") (Join-Path $root "Hercules")
    $sys = Join-Path $out "Windows\system32"
    foreach ($f in $BothPrograms + $RoundOnly) { Copy-Item -LiteralPath (Join-Path $sys $f) -Destination (Join-Path $game "Bin") -Force }
    foreach ($f in $BothPrograms) { Copy-Item -LiteralPath (Join-Path $sys $f) -Destination (Join-Path $game "Shell\Bin") -Force }
    Move-Tree (Join-Path $out "Windows\fonts") (Join-Path $root "Fonts")
    Get-ChildItem -LiteralPath $root -Recurse -File | Where-Object { $_.IsReadOnly } | ForEach-Object { $_.IsReadOnly = $false }
    Log "  the game files are in place"
}

# ================================================================ every run (also updates)
function Install-GameFiles($root) {
    Log "--- launcher, database and settings ---"
    if ($DryRun) { Log "  would copy the launcher and the database files, edit scenes and pictures, check .NET 1.1 and the fonts" }
    else {
        $dep = Join-Path $SourceRoot "Deploy"
        $game = Join-Path $root "PGA_TOUR_GOLF_2006"
        foreach ($d in (Join-Path $game "SwapFiles"), (Join-Path $game "LOG"), (Join-Path $root "LOG")) { New-Dir $d }   # the game never creates these itself
        foreach ($f in "PgaLaunch.exe", "PgaShim.dll") { Copy-Item -LiteralPath (Join-Path $dep $f) -Destination $root -Force }
        $config = '<?xml version="1.0"?><configuration><startup><requiredRuntime version="v1.1.4322" safemode="true"/><supportedRuntime version="v1.1.4322"/></startup></configuration>'
        foreach ($h in @("Bin", "PGA_TOUR_GOLF_2006.exe"), @("Shell\Bin", "AMPlayer.exe")) {
            $bin = Join-Path $game $h[0]
            foreach ($f in "PLUSDE.dll", "sqlite3.dll", "GvrSqlite.dll") { Copy-Item -LiteralPath (Join-Path $dep $f) -Destination $bin -Force }
            [IO.File]::WriteAllText((Join-Path $bin ($h[1] + ".config")), $config)
        }
        $db = Join-Path $root "GvrPlus\game.db"
        if (Test-Path -LiteralPath $db) { Log "  scores and arcade settings kept (game.db)" }
        else { Copy-Item -LiteralPath (Join-Path $dep "game.db") -Destination $db; Log "  new score database" }
        # The menus' own letter keys would press each button a second time next to the launcher's keyboard and mouse controls.
        $io = Join-Path $game "Shell\Config\GvrIO.xml"
        if (!(Test-Path -LiteralPath "$io.orig")) { Copy-Item -LiteralPath $io -Destination "$io.orig" }
        $enc = [Text.Encoding]::GetEncoding(28591)
        [IO.File]::WriteAllLines($io, [string[]]@([IO.File]::ReadAllLines("$io.orig", $enc) | Where-Object { $_ -notmatch '^\s*<key ' }), $enc)
    }
    Edit-Scenes $root
    Edit-Pictures $root
    Install-PrivateDotNet $root
    Install-Fonts $root
}

function Get-GameRequiredFiles($root) {
    $game = "PGA_TOUR_GOLF_2006"
    $need = @("PgaLaunch.exe", "PgaShim.dll", $SettingsName, "GvrPlus\game.db", "GvrPlus\4\schema", "Runtime\$PrivateNetVersion\mscorwks.dll", "LOG",
              "$game\SwapFiles", "$game\LOG", "$game\Default Files\Course Notes", "$game\Courses", "$game\Data", "$game\Players", "$game\Sounds", "$game\ui",
              "$game\Bin\PGA_TOUR_GOLF_2006.exe", "$game\Bin\PGA_TOUR_GOLF_2006.exe.config", "$game\Bin\Engine.dll", "$game\Bin\DXWrap.dll",
              "$game\Shell\Shell.am", "$game\Shell\Bin\AMPlayer.exe", "$game\Shell\Bin\AMPlayer.exe.config", "$game\Shell\Config\GvrIO.xml")
    foreach ($b in "Bin", "Shell\Bin") {
        foreach ($f in $BothPrograms + @("PLUSDE.dll", "sqlite3.dll", "GvrSqlite.dll", "System.dll", "System.Data.dll", "System.Xml.dll")) { $need += "$game\$b\$f" }
    }
    return $need
}

# ================================================================ .NET 1.1, fonts, menu screens
function Invoke-QuietClrCrashes([scriptblock]$Body) {
    $keys = @("HKLM:\SOFTWARE\Microsoft\.NETFramework")
    if (Test-Path "HKLM:\SOFTWARE\WOW6432Node") { $keys += "HKLM:\SOFTWARE\WOW6432Node\Microsoft\.NETFramework" }
    $saved = @()
    foreach ($k in $keys) {
        $old = $null
        try { $old = (Get-ItemProperty -Path $k -Name DbgJITDebugLaunchSetting -ErrorAction Stop).DbgJITDebugLaunchSetting } catch {}
        $saved += ,@($k, $old)
        try {
            if (!(Test-Path $k)) { New-Item -Path $k -Force | Out-Null }
            New-ItemProperty -Path $k -Name DbgJITDebugLaunchSetting -PropertyType DWord -Value 1 -Force | Out-Null
        } catch { Warn "could not set DbgJITDebugLaunchSetting in $k ($($_.Exception.Message))" }
    }
    try { & $Body }
    finally {
        foreach ($s in $saved) {
            try {
                if ($null -eq $s[1]) { Remove-ItemProperty -Path $s[0] -Name DbgJITDebugLaunchSetting -ErrorAction SilentlyContinue }
                else { New-ItemProperty -Path $s[0] -Name DbgJITDebugLaunchSetting -PropertyType DWord -Value $s[1] -Force | Out-Null }
            } catch {}
        }
    }
}

# Both .NET packages are read as archives. The programs themselves are never started.
function Expand-Package($exe, $cab, $dest) {
    $bytes = [IO.File]::ReadAllBytes($exe)
    $text = [Text.Encoding]::GetEncoding(28591).GetString($bytes)   # one char per byte
    $best = $null; $at = 0
    while (($i = $text.IndexOf("MSCF`0`0`0`0", $at, [StringComparison]::Ordinal)) -ge 0) {
        $size = [BitConverter]::ToUInt32($bytes, $i + 8)
        if ($i + $size -le $bytes.Length -and (!$best -or $size -gt $best[1])) { $best = @($i, [int]$size) }
        $at = $i + 4
    }
    $name = Split-Path -Leaf $exe
    if (!$best) { throw "$name has no cabinet inside - the file is damaged. Unzip the release again." }
    $fs = [IO.File]::Create($cab); try { $fs.Write($bytes, $best[0], $best[1]) } finally { $fs.Close() }
    $p = Start-Process (Join-Path $env:windir "System32\expand.exe") -ArgumentList "-F:* `"$cab`" `"$dest`"" -WindowStyle Hidden -Wait -PassThru
    $n = @(Get-ChildItem -LiteralPath $dest -File).Count
    if ($p.ExitCode -ne 0 -or !$n) { throw "$name could not be unpacked (expand.exe exit $($p.ExitCode), $n file(s))" }
    Remove-Item -LiteralPath $cab -Force
    Log ("  {0}: {1} file(s) unpacked ({2:N1} MB)" -f $name, $n, ($best[1] / 1MB))
    return $n
}

function Update-FromSp1($rt, $files) {
    $byName = @{}
    foreach ($f in Get-ChildItem -LiteralPath $rt -Recurse -File) {
        $k = $f.Name.ToLowerInvariant().Replace('.', '_')
        if (!$byName.ContainsKey($k)) { $byName[$k] = @() }
        $byName[$k] += $f.FullName
    }
    $n = 0; $skipped = @()
    foreach ($s in Get-ChildItem -LiteralPath $files -File) {
        if ($s.Name -notmatch '^(?:FL_)?(?<stem>.+?)_{2,}(?:X86)?\.[0-9A-Fa-f]{8}_') { $skipped += $s.Name; continue }
        $stem = $Matches.stem.ToLowerInvariant().Replace('.', '_')
        $hits = $byName[$stem]
        if (!$hits) { $hits = $byName[($stem -replace '_\d+$', '')] }
        if (!$hits) { $k = @($byName.Keys | Where-Object { $_.StartsWith($stem) }); if ($k.Count -eq 1) { $hits = $byName[$k[0]] } }
        if (!$hits) { $skipped += $s.Name; continue }
        foreach ($h in $hits) { Copy-Item -LiteralPath $s.FullName -Destination $h -Force; $n++ }
    }
    Log "  SP1: $n runtime file(s) updated, $($skipped.Count) not used by the game skipped"
}

function Copy-FrameworkTo($rt, $bin) {
    $msKeys = @("B7-7A-5C-56-19-34-E0-89", "B0-3F-5F-7F-11-D5-0A-3A")
    $n = 0; $kept = 0
    foreach ($f in Get-ChildItem -LiteralPath $rt -Filter *.dll) {
        if ($f.Name -ieq "mscorlib.dll") { continue }   # always loaded from the runtime folder itself
        try { [void][Reflection.AssemblyName]::GetAssemblyName($f.FullName) } catch { continue }   # a native DLL
        $dst = Join-Path $bin $f.Name
        if (Test-Path -LiteralPath $dst) {
            $tok = ""
            try { $tok = [BitConverter]::ToString([Reflection.AssemblyName]::GetAssemblyName($dst).GetPublicKeyToken()) } catch {}
            if ($msKeys -notcontains $tok) { $kept++; continue }
            if ((Get-Item -LiteralPath $dst).Length -eq $f.Length -and (Get-Item -LiteralPath $dst).VersionInfo.FileVersion -eq $f.VersionInfo.FileVersion) { continue }
        }
        Copy-Item -LiteralPath $f.FullName -Destination $dst -Force; $n++
    }
    Log ("  .NET libraries copied to ${bin}: $n copied" + $(if ($kept) { ", $kept game file(s) of the same name kept" } else { "" }))
}

function Test-PrivateDotNet($rt) {
    foreach ($f in "mscorlib.dll", "mscorwks.dll", "System.dll", "System.Data.dll", "System.Xml.dll", "csc.exe") {
        if (!(Test-Path -LiteralPath (Join-Path $rt $f))) { return "$f is missing" }
    }
    $t = Join-Path $LogDir "dotnet11_test"
    Reset-Dir $t
    $src = @'
using System; using System.Globalization;
class P {
    static int Main() {
        CultureInfo c = CultureInfo.CurrentCulture;
        string s = (1234567.891).ToString("N", c) + " | " + (12.5m).ToString("C", c) + " | " + DateTime.Now.ToString(c);
        System.Data.DataSet d = new System.Data.DataSet("t"); d.Tables.Add("x");
        Console.WriteLine(Environment.Version + " " + c.Name + " " + s);
        return 42;
    }
}
'@
    [IO.File]::WriteAllText((Join-Path $t "P.cs"), $src)
    [IO.File]::WriteAllText((Join-Path $t "P.exe.config"),
        '<?xml version="1.0"?><configuration><startup><requiredRuntime version="v1.1.4322" safemode="true"/><supportedRuntime version="v1.1.4322"/></startup></configuration>')
    foreach ($f in "System.dll", "System.Data.dll", "System.Xml.dll") { Copy-Item -LiteralPath (Join-Path $rt $f) -Destination $t }   # no global assembly cache
    $out = Join-Path $t "out.txt"
    return Invoke-WithPrivateNet $rt {
        $p = Start-Process (Join-Path $rt "csc.exe") -ArgumentList "/nologo /out:`"$t\P.exe`" /r:System.Data.dll `"$t\P.cs`"" -WorkingDirectory $t `
                           -WindowStyle Hidden -Wait -PassThru -RedirectStandardOutput (Join-Path $t "csc.txt")
        if ($p.ExitCode -ne 0 -or !(Test-Path (Join-Path $t "P.exe"))) {
            $msg = if (Test-Path (Join-Path $t "csc.txt")) { (Get-Content (Join-Path $t "csc.txt") | Select-Object -First 2) -join " " } else { "" }
            return "its C# compiler failed (exit $($p.ExitCode)) $msg"
        }
        $why = Invoke-QuietClrCrashes {
            $q = Start-Process (Join-Path $t "P.exe") -WorkingDirectory $t -WindowStyle Hidden -PassThru -RedirectStandardOutput $out
            $null = $q.Handle   # keep the handle: without it ExitCode is empty after WaitForExit(timeout)
            if (!$q.WaitForExit(30000)) {
                try { $q.Kill() } catch { }
                "a .NET 1.1 test program hung (no exit within 30 s) - the same hang the menus would show"
            }
            elseif ($q.ExitCode -ne 42) { "a .NET 1.1 test program crashed (exit $($q.ExitCode))" }
        }
        if ($why) { return $why }
        $line = if (Test-Path $out) { (Get-Content $out | Select-Object -First 1) } else { "" }
        if ($line -notlike "1.1.4322*") { return "the test program did not run on .NET 1.1 (it reported '$line')" }
        Log "  .NET 1.1 test: $line"
        return $null
    }
}

function Invoke-WithPrivateNet($rt, [scriptblock]$Body) {
    $old = @($env:COMPLUS_InstallRoot, $env:COMPLUS_Version)
    $env:COMPLUS_InstallRoot = Split-Path -Parent $rt
    $env:COMPLUS_Version = $PrivateNetVersion
    try { & $Body }
    finally {
        if ($null -eq $old[0]) { Remove-Item env:COMPLUS_InstallRoot -ErrorAction SilentlyContinue } else { $env:COMPLUS_InstallRoot = $old[0] }
        if ($null -eq $old[1]) { Remove-Item env:COMPLUS_Version -ErrorAction SilentlyContinue } else { $env:COMPLUS_Version = $old[1] }
    }
}

function Install-PrivateDotNet($root) {
    Log "--- private .NET 1.1 (nothing is installed into Windows) ---"
    $rt = Join-Path $root "Runtime\$PrivateNetVersion"
    $bins = @((Join-Path $root "PGA_TOUR_GOLF_2006\Bin"), (Join-Path $root "PGA_TOUR_GOLF_2006\Shell\Bin"))
    if ($DryRun) { Log "  would unpack .NET 1.1 SP1 into $rt and copy its libraries next to both programs"; return }
    if ((Test-Path -LiteralPath (Join-Path $rt "mscorwks.dll")) -and !$RepairDotNet) {
        $why = Test-PrivateDotNet $rt
        if (!$why) { Log "  present and working: $rt"; foreach ($bin in $bins) { Copy-FrameworkTo $rt $bin }; return }
        Warn "  the private .NET 1.1 does not work ($why) - unpacking it again"
    }
    elseif ($RepairDotNet) { Log "  -RepairDotNet: unpacking it again" }

    $dep = Join-Path $SourceRoot "Dependencies"
    $dfx = if ($dep) { Join-Path $dep "DotNet11\dotnetfx.exe" } else { "" }
    $sp1 = if ($dep) { Join-Path $dep "DotNet11\NDP1.1sp1-KB867460-X86.exe" } else { "" }
    foreach ($f in $dfx, $sp1) {
        if (!$f -or !(Test-Path -LiteralPath $f)) { throw "The .NET 1.1 package (Dependencies\DotNet11\dotnetfx.exe and NDP1.1sp1-KB867460-X86.exe) is missing from this folder - unzip the release again." }
    }
    $w = Join-Path $LogDir "dotnet11"; $adm = Join-Path $LogDir "dotnet11_image"; $sp = Join-Path $LogDir "dotnet11_sp1"
    Reset-Dir $w; Reset-Dir $adm; Reset-Dir $sp                    # never anything left by an earlier run
    [void](Expand-Package $dfx (Join-Path $LogDir "dotnet11.cab") $w)
    if (!(Test-Path (Join-Path $w "netfx.msi"))) { throw "dotnetfx.exe does not hold netfx.msi - the file is damaged. Unzip the release again." }
    $p = Start-Process msiexec -ArgumentList "/a `"$w\netfx.msi`" TARGETDIR=`"$adm`" /qn" -Wait -PassThru
    $urt = Get-ChildItem -LiteralPath $adm -Recurse -Filter mscorwks.dll -ErrorAction SilentlyContinue | Select-Object -First 1
    if (!$urt) { throw ".NET 1.1 could not be unpacked to files (msiexec /a exit $($p.ExitCode))" }
    $urt = $urt.DirectoryName
    Log "  unpacked .NET 1.1 ($((Get-Item (Join-Path $urt 'mscorwks.dll')).VersionInfo.FileVersion))"
    if ((Expand-Package $sp1 (Join-Path $LogDir "dotnet11.cab") $sp) -lt 50) { throw "The .NET 1.1 SP1 package is not complete. Unzip the release again." }

    $new = "$rt.new"
    Reset-Dir $new
    foreach ($i in Get-ChildItem -LiteralPath $urt) {
        if ($i.Name -ieq "GAC") { continue }                        # the image's assembly-cache copies: not used
        Copy-Item -LiteralPath $i.FullName -Destination $new -Recurse -Force
    }
    Remove-Item -LiteralPath (Join-Path $new "gdiplus.dll") -Force -ErrorAction SilentlyContinue   # a real install leaves it out (Windows has its own)
    Update-FromSp1 $new $sp
    foreach ($f in "mscorwks.dll", "mscorlib.dll", "System.dll", "System.Data.dll", "System.Xml.dll", "System.Windows.Forms.dll", "System.Drawing.dll") {
        $v = (Get-Item -LiteralPath (Join-Path $new $f)).VersionInfo.FileVersion
        if ($v -ne $PrivateNetBuild) { throw ".NET 1.1 SP1 was not applied: $f is version $v, not $PrivateNetBuild" }
    }
    if (Test-Path -LiteralPath $rt) { Reset-Dir $rt; Remove-Item -LiteralPath $rt -Force }
    Rename-Item -LiteralPath $new -NewName $PrivateNetVersion
    $why = Test-PrivateDotNet $rt
    if ($why) {
        throw (".NET 1.1 was unpacked into $rt but does not run ($why). If an antivirus is active, add the install folder " +
              "and %TEMP%\PGA_GVR_Install as exclusions and run $StartedFile again; otherwise report it with %TEMP%\PGA_GVR_Install\install.log.")
    }
    foreach ($bin in $bins) { Copy-FrameworkTo $rt $bin }
    Remove-Item -LiteralPath $w, $adm, $sp -Recurse -Force -ErrorAction SilentlyContinue
    Log "  .NET 1.1 SP1 ready: $rt"
}

function Install-Fonts($root) {
    if ($SkipFonts) { return }
    Log "--- fonts ---"
    $dst = Join-Path $root "Fonts"
    $files = @(Get-ChildItem -LiteralPath $dst -ErrorAction SilentlyContinue |
               Where-Object { !$_.PSIsContainer -and $_.Extension -match '(?i)^\.(ttf|otf|ttc|fon)$' })
    if ($DryRun) { Log "  would install the missing families from $($files.Count) font file(s)"; return }
    try { Add-Type -AssemblyName System.Drawing -ErrorAction Stop } catch { Warn "  System.Drawing unavailable - skipping registration"; return }
    $installed = (New-Object System.Drawing.Text.InstalledFontCollection).Families | ForEach-Object { $_.Name }
    $winFonts = Join-Path $env:windir "Fonts"
    $key = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Fonts"
    $added = 0; $skipped = 0
    foreach ($f in $files) {
        $fam = $null
        try {   # read from memory: a font opened as a file stays locked until this window is closed
            $b = [IO.File]::ReadAllBytes($f.FullName); $mem = [Runtime.InteropServices.Marshal]::AllocCoTaskMem($b.Length)
            [Runtime.InteropServices.Marshal]::Copy($b, 0, $mem, $b.Length)
            $pfc = New-Object System.Drawing.Text.PrivateFontCollection; $pfc.AddMemoryFont($mem, $b.Length); $fam = $pfc.Families[0].Name
        } catch { }
        if (!$fam) { Warn "  cannot read the family name of $($f.Name) - skipped"; continue }
        if ($installed -contains $fam) { $skipped++; continue }
        try {
            Copy-Item $f.FullName (Join-Path $winFonts $f.Name) -Force
            New-ItemProperty -Path $key -Name "$fam $($f.BaseName) (TrueType)" -Value $f.Name -PropertyType String -Force | Out-Null
            [void][GvrFontApi]::AddFontResource((Join-Path $winFonts $f.Name))
            Log "  installed $fam ($($f.Name))"
            $added++
        }
        catch { Warn "  could not install $fam - $_" }
    }
    if ($added) { $r = [IntPtr]::Zero; [void][GvrFontApi]::SendMessageTimeout([IntPtr]0xffff, 0x001D, [IntPtr]::Zero, [IntPtr]::Zero, 2, 1000, [ref]$r) }
    Log "  $added installed into Windows, $skipped already present"
}

# Changes a few bytes in the menu screens (Patches\scenes.txt). A file that is not the known original stays as it is.
function Edit-Scenes($root) {
    Log "--- menu screens ---"
    $shell = Join-Path $root "PGA_TOUR_GOLF_2006\Shell"
    $scenes = @(); $cur = $null
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $SourceRoot "Patches\scenes.txt"))) {
        if ($line -match '^\s*(#|$)') { continue }
        if ($line -match '^file (.+) ([0-9a-f]{64}) ([0-9a-f]{64})$') { $cur = @{ File = $Matches[1]; Old = $Matches[2]; New = $Matches[3]; Edits = @() }; $scenes += $cur; continue }
        $cur.Edits += ,$line.Split(' ')
    }
    if ($DryRun) { Log "  would change $($scenes.Count) menu screens"; return }
    foreach ($s in $scenes) {
        $path = Join-Path $shell $s.File
        $have = if (Test-Path -LiteralPath $path) { Get-FileSha256 $path } else { "" }
        if ($have -eq $s.New) { Log "  $($s.File): already changed"; continue }
        $from = @($path, "$path.orig") | Where-Object { (Test-Path -LiteralPath $_) -and (Get-FileSha256 $_) -eq $s.Old } | Select-Object -First 1
        if (!$from) { Warn "  $($s.File) is not the known original and stays as it is. World Tour, Game Face or some courses may be missing."; continue }
        $b = [IO.File]::ReadAllBytes($from)
        foreach ($e in $s.Edits) {
            $at = [Convert]::ToInt32($e[0], 16)
            for ($i = 0; $i -lt $e[1].Length / 2; $i++) { $b[$at + $i] = [Convert]::ToByte($e[1].Substring($i * 2, 2), 16) }
        }
        if ($from -eq $path) { Copy-Item -LiteralPath $path -Destination "$path.orig" -Force }
        [IO.File]::WriteAllBytes($path, $b)
        if ((Get-FileSha256 $path) -ne $s.New) { Copy-Item -LiteralPath "$path.orig" -Destination $path -Force; throw "$($s.File) could not be changed. The original was put back." }
        Log "  $($s.File): changed"
    }
}

# Reads (or, with $new, writes) one rectangle of a picture as blue, green, red bytes.
function Use-PictureArea($bmp, $area, [byte[]]$new) {
    $fmt = [Drawing.Imaging.PixelFormat]::Format24bppRgb
    $d = $bmp.LockBits($area, [Drawing.Imaging.ImageLockMode]::ReadWrite, $fmt)
    try {
        $line = $area.Width * 3
        $b = if ($new) { $new } else { New-Object byte[] ($line * $area.Height) }
        for ($y = 0; $y -lt $area.Height; $y++) {
            $row = New-Object IntPtr ($d.Scan0.ToInt64() + $y * $d.Stride)
            if ($new) { [Runtime.InteropServices.Marshal]::Copy($b, $y * $line, $row, $line) } else { [Runtime.InteropServices.Marshal]::Copy($row, $b, $y * $line, $line) }
        }
    } finally { $bmp.UnlockBits($d) }
    return ,$b
}

# Takes an outdated text out of the course pictures (Patches\pictures.txt). A problem here never stops the install.
function Edit-Pictures($root) {
    Log "--- course pictures ---"
    $shell = Join-Path $root "PGA_TOUR_GOLF_2006\Shell"
    $list = @([IO.File]::ReadAllLines((Join-Path $SourceRoot "Patches\pictures.txt")) | Where-Object { $_ -match '^picture ' })
    if ($DryRun) { Log "  would change $($list.Count) pictures"; return }
    Add-Type -AssemblyName System.Drawing
    $sha = [Security.Cryptography.SHA256]::Create()
    $changed = 0; $had = 0
    foreach ($line in $list) {
        $f = $line.Split(' ')
        $path = Join-Path $shell $f[1]
        $bmp = $null; $ms = $null
        try {
            $ms = New-Object IO.MemoryStream (,[IO.File]::ReadAllBytes($path))
            $bmp = New-Object Drawing.Bitmap $ms
            $area = New-Object Drawing.Rectangle ([int]$f[2]), ([int]$f[3]), ([int]$f[4]), ([int]$f[5])
            $b = Use-PictureArea $bmp $area
            $have = [BitConverter]::ToString($sha.ComputeHash($b)).Replace("-", "").ToLower()
            if ($have -eq $f[7]) { $had++; continue }
            if ($have -ne $f[6]) { Warn "  $($f[1]) is not the known original and stays as it is."; continue }
            $z = New-Object IO.Compression.DeflateStream ((New-Object IO.MemoryStream (,[Convert]::FromBase64String($f[8]))), [IO.Compression.CompressionMode]::Decompress)
            $x = New-Object byte[] $b.Length
            $n = 0; while ($n -lt $x.Length) { $got = $z.Read($x, $n, $x.Length - $n); if ($got -le 0) { break }; $n += $got }
            for ($i = 0; $i -lt $b.Length; $i++) { if ($x[$i]) { $b[$i] = $b[$i] -bxor $x[$i] } }
            if ([BitConverter]::ToString($sha.ComputeHash($b)).Replace("-", "").ToLower() -ne $f[7]) { Warn "  $($f[1]) could not be changed and stays as it is."; continue }
            [void](Use-PictureArea $bmp $area $b)
            $out = New-Object IO.MemoryStream
            $bmp.Save($out, [Drawing.Imaging.ImageFormat]::Png)
            if (!(Test-Path -LiteralPath "$path.orig")) { Copy-Item -LiteralPath $path -Destination "$path.orig" }
            [IO.File]::WriteAllBytes($path, $out.ToArray())
            $changed++
        } catch { Warn "  $($f[1]): $($_.Exception.Message)" }
        finally { if ($bmp) { $bmp.Dispose() }; if ($ms) { $ms.Dispose() } }
    }
    Log "  $changed changed, $had already changed, of $($list.Count)"
}

# ================================================================ run
. (Join-Path $PSScriptRoot "GvrSetup.ps1")
Invoke-GvrSetup
