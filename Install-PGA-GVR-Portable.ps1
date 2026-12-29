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
$Version = "2026-12-29-pga-portable-0.7"   # 0.7: wide picture (HDPatch), quit key. 0.6: all courses in Play Golf, trackball mode. 0.5: World Tour, dotnetfx.exe is no longer started. 0.3: also runs from the one-file Setup.exe. 0.4: uninstall can be repeated when a file is in use

$SourceRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$SetupFolder = $env:PGA_SETUP_FOLDER     # set by Setup.exe: the folder it was started from (this script then runs from a temporary folder)
$StartedFile = if ($SetupFolder) { "the setup file" } else { "Install.bat" }
$LogDir = Join-Path $env:TEMP "PGA_GVR_Install"
$LogFile = Join-Path $LogDir "install.log"
$script:MountedHere = @()

$Product = "PGA_GVR"
$Edition = "4.0"
$FolderLeaf = "PGA_GVR"
$ShortcutName = "PGA TOUR Team Challenge"
$DisplayTitle = "$ShortcutName (GlobalVR arcade)"
$ProjectUrl = "https://github.com/iGThomas/PGA_TOUR_Team_Challenge"
$MarkerName = "gvr-install.ini"
$SettingsName = "pga_settings.ini"
$WorkName = "_unpack"            # discs are unpacked here, inside the install folder, then moved into place
$SetupDirName = "Setup"
$UninstallKeyBase = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"
$UninstallKeyViews = @($UninstallKeyBase, "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall")
$UninstallPrefix = "PGA_GVR_$Edition"
$PrivateNetVersion = "v1.1.4322"
$PrivateNetBuild = "1.1.4322.2032"   # service pack 1

# Kept by an update, copied to <install>\Backup first, copied to Documents by the uninstall.
$PlayerDataItems = @("GvrPlus\game.db", $SettingsName, "pga_registry.ini", "PlayerData")
$OwnNames = @("PGA_TOUR_GOLF_2006", "GvrPlus", "Hercules", "Runtime", "LOG", "Fonts", "Setup", "Backup", "PlayerData", $WorkName,
              "PgaLaunch.exe", "PgaShim.dll", $SettingsName, "pga_registry.ini", $MarkerName)

# The parts of the disc set. One InstallShield set is spread over three discs.
$DiscParts = @(
    @{ File = "data1.hdr"; Disc = 1; Size = 806713; Sha = "0F1043C3D25DD42676367755081430B6E3D21A035455456EB228D370FD506032" },
    @{ File = "data1.cab"; Disc = 1; Size = 467059 },
    @{ File = "data2.cab"; Disc = 1; Size = 679999488 },
    @{ File = "data3.cab"; Disc = 2; Size = 681984000 },
    @{ File = "data4.cab"; Disc = 3; Size = 436735152 })
$DiscFileCount = 7798
# The unpacker writes these folder names with "_" instead of a space. The game needs the space.
$SpacedFolders = @(@("Game\Default_Files", "Default Files"), @("Game\Default Files\Course_Notes", "Course Notes"))
$BothPrograms = @("MFC71.dll", "msvcr71.dll", "msvcp71.dll", "msvcp71d.dll", "msvcr71d.dll", "msvcr70.dll", "haspms32.dll", "GVRStorageDevice.dll",
                  "DongleStorageDevice.dll", "GVRSDEmulator.dll", "GVR_Resources.dll", "Resources.dll", "PCSCSCR2.dll", "GVRSCR28.dll", "akshasp.dll")
$RoundOnly = @("USBIOExtreme.dll")

$ReleaseFiles = @("Install.bat", $SettingsName, "Tools\unshield.exe", "Deploy\PgaLaunch.exe", "Deploy\PgaShim.dll", "Deploy\GvrSqlite.dll",
                  "Deploy\PLUSDE.dll", "Deploy\sqlite3.dll", "Deploy\game.db", "Patches\scenes.txt", "Patches\pictures.txt",
                  "Dependencies\DotNet11\dotnetfx.exe", "Dependencies\DotNet11\NDP1.1sp1-KB867460-X86.exe")

function Dismount-OurDiscs {
    foreach ($i in $script:MountedHere) { try { Dismount-DiskImage -ImagePath $i | Out-Null; Log "  closed $i" } catch { } }
    $script:MountedHere = @()
}

trap {
    $e = $_.Exception.Message
    try { Log ("FATAL: " + $e + " (line " + $_.InvocationInfo.ScriptLineNumber + ")") } catch { }
    try { Dismount-OurDiscs } catch { }
    $nl = [Environment]::NewLine
    try { if (!$DryRun) { Show-Message ($(if ($Uninstall) { "The uninstall stopped:" } else { "The installation stopped:" }) + $nl + $nl + $e + $nl + $nl + "Details: " + $LogFile) "Error" } } catch { }
    exit 1
}

