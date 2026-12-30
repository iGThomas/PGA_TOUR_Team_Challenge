<#
  GvrSetup.ps1 - the shared part of every GlobalVR title's installer (dot-sourced).

  A title's installer (Install-<TITLE>.ps1) has the standard param() block, sets $GameScript = $PSCommandPath, fills $Game, defines
  its own stages, dot-sources this file from its own folder and calls Invoke-GvrSetup:

    param([string]$InstallRoot = "", [string[]]$DiscPath = @(), [switch]$NoShortcut, [switch]$Uninstall,
          [switch]$NoGui, [switch]$DryRun, [switch]$ForceOverwrite, [switch]$Yes)
    $Game = @{ Product = "..."; Edition = "..."; ... }          # see the list below
    function Install-GamePayload($root, $work) { ... }           # new install / -ForceOverwrite: discs -> files
    function Install-GameFiles($root) { ... }                    # every run (also updates): our programs, settings
    function Get-GameRequiredFiles($root) { @("...", ...) }      # the final check
    . (Join-Path $PSScriptRoot "GvrSetup.ps1")
    Invoke-GvrSetup

  $Game keys:
    Product, Edition     identity, written to gvr-install.ini; another product/edition is never touched
    Version              installer version stamp (bump on every behaviour change)
    Name, Title          shortcut name; Programs and Features name
    FolderLeaf           folder made inside the place the player picks (C:\Games\<FolderLeaf>)
    Url, Publisher       Programs and Features links
    Launcher, Icon       paths inside the install: what the shortcut starts, and its picture
    Settings             the settings ini (template next to the installer; merged on updates)
    Processes            process names of the game (no update or uninstall while one runs)
    PlayerData           kept, backed up before every run, copied to Documents on uninstall
    OwnNames             top-level names the install creates (a stopped install is still ours)
    NeedsAdmin           $true: fonts / HKLM. $false: installs as the player, Programs and Features in HKCU
    SpaceGB              free space needed for a new install (unpacking included)
    DiscText             "the two game discs" (messages)
    DiscParts            @{ File = "data1.hdr" (may hold a sub-folder); Disc = 1; Size = n; Sha = "..." (optional) }
    ReleaseFiles         files the release must hold (the antivirus check)
    BackupName           folder name in Documents for the uninstall's copy of the player data
    Controls             optional: the controls sheet in the install folder (named in the closing message)
    DropSettings         optional: retired settings an update resets to the template, as "section|key" in lower case

  Players only double-click Setup.exe or Install.bat: every stage runs without a switch.
#>

$ErrorActionPreference = "Stop"
$GvrSetupVersion = "2026-12-30-2"   # -2: settings merge keeps the template's "Key = value" style, DropSettings. 2026-12-30: disc-list split, player data put back, HKCU for user installs. 2026-12-28: first shared version

$SourceRoot = $PSScriptRoot             # the release folder: the title's installer sits next to this file
if (!$GameScript) { throw "set `$GameScript = `$PSCommandPath before dot-sourcing GvrSetup.ps1" }
$SetupFolder = $env:GVR_SETUP_FOLDER     # set by Setup.exe: the folder it was started from
$StartedFile = if ($SetupFolder) { "the setup file" } else { "Install.bat" }
$LogDir = Join-Path $env:TEMP ($Game.Product + "_Install")
$LogFile = Join-Path $LogDir "install.log"
$MarkerName = "gvr-install.ini"
$WorkName = "_unpack"
$SetupDirName = "Setup"
$UninstallViews = @("HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall",
                    "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall",
                    "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall")
$UninstallPrefix = $Game.Product + "_" + $Game.Edition

trap {
    $e = $_.Exception.Message
    try { Log ("FATAL: " + $e + " (line " + $_.InvocationInfo.ScriptLineNumber + " of " + (Split-Path -Leaf $_.InvocationInfo.ScriptName) + ")") } catch { }
    $nl = [Environment]::NewLine
    try { if (!$DryRun) { Show-Message ($(if ($Uninstall) { "The uninstall stopped:" } else { "The installation stopped:" }) + $nl + $nl + $e + $nl + $nl + "Details: " + $LogFile) "Error" } } catch { }
    exit 1
}

# ================================================================ basics
function Log($m) {
    $s = "[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $m
    Write-Host $s
    if (!(Test-Path $LogDir)) { New-Item -ItemType Directory -Force $LogDir | Out-Null }
    Add-Content -Path $LogFile -Value $s
}
function Warn($m) { Write-Host "[!] $m" -ForegroundColor Yellow; Add-Content -Path $LogFile -Value "WARN: $m" }
function New-Dir($p) { if (!(Test-Path -LiteralPath $p)) { if ($DryRun) { Log "would create $p"; return }; New-Item -ItemType Directory -Force $p | Out-Null } }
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
    try { [void][System.Windows.Forms.MessageBox]::Show($owner, $text, "$($Game.Name) installer", "OK", $icon) }
    finally { $owner.Close() }
}
function Ask-YesNo($text) {
    if (!(Test-CanShowDialogs)) { return $null }
    $owner = New-DialogOwner
    try { return ([System.Windows.Forms.MessageBox]::Show($owner, $text, "$($Game.Name) installer", "YesNo", "Question") -eq "Yes") }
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
function Get-FileSha256($p) {
    $fs = [IO.File]::OpenRead($p)
    try { return ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($fs))).Replace("-", "") }
    finally { $fs.Close() }
}
function Reset-Dir($p) {
    if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath $p) { throw "Could not clear the folder $p - close the game and any window using it, then run $StartedFile again." }
    New-Item -ItemType Directory -Force $p | Out-Null
}

