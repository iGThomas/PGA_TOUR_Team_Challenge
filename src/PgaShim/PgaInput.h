// Mouse and keyboard for the arcade panel: trackball, Start, Shot Type, Fly Over, Rotate Golfer.
// Included by PgaShim.cpp. The virtual board (g_board) carries the result to the game.
//
// Keys and clicks come from the game window's own message queue, so other programs never press
// a golf button. The keys used here are removed from the queue: the game's leftover PC controls
// would otherwise act on them a second time.
#pragma once

enum { B_SHOT = 0x01, B_LEFT = 0x02, B_FLY = 0x04, B_START = 0x08, B_RIGHT = 0x10, B_OPER = 0x20,
       V_CLUBUP = 0x100, V_CLUBDOWN = 0x200, V_QUIT = 0x201 };
enum { K_WHEELUP = 0x100, K_WHEELDOWN = 0x101, K_COUNT = 0x102 };

static int  g_mouseScale = 4, g_menuStep = 100;
static bool g_invertY = false, g_testInput = false;
static bool g_trackball = false;                   // [Controls] Mode = trackball: the ball always counts, no button to hold
static double g_ballScale = 4;
static int  g_clubStep = 60;
static int  g_keyAction[K_COUNT];                  // key -> B_ / V_ value

struct Held { volatile bool down; volatile DWORD since, until; };
static Held g_held[6];                             // one per board button bit
static volatile LONG g_clubQueue = 0;              // clubs still to change, + = up
static volatile bool g_swing = false;              // left button held in the round
static volatile DWORD g_unfocused = 0;

// ---- menus: one key press = one trackball step
static CRITICAL_SECTION g_stepLock;
static int   g_stepQueue[4], g_stepCount = 0;      // VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN
static DWORD g_stepStart = 0;
static int   g_stepReads = 0;

static bool ini_bool(const char* sec, const char* key, bool def, const char* ini)
{
    char v[16];
    GetPrivateProfileStringA(sec, key, def ? "true" : "false", v, sizeof v, ini);
    return !_stricmp(v, "true") || !strcmp(v, "1");
}

static int key_code(const char* n)
{
    static const struct { const char* n; int k; } T[] = {
        { "enter", VK_RETURN }, { "backspace", VK_BACK }, { "space", VK_SPACE }, { "tab", VK_TAB }, { "esc", VK_ESCAPE },
        { "left", VK_LEFT }, { "right", VK_RIGHT }, { "up", VK_UP }, { "down", VK_DOWN },
        { "rightclick", VK_RBUTTON }, { "middleclick", VK_MBUTTON }, { "wheelup", K_WHEELUP }, { "wheeldown", K_WHEELDOWN },
        { "leftclick", VK_LBUTTON }, { "button4", VK_XBUTTON1 }, { "button5", VK_XBUTTON2 },
        { "ctrl", VK_CONTROL }, { "shift", VK_SHIFT }, { "alt", VK_MENU } };
    for (int i = 0; i < (int)(sizeof T / sizeof T[0]); i++) if (!_stricmp(n, T[i].n)) return T[i].k;
    if (n[0] && !n[1] && isalnum((BYTE)n[0])) return toupper((BYTE)n[0]);
    if ((n[0] == 'f' || n[0] == 'F') && atoi(n + 1) >= 1 && atoi(n + 1) <= 12) return VK_F1 + atoi(n + 1) - 1;
    return 0;
}

static void load_scales(const char* ini)
{
    char v[24];
    g_mouseScale = GetPrivateProfileIntA("Controls", "MouseScale", 4, ini);
    GetPrivateProfileStringA("Controls", "TrackballScale", "4", v, sizeof v, ini);
    double d = atof(v);
    g_ballScale = d >= 0.05 && d <= 100 ? d : 4;
    g_clubStep = max(5, (int)GetPrivateProfileIntA("Controls", "TrackballClubStep", 60, ini));
}

