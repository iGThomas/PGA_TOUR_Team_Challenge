// PgaShim - loaded into the game before its own code runs.
//   * private registry: every game key is answered from <install>\pga_registry.ini
//   * path redirect: the arcade's fixed C:\ folders resolve inside the install folder
//   * dongle: answers the three questions the engine asks about the game's dongle
//   * display: optional window mode, no desktop resolution change
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#pragma comment(lib, "gdi32.lib")
#include <stdlib.h>
#include <ctype.h>
#include <wchar.h>
#include <intrin.h>
#include "GvrPrivReg.h"
#include "PgaRegDefaults.h"

static char  g_root[MAX_PATH];
static WCHAR g_rootW[MAX_PATH];
static char  g_logPath[MAX_PATH];
static bool  g_windowed = true;                    // false only for Mode=fullscreen
static bool  g_borderless = true, g_stretch = false;
static int   g_resW = 0, g_resH = 0;               // round resolution, 0 = leave 800x600
static RECT  g_picture;                            // where the picture goes in a borderless window
static HWND  g_gameWindow = NULL;
static bool  g_isShell = false;          // running inside AMPlayer.exe (the arcade menus)
static CRITICAL_SECTION g_logLock;

static void shim_log(const char* fmt, ...)
{
    if (!g_logPath[0]) return;
    char line[1200];
    SYSTEMTIME t; GetLocalTime(&t);
    int n = _snprintf(line, sizeof line - 2, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt);
    int m = _vsnprintf(line + n, sizeof line - n - 3, fmt, a);
    va_end(a);
    if (m < 0) m = (int)strlen(line + n);
    n += m; line[n++] = '\r'; line[n++] = '\n';
    EnterCriticalSection(&g_logLock);
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, line, n, &w, NULL); CloseHandle(h); }
    LeaveCriticalSection(&g_logLock);
}

// ------------------------------------------------------------------ hot patch
static bool hotpatch(HMODULE mod, const char* name, void* hook, void** orig)
{
    BYTE* f = mod ? (BYTE*)GetProcAddress(mod, name) : NULL;
    if (!f) { shim_log("hook: %s not found", name); return false; }
    static const BYTE cc[5] = { 0xCC, 0xCC, 0xCC, 0xCC, 0xCC }, nop[5] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
    if (f[0] != 0x8B || f[1] != 0xFF || (memcmp(f - 5, cc, 5) && memcmp(f - 5, nop, 5))) {
        shim_log("hook: %s has no hot-patch prologue (%02x %02x)", name, f[0], f[1]);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(f - 5, 7, PAGE_EXECUTE_READWRITE, &old)) return false;
    *orig = f + 2;
    f[-5] = 0xE9;
    *(DWORD*)(f - 4) = (DWORD)((BYTE*)hook - f);
    *(WORD*)f = 0xF9EB;
    VirtualProtect(f - 5, 7, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f - 5, 7);
    return true;
}

// ------------------------------------------------------------------ path redirect
struct PathMap { const WCHAR* from; const WCHAR* to; };
static const PathMap kMaps[] = {
    { L"c:\\pga_tour_golf_2006", L"\\PGA_TOUR_GOLF_2006" },
    { L"c:\\gvrplus",            L"\\GvrPlus" },
    { L"c:\\hercules",           L"\\Hercules" },
    { L"c:\\windows\\system32\\donglestoragedevice.dll", L"\\PGA_TOUR_GOLF_2006\\Bin\\DongleStorageDevice.dll" },
    { L"c:\\windows\\system32\\gvrstoragedevice.dll",    L"\\PGA_TOUR_GOLF_2006\\Bin\\GVRStorageDevice.dll" },
};

// The game's per-user folder (Documents\PGA TOUR 2006) stays inside the install too.
static WCHAR g_docs[MAX_PATH];      // lower case
static size_t g_docsLen = 0;

static bool map_w(LPCWSTR in, WCHAR* out, size_t n)
{
    if (!in || !in[0] || in[1] != L':') return false;
    if (g_docsLen) {
        size_t k = 0;
        for (; k < g_docsLen && in[k]; k++) {
            WCHAR c = in[k] == L'/' ? L'\\' : towlower(in[k]);
            if (c != g_docs[k]) break;
        }
        if (k == g_docsLen && (!in[k] || in[k] == L'\\' || in[k] == L'/')) {
            _snwprintf(out, n, L"%s\\PlayerData%s", g_rootW, in + k);
            out[n - 1] = 0;
            return true;
        }
    }
    for (int i = 0; i < (int)(sizeof kMaps / sizeof kMaps[0]); i++) {
        size_t L = wcslen(kMaps[i].from), k = 0;
        for (; k < L && in[k]; k++) {
            WCHAR c = in[k] == L'/' ? L'\\' : towlower(in[k]);
            if (c != kMaps[i].from[k]) break;
        }
        if (k != L || (in[L] && in[L] != L'\\' && in[L] != L'/')) continue;
        _snwprintf(out, n, L"%s%s%s", g_rootW, kMaps[i].to, in + L);
        out[n - 1] = 0;
        return true;
    }
    return false;
}

static bool map_a(LPCSTR in, char* out, size_t n)
{
    if (!in || !in[0] || in[1] != ':') return false;
    WCHAR w[MAX_PATH * 2], m[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_ACP, 0, in, -1, w, MAX_PATH * 2)) return false;
    if (!map_w(w, m, MAX_PATH * 2)) return false;
    return WideCharToMultiByte(CP_ACP, 0, m, -1, out, (int)n, NULL, NULL) != 0;
}

#define PA(p) char b_[MAX_PATH * 2]; LPCSTR p2 = map_a(p, b_, sizeof b_) ? b_ : p
#define PW(p) WCHAR b_[MAX_PATH * 2]; LPCWSTR p2 = map_w(p, b_, MAX_PATH * 2) ? b_ : p

typedef HANDLE (WINAPI* CFA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI* CFW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef DWORD (WINAPI* GFAA)(LPCSTR);
typedef DWORD (WINAPI* GFAW)(LPCWSTR);
typedef BOOL (WINAPI* GFEA)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
typedef BOOL (WINAPI* GFEW)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
typedef HANDLE (WINAPI* FFA)(LPCSTR, LPWIN32_FIND_DATAA);
typedef HANDLE (WINAPI* FFW)(LPCWSTR, LPWIN32_FIND_DATAW);
typedef HANDLE (WINAPI* FFEW)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
typedef BOOL (WINAPI* CDA)(LPCSTR, LPSECURITY_ATTRIBUTES);
typedef BOOL (WINAPI* CDW)(LPCWSTR, LPSECURITY_ATTRIBUTES);
typedef BOOL (WINAPI* DFA)(LPCSTR);
typedef BOOL (WINAPI* DFW)(LPCWSTR);
typedef HMODULE (WINAPI* LLA)(LPCSTR, HANDLE, DWORD);
typedef HMODULE (WINAPI* LLW)(LPCWSTR, HANDLE, DWORD);

static CFA o_cfa; static CFW o_cfw; static GFAA o_gfaa; static GFAW o_gfaw; static GFEA o_gfea; static GFEW o_gfew;
static FFA o_ffa; static FFW o_ffw; static FFEW o_ffew; static CDA o_cda; static CDW o_cdw; static DFA o_dfa; static DFW o_dfw;
static LLA o_lla; static LLW o_llw;

static void after_load(void);

// [Debug] Trace=true: missing files, debug text and who asks the game to quit.
static bool g_trace = false;

static void caller_name(void* addr, char* out, size_t n)
{
    HMODULE m = NULL;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &m) && m)
        GetModuleFileNameA(m, path, MAX_PATH);
    const char* base = strrchr(path, '\\');
    _snprintf(out, n, "%s+0x%lx", base ? base + 1 : path, m ? (DWORD)((BYTE*)addr - (BYTE*)m) : (DWORD)addr);
    out[n - 1] = 0;
}

static void trace_stack(const char* what)
{
    void* frames[14];
    USHORT n = RtlCaptureStackBackTrace(1, 14, frames, NULL);
    char line[900]; size_t o = (size_t)_snprintf(line, sizeof line, "%s:", what);
    for (USHORT i = 0; i < n && o + 60 < sizeof line; i++) {
        char c[120]; caller_name(frames[i], c, sizeof c);
        o += (size_t)_snprintf(line + o, sizeof line - o, " %s", c);
    }
    shim_log("%s", line);
}

static void missing_a(LPCSTR p) { DWORD e = GetLastError(); if (g_trace && (e == 2 || e == 3) && p) shim_log("missing: %s", p); SetLastError(e); }
static void missing_w(LPCWSTR p) { DWORD e = GetLastError(); if (g_trace && (e == 2 || e == 3) && p) shim_log("missing: %S", p); SetLastError(e); }

static HANDLE WINAPI h_cfa(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    // The shell's "game disc left in the drive" check opens D:\. On a PC, D: is usually a hard disk.
    if (g_isShell && p && !_stricmp(p, "D:\\")) { SetLastError(ERROR_NOT_READY); return INVALID_HANDLE_VALUE; }
    PA(p); HANDLE h = o_cfa(p2, a, s, sa, c, f, t); if (h == INVALID_HANDLE_VALUE) missing_a(p2); return h; }
static HANDLE WINAPI h_cfw(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) { PW(p); HANDLE h = o_cfw(p2, a, s, sa, c, f, t); if (h == INVALID_HANDLE_VALUE) missing_w(p2); return h; }
static DWORD WINAPI h_gfaa(LPCSTR p) { PA(p); return o_gfaa(p2); }
static DWORD WINAPI h_gfaw(LPCWSTR p) { PW(p); return o_gfaw(p2); }
static BOOL WINAPI h_gfea(LPCSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID d) { PA(p); return o_gfea(p2, l, d); }
static BOOL WINAPI h_gfew(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID d) { PW(p); return o_gfew(p2, l, d); }
static HANDLE WINAPI h_ffa(LPCSTR p, LPWIN32_FIND_DATAA d) { PA(p); return o_ffa(p2, d); }
static HANDLE WINAPI h_ffw(LPCWSTR p, LPWIN32_FIND_DATAW d) { PW(p); return o_ffw(p2, d); }
static HANDLE WINAPI h_ffew(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x) { PW(p); return o_ffew(p2, l, d, o, f, x); }
static BOOL WINAPI h_cda(LPCSTR p, LPSECURITY_ATTRIBUTES s) { PA(p); return o_cda(p2, s); }
static BOOL WINAPI h_cdw(LPCWSTR p, LPSECURITY_ATTRIBUTES s) { PW(p); return o_cdw(p2, s); }
static BOOL WINAPI h_dfa(LPCSTR p) { PA(p); return o_dfa(p2); }
static BOOL WINAPI h_dfw(LPCWSTR p) { PW(p); return o_dfw(p2); }
static HMODULE WINAPI h_lla(LPCSTR p, HANDLE h, DWORD f) { PA(p); HMODULE m = o_lla(p2, h, f); after_load(); return m; }
static HMODULE WINAPI h_llw(LPCWSTR p, HANDLE h, DWORD f) { PW(p); HMODULE m = o_llw(p2, h, f); after_load(); return m; }

// Copy, move and attribute calls: the first run copies the default players into the user folder.
typedef BOOL (WINAPI* CPA)(LPCSTR, LPCSTR, BOOL);
typedef BOOL (WINAPI* CPW)(LPCWSTR, LPCWSTR, BOOL);
typedef BOOL (WINAPI* CPEW)(LPCWSTR, LPCWSTR, LPPROGRESS_ROUTINE, LPVOID, LPBOOL, DWORD);
typedef BOOL (WINAPI* MFA)(LPCSTR, LPCSTR);
typedef BOOL (WINAPI* MFW)(LPCWSTR, LPCWSTR);
typedef BOOL (WINAPI* MFEA)(LPCSTR, LPCSTR, DWORD);
typedef BOOL (WINAPI* MFEW)(LPCWSTR, LPCWSTR, DWORD);
typedef BOOL (WINAPI* SFAA)(LPCSTR, DWORD);
typedef BOOL (WINAPI* SFAW)(LPCWSTR, DWORD);
static CPA o_cpa; static CPW o_cpw; static CPEW o_cpew; static MFA o_mfa; static MFW o_mfw; static MFEA o_mfea; static MFEW o_mfew;
static DFA o_rda; static DFW o_rdw; static SFAA o_sfaa; static SFAW o_sfaw;