# ================================================================ which folder is ours
function Read-InstallMarker($root) {
    $m = @{}
    $p = Join-Path $root $MarkerName
    if (!(Test-Path -LiteralPath $p)) { return $null }
    foreach ($l in (Get-Content -LiteralPath $p)) { if ($l -match '^\s*([A-Za-z]+)\s*=\s*(.*?)\s*$') { $m[$matches[1]] = $matches[2] } }
    return $m
}
# empty / ours (update) / ours-partial (a stopped install) / other:<name> / foreign. The last two are never touched.
function Get-InstallKind($root) {
    if (!(Test-Path -LiteralPath $root)) { return "empty" }
    if (!(Test-Path -LiteralPath $root -PathType Container)) { return "foreign" }
    $items = @(Get-ChildItem -LiteralPath $root -Force -ErrorAction SilentlyContinue)
    if ($items.Count -eq 0) { return "empty" }
    $m = Read-InstallMarker $root
    if ($m) {
        if ($m["Product"] -ne $Game.Product -or $m["Edition"] -ne $Game.Edition) { return ("other:" + $m["Product"] + " " + $m["Edition"]) }
        if ($m["State"] -eq "complete") { return "ours" }
        return "ours-partial"
    }
    return "foreign"
}
function Test-OurKind($kind) { return @("empty", "ours", "ours-partial") -contains $kind }
function Get-KindText($kind) { if ($kind -like "other:*") { return $kind.Substring(6) }; return "other files" }