static void input_load(const char* ini)
{
    InitializeCriticalSection(&g_stepLock);
    static const struct { const char* name; const char* def; int action; } T[] = {
        { "Start", "enter", B_START }, { "ShotType", "t, rightclick", B_SHOT }, { "FlyOver", "f, backspace", B_FLY },
        { "AimLeft", "left", B_LEFT }, { "AimRight", "right", B_RIGHT },
        { "ClubUp", "up, wheelup", V_CLUBUP }, { "ClubDown", "down, wheeldown", V_CLUBDOWN }, { "Operator", "o", B_OPER }, { "Quit", "", V_QUIT } };
    for (int i = 0; i < (int)(sizeof T / sizeof T[0]); i++) {
        char v[200];
        GetPrivateProfileStringA("Controls", T[i].name, T[i].def, v, sizeof v, ini);
        for (char* p = strtok(v, ", \t"); p; p = strtok(NULL, ", \t")) {
            int k = key_code(p);
            if (k) g_keyAction[k] = T[i].action; else shim_log("controls: unknown key '%s' for %s", p, T[i].name);
        }
    }
    char mode[16];
    GetPrivateProfileStringA("Controls", "Mode", "mouse", mode, sizeof mode, ini);
    g_trackball = !_stricmp(mode, "trackball");
    if (!g_trackball && _stricmp(mode, "mouse")) shim_log("controls: unknown Mode '%s', using mouse", mode);
    if (!g_trackball) g_keyAction[VK_LBUTTON] = 0;                    // the left button is the swing
    else if (!g_keyAction[VK_LBUTTON]) g_keyAction[VK_LBUTTON] = B_START;
    load_scales(ini);
    g_menuStep = max(5, (int)GetPrivateProfileIntA("Controls", "MenuMouseStep", 100, ini));
    g_invertY = ini_bool("Controls", "InvertY", false, ini);
    g_testInput = ini_bool("Debug", "TestInput", false, ini);
}