if (-not ("GvrFontApi" -as [type])) {
Add-Type -Name GvrFontApi -Namespace "" -MemberDefinition @'
[DllImport("gdi32.dll", CharSet=CharSet.Auto)] public static extern int AddFontResource(string lpszFilename);
[DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern int SendMessageTimeout(IntPtr hWnd,int Msg,IntPtr wParam,IntPtr lParam,int flags,int timeout,out IntPtr result);
'@
}

function Log($m) {
    $s = "[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $m
    Write-Host $s
    if (!(Test-Path $LogDir)) { New-Item -ItemType Directory -Force $LogDir | Out-Null }
    Add-Content -Path $LogFile -Value $s
}

function Warn($m) { Write-Host "[!] $m" -ForegroundColor Yellow; Add-Content -Path $LogFile -Value "WARN: $m" }

function New-Dir($p) { if (!(Test-Path $p)) { if ($DryRun) { Log "would create $p"; return }; New-Item -ItemType Directory -Force $p | Out-Null } }

function Test-Admin { $id = [Security.Principal.WindowsIdentity]::GetCurrent(); (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) }

function Test-CanShowDialogs {
    if ($NoGui) { return $false }
    if ([Threading.Thread]::CurrentThread.GetApartmentState() -ne "STA") { return $false }
    try { Add-Type -AssemblyName System.Windows.Forms; Add-Type -AssemblyName System.Drawing; return $true } catch { return $false }
}

function New-DialogOwner {
    # an invisible topmost window, so the dialog opens IN FRONT of the console
    $f = New-Object System.Windows.Forms.Form
    $f.TopMost = $true; $f.ShowInTaskbar = $false; $f.Opacity = 0
    $f.StartPosition = "CenterScreen"; $f.Size = New-Object System.Drawing.Size(1, 1)
    $f.Show(); $f.Activate()
    return $f
}

function Select-Folder($description, $startPath, [switch]$FromComputer) {
    $owner = New-DialogOwner
    try {
        $d = New-Object System.Windows.Forms.FolderBrowserDialog
        $d.Description = $description
        $d.ShowNewFolderButton = !$FromComputer
        if ($FromComputer) { $d.RootFolder = [Environment+SpecialFolder]::MyComputer }
        elseif ($startPath -and (Test-Path $startPath)) { $d.SelectedPath = $startPath }
        if ($d.ShowDialog($owner) -eq [System.Windows.Forms.DialogResult]::OK) { return $d.SelectedPath }
        return $null
    } finally { $owner.Close() }
}

function Show-Message($text, $icon = "Information") {
    if (!(Test-CanShowDialogs)) { return }
    $owner = New-DialogOwner
    try { [void][System.Windows.Forms.MessageBox]::Show($owner, $text, "$ShortcutName installer", "OK", $icon) }
    finally { $owner.Close() }
}

function Get-UnsafeFolderReason($path) {
    try { $full = [IO.Path]::GetFullPath($path).TrimEnd("\") } catch { return "it is not a valid folder name" }
    $ansi = [Text.Encoding]::Default
    if ($ansi.GetString($ansi.GetBytes($full)) -ne $full) { return "its name has letters this old game cannot read (use plain Latin letters, numbers, spaces and _ - .)" }
    if ($full.Length -gt 150) { return "its path is too long for this old game (keep it under 150 characters)" }
    $places = @(
        @([Environment]::GetFolderPath("ProgramFiles"), "Program Files - Windows blocks the game's own saves there"),
        @([Environment]::GetFolderPath("ProgramFilesX86"), "Program Files - Windows blocks the game's own saves there"),
        @($env:OneDrive, "OneDrive - syncing locks the game's files"),
        @($env:OneDriveConsumer, "OneDrive - syncing locks the game's files"),
        @($env:OneDriveCommercial, "OneDrive - syncing locks the game's files"),
        @([Environment]::GetFolderPath("Desktop"), "the Desktop - often synced, and Windows' ransomware protection can block the game"),
        @([Environment]::GetFolderPath("MyDocuments"), "Documents - Windows' ransomware protection can block the game's saves"),
        @([Environment]::GetFolderPath("Windows"), "the Windows folder"))
    foreach ($p in $places) {
        if ($p[0] -and ($full + "\").StartsWith(([string]$p[0]).TrimEnd("\") + "\", [StringComparison]::OrdinalIgnoreCase)) { return "it is inside " + $p[1] }
    }
    return $null
}

function Test-WritableFolder($p) {
    try {
        if (!(Test-Path $p)) { New-Item -ItemType Directory -Force $p -ErrorAction Stop | Out-Null }
        $probe = Join-Path $p ("write-test-" + [Guid]::NewGuid().ToString("N") + ".tmp")
        [IO.File]::WriteAllText($probe, "x"); Remove-Item -LiteralPath $probe -Force
        return $true
    } catch { return $false }
}

function Get-FileSha256($p) {   # PowerShell 2.0 has no Get-FileHash
    $fs = [IO.File]::OpenRead($p)
    try { return ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($fs))).Replace("-", "") }
    finally { $fs.Close() }
}

function Read-InstallMarker($root) {
    $m = @{}
    $p = Join-Path $root $MarkerName
    if (!(Test-Path -LiteralPath $p)) { return $null }
    foreach ($l in (Get-Content -LiteralPath $p)) {
        if ($l -match '^\s*([A-Za-z]+)\s*=\s*(.*?)\s*$') { $m[$matches[1]] = $matches[2] }
    }
    return $m
}

function Test-OurShortcut($lnk, $root) {
    if (!(Test-Path -LiteralPath $lnk)) { return $true }
    try {
        $t = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath
        if (!$t -or !(Test-Path -LiteralPath $t)) { return $true }
        return $t.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)
    } catch { return $false }
}

function Get-PathTag($root) {
    $b = [Text.Encoding]::UTF8.GetBytes($root.TrimEnd('\').ToLowerInvariant())
    return ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b), 0, 4)).Replace("-", "")
}

function Ask-YesNo($text) {
    if (!(Test-CanShowDialogs)) { return $null }
    $owner = New-DialogOwner
    try { return ([System.Windows.Forms.MessageBox]::Show($owner, $text, "$ShortcutName installer", "YesNo", "Question") -eq "Yes") }
    finally { $owner.Close() }
}

function Get-PackageVersion {
    $r = Join-Path $SourceRoot "README.txt"
    if (Test-Path -LiteralPath $r) {
        $l = Get-Content -LiteralPath $r -TotalCount 1
        if ($l -match '^PGA TOUR Team Challenge (\S+)') { return $Matches[1] }
    }
    if ($InstallRoot) { $m = Read-InstallMarker $InstallRoot; if ($m -and $m["Package"]) { return $m["Package"] } }
    return ($Version -replace '^.*-portable-', 'installer ')
}

function Register-Uninstall($root) {
    if ($DryRun) { Log "would add '$DisplayTitle' to Programs and Features"; return }
    $setup = Join-Path $root $SetupDirName
    New-Dir $setup
    $dst = Join-Path $setup (Split-Path -Leaf $PSCommandPath)
    if ($PSCommandPath -ne $dst) { Copy-Item -LiteralPath $PSCommandPath -Destination $dst -Force }
    $key = Join-Path $UninstallKeyBase ($UninstallPrefix + "_" + (Get-PathTag $root))
    if (!(Test-Path $key)) { New-Item -Path $key -Force | Out-Null }
    $ps = Join-Path $env:windir "System32\WindowsPowerShell\v1.0\powershell.exe"
    $ver = Get-PackageVersion
    $kb = [int](((Get-ChildItem -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue | Where-Object { !$_.PSIsContainer } | Measure-Object Length -Sum).Sum) / 1KB)
    $text = [ordered]@{
        DisplayName     = $DisplayTitle
        DisplayVersion  = $ver
        Publisher       = "iGThomas"
        InstallLocation = $root
        DisplayIcon     = (Join-Path $root "PGA_TOUR_GOLF_2006\Bin\PGA_TOUR_GOLF_2006.exe")
        UninstallString = "`"$ps`" -NoProfile -STA -ExecutionPolicy Bypass -File `"$dst`" -Uninstall -InstallRoot `"$root`""
        URLInfoAbout    = $ProjectUrl
        HelpLink        = "$ProjectUrl/issues"
        Comments        = "Installer $Version"
        InstallDate     = (Get-Date).ToString("yyyyMMdd")
    }
    foreach ($n in $text.Keys) { New-ItemProperty -Path $key -Name $n -Value $text[$n] -PropertyType String -Force | Out-Null }
    foreach ($n in "NoModify", "NoRepair") { New-ItemProperty -Path $key -Name $n -Value 1 -PropertyType DWord -Force | Out-Null }
    New-ItemProperty -Path $key -Name EstimatedSize -Value $kb -PropertyType DWord -Force | Out-Null
    Unregister-Uninstall $root (Get-Item $key).Name          # an older duplicate for this folder
    Log "Programs and Features: '$DisplayTitle' $ver ($([int]($kb / 1024)) MB), Uninstall runs $dst"
}

function Unregister-Uninstall($root, $except = "") {
    foreach ($k in @(Get-ChildItem $UninstallKeyViews -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like "$UninstallPrefix*" })) {
        $loc = (Get-ItemProperty -Path $k.PSPath -ErrorAction SilentlyContinue).InstallLocation
        if ($except -and $k.Name -ieq $except) { continue }
        if ($loc -and $loc.TrimEnd('\') -ieq $root.TrimEnd('\')) {
            if ($DryRun) { Log "  would remove the Programs and Features entry $($k.PSChildName)" }
            else { Remove-Item -Path $k.PSPath -Recurse -Force; Log "  removed the Programs and Features entry $($k.PSChildName)" }
        }
    }
}

function Rebuild-Settings($dst, $tpl) {
    if (!(Test-Path -LiteralPath $tpl) -or !(Test-Path -LiteralPath $dst)) { return }
    $vals = @{}; $order = @{}; $secOrder = New-Object System.Collections.ArrayList; $sec = ""
    foreach ($raw in [IO.File]::ReadAllLines($dst)) {
        $l = $raw.Trim()
        if ($l -match '^\[(.+)\]$') { $sec = $Matches[1].Trim(); $sk = $sec.ToLower()
            if (!$vals.ContainsKey($sk)) { $vals[$sk] = @{}; $order[$sk] = New-Object System.Collections.ArrayList; [void]$secOrder.Add($sec) }; continue }
        if (!$l -or $l.StartsWith(";") -or $l.StartsWith("#") -or !$l.Contains("=")) { continue }
        $sk = $sec.ToLower()
        if (!$vals.ContainsKey($sk)) { $vals[$sk] = @{}; $order[$sk] = New-Object System.Collections.ArrayList; [void]$secOrder.Add($sec) }
        $i = $l.IndexOf("="); $k = $l.Substring(0, $i).Trim(); $v = $l.Substring($i + 1).Trim()
        if ($sk -eq "general" -and $k -eq "Mode") { continue }      # had no effect up to 0.2
        if (!$vals[$sk].ContainsKey($k.ToLower())) { [void]$order[$sk].Add($k) }
        $vals[$sk][$k.ToLower()] = $v
    }
    $out = New-Object System.Collections.ArrayList; $used = @{}; $tplSecs = @{}; $sec = ""; $kept = 0
    $flush = {
        param($s)
        if (!$s -or !$vals.ContainsKey($s)) { return }
        $extra = @($order[$s] | Where-Object { !$used.ContainsKey($s + "|" + $_.ToLower()) })
        if ($extra.Count) {
            [void]$out.Add("; Your own settings:")
            foreach ($k in $extra) { [void]$out.Add($k + " = " + $vals[$s][$k.ToLower()]) }
            [void]$out.Add("")
        }
    }
    foreach ($raw in [IO.File]::ReadAllLines($tpl)) {
        $l = $raw.Trim()
        if ($l -match '^\[(.+)\]$') { & $flush $sec; $sec = $Matches[1].Trim().ToLower(); $tplSecs[$sec] = 1; [void]$out.Add($raw); continue }
        if ($l -and !$l.StartsWith(";") -and !$l.StartsWith("#") -and $l.Contains("=")) {
            $i = $raw.IndexOf("="); $kl = $raw.Substring(0, $i).Trim().ToLower()
            if ($vals.ContainsKey($sec) -and $vals[$sec].ContainsKey($kl)) {
                $v = $vals[$sec][$kl]; $used[$sec + "|" + $kl] = 1; $kept++
                [void]$out.Add($raw.Substring(0, $i + 1) + $(if ($v) { " " + $v } else { "" })); continue
            }
        }
        [void]$out.Add($raw)
    }
    & $flush $sec
    foreach ($s in $secOrder) {                         # whole sections the template does not have
        if ($tplSecs.ContainsKey($s.ToLower()) -or !$order[$s.ToLower()].Count) { continue }
        [void]$out.Add(""); [void]$out.Add("[" + $s + "]"); [void]$out.Add("; Your own settings:")
        foreach ($k in $order[$s.ToLower()]) { [void]$out.Add($k + " = " + $vals[$s.ToLower()][$k.ToLower()]) }
    }
    if ($DryRun) { Log "  settings: would rewrite $SettingsName in the new layout ($kept of your values kept)"; return }
    [IO.File]::WriteAllLines($dst, [string[]]$out.ToArray())
    Log "  settings: $SettingsName rewritten in the new layout - $kept of your values kept, new settings at their defaults"
}

function Backup-PlayerData($root, $dest) {
    $have = @($PlayerDataItems | Where-Object { Test-Path -LiteralPath (Join-Path $root $_) })
    if ($have.Count -eq 0) { return $null }
    if ($DryRun) { Log "would back up the player's data ($($have -join ', ')) to $dest"; return $null }
    foreach ($i in $have) {
        $to = Join-Path $dest $i
        New-Item -ItemType Directory -Force (Split-Path -Parent $to) | Out-Null
        Copy-Item -LiteralPath (Join-Path $root $i) -Destination $to -Recurse -Force
    }
    Log "player data backed up ($($have -join ', ')) -> $dest"
    return $dest
}

function Remove-OldBackups($root) {
    $dir = Join-Path $root "Backup"
    $old = @(Get-ChildItem -LiteralPath $dir -ErrorAction SilentlyContinue | Where-Object { $_.PSIsContainer } |
             Sort-Object Name -Descending | Select-Object -Skip 5)
    foreach ($o in $old) { Remove-Item -LiteralPath $o.FullName -Recurse -Force -ErrorAction SilentlyContinue }
}

function Reset-Dir($p) {
    if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath $p) { throw "Could not clear the folder $p - close the game and any window using it, then run $StartedFile again." }
    New-Item -ItemType Directory -Force $p | Out-Null
}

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