function Get-PackageVersion {
    $r = Join-Path $SourceRoot "README.txt"
    if (Test-Path -LiteralPath $r) {
        $l = Get-Content -LiteralPath $r -TotalCount 1
        if ($l -match ' (\d+\.\d+\S*)\s*$') { return $Matches[1] }
    }
    if ($InstallRoot) { $m = Read-InstallMarker $InstallRoot; if ($m -and $m["Package"]) { return $m["Package"] } }
    return "installer " + $Game.Version
}
function Write-InstallMarker($root, $state) {
    if ($DryRun) { Log "would write $MarkerName ($state)"; return }
    $old = Read-InstallMarker $root
    $first = if ($old -and $old["FirstInstalled"]) { $old["FirstInstalled"] } else { (Get-Date).ToString("yyyy-MM-dd HH:mm") }
    $lines = @("; Tells the installer that this folder is its own. Do not edit or copy.", "[Install]", "Product=$($Game.Product)", "Edition=$($Game.Edition)",
               "State=$state", "Installer=$($Game.Version)", "SetupKit=$GvrSetupVersion", "Package=$(Get-PackageVersion)", "FirstInstalled=$first",
               "Updated=$((Get-Date).ToString('yyyy-MM-dd HH:mm'))")
    [IO.File]::WriteAllLines((Join-Path $root $MarkerName), $lines)
}
function Get-PathTag($root) {
    $b = [Text.Encoding]::UTF8.GetBytes($root.TrimEnd('\').ToLowerInvariant())
    return ([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($b), 0, 4)).Replace("-", "")
}
function Find-ExistingInstalls {
    $cand = @()
    foreach ($k in @(Get-ChildItem $UninstallViews -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like "$UninstallPrefix*" })) {
        $cand += (Get-ItemProperty -Path $k.PSPath -ErrorAction SilentlyContinue).InstallLocation
    }
    foreach ($d in [IO.DriveInfo]::GetDrives()) {
        if ($d.DriveType -eq "Fixed" -and $d.IsReady) { $cand += (Join-Path $d.RootDirectory.FullName "Games\$($Game.FolderLeaf)") }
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
function Assert-GameClosed($root) {
    $run = @(Get-Process -Name $Game.Processes -ErrorAction SilentlyContinue | Where-Object {
        $p = $null; try { $p = $_.Path } catch { }
        !$p -or $p.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) })
    if ($run.Count) { throw "The game is still running. Close it and run $StartedFile again." }
}

# ================================================================ Programs and Features
function Register-Uninstall($root) {
    if ($DryRun) { Log "would add '$($Game.Title)' to Programs and Features"; return }
    $setup = Join-Path $root $SetupDirName
    New-Dir $setup
    $dst = Join-Path $setup (Split-Path -Leaf $GameScript)
    foreach ($f in $GameScript, (Join-Path $SourceRoot "GvrSetup.ps1")) {
        $to = Join-Path $setup (Split-Path -Leaf $f)
        if ($f -ne $to) { Copy-Item -LiteralPath $f -Destination $to -Force }
    }
    $base = if ($Game.NeedsAdmin) { $UninstallViews[0] } else { $UninstallViews[2] }   # a title without admin: always the player's own list
    $key = Join-Path $base ($UninstallPrefix + "_" + (Get-PathTag $root))
    if (!(Test-Path $key)) { New-Item -Path $key -Force | Out-Null }
    $ps = Join-Path $env:windir "System32\WindowsPowerShell\v1.0\powershell.exe"
    $ver = Get-PackageVersion
    $kb = [int](((Get-ChildItem -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue | Where-Object { !$_.PSIsContainer } | Measure-Object Length -Sum).Sum) / 1KB)
    $text = [ordered]@{
        DisplayName     = $Game.Title
        DisplayVersion  = $ver
        Publisher       = $Game.Publisher
        InstallLocation = $root
        DisplayIcon     = (Join-Path $root $Game.Icon)
        UninstallString = "`"$ps`" -NoProfile -STA -ExecutionPolicy Bypass -File `"$dst`" -Uninstall -InstallRoot `"$root`""
        Comments        = "Installer $($Game.Version), setup kit $GvrSetupVersion"
        InstallDate     = (Get-Date).ToString("yyyyMMdd")
    }
    if ($Game.Url) { $text.URLInfoAbout = $Game.Url; $text.HelpLink = "$($Game.Url)/issues" }
    foreach ($n in $text.Keys) { New-ItemProperty -Path $key -Name $n -Value $text[$n] -PropertyType String -Force | Out-Null }
    foreach ($n in "NoModify", "NoRepair") { New-ItemProperty -Path $key -Name $n -Value 1 -PropertyType DWord -Force | Out-Null }
    New-ItemProperty -Path $key -Name EstimatedSize -Value $kb -PropertyType DWord -Force | Out-Null
    Unregister-Uninstall $root (Get-Item $key).Name          # an older duplicate for this folder
    Log "Programs and Features: '$($Game.Title)' $ver ($([int]($kb / 1024)) MB), Uninstall runs $dst"
}
function Unregister-Uninstall($root, $except = "") {
    foreach ($k in @(Get-ChildItem $UninstallViews -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -like "$UninstallPrefix*" })) {
        $loc = (Get-ItemProperty -Path $k.PSPath -ErrorAction SilentlyContinue).InstallLocation
        if ($except -and $k.Name -ieq $except) { continue }
        if ($loc -and $loc.TrimEnd('\') -ieq $root.TrimEnd('\')) {
            if ($DryRun) { Log "  would remove the Programs and Features entry $($k.PSChildName)"; continue }
            try { Remove-Item -Path $k.PSPath -Recurse -Force; Log "  removed the Programs and Features entry $($k.PSChildName)" }
            catch { Warn "  could not remove the Programs and Features entry $($k.PSChildName) (an administrator made it): $($_.Exception.Message)" }
        }
    }
}

# ================================================================ settings and player data
# The player's values go into the new template: new settings arrive with their comments, nothing the
# player set is changed, settings the template does not know are kept under "Your own settings".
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
        if (@($Game.DropSettings) -contains ($sk + "|" + $k.ToLower())) { continue }   # a retired setting: back to the template's
        if (!$vals[$sk].ContainsKey($k.ToLower())) { [void]$order[$sk].Add($k) }
        $vals[$sk][$k.ToLower()] = $v
    }
    $out = New-Object System.Collections.ArrayList; $used = @{}; $tplSecs = @{}; $sec = ""; $kept = 0
    # the template's own style: "Key = value" or "Key=value"
    $eq = if (@([IO.File]::ReadAllLines($tpl) | Where-Object { $_ -match '^\s*[A-Za-z][\w.]*\s+=\s' }).Count) { " = " } else { "=" }
    $flush = {
        param($s)
        if (!$s -or !$vals.ContainsKey($s)) { return }
        $extra = @($order[$s] | Where-Object { !$used.ContainsKey($s + "|" + $_.ToLower()) })
        if ($extra.Count) {
            [void]$out.Add("; Your own settings:")
            foreach ($k in $extra) { [void]$out.Add($k + $eq + $vals[$s][$k.ToLower()]) }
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
                $ws = if ($raw.Substring($i + 1) -match '^([ \t]*)') { $Matches[1] } else { "" }
                [void]$out.Add($raw.Substring(0, $i + 1) + $(if ($v) { $ws + $v } else { "" })); continue
            }
        }
        [void]$out.Add($raw)
    }
    & $flush $sec
    foreach ($s in $secOrder) {                         # whole sections the template does not have
        if ($tplSecs.ContainsKey($s.ToLower()) -or !$order[$s.ToLower()].Count) { continue }
        [void]$out.Add(""); [void]$out.Add("[" + $s + "]"); [void]$out.Add("; Your own settings:")
        foreach ($k in $order[$s.ToLower()]) { [void]$out.Add($k + $eq + $vals[$s.ToLower()][$k.ToLower()]) }
    }
    $name = Split-Path -Leaf $dst
    if ($DryRun) { Log "  settings: would rewrite $name in the new layout ($kept of your values kept)"; return }
    [IO.File]::WriteAllLines($dst, [string[]]$out.ToArray())
    Log "  settings: $name rewritten in the new layout - $kept of your values kept, new settings at their defaults"
}
function Install-Settings($root) {
    $ini = Join-Path $root $Game.Settings
    $tpl = Join-Path $SourceRoot $Game.Settings
    if ($DryRun) { Log "  would write or merge $($Game.Settings)"; return }
    if (Test-Path -LiteralPath $ini) { Rebuild-Settings $ini $tpl } else { Copy-Item -LiteralPath $tpl -Destination $ini; Log "  new $($Game.Settings)" }
}
function Backup-PlayerData($root, $dest) {
    $have = @($Game.PlayerData | Where-Object { Test-Path -LiteralPath (Join-Path $root $_) })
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
# After a new install over an old one (-ForceOverwrite, a stopped install): the player data that lives
# INSIDE the game's folders (records, high scores) was replaced by the disc's - put the player's back.
# Top-level files (settings, registry ini) were never touched and stay as they are.
function Restore-PlayerData($root, $backup) {
    $n = 0
    foreach ($i in @($Game.PlayerData | Where-Object { $_ -match '\\' })) {
        $src = Join-Path $backup $i
        if (!(Test-Path -LiteralPath $src)) { continue }
        $dst = Join-Path $root $i
        if (Test-Path -LiteralPath $src -PathType Container) {
            New-Item -ItemType Directory -Force $dst | Out-Null
            Copy-Item -Path (Join-Path $src "*") -Destination $dst -Recurse -Force
        } else { New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null; Copy-Item -LiteralPath $src -Destination $dst -Force }
        $n++
    }
    if ($n) { Log "  $n of the player's records and scores put back from $backup" }
}
function Remove-OldBackups($root) {
    $dir = Join-Path $root "Backup"
    $old = @(Get-ChildItem -LiteralPath $dir -ErrorAction SilentlyContinue | Where-Object { $_.PSIsContainer } | Sort-Object Name -Descending | Select-Object -Skip 5)
    foreach ($o in $old) { Remove-Item -LiteralPath $o.FullName -Recurse -Force -ErrorAction SilentlyContinue }
}

# ================================================================ discs: drives, folders, ISO files
# ISO files are read directly - also the 2448- and 2352-byte-sector dumps Windows cannot open - so
# nothing is mounted (no administrator rights) and no converted copy is written.
if (-not ("GvrIso" -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Text;
public sealed class GvrIso : IDisposable {
    FileStream fs; int ss, off; long rootLba; int rootLen; bool joliet;
    public int SectorSize { get { return ss; } }
    GvrIso() { }
    public static GvrIso Open(string path) {
        FileStream f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
        int[,] layouts = { { 2048, 0 }, { 2448, 0 }, { 2352, 16 }, { 2448, 16 }, { 2336, 8 } };
        byte[] b = new byte[6];
        for (int i = 0; i < layouts.GetLength(0); i++) {
            long at = 16L * layouts[i, 0] + layouts[i, 1];
            if (at + 6 > f.Length) continue;
            f.Position = at; f.Read(b, 0, 6);
            if (Encoding.ASCII.GetString(b, 1, 5) == "CD001") {
                GvrIso iso = new GvrIso(); iso.fs = f; iso.ss = layouts[i, 0]; iso.off = layouts[i, 1];
                iso.ReadDescriptors(); return iso;
            }
        }
        f.Dispose(); return null;
    }
    byte[] Sector(long lba) { byte[] d = new byte[2048]; fs.Position = lba * ss + off; int n = 0; while (n < 2048) { int r = fs.Read(d, n, 2048 - n); if (r <= 0) break; n += r; } return d; }
    void ReadDescriptors() {
        for (long s = 16; s < 64; s++) {
            byte[] d = Sector(s);
            if (Encoding.ASCII.GetString(d, 1, 5) != "CD001" || d[0] == 255) break;
            bool isJoliet = d[0] == 2 && d[88] == 0x25 && d[89] == 0x2F && (d[90] == 0x40 || d[90] == 0x43 || d[90] == 0x45);
            if (d[0] == 1 && rootLen == 0 || isJoliet) {
                rootLba = BitConverter.ToUInt32(d, 156 + 2); rootLen = (int)BitConverter.ToUInt32(d, 156 + 10); joliet = isJoliet;
                if (isJoliet) break;
            }
        }
        if (rootLen == 0) throw new Exception("no ISO 9660 volume");
    }
    // Finds "dir\file" (case ignored). size = -1 when missing.
    public long Find(string path, out long lba) {
        long dirLba = rootLba; int dirLen = rootLen; lba = 0;
        string[] parts = path.Replace('/', '\\').Split(new char[] { '\\' }, StringSplitOptions.RemoveEmptyEntries);
        for (int p = 0; p < parts.Length; p++) {
            bool found = false;
            for (int s = 0; s * 2048 < dirLen && !found; s++) {
                byte[] d = Sector(dirLba + s);
                int i = 0;
                while (i < 2048 && d[i] != 0) {
                    int len = d[i]; int nl = d[i + 32];
                    if (nl > 0 && !(nl == 1 && (d[i + 33] == 0 || d[i + 33] == 1))) {
                        string name = joliet ? Encoding.BigEndianUnicode.GetString(d, i + 33, nl) : Encoding.ASCII.GetString(d, i + 33, nl);
                        int semi = name.IndexOf(';'); if (semi >= 0) name = name.Substring(0, semi);
                        if (name.EndsWith(".")) name = name.Substring(0, name.Length - 1);
                        if (string.Equals(name, parts[p], StringComparison.OrdinalIgnoreCase)) {
                            long eLba = BitConverter.ToUInt32(d, i + 2); long eLen = BitConverter.ToUInt32(d, i + 10);
                            bool isDir = (d[i + 25] & 2) != 0;
                            if (p == parts.Length - 1) { if (isDir) return -1; lba = eLba; return eLen; }
                            if (!isDir) return -1;
                            dirLba = eLba; dirLen = (int)eLen; found = true; break;
                        }
                    }
                    i += len;
                }
            }
            if (!found) return -1;
        }
        return -1;
    }
    public void CopyOut(long lba, long size, string dest) {
        using (FileStream o = new FileStream(dest, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20)) {
            long left = size;
            if (ss == 2048 && off == 0) {
                fs.Position = lba * 2048; byte[] buf = new byte[1 << 20];
                while (left > 0) { int r = fs.Read(buf, 0, (int)Math.Min(buf.Length, left)); if (r <= 0) throw new IOException("the ISO file ends early"); o.Write(buf, 0, r); left -= r; }
            } else {
                byte[] raw = new byte[ss * 256]; long s = lba;
                while (left > 0) {
                    fs.Position = s * ss; int want = (int)Math.Min(256, (left + 2047) / 2048), got = 0, need = want * ss;
                    while (got < need) { int r = fs.Read(raw, got, need - got); if (r <= 0) break; got += r; }
                    if (got < (want - 1) * ss + off + 1) throw new IOException("the ISO file ends early");
                    for (int k = 0; k < want && left > 0; k++) { int n = (int)Math.Min(2048, left); o.Write(raw, k * ss + off, n); left -= n; }
                    s += want;
                }
            }
        }
    }
    public void Dispose() { if (fs != null) fs.Dispose(); fs = null; }
}
'@
}

function Get-DiscPartPath($to, $part) { return (Join-Path $to $part.File) }
function Test-DiscPart($path, $part) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
    if ((Get-Item -LiteralPath $path).Length -ne $part.Size) { return $false }
    return (!$part.Sha -or (Get-FileSha256 $path) -eq $part.Sha)
}
function Get-MissingDiscs($to) {
    return @($Game.DiscParts | Where-Object { !(Test-DiscPart (Get-DiscPartPath $to $_) $_) } | ForEach-Object { $_.Disc } | Select-Object -Unique)
}
function Copy-PartFile($src, $dst, $part, $from) {
    Log ("  disc {0}: copying {1} ({2:N0} MB) from {3}" -f $part.Disc, $part.File, ($part.Size / 1MB), $from)
    New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
    try { Copy-Item -LiteralPath $src -Destination $dst -Force; (Get-Item -LiteralPath $dst).IsReadOnly = $false }
    catch {
        Remove-Item -LiteralPath $dst -Force -ErrorAction SilentlyContinue
        if ($_.Exception.Message -match 'space') { throw }
        Warn "  disc $($part.Disc) could not be read: $($_.Exception.Message)"
    }
    if ((Test-Path -LiteralPath $dst) -and !(Test-DiscPart $dst $part)) { Remove-Item -LiteralPath $dst -Force; Warn "  $($part.File) from $from is damaged (wrong size or checksum), not used" }
}
# Looks in one drive or folder and copies every part still missing. A damaged copy is not kept.
function Copy-DiscParts($from, $to) {
    foreach ($p in $Game.DiscParts) {
        $dst = Get-DiscPartPath $to $p
        if (Test-DiscPart $dst $p) { continue }
        $src = Join-Path $from $p.File
        $ok = $false
        try { $ok = (Test-Path -LiteralPath $src -PathType Leaf) -and (Get-Item -LiteralPath $src).Length -eq $p.Size } catch { }
        if ($ok) { Copy-PartFile $src $dst $p $from }
    }
}
function Copy-IsoParts($iso, $to) {
    $r = $null
    try { $r = [GvrIso]::Open($iso) } catch { Warn "  $iso cannot be read: $($_.Exception.Message)"; return }
    if (!$r) { return }
    try {
        foreach ($p in $Game.DiscParts) {
            $dst = Get-DiscPartPath $to $p
            if (Test-DiscPart $dst $p) { continue }
            $lba = [long]0
            $size = $r.Find($p.File, [ref]$lba)
            if ($size -ne $p.Size) { continue }
            Log ("  disc {0}: copying {1} ({2:N0} MB) out of {3}" -f $p.Disc, $p.File, ($p.Size / 1MB), (Split-Path -Leaf $iso))
            New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
            try { $r.CopyOut($lba, $size, $dst) }
            catch { Remove-Item -LiteralPath $dst -Force -ErrorAction SilentlyContinue; if ($_.Exception.Message -match 'space') { throw }; Warn "  $iso could not be read: $($_.Exception.Message)"; continue }
            if (!(Test-DiscPart $dst $p)) { Remove-Item -LiteralPath $dst -Force; Warn "  $($p.File) in $iso is damaged (wrong checksum), not used" }
        }
    } finally { $r.Dispose() }
}
# A place can be a drive, a folder with the disc files, a folder with one sub-folder per disc, a folder with ISO files, or one ISO.
function Read-Place($place, $to) {
    if (!$place -or !(Test-Path -LiteralPath $place)) { return }
    if (Test-Path -LiteralPath $place -PathType Leaf) { if ($place -like "*.iso" -or $place -like "*.img" -or $place -like "*.bin") { Copy-IsoParts $place $to }; return }
    Copy-DiscParts $place $to
    if ((Get-MissingDiscs $to).Count -eq 0) { return }
    foreach ($s in @(Get-ChildItem -LiteralPath $place -ErrorAction SilentlyContinue | Where-Object { $_.PSIsContainer })) { Copy-DiscParts $s.FullName $to }
    foreach ($i in @(Get-ChildItem -LiteralPath $place -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -match '^\.(iso|img|bin)$' -and $_.Length -gt 1MB -and $_.Length -lt 9GB })) {
        if ((Get-MissingDiscs $to).Count -eq 0) { return }
        Copy-IsoParts $i.FullName $to
    }
}
function Read-AllDrives($to) {
    foreach ($d in [IO.DriveInfo]::GetDrives()) {
        if ((Get-MissingDiscs $to).Count -eq 0) { return }
        if ($d.IsReady -and $d.DriveType -ne "Network") { Copy-DiscParts $d.RootDirectory.FullName $to }
    }
}
# Gathers every disc part into $to: the -DiscPath places, every drive, the folder Setup.exe or
# Install.bat is in; then asks until all are there.
function Get-Discs($to) {
    Log "--- $($Game.DiscText) ---"
    # powershell -File passes "a.iso","b.iso" as ONE string "a.iso,b.iso": split it when it is not a path itself
    $places = @(foreach ($p in $DiscPath) { if ($p -and !(Test-Path -LiteralPath $p) -and $p -match '[,;]') { $p -split '[,;]' | ForEach-Object { $_.Trim().Trim('"') } } else { $p } })
    foreach ($p in $places) { Read-Place $p $to }
    Read-AllDrives $to
    $beside = if ($SetupFolder) { @($SetupFolder) } else { @($SourceRoot, (Split-Path -Parent $SourceRoot)) }
    if ((Get-MissingDiscs $to).Count) { foreach ($p in $beside) { Read-Place $p $to } }
    while (($miss = @(Get-MissingDiscs $to)).Count) {
        $list = ($miss | ForEach-Object { "disc $_" }) -join ", "
        $nl = [Environment]::NewLine
        if (Test-CanShowDialogs) {
            $owner = New-DialogOwner
            try {
                $a = [System.Windows.Forms.MessageBox]::Show($owner, "Still needed: $list of $($Game.DiscText)." + $nl + $nl +
                    "Yes = I have put in the disc, or copied its ISO file next to $StartedFile. Look again." + $nl +
                    "No = let me choose the folder that holds the ISO files." + $nl + "Cancel = stop.", "$($Game.Name) installer", "YesNoCancel", "Question")
            } finally { $owner.Close() }
            if ($a -eq "Cancel") { throw "Stopped: $list was not found. Nothing was installed." }
            if ($a -eq "No") { $f = Select-Folder "Choose the folder with the game's ISO files or disc copies." "" -FromComputer; if ($f) { Read-Place $f $to } }
        }
        else {
            Write-Host ""; Write-Host "Still needed: $list. Put in the disc, or type the folder with the ISO files." -ForegroundColor Cyan
            $f = Read-Host "Then press Enter, or type the folder (q = stop)"
            if ($null -eq $f -or $f -eq "q") { throw "Stopped: $list was not found. Nothing was installed." }
            if ($f) { Read-Place $f.Trim().Trim('"') $to }
        }
        Read-AllDrives $to
        if ((Get-MissingDiscs $to).Count) { foreach ($p in $beside) { Read-Place $p $to } }
    }
    Log "  every disc part is read"
}