static bool game_has_focus(void)
{
    DWORD pid = 0;
    HWND w = GetForegroundWindow();
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

static void press(int action, bool down)
{
    if (action == V_CLUBUP || action == V_CLUBDOWN) {
        if (down && g_clubQueue > -3 && g_clubQueue < 3) InterlockedExchangeAdd(&g_clubQueue, action == V_CLUBUP ? 1 : -1);
        return;
    }
    for (int b = 0; b < 6; b++) {
        if (action != (1 << b)) continue;
        DWORD now = GetTickCount();
        // A quick tap still lasts 120 ms: the menus need several board readings to accept a press.
        if (down && !g_held[b].down) { g_held[b].since = now; g_held[b].until = now + 120; if (g_trace) shim_log("controls: button 0x%02x", action); }
        g_held[b].down = down;
    }
}

// [Controls] Quit: closes the round and the menus of this install, the same way as their X button.
static BOOL CALLBACK close_ours(HWND w, LPARAM)
{
    DWORD pid = 0; char path[MAX_PATH] = ""; DWORD n = sizeof path;
    if (!IsWindowVisible(w) || !GetWindowThreadProcessId(w, &pid) || (!g_isShell && pid == GetCurrentProcessId())) return TRUE;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return TRUE;
    bool ours = QueryFullProcessImageNameA(p, 0, path, &n) && !_strnicmp(path, g_root, strlen(g_root)) && path[strlen(g_root)] == '\\';
    CloseHandle(p);
    const char* exe = strrchr(path, '\\');
    if (ours && exe && (!_stricmp(exe + 1, "AMPlayer.exe") || !_stricmp(exe + 1, "PGA_TOUR_GOLF_2006.exe"))) PostMessageA(w, WM_CLOSE, 0, 0);
    return TRUE;
}

static DWORD WINAPI quit_all(void*)
{
    EnumWindows(close_ours, 0);
    if (!g_isShell) TerminateProcess(GetCurrentProcess(), 0);    // the round's own way out ends in an access error, and nothing is left to save
    Sleep(8000);
    shim_log("quit: still running after 8 seconds, ending the program");
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

static void menu_step(int vk)
{
    EnterCriticalSection(&g_stepLock);
    if (g_stepCount < 3) {
        if (!g_stepCount) { g_stepStart = GetTickCount(); g_stepReads = 0; }
        g_stepQueue[g_stepCount++] = vk;
        if (g_trace) shim_log("controls: menu step 0x%02x", vk);
    }
    LeaveCriticalSection(&g_stepLock);
}

// What the menu scripts get for Gvr.DeltaX / DeltaY. They count one step when both values are
// non-zero, changed since the last frame and longer than 25. A held value therefore counts once.
static int menu_delta(int axis)
{
    int r = 0;
    EnterCriticalSection(&g_stepLock);
    if (g_stepCount) {
        DWORD t = GetTickCount() - g_stepStart;
        if (t < 80 || g_stepReads < 2) {
            g_stepReads++;
            int vk = g_stepQueue[0];
            int main = (vk == VK_RIGHT || vk == VK_DOWN) ? -40 : 40;
            r = (axis == 0) == (vk == VK_LEFT || vk == VK_RIGHT) ? main : -1;
        } else if (t > 150) {
            memmove(g_stepQueue, g_stepQueue + 1, sizeof(int) * --g_stepCount);
            g_stepStart = GetTickCount();
            g_stepReads = 0;
        }
    }
    LeaveCriticalSection(&g_stepLock);
    return r;
}

// Adds up a movement and returns the arrow key it stands for, or 0.
static int roll_step(int dx, int dy)
{
    static int x, y; static DWORD lastStep = 0, lastMove = 0;
    DWORD now = GetTickCount();
    // At most four steps a second, and a pause starts a new gesture: a quick flick is one step.
    if (now - lastMove > 200) x = y = 0;
    lastMove = now;
    if (now - lastStep < 250) { x = y = 0; return 0; }
    x += dx; y += dy;
    if (abs(x) < g_menuStep && abs(y) < g_menuStep) return 0;
    int vk = abs(x) > abs(y) ? (x > 0 ? VK_RIGHT : VK_LEFT) : (y > 0 ? VK_DOWN : VK_UP);
    x = y = 0; lastStep = now;
    return vk;
}

static void menu_mouse(POINT p)
{
    static POINT last; static bool have = false;
    int dx = p.x - last.x, dy = p.y - last.y;
    last = p;
    if (!have || abs(dx) > 300 || abs(dy) > 300) { have = true; return; }   // pointer came back in
    int vk = roll_step(dx, dy);
    if (vk) menu_step(vk);
}

// The round's pause menu: Engine.dll exports the flag that says it is open.
// Several parts of the game read the ball, so a short roll can miss the menu. The step is given to the
// menu as the event that a roll would make: 4 = down, 0x20 = up (GvrTrackballConverter::GetEvent).
static volatile LONG g_pauseSeq = 0;
static volatile BYTE g_pauseEvent = 0;
static volatile DWORD g_pauseTime = 0;

static bool pause_menu(void)
{
    static BYTE* flag = NULL;
    if (g_isShell) return false;
    if (!flag) {
        HMODULE e = GetModuleHandleA("Engine.dll");
        if (e) flag = (BYTE*)GetProcAddress(e, "?m_pauseMenuUp@CAnimationCommand@@0_NA");
    }
    return flag && *flag;
}

// The round's "Enter your name" screen, marked by its own key call (PgaNet.h).
static volatile DWORD g_nameTime = 0;
static bool choose_screen(void) { return pause_menu() || (g_nameTime && GetTickCount() - g_nameTime < 300); }

typedef BYTE (__fastcall* BallEvent)(void*, void*);
static BallEvent o_ballevent;

// Each reader gets a step once, and only within a quarter of a second.
static BYTE __fastcall h_ballevent(void* self, void* edx)
{
    static void* who[16]; static LONG seen[16];
    BYTE e = o_ballevent(self, edx);
    if (!g_pauseEvent || GetTickCount() - g_pauseTime > 250 || !choose_screen()) return e;
    for (int i = 0; i < 16; i++) {
        if (who[i] && who[i] != self) continue;
        if (who[i] == self && seen[i] == g_pauseSeq) return e;
        who[i] = self; seen[i] = g_pauseSeq;
        return g_pauseEvent;
    }
    return e;
}

static bool on_key(int k, bool down, bool repeat)
{
    if (choose_screen()) {
        int dir = k == VK_DOWN || k == K_WHEELDOWN ? 1 : k == VK_UP || k == K_WHEELUP ? -1 : 0;
        if (dir) {
            if (down) {
                g_pauseEvent = dir > 0 ? 4 : 0x20; g_pauseTime = GetTickCount(); InterlockedIncrement(&g_pauseSeq);
                if (g_trace) shim_log("controls: choose %s", dir > 0 ? "down" : "up");
            }
            return true;
        }
    }
    if (g_isShell) {
        int arrow = k == K_WHEELUP ? VK_UP : k == K_WHEELDOWN ? VK_DOWN : (k >= VK_LEFT && k <= VK_DOWN) ? k : 0;
        if (arrow) { if (down) menu_step(arrow); return true; }
    }
    int a = k > 0 && k < K_COUNT ? g_keyAction[k] : 0;
    if (!a && g_isShell && k == VK_ESCAPE) a = B_FLY;       // back
    // The menus run in a media player with its own shortcuts: Esc leaves full screen, F2 to F11 and
    // Ctrl+O / P / R open its own functions. None of them may reach it. Alt+F4 is not affected.
    if (!a) return g_isShell && (k == VK_ESCAPE || (k >= VK_F1 && k <= VK_F12) || (isalpha(k) && GetKeyState(VK_CONTROL) < 0));
    if (a == V_QUIT) {
        static LONG once = 0;
        if (down && !repeat && !InterlockedExchange(&once, 1)) { shim_log("quit: the Quit key was pressed"); CloseHandle(CreateThread(NULL, 0, quit_all, NULL, 0, NULL)); }
        return true;
    }
    if (!(down && repeat && a < 0x100)) press(a, down);
    return true;
}

// Only a release whose press was taken here is hidden. Windows needs the other ones to finish a
// click on the title bar buttons.
static bool g_leftTaken = false, g_rightTaken = false, g_clickStart = false;

static LRESULT CALLBACK input_hook(int code, WPARAM remove, LPARAM lp)
{
    MSG* m = (MSG*)lp;
    if (code == HC_ACTION && remove == PM_REMOVE && g_fakeBoard) {
        bool eat = false, fresh = !g_testInput && GetTickCount() - g_unfocused < 300;   // the click that activates the window
        switch (m->message) {
        case WM_KEYDOWN: eat = on_key((int)m->wParam, true, (m->lParam & 0x40000000) != 0); break;
        case WM_KEYUP: eat = on_key((int)m->wParam, false, false); break;
        case WM_SYSKEYDOWN: if (m->wParam == VK_MENU && g_keyAction[VK_MENU]) eat = on_key(VK_MENU, true, (m->lParam & 0x40000000) != 0); break;
        case WM_SYSKEYUP: if (m->wParam == VK_MENU && g_keyAction[VK_MENU]) eat = on_key(VK_MENU, false, false); break;
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: eat = on_key(HIWORD(m->wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, true, false); break;
        case WM_XBUTTONUP: eat = on_key(HIWORD(m->wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2, false, false); break;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
            if (g_trackball) { if (!fresh) on_key(VK_LBUTTON, true, false); eat = g_leftTaken = true; break; }
            if (!fresh) { if (g_isShell || choose_screen()) { press(B_START, true); g_clickStart = true; } else g_swing = true; }
            eat = g_leftTaken = true; break;
        case WM_LBUTTONUP:
            if (g_trackball) { if (g_leftTaken) on_key(VK_LBUTTON, false, false); eat = g_leftTaken; g_leftTaken = false; break; }
            if (g_clickStart) press(B_START, false);
            g_clickStart = false;
            g_swing = false; eat = g_leftTaken; g_leftTaken = false; break;
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: if (!fresh) on_key(VK_RBUTTON, true, false); eat = g_rightTaken = true; break;
        case WM_RBUTTONUP:
            if (g_rightTaken) on_key(VK_RBUTTON, false, false);
            eat = g_rightTaken; g_rightTaken = false; break;
        case WM_MBUTTONDOWN: eat = on_key(VK_MBUTTON, true, false); break;
        case WM_MBUTTONUP: eat = on_key(VK_MBUTTON, false, false); break;
        case WM_MOUSEWHEEL: {                  // smooth wheels send many small parts of one click (120)
            static int turned = 0;
            int part = (short)HIWORD(m->wParam);
            if ((part > 0) != (turned > 0)) turned = 0;
            turned += part;
            if (abs(turned) >= WHEEL_DELTA) { on_key(turned > 0 ? K_WHEELUP : K_WHEELDOWN, true, false); turned = 0; }
            eat = true; break; }
        case WM_MOUSEMOVE: if (g_isShell && !g_trackball && (g_testInput || game_has_focus())) menu_mouse(m->pt); break;
        }
        if (eat) m->message = WM_NULL;
    }
    return CallNextHookEx(NULL, code, remove, lp);
}

// The arcade menus ignore a close request. Close the window the normal way, and end the program
// if it is still there three seconds later.
static WNDPROC o_menuproc;

static DWORD WINAPI end_menus(void*)
{
    Sleep(3000);
    shim_log("menus: still running after the window closed, ending the program");
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

static LRESULT CALLBACK h_menuproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CLOSE) {
        shim_log("menus: closed by the player");
        CloseHandle(CreateThread(NULL, 0, end_menus, NULL, 0, NULL));
        DestroyWindow(h);
        return 0;
    }
    return IsWindowUnicode(h) ? CallWindowProcW(o_menuproc, h, m, w, l) : CallWindowProcA(o_menuproc, h, m, w, l);
}

static void allow_menu_close(HWND w)
{
    char cls[64] = "";
    if (!g_isShell || o_menuproc || !GetClassNameA(w, cls, sizeof cls) || strcmp(cls, "AnarkMediaPlayer")) return;
    bool wide = IsWindowUnicode(w) != 0;
    o_menuproc = (WNDPROC)(wide ? GetWindowLongPtrW(w, GWLP_WNDPROC) : GetWindowLongPtrA(w, GWLP_WNDPROC));
    if (wide) SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)h_menuproc);
    else SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)h_menuproc);
}

