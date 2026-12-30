<#
  Make-GvrSetup.ps1 - builds a title's one-file Setup.exe from a release folder.

    Make-GvrSetup.ps1 -Package <folder> -Out <...-Setup.exe> -Title "My Game setup" -TempName MY_GAME_Setup
                      -Script Install-MyGame.ps1 [-Admin] [-IconFrom <exe with the game's icon> | -IconFile <.ico>]

  Every file of -Package goes into the zip (entry names with "/", which 7-Zip and Linux need too).
  The stub is src\build\GvrSetup.exe (run src\build.cmd once). Layout of the result:
    [stub with the game's icon][zip][settings: 1024 UTF-16 characters][zip offset: 8 bytes]["GVRSFX01"]
  -Admin: the setup asks for administrator rights before it unpacks (a title that installs fonts,
  writes Programs and Features under HKLM, ...). Without it, Setup.exe runs as the player.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Package,
    [Parameter(Mandatory)][string]$Out,
    [Parameter(Mandatory)][string]$Title,
    [Parameter(Mandatory)][string]$TempName,
    [Parameter(Mandatory)][string]$Script,
    [switch]$Admin,
    [string]$IconFrom = "",
    [string]$IconFile = ""
)
$ErrorActionPreference = "Stop"
$stub = Join-Path $PSScriptRoot "src\build\GvrSetup.exe"
if (!(Test-Path -LiteralPath $stub)) { throw "missing $stub - run src\build.cmd first" }
$Package = (Resolve-Path -LiteralPath $Package).Path.TrimEnd('\')
if (!(Test-Path -LiteralPath (Join-Path $Package $Script))) { throw "the package has no $Script" }
if ($TempName -match '[\\/:.]') { throw "TempName must be a plain folder name" }

if (-not ("GvrIconCopy" -as [type])) {
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.IO; using System.Runtime.InteropServices;
public static class GvrIconCopy {
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr LoadLibraryExW(string f, IntPtr h, uint fl);
    [DllImport("kernel32.dll")] static extern bool FreeLibrary(IntPtr h);
    delegate bool EnumNames(IntPtr h, IntPtr type, IntPtr name, IntPtr p);
    [DllImport("kernel32.dll")] static extern bool EnumResourceNamesW(IntPtr h, IntPtr type, EnumNames cb, IntPtr p);
    [DllImport("kernel32.dll")] static extern IntPtr FindResourceW(IntPtr h, IntPtr name, IntPtr type);
    [DllImport("kernel32.dll")] static extern IntPtr LoadResource(IntPtr h, IntPtr r);
    [DllImport("kernel32.dll")] static extern IntPtr LockResource(IntPtr r);
    [DllImport("kernel32.dll")] static extern uint SizeofResource(IntPtr h, IntPtr r);
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr BeginUpdateResourceW(string f, bool del);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool UpdateResourceW(IntPtr u, IntPtr type, IntPtr name, ushort lang, byte[] d, uint n);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool EndUpdateResourceW(IntPtr u, bool discard);
    static byte[] Res(IntPtr m, IntPtr name, int type) {
        IntPtr r = FindResourceW(m, name, (IntPtr)type); if (r == IntPtr.Zero) return null;
        uint n = SizeofResource(m, r); byte[] b = new byte[n]; Marshal.Copy(LockResource(LoadResource(m, r)), b, 0, (int)n); return b;
    }
    // icons[i] = image data, entries[i] = the 12 header bytes before the id (width .. bytes)
    static void Write(string dst, List<byte[]> images, List<byte[]> entries) {
        IntPtr u = BeginUpdateResourceW(dst, false);
        if (u == IntPtr.Zero) throw new Exception("BeginUpdateResource " + Marshal.GetLastWin32Error());
        MemoryStream g = new MemoryStream(); BinaryWriter w = new BinaryWriter(g);
        w.Write((ushort)0); w.Write((ushort)1); w.Write((ushort)images.Count);
        for (int i = 0; i < images.Count; i++) {
            if (!UpdateResourceW(u, (IntPtr)3, (IntPtr)(i + 1), 0, images[i], (uint)images[i].Length)) throw new Exception("UpdateResource icon " + Marshal.GetLastWin32Error());
            w.Write(entries[i], 0, 12); w.Write((ushort)(i + 1));
        }
        byte[] grp = g.ToArray();
        if (!UpdateResourceW(u, (IntPtr)14, (IntPtr)1, 0, grp, (uint)grp.Length)) throw new Exception("UpdateResource group " + Marshal.GetLastWin32Error());
        if (!EndUpdateResourceW(u, false)) throw new Exception("EndUpdateResource " + Marshal.GetLastWin32Error());
    }
    public static int FromExe(string src, string dst) {
        IntPtr m = LoadLibraryExW(src, IntPtr.Zero, 0x22);
        if (m == IntPtr.Zero) throw new Exception("cannot open " + src);
        try {
            IntPtr first = IntPtr.Zero; bool got = false;
            EnumResourceNamesW(m, (IntPtr)14, (h, t, n, p) => { first = n; got = true; return false; }, IntPtr.Zero);
            if (!got) throw new Exception(src + " has no icon");
            byte[] grp = Res(m, first, 14);
            int count = BitConverter.ToUInt16(grp, 4);
            List<byte[]> images = new List<byte[]>(), entries = new List<byte[]>();
            for (int i = 0; i < count; i++) {
                int o = 6 + i * 14; ushort id = BitConverter.ToUInt16(grp, o + 12);
                byte[] img = Res(m, (IntPtr)id, 3); if (img == null) continue;
                byte[] e = new byte[12]; Array.Copy(grp, o, e, 0, 12); images.Add(img); entries.Add(e);
            }
            Write(dst, images, entries); return images.Count;
        } finally { FreeLibrary(m); }
    }
    public static int FromIco(string ico, string dst) {
        byte[] b = File.ReadAllBytes(ico); int count = BitConverter.ToUInt16(b, 4);
        List<byte[]> images = new List<byte[]>(), entries = new List<byte[]>();
        for (int i = 0; i < count; i++) {
            int o = 6 + i * 16; int size = BitConverter.ToInt32(b, o + 8), at = BitConverter.ToInt32(b, o + 12);
            byte[] img = new byte[size]; Array.Copy(b, at, img, 0, size);
            byte[] e = new byte[12]; Array.Copy(b, o, e, 0, 12); images.Add(img); entries.Add(e);
        }
        Write(dst, images, entries); return images.Count;
    }
}
'@
}

$outDir = Split-Path -Parent ([IO.Path]::GetFullPath($Out))
if (!(Test-Path -LiteralPath $outDir)) { New-Item -ItemType Directory -Force $outDir | Out-Null }
$work = Join-Path $outDir ("_setup-" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory $work | Out-Null
try {
    $exe = Join-Path $work "setup.exe"
    Copy-Item -LiteralPath $stub -Destination $exe
    if ($IconFrom) { $n = [GvrIconCopy]::FromExe((Resolve-Path -LiteralPath $IconFrom).Path, $exe); Write-Host "icon: $n pictures from $IconFrom" }
    elseif ($IconFile) { $n = [GvrIconCopy]::FromIco((Resolve-Path -LiteralPath $IconFile).Path, $exe); Write-Host "icon: $n pictures from $IconFile" }

    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $zip = Join-Path $work "package.zip"
    $a = [IO.Compression.ZipFile]::Open($zip, 'Create')
    $count = 0
    try {
        foreach ($f in Get-ChildItem -LiteralPath $Package -Recurse -File -Force) {
            $rel = $f.FullName.Substring($Package.Length + 1).Replace('\', '/')
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($a, $f.FullName, $rel, 'Optimal'); $count++
        }
    } finally { $a.Dispose() }

    $cfg = "$Title`n$TempName`n$Script`n$(if ($Admin) { 'admin' } else { 'user' })"
    if ($cfg.Length -ge 1024) { throw "title too long" }
    $cfgBytes = New-Object byte[] 2048
    $t = [Text.Encoding]::Unicode.GetBytes($cfg); [Array]::Copy($t, $cfgBytes, $t.Length)

    $s = [IO.File]::Open($exe, 'Append')
    try {
        $off = $s.Length
        $z = [IO.File]::OpenRead($zip); try { $z.CopyTo($s) } finally { $z.Dispose() }
        $s.Write($cfgBytes, 0, $cfgBytes.Length)
        $tail = [BitConverter]::GetBytes([long]$off) + [Text.Encoding]::ASCII.GetBytes('GVRSFX01')
        $s.Write($tail, 0, 16)
    } finally { $s.Dispose() }
    Move-Item -LiteralPath $exe -Destination $Out -Force
    Write-Host ("{0}: {1} files, {2:N1} MB" -f $Out, $count, ((Get-Item -LiteralPath $Out).Length / 1MB))
} finally { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
