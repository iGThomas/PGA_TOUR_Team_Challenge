// ============================================================================
//  GvrSetup.cpp - the one-file Setup.exe shared by every GlobalVR title.
//
//  Make-GvrSetup.ps1 attaches a release zip behind this program, then a settings block and a
//  16-byte trailer:
//      [this program][release zip][settings: 1024 UTF-16 characters][zip offset: 8 bytes][GVRSFX01]
//  The settings block holds four lines: the window title, the temporary folder name, the
//  installer script inside the zip, and "admin" or "user" (whether the install needs
//  administrator rights). So one compiled program serves every game.
//
//  When started:
//    1. Needs admin and does not have it: starts itself again with "run as administrator".
//    2. The zip goes to a FRESH %TEMP%\<folder> (an old one is deleted first, nothing from an
//       earlier run is reused) and is unpacked there by PowerShell.
//    3. The installer script runs in the 64-bit PowerShell (Sysnative), as Install.bat would run
//       it, with the command line passed on (Setup.exe -DryRun ...). GVR_SETUP_FOLDER tells it
//       the folder Setup.exe was started from (ISO files next to it are found there).
//    4. The temporary folder is deleted.
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <string>
#include <vector>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

typedef std::wstring wstr;
static wstr g_title = L"GlobalVR setup";
static const char kMagic[8] = { 'G', 'V', 'R', 'S', 'F', 'X', '0', '1' };
static const DWORD kCfgChars = 1024;