static BOOL CALLBACK find_window(HWND w, LPARAM out)
{
    DWORD pid = 0;
    DWORD tid = GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) return TRUE;
    *(DWORD*)out = tid;
    allow_menu_close(w);
    return FALSE;
}

// The game window may belong to any thread, and may appear late: look for it twice a second.
static void follow_window(DWORD now)
{
    static DWORD next = 0, hooked = 0;
    static HHOOK hook = NULL;
    if ((int)(now - next) < 0) return;
    next = now + 500;
    DWORD tid = 0;
    EnumWindows(find_window, (LPARAM)&tid);
    if (!tid || tid == hooked) return;
    if (hook) UnhookWindowsHookEx(hook);
    hook = SetWindowsHookExA(WH_GETMESSAGE, input_hook, NULL, tid);
    hooked = tid;
    shim_log("controls: mouse and keyboard %s (window thread %lu)", hook ? "ready" : "NOT available", tid);
}

// The round's leftover PC code waits up to half a second while a mouse button is down.
typedef SHORT (WINAPI* AsyncKey)(int);
static SHORT WINAPI h_asynckey(int k) { return (k == VK_LBUTTON || k == VK_RBUTTON) && g_fakeBoard ? 0 : GetAsyncKeyState(k); }

static void move_ball(int right, int down)
{
    // The arcade board counts down when the ball rolls right or towards the player.
    *(WORD*)g_board = (WORD)(*(WORD*)g_board - right);
    *(WORD*)(g_board + 2) = (WORD)(*(WORD*)(g_board + 2) - (g_invertY ? -down : down));
}