# ---------------------------------------------------------------- which folder is ours
# empty / ours (update) / ours-partial (a stopped install) / other:<name> / foreign. The last two are never touched.
function Get-InstallKind($root) {
    if (!(Test-Path -LiteralPath $root)) { return "empty" }
    if (!(Test-Path -LiteralPath $root -PathType Container)) { return "foreign" }
    $items = @(Get-ChildItem -LiteralPath $root -Force -ErrorAction SilentlyContinue)
    if ($items.Count -eq 0) { return "empty" }
    $m = Read-InstallMarker $root
    if ($m) {
        if ($m["Product"] -ne $Product -or $m["Edition"] -ne $Edition) { return ("other:" + $m["Product"] + " " + $m["Edition"]) }
        if ($m["State"] -eq "complete") { return "ours" }
        return "ours-partial"
    }
    return "foreign"
}
function Test-OurKind($kind) { return @("empty", "ours", "ours-partial") -contains $kind }
function Get-KindText($kind) { if ($kind -like "other:*") { return $kind.Substring(6) }; return "other files" }

function Write-InstallMarker($root, $state) {
    if ($DryRun) { Log "would write $MarkerName ($state)"; return }
    $old = Read-InstallMarker $root
    $first = if ($old -and $old["FirstInstalled"]) { $old["FirstInstalled"] } else { (Get-Date).ToString("yyyy-MM-dd HH:mm") }
    $lines = @("; Tells the installer that this folder is its own. Do not edit or copy.", "[Install]", "Product=$Product", "Edition=$Edition",
               "State=$state", "Installer=$Version", "Package=$(Get-PackageVersion)", "FirstInstalled=$first",
               "Updated=$((Get-Date).ToString('yyyy-MM-dd HH:mm'))")
    [IO.File]::WriteAllLines((Join-Path $root $MarkerName), $lines)
}