#define PA2(a, b) char x_[MAX_PATH * 2], y_[MAX_PATH * 2]; LPCSTR a2 = map_a(a, x_, sizeof x_) ? x_ : a, b2 = map_a(b, y_, sizeof y_) ? y_ : b
#define PW2(a, b) WCHAR x_[MAX_PATH * 2], y_[MAX_PATH * 2]; LPCWSTR a2 = map_w(a, x_, MAX_PATH * 2) ? x_ : a, b2 = map_w(b, y_, MAX_PATH * 2) ? y_ : b
static BOOL WINAPI h_cpa(LPCSTR a, LPCSTR b, BOOL f) { PA2(a, b); return o_cpa(a2, b2, f); }
static BOOL WINAPI h_cpw(LPCWSTR a, LPCWSTR b, BOOL f) { PW2(a, b); return o_cpw(a2, b2, f); }
static BOOL WINAPI h_cpew(LPCWSTR a, LPCWSTR b, LPPROGRESS_ROUTINE r, LPVOID d, LPBOOL c, DWORD f) { PW2(a, b); return o_cpew(a2, b2, r, d, c, f); }
static BOOL WINAPI h_mfa(LPCSTR a, LPCSTR b) { PA2(a, b); return o_mfa(a2, b2); }
static BOOL WINAPI h_mfw(LPCWSTR a, LPCWSTR b) { PW2(a, b); return o_mfw(a2, b2); }
static BOOL WINAPI h_mfea(LPCSTR a, LPCSTR b, DWORD f) { PA2(a, b); return o_mfea(a2, b2, f); }
static BOOL WINAPI h_mfew(LPCWSTR a, LPCWSTR b, DWORD f) { PW2(a, b); return o_mfew(a2, b2, f); }
static BOOL WINAPI h_rda(LPCSTR p) { PA(p); return o_rda(p2); }
static BOOL WINAPI h_rdw(LPCWSTR p) { PW(p); return o_rdw(p2); }
static BOOL WINAPI h_sfaa(LPCSTR p, DWORD a) { PA(p); return o_sfaa(p2, a); }
static BOOL WINAPI h_sfaw(LPCWSTR p, DWORD a) { PW(p); return o_sfaw(p2, a); }

// ------------------------------------------------------------------ dongle
// The engine calls these GvrSmartDevice methods through its delay-load table for PLUSDE.dll.
// __fastcall with a dummy edx has the same stack layout as the original __thiscall.
// The engine creates more than one dongle device, so remember each until it is destroyed.
static void* volatile g_dongles[8];

static bool is_dongle(void* self)
{
    for (int i = 0; i < 8; i++) if (g_dongles[i] == self) return true;
    return false;
}

static void remember_dongle(void* self)
{
    for (int i = 0; i < 8; i++)
        if (InterlockedCompareExchangePointer((PVOID volatile*)&g_dongles[i], self, NULL) == NULL) return;
    shim_log("dongle: more than 8 devices");
}

static FARPROC plusde(const char* name)
{
    HMODULE m = GetModuleHandleA("PLUSDE.dll");
    if (!m) m = LoadLibraryA("PLUSDE.dll");
    FARPROC f = m ? GetProcAddress(m, name) : NULL;
    if (!f) shim_log("dongle: PLUSDE export missing: %s", name);
    return f;
}

typedef void* (__fastcall* SdCtor)(void*, void*, void*, char*, int);
typedef bool  (__fastcall* SdInserted)(void*, void*, __int64);
typedef void* (__fastcall* SdRead)(void*, void*, void*);
typedef void  (__fastcall* SdBuf)(void*, void*, char*, char*, int);
typedef __int64 (__fastcall* SdId)(void*, void*);
typedef void* (__fastcall* ErrCtor)(void*, void*);

static void* __fastcall h_sd_ctor(void* self, void* edx, void* engine, char* name, int type)
{
    static SdCtor o = (SdCtor)plusde("??0GvrSmartDevice@@QAE@PAVGvrDataEngine@@PADW4GVRSDType@GVRStorageDevice@@@Z");
    void* r = o(self, edx, engine, name, type);
    if (type == 2) { remember_dongle(self); shim_log("dongle: device created for game '%s'", name ? name : "?"); }
    return r;
}

static void __fastcall h_sd_dtor(void* self, void* edx)
{
    for (int i = 0; i < 8; i++) if (g_dongles[i] == self) g_dongles[i] = NULL;
    typedef void (__fastcall* SdDtor)(void*, void*);
    static SdDtor o = (SdDtor)plusde("??1GvrSmartDevice@@QAE@XZ");
    o(self, edx);
}

static bool __fastcall h_sd_inserted(void* self, void* edx, __int64 id)
{
    if (is_dongle(self)) return true;
    static SdInserted o = (SdInserted)plusde("?DongleInserted@GvrSmartDevice@@QAE_N_J@Z");
    return o(self, edx, id);
}

static void* __fastcall h_sd_read(void* self, void* edx, void* ret)
{
    if (is_dongle(self)) {
        static ErrCtor e = (ErrCtor)plusde("??0GvrError@@QAE@XZ");
        if (e) e(ret, NULL); else *(int*)ret = 0;
        return ret;
    }
    static SdRead o = (SdRead)plusde("?ReadHeader@GvrSmartDevice@@QAE?AVGvrError@@XZ");
    return o(self, edx, ret);
}

static void __fastcall h_sd_buf(void* self, void* edx, char* field, char* buf, int size)
{
    if (is_dongle(self)) {
        const char* v = "";
        if (!_stricmp(field, "Header.GameName")) v = "PGA";
        else if (!_stricmp(field, "Header.Version")) v = "4.0";
        else if (!_stricmp(field, "Header.Region")) v = "US";
        lstrcpynA(buf, v, size);
        shim_log("dongle: %s = '%s'", field, v);
        return;
    }
    static SdBuf o = (SdBuf)plusde("?GetBuffer@GvrSmartDevice@@QAEXPAD0H@Z");
    o(self, edx, field, buf, size);
}

static __int64 __fastcall h_sd_id(void* self, void* edx)
{
    if (is_dongle(self)) return 1;
    static SdId o = (SdId)plusde("?GetId@GvrSmartDevice@@QAE_JXZ");
    return o(self, edx);
}

static bool patch_delay_imports(HMODULE mod, const char* dll, const char* const* names, void* const* hooks, int count)
{
    BYTE* b = (BYTE*)mod;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (!dd.VirtualAddress) return false;
    DWORD* d = (DWORD*)(b + dd.VirtualAddress);
    int done = 0;
    for (; d[1]; d += 8) {
        DWORD base = (d[0] & 1) ? 0 : nt->OptionalHeader.ImageBase;
        if (_stricmp((char*)b + (d[1] - base), dll)) continue;
        DWORD* iat = (DWORD*)(b + (d[3] - base));
        DWORD* in = (DWORD*)(b + (d[4] - base));
        for (; *in; in++, iat++) {
            if (*in & 0x80000000) continue;
            const char* nm = (char*)b + (*in - base) + 2;
            for (int i = 0; i < count; i++) {
                if (strcmp(nm, names[i])) continue;
                DWORD old;
                VirtualProtect(iat, 4, PAGE_READWRITE, &old);
                *iat = (DWORD)hooks[i];
                VirtualProtect(iat, 4, old, &old);
                done++;
            }
        }
    }
    shim_log("dongle: %d of %d engine calls answered", done, count);
    return done == count;
}

// ------------------------------------------------------------------ Direct3D 9: window mode
typedef void* (WINAPI* D3DCreate9)(UINT);
typedef HRESULT (STDMETHODCALLTYPE* CreateDev)(void*, UINT, DWORD, HWND, DWORD, BYTE*, void***);
typedef HRESULT (STDMETHODCALLTYPE* ResetDev)(void*, BYTE*);
static D3DCreate9 o_d3dcreate;
static CreateDev o_createdev;
static ResetDev o_reset;

static void make_windowed(BYTE* pp)
{
    if (!g_windowed || !pp) return;
    *(DWORD*)(pp + 32) = TRUE;   // Windowed
    *(DWORD*)(pp + 48) = 0;      // FullScreen_RefreshRateInHz
    if (g_borderless && *(DWORD*)(pp + 16) == 0) {
        *(DWORD*)(pp + 12) = 1;  // one back buffer and the COPY swap effect: Direct3D then accepts
        *(DWORD*)(pp + 24) = 3;  // a target rectangle, which keeps the 4:3 shape
    }
}

