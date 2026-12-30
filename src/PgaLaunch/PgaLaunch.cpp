// PgaLaunch - starts PGA TOUR Team Challenge from its install folder.
// Sets the game's private .NET 1.1 and database for the child only, then loads PgaShim.dll
// into the game before the game's own code runs.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string>

static char g_root[MAX_PATH];
static char g_log[MAX_PATH];

static void logf(const char* fmt, ...)
{
    if (!g_log[0]) return;
    FILE* f = fopen(g_log, "a");
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a);
    fputc('\n', f);
    fclose(f);
}

static int die(const std::string& text)
{
    logf("ERROR: %s", text.c_str());
    MessageBoxA(NULL, text.c_str(), "PGA TOUR Team Challenge", MB_OK | MB_ICONERROR);
    return 1;
}

static bool exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// ---------------------------------------------------------------- window order
// The arcade menus make themselves always-on-top, which blocks Alt+Tab, and can cover the round.
// While they run: remove that flag and keep the menus just behind the round. Focus never changes.
static HWND g_round;

// 0 = another program, 1 = the menus, 2 = the round
static int which_program(HWND h)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return 0;
    char path[MAX_PATH] = ""; DWORD n = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameA(p, 0, path, &n);
    CloseHandle(p);
    if (!ok || _strnicmp(path, g_root, strlen(g_root))) return 0;
    const char* b = strrchr(path, '\\');
    return !b ? 0 : !_stricmp(b + 1, "AMPlayer.exe") ? 1 : !_stricmp(b + 1, "PGA_TOUR_GOLF_2006.exe") ? 2 : 0;
}

static BOOL CALLBACK find_round(HWND h, LPARAM)
{
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) || which_program(h) != 2) return TRUE;
    g_round = h;
    return FALSE;
}

static BOOL CALLBACK order_window(HWND h, LPARAM)
{
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    int k = which_program(h);
    if (!k) return TRUE;
    const UINT keep = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
    if (GetWindowLongA(h, GWL_EXSTYLE) & WS_EX_TOPMOST) {
        SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, keep);
        static int n = 0;
        if (n++ < 5) logf("%s window was always-on-top, now normal", k == 1 ? "menu" : "round");
    }
    if (k == 1 && g_round) SetWindowPos(h, g_round, 0, 0, 0, 0, keep);
    return TRUE;
}