# Unpacks an InstallShield cabinet set (data1.hdr + data1.cab ...) with unshield. $expect = file count, 0 = do not check.
function Expand-InstallShield($cabs, $out, $expect, $label) {
    $tool = Join-Path $SourceRoot "Tools\unshield.exe"
    Log "unpacking $label ..."
    $txt = Join-Path $LogDir ("unshield-" + (Split-Path -Leaf $out) + ".txt")
    New-Dir $out
    $p = Start-Process $tool -ArgumentList "-d `"$out`" x data1.cab" -WorkingDirectory $cabs -WindowStyle Hidden -PassThru -RedirectStandardOutput $txt
    $null = $p.Handle
    while (!$p.WaitForExit(15000)) { Log ("  {0:N0} files so far" -f @(Get-ChildItem -LiteralPath $out -Recurse -File -ErrorAction SilentlyContinue).Count) }
    $n = @(Get-ChildItem -LiteralPath $out -Recurse -File -Force -ErrorAction SilentlyContinue).Count
    if ($p.ExitCode -ne 0 -or ($expect -and $n -ne $expect)) {
        throw "$label was not unpacked completely ($n of $expect files, code $($p.ExitCode)). A disc or ISO file may be damaged, or the drive is full."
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

# ================================================================ shortcuts, checks, uninstall
function Test-OurShortcut($lnk, $root) {
    if (!(Test-Path -LiteralPath $lnk)) { return $true }
    try {
        $t = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath
        if (!$t -or !(Test-Path -LiteralPath $t)) { return $true }
        return $t.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)
    } catch { return $false }
}
function Install-Shortcuts($root) {
    if ($NoShortcut) { return }
    if ($DryRun) { Log "would create the '$($Game.Name)' shortcuts"; return }
    $ws = New-Object -ComObject WScript.Shell
    foreach ($dir in [Environment]::GetFolderPath("Desktop"), [Environment]::GetFolderPath("Programs")) {
        $lnk = Join-Path $dir "$($Game.Name).lnk"
        if (!(Test-OurShortcut $lnk $root)) { $lnk = Join-Path $dir ("$($Game.Name) (" + (Split-Path -Leaf $root) + ").lnk") }
        $s = $ws.CreateShortcut($lnk)
        $s.TargetPath = Join-Path $root $Game.Launcher
        $s.WorkingDirectory = $root
        $s.IconLocation = (Join-Path $root $Game.Icon) + ",0"
        $s.Description = $Game.Title
        $s.Save()
        Log "shortcut: $lnk"
    }
}
function Test-Install($root) {
    Log "--- final check ---"
    if ($DryRun) { Log "  would check every required file"; return }
    $need = @(Get-GameRequiredFiles $root) + @($Game.Launcher, $Game.Settings)
    $gone = @($need | Where-Object { !(Test-Path -LiteralPath (Join-Path $root $_)) })
    if ($gone.Count) {
        foreach ($g in $gone) { Warn "  missing: $g" }
        throw ("$($gone.Count) required file(s) are missing after the install, first: $($gone[0]). An antivirus may have removed them. " +
               "Look in Windows Security > Protection history, allow them, and run $StartedFile again.")
    }
    Log "  all $($need.Count) required files are there"
}
function Assert-ReleaseFiles {
    $files = @($Game.ReleaseFiles) + @("GvrSetup.ps1", "Tools\unshield.exe", $Game.Settings)
    $gone = @($files | Where-Object { $p = Join-Path $SourceRoot $_; !(Test-Path -LiteralPath $p -PathType Leaf) -or (Get-Item -LiteralPath $p).Length -eq 0 })
    if (!$gone.Count) { Log "installer files: all $($files.Count) present"; return }
    $nl = [Environment]::NewLine
    throw ("The download is incomplete. Missing:" + $nl + ($gone -join $nl) + $nl + $nl + "An antivirus may have removed them. " +
           "Allow them in Windows Security > Protection history, download it again and run $StartedFile. Nothing was installed.")
}
function Invoke-Uninstall($root) {
    $kind = Get-InstallKind $root
    if (@("ours", "ours-partial") -notcontains $kind) { throw "Not removing $root. It holds $(Get-KindText $kind). Nothing was removed." }
    $nl = [Environment]::NewLine
    $keep = Join-Path ([Environment]::GetFolderPath("MyDocuments")) ("$($Game.BackupName)\" + (Get-Date -Format "yyyyMMdd-HHmmss"))
    if ($DryRun) { Log "would copy the player data to $keep and remove $root"; return }
    if (!$Yes) {
        $q = "Remove $($Game.Name) from this PC?" + $nl + $nl + $root + $nl + $nl + "Your scores and settings are copied to Documents\$($Game.BackupName) first."
        $a = Ask-YesNo $q
        if ($null -eq $a) { $a = (Read-Host "$q [y/N]") -match '^[yY]' }
        if (!$a) { Log "uninstall cancelled, nothing was removed"; return }
    }
    Assert-GameClosed $root
    Set-Location -LiteralPath $env:TEMP
    [void](Backup-PlayerData $root $keep)
    foreach ($dir in [Environment]::GetFolderPath("Desktop"), [Environment]::GetFolderPath("Programs")) {
        foreach ($l in @(Get-ChildItem -LiteralPath $dir -Filter "$($Game.Name)*.lnk" -ErrorAction SilentlyContinue)) {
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
    Show-Message ("$($Game.Name) was removed." + $nl + $nl + "Your scores and settings were copied to:" + $nl + $(if (Test-Path -LiteralPath $keep) { $keep } else { Split-Path -Parent $keep }))
}

# ================================================================ the run
function Invoke-GvrSetup {
    Log "============================================================"
    Log "$($Game.Title) installer $($Game.Version), setup kit $GvrSetupVersion$(if ($DryRun) { ' (DRY RUN)' })"
    $os = Get-WmiObject Win32_OperatingSystem
    Log "Windows: $($os.Caption) $($os.Version) $($os.OSArchitecture), PowerShell $($PSVersionTable.PSVersion), region $((Get-Culture).Name), admin $(Test-Admin)"

    if ($Game.NeedsAdmin -and !(Test-Admin) -and !$DryRun) {
        $relaunch = @("-NoProfile", "-STA", "-ExecutionPolicy", "Bypass", "-File", "`"$GameScript`"")
        foreach ($p in $script:PSBoundParameters.GetEnumerator()) {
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
    if (!$script:InstallRoot) {
        foreach ($e in @(Find-ExistingInstalls)) {
            $q = "$($Game.Name) is already installed in:" + $nl + $e + $nl + $nl + "Update it now? No disc is needed. Your scores and settings are kept." + $nl + $nl +
                 "Yes = update it        No = choose another folder"
            $a = Ask-YesNo $q
            if ($null -eq $a) { $a = (Read-Host "$q [Y/n]") -notmatch '^[nN]' }
            if ($a) { $script:InstallRoot = $e; break }
        }
    }
    while (!$script:InstallRoot) {
        if (Test-CanShowDialogs) {
            $pick = Select-Folder "Where should $($Game.Name) be installed?`r`nPick a drive or folder, for example C:\Games. A $($Game.FolderLeaf) folder is made inside it. About $($Game.SpaceGB) GB must be free." $(if (Test-Path "C:\Games") { "C:\Games" } else { "C:\" })
            if (!$pick) { Log "cancelled, nothing was installed"; exit 0 }
        } else {
            $pick = Read-Host "Install inside which drive or folder [C:\Games]"
            if (!$pick) { $pick = "C:\Games" }
        }
        $pick = $pick.TrimEnd("\")
        $try = if (@("ours", "ours-partial") -contains (Get-InstallKind $pick)) { $pick } else { "$pick\$($Game.FolderLeaf)" }
        $why = Get-UnsafeFolderReason $try
        $k = Get-InstallKind $try
        if (!(Test-OurKind $k)) { $why = "it already holds " + (Get-KindText $k) }
        elseif (!$why -and !$DryRun -and !(Test-WritableFolder $try)) { $why = "Windows does not allow writing there" }
        if (!$why) { $script:InstallRoot = $try; break }
        Warn "$try cannot be used: $why"
        Show-Message ("The game cannot be installed in:" + $nl + $try + $nl + $nl + "Reason: $why." + $nl + $nl + "Pick a simple folder, for example C:\Games.") "Warning"
    }
    $root = [IO.Path]::GetFullPath($script:InstallRoot).TrimEnd("\")
    $script:InstallRoot = $root
    if ($root -match '^[A-Za-z]:$') { throw "The game needs a folder of its own, not a whole drive." }
    $kind = Get-InstallKind $root
    if (!(Test-OurKind $kind)) { throw "Not installing into $root. It already holds $(Get-KindText $kind). Nothing in it was touched." }
    $why = Get-UnsafeFolderReason $root
    if ($why -and $kind -ne "ours") { throw "Not installing into $root because $why. Choose a simple folder, for example C:\Games." }
    if (!$DryRun -and !(Test-WritableFolder $root)) { throw "Windows does not allow writing to $root." }
    Assert-GameClosed $root

    $update = $kind -eq "ours" -and !$ForceOverwrite
    Log "install folder: $root ($(if ($update) { 'update, no disc needed' } else { "new install, folder was $kind" }))"
    if (!$update) {
        $free = ([IO.DriveInfo]($root.Substring(0, 3))).AvailableFreeSpace
        if ($free -lt $Game.SpaceGB * 1GB) { throw ("Only {0:N1} GB is free on {1}. The install needs {2} GB while it unpacks." -f ($free / 1GB), $root.Substring(0, 2), $Game.SpaceGB) }
    }
    $backup = $null
    if ($kind -ne "empty") {
        $backup = Backup-PlayerData $root (Join-Path $root ("Backup\" + (Get-Date -Format "yyyyMMdd-HHmmss")))
        if (!$DryRun) { Remove-OldBackups $root }
    }
    if (!$update) {
        New-Dir $root
        Write-InstallMarker $root "started"      # a stopped install is recognised and done again
        $work = Join-Path $root $WorkName
        if ($DryRun) { Log "would read $($Game.DiscText) and unpack them into $root" }
        else { Reset-Dir $work; Install-GamePayload $root $work; Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
        if ($backup) { Restore-PlayerData $root $backup }
    }
    Install-GameFiles $root
    Install-Settings $root
    Test-Install $root
    Write-InstallMarker $root "complete"
    Register-Uninstall $root
    Install-Shortcuts $root

    Log "DONE. Installed in $root"
    Log "log: $LogFile"
    if (!$DryRun) {
        Show-Message ("$($Game.Name) is " + $(if ($update) { "updated" } else { "installed" }) + " in:" + $nl + $root + $nl + $nl +
                      "Start it with the $($Game.Name) shortcut on your desktop." + $nl + "Settings: $($Game.Settings) in that folder." +
                      $(if ($Game.Controls) { $nl + "Controls: $($Game.Controls) in that folder." } else { "" }))
    }
}