function Find-ExistingInstalls {
    $cand = @()
    foreach ($k in @(Get-ChildItem $UninstallKeyViews -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like "$UninstallPrefix*" })) {
        $cand += (Get-ItemProperty -Path $k.PSPath -ErrorAction SilentlyContinue).InstallLocation
    }
    foreach ($d in [IO.DriveInfo]::GetDrives()) {
        if ($d.DriveType -eq "Fixed" -and $d.IsReady) { $cand += (Join-Path $d.RootDirectory.FullName "Games\$FolderLeaf") }
    }
    $seen = @{}
    foreach ($c in $cand) {
        if (!$c) { continue }
        $r = ([string]$c).TrimEnd('\')
        if ($seen.ContainsKey($r.ToLowerInvariant())) { continue }
        $seen[$r.ToLowerInvariant()] = $true
        if ((Get-InstallKind $r) -eq "ours") { $r }
    }
}

# ---------------------------------------------------------------- the three discs
function Test-DiscPart($path, $part) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
    if ((Get-Item -LiteralPath $path).Length -ne $part.Size) { return $false }
    return (!$part.Sha -or (Get-FileSha256 $path) -eq $part.Sha)
}

# Looks in one drive or folder and copies every part still missing. A damaged copy is not kept.
function Copy-DiscParts($from, $to) {
    foreach ($p in $DiscParts) {
        $dst = Join-Path $to $p.File
        if (Test-DiscPart $dst $p) { continue }
        $src = Join-Path $from $p.File
        $ok = $false
        try { $ok = Test-DiscPart $src $p } catch { }
        if (!$ok) { continue }
        Log ("  disc {0}: copying {1} ({2:N0} MB) from {3}" -f $p.Disc, $p.File, ($p.Size / 1MB), $from)
        try { Copy-Item -LiteralPath $src -Destination $dst -Force; (Get-Item -LiteralPath $dst).IsReadOnly = $false }
        catch {
            Remove-Item -LiteralPath $dst -Force -ErrorAction SilentlyContinue
            if ($_.Exception.Message -match 'space') { throw }
            Warn "  disc $($p.Disc) could not be read: $($_.Exception.Message)"
        }
    }
}
function Get-MissingDiscs($to) {
    return @($DiscParts | Where-Object { !(Test-DiscPart (Join-Path $to $_.File) $_) } | ForEach-Object { $_.Disc } | Select-Object -Unique)
}