static void place_window(HWND w, BYTE* pp)
{
    if (!g_windowed || !w || !pp) return;
    int cw = *(int*)pp, ch = *(int*)(pp + 4);
    if (cw <= 0 || ch <= 0) return;
    if (g_borderless) {
        if (cw * 3 > ch * 4 && g_resW) { cw = g_resW; ch = g_resH; }      // HDPatch: the exact shape, without rounding
        MONITORINFO mi = { sizeof mi };
        GetMonitorInfoA(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &mi);
        int mw = mi.rcMonitor.right - mi.rcMonitor.left, mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
        int pw = mw, ph = mh;
        if (!g_stretch) { if (mw * ch > mh * cw) pw = mh * cw / ch; else ph = mw * ch / cw; }
        SetRect(&g_picture, (mw - pw) / 2, (mh - ph) / 2, (mw - pw) / 2 + pw, (mh - ph) / 2 + ph);
        g_gameWindow = w;
        SetClassLongPtrA(w, GCLP_HBRBACKGROUND, (LONG_PTR)GetStockObject(BLACK_BRUSH));
        SetWindowLongA(w, GWL_STYLE, WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE);
        SetWindowLongA(w, GWL_EXSTYLE, WS_EX_APPWINDOW);
        SetWindowPos(w, HWND_NOTOPMOST, mi.rcMonitor.left, mi.rcMonitor.top, mw, mh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SetForegroundWindow(w);
        shim_log("window: borderless %dx%d, picture %dx%d", mw, mh, pw, ph);
        return;
    }
    SetWindowLongA(w, GWL_STYLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE);
    SetWindowLongA(w, GWL_EXSTYLE, 0);
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    SetWindowPos(w, HWND_NOTOPMOST, 40, 40, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

static void patch_vtable(void* obj, int index, void* hook, void** orig)
{
    void** vt = *(void***)obj;
    if (vt[index] == hook) return;
    *orig = vt[index];
    DWORD old;
    VirtualProtect(&vt[index], 4, PAGE_EXECUTE_READWRITE, &old);
    vt[index] = hook;
    VirtualProtect(&vt[index], 4, old, &old);
}

static HRESULT STDMETHODCALLTYPE h_reset(void* dev, BYTE* pp)
{
    make_windowed(pp);
    HRESULT r = o_reset(dev, pp);
    shim_log("d3d9: Reset %dx%d = 0x%08lx", pp ? *(int*)pp : 0, pp ? *(int*)(pp + 4) : 0, r);
    return r;
}

// [Debug] Trace: texture creation failures, and the name of any texture the engine cannot get.
typedef HRESULT (STDMETHODCALLTYPE* CreateTex)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**, HANDLE*);
static CreateTex o_createtex;

static HRESULT STDMETHODCALLTYPE h_createtex(void* dev, UINT w, UINT h, UINT lv, DWORD use, DWORD fmt, DWORD pool, void** tex, HANDLE* sh)
{
    HRESULT r = o_createtex(dev, w, h, lv, use, fmt, pool, tex, sh);
    if (r < 0) {
        static volatile LONG n = 0;
        if (InterlockedIncrement(&n) <= 25)
            shim_log("d3d9: CreateTexture %ux%u levels %u usage 0x%lx format %lu (%c%c%c%c) pool %lu = 0x%08lx", w, h, lv, use, fmt,
                     fmt > 255 ? (char)fmt : '-', fmt > 255 ? (char)(fmt >> 8) : '-', fmt > 255 ? (char)(fmt >> 16) : '-', fmt > 255 ? (char)(fmt >> 24) : '-', pool, r);
    }
    return r;
}

typedef void* (__fastcall* GetTex)(void*, void*, const char* const*, int*);
static GetTex o_gettex;

static void* __fastcall h_gettex(void* self, void* edx, const char* const* name, int* err)
{
    void* r = o_gettex(self, edx, name, err);
    if (!r) shim_log("texture not loaded: '%s' (error %d)", name && *name ? *name : "?", err ? *err : 0);
    return r;
}

// [Debug] Trace: every 3 seconds, log the frame rate and save what the game really drew to
// LOG\frame.bmp. Read from the back buffer, so it works behind other windows.
#define VCALL(obj, idx, type) ((type)((*(void***)(obj))[idx]))

static void save_frame(void* dev, DWORD frames, double fps)
{
    typedef HRESULT (STDMETHODCALLTYPE* GBB)(void*, UINT, UINT, DWORD, void**);
    typedef HRESULT (STDMETHODCALLTYPE* COS)(void*, UINT, UINT, DWORD, DWORD, void**, HANDLE*);
    typedef HRESULT (STDMETHODCALLTYPE* GRD)(void*, void*, void*);
    typedef HRESULT (STDMETHODCALLTYPE* DESC)(void*, DWORD*);
    typedef HRESULT (STDMETHODCALLTYPE* LOCK)(void*, void*, const RECT*, DWORD);
    typedef HRESULT (STDMETHODCALLTYPE* UNLOCK)(void*);
    typedef ULONG (STDMETHODCALLTYPE* REL)(void*);
    typedef HRESULT (STDMETHODCALLTYPE* CRT)(void*, UINT, UINT, DWORD, DWORD, DWORD, BOOL, void**, HANDLE*);
    typedef HRESULT (STDMETHODCALLTYPE* STR)(void*, void*, const RECT*, void*, const RECT*, DWORD);
    void* bb = NULL, *sys = NULL, *resolved = NULL;
    HRESULT hb = VCALL(dev, 18, GBB)(dev, 0, 0, 0, &bb);
    if (hb < 0 || !bb) { shim_log("capture: GetBackBuffer = 0x%08lx", hb); return; }
    DWORD d[8] = { 0 };   // Format, Type, Usage, Pool, MultiSampleType, Quality, Width, Height
    VCALL(bb, 12, DESC)(bb, d);
    void* src = bb;
    if (d[4]) {           // an anti-aliased surface must be resolved before it can be read
        HRESULT hc = VCALL(dev, 28, CRT)(dev, d[6], d[7], d[0], 0, 0, FALSE, &resolved, NULL);
        HRESULT hs = hc >= 0 ? VCALL(dev, 34, STR)(dev, bb, NULL, resolved, NULL, 0) : hc;
        if (hs < 0) shim_log("capture: resolve of %lux anti-aliased frame = 0x%08lx", d[4], hs);
        else src = resolved;
    }
    HRESULT hr = VCALL(dev, 36, COS)(dev, d[6], d[7], d[0], 2 /*SYSTEMMEM*/, &sys, NULL);
    HRESULT hg = (hr >= 0 && sys) ? VCALL(dev, 32, GRD)(dev, src, sys) : hr;
    if (hg < 0) shim_log("capture: format %lu, %lux%lu, multisample %lu: read = 0x%08lx", d[0], d[6], d[7], d[4], hg);
    if (hg >= 0) {
        struct { int pitch; BYTE* bits; } lr = { 0, NULL };
        if (VCALL(sys, 13, LOCK)(sys, &lr, NULL, 0x10 /*READONLY*/) >= 0) {
            int w = (int)d[6], h = (int)d[7], row = w * 3 + (4 - (w * 3) % 4) % 4;
            DWORD size = row * h;
            BYTE* px = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
            unsigned __int64 sum = 0;
            if (px) {
                for (int y = 0; y < h; y++) {
                    const BYTE* s = lr.bits + lr.pitch * y;
                    BYTE* t = px + row * (h - 1 - y);
                    for (int x = 0; x < w; x++) { t[x * 3] = s[x * 4]; t[x * 3 + 1] = s[x * 4 + 1]; t[x * 3 + 2] = s[x * 4 + 2]; sum += s[x * 4 + 1]; }
                }
                char path[MAX_PATH]; _snprintf(path, sizeof path, "%s\\LOG\\frame.bmp", g_root);
                HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
                if (f != INVALID_HANDLE_VALUE) {
                    BITMAPFILEHEADER fh = { 0x4D42, 54 + size, 0, 0, 54 };
                    BITMAPINFOHEADER ih = { sizeof ih, w, h, 1, 24, BI_RGB, size };
                    DWORD n; WriteFile(f, &fh, 14, &n, NULL); WriteFile(f, &ih, 40, &n, NULL); WriteFile(f, px, size, &n, NULL); CloseHandle(f);
                }
                HeapFree(GetProcessHeap(), 0, px);
            }
            VCALL(sys, 14, UNLOCK)(sys);
            shim_log("frame %lu: %.1f fps, %dx%d, brightness %d/255", frames, fps, w, h, (int)(sum / (w * h)));
        }
    }
    if (sys) VCALL(sys, 2, REL)(sys);
    if (resolved) VCALL(resolved, 2, REL)(resolved);
    VCALL(bb, 2, REL)(bb);
}

// How often the game reads its window messages (Windows calls it "not responding" if it stops).
static volatile LONG g_peeks = 0;
static volatile LONG g_cursorMoves = 0, g_cursorClips = 0, g_cursorShows = 0;

// [Debug] Trace: what the game asks the graphics card to do, summed over each 3 second report.
// Tells an empty 3D view (nothing drawn) from a broken camera (drawn, but with invalid numbers).
static volatile LONG g_nClear, g_nDraw, g_nDrawUp, g_nTargets, g_nBadMatrix, g_nBadConst;
static float g_view[16], g_proj[16], g_badM[16];
static DWORD g_badKind, g_viewport[6];

static bool bad_floats(const float* f, UINT n)
{
    for (UINT i = 0; i < n; i++) if ((((const DWORD*)f)[i] & 0x7F800000) == 0x7F800000) return true;
    return false;
}

typedef HRESULT (STDMETHODCALLTYPE* DevClear)(void*, DWORD, const void*, DWORD, DWORD, float, DWORD);
typedef HRESULT (STDMETHODCALLTYPE* DevTransform)(void*, DWORD, const float*);
typedef HRESULT (STDMETHODCALLTYPE* DevDraw)(void*, DWORD, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE* DevDrawIdx)(void*, DWORD, INT, UINT, UINT, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE* DevDrawUp)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (STDMETHODCALLTYPE* DevConst)(void*, UINT, const float*, UINT);
typedef HRESULT (STDMETHODCALLTYPE* DevTarget)(void*, DWORD, void*);
typedef HRESULT (STDMETHODCALLTYPE* DevViewport)(void*, const DWORD*);
static DevClear o_dclear; static DevTransform o_dtrans; static DevDraw o_ddraw; static DevDrawIdx o_ddrawi;
static DevDrawUp o_ddrawup; static DevConst o_dconst; static DevTarget o_dtarget; static DevViewport o_dviewport;

static HRESULT STDMETHODCALLTYPE h_dclear(void* d, DWORD n, const void* r, DWORD f, DWORD c, float z, DWORD st) { g_nClear++; return o_dclear(d, n, r, f, c, z, st); }
static HRESULT STDMETHODCALLTYPE h_dtrans(void* d, DWORD k, const float* m)
{
    if (m) {
        if (bad_floats(m, 16)) { g_nBadMatrix++; g_badKind = k; memcpy(g_badM, m, 64); }
        if (k == 2) memcpy(g_view, m, 64);
        if (k == 3 && m[11] != 0) memcpy(g_proj, m, 64);      // the 3D view, not the flat overlay
    }
    return o_dtrans(d, k, m);
}
static HRESULT STDMETHODCALLTYPE h_ddraw(void* d, DWORD t, UINT a, UINT n) { g_nDraw++; return o_ddraw(d, t, a, n); }
static HRESULT STDMETHODCALLTYPE h_ddrawi(void* d, DWORD t, INT b, UINT m, UINT v, UINT s, UINT n) { g_nDraw++; return o_ddrawi(d, t, b, m, v, s, n); }
static HRESULT STDMETHODCALLTYPE h_ddrawup(void* d, DWORD t, UINT n, const void* v, UINT s) { g_nDrawUp++; return o_ddrawup(d, t, n, v, s); }
static HRESULT STDMETHODCALLTYPE h_dconst(void* d, UINT r, const float* f, UINT n) { if (f && bad_floats(f, n * 4)) g_nBadConst++; return o_dconst(d, r, f, n); }
static HRESULT STDMETHODCALLTYPE h_dtarget(void* d, DWORD i, void* s) { g_nTargets++; return o_dtarget(d, i, s); }
static HRESULT STDMETHODCALLTYPE h_dviewport(void* d, const DWORD* v) { if (v) memcpy(g_viewport, v, 24); return o_dviewport(d, v); }

static bool hook_slot(void* obj, int slot, void* hook, void** orig);

static void trace_device(void* dev)
{
    static const struct { int slot; void* hook; void** orig; } k[] = {
        { 37, (void*)h_dtarget, (void**)&o_dtarget }, { 43, (void*)h_dclear, (void**)&o_dclear }, { 44, (void*)h_dtrans, (void**)&o_dtrans },
        { 47, (void*)h_dviewport, (void**)&o_dviewport }, { 81, (void*)h_ddraw, (void**)&o_ddraw }, { 82, (void*)h_ddrawi, (void**)&o_ddrawi },
        { 83, (void*)h_ddrawup, (void**)&o_ddrawup }, { 94, (void*)h_dconst, (void**)&o_dconst } };
    for (int i = 0; i < (int)(sizeof k / sizeof k[0]); i++) {
        hook_slot(dev, k[i].slot, k[i].hook, k[i].orig);
    }
}

static void log_matrix(const char* n, const float* m)
{
    shim_log("  %s: %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g", n,
             m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
}

static void log_drawing(DWORD frames)
{
    if (!frames) return;
    LONG c = InterlockedExchange(&g_nClear, 0), d = InterlockedExchange(&g_nDraw, 0), u = InterlockedExchange(&g_nDrawUp, 0), t = InterlockedExchange(&g_nTargets, 0);
    LONG bm = InterlockedExchange(&g_nBadMatrix, 0), bc = InterlockedExchange(&g_nBadConst, 0);
    shim_log("drawing per frame: clears %.1f, draws %.1f, direct draws %.1f, target changes %.1f; invalid matrices %ld (kind %lu), invalid constants %ld; viewport %lu,%lu %lux%lu",
             (double)c / frames, (double)d / frames, (double)u / frames, (double)t / frames, bm, g_badKind, bc, g_viewport[0], g_viewport[1], g_viewport[2], g_viewport[3]);
    log_matrix("view", g_view); log_matrix("projection", g_proj);
    if (bm) log_matrix("invalid", g_badM);
}

static void frame_tick(void* dev)
{
    static DWORD frames = 0, lastTick = 0, lastFrames = 0;
    frames++;
    DWORD now = GetTickCount();
    if (frames == 1) trace_device(dev);
    if (frames <= 3) shim_log("present: call %lu", frames);
    if (!lastTick) lastTick = now;
    if (now - lastTick >= 3000) {
        double fps = (frames - lastFrames) * 1000.0 / (now - lastTick);
        shim_log("present: frame %lu, %.1f fps, window-message reads in this period: %ld", frames, fps, InterlockedExchange(&g_peeks, 0));
        LONG mv = InterlockedExchange(&g_cursorMoves, 0), cl = InterlockedExchange(&g_cursorClips, 0), sh = InterlockedExchange(&g_cursorShows, 0);
        HWND fg = GetForegroundWindow(); DWORD fgPid = 0; if (fg) GetWindowThreadProcessId(fg, &fgPid);
        shim_log("cursor: blocked moves %ld, blocked clips %ld, show calls %ld, game has focus %d", mv, cl, sh, fgPid == GetCurrentProcessId());
        save_frame(dev, frames, fps);
        log_drawing(frames - lastFrames);
        lastTick = now; lastFrames = frames;
    }
}

// The engine's own frame function. Its idle loop (BodyC::WaitForSwing) never reads window
// messages, so they are read here: the window can then be clicked, moved and closed.
typedef HRESULT (__fastcall* DxPresent)(void*, void*, const RECT*, const RECT*, HWND, const void*);
static DxPresent o_dxpresent;

static volatile bool g_endOnQuit = false;        // online wait: the engine fails without its window, so the program ends with it
static void pump_messages(void)
{
    static volatile LONG busy = 0;
    if (InterlockedExchange(&busy, 1)) return;       // a message handler may present again
    MSG m;
    for (int i = 0; i < 32 && PeekMessageA(&m, NULL, 0, 0, PM_REMOVE); i++) {
        if (m.message == WM_QUIT) { if (g_endOnQuit) { shim_log("online: window closed, the program ends"); TerminateProcess(GetCurrentProcess(), 0); } PostQuitMessage((int)m.wParam); break; }
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    InterlockedExchange(&busy, 0);
}

static HRESULT __fastcall h_dxpresent(void* self, void* edx, const RECT* a, const RECT* b, HWND w, const void* r)
{
    if (g_trace) frame_tick(*(void**)((BYTE*)self + 0x2023));
    if (g_windowed && g_borderless && g_gameWindow && !b) {
        static DWORD bars = 0;                       // black bars, repainted once a second
        DWORD now = GetTickCount();
        if (now - bars > 1000) {
            bars = now;
            if (HDC dc = GetDC(g_gameWindow)) {
                RECT c; GetClientRect(g_gameWindow, &c);
                ExcludeClipRect(dc, g_picture.left, g_picture.top, g_picture.right, g_picture.bottom);
                FillRect(dc, &c, (HBRUSH)GetStockObject(BLACK_BRUSH));
                ReleaseDC(g_gameWindow, dc);
            }
        }
        b = &g_picture;
    }
    HRESULT hr = o_dxpresent(self, edx, a, b, w, r);
    if (g_windowed) pump_messages();
    return hr;
}


#include "PgaHd.h"
#include "PgaFace.h"

static void load_resolution(const char* ini)
{
    char v[32];
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    GetPrivateProfileStringA("Display", "HDPatch", "true", v, sizeof v, ini);
    g_face = !g_isShell && strstr(GetCommandLineA(), "/GAMEFACE") != NULL;
    g_hd = !g_isShell && !g_face && g_windowed && (!_stricmp(v, "true") || !strcmp(v, "1"));
    GetPrivateProfileStringA("Display", "Resolution", "auto", v, sizeof v, ini);
    if (!_stricmp(v, "auto")) {                  // the whole screen, or the largest 4:3 picture that fits it
        int w = sw, h = sh;
        if (!g_hd) { if (w * 3 > h * 4) w = h * 4 / 3; else h = w * 3 / 4; }
        g_resW = g_hd ? w & ~1 : w & ~7; g_resH = h & ~1;
    } else if (sscanf(v, "%dx%d", &g_resW, &g_resH) != 2 || g_resW < 640 || g_resH < 480 || g_resW > 8192 || g_resH > 8192) {
        shim_log("display: Resolution '%s' not understood, using 800x600", v);
        g_resW = g_resH = 0;
    }
    if (!g_hd) return;
    if (!g_resW || g_resW * 3 <= g_resH * 4) {   // 4:3 or narrower: the original layout fits
        g_hd = false;
        if (g_resW * 3 < g_resH * 4) g_resH = (g_resW * 3 / 4) & ~1;
        return;
    }
    int hud = GetPrivateProfileIntA("Display", "HudSize", 100, ini);
    hd_base(g_resW, g_resH, 600 * 100 / max(50, min(100, hud)));
}

static void hook_dx_present(HMODULE dx)
{
    BYTE* f = (BYTE*)GetProcAddress(dx, "?Present@CDirect3DDevice8@@UAEJPBUtagRECT@@0PAUHWND__@@PBU_RGNDATA@@@Z");
    static const BYTE expect[6] = { 0x8A, 0x81, 0xDA, 0x1C, 0x00, 0x00 };   // mov al, [ecx+0x1cda]
    if (!f || memcmp(f, expect, 6)) { shim_log("present: engine frame function not hookable"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return;
    memcpy(t, f, 6);
    t[6] = 0xE9;
    *(DWORD*)(t + 7) = (DWORD)((f + 6) - (t + 11));
    o_dxpresent = (DxPresent)t;
    DWORD old;
    VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old);
    f[0] = 0xE9;
    *(DWORD*)(f + 1) = (DWORD)((BYTE*)h_dxpresent - (f + 5));
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 6);
    shim_log("present: engine frame function hooked");
}

// [Debug] Trace: the window events that can make an arcade game stop.
static WNDPROC o_wndproc;

static LRESULT CALLBACK h_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    const char* n = NULL;
    switch (m) {
    case WM_ACTIVATE: n = "WM_ACTIVATE"; break;
    case WM_ACTIVATEAPP: n = "WM_ACTIVATEAPP"; break;
    case WM_SETFOCUS: n = "WM_SETFOCUS"; break;
    case WM_KILLFOCUS: n = "WM_KILLFOCUS"; break;
    case WM_CLOSE: n = "WM_CLOSE"; break;
    case WM_DESTROY: n = "WM_DESTROY"; break;
    case WM_SYSCOMMAND: n = "WM_SYSCOMMAND"; break;
    case WM_LBUTTONDOWN: n = "WM_LBUTTONDOWN"; break;
    case WM_RBUTTONDOWN: n = "WM_RBUTTONDOWN"; break;
    case WM_KEYDOWN: n = "WM_KEYDOWN"; break;
    case WM_SIZE: n = "WM_SIZE"; break;
    case WM_DISPLAYCHANGE: n = "WM_DISPLAYCHANGE"; break;
    case WM_QUERYENDSESSION: n = "WM_QUERYENDSESSION"; break;
    }
    if (n) {
        static volatile LONG count = 0;
        if (InterlockedIncrement(&count) <= 120) shim_log("window: %s wparam 0x%lx lparam 0x%lx", n, (DWORD)w, (DWORD)l);
    }
    return CallWindowProcA(o_wndproc, h, m, w, l);
}

#include "PgaScale.h"

static HRESULT STDMETHODCALLTYPE h_createdev(void* d3d, UINT ad, DWORD type, HWND focus, DWORD flags, BYTE* pp, void*** out)
{
    make_windowed(pp);
    HWND w = pp && *(HWND*)(pp + 28) ? *(HWND*)(pp + 28) : focus;
    place_window(w, pp);
    if (g_trace && w && !o_wndproc) o_wndproc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)h_wndproc);
    g_scaling = g_windowed && g_resW && pp && *(int*)pp == g_baseW && *(int*)(pp + 4) == g_baseH && (g_hd || g_resW != g_baseW || g_resH != g_baseH);   // HDPatch also needs the drawing hooks at the same size
    if (g_scaling) { *(int*)pp = g_resW; *(int*)(pp + 4) = g_resH; g_sx = g_resW / (float)g_baseW; g_sy = g_resH / (float)g_baseH; }
    HRESULT r = o_createdev(d3d, ad, type, focus, flags, pp, out);
    shim_log("d3d9: CreateDevice %dx%d fmt %lu windowed %lu flags 0x%lx = 0x%08lx", pp ? *(int*)pp : 0, pp ? *(int*)(pp + 4) : 0,
             pp ? *(DWORD*)(pp + 8) : 0, pp ? *(DWORD*)(pp + 32) : 0, flags, r);
    if (pp) shim_log("d3d9: back buffers %lu, multisample %lu, swap effect %lu, present flags 0x%lx, interval 0x%lx, adapter %u",
                     *(DWORD*)(pp + 12), *(DWORD*)(pp + 16), *(DWORD*)(pp + 24), *(DWORD*)(pp + 44), *(DWORD*)(pp + 52), ad);
    if (g_scaling) {
        *(int*)pp = g_baseW; *(int*)(pp + 4) = g_baseH;                    // the engine reads its size back from here
        if (r >= 0 && out && *out) scale_device(*out);
    }
    if (r >= 0 && out && *out) {
        patch_vtable(*out, 16, (void*)h_reset, (void**)&o_reset);
        patch_vtable(*out, 23, (void*)h_createtex, (void**)&o_createtex);
    }
    return r;
}

// The engine refuses a size that is not in the screen's list. Its own 800x600 entry becomes the wide size.
typedef HRESULT (STDMETHODCALLTYPE* EnumModes)(void*, UINT, DWORD, UINT, DWORD*);
static EnumModes o_enummodes;
static HRESULT STDMETHODCALLTYPE h_enummodes(void* d3d, UINT ad, DWORD fmt, UINT n, DWORD* m)
{
    HRESULT r = o_enummodes(d3d, ad, fmt, n, m);
    if (r >= 0 && m && m[0] == 800 && m[1] == 600) { m[0] = g_baseW; m[1] = g_baseH; }
    return r;
}

static void* WINAPI h_d3dcreate(UINT v)
{
    void* d = o_d3dcreate(v);
    shim_log("d3d9: Direct3DCreate9(%u) = %p", v, d);
    if (d) patch_vtable(d, 16, (void*)h_createdev, (void**)&o_createdev);
    if (d && g_hd) patch_vtable(d, 7, (void*)h_enummodes, (void**)&o_enummodes);
    return d;
}

static bool patch_import(HMODULE mod, const char* dll, const char* name, void* hook, void** orig)
{
    BYTE* b = (BYTE*)mod;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR* i = (IMAGE_IMPORT_DESCRIPTOR*)(b + dd.VirtualAddress); i->Name; i++) {
        if (_stricmp((char*)b + i->Name, dll)) continue;
        IMAGE_THUNK_DATA* in = (IMAGE_THUNK_DATA*)(b + (i->OriginalFirstThunk ? i->OriginalFirstThunk : i->FirstThunk));
        IMAGE_THUNK_DATA* iat = (IMAGE_THUNK_DATA*)(b + i->FirstThunk);
        for (; in->u1.AddressOfData; in++, iat++) {
            if (in->u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            if (strcmp(((IMAGE_IMPORT_BY_NAME*)(b + in->u1.AddressOfData))->Name, name)) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, 4, PAGE_READWRITE, &old);
            *orig = (void*)iat->u1.Function;
            iat->u1.Function = (DWORD)hook;
            VirtualProtect(&iat->u1.Function, 4, old, &old);
            return true;
        }
    }
    return false;
}