static volatile bool g_inputOff = false;      // online: another player's turn

// ---- [Controls] Mode = trackball
// The movement comes straight from the device (raw input), so the pointer speed and acceleration of Windows
// and the edges of the screen have no effect. A thread of its own collects it, input_board hands it on.
static volatile LONG g_rawX = 0, g_rawY = 0;

static LRESULT CALLBACK raw_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INPUT) {
        RAWINPUT r; UINT n = sizeof r;
        if (GetRawInputData((HRAWINPUT)l, RID_INPUT, &r, &n, sizeof(RAWINPUTHEADER)) != (UINT)-1 && r.header.dwType == RIM_TYPEMOUSE) {
            static LONG ax, ay; static bool have = false;
            LONG x = r.data.mouse.lLastX, y = r.data.mouse.lLastY;
            if (r.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {          // virtual machines: positions from 0 to 65535
                LONG px = MulDiv(x, GetSystemMetrics(SM_CXSCREEN), 65535), py = MulDiv(y, GetSystemMetrics(SM_CYSCREEN), 65535);
                x = have ? px - ax : 0; y = have ? py - ay : 0; ax = px; ay = py; have = true;
            }
            InterlockedExchangeAdd(&g_rawX, x); InterlockedExchangeAdd(&g_rawY, y);
        }
    }
    return DefWindowProcA(h, m, w, l);
}