static void fail(const wstr& msg)
{
    wprintf(L"\n%ls\n", msg.c_str());
    MessageBoxW(NULL, msg.c_str(), g_title.c_str(), MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
    ExitProcess(1);
}
static wstr code(DWORD n) { return L" (" + std::to_wstring(n) + L")"; }

static void remove_tree(const wstr& dir)
{
    wstr from = dir; from.push_back(L'\0');            // the list ends with two zeros
    SHFILEOPSTRUCTW op = { 0 };
    op.wFunc = FO_DELETE; op.pFrom = from.c_str(); op.fFlags = FOF_NO_UI;
    SHFileOperationW(&op);
}

static DWORD run_wait(wstr cmd)
{
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = { 0 };
    if (!CreateProcessW(NULL, &cmd[0], NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return (DWORD)-1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 0; GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return rc;
}

static bool exists(const wstr& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static wstr passed_args(void)                          // support switches, handed to the installer
{
    const wchar_t* c = GetCommandLineW();
    if (*c == L'"') { ++c; while (*c && *c != L'"') ++c; if (*c) ++c; }
    else while (*c && *c != L' ' && *c != L'\t') ++c;
    while (*c == L' ' || *c == L'\t') ++c;
    return *c ? wstr(L" ") + c : wstr();
}

// Starts this program again with administrator rights and returns its exit code.
static DWORD run_elevated(const wchar_t* self)
{
    wstr args = passed_args();
    SHELLEXECUTEINFOW sei = { sizeof sei };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas"; sei.lpFile = self;
    sei.lpParameters = args.empty() ? NULL : args.c_str() + 1;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) fail(L"The game's setup needs administrator rights. Start it again and answer Yes.");
    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD rc = 0; GetExitCodeProcess(sei.hProcess, &rc);
    CloseHandle(sei.hProcess);
    return rc;
}

static bool read_at(HANDLE f, ULONGLONG at, void* buf, DWORD n)
{
    LARGE_INTEGER pos; pos.QuadPart = (LONGLONG)at;
    DWORD got = 0;
    return SetFilePointerEx(f, pos, NULL, FILE_BEGIN) && ReadFile(f, buf, n, &got, NULL) && got == n;
}

int main(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);        // a click into the window would pause the install
    DWORD mode = 0;
    if (GetConsoleMode(in, &mode)) SetConsoleMode(in, (mode | ENABLE_EXTENDED_FLAGS) & ~ENABLE_QUICK_EDIT_MODE);

    wchar_t self[4096], tmp[MAX_PATH + 1], win[MAX_PATH];
    GetModuleFileNameW(NULL, self, 4096);
    HANDLE f = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) fail(L"Setup cannot read itself" + code(GetLastError()) + L":\n" + self);
    LARGE_INTEGER size; GetFileSizeEx(f, &size);
    ULONGLONG total = (ULONGLONG)size.QuadPart, cfgAt = total - 16 - kCfgChars * 2, off = 0;
    unsigned char tail[16];
    std::vector<wchar_t> cfg(kCfgChars + 1, 0);
    bool ok = total > 16 + kCfgChars * 2 && read_at(f, total - 16, tail, 16) && !memcmp(tail + 8, kMagic, 8);
    if (ok) { memcpy(&off, tail, 8); ok = off > 0 && off < cfgAt && read_at(f, cfgAt, &cfg[0], kCfgChars * 2); }
    if (!ok) fail(L"This setup file is damaged or incomplete.\nDownload it again.");

    wstr lines[4];                                     // title, temp folder, script, admin|user
    { int i = 0; for (const wchar_t* p = &cfg[0]; *p && i < 4; ++p) { if (*p == L'\n') ++i; else if (*p != L'\r') lines[i] += *p; } }
    if (!lines[0].empty()) g_title = lines[0];
    if (lines[1].empty() || lines[2].empty() || lines[1].find_first_of(L"\\/:.") != wstr::npos)
        fail(L"This setup file is damaged (settings block).\nDownload it again.");
    SetConsoleTitleW(g_title.c_str());
    wprintf(L"%ls\n\n", g_title.c_str());

    if (lines[3] == L"admin" && !IsUserAnAdmin()) { CloseHandle(f); return (int)run_elevated(self); }

    GetTempPathW(MAX_PATH, tmp);
    wstr work = wstr(tmp) + lines[1], zip = work + L"\\package.zip", out = work + L"\\package";
    remove_tree(work);                                 // nothing from an earlier run is used again
    if (exists(work)) fail(L"The old temporary folder cannot be cleared:\n" + work + L"\n\nClose any window that uses it and start Setup again.");
    CreateDirectoryW(work.c_str(), NULL);

    ULONGLONG left = cfgAt - off;
    wprintf(L"Unpacking the installer (%llu MB) ...\n", left >> 20);
    HANDLE z = CreateFileW(zip.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (z == INVALID_HANDLE_VALUE) fail(L"The temporary folder cannot be written" + code(GetLastError()) + L":\n" + zip);
    LARGE_INTEGER pos; pos.QuadPart = (LONGLONG)off; SetFilePointerEx(f, pos, NULL, FILE_BEGIN);
    static char buf[1 << 20];
    while (left) {
        DWORD want = (DWORD)(left < sizeof buf ? left : sizeof buf), n = 0, w = 0;
        if (!ReadFile(f, buf, want, &n, NULL) || n != want) fail(L"Setup could not read its own package" + code(GetLastError()) + L".");
        if (!WriteFile(z, buf, n, &w, NULL) || w != n) fail(L"The package could not be written" + code(GetLastError()) + L". Is the drive full?\n" + zip);
        left -= n;
    }
    CloseHandle(z); CloseHandle(f);

    // Sysnative = the 64-bit PowerShell. The 32-bit one writes Programs and Features entries to the wrong place.
    GetWindowsDirectoryW(win, MAX_PATH);
    wstr ps = wstr(win) + L"\\Sysnative\\WindowsPowerShell\\v1.0\\powershell.exe";
    if (!exists(ps)) ps = wstr(win) + L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";

    // Folder names travel as environment variables: quotes or apostrophes in them cannot break a command.
    wstr folder = self; folder.resize(folder.find_last_of(L'\\') + 1);
    SetEnvironmentVariableW(L"GVR_SETUP_FOLDER", folder.c_str());
    SetEnvironmentVariableW(L"GVR_SETUP_ZIP", zip.c_str());
    SetEnvironmentVariableW(L"GVR_SETUP_OUT", out.c_str());
    DWORD rc = run_wait(L"\"" + ps + L"\" -NoProfile -ExecutionPolicy Bypass -Command \"$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression.FileSystem; "
                        L"[IO.Compression.ZipFile]::ExtractToDirectory($env:GVR_SETUP_ZIP, $env:GVR_SETUP_OUT)\"");
    DeleteFileW(zip.c_str());
    wstr script = out + L"\\" + lines[2];
    if (rc != 0 || !exists(script)) {
        remove_tree(work);
        fail(L"The installer could not be unpacked" + code(rc) + L".\n\nAn antivirus may have blocked it. Look in Windows Security > Protection history.");
    }
    rc = run_wait(L"\"" + ps + L"\" -NoProfile -STA -ExecutionPolicy Bypass -File \"" + script + L"\"" + passed_args());
    remove_tree(work);
    return (int)rc;
}