// The game links Engine.dll as a delay-load import: each slot is filled at its first use, unless it
// is already set.
static bool patch_delay_import(HMODULE mod, HMODULE target, const char* name, void* hook, void** orig)
{
    BYTE* b = (BYTE*)mod;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress;
    *orig = (void*)GetProcAddress(target, name);
    if (!rva || !*orig) return false;
    // attributes, name, module handle, address table, name table, ...
    for (DWORD* d = (DWORD*)(b + rva); d[1]; d += 8) {
        BYTE* base = (d[0] & 1) ? b : NULL;            // old linkers store addresses, newer ones offsets
        DWORD* slot = (DWORD*)(base + d[3]);
        for (DWORD* in = (DWORD*)(base + d[4]); *in; in++, slot++) {
            if ((*in & IMAGE_ORDINAL_FLAG) || strcmp((char*)((IMAGE_IMPORT_BY_NAME*)(base + *in))->Name, name)) continue;
            DWORD old;
            VirtualProtect(slot, 4, PAGE_READWRITE, &old);
            *slot = (DWORD)hook;
            VirtualProtect(slot, 4, old, &old);
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------------------ display guard
static LONG WINAPI h_cds(DEVMODEA* d, DWORD f) { shim_log("display: resolution change ignored"); return DISP_CHANGE_SUCCESSFUL; }
static LONG WINAPI h_cdsex(LPCSTR n, DEVMODEA* d, HWND h, DWORD f, LPVOID p) { shim_log("display: resolution change ignored"); return DISP_CHANGE_SUCCESSFUL; }
static void* o_cds, *o_cdsex;

// ------------------------------------------------------------------ late patches
// ------------------------------------------------------------------ virtual trackball board
// The engine ends with error 4 when the arcade's USB I/O board is missing. A real board always
// wins. Without one, CUSBIO points at this block: +0 and +2 are the 16-bit trackball counters,
// +0x18 the button byte and +0x1C a millisecond timestamp.
static BYTE g_board[256];
static volatile bool g_fakeBoard = false;

typedef int  (__fastcall* UsbInit)(void*, void*);
typedef void (__fastcall* UsbUpdate)(void*, void*, int);
typedef void (__fastcall* UsbClose)(void*, void*);
typedef void (__fastcall* UsbSpi)(void*, void*, int, BYTE, BYTE*);
static UsbInit o_usb_init; static UsbUpdate o_usb_update; static UsbClose o_usb_close;
static UsbSpi o_usb_read, o_usb_write;

static int __fastcall h_usb_init(void* self, void* edx)
{
    if (g_fakeBoard) return 1;
    int r = o_usb_init(self, edx);
    if (r) { shim_log("board: real USB I/O board found"); return r; }
    *(void**)((BYTE*)self + 4) = g_board;
    g_fakeBoard = true;
    shim_log("board: no USB I/O board, using the virtual trackball board");
    return 1;
}

#include "PgaInput.h"
#include "PgaNet.h"

static void __fastcall h_usb_update(void* self, void* edx, int n)
{
    if (!g_fakeBoard) { o_usb_update(self, edx, n); return; }
    input_board();
}

static void __fastcall h_usb_close(void* self, void* edx)
{
    if (!g_fakeBoard) o_usb_close(self, edx);
}

static void __fastcall h_usb_read(void* self, void* edx, int dev, BYTE addr, BYTE* buf)
{
    if (!g_fakeBoard) { o_usb_read(self, edx, dev, addr, buf); return; }
    shim_log("board: memory read at 0x%02x ignored", addr);
}

static void __fastcall h_usb_write(void* self, void* edx, int dev, BYTE addr, BYTE* buf)
{
    if (!g_fakeBoard) { o_usb_write(self, edx, dev, addr, buf); return; }
    shim_log("board: memory write at 0x%02x ignored", addr);
}

// Output and input-mode calls (the shell's lamps and board setup) have nothing to talk to.
typedef void (__fastcall* UsbMode)(void*, void*, int, BYTE);
typedef void (__fastcall* UsbOut)(void*, void*, int, BYTE, BYTE, BYTE);
static UsbMode o_usb_mode;
static UsbOut o_usb_out;
static void __fastcall h_usb_mode(void* self, void* edx, int d, BYTE m) { if (!g_fakeBoard) o_usb_mode(self, edx, d, m); }
static void __fastcall h_usb_out(void* self, void* edx, int d, BYTE a, BYTE b, BYTE c) { if (!g_fakeBoard) o_usb_out(self, edx, d, a, b, c); }

static void hook_board(HMODULE engine)
{
    int n = 0;
    n += patch_import(engine, "USBIOExtreme.dll", "?CUSBIO_Init@CUSBIO@@QAEHXZ", (void*)h_usb_init, (void**)&o_usb_init);
    n += patch_import(engine, "USBIOExtreme.dll", "?CUSBIO_Update@CUSBIO@@QAEXH@Z", (void*)h_usb_update, (void**)&o_usb_update);
    n += patch_import(engine, "USBIOExtreme.dll", "?CUSBIO_Close@CUSBIO@@QAEXXZ", (void*)h_usb_close, (void**)&o_usb_close);
    n += patch_import(engine, "USBIOExtreme.dll", "?ReadSPIMemory@CUSBIO@@QAEXHEPAE@Z", (void*)h_usb_read, (void**)&o_usb_read);
    n += patch_import(engine, "USBIOExtreme.dll", "?WriteSPIMemory@CUSBIO@@QAEXHEPAE@Z", (void*)h_usb_write, (void**)&o_usb_write);
    n += patch_import(engine, "USBIOExtreme.dll", "?SetInputMode@CUSBIO@@QAEXHE@Z", (void*)h_usb_mode, (void**)&o_usb_mode);
    n += patch_import(engine, "USBIOExtreme.dll", "?SetOutputValue@CUSBIO@@QAEXHEEE@Z", (void*)h_usb_out, (void**)&o_usb_out);
    shim_log("board: %d board calls hooked", n);
}

// In a window the game may not move or trap the pointer: a warp would also cancel the mouse swing.
typedef int (WINAPI* ShowCur)(BOOL);
static ShowCur o_showcur;
static BOOL WINAPI h_setcur(int, int) { InterlockedIncrement(&g_cursorMoves); return TRUE; }
static BOOL WINAPI h_clipcur(const RECT* r) { if (r) InterlockedIncrement(&g_cursorClips); return TRUE; }
static int WINAPI h_showcur(BOOL b) { InterlockedIncrement(&g_cursorShows); return o_showcur(b); }

static void hook_tasks(void);
static void guard_modules(void)
{
    static const char* const names[] = { NULL, "DXWrap.dll", "Engine.dll" };
    static bool done[3];
    if (!o_showcur) o_showcur = (ShowCur)GetProcAddress(GetModuleHandleA("user32.dll"), "ShowCursor");
    for (int i = 0; i < 3; i++) {
        if (done[i]) continue;
        HMODULE m = names[i] ? GetModuleHandleA(names[i]) : GetModuleHandleA(NULL);
        if (!m) continue;
        done[i] = true;
        void* dummy;
        patch_import(m, "USER32.dll", "SetCursorPos", (void*)h_setcur, &dummy);
        patch_import(m, "USER32.dll", "ClipCursor", (void*)h_clipcur, &dummy);
        patch_import(m, "USER32.dll", "ShowCursor", (void*)h_showcur, &dummy);
        if (!g_isShell) patch_import(m, "USER32.dll", "GetAsyncKeyState", (void*)h_asynckey, &dummy);
        if (!g_isShell && i == 2 && !patch_delay_import(GetModuleHandleA(NULL), m, "?GetEvent@GvrTrackballConverter@@QAEEXZ", (void*)h_ballevent, (void**)&o_ballevent))
            shim_log("controls: pause menu keys NOT available");
    }
}

// ------------------------------------------------------------------ the arcade shell (AMPlayer)
// Only the game itself may be started from the menus. GammaSet, HideTaskbar, LEDInit, shutdown,
// rundll32 and the cabinet monitors are refused and logged, so the PC stays a normal desktop.
static bool launch_allowed(const char* lower)
{
    static const char* const ok[] = { "csc.exe", "cvtres.exe" };     // .NET's XML serializer
    for (int i = 0; i < 2; i++) if (strstr(lower, ok[i])) return true;
    return false;
}

// The menus count the users of a shared text without a lock. That may be behind a rare crash where a
// text was damaged (cause not proven). MenuOneCore=true runs the menus on one core.
static DWORD_PTR g_allCores = 0;                          // what the round gets back, 0 = nothing changed
static void menus_on_one_core(const char* ini)
{
    char v[16];
    DWORD_PTR mine = 0, all = 0;
    GetPrivateProfileStringA("Debug", "MenuOneCore", "false", v, sizeof v, ini);
    if (_stricmp(v, "true") && strcmp(v, "1")) return;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &mine, &all) || !mine) return;
    DWORD_PTR one = mine & (~mine + 1);
    if (!SetProcessAffinityMask(GetCurrentProcess(), one)) { shim_log("menus: could not choose one core (%lu)", GetLastError()); return; }
    g_allCores = mine;
    shim_log("menus: on one processor core (0x%lx of 0x%lx)", (DWORD)one, (DWORD)mine);
}

static void inject_self(HANDLE proc, HANDLE thread)
{
    char shim[MAX_PATH];
    _snprintf(shim, sizeof shim, "%s\\PgaShim.dll", g_root);
    shim[sizeof shim - 1] = 0;
    SIZE_T n = strlen(shim) + 1;
    void* mem = VirtualAllocEx(proc, NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    FARPROC load = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    if (!mem || !WriteProcessMemory(proc, mem, shim, n, NULL) || !QueueUserAPC((PAPCFUNC)load, thread, (ULONG_PTR)mem))
        shim_log("launch: could not load the shim into the game (%lu)", GetLastError());
}

typedef BOOL (WINAPI* CPrA)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION);
static CPrA o_cprA;

static BOOL WINAPI h_cprA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa, LPSECURITY_ATTRIBUTES ta, BOOL inh, DWORD fl,
                          LPVOID env, LPCSTR cwd, LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi)
{
    char line[4096], low[4096];
    lstrcpynA(line, cmd ? cmd : (app ? app : ""), sizeof line);
    lstrcpynA(low, line, sizeof low);
    _strlwr(low);
    if (!strstr(low, "pga_tour_golf_2006.exe")) {
        if (launch_allowed(low)) return o_cprA(app, cmd, pa, ta, inh, fl, env, cwd, si, pi);
        shim_log("launch refused: %s", line);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return FALSE;
    }
    // The first word is the game's C:\ path: it becomes the real one, quoted.
    const char* p = line;
    char exe[MAX_PATH] = "", mapped[MAX_PATH * 2];
    if (*p == '"') {
        p++;
        const char* e = strchr(p, '"');
        size_t L = e ? (size_t)(e - p) : strlen(p);
        if (L >= sizeof exe) L = sizeof exe - 1;
        memcpy(exe, p, L); exe[L] = 0;
        p = e ? e + 1 : p + L;
    } else {
        const char* e = strchr(p, ' ');
        size_t L = e ? (size_t)(e - p) : strlen(p);
        if (L >= sizeof exe) L = sizeof exe - 1;
        memcpy(exe, p, L); exe[L] = 0;
        p += L;
    }
    const char* real = map_a(exe, mapped, sizeof mapped) ? mapped : exe;
    char fixed[4096], dir[MAX_PATH * 2];
    _snprintf(fixed, sizeof fixed, "\"%s\"%s", real, p);
    fixed[sizeof fixed - 1] = 0;
    LPCSTR cwd2 = (cwd && map_a(cwd, dir, sizeof dir)) ? dir : cwd;
    // World Tour never expected Free Play: with no holes paid for it ends before the first shot.
    char* buy = strstr(fixed, "/GVRGAME 5 ") ? strstr(fixed, "/BUYIN  /AE  ") : NULL;
    if (buy) memcpy(buy, "/FREEPLAY    ", 13);
    shim_log("launch: %s", fixed);
    BOOL ok = o_cprA(NULL, fixed, pa, ta, inh, fl | CREATE_SUSPENDED, env, cwd2, si, pi);
    if (!ok) { shim_log("launch failed: Windows error %lu", GetLastError()); return FALSE; }
    if (g_allCores && !SetProcessAffinityMask(pi->hProcess, g_allCores)) shim_log("launch: could not give the round all cores (%lu)", GetLastError());
    inject_self(pi->hProcess, pi->hThread);
    if (!(fl & CREATE_SUSPENDED)) ResumeThread(pi->hThread);
    return TRUE;
}