static DWORD WINAPI raw_thread(void*)
{
    WNDCLASSA c; memset(&c, 0, sizeof c);
    c.lpfnWndProc = raw_proc; c.hInstance = GetModuleHandleA(NULL); c.lpszClassName = "PgaTrackball";
    RegisterClassA(&c);
    HWND h = CreateWindowA(c.lpszClassName, "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, c.hInstance, NULL);
    RAWINPUTDEVICE d = { 1, 2, RIDEV_INPUTSINK, h };                   // every mouse and trackball
    BOOL ok = h && RegisterRawInputDevices(&d, 1, sizeof d);
    shim_log("controls: trackball mode %s, scale %.2f", ok ? "on" : "NOT available", g_ballScale);
    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) DispatchMessageA(&m);
    return 0;
}

// The pointer has no use here. It waits in the lower right corner, so a click never lands on another screen.
static void park_pointer(bool focus)
{
    static bool parked = false; static DWORD next = 0;
    if (!focus) { if (parked) ClipCursor(NULL); parked = false; return; }
    DWORD now = GetTickCount();
    if (!g_borderless || g_testInput || (int)(now - next) < 0) return;
    next = now + 300;
    RECT r;
    if (!GetWindowRect(GetForegroundWindow(), &r) || r.right - r.left < 200) return;
    RECT c = { r.right - 3, r.bottom - 3, r.right - 1, r.bottom - 1 };
    ClipCursor(&c); parked = true;
}

// A roll is either a club change (sideways) or a swing (back and forward). The first few counts decide.
// After pulling back the player may wait before the push, so a swing then stays a swing for longer.
static void ball_input(int dx, int dy)
{
    enum { NONE, CLUB, SWING };
    static int kind = NONE, x = 0, y = 0, back = 0; static DWORD last = 0;
    static double fx = 0, fy = 0;
    if (!dx && !dy) return;
    DWORD now = GetTickCount(), quiet = now - last;
    last = now;
    if (g_isShell || choose_screen()) {
        int vk = roll_step(dx, dy);
        if (vk && g_isShell) menu_step(vk);
        else if (vk == VK_UP || vk == VK_DOWN) on_key(vk, true, false);
        kind = NONE; x = y = back = 0; fx = fy = 0;
        return;
    }
    if (quiet > (DWORD)(kind == SWING && back > 0 ? 2500 : 300)) { kind = NONE; x = y = back = 0; fx = fy = 0; }
    if (kind != SWING) {
        x += dx; y += dy;
        if (abs(x) < 12 && abs(y) < 12) return;
        if (abs(y) * 3 >= abs(x) * 2) { kind = SWING; dx = x; dy = y; }      // up to 56 degrees off straight
        else {
            kind = CLUB;
            while (abs(x) >= g_clubStep) { press(x > 0 ? V_CLUBUP : V_CLUBDOWN, true); x += x > 0 ? -g_clubStep : g_clubStep; y = 0; }
            return;
        }
    }
    int toward = g_invertY ? -dy : dy;
    back = toward > 0 ? back + toward : 0;
    fx += dx * g_ballScale; fy += dy * g_ballScale;
    int mx = (int)fx, my = (int)fy;
    fx -= mx; fy -= my;
    if (mx || my) move_ball(mx, my);
}

static void feed_trackball(void)
{
    static bool started = false;
    if (!started) { started = true; CloseHandle(CreateThread(NULL, 0, raw_thread, NULL, 0, NULL)); }
    bool focus = game_has_focus();
    int x = InterlockedExchange(&g_rawX, 0), y = InterlockedExchange(&g_rawY, 0);
    static LONG seen = 0; static bool first = false;        // the log shows whether the ball arrives at all
    if (!first && (seen += labs(x) + labs(y)) > 200) { first = true; shim_log("controls: the ball moves"); }
    park_pointer(focus);
    if (focus && !g_inputOff && !g_testInput) ball_input(x, y);
}