// ---------------------------------------------------------------- display scaling
// With Windows display scaling above 100%, Windows shows the game a smaller screen and enlarges
// its picture, which looks soft. The launcher, the menus and the round ask for the real screen size
// instead. The game's programs are not changed. [Display] DpiAware=false turns it off.
static void setup_dpi(const std::string& ini)
{
    char v[16] = "";
    GetPrivateProfileStringA("Display", "DpiAware", "true", v, sizeof v, ini.c_str());
    if (!_stricmp(v, "false") || !strcmp(v, "0")) { logf("display scaling: DpiAware=false, Windows enlarges the picture"); return; }
    typedef BOOL (WINAPI* SetContext)(HANDLE);
    SetContext set = (SetContext)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext");
    if (!(set && set((HANDLE)-4))) SetProcessDPIAware();             // -4 = per monitor, version 2
    char cur[512] = "";
    GetEnvironmentVariableA("__COMPAT_LAYER", cur, sizeof cur);      // the menus and the round inherit it
    if (!strstr(cur, "HighDpiAware")) SetEnvironmentVariableA("__COMPAT_LAYER", (std::string(cur) + (cur[0] ? " " : "") + "HighDpiAware").c_str());
    HDC dc = GetDC(NULL);
    int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(NULL, dc);
    logf("display scaling: %d%%, screen %dx%d, the game sees the real size", d * 100 / 96, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmd, int)
{
    GetModuleFileNameA(NULL, g_root, MAX_PATH);
    if (char* s = strrchr(g_root, '\\')) *s = 0;
    std::string root = g_root, ini = root + "\\pga_settings.ini";
    char v[260] = "";
    GetPrivateProfileStringA("Debug", "Log", "true", v, sizeof v, ini.c_str());
    if (!_stricmp(v, "true") || !strcmp(v, "1")) {
        CreateDirectoryA((root + "\\LOG").c_str(), NULL);
        _snprintf(g_log, sizeof g_log, "%s\\LOG\\launch.log", g_root);
    }
    logf("==== PgaLaunch build %s %s, install %s", __DATE__, __TIME__, g_root);
    setup_dpi(ini);

    std::string bin = root + "\\PGA_TOUR_GOLF_2006\\Bin";
    std::string exe = bin + "\\PGA_TOUR_GOLF_2006.exe";
    std::string shim = root + "\\PgaShim.dll";
    std::string runtime = root + "\\Runtime";
    std::string db = root + "\\GvrPlus\\game.db";
    for (const std::string* p : { &exe, &shim, &db })
        if (!exists(*p)) return die(*p + " is missing.");
    if (!exists(runtime + "\\v1.1.4322\\mscorwks.dll")) return die("The private .NET 1.1 is missing from " + runtime);

    SetEnvironmentVariableA("COMPLUS_InstallRoot", runtime.c_str());
    SetEnvironmentVariableA("COMPLUS_Version", "v1.1.4322");
    SetEnvironmentVariableA("GVRSQLITE_DB", db.c_str());
    SetEnvironmentVariableA("GVRSQLITE_DB_NAS1", NULL);
    SetEnvironmentVariableA("GVRSQLITE_LOG", (root + "\\LOG\\gvrsqlite.log").c_str());

    // "shell" = the arcade menus. Anything else = a direct round (a developer test start).
    char start[32] = "";
    GetPrivateProfileStringA("Launcher", "Start", "shell", start, sizeof start, ini.c_str());
    bool shell = (cmd && !_strnicmp(cmd, "shell", 5)) || (!(cmd && *cmd) && !_stricmp(start, "shell"));
    std::string args = (cmd && *cmd && !shell) ? cmd : "/GVRGAME 1 /PLYR 0,1,r,h /COURSE 11 /FREEPLAY /TDAY 1000";
    std::string line = "\"" + exe + "\" " + args;
    std::string runDir = root + "\\PGA_TOUR_GOLF_2006";
    if (shell) {
        std::string shellDir = runDir + "\\Shell";
        std::string player = shellDir + "\\Bin\\AMPlayer.exe";
        if (!exists(player)) return die(player + " is missing.");
        char w[16] = "";
        GetPrivateProfileStringA("Display", "Mode", "borderless", w, sizeof w, ini.c_str());
        bool windowed = !_stricmp(w, "window");       // -v FULL covers the screen without changing its resolution
        line = "\"" + player + "\" \"" + shellDir + "\\Shell.am\"" + (windowed ? "" : " -v FULL");
        GetPrivateProfileStringA("Display", "Stretch", "false", w, sizeof w, ini.c_str());
        bool stretch = !_stricmp(w, "true") || !strcmp(w, "1");
        if (!windowed) line += stretch ? " -scale Fit -bordercolor 000000" : " -scale Aspect -bordercolor 000000";
        runDir = shellDir + "\\Bin";
    }
    logf("launching: %s", line.c_str());

    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi = { 0 };
    std::string mutableLine = line;
    // With logging on, the text of an unhandled .NET error lands in LOG\stderr.log.
    HANDLE errFile = INVALID_HANDLE_VALUE;
    if (g_log[0]) {
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
        errFile = CreateFileA((root + "\\LOG\\stderr.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (errFile != INVALID_HANDLE_VALUE) {
            si.dwFlags |= STARTF_USESTDHANDLES;
            si.hStdOutput = errFile;
            si.hStdError = errFile;
            si.hStdInput = NULL;
        }
    }
    // The engine opens data by relative path ("Courses\Skydome.tcl"): it runs from the game folder.
    if (!CreateProcessA(NULL, &mutableLine[0], NULL, NULL, errFile != INVALID_HANDLE_VALUE, CREATE_SUSPENDED, NULL,
                        runDir.c_str(), &si, &pi))
        return die("Could not start the game. Windows error " + std::to_string(GetLastError()));
    if (errFile != INVALID_HANDLE_VALUE) CloseHandle(errFile);

    SIZE_T n = shim.size() + 1;
    void* mem = VirtualAllocEx(pi.hProcess, NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    FARPROC load = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    if (!mem || !WriteProcessMemory(pi.hProcess, mem, shim.c_str(), n, NULL) ||
        !QueueUserAPC((PAPCFUNC)load, pi.hThread, (ULONG_PTR)mem)) {
        DWORD e = GetLastError();
        TerminateProcess(pi.hProcess, 1);
        return die("Could not load PgaShim.dll. Windows error " + std::to_string(e));
    }
    ResumeThread(pi.hThread);
    logf("game started, pid %lu", pi.dwProcessId);
    char mode[16] = "";
    GetPrivateProfileStringA("Display", "Mode", "borderless", mode, sizeof mode, ini.c_str());
    if (_stricmp(mode, "fullscreen")) {
        while (WaitForSingleObject(pi.hProcess, 250) == WAIT_TIMEOUT) {
            g_round = NULL;
            EnumWindows(find_round, 0);
            EnumWindows(order_window, 0);
        }
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    logf("game exited with code %lu (0x%08lx)", code, code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