static BOOL WINAPI h_settz(const void*) { shim_log("guard: time zone change refused"); return TRUE; }

// The dongle plug-in. Same answers as the cabinet's key: the shell waits for its "valid" event.
typedef void* (__cdecl* DongleCb)(int*);
static DongleCb g_dongleCb;

static int __cdecl h_dongle_init(void* cb) { g_dongleCb = (DongleCb)cb; shim_log("dongle: shell plug-in answered by the shim"); return 7; }
static BYTE __cdecl h_dongle_fin(void) { return 1; }

static void* __cdecl h_dongle_msg(int* m)
{
    static BYTE valid = 1;
    static char game[] = "PGA", version[] = "4.0", region[] = "US";
    static __int64 serial = 1;
    int id = m ? m[1] : -1;
    switch (id) {
    case 0x02: case 0x23: {
        ((BYTE*)m)[0x14] = 1;
        int ev[6] = { 0, 0x24, 1, 0, 0, 0 };
        if (g_dongleCb) g_dongleCb(ev);
        return &valid;
    }
    case 0x25: ((BYTE*)m)[0x14] = 1; return &valid;
    case 0x26: ((BYTE*)m)[0x14] = 1; return region;
    case 0x27: ((BYTE*)m)[0x14] = 1; return game;
    case 0x28: ((BYTE*)m)[0x14] = 1; return version;
    case 0x29: ((BYTE*)m)[0x14] = 1; return &serial;
    }
    return NULL;
}