# Opens an ISO file the way a double-click does, and returns its drive. An ISO opened here is closed again at the end.
function Open-Iso($iso) {
    if (!(Get-Command Mount-DiskImage -ErrorAction SilentlyContinue)) { return $null }
    try {
        $img = Get-DiskImage -ImagePath $iso
        if (!$img.Attached) { $img = Mount-DiskImage -ImagePath $iso -Access ReadOnly -PassThru; $script:MountedHere += $iso; Log "  opened $iso" }
        for ($n = 0; $n -lt 20; $n++) {
            $l = (Get-DiskImage -ImagePath $iso | Get-Volume).DriveLetter
            if ($l) { return "${l}:\" }
            Start-Sleep -Milliseconds 250
        }
    } catch { Warn "  $iso could not be opened: $($_.Exception.Message)" }
    return $null
}

# A place can be a drive, a folder with the disc files, a folder with one sub-folder per disc, a folder with ISO files, or one ISO.
function Read-Place($place, $to) {
    if (!$place -or !(Test-Path -LiteralPath $place)) { return }
    if (Test-Path -LiteralPath $place -PathType Leaf) {
        if ($place -like "*.iso") { $d = Open-Iso $place; if ($d) { Copy-DiscParts $d $to } }
        return
    }
    Copy-DiscParts $place $to
    if ((Get-MissingDiscs $to).Count -eq 0) { return }
    foreach ($s in @(Get-ChildItem -LiteralPath $place -ErrorAction SilentlyContinue | Where-Object { $_.PSIsContainer })) { Copy-DiscParts $s.FullName $to }
    foreach ($i in @(Get-ChildItem -LiteralPath $place -Filter *.iso -ErrorAction SilentlyContinue | Where-Object { $_.Length -gt 100MB -and $_.Length -lt 1GB })) {
        if ((Get-MissingDiscs $to).Count -eq 0) { return }
        $d = Open-Iso $i.FullName
        if ($d) { Copy-DiscParts $d $to }
    }
}
function Read-AllDrives($to) {
    foreach ($d in [IO.DriveInfo]::GetDrives()) {
        if ((Get-MissingDiscs $to).Count -eq 0) { return }
        if ($d.IsReady -and $d.DriveType -ne "Network") { Copy-DiscParts $d.RootDirectory.FullName $to }
    }
}

function Get-Discs($to) {
    Log "--- the three game discs ---"
    foreach ($p in $DiscPath) { Read-Place $p $to }
    Read-AllDrives $to
    $beside = if ($SetupFolder) { @($SetupFolder) } else { @($SourceRoot, (Split-Path -Parent $SourceRoot)) }
    if ((Get-MissingDiscs $to).Count) { foreach ($p in $beside) { Read-Place $p $to } }
    while (($miss = @(Get-MissingDiscs $to)).Count) {
        $list = ($miss | ForEach-Object { "disc $_" }) -join ", "
        $nl = [Environment]::NewLine
        if (Test-CanShowDialogs) {
            $owner = New-DialogOwner
            try {
                $a = [System.Windows.Forms.MessageBox]::Show($owner, "Still needed: $list of PGA TOUR Golf Team Challenge 4.0." + $nl + $nl +
                    "Yes = I have put in the next disc, or copied its ISO file next to $StartedFile. Look again." + $nl +
                    "No = let me choose the folder that holds the ISO files." + $nl + "Cancel = stop.", "$ShortcutName installer", "YesNoCancel", "Question")
            } finally { $owner.Close() }
            if ($a -eq "Cancel") { throw "Stopped: $list was not found. Nothing was installed." }
            if ($a -eq "No") { $f = Select-Folder "Choose the folder with the game's ISO files or disc copies." "" -FromComputer; if ($f) { Read-Place $f $to } }
        }
        else {
            Write-Host ""; Write-Host "Still needed: $list. Put in the disc or open its ISO file." -ForegroundColor Cyan
            $f = Read-Host "Then press Enter, or type the folder with the ISO files (q = stop)"
            if ($null -eq $f -or $f -eq "q") { throw "Stopped: $list was not found. Nothing was installed." }
            if ($f) { Read-Place $f.Trim().Trim('"') $to }
        }
        Read-AllDrives $to
        if ((Get-MissingDiscs $to).Count) { foreach ($p in $beside) { Read-Place $p $to } }   # an ISO file copied there meanwhile
    }
    Dismount-OurDiscs
    Log "  all three discs are read"
}

function Expand-Discs($cabs, $out) {
    Log "unpacking the game (about 3 GB, this takes a few minutes) ..."
    $txt = Join-Path $LogDir "unshield.txt"
    $p = Start-Process (Join-Path $SourceRoot "Tools\unshield.exe") -ArgumentList "-d `"$out`" x data1.cab" -WorkingDirectory $cabs -WindowStyle Hidden `
                       -PassThru -RedirectStandardOutput $txt
    $null = $p.Handle
    while (!$p.WaitForExit(15000)) { Log ("  {0:N0} files so far" -f @(Get-ChildItem -LiteralPath $out -Recurse -File -ErrorAction SilentlyContinue).Count) }
    $n = @(Get-ChildItem -LiteralPath $out -Recurse -File -Force).Count
    if ($p.ExitCode -ne 0 -or $n -ne $DiscFileCount) {
        throw "The discs were not unpacked completely ($n of $DiscFileCount files, code $($p.ExitCode)). A disc or ISO file may be damaged, or the drive is full."
    }
    foreach ($f in $SpacedFolders) {
        $bad = Join-Path $out $f[0]
        $good = Join-Path (Split-Path -Parent $bad) $f[1]
        if (Test-Path -LiteralPath $bad) { Rename-Item -LiteralPath $bad -NewName $f[1] }
        if (!(Test-Path -LiteralPath $good)) { throw "The folder '$($f[1])' is missing after unpacking." }
    }
    Log "  $n files unpacked"
}

# A move on the same drive is instant. The unpacked folders become the install.
function Move-Tree($from, $to) {
    if (!(Test-Path -LiteralPath $from)) { throw "Missing on the discs: $from" }
    if (Test-Path -LiteralPath $to) { Remove-Item -LiteralPath $to -Recurse -Force }
    New-Dir (Split-Path -Parent $to)
    Move-Item -LiteralPath $from -Destination $to
}

function Install-Payload($root) {
    $work = Join-Path $root $WorkName
    if ($DryRun) { Log "would read the three discs and unpack them into $root"; return }
    Reset-Dir $work
    $cabs = Join-Path $work "discs"; $out = Join-Path $work "files"
    New-Dir $cabs; New-Dir $out
    Get-Discs $cabs
    Expand-Discs $cabs $out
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
    Remove-Item -LiteralPath $work -Recurse -Force
    Get-ChildItem -LiteralPath $root -Recurse -File | Where-Object { $_.IsReadOnly } | ForEach-Object { $_.IsReadOnly = $false }
    Log "  the game files are in place"
}

# ---------------------------------------------------------------- steps repeated by every update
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
        if (!$from) { Warn "  $($s.File) is not the known original and stays as it is. World Tour or some courses may be missing."; continue }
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

function Install-ProgramFiles($root) {
    Log "--- launcher, database and settings ---"
    if ($DryRun) { Log "  would copy the launcher, the database files and the settings"; return }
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

    $ini = Join-Path $root $SettingsName
    $tpl = Join-Path $SourceRoot $SettingsName
    if (Test-Path -LiteralPath $ini) { Rebuild-Settings $ini $tpl } else { Copy-Item -LiteralPath $tpl -Destination $ini; Log "  new $SettingsName" }

    # The menus' own letter keys would press each button a second time next to the launcher's keyboard and mouse controls.
    $io = Join-Path $game "Shell\Config\GvrIO.xml"
    if (!(Test-Path -LiteralPath "$io.orig")) { Copy-Item -LiteralPath $io -Destination "$io.orig" }
    $enc = [Text.Encoding]::GetEncoding(28591)
    [IO.File]::WriteAllLines($io, [string[]]@([IO.File]::ReadAllLines("$io.orig", $enc) | Where-Object { $_ -notmatch '^\s*<key ' }), $enc)
}

function Install-Shortcuts($root) {
    if ($NoShortcut) { return }
    if ($DryRun) { Log "would create the '$ShortcutName' shortcuts"; return }
    $ws = New-Object -ComObject WScript.Shell
    foreach ($dir in [Environment]::GetFolderPath("Desktop"), [Environment]::GetFolderPath("Programs")) {
        $lnk = Join-Path $dir "$ShortcutName.lnk"
        if (!(Test-OurShortcut $lnk $root)) { $lnk = Join-Path $dir ("$ShortcutName (" + (Split-Path -Leaf $root) + ").lnk") }
        $s = $ws.CreateShortcut($lnk)
        $s.TargetPath = Join-Path $root "PgaLaunch.exe"
        $s.WorkingDirectory = $root
        $s.IconLocation = (Join-Path $root "PGA_TOUR_GOLF_2006\Bin\PGA_TOUR_GOLF_2006.exe") + ",0"
        $s.Description = $DisplayTitle
        $s.Save()
        Log "shortcut: $lnk"
    }
}

function Test-Install($root) {
    Log "--- final check ---"
    if ($DryRun) { Log "  would check every required file"; return }
    $game = "PGA_TOUR_GOLF_2006"
    $need = @("PgaLaunch.exe", "PgaShim.dll", $SettingsName, "GvrPlus\game.db", "GvrPlus\4\schema", "Runtime\$PrivateNetVersion\mscorwks.dll", "LOG",
              "$game\SwapFiles", "$game\LOG", "$game\Default Files\Course Notes", "$game\Courses", "$game\Data", "$game\Players", "$game\Sounds", "$game\ui",
              "$game\Bin\PGA_TOUR_GOLF_2006.exe", "$game\Bin\PGA_TOUR_GOLF_2006.exe.config", "$game\Bin\Engine.dll", "$game\Bin\DXWrap.dll",
              "$game\Shell\Shell.am", "$game\Shell\Bin\AMPlayer.exe", "$game\Shell\Bin\AMPlayer.exe.config", "$game\Shell\Config\GvrIO.xml")
    foreach ($b in "Bin", "Shell\Bin") {
        foreach ($f in $BothPrograms + @("PLUSDE.dll", "sqlite3.dll", "GvrSqlite.dll", "System.dll", "System.Data.dll", "System.Xml.dll")) { $need += "$game\$b\$f" }
    }
    $gone = @($need | Where-Object { !(Test-Path -LiteralPath (Join-Path $root $_)) })
    if ($gone.Count) {
        foreach ($g in $gone) { Warn "  missing: $g" }
        throw ("$($gone.Count) required file(s) are missing after the install, first: $($gone[0]). An antivirus may have removed them. " +
               "Look in Windows Security > Protection history, allow them, and run $StartedFile again.")
    }
    Log "  all $($need.Count) required files are there"
}

function Assert-ReleaseFiles {
    $gone = @($ReleaseFiles | Where-Object { $p = Join-Path $SourceRoot $_; !(Test-Path -LiteralPath $p -PathType Leaf) -or (Get-Item -LiteralPath $p).Length -eq 0 })
    if (!$gone.Count) { Log "installer files: all $($ReleaseFiles.Count) present"; return }
    $nl = [Environment]::NewLine
    throw ("The download is incomplete. Missing:" + $nl + ($gone -join $nl) + $nl + $nl + "An antivirus may have removed them. " +
           "Allow them in Windows Security > Protection history, download it again and run $StartedFile. Nothing was installed.")
}

function Invoke-Uninstall($root) {
    $kind = Get-InstallKind $root
    if (@("ours", "ours-partial") -notcontains $kind) { throw "Not removing $root. It holds $(Get-KindText $kind). Nothing was removed." }
    $nl = [Environment]::NewLine
    $keep = Join-Path ([Environment]::GetFolderPath("MyDocuments")) ("PGA_GVR Backup\" + (Get-Date -Format "yyyyMMdd-HHmmss"))
    if ($DryRun) { Log "would copy the player data to $keep and remove $root"; return }
    if (!$Yes) {
        $q = "Remove $ShortcutName from this PC?" + $nl + $nl + $root + $nl + $nl + "Your scores and settings are copied to Documents\PGA_GVR Backup first."
        $a = Ask-YesNo $q
        if ($null -eq $a) { $a = (Read-Host "$q [y/N]") -match '^[yY]' }
        if (!$a) { Log "uninstall cancelled, nothing was removed"; return }
    }
    Assert-GameClosed $root
    Set-Location -LiteralPath $env:TEMP
    [void](Backup-PlayerData $root $keep)
    foreach ($dir in [Environment]::GetFolderPath("Desktop"), [Environment]::GetFolderPath("Programs")) {
        foreach ($l in @(Get-ChildItem -LiteralPath $dir -Filter "$ShortcutName*.lnk" -ErrorAction SilentlyContinue)) {
            if (Test-OurShortcut $l.FullName $root) { Remove-Item -LiteralPath $l.FullName -Force; Log "removed the shortcut $($l.FullName)" }
        }
    }
    # The uninstaller and the marker file go last: with a file in use, the uninstall can be started again.
    $last = @($SetupDirName, $MarkerName)
    for ($try = 1; $try -le 5; $try++) {
        Get-ChildItem -LiteralPath $root -Force | Where-Object { $last -notcontains $_.Name } | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
        $left = @(Get-ChildItem -LiteralPath $root -Force | Where-Object { $last -notcontains $_.Name })
        if (!$left.Count) { break }
        Start-Sleep -Seconds 1
    }
    if ($left.Count) {
        $f = @($left | ForEach-Object { if ($_.PSIsContainer) { Get-ChildItem -LiteralPath $_.FullName -Recurse -Force -File } else { $_ } } | Select-Object -First 3 | ForEach-Object { $_.FullName })
        throw ("Some files are still in use:" + $nl + ($f -join $nl) + $nl + $nl + "Close every window of the game and of its setup, then uninstall again.")
    }
    Remove-Item -LiteralPath $root -Recurse -Force
    Unregister-Uninstall $root
    Log "removed $root"
    Show-Message ("$ShortcutName was removed." + $nl + $nl + "Your scores and settings were copied to:" + $nl + $(if (Test-Path -LiteralPath $keep) { $keep } else { Split-Path -Parent $keep }))
}

# Files of a running game cannot be replaced.
function Assert-GameClosed($root) {
    $run = @(Get-Process -Name PgaLaunch, AMPlayer, PGA_TOUR_GOLF_2006 -ErrorAction SilentlyContinue | Where-Object {
        $p = $null; try { $p = $_.Path } catch { }
        !$p -or $p.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) })
    if ($run.Count) { throw "The game is still running. Close it and run $StartedFile again." }
}

# ================================================================ run
Log "============================================================"
Log "$DisplayTitle installer $Version"
$os = Get-WmiObject Win32_OperatingSystem
Log "Windows: $($os.Caption) $($os.Version) $($os.OSArchitecture), PowerShell $($PSVersionTable.PSVersion), region $((Get-Culture).Name)"

if (!(Test-Admin) -and !$DryRun) {
    $relaunch = @("-NoProfile", "-STA", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"")
    foreach ($p in $PSBoundParameters.GetEnumerator()) {
        if ($p.Value -is [System.Management.Automation.SwitchParameter]) { if ($p.Value.IsPresent) { $relaunch += "-$($p.Key)" } }
        else { $relaunch += "-$($p.Key)"; $relaunch += ((@($p.Value) | ForEach-Object { "`"$_`"" }) -join ",") }
    }
    Log "asking Windows for administrator rights"
    try { Start-Process -FilePath (Join-Path $PSHOME "powershell.exe") -Verb RunAs -ArgumentList $relaunch | Out-Null; exit 0 }
    catch { throw "Administrator rights are needed to install or remove the game." }
}
if ($Uninstall) {
    if (!$InstallRoot) { throw "Uninstall needs the install folder." }
    Invoke-Uninstall $InstallRoot.TrimEnd("\")
    exit 0
}
Assert-ReleaseFiles

$nl = [Environment]::NewLine
if (!$InstallRoot) {
    foreach ($e in @(Find-ExistingInstalls)) {
        $q = "$ShortcutName is already installed in:" + $nl + $e + $nl + $nl + "Update it now? No disc is needed. Your scores and settings are kept." + $nl + $nl +
             "Yes = update it        No = choose another folder"
        $a = Ask-YesNo $q
        if ($null -eq $a) { $a = (Read-Host "$q [Y/n]") -notmatch '^[nN]' }
        if ($a) { $InstallRoot = $e; break }
    }
}
while (!$InstallRoot) {
    if (Test-CanShowDialogs) {
        $pick = Select-Folder "Where should $ShortcutName be installed?`r`nPick a drive or folder, for example C:\Games. A $FolderLeaf folder is made inside it. About 5.5 GB must be free." $(if (Test-Path "C:\Games") { "C:\Games" } else { "C:\" })
        if (!$pick) { Log "cancelled, nothing was installed"; exit 0 }
    } else {
        $pick = Read-Host "Install inside which drive or folder [C:\Games]"
        if (!$pick) { $pick = "C:\Games" }
    }
    $pick = $pick.TrimEnd("\")
    $try = if (@("ours", "ours-partial") -contains (Get-InstallKind $pick)) { $pick } else { "$pick\$FolderLeaf" }
    $why = Get-UnsafeFolderReason $try
    $k = Get-InstallKind $try
    if (!(Test-OurKind $k)) { $why = "it already holds " + (Get-KindText $k) }
    elseif (!$why -and !$DryRun -and !(Test-WritableFolder $try)) { $why = "Windows does not allow writing there" }
    if (!$why) { $InstallRoot = $try; break }
    Warn "$try cannot be used: $why"
    Show-Message ("The game cannot be installed in:" + $nl + $try + $nl + $nl + "Reason: $why." + $nl + $nl + "Pick a simple folder, for example C:\Games.") "Warning"
}
$InstallRoot = [IO.Path]::GetFullPath($InstallRoot).TrimEnd("\")
if ($InstallRoot -match '^[A-Za-z]:$') { throw "The game needs a folder of its own, not a whole drive." }
$Kind = Get-InstallKind $InstallRoot
if (!(Test-OurKind $Kind)) { throw "Not installing into $InstallRoot. It already holds $(Get-KindText $Kind). Nothing in it was touched." }
$why = Get-UnsafeFolderReason $InstallRoot
if ($why -and $Kind -ne "ours") { throw "Not installing into $InstallRoot because $why. Choose a simple folder, for example C:\Games." }
if (!$DryRun -and !(Test-WritableFolder $InstallRoot)) { throw "Windows does not allow writing to $InstallRoot." }
Assert-GameClosed $InstallRoot

$Update = $Kind -eq "ours" -and !$ForceOverwrite
Log "install folder: $InstallRoot ($(if ($Update) { 'update, no disc needed' } else { "new install, folder was $Kind" }))"
if (!$Update) {
    $free = ([IO.DriveInfo]($InstallRoot.Substring(0, 3))).AvailableFreeSpace
    if ($free -lt 5.5GB) { throw ("Only {0:N1} GB is free on {1}. The install needs 5.5 GB while it unpacks and 3 GB afterwards." -f ($free / 1GB), $InstallRoot.Substring(0, 2)) }
}
if ($Kind -ne "empty") {
    [void](Backup-PlayerData $InstallRoot (Join-Path $InstallRoot ("Backup\" + (Get-Date -Format "yyyyMMdd-HHmmss"))))
    if (!$DryRun) { Remove-OldBackups $InstallRoot }
}
if (!$Update) {
    Write-InstallMarker $InstallRoot "started"      # a stopped install is recognised and done again
    Install-Payload $InstallRoot
}
Install-ProgramFiles $InstallRoot
Edit-Scenes $InstallRoot
Edit-Pictures $InstallRoot
Install-PrivateDotNet $InstallRoot
Install-Fonts $InstallRoot
Test-Install $InstallRoot
Write-InstallMarker $InstallRoot "complete"
Register-Uninstall $InstallRoot
Install-Shortcuts $InstallRoot

Log "DONE. Installed in $InstallRoot"
Log "log: $LogFile"
if (!$DryRun) {
    Show-Message ("$ShortcutName is " + $(if ($Update) { "updated" } else { "installed" }) + " in:" + $nl + $InstallRoot + $nl + $nl +
                  "Start it with the $ShortcutName shortcut on your desktop." + $nl + "Settings: $SettingsName in that folder.")
}