static void feed_swing(void)
{
    static bool held = false;
    static POINT start, base;
    bool down = g_swing && game_has_focus() &&
                (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000);
    POINT p;
    GetCursorPos(&p);
    if (!down) { if (held) { g_swing = false; SetCursorPos(start.x, start.y); } held = false; return; }
    if (!held) { start = base = p; held = true; return; }
    if (p.x == base.x && p.y == base.y) return;
    move_ball((p.x - base.x) * g_mouseScale, (p.y - base.y) * g_mouseScale);
    SetCursorPos(start.x, start.y);           // a long pull never stops at the screen edge
    GetCursorPos(&base);
}

// A club change is a short sideways roll. The engine drops a sudden jump and a perfectly flat one.
static void feed_club(DWORD now)
{
    // One club = one roll of 40 counts in a single reading. Data\GvrTrackball.ini: more than 32 counts
    // make one step, 80 would make two. The one count on the other axis is needed: without it the game
    // ignores the roll, and its jump filter drops rolls to the left.
    static DWORD last = 0;
    if (now - last < 150) return;
    if (choose_screen()) g_clubQueue = 0;
    LONG q = g_clubQueue;
    if (!q) return;
    int dir = q > 0 ? 1 : -1;
    last = now;
    InterlockedExchangeAdd(&g_clubQueue, -dir);
    *(WORD*)g_board = (WORD)(*(WORD*)g_board - dir * 40);
    *(WORD*)(g_board + 2) = (WORD)(*(WORD*)(g_board + 2) + 1);
    if (g_trace) shim_log("controls: club %s", dir > 0 ? "up" : "down");
}

// [Debug] TestBall = "start ms, length ms, right per ms, down per ms; ..." rolls the ball for a test.
static void feed_autoswing(DWORD now, DWORD dt);
static void feed_test(DWORD now, DWORD dt)
{
    static char script[400] = ""; static DWORD t0 = 0;
    if (!t0) {
        t0 = now;
        char ini[MAX_PATH]; _snprintf(ini, sizeof ini, "%s\\pga_settings.ini", g_root);
        GetPrivateProfileStringA("Debug", "TestBall", "", script, sizeof script, ini);
    }
    for (const char* p = script; p && *p; p = strchr(p, ';') ? strchr(p, ';') + 1 : NULL) {
        int s, n, x, y;
        if (sscanf(p, "%d,%d,%d,%d", &s, &n, &x, &y) == 4 && (int)(now - t0) >= s && (int)(now - t0) < s + n) { if (g_trackball) ball_input(x * (int)dt, y * (int)dt); else move_ball(x * (int)dt, y * (int)dt); }
    }
}

// Called for every board reading, in the menus and in the round.
static void input_board(void)
{
    static DWORD last = 0;
    DWORD now = GetTickCount(), dt = last ? min(now - last, (DWORD)30) : 0;
    last = now;
    follow_window(now);
    static DWORD nextRead = 0;                 // MouseScale can be changed while playing
    if ((int)(now - nextRead) >= 0) {
        char ini[MAX_PATH]; _snprintf(ini, sizeof ini, "%s\\pga_settings.ini", g_root);
        load_scales(ini);
        nextRead = now + 2000;
    }
    if (!g_testInput && !game_has_focus()) {
        g_unfocused = now;
        for (int b = 0; b < 6; b++) g_held[b].down = false;
        g_swing = false; g_clubQueue = 0;
    }
    if (g_inputOff) { for (int b = 0; b < 6; b++) g_held[b].down = false; g_swing = false; g_clubQueue = 0; }
    BYTE bits = 0;
    for (int b = 0; b < 6; b++) {
        // The menus report a button held for hundreds of readings as broken, so a press ends there.
        bool on = g_held[b].down && (!g_isShell || now - g_held[b].since < 400);
        if (on || (int)(g_held[b].until - now) > 0) bits |= 1 << b;
    }
    g_board[0x18] = bits;
    if (g_trackball) feed_trackball();
    if (g_isShell && g_trackball) feed_test(now, dt);
    if (!g_isShell) { if (!g_trackball) feed_swing(); feed_club(now); feed_test(now, dt); feed_autoswing(now, dt); }
    *(DWORD*)(g_board + 0x1C) = now;
}