// Overwrites an export's first instruction (or retargets its jump thunk): a full replacement.
static bool replace_export(HMODULE m, const char* name, void* hook)
{
    BYTE* f = (BYTE*)GetProcAddress(m, name);
    if (!f) return false;
    DWORD old;
    if (!VirtualProtect(f, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    f[0] = 0xE9;
    *(DWORD*)(f + 1) = (DWORD)((BYTE*)hook - (f + 5));
    VirtualProtect(f, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 5);
    return true;
}

// The I/O board's firmware version (device 2): a real board's answer wins.
typedef void* (__cdecl* GvrSend)(int*);
static GvrSend o_gvrsend;

static void* __cdecl h_gvrsend(int* m)
{
    static int major = 1, minor = 4, delta[2];
    if (m && g_fakeBoard && m[0] == 2 && m[1] == 7 && (m[2] == 0 || m[2] == 1)) {      // Gvr.DeltaX, Gvr.DeltaY
        delta[m[2]] = menu_delta(m[2]);
        return &delta[m[2]];
    }
    void* r = o_gvrsend(m);
    if (m && m[0] == 2 && (m[1] == 0x2F || m[1] == 0x30) && g_fakeBoard) return m[1] == 0x2F ? (void*)&major : (void*)&minor;
    return r;
}

typedef __int64 (__fastcall* SdBig)(void*, void*, char*);
static __int64 __fastcall h_sd_bigint(void* self, void* edx, char* field)
{
    if (is_dongle(self)) return 1;
    static SdBig o = (SdBig)plusde("?GetBigInt@GvrSmartDevice@@QAE_JPAD@Z");
    return o(self, edx, field);
}

// "A card reader is fitted". No card is ever inserted, so play stays anonymous.
static bool __fastcall h_card_reader(void*, void*) { return true; }

static void hook_plus_user(HMODULE m, const char* who)
{
    static const char* const names[] = {
        "??0GvrSmartDevice@@QAE@PAVGvrDataEngine@@PADW4GVRSDType@GVRStorageDevice@@@Z",
        "?DongleInserted@GvrSmartDevice@@QAE_N_J@Z",
        "?ReadHeader@GvrSmartDevice@@QAE?AVGvrError@@XZ",
        "?GetBuffer@GvrSmartDevice@@QAEXPAD0H@Z",
        "?GetId@GvrSmartDevice@@QAE_JXZ",
        "??1GvrSmartDevice@@QAE@XZ",
        "?GetBigInt@GvrSmartDevice@@QAE_JPAD@Z",
        "?IsCardReaderPresent@GvrDataEngine@@QAE_NXZ",
    };
    static void* const hooks[] = { (void*)h_sd_ctor, (void*)h_sd_inserted, (void*)h_sd_read, (void*)h_sd_buf,
                                   (void*)h_sd_id, (void*)h_sd_dtor, (void*)h_sd_bigint, (void*)h_card_reader };
    shim_log("shell: patching database calls in %s", who);
    patch_delay_imports(m, "PLUSDE.dll", names, hooks, 8);
}

// The plug-ins wait 1 second per query for GVRCoinMonitor, a cabinet program that never runs here.
// In PGAPlugIn only its coin client (RVA 0x2D000-0x2E800) is affected.
typedef DWORD (WINAPI* WaitOne)(HANDLE, DWORD);
static WaitOne o_wait;
static HMODULE g_pgaPlugin;

static DWORD WINAPI h_hercules_wait(HANDLE h, DWORD ms) { return o_wait(h, ms == 1000 ? 0 : ms); }

static DWORD WINAPI h_plugin_wait(HANDLE h, DWORD ms)
{
    DWORD rva = (DWORD)((BYTE*)_ReturnAddress() - (BYTE*)g_pgaPlugin);
    return o_wait(h, (ms == 1000 && rva >= 0x2D000 && rva < 0x2E800) ? 0 : ms);
}

// "A device was connected or removed" goes to every plug-in of the menus. While they load, one entry can hold a small
// number (239) where the function should be, and the menus crashed on it. Such an entry is skipped.
static DWORD __cdecl listener(BYTE* entry)
{
    DWORD f = *(DWORD*)(entry + 12);
    if (f && f < 0x10000) { shim_log("shell: device message skipped, a plug-in entry holds 0x%08lx", f); return 0; }
    return f;
}
static __declspec(naked) void t_listener(void)
{
    __asm {
        push eax
        call listener
        add esp, 4
        test eax, eax
        ret
    }
}
static void guard_device_event(void)
{
    BYTE* at = (BYTE*)GetModuleHandleA(NULL) + 0x392D2;
    DWORD old;
    bool ok = !IsBadReadPtr(at, 7) && !memcmp(at, "\x8B\x40\x0C\x85\xC0\x74\x06", 7) && VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    if (ok) {
        at[0] = 0xE8; *(int*)(at + 1) = (int)((BYTE*)t_listener - (at + 5));
        VirtualProtect(at, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 5);
    }
    shim_log("shell: device message guard %s", ok ? "on" : "NOT available");
}

// The menus enlarge their pictures to the screen, but drew their texts at the arcade's 800x600 size.
typedef int (__cdecl* SetCharSize)(void* face, int w, int h, unsigned dpiX, unsigned dpiY);
static SetCharSize o_charSize;
static double g_textX = 1, g_textY = 1;
static int __cdecl h_charSize(void* face, int w, int h, unsigned dpiX, unsigned dpiY)
{
    return o_charSize(face, w, h, (unsigned)(dpiX * g_textX + 0.5), (unsigned)(dpiY * g_textY + 0.5));
}
static void scale_menu_text(void)
{
    char ini[MAX_PATH], mode[16], fit[16];
    _snprintf(ini, sizeof ini, "%s\\pga_settings.ini", g_root); ini[sizeof ini - 1] = 0;
    GetPrivateProfileStringA("Display", "Mode", "borderless", mode, sizeof mode, ini);
    GetPrivateProfileStringA("Display", "Stretch", "false", fit, sizeof fit, ini);
    if (!_stricmp(mode, "window")) return;
    g_textX = GetSystemMetrics(SM_CXSCREEN) / 800.0;
    g_textY = GetSystemMetrics(SM_CYSCREEN) / 600.0;
    if (_stricmp(fit, "true") && strcmp(fit, "1")) g_textX = g_textY = g_textX < g_textY ? g_textX : g_textY;
    BYTE* at = (BYTE*)GetModuleHandleA(NULL) + 0x14FF88;
    DWORD old;
    bool ok = !IsBadReadPtr(at, 17) && !memcmp(at, "\x6A\x60\x6A\x60\x50\x50\xFF\x76\x04\x89\x46\x40\xE8", 13) && VirtualProtect(at, 17, PAGE_EXECUTE_READWRITE, &old);
    if (ok) {
        o_charSize = (SetCharSize)(at + 17 + *(int*)(at + 13));
        *(int*)(at + 13) = (int)((BYTE*)h_charSize - (at + 17));
        VirtualProtect(at, 17, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 17);
    }
    shim_log("shell: text size x%.2f, x%.2f %s", g_textX, g_textY, ok ? "on" : "NOT available");
}

static void shell_modules(void)
{
    static bool exeDone, plugDone, plusDone, zeusDone, ioDone, dongleDone, herculesDone;
    if (!o_wait) o_wait = (WaitOne)GetProcAddress(GetModuleHandleA("kernel32.dll"), "WaitForSingleObject");
    if (!o_cprA) o_cprA = (CPrA)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateProcessA");
    void* dummy;
    if (!exeDone) {
        exeDone = true;
        guard_device_event();
        scale_menu_text();
        shim_log("shell: launch guard %s", patch_import(GetModuleHandleA(NULL), "KERNEL32.dll", "CreateProcessA", (void*)h_cprA, &dummy) ? "active" : "NOT active");
    }
    HMODULE m;
    if (!plugDone && (m = GetModuleHandleA("PGAPlugIn.dll")) != NULL) {
        plugDone = true;
        patch_import(m, "KERNEL32.dll", "CreateProcessA", (void*)h_cprA, &dummy);
        shim_log("shell: time zone guard %s", patch_import(m, "KERNEL32.dll", "SetTimeZoneInformation", (void*)h_settz, &dummy) ? "active" : "NOT active");
        hook_plus_user(m, "PGAPlugIn");
        g_pgaPlugin = m;
        shim_log("shell: coin wait (menus) %s", patch_import(m, "KERNEL32.dll", "WaitForSingleObject", (void*)h_plugin_wait, &dummy) ? "skipped" : "NOT patched");
    }
    if (!herculesDone && (m = GetModuleHandleA("HerculesPlugIn.dll")) != NULL) {
        herculesDone = true;
        shim_log("shell: coin wait (Hercules) %s", patch_import(m, "KERNEL32.dll", "WaitForSingleObject", (void*)h_hercules_wait, &dummy) ? "skipped" : "NOT patched");
    }
    if (!plusDone && (m = GetModuleHandleA("GvrPlusDEPlugin.dll")) != NULL) { plusDone = true; hook_plus_user(m, "GvrPlusDEPlugin"); }
    if (!ioDone && (m = GetModuleHandleA("GvrIOd.dll")) != NULL) { ioDone = true; hook_board(m); }
    if (!zeusDone && (m = GetModuleHandleA("ZeusIOPlugIn.dll")) != NULL) {
        zeusDone = true;
        shim_log("shell: I/O messages %s", patch_import(m, "GvrIOd.dll", "?GvrIOMessageSend@GvrIO@Zeus@Gvr@@YAPAXPAUsMessage@123@@Z", (void*)h_gvrsend, (void**)&o_gvrsend) ? "hooked" : "NOT hooked");
    }
    if (!dongleDone && (m = GetModuleHandleA("Dongled.dll")) != NULL) {
        dongleDone = true;
        bool a = replace_export(m, "Initialize", (void*)h_dongle_init), b = replace_export(m, "Finalize", (void*)h_dongle_fin),
             c = replace_export(m, "MessageCallback", (void*)h_dongle_msg);
        shim_log("shell: dongle plug-in replaced: %d %d %d", a, b, c);
    }
}

static void trace_modules(void);
static void scan_stack(const char* what, DWORD* sp);

// The game's exit code comes from ErrorCodeMonitor. Log who sets it, and why.
static void __fastcall h_set_error(int* self, void*, int code)
{
    *self = code;
    DWORD marker = 0;
    char w[48]; _snprintf(w, sizeof w, "game error code %d", code);
    scan_stack(w, &marker);
}

static void hook_set_error(HMODULE engine)
{
    BYTE* f = (BYTE*)GetProcAddress(engine, "?SetErrorCode@ErrorCodeMonitor@@QAEXW4ErrorCode@GvrErrorCodes@@@Z");
    if (!f) {
        // the decorated name differs by namespace: find it by its prefix
        BYTE* b = (BYTE*)engine;
        IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
        IMAGE_EXPORT_DIRECTORY* ed = (IMAGE_EXPORT_DIRECTORY*)(b + nt->OptionalHeader.DataDirectory[0].VirtualAddress);
        DWORD* names = (DWORD*)(b + ed->AddressOfNames);
        WORD* ords = (WORD*)(b + ed->AddressOfNameOrdinals);
        DWORD* funcs = (DWORD*)(b + ed->AddressOfFunctions);
        for (DWORD i = 0; i < ed->NumberOfNames; i++)
            if (!strncmp((char*)b + names[i], "?SetErrorCode@ErrorCodeMonitor@@", 31)) { f = b + funcs[ords[i]]; break; }
    }
    static const BYTE expect[9] = { 0x8B, 0x44, 0x24, 0x04, 0x89, 0x01, 0xC2, 0x04, 0x00 };
    if (!f || memcmp(f, expect, 9)) { shim_log("trace: SetErrorCode not hookable"); return; }
    DWORD old;
    VirtualProtect(f, 9, PAGE_EXECUTE_READWRITE, &old);
    f[0] = 0xE9;
    *(DWORD*)(f + 1) = (DWORD)((BYTE*)h_set_error - (f + 5));
    VirtualProtect(f, 9, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 9);
}

// ------------------------------------------------------------------ no PC restarts
// The arcade restarts Windows every 24 hours: the attract shows a countdown, then runs
// "shutdown.exe -r -t 0 -f". The launch guard refuses that program, these calls refuse as well, and
// the menus are told that it is never time to restart, so the countdown does not appear.
static void block_pc_restart(void)
{
    struct Fn { const char* dll; const char* name; BYTE stub[8]; int len; };
    static const Fn kFns[] = {
        { "user32.dll",   "ExitWindowsEx",               { 0x31,0xC0,0xC2,0x08,0x00 }, 5 },             // xor eax,eax; ret 8
        { "advapi32.dll", "InitiateSystemShutdownA",     { 0x31,0xC0,0xC2,0x14,0x00 }, 5 },             // ret 0x14
        { "advapi32.dll", "InitiateSystemShutdownW",     { 0x31,0xC0,0xC2,0x14,0x00 }, 5 },
        { "advapi32.dll", "InitiateSystemShutdownExA",   { 0x31,0xC0,0xC2,0x18,0x00 }, 5 },             // ret 0x18
        { "advapi32.dll", "InitiateSystemShutdownExW",   { 0x31,0xC0,0xC2,0x18,0x00 }, 5 },
        { "advapi32.dll", "InitiateShutdownA",           { 0xB8,0x05,0x00,0x00,0x00,0xC2,0x14,0x00 }, 8 }, // mov eax,5; ret 0x14
        { "advapi32.dll", "InitiateShutdownW",           { 0xB8,0x05,0x00,0x00,0x00,0xC2,0x14,0x00 }, 8 },
    };
    int n = 0;
    for (int i = 0; i < (int)(sizeof kFns / sizeof kFns[0]); ++i) {
        HMODULE m = GetModuleHandleA(kFns[i].dll);    // this DLL links both, so they are mapped (no LoadLibrary in DllMain)
        BYTE* f = m ? (BYTE*)GetProcAddress(m, kFns[i].name) : NULL;
        if (!f) continue;
        DWORD old = 0;
        if (!VirtualProtect(f, kFns[i].len, PAGE_EXECUTE_READWRITE, &old)) continue;
        memcpy(f, kFns[i].stub, kFns[i].len);
        VirtualProtect(f, kFns[i].len, old, &old);
        FlushInstructionCache(GetCurrentProcess(), f, kFns[i].len);
        ++n;
    }
    shim_log("restart guard: %d Windows restart/shutdown entry points refuse in this process", n);
}

static void no_daily_restart(void)
{
    static bool done = false;
    HMODULE m = done ? NULL : GetModuleHandleA("PGAPlugIn.dll");
    if (!m) return;
    done = true;
    BYTE* b = (BYTE*)m;
    DWORD size = ((IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew))->OptionalHeader.SizeOfImage;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    static const char want[] = "PGA_IS_WINDOWS_RESTART_TIME";
    // The plug-in's table of script calls: name, 0, 0, function.
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        for (DWORD o = 0; o + 16 <= s->Misc.VirtualSize; o += 4) {
            DWORD* e = (DWORD*)(b + s->VirtualAddress + o);
            if (e[0] < (DWORD)b || e[0] >= (DWORD)b + size - sizeof want || e[3] < (DWORD)b || e[3] >= (DWORD)b + size - 3) continue;
            if (memcmp((void*)e[0], want, sizeof want)) continue;
            BYTE* f = (BYTE*)e[3];
            if (f[0] != 0x55 || f[1] != 0x8B || f[2] != 0xEC) continue;
            DWORD old;
            VirtualProtect(f, 3, PAGE_EXECUTE_READWRITE, &old);
            f[0] = 0x31; f[1] = 0xC0; f[2] = 0xC3;       // return 0
            VirtualProtect(f, 3, old, &old);
            FlushInstructionCache(GetCurrentProcess(), f, 3);
            shim_log("restart guard: the menus' daily restart is off");
            return;
        }
    }
    shim_log("restart guard: daily restart check NOT found");
}

static void after_load(void)
{
    static LONG engineDone = 0, dxDone = 0;
    if (g_trace) trace_modules();
    if (g_windowed) guard_modules();
    if (g_isShell) { shell_modules(); no_daily_restart(); }
    if (!engineDone) {
        HMODULE e = GetModuleHandleA("Engine.dll");
        if (e && !InterlockedExchange(&engineDone, 1)) {
            static const char* const names[] = {
                "??0GvrSmartDevice@@QAE@PAVGvrDataEngine@@PADW4GVRSDType@GVRStorageDevice@@@Z",
                "?DongleInserted@GvrSmartDevice@@QAE_N_J@Z",
                "?ReadHeader@GvrSmartDevice@@QAE?AVGvrError@@XZ",
                "?GetBuffer@GvrSmartDevice@@QAEXPAD0H@Z",
                "?GetId@GvrSmartDevice@@QAE_JXZ",
                "??1GvrSmartDevice@@QAE@XZ",
            };
            static void* const hooks[] = { (void*)h_sd_ctor, (void*)h_sd_inserted, (void*)h_sd_read, (void*)h_sd_buf, (void*)h_sd_id, (void*)h_sd_dtor };
            patch_delay_imports(e, "PLUSDE.dll", names, hooks, 6);
            hook_board(e);
            hook_face(e);
            net_start(e);
            hook_tasks();
            if (g_trace && !patch_import(e, "DXWrap.dll",
                    "?GetTexture@TextureCacheC@@QAEPAVCachableTextureC@@ABV?$CStringT@DV?$StrTraitMFC_DLL@DV?$ChTraitsCRT@D@ATL@@@@@ATL@@PAH@Z",
                    (void*)h_gettex, (void**)&o_gettex))
                shim_log("trace: texture lookup not hooked");
        }
    }
    if (g_hd) {
        HMODULE e = GetModuleHandleA("Engine.dll"), dx = GetModuleHandleA("DXWrap.dll");
        if (e && dx) hd_install(e, dx);
    }
    if (!dxDone) {
        HMODULE dx = GetModuleHandleA("DXWrap.dll");
        if (dx && !InterlockedExchange(&dxDone, 1)) {
            bool ok = patch_import(dx, "d3d9.dll", "Direct3DCreate9", (void*)h_d3dcreate, (void**)&o_d3dcreate);
            shim_log("d3d9: window-mode hook %s (windowed=%d)", ok ? "installed" : "NOT installed", g_windowed);
            hook_dx_present(dx);
            if (g_windowed) {
                patch_import(dx, "USER32.dll", "ChangeDisplaySettingsA", (void*)h_cds, &o_cds);
                patch_import(dx, "USER32.dll", "ChangeDisplaySettingsExA", (void*)h_cdsex, &o_cdsex);
            }
        }
    }
}

typedef HANDLE (WINAPI* MutexA)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
static MutexA o_mutexA;
static HANDLE WINAPI h_mutexA(LPSECURITY_ATTRIBUTES a, BOOL own, LPCSTR n)
{
    char b[300], tag[16] = "";
    GetEnvironmentVariableA("PGA_NET_COPY", tag, sizeof tag);
    if (n) { _snprintf(b, sizeof b, "%s %s", n, tag); n = b; }
    return o_mutexA(a, own, n);
}

// ------------------------------------------------------------------ trace hooks
typedef void (WINAPI* ODSA)(LPCSTR);
typedef void (WINAPI* PQM)(int);
typedef void (WINAPI* EP)(UINT);
typedef int (WINAPI* MBA)(HWND, LPCSTR, LPCSTR, UINT);
typedef BOOL (WINAPI* DW)(HWND);
static ODSA o_ods; static PQM o_pqm; static EP o_ep; static MBA o_mba; static DW o_dw;

static void WINAPI h_ods(LPCSTR s)
{
    if (s) {
        char t[400]; lstrcpynA(t, s, sizeof t);
        size_t L = strlen(t);
        while (L && (t[L - 1] == '\n' || t[L - 1] == '\r')) t[--L] = 0;
        if (L) shim_log("debug: %s", t);
    }
    o_ods(s);
}
static void WINAPI h_pqm(int c) { char w[40]; _snprintf(w, sizeof w, "PostQuitMessage(%d)", c); trace_stack(w); o_pqm(c); }
static void WINAPI h_ep(UINT c) { char w[40]; _snprintf(w, sizeof w, "ExitProcess(%u)", c); trace_stack(w); o_ep(c); }
static int WINAPI h_mba(HWND h, LPCSTR t, LPCSTR c, UINT f) { shim_log("message box: [%s] %s", c ? c : "", t ? t : ""); return o_mba(h, t, c, f); }
static BOOL WINAPI h_dw(HWND h) { char n[64] = ""; GetClassNameA(h, n, sizeof n); char w[120]; _snprintf(w, sizeof w, "DestroyWindow(%s)", n); trace_stack(w); return o_dw(h); }

// These exports have no hot-patch prologue on Windows 11, so each game module's import table is
// patched instead. Modules that load later are picked up by after_load.
typedef BOOL (WINAPI* PeekA)(LPMSG, HWND, UINT, UINT, UINT);
typedef BOOL (WINAPI* GetMsgA)(LPMSG, HWND, UINT, UINT);
static PeekA o_peek;
static GetMsgA o_getmsg;
static BOOL WINAPI h_peek(LPMSG m, HWND h, UINT a, UINT b, UINT f) { InterlockedIncrement(&g_peeks); return o_peek(m, h, a, b, f); }
static BOOL WINAPI h_getmsg(LPMSG m, HWND h, UINT a, UINT b) { InterlockedIncrement(&g_peeks); return o_getmsg(m, h, a, b); }

static void trace_module(HMODULE m)
{
    void* dummy;
    if (!o_peek) { HMODULE u = GetModuleHandleA("user32.dll"); o_peek = (PeekA)GetProcAddress(u, "PeekMessageA"); o_getmsg = (GetMsgA)GetProcAddress(u, "GetMessageA"); }
    patch_import(m, "USER32.dll", "PeekMessageA", (void*)h_peek, &dummy);
    patch_import(m, "USER32.dll", "GetMessageA", (void*)h_getmsg, &dummy);
    if (o_ods) patch_import(m, "KERNEL32.dll", "OutputDebugStringA", (void*)h_ods, &dummy);
    if (o_ep)  patch_import(m, "KERNEL32.dll", "ExitProcess", (void*)h_ep, &dummy);
    if (o_pqm) patch_import(m, "USER32.dll", "PostQuitMessage", (void*)h_pqm, &dummy);
    if (o_mba) patch_import(m, "USER32.dll", "MessageBoxA", (void*)h_mba, &dummy);
    if (o_dw)  patch_import(m, "USER32.dll", "DestroyWindow", (void*)h_dw, &dummy);
}

static void trace_modules(void)
{
    static const char* const names[] = { NULL, "Engine.dll", "DXWrap.dll", "Utils.dll", "Animator.dll", "Image.dll",
                                         "CourseData.dll", "Language.dll", "MSVCR71.dll", "MFC71.dll" };
    static HMODULE seen[10];
    for (int i = 0; i < 10; i++) {
        if (seen[i]) continue;
        HMODULE m = names[i] ? GetModuleHandleA(names[i]) : GetModuleHandleA(NULL);
        if (m) { seen[i] = m; trace_module(m); }
    }
}

// Return addresses on the stack that lie in a game module (works without frame pointers).
static void scan_stack(const char* what, DWORD* sp)
{
    char line[1000];
    size_t o = (size_t)_snprintf(line, sizeof line, "%s stack:", what);
    int found = 0;
    __try {
        for (int i = 0; i < 1400 && found < 16 && o + 60 < sizeof line; i++) {
            DWORD v = sp[i];
            if (v < 0x10000) continue;
            HMODULE m = NULL;
            if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)v, &m) || !m) continue;
            char p[MAX_PATH] = "";
            GetModuleFileNameA(m, p, MAX_PATH);
            for (char* c = p; *c; c++) *c = (char)tolower((BYTE)*c);
            if (!strstr(p, "\\pga_tour_golf_2006\\") && !strstr(p, "pgashim.dll")) continue;
            char c[120]; caller_name((void*)v, c, sizeof c);
            o += (size_t)_snprintf(line + o, sizeof line - o, " %s", c);
            found++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    shim_log("%s", line);
}

// ------------------------------------------------------------------ the end of a round
// The game runs its screens as a list of tasks (0x420150). At the end of a round, and after "Quit game? Yes",
// a task deletes itself while it runs. The original then asks it whether it is finished and crashes.
typedef int (__fastcall* Task0)(void* self, void*);
typedef int (__fastcall* Task1)(void* self, void*, void* arg);
static bool task_alive(void* o, void* table)
{
    __try { return *(void**)o == table; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// A living task starts with a table in the game's own read-only data; freed memory does not.
static void** task_table(BYTE* node, void** o)
{
    __try {
        *o = *(void**)(node + 8);
        DWORD t = *(DWORD*)*o, f = *(DWORD*)(t + 0x48);
        return t > 0x481000 && t < 0x4B0000 && f > 0x401000 && f < 0x481000 ? (void**)t : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
}
static const char* task_name(void* table)
{
    __try { return (const char*)(*(BYTE**)(*(BYTE**)((BYTE*)table - 4) + 12) + 8); } __except (EXCEPTION_EXECUTE_HANDLER) { return "?"; }
}
static int __fastcall h_runTasks(BYTE* self, void*)
{
    void* own = *(void**)self;
    const char* before = "-";
    for (BYTE* node = *(BYTE**)(self + 0x41); node; ) {
        void* o = NULL, ** t = task_table(node, &o);
        if (!t) {
            shim_log("round: a task in the list was gone (parent %.60s, the one before %.60s)", task_name(own), before);
            return 0;
        }
        before = task_name(t);
        node = *(BYTE**)(node + 4);
        ((Task0)t[0x48 / 4])(o, NULL);
        bool here = task_alive(o, t), parent = task_alive(self, own);
        if (!here || !parent) {
            shim_log("round: a task ended itself while running (%.60s, parent %.60s %s)", task_name(t), task_name(own), parent ? "still there" : "gone too");
            return 0;
        }
        if (((Task0)t[0x18 / 4])(o, NULL) == 0) {
            void** mine = (void**)own;
            int r = ((Task1)mine[0x98 / 4])(self, NULL, o);
            ((Task1)mine[0x58 / 4])(self, NULL, (void*)r);
        }
    }
    return *(int*)(self + 0x31) != -1 && ((Task0)((void**)own)[0x50 / 4])(self, NULL) != -1;
}
static void hook_tasks(void)
{
    BYTE* at = (BYTE*)0x420150;
    DWORD old;
    bool ok = !memcmp(at, "\x53\x55\x56\x8B\xD9\x57\x8B\x7B\x41", 9) && VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    if (ok) {
        at[0] = 0xE9; *(int*)(at + 1) = (int)((BYTE*)h_runTasks - (at + 5));
        VirtualProtect(at, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 5);
    }
    shim_log("round: safe ending %s", ok ? "on" : "NOT available");
}

static LONG WINAPI fault_logger(EXCEPTION_POINTERS* x)
{
    static volatile LONG count = 0;
    DWORD code = x->ExceptionRecord->ExceptionCode;
    if (code == 0xE06D7363 || code == 0xE0434F4D || code == 0x40010006 || code == 0x4001000A || code == 0x406D1388) return EXCEPTION_CONTINUE_SEARCH;
    // Always on for real crashes. The harmless system messages are recorded only with Trace.
    if (!g_trace && code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&count) > 40) return EXCEPTION_CONTINUE_SEARCH;
    char c[120]; caller_name(x->ExceptionRecord->ExceptionAddress, c, sizeof c);
    shim_log("fault 0x%08lx at %s (%s 0x%08lx)", code, c,
             x->ExceptionRecord->NumberParameters > 1 ? (x->ExceptionRecord->ExceptionInformation[0] ? "write" : "read") : "-",
             x->ExceptionRecord->NumberParameters > 1 ? (DWORD)x->ExceptionRecord->ExceptionInformation[1] : 0);
    scan_stack("fault", (DWORD*)x->ContextRecord->Esp);
    return EXCEPTION_CONTINUE_SEARCH;
}

// NtTerminateProcess starts with `mov eax, imm32`: five bytes that move into a small trampoline.
typedef LONG (NTAPI* NtTerm)(HANDLE, LONG);
static NtTerm o_term;

static LONG NTAPI h_term(HANDLE h, LONG code)
{
    if (h == (HANDLE)-1 || h == NULL) {
        DWORD marker = 0;
        char w[48]; _snprintf(w, sizeof w, "process exit code %ld", code);
        scan_stack(w, &marker);
    }
    return o_term(h, code);
}

static void hook_terminate(void)
{
    BYTE* f = (BYTE*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtTerminateProcess");
    if (!f || f[0] != 0xB8) { shim_log("trace: NtTerminateProcess not hookable"); return; }
    BYTE* t = (BYTE*)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return;
    memcpy(t, f, 5);
    t[5] = 0xE9;
    *(DWORD*)(t + 6) = (DWORD)((f + 5) - (t + 10));
    o_term = (NtTerm)t;
    DWORD old;
    VirtualProtect(f, 5, PAGE_EXECUTE_READWRITE, &old);
    f[0] = 0xE9;
    *(DWORD*)(f + 1) = (DWORD)((BYTE*)h_term - (f + 5));
    VirtualProtect(f, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 5);
}

static void install_trace(void)
{
    hook_terminate();
    block_pc_restart();
    HMODULE k = GetModuleHandleA("kernel32.dll"), u = GetModuleHandleA("user32.dll");
    o_ods = (ODSA)GetProcAddress(k, "OutputDebugStringA");
    o_ep  = (EP)GetProcAddress(k, "ExitProcess");
    o_pqm = (PQM)GetProcAddress(u, "PostQuitMessage");
    o_mba = (MBA)GetProcAddress(u, "MessageBoxA");
    o_dw  = (DW)GetProcAddress(u, "DestroyWindow");
    trace_modules();
    shim_log("trace: import hooks active");
}

// ------------------------------------------------------------------ US formats
// The arcade ran US Windows. The game writes dates and prices to its database in the PC's own
// format and reads them back as US text, so a day/month or decimal-comma Windows breaks them.
// Only this process sees US formats. The Windows setting stays as it is.
static int WINAPI us_GetLocaleInfoW(LCID lcid, LCTYPE type, LPWSTR buf, int cch)
{
    WCHAR name[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    if (lcid == LOCALE_USER_DEFAULT || lcid == LOCALE_SYSTEM_DEFAULT || lcid == 0x0409 || lcid == 0)
        type |= LOCALE_NOUSEROVERRIDE;
    else if (!LCIDToLocaleName(lcid, name, LOCALE_NAME_MAX_LENGTH, 0))
        lstrcpyW(name, L"en-US");
    return GetLocaleInfoEx(name, type, buf, cch);
}

static int WINAPI us_GetLocaleInfoA(LCID lcid, LCTYPE type, LPSTR buf, int cch)
{
    WCHAR w[256];
    int n = us_GetLocaleInfoW(lcid, type, w, 256);
    if (n <= 0) return n;
    if (type & LOCALE_RETURN_NUMBER) {                 // a DWORD, not text
        if (cch == 0) return sizeof(DWORD);
        if (cch < (int)sizeof(DWORD)) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
        memcpy(buf, w, sizeof(DWORD));
        return sizeof(DWORD);
    }
    return WideCharToMultiByte(CP_ACP, 0, w, n, cch ? buf : NULL, cch, NULL, NULL);
}

static void patch_us_locale(void)
{
    LCID before = GetUserDefaultLCID();
    static const char* const kFns[] = { "GetUserDefaultLCID", "GetThreadLocale", "GetSystemDefaultLCID",
                                        "GetUserDefaultLangID", "GetSystemDefaultLangID" };
    static const BYTE kStub[6] = { 0xB8, 0x09, 0x04, 0x00, 0x00, 0xC3 };   // mov eax, 0x409 ; ret
    HMODULE mods[2] = { GetModuleHandleA("kernel32.dll"), GetModuleHandleA("kernelbase.dll") };
    BYTE* done[16]; int nd = 0, patched = 0;
    for (int m = 0; m < 2; ++m) {
        if (!mods[m]) continue;
        for (int i = 0; i < 5; ++i) {
            BYTE* f = (BYTE*)GetProcAddress(mods[m], kFns[i]);
            bool seen = false;
            for (int j = 0; j < nd; ++j) if (done[j] == f) seen = true;
            if (!f || seen) continue;
            DWORD old = 0;
            if (!VirtualProtect(f, sizeof kStub, PAGE_EXECUTE_READWRITE, &old)) continue;
            memcpy(f, kStub, sizeof kStub);
            VirtualProtect(f, sizeof kStub, old, &old);
            FlushInstructionCache(GetCurrentProcess(), f, sizeof kStub);
            done[nd++] = f; ++patched;
        }
    }
    // The LCID alone is not enough (tested): the CLR then reads the culture's formats through
    // GetLocaleInfo for the current user, i.e. the user's own overrides (d/MM/yyyy). So
    // GetLocaleInfoW/A are answered by GetLocaleInfoEx: the user / system / en-US locale as
    // plain en-US without user overrides, any other locale by its own name.
    int formats = 0;
    for (int m = 0; m < 2; ++m) {
        if (!mods[m]) continue;
        const char* names[2] = { "GetLocaleInfoW", "GetLocaleInfoA" };
        void* hooks[2] = { (void*)us_GetLocaleInfoW, (void*)us_GetLocaleInfoA };
        for (int i = 0; i < 2; ++i) {
            BYTE* f = (BYTE*)GetProcAddress(mods[m], names[i]);
            bool seen = false;
            for (int j = 0; j < nd; ++j) if (done[j] == f) seen = true;
            if (!f || seen || nd >= 16) continue;
            BYTE jmp[5] = { 0xE9 };
            *(DWORD*)(jmp + 1) = (DWORD)(ULONG_PTR)hooks[i] - ((DWORD)(ULONG_PTR)f + 5);
            DWORD old = 0;
            if (!VirtualProtect(f, sizeof jmp, PAGE_EXECUTE_READWRITE, &old)) continue;
            memcpy(f, jmp, sizeof jmp);
            VirtualProtect(f, sizeof jmp, old, &old);
            FlushInstructionCache(GetCurrentProcess(), f, sizeof jmp);
            done[nd++] = f; ++formats;
        }
    }
    shim_log("locale: game runs as en-US (Windows user locale 0x%04lX; %d id + %d format entry points)",
         (unsigned long)before, patched, formats);
}

// ------------------------------------------------------------------ start
static void find_docs_folder(void)
{
    typedef HRESULT (WINAPI* SHGFP)(HWND, int, HANDLE, DWORD, LPWSTR);
    HMODULE s = LoadLibraryA("shell32.dll");
    SHGFP get = s ? (SHGFP)GetProcAddress(s, "SHGetFolderPathW") : NULL;
    WCHAR d[MAX_PATH];
    if (!get || get(NULL, 5 /*CSIDL_PERSONAL*/, NULL, 0, d) < 0) { shim_log("paths: Documents folder not found"); return; }
    _snwprintf(g_docs, MAX_PATH, L"%s\\PGA TOUR 2006", d);
    g_docs[MAX_PATH - 1] = 0;
    for (WCHAR* c = g_docs; *c; c++) *c = *c == L'/' ? L'\\' : towlower(*c);
    // PlayerData is not created here: the game fills it with its default players only when the
    // folder does not exist yet.
    g_docsLen = wcslen(g_docs);
}

static void install(void)
{
    static const char* const roots[] = { "GlobalVR", "Gvr", "GVRShell", "HKCU\\Software\\GlobalVR", "HKCU\\Software\\Anark" };
    static PrivRegConfig cfg = { "pga_registry.ini", roots, 5, kPgaDefaults,
                                 (int)(sizeof kPgaDefaults / sizeof kPgaDefaults[0]), false, true };
    patch_us_locale();                                        // before .NET starts
    privreg_hide_user_key("Control Panel\\International");
    privreg_attach(g_root, &cfg, shim_log);
    // The arcade engine does not read window messages while it loads or draws a long frame.
    // Without this, Windows swaps the window for a frozen "Not responding" copy on the first click.
    DisableProcessWindowsGhosting();

    HMODULE k = GetModuleHandleA("kernelbase.dll");
    struct { const char* n; void* h; void** o; } H[] = {
        { "CreateFileA", (void*)h_cfa, (void**)&o_cfa }, { "CreateFileW", (void*)h_cfw, (void**)&o_cfw },
        { "GetFileAttributesA", (void*)h_gfaa, (void**)&o_gfaa }, { "GetFileAttributesW", (void*)h_gfaw, (void**)&o_gfaw },
        { "GetFileAttributesExA", (void*)h_gfea, (void**)&o_gfea }, { "GetFileAttributesExW", (void*)h_gfew, (void**)&o_gfew },
        { "FindFirstFileA", (void*)h_ffa, (void**)&o_ffa }, { "FindFirstFileW", (void*)h_ffw, (void**)&o_ffw },
        { "FindFirstFileExW", (void*)h_ffew, (void**)&o_ffew },
        { "CreateDirectoryA", (void*)h_cda, (void**)&o_cda }, { "CreateDirectoryW", (void*)h_cdw, (void**)&o_cdw },
        { "DeleteFileA", (void*)h_dfa, (void**)&o_dfa }, { "DeleteFileW", (void*)h_dfw, (void**)&o_dfw },
        { "LoadLibraryExA", (void*)h_lla, (void**)&o_lla }, { "LoadLibraryExW", (void*)h_llw, (void**)&o_llw },
    };
    int n = 0, total = (int)(sizeof H / sizeof H[0]);
    for (int i = 0; i < total; i++) if (hotpatch(k, H[i].n, H[i].h, H[i].o)) n++;
    if (GetEnvironmentVariableA("PGA_NET_COPY", NULL, 0) && !hotpatch(k, "CreateMutexA", (void*)h_mutexA, (void**)&o_mutexA)) hotpatch(GetModuleHandleA("kernelbase.dll"), "CreateMutexA", (void*)h_mutexA, (void**)&o_mutexA);
    shim_log("paths: %d of %d file hooks active", n, total);
    struct { const char* n; void* h; void** o; } C[] = {
        { "CopyFileA", (void*)h_cpa, (void**)&o_cpa }, { "CopyFileW", (void*)h_cpw, (void**)&o_cpw },
        { "CopyFileExW", (void*)h_cpew, (void**)&o_cpew },
        { "MoveFileA", (void*)h_mfa, (void**)&o_mfa }, { "MoveFileW", (void*)h_mfw, (void**)&o_mfw },
        { "MoveFileExA", (void*)h_mfea, (void**)&o_mfea }, { "MoveFileExW", (void*)h_mfew, (void**)&o_mfew },
        { "RemoveDirectoryA", (void*)h_rda, (void**)&o_rda }, { "RemoveDirectoryW", (void*)h_rdw, (void**)&o_rdw },
        { "SetFileAttributesA", (void*)h_sfaa, (void**)&o_sfaa }, { "SetFileAttributesW", (void*)h_sfaw, (void**)&o_sfaw },
    };
    int cn = 0, ctotal = (int)(sizeof C / sizeof C[0]);
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    for (int i = 0; i < ctotal; i++) {
        HMODULE where = GetProcAddress(k, C[i].n) ? k : k32;      // some live only in kernel32
        if (hotpatch(where, C[i].n, C[i].h, C[i].o)) cn++;
    }
    shim_log("paths: %d of %d copy/move hooks active", cn, ctotal);
    find_docs_folder();
    if (g_logPath[0]) AddVectoredExceptionHandler(1, fault_logger);
    if (g_trace) install_trace();
    after_load();
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD why, LPVOID)
{
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    InitializeCriticalSection(&g_logLock);
    GetModuleFileNameA(self, g_root, MAX_PATH);
    if (char* s = strrchr(g_root, '\\')) *s = 0;
    MultiByteToWideChar(CP_ACP, 0, g_root, -1, g_rootW, MAX_PATH);
    char ini[MAX_PATH], v[16];
    _snprintf(ini, sizeof ini, "%s\\pga_settings.ini", g_root);
    GetPrivateProfileStringA("Debug", "Log", "true", v, sizeof v, ini);
    if (!_stricmp(v, "true") || !strcmp(v, "1")) {
        char dir[MAX_PATH];
        _snprintf(dir, sizeof dir, "%s\\LOG", g_root);
        CreateDirectoryA(dir, NULL);
        _snprintf(g_logPath, sizeof g_logPath, "%s\\pgashim.log", dir);
    }
    GetPrivateProfileStringA("Debug", "Trace", "false", v, sizeof v, ini);
    g_trace = !_stricmp(v, "true") || !strcmp(v, "1");
    input_load(ini);
    GetPrivateProfileStringA("Display", "Mode", "borderless", v, sizeof v, ini);
    g_windowed = _stricmp(v, "fullscreen") != 0;
    g_borderless = g_windowed && _stricmp(v, "window") != 0;
    if (!g_isShell) load_resolution(ini);
    GetPrivateProfileStringA("Display", "Stretch", "false", v, sizeof v, ini);
    g_stretch = !_stricmp(v, "true") || !strcmp(v, "1");
    char exe[MAX_PATH] = "";
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    const char* exeName = strrchr(exe, '\\');
    g_isShell = exeName && !_stricmp(exeName + 1, "AMPlayer.exe");
    shim_log("==== PgaShim build %s %s in %s", __DATE__, __TIME__, exe);
    if (g_isShell) menus_on_one_core(ini);
    install();
    return TRUE;
}
