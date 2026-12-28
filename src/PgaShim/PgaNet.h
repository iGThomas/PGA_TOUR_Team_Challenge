// Online round: both PCs run the same round, each shot is sent and played on the other PC.
// The engine's swing record holds the aim, club, ball data and swing curve. A received record is
// played the way the engine's own remote player does it.
typedef int (__fastcall* SwingFn)(BYTE*, void*);
static SwingFn o_humanSwing;
static SwingFn o_endTurn;
static HMODULE g_engine;
static const int kSwingSize = 0x1CDC;
static FILE* g_netRec, * g_netPlay;
static volatile DWORD g_swingSince = 0;       // when the current wait for a swing began, 0 = not waiting
static volatile int g_swingNo = 0;
static int g_autoSwing = 0;
static volatile float g_swingPin = 0;

static const int kBallFrom = 0x2AD, kBallSize = 0x6B4;     // ball flight + club at impact, inside CGolfBall
struct NetShot {
    int kind;                                 // 1 = shot, 2 = turn ended
    int number;
    float ball[3], body[3];
    float result[3];
    int club;
    int state, ret;                           // how the swing ended, and what the game got back
    BYTE swing[kSwingSize];
    BYTE ball_[kBallSize];                    // the ball object after the hit: shot type, shaping and power live only there
};


static void net_pos(BYTE* p, NetShot* s)
{
    memcpy(s->ball, p + 0x13E2, 12);
    memcpy(s->body, p + 0x1330, 12);
}

static void net_log(const char* what, BYTE* p, const BYTE* sw)
{
    float* b = (float*)(p + 0x13E2);
    shim_log("online: %s %d player %p ball %.4f %.4f %.4f club %d aim %.5f seed %d miss %d points %d", what, g_swingNo, p, b[0], b[1], b[2],
             *(int*)(p + 0x7905), *(float*)(sw + 0x14), *(int*)(sw + 0x7F), sw[0xA2], *(int*)(sw + 0xAB));
    char hex[1000] = ""; int n = 0;
    for (int i = 0; i < 0xA8 && n < 960; i += 4) n += sprintf(hex + n, "%g ", *(float*)(sw + i));
    shim_log("online:   data %s", hex);
}

static bool g_netOn = false, g_netLive = true;
static bool g_netAtHit = false;                // the next replay starts at the hit
typedef bool (__thiscall* AimFn)(void*, float, int, bool);
typedef void (__thiscall* PreCalcFn)(void*, void*, int);
typedef void (__thiscall* ReplayFn)(void*, void*);

static int play_shot(BYTE* p, NetShot* s)
{
    static AimFn aim = (AimFn)GetProcAddress(g_engine, "?AimAngle@CPlayer@@QAE_NMH_N@Z");
    static PreCalcFn pre = (PreCalcFn)GetProcAddress(g_engine, "?PreCalculateBall@CGolfBall@@QAEXPAVSWINGINFO_MSG@@H@Z");
    static ReplayFn rep = (ReplayFn)GetProcAddress(g_engine, "?ReplaySwing@CPlayer@@QAEXPAVSWINGINFO_MSG@@@Z");
    BYTE* sw = *(BYTE**)(p + 0x7915);
    memcpy(sw, s->swing, kSwingSize);
    // ReplaySwing takes its club from the last-swing field.
    *(int*)(p + 0x7905) = *(int*)(p + 0x7909) = s->club;
    aim(p, *(float*)(sw + 0x14), 0, true);
    BYTE* ball = *(BYTE**)(p + 0x791D);
    *(int*)(ball + 0x582) = sw[0x9D];
    if (!s->ret || s->state != 4) {            // 4 = hit. Missed or broken off: no flight, the shooter's end state counts
        shim_log("online: missed swing, state %d, counts %d", s->state, s->ret);
        memcpy(ball + 0x301, sw, 0x9D);
        *(int*)(p + 0x7901) = s->state;
        return s->ret;
    }
    // What a normal swing also sets, relative to the ball: shaping, shot type, start height, power, club at impact.
    static const struct { int at, n; } kExtra[] = { { 0x642, 4 }, { 0x65E, 4 }, { 0x66E, 4 }, { 0x686, 4 }, { 0x949, 24 } };
    for (int i = 0; i < (int)(sizeof kExtra / sizeof kExtra[0]); i++) memcpy(ball + kExtra[i].at, s->ball_ + kExtra[i].at - kBallFrom, kExtra[i].n);
    pre(ball, sw, *(int*)(sw + 0x7F));
    char d[400] = ""; int bad = 0;
    for (int o = 0; o + 4 <= kBallSize; o += 4) {
        DWORD a = *(DWORD*)(ball + kBallFrom + o), b = *(DWORD*)(s->ball_ + o);
        if (a != b && ++bad <= 14) _snprintf(d + strlen(d), sizeof d - strlen(d) - 1, " %x:%x/%x", kBallFrom + o, a, b);
    }
    shim_log("online: ball object, %d of %d values differ:%s", bad, kBallSize / 4, d);
    net_log("play", p, sw);
    // Same order as a human swing: animation, wait for its end, then the player's own finish.
    typedef void (__thiscall* WaitFn)(void*);
    static WaitFn wait = (WaitFn)GetProcAddress(g_engine, "?WaitForSwing@BodyC@@QAEXXZ");
    static SwingFn finish = (SwingFn)GetProcAddress(g_engine, "?Swing@CPlayer@@UAE_NXZ");
    g_netAtHit = g_netOn && g_netLive;
    rep(p, sw);
    wait(*(void**)(p + 0x7911));
    g_netAtHit = false;
    finish(p, NULL);
    shim_log("online: played swing done, state %d", *(int*)(p + 0x7901));
    return 1;
}


// ---- link: one TCP connection per other PC. The host listens and passes messages on.
// PGA_NET=host:<port>:<others> or join:<address>:<port>, PGA_NET_ME=<place, 0 = host>
#include <deque>
#include <vector>
struct NetHead { DWORD magic; int kind, from, number, size; };   // kind 1 = shot, 2 = ball at rest, 3 = hello, 4 = left, 5 = pause menu choice, 6 = live pose, 7 = arrived at this swing, 8 = key on the name screen, 9 = still connected, 10 = a player is away, number = seconds left
static const DWORD kNetMagic = 0x31414750;    // "PGA1"
static bool g_netHost = false;
static int g_netMe = 0, g_netPort = 0, g_netOthers = 1;
static char g_netAddr[64];
static volatile bool g_netWaiting = false, g_netLost = false;
static CRITICAL_SECTION g_netLock;
static std::deque<std::pair<NetHead, std::vector<BYTE> > > g_netIn;
static volatile DWORD g_netHeard = 0;          // when anything last came in
static volatile DWORD g_slotHeard[4];          // the same per connection
static volatile int g_awayLeft[8]; static volatile DWORD g_awayAt[8];   // what the host says about other guests
static volatile DWORD g_netEnd = 0;            // the wait for the last other player ran out: the game closes
static volatile bool g_choseOn = false;        // the player chose to go on without the lost one
static int g_netWaitSec = 300;                 // PGA_NET_WAIT: a lost player may return for this long
static std::deque<NetHead> g_nameKeys;        // keys another player pressed on the name screen, in the size field
static volatile int g_netAt[8];                // the swing each player's PC has reached
static volatile bool g_netGone[8];             // players who left: the host plays their golfer
static int g_netWho[4] = { -1, -1, -1, -1 };  // place of the player behind each connection
static int net_owner(int place) { return place >= 0 && place < 8 && g_netGone[place] ? 0 : place; }
static SOCKET g_netPeer[4] = { INVALID_SOCKET, INVALID_SOCKET, INVALID_SOCKET, INVALID_SOCKET };

static bool net_all(SOCKET s, char* p, int n, bool out)
{
    while (n > 0) { int k = out ? send(s, p, n, 0) : recv(s, p, n, 0); if (k <= 0) return false; p += k; n -= k; }
    return true;
}
static void net_send(NetHead h, const void* d, SOCKET except)
{
    h.magic = kNetMagic;
    std::vector<char> b((char*)&h, (char*)&h + sizeof h);
    if (h.size) b.insert(b.end(), (const char*)d, (const char*)d + h.size);
    EnterCriticalSection(&g_netLock);
    for (int i = 0; i < 4; i++)
        if (g_netPeer[i] != INVALID_SOCKET && g_netPeer[i] != except) net_all(g_netPeer[i], &b[0], (int)b.size(), true);
    LeaveCriticalSection(&g_netLock);
}
static BOOL CALLBACK close_own(HWND w, LPARAM)
{
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) PostMessageA(w, WM_CLOSE, 0, 0);
    return TRUE;
}
static DWORD WINAPI net_end(LPVOID)
{
    shim_log("online: nobody came back, the game closes"); g_endOnQuit = true;
    Sleep(6000); EnumWindows(close_own, 0);
    Sleep(8000); shim_log("online: still running, ending the program"); TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
// quiet = the connection was silent before it ended, so nobody left on purpose
static void net_lost_for_good(bool quiet)
{
    if (!quiet || g_choseOn || g_netEnd) return;
    for (int i = 0; i < 4; i++) if (g_netHost && g_netPeer[i] != INVALID_SOCKET) return;     // others still play
    g_netEnd = GetTickCount() | 1; CreateThread(NULL, 0, net_end, NULL, 0, NULL);
}
static DWORD WINAPI net_reader(LPVOID a)
{
    int slot = (int)(INT_PTR)a;
    SOCKET s = g_netPeer[slot];
    NetHead h;
    while (net_all(s, (char*)&h, sizeof h, false) && h.magic == kNetMagic && h.size >= 0 && h.size <= (int)sizeof(NetShot)) {
        std::vector<BYTE> d(h.size);
        if (h.size && !net_all(s, (char*)&d[0], h.size, false)) break;
        bool back = GetTickCount() - g_slotHeard[slot] > 5000;
        g_netHeard = g_slotHeard[slot] = GetTickCount();
        if (back && g_netHost && g_netWho[slot] > 0) {      // told before anything else, or the others still show the wait
            shim_log("online: player %d is heard again", g_netWho[slot]);
            NetHead a = { 0, 10, g_netWho[slot], 0, 0 }; net_send(a, NULL, s);
        }
        if (h.kind == 9) continue;
        if (h.kind == 10) { if (h.from >= 0 && h.from < 8) { g_awayLeft[h.from] = h.number; g_awayAt[h.from] = GetTickCount(); } continue; }
        if (h.kind == 3) { g_netWho[slot] = h.from; shim_log("online: player %d is here", h.from); continue; }
        if (h.kind == 4) { if (h.from >= 0 && h.from < 8) g_netGone[h.from] = true; shim_log("online: player %d left", h.from); continue; }
        if (g_netHost) net_send(h, h.size ? &d[0] : NULL, s);
        if (h.kind == 7) { if (h.from >= 0 && h.from < 8) g_netAt[h.from] = h.number; continue; }
        if (h.kind == 8) { EnterCriticalSection(&g_netLock); h.size = d.empty() ? 0 : d[0]; g_nameKeys.push_back(h); LeaveCriticalSection(&g_netLock); continue; }
        EnterCriticalSection(&g_netLock);
        g_netIn.push_back(std::make_pair(h, d));
        LeaveCriticalSection(&g_netLock);
    }
    shim_log("online: connection %d closed", slot);
    bool quiet = GetTickCount() - g_slotHeard[slot] > 5000;
    if (!g_netHost) { net_lost_for_good(quiet); g_netLost = true; return 0; }
    EnterCriticalSection(&g_netLock);
    bool open = g_netPeer[slot] == s;
    g_netPeer[slot] = INVALID_SOCKET;
    LeaveCriticalSection(&g_netLock);
    if (open) closesocket(s);
    net_lost_for_good(quiet);                  // before the golfer is handed over, so that nobody plays on
    int who = g_netWho[slot];
    if (who > 0 && who < 8) { g_netGone[who] = true; shim_log("online: player %d left, the host plays on", who); NetHead x = { 0, 4, who, 0, 0 }; net_send(x, NULL, INVALID_SOCKET); }
    return 0;
}
static int net_quiet(int slot) { return g_netPeer[slot] == INVALID_SOCKET || !g_slotHeard[slot] ? 0 : (int)(GetTickCount() - g_slotHeard[slot]); }
static void net_drop(int slot, const char* why)
{
    shim_log("online: connection %d given up, %s", slot, why);
    SOCKET s = g_netPeer[slot];
    g_netPeer[slot] = INVALID_SOCKET;          // no lock: a send that waits for the lost player may hold it
    if (s != INVALID_SOCKET) closesocket(s);   // ends the reader at once, a shutdown does not
}
static DWORD WINAPI net_beat(LPVOID)
{
    for (;;) {
        Sleep(1000);
        NetHead h = { 0, 9, g_netMe, 0, 0 }; net_send(h, NULL, INVALID_SOCKET);
        for (int i = 0; i < 4; i++) {
            int q = net_quiet(i);
            if (g_netHost && q > 5000 && g_netWho[i] > 0) { NetHead a = { 0, 10, g_netWho[i], max(1, g_netWaitSec - q / 1000), 0 }; net_send(a, NULL, INVALID_SOCKET); }
            if (q > (g_netWaitSec + 15) * 1000 && !g_netLost) net_drop(i, "nothing heard for too long");     // GvrOnline closes it earlier
        }
    }
}
// A player whose PC is not heard right now, or -1. slot = the connection this PC can give up, or -1.
static int net_away(int* left, int* slot)
{
    *slot = -1;
    for (int i = 0; i < 4; i++) {
        int q = net_quiet(i);
        if (q > 5000 && !g_netLost && (!g_netHost || g_netWho[i] > 0)) { *left = max(0, g_netWaitSec - q / 1000); *slot = i; return g_netHost ? g_netWho[i] : 0; }
    }
    for (int i = 0; i < 8 && !g_netHost; i++) if (i != g_netMe && !g_netGone[i] && g_awayLeft[i] > 0 && GetTickCount() - g_awayAt[i] < 2500) { *left = g_awayLeft[i]; return i; }
    return -1;
}
static void net_peer(int slot, SOCKET s)
{
    BOOL on = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&on, sizeof on);
    g_slotHeard[slot] = GetTickCount();
    g_netPeer[slot] = s;
    if (!g_netHost) { NetHead h = { 0, 3, g_netMe, 0, 0 }; net_send(h, NULL, INVALID_SOCKET); }
    CreateThread(NULL, 0, net_reader, (LPVOID)(INT_PTR)slot, 0, NULL);
    shim_log("online: connection %d open", slot);
}
static DWORD WINAPI net_connect(LPVOID)
{
    WSADATA w; WSAStartup(0x202, &w);
    sockaddr_in a = { 0 }; a.sin_family = AF_INET; a.sin_port = htons((WORD)g_netPort); a.sin_addr.s_addr = inet_addr(g_netHost ? "127.0.0.1" : g_netAddr);
    if (g_netHost) {
        SOCKET l = socket(AF_INET, SOCK_STREAM, 0);
        if (bind(l, (sockaddr*)&a, sizeof a) || listen(l, 4)) { shim_log("online: port %d is busy", g_netPort); g_netLost = true; return 0; }
        for (int i = 0; i < g_netOthers && i < 4; i++) { SOCKET c = accept(l, NULL, NULL); if (c == INVALID_SOCKET) break; net_peer(i, c); }
        closesocket(l);
        return 0;
    }
    for (int i = 0; i < 240; i++) {
        SOCKET c = socket(AF_INET, SOCK_STREAM, 0);
        if (!connect(c, (sockaddr*)&a, sizeof a)) { net_peer(0, c); return 0; }
        closesocket(c); Sleep(500);
    }
    shim_log("online: the host's round does not answer"); g_netLost = true;
    return 0;
}

// Place of a player in the round, in the order of the /PLYR options.
static int net_place(BYTE* p)
{
    typedef BYTE* (__cdecl* KernelFn)(void);
    typedef BYTE* (__thiscall* PlayerFn)(void*, int);
    static KernelFn kernel = (KernelFn)GetProcAddress(g_engine, "?GetKernel@CGolfKernel@@SAPAV1@XZ");
    static PlayerFn player = (PlayerFn)GetProcAddress(g_engine, "?GetPlayer@CGroup@@QAEPAVCPlayer@@H@Z");
    BYTE* groups = *(BYTE**)(kernel() + 0x10);
    int n = 0;
    for (int g = 0; g < *(int*)(groups + 0xC); g++) {
        BYTE* group = (*(BYTE***)(groups + 8))[g];
        for (int i = 0; i < *(int*)(group + 0x10); i++, n++) if (player(group, i) == p) return n;
    }
    return -1;
}

static int net_int(BYTE* p, const char* fn) { typedef int (__thiscall* F)(void*); F f = (F)GetProcAddress(g_engine, fn); return f ? f(p) : -1; }
static int net_strokes(BYTE* p) { typedef int (__thiscall* F)(void*, bool); F f = (F)GetProcAddress(g_engine, "?GetStrokesThisHole@CPlayer@@QBEH_N@Z"); return f ? f(p, false) : -1; }
static float net_pin_yards(BYTE* p)
{
    typedef void* (__thiscall* HoleFn)(void*);
    typedef float* (__thiscall* PinFn)(void*);
    static PinFn pinOf = (PinFn)GetProcAddress(g_engine, "?PinPosition@CHole@@QBEPBVAPosition@@XZ");
    void* hole = ((HoleFn)(*(void***)p)[0xE0 / 4])(p);
    float* pin = hole ? pinOf(hole) : NULL, *b = (float*)(p + 0x13E2);
    return pin ? (float)(sqrt((pin[0] - b[0]) * (pin[0] - b[0]) + (pin[2] - b[2]) * (pin[2] - b[2])) / 36) : 0;
}

// The players' names on the score bar, from PGA_NET_NAMES=<name>|<name>.
static bool g_netNamed = false;
static void net_names(void)
{
    typedef BYTE* (__cdecl* KernelFn)(void);
    typedef BYTE* (__thiscall* PlayerFn)(void*, int);
    typedef void (__thiscall* AliasFn)(void*, const char*);
    static bool done = false; bool set = false;
    char v[200];
    if (!GetEnvironmentVariableA("PGA_NET_NAMES", v, sizeof v)) return;     // again at every swing: the name screen cuts a name to three letters
    KernelFn kernel = (KernelFn)GetProcAddress(g_engine, "?GetKernel@CGolfKernel@@SAPAV1@XZ");
    PlayerFn player = (PlayerFn)GetProcAddress(g_engine, "?GetPlayer@CGroup@@QAEPAVCPlayer@@H@Z");
    if (!kernel() || !*(BYTE**)(kernel() + 0x10)) return;
    AliasFn alias = (AliasFn)GetProcAddress(g_engine, "?SetAlias@CPlayer@@QAEXPBD@Z");
    BYTE* groups = *(BYTE**)(kernel() + 0x10);
    char* n = strtok(v, "|");
    for (int g = 0; g < *(int*)(groups + 0xC); g++) {
        BYTE* group = (*(BYTE***)(groups + 8))[g];
        for (int i = 0; i < *(int*)(group + 0x10) && n; i++, n = strtok(NULL, "|")) {
            BYTE* p = player(group, i);
            char cut[12]; _snprintf(cut, sizeof cut, "%.10s", n); cut[11] = 0;
            if (!strcmp((char*)p + 0x130F, cut) || (done && _strnicmp((char*)p + 0x130F, cut, 3))) continue;      // a name typed on that screen stays
            shim_log("online: name '%.24s' alias '%.12s' -> '%s'", p + 0x14, p + 0x130F, n);
            alias(p, cut); set = true;
        }
    }
    if (set) g_netNamed = done = true;
}

static BYTE* net_player(int place, BYTE** itsGroup)
{
    typedef BYTE* (__cdecl* KernelFn)(void);
    typedef BYTE* (__thiscall* PlayerFn)(void*, int);
    static KernelFn kernel = (KernelFn)GetProcAddress(g_engine, "?GetKernel@CGolfKernel@@SAPAV1@XZ");
    static PlayerFn player = (PlayerFn)GetProcAddress(g_engine, "?GetPlayer@CGroup@@QAEPAVCPlayer@@H@Z");
    BYTE* groups = *(BYTE**)(kernel() + 0x10);
    for (int g = 0, n = 0; g < *(int*)(groups + 0xC); g++) {
        BYTE* group = (*(BYTE***)(groups + 8))[g];
        for (int i = 0; i < *(int*)(group + 0x10); i++, n++) if (n == place) { *itsGroup = group; return player(group, i); }
    }
    return NULL;
}

// "Player skip" and "Player quit" in the pause menu only change this PC's turn order, so they are sent as well.
struct NetChoice { int skip, quit; };
static bool net_quitter(BYTE* p) { typedef bool (__thiscall* F)(void*); static F f = (F)GetProcAddress(g_engine, "?IsQuitter@CPlayer@@QBE_NXZ"); return f(p); }
static void net_log_order(const char* when, BYTE* game)
{
    if (!g_trace) return;
    char t[300] = ""; BYTE* group = NULL, *p;
    for (int i = 0; i < 4 && (p = net_player(i, &group)) != NULL; i++) _snprintf(t + strlen(t), 60, " [%d %p skip %d quit %d]", i, p, *(int*)(p + 0x7854), net_quitter(p));
    if (group) _snprintf(t + strlen(t), 60, " next team %p player %p steps", *(void**)(group + 0x34), *(void**)(group + 0x38));
    if (game) for (int i = 0; i < *(int*)(game + 0x25) && i < 12; i++) _snprintf(t + strlen(t), 8, " %x", (*(int**)(game + 0x21))[i]);
    shim_log("online: order %s:%s", when, t);
}
static void net_send_choices(void)
{
    static NetChoice last[8];
    BYTE* group, *p;
    for (int i = 0; i < 8 && (p = net_player(i, &group)) != NULL; i++) {
        NetChoice c = { *(int*)(p + 0x7854), net_quitter(p) };
        if (net_owner(i) == g_netMe && (c.skip > last[i].skip || c.quit > last[i].quit)) {
            shim_log("online: player %d chose %s", i, c.quit ? "quit" : "skip");
            NetHead h = { 0, 5, i, g_swingNo, (int)sizeof c }; net_send(h, &c, INVALID_SOCKET);
        }
        last[i] = c;
    }
}
static void net_take_choice(int place, const NetChoice* c)
{
    typedef void (__thiscall* MarkFn)(void*, bool);
    typedef void (__thiscall* VoidFn)(void*);
    BYTE* group, *p = net_player(place, &group);
    shim_log("online: player %d chose %s on the other PC", place, c->quit ? "quit" : "skip");
    if (!p) return;
    *(int*)(p + 0x7854) = c->skip;
    if (c->quit && !net_quitter(p)) {          // the same two steps as the menu
        ((MarkFn)GetProcAddress(g_engine, "?MarkQuitter@CPlayer@@QAEX_N@Z"))(p, true);
        ((VoidFn)GetProcAddress(g_engine, "?PutInHole@CGolfBall@@QAEXXZ"))(*(void**)(p + 0x791D));
    }
    ((VoidFn)GetProcAddress(g_engine, "?ClearNextToPlay@CGroup@@QAEXXZ"))(group);
}

// Keeps drawing the course until the other PC's shot is here.
static bool g_netGaveUp = false;                // a player never linked within two minutes
static bool net_all_here(void)
{
    if (g_netLost) return true;
    if (!g_netHost) return g_netPeer[0] != INVALID_SOCKET;
    int n = 0;
    for (int i = 0; i < 4; i++) if (g_netWho[i] > 0) n++;    // a player who left again counts as well
    return g_netGaveUp || n >= g_netOthers;
}
// ---- the game's own large yellow text. Game thread only.
static DWORD g_textUntil = 0;                  // 0 = nothing of ours on screen
static void net_text(const char* t, DWORD ms)
{
    typedef void* (__cdecl* OneFn)(void);
    typedef void (__thiscall* SetFn)(void*, const char*);
    typedef void (__thiscall* ShowFn)(void*);
    typedef void (__thiscall* HideFn)(void*, bool);
    static OneFn one = (OneFn)GetProcAddress(g_engine, "?GetSingleton@GvrMessageText@@SAAAV1@XZ");
    static SetFn set = (SetFn)GetProcAddress(g_engine, "?SetText@GvrMessageText@@QAEXPBD@Z");
    static ShowFn show = (ShowFn)GetProcAddress(g_engine, "?Show@GvrMessageText@@QAEXXZ");
    static HideFn hide = (HideFn)GetProcAddress(g_engine, "?Hide@GvrMessageText@@QAEX_N@Z");
    if (!one || !set || !show || !hide) return;
    if (!t) { if (g_textUntil) hide(one(), false); g_textUntil = 0; return; }
    set(one(), t); show(one());
    g_textUntil = GetTickCount() + ms; if (!g_textUntil) g_textUntil = 1;
    static char last[2][12]; static int n;     // a running countdown is logged once
    if (strncmp(last[0], t, 11) && strncmp(last[1], t, 11)) { strncpy(last[n++ & 1], t, 11); shim_log("online: text '%s'", t); }
}
static void net_text_tick(void)
{
    static bool end = false;
    if (g_netEnd) { if (!end) { end = true; net_text("Connection lost", 60000); } return; }
    if (g_textUntil && (int)(GetTickCount() - g_textUntil) >= 0) net_text(NULL, 0);
}
static void net_text_who(const char* form, int place, DWORD ms)
{
    BYTE* group, *p = net_player(place, &group);
    char t[80]; _snprintf(t, sizeof t, form, p ? (char*)p + 0x130F : "the other player"); t[79] = 0;
    net_text(t, ms);
}
static void net_text_left(void)                // once per player who left
{
    static bool told[8];
    if (g_netEnd) return;
    for (int i = 0; i < 8; i++)
        if (!told[i] && (g_netGone[i] || (i == 0 && g_netLost && !g_netHost))) { told[i] = true; net_text_who("%s left the game", i, 5000); }
}

// On this PC's own turn: the shot can still be played, the wait comes after it.
static void net_text_away(void)
{
    static int told = -1;
    int left, slot, a = g_netOn && !g_netWaiting && !g_netEnd ? net_away(&left, &slot) : -1;
    if (a == told) return;
    if (a >= 0) net_text_who("%s lost connection", a, 5000);
    told = a;
}

// ---- live view: the shooter's aim and swing pose are sent while they happen, so the others see the swing
// at the same time. Only the picture: the shot itself still comes from the shooter's finished swing record.
// PGA_NET_LIVE=0 goes back to the full replay after the hit.
struct NetPose { float aim; int x, y; float part; int scale, flag, active, club, type; };
static SwingFn o_liveUpdate, o_replayUpdate;   // GolferHumanSwing / GolferReplaySwing::Update
static BYTE* g_viewer = NULL;                  // the swing object that shows the other player's pose
static NetPose g_pose;
static int g_poseCount = 0;
static BYTE g_viewSwing[0x1CDC];

static float swing_part(BYTE* in) { typedef float (__thiscall* F)(void*); return ((F)(*(void***)in)[0x24 / 4])(in); }
static float aim_of(BYTE* p) { typedef float (__thiscall* F)(void*); static F f = (F)GetProcAddress(g_engine, "?AimAngle@CPlayer@@QAEMXZ"); return f(p); }
static void* club_selector() { typedef void* (__cdecl* F)(); static F f = (F)GetProcAddress(g_engine, "?GetSingleton@ClubSelector@@SAAAV1@XZ"); return f ? f() : NULL; }
static void club_now(NetPose* n) { BYTE* c = (BYTE*)club_selector(); int* v = c ? *(int**)(c + 4) : NULL; n->club = v ? v[0] : -1; n->type = v ? v[1] : 0; }
static void pose_send(BYTE* p, const NetPose* n) { NetHead h = { 0, 6, net_place(p), g_swingNo, (int)sizeof *n }; net_send(h, n, INVALID_SOCKET); }

static int __fastcall h_liveUpdate(BYTE* self, void* edx)
{
    BYTE* body = *(BYTE**)(self + 8), *skel = body + 0x73, *in = *(BYTE**)(self + 0xC);
    net_text_tick(); net_text_left(); net_text_away();
    if (self == g_viewer) {
        typedef int (__thiscall* ToFn)(void*, const int*, float, bool);
        static ToFn to = (ToFn)GetProcAddress(g_engine, "?SwingTo@SkeletonC@@QAEHABVCPoint@@M_N@Z");
        int pt[2] = { g_pose.x, g_pose.y };
        if (g_pose.scale) *(int*)(skel + 0x24A) = g_pose.scale;
        to(skel, pt, g_pose.part, g_pose.flag != 0);
        return 3;
    }
    int r = o_liveUpdate(self, edx);
    static NetPose last; static DWORD sent; static int no = -1;
    if (g_netOn && g_netLive && g_swingSince && in) {
        int state = *(int*)(self + 0x34);
        if (state == 1 || state == 2) {
            NetPose n = { aim_of(*(BYTE**)(self + 4)), *(int*)(self + 0x2C), *(int*)(self + 0x30), swing_part(in), *(int*)(skel + 0x24A), in[0x7B], in[0x28] };
            club_now(&n);
            DWORD now = GetTickCount();
            if (now - sent >= (memcmp(&n, &last, sizeof n) || no != g_swingNo ? 30u : 500u)) { last = n; no = g_swingNo; sent = now; pose_send(*(BYTE**)(self + 4), &n); }
        }
    }
    return r;
}
static int __fastcall h_replayUpdate(BYTE* self, void* edx)
{
    if (g_netAtHit && *(int*)(self + 0x34) <= 2) { g_netAtHit = false; *(int*)(self + 0x34) = 3; }
    return o_replayUpdate(self, edx);
}
static void view_end(BYTE* p)
{
    typedef void (__thiscall* VoidFn)(void*);
    BYTE* body = *(BYTE**)(p + 0x7911);
    if (g_viewer && *(BYTE**)(body + 0x144F) == g_viewer) ((VoidFn)GetProcAddress(g_engine, "?FlushUpdatable@BodyC@@QAEXXZ"))(body);
    g_viewer = NULL;
}
// The club picture, name and distance on screen, the same five values the game sets itself.
static void view_club(int club, int type)
{
    typedef const char* (__thiscall* TextFn)(void*, int);
    typedef void (__thiscall* CallFn)(void*, void*, const char*);
    typedef void* (__cdecl* OneFn)(void);
    typedef void (__thiscall* MakeStr)(void*, const char*);
    typedef void (__thiscall* FreeStr)(void*);
    HMODULE cpp = GetModuleHandleA("MSVCP71.dll");
    static MakeStr make = (MakeStr)GetProcAddress(cpp, "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@PBD@Z");
    static FreeStr drop = (FreeStr)GetProcAddress(cpp, "??1?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@XZ");
    static OneFn data = (OneFn)GetProcAddress(g_engine, "?GetSingleton@DataController@@SAAAV1@XZ");
    static CallFn call = (CallFn)GetProcAddress(g_engine, "?Call@DataController@@QAE_NABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@PBD@Z");
    static const struct { const char* name; const char* get; bool type; } k[5] = {
        { "clubNameImageSet", "?GetClubName@ClubSelector@@QAEPBDI@Z", false }, { "mainclubInfogolfbagSet", "?GetClubImage@ClubSelector@@QAEPBDI@Z", false },
        { "mainclubInfoYardsInfoNumSet", "?GetClubDistance@ClubSelector@@QAEPBDI@Z", false }, { "mainclubInfoshottypeSet", "?GetShotTypeImage@ClubSelector@@QAEPBDW4GvrShotType@@@Z", true },
        { "mainclubInfoShotNameSet", "?GetShotTypeName@ClubSelector@@QAEPBDW4GvrShotType@@@Z", true } };
    if (!make || !drop || !data || !call) { shim_log("online: club picture not available"); return; }
    for (int i = 0; i < 5; i++) {
        TextFn get = (TextFn)GetProcAddress(g_engine, k[i].get);
        BYTE str[64];
        if (!get) continue;
        make(str, k[i].name);
        call(data(), str, get(club_selector(), k[i].type ? type : club));
        drop(str);
    }
}
static void view_pose(BYTE* p, const NetPose* n)
{
    typedef void* (__cdecl* NewFn)(unsigned);
    typedef void* (__thiscall* MakeFn)(void*, void*, void*);
    typedef void (__thiscall* SetFn)(void*, void*, bool);
    static BYTE* thunk = (BYTE*)g_engine + 0x1D8348;           // the engine's own operator new, since the engine frees it
    static NewFn mem = thunk[0] == 0xFF && thunk[1] == 0x25 ? (NewFn)thunk : NULL;
    static MakeFn make = (MakeFn)GetProcAddress(g_engine, "??0GolferHumanSwing@@QAE@PAVCPlayer@@PAVSWINGINFO_MSG@@@Z");
    static SetFn set = (SetFn)GetProcAddress(g_engine, "?SetUpdatable@BodyC@@QAEXPAVBodyUpdate@@_N@Z");
    static AimFn aim = (AimFn)GetProcAddress(g_engine, "?AimAngle@CPlayer@@QAE_NMH_N@Z");
    BYTE* body = *(BYTE**)(p + 0x7911);
    NetPose have; club_now(&have);
    if (n->club >= 0 && have.club >= 0 && (n->club != have.club || n->type != have.type)) {      // the club also sets how far the golfer stands from the ball
        typedef void (__thiscall* SelectFn)(void*, unsigned, int);
        static SelectFn select = (SelectFn)GetProcAddress(g_engine, "?Select@ClubSelector@@QAEXIW4GvrShotType@@@Z");
        view_end(p);
        if (select) { select(club_selector(), n->club, n->type); club_now(&have); view_club(have.club, have.type); }
        shim_log("online: live club %d type %d", n->club, n->type);
        return;                                // the next pose, at most half a second later, puts the golfer in place
    }
    if (fabs(aim_of(p) - n->aim) > 0.00001) aim(p, n->aim, 0, true);
    g_pose = *n; g_poseCount++;
    if (!mem || !make || !set || !n->active) return;
    if (g_viewer && *(BYTE**)(body + 0x144F) == g_viewer) return;
    if (*(BYTE**)(body + 0x144F)) return;      // still walking or turning
    g_viewer = (BYTE*)mem(0x3E);
    make(g_viewer, p, g_viewSwing);
    set(body, g_viewer, false);
}
static bool vtable_hook(const char* table, int slot, void* hook, SwingFn* orig)
{
    void** t = (void**)GetProcAddress(g_engine, table);
    DWORD old;
    if (!t || !VirtualProtect(t + slot, 4, PAGE_READWRITE, &old)) return false;
    *orig = (SwingFn)t[slot]; t[slot] = hook;
    VirtualProtect(t + slot, 4, old, &old);
    return true;
}

static bool g_netPassed = false;               // the awaited player skipped or quit: no shot will come
static bool net_wait_shot(int place, NetShot* s, BYTE* p = NULL);
static bool net_all_ready(void);
// A swing starts only when every PC stands at the same shot, so a slow loader misses nothing.
static bool net_all_ready(void)
{
    if (!net_all_here()) return false;
    BYTE* group;
    for (int i = 0; i < 8 && net_player(i, &group); i++) if (i != g_netMe && !g_netGone[i] && g_netAt[i] < g_swingNo) return false;
    return true;
}
static void net_wait_all(void) { if (!net_all_ready()) { shim_log("online: waiting for the other players' games"); net_wait_shot(-1, NULL); } }

static bool net_wait_shot(int place, NetShot* s, BYTE* p)
{
    typedef void (__thiscall* VoidFn)(void*);
    static VoidFn ctor = (VoidFn)GetProcAddress(g_engine, "??0CAnimationCommand@@QAE@XZ");
    static VoidFn play = (VoidFn)GetProcAddress(g_engine, "?Play@CAnimationCommand@@QAE_NXZ");
    static VoidFn step = (VoidFn)GetProcAddress(g_engine, "?UpdateAnimations@CAnimationCommand@@QAEXXZ");
    static VoidFn dtor = (VoidFn)GetProcAddress(g_engine, "??1CGolfCommand@@UAE@XZ");
    static BYTE cmd[256];
    ctor(cmd); play(cmd);
    g_netWaiting = g_inputOff = true; g_endOnQuit = true;
    bool got = false;
    g_netPassed = false; g_poseCount = 0; g_viewer = NULL;
    DWORD t0 = GetTickCount();
    DWORD told = t0;
    int text = 0, shown = -1;                  // 1 = waiting for a slow PC, 2 = a player lost the connection
    DWORD held = 0;
    while (!got) {
        DWORD now = GetTickCount();
        net_text_tick();
        if (g_netEnd) { step(cmd); continue; }     // stands still with the message until the window closes
        int left = 0, slot, away = net_away(&left, &slot);
        if (away >= 0 && text != 2) shim_log("online: waiting for lost player %d", away);
        if (away >= 0) {
            if (place < 0) t0 = now;
            if (left != shown && slot >= 0 && left % 8 < 3) { net_text("Hold ENTER to go on", 600000); shown = left; }   // 3 of 8 seconds
            else if (left != shown) { char f[40]; _snprintf(f, sizeof f, "Waiting for %%s %d:%02d", left / 60, left % 60); net_text_who(f, away, 600000); shown = left; }
            text = 2;
            bool down = slot >= 0 && game_has_focus() && (GetAsyncKeyState(VK_RETURN) & 0x8000);
            if (!down) held = 0; else if (!held) held = now; else if (now - held > 2000) { g_choseOn = true; net_drop(slot, "the player chose to go on"); held = now; }
        } else if (text == 2) { text = 0; shown = -1; net_text(NULL, 0); shim_log("online: everybody is here again"); }
        if (place < 0 && !text && now - t0 > 1500) {
            BYTE* group;
            for (int i = 0; i < 8 && net_player(i, &group) && !text; i++)
                if (i != g_netMe && !g_netGone[i] && g_netAt[i] < g_swingNo) { text = 1; net_text_who("Waiting for %s", i, 600000); }
        }
        if (GetTickCount() - told > 1000) {        // said again, for a PC whose link opened later
            told = GetTickCount(); NetHead h = { 0, 7, g_netMe, g_swingNo, 0 }; net_send(h, NULL, INVALID_SOCKET);
        }
        if (place < 0 && (net_all_ready() || g_netLost)) break;
        if (place < 0 && now - t0 > (g_swingNo > 1 ? 30000u : 120000u)) {
            if (g_netHost && !net_all_here()) {    // never linked: the host plays that golfer
                g_netGaveUp = true;
                BYTE* group;
                for (int i = 1; i < 8 && net_player(i, &group); i++) {
                    bool in = false; for (int k = 0; k < 4; k++) if (g_netWho[k] == i) in = true;
                    if (!in && !g_netGone[i]) { g_netGone[i] = true; shim_log("online: player %d never linked, the host plays on", i); NetHead x = { 0, 4, i, 0, 0 }; net_send(x, NULL, INVALID_SOCKET); }
                }
            }
            break;
        }
        EnterCriticalSection(&g_netLock);
        while (place >= 0 && !g_netIn.empty() && !got && !g_netPassed) {
            NetHead h = g_netIn.front().first;
            if (h.kind == 1 && h.size == (int)sizeof *s) {
                memcpy(s, &g_netIn.front().second[0], sizeof *s); got = true;
                if (h.from != place || h.number != g_swingNo) shim_log("online: OUT OF STEP: shot %d of player %d while waiting for shot %d of player %d", h.number, h.from, g_swingNo, place);
            }
            if (h.kind == 6 && h.size == (int)sizeof(NetPose) && h.from == place && p) view_pose(p, (NetPose*)&g_netIn.front().second[0]);
            if (h.kind == 5 && h.size == (int)sizeof(NetChoice)) { net_take_choice(h.from, (NetChoice*)&g_netIn.front().second[0]); g_netPassed = h.from == place; }
            g_netIn.pop_front();
        }
        LeaveCriticalSection(&g_netLock);
        if (g_netPassed) break;
        if (!got && place >= 0 && (g_netLost || net_owner(place) == g_netMe)) break;
        if (!got) step(cmd);
    }
    if (text && !g_netEnd) net_text(NULL, 0);
    g_netWaiting = g_inputOff = false; g_endOnQuit = g_netEnd != 0;
    if (p) view_end(p);
    dtor(cmd);
    shim_log("online: waited %lu ms for player %d, %d live poses", GetTickCount() - t0, place, g_poseCount);
    return got;
}

// After a swing that did not happen the round program goes to step 0x6B or 0x93, swing again. It does so in three places.
// When the other PC's player skipped or quit, it takes the pause menu's own steps instead (0x425D20, 0x425DA7).
static int g_netNext = 0;                      // 1 = skipped, 2 = quit
static void* g_netBack[3] = { (void*)0x42805C, (void*)0x425F57, (void*)0x429C82 };
static void __cdecl net_after_miss(BYTE* game, int again)
{
    typedef int (__thiscall* DropFn)(void*, int, int);
    typedef int (__thiscall* StepFn)(void*, int);
    typedef void (__thiscall* VoidFn)(void*);
    void** f = *(void***)game;
    int next = g_netNext;
    g_netNext = 0;
    net_log_order("after miss", game);
    if (!next) { ((StepFn)f[0x5C / 4])(game, again); return; }
    if (next == 2) ((VoidFn)f[0x108 / 4])(game);
    else {
        for (int i = 0; i < 50 && ((DropFn)f[0x4C / 4])(game, 0x67, 1) >= 0; i++) {}
        ((StepFn)f[0x5C / 4])(game, 0x6E);
    }
    ((VoidFn)GetProcAddress(g_engine, "?ClearNextToPlay@CGameCommand@@QAEXXZ"))(game + 0x79);
    net_log_order("after steps", game);
}
static __declspec(naked) void t_miss0(void) { __asm { push 6Bh } __asm { push esi } __asm { call net_after_miss } __asm { add esp, 8 } __asm { jmp dword ptr [g_netBack] } }
static __declspec(naked) void t_miss1(void) { __asm { push 93h } __asm { push esi } __asm { call net_after_miss } __asm { add esp, 8 } __asm { jmp dword ptr [g_netBack + 4] } }
static __declspec(naked) void t_miss2(void) { __asm { push 93h } __asm { push ebx } __asm { call net_after_miss } __asm { add esp, 8 } __asm { jmp dword ptr [g_netBack + 8] } }
// The name screen after a good round shows on every PC. Only the golfer's own PC types: its keys go to the
// others, and their screens follow.
static BYTE __cdecl name_key(BYTE* self, void* keys)
{
    typedef BYTE (__thiscall* KeyFn)(void*);
    typedef BYTE* (__cdecl* KernelFn)(void);
    typedef BYTE* (__thiscall* PlayerFn)(void*, int);
    KeyFn key = *(KeyFn*)0x4AFAA4;             // the import the replaced call used, so the arrow keys come along (h_ballevent)
    static KernelFn kernel = (KernelFn)GetProcAddress(g_engine, "?GetKernel@CGolfKernel@@SAPAV1@XZ");
    static PlayerFn player = (PlayerFn)GetProcAddress(g_engine, "?GetPlayer@CGroup@@QAEPAVCPlayer@@H@Z");
    if (GetTickCount() - g_nameTime > 300)     // the screen just opened, and it only knows capitals
        for (int c = 0; c < 3; c++) if (self[0x1A1 + c] >= 'a' && self[0x1A1 + c] <= 'z') self[0x1A1 + c] -= 32;
    g_nameTime = GetTickCount();
    BYTE mine = key(keys);
    if (!g_netOn || g_netLost) return mine;
    BYTE* groups = *(BYTE**)(kernel() + 0x10);
    int g = *(int*)(*(BYTE**)(self + 0x199) + 8), i = *(int*)(self + 0x1A8);
    if (g < 0 || g >= *(int*)(groups + 0xC)) return mine;
    int place = net_place(player((*(BYTE***)(groups + 8))[g], i));
    static int shown = -1;
    if (shown != g_swingNo * 8 + place) { shown = g_swingNo * 8 + place; shim_log("online: name screen of player %d, this PC %s", place, net_owner(place) == g_netMe ? "types" : "follows"); }
    if (net_owner(place) == g_netMe) {
        if (mine) { NetHead h = { 0, 8, place, g_swingNo, 1 }; net_send(h, &mine, INVALID_SOCKET); shim_log("online: name key %d", mine); }
        return mine;
    }
    BYTE theirs = 0;
    EnterCriticalSection(&g_netLock);
    for (size_t k = 0; k < g_nameKeys.size() && !theirs; ) {      // keys for another golfer's screen stay in the list
        NetHead h = g_nameKeys[k];
        bool now = h.number == g_swingNo && h.from == place;
        if (now || h.number < g_swingNo) g_nameKeys.erase(g_nameKeys.begin() + k); else k++;
        if (now) { theirs = (BYTE)h.size; shim_log("online: name key %d from player %d", theirs, place); }
    }
    LeaveCriticalSection(&g_netLock);
    return theirs;
}
static __declspec(naked) void t_nameKey(void) { __asm { push ecx } __asm { push esi } __asm { call name_key } __asm { add esp, 8 } __asm { ret } }
static bool net_name_screen(void)
{
    BYTE* at = (BYTE*)0x4404A2;
    DWORD old;
    if (memcmp(at, "\xFF\x15\xA4\xFA\x4A\x00\x0F\xB6\xC0\x48", 10) || !VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    at[0] = 0xE8; *(int*)(at + 1) = (int)((BYTE*)t_nameKey - (at + 5)); at[5] = 0x90;
    VirtualProtect(at, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 6);
    return true;
}

// The game stands still while another window is in front. Online that would stop the round for everybody.
static bool net_keep_running(void)
{
    BYTE* at = (BYTE*)0x4049A0;                // the wait: no arguments, called before each frame
    DWORD old;
    if (memcmp(at, "\x6A\xFF\x68\xE2\x83\x47\x00", 7) || !VirtualProtect(at, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
    at[0] = 0xC3;
    VirtualProtect(at, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 1);
    return true;
}
static int net_follow_menu(void)
{
    static const struct { DWORD at; int n; const char* was; void* to; } kMiss[3] = {
        { 0x428076, 9, "\x8B\x16\x6A\x6B\x8B\xCE\xFF\x52\x5C", (void*)t_miss0 },
        { 0x425F4D, 10, "\x8B\x06\x68\x93\x00\x00\x00\xFF\x50\x5C", (void*)t_miss1 },
        { 0x429C78, 10, "\x8B\x13\x68\x93\x00\x00\x00\xFF\x52\x5C", (void*)t_miss2 } };
    int done = 0;
    for (int i = 0; i < 3; i++) {
        BYTE* at = (BYTE*)kMiss[i].at;
        DWORD old;
        if (memcmp(at, kMiss[i].was, kMiss[i].n) || !VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) continue;
        at[0] = 0xE9; *(int*)(at + 1) = (int)((BYTE*)kMiss[i].to - (at + 5));
        VirtualProtect(at, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 5);
        done++;
    }
    return done;
}

static int __fastcall h_humanSwing(BYTE* self, void* edx)
{
    BYTE* vb = self - 0x208;
    BYTE* p = vb + *(int*)(*(BYTE**)vb + 4);
    ++g_swingNo;
    if (g_netOn) { net_names(); net_log_order("at swing", NULL); net_send_choices(); }
    if (g_netOn) { NetHead h = { 0, 7, g_netMe, g_swingNo, 0 }; net_send(h, NULL, INVALID_SOCKET); }
    g_swingPin = net_pin_yards(p);
    static NetShot s;
    shim_log("online: swing %d begins, ball %.4f %.4f %.4f club %d", g_swingNo, *(float*)(p + 0x13E2), *(float*)(p + 0x13E6), *(float*)(p + 0x13EA), *(int*)(p + 0x7905));
    if (g_netPlay) {
        while (fread(&s, sizeof s, 1, g_netPlay) == 1) if (s.kind == 1) return play_shot(p, &s);
        shim_log("online: no more recorded shots");
    }
    int place = g_netOn ? net_place(p) : 0;
    if (g_netOn) shim_log("online: turn of player %d, this PC plays %d, %.1f yards to the pin, hole %d, stroke %d", place, g_netMe, g_swingPin, net_int(p, "?CurrentHoleNumber@CPlayer@@UAEHXZ"), net_strokes(p));
    if (g_netOn && net_owner(place) != g_netMe) {
        if (net_wait_shot(place, &s, p)) {
            float* b = (float*)(p + 0x13E2);
            double off = fabs(b[0] - s.ball[0]) + fabs(b[2] - s.ball[2]);
            shim_log("online: ball differs by %.4f before shot %d", off, g_swingNo);
            return play_shot(p, &s);
        }
        if (g_netPassed) {                     // like a broken-off swing: the game asks again who plays next
            --g_swingNo;
            *(int*)(p + 0x7901) = -1;
            g_netNext = net_quitter(p) ? 2 : 1;
            return 0;
        }
        if (g_netLost) { shim_log("online: the host left, this PC plays on alone"); g_netOn = false; }
    }
    if (g_netOn) net_wait_all();
    net_text_left();
    g_swingSince = GetTickCount();
    int r = o_humanSwing(self, edx);
    g_swingSince = 0;
    BYTE* sw = *(BYTE**)(p + 0x7915);
    if (g_netOn && !(r & 0xFF) && *(int*)(p + 0x7901) == -1) {     // broken off by the pause menu: nothing to show elsewhere
        shim_log("online: swing broken off");
        if (g_netLive) { NetPose n = { aim_of(p), 0, 0, 0, 0, 0, 1 }; club_now(&n); pose_send(p, &n); }
        --g_swingNo;
        return r;
    }
    net_log("shot", p, sw);
    memset(&s, 0, sizeof s);
    s.kind = 1; s.number = g_swingNo; s.club = *(int*)(p + 0x7905); s.state = *(int*)(p + 0x7901); s.ret = r & 0xFF;
    net_pos(p, &s);
    memcpy(s.swing, sw, kSwingSize);
    memcpy(s.ball_, *(BYTE**)(p + 0x791D) + kBallFrom, kBallSize);
    if (g_netOn) { NetHead h = { 0, 1, place, g_swingNo, (int)sizeof s }; net_send(h, &s, INVALID_SOCKET); }
    if (g_netRec) { fwrite(&s, sizeof s, 1, g_netRec); fflush(g_netRec); }
    shim_log("online: swing result %d, state %d", r & 0xFF, s.state);
    return r;
}

static int __fastcall h_endTurn(BYTE* p, void* edx)
{
    int r = o_endTurn(p, edx);
    float* b = (float*)(p + 0x13E2);
    shim_log("online: turn ended after swing %d, ball rests at %.5f %.5f %.5f", g_swingNo, b[0], b[1], b[2]);
    return r;
}

// ---- the same course on every PC: flag spots and wind come from a shared number (PGA_NET_SEED), not from dice.
static DWORD g_netSeed = 1;
static DWORD net_mix(DWORD a, DWORD b)
{
    DWORD h = (a ^ 0x9E3779B9) * 0x85EBCA6B; h ^= h >> 13; h = (h ^ b) * 0xC2B2AE35; h ^= h >> 16; h *= 0x27D4EB2F;
    return h ^ (h >> 15);
}
static int __cdecl pick_pin(BYTE* hole, int count)
{
    float* first = *(float**)(hole + 0x4C);                 // the hole's first flag spot tells the holes apart
    int k = count > 0 ? (int)(net_mix(net_mix(g_netSeed, *(DWORD*)first), *(DWORD*)(first + 2)) % (DWORD)count) : 0;
    shim_log("online: flag spot %d of %d", k, count);
    return k;
}
static float __cdecl pick_wind(BYTE* wind, float lo, float hi)
{
    int hole = *(int*)(wind + 0xDC);
    float r = lo + (hi - lo) * (net_mix(net_mix(g_netSeed, 1000 + hole), hi > 200 ? 2 : 1) % 10000 / 10000.0f);
    shim_log("online: wind on hole %d: %.2f (%.1f to %.1f)", hole, r, lo, hi);
    return r;
}
static int __cdecl pick_playoff(int count)
{
    static int n = 0;
    int k = count > 0 ? (int)(net_mix(g_netSeed, 5000 + n++) % (DWORD)count) : 0;
    shim_log("online: playoff hole %d of %d", k + 1, count);
    return k;
}
static DWORD __cdecl pick_seed(void) { return g_netSeed; }
// The engine keeps the object in esi at both places.
static __declspec(naked) void t_pin(void) { __asm { push dword ptr [esp + 4] } __asm { push esi } __asm { call pick_pin } __asm { add esp, 8 } __asm { ret } }
static __declspec(naked) void t_wind(void) { __asm { push dword ptr [esp + 8] } __asm { push dword ptr [esp + 8] } __asm { push esi } __asm { call pick_wind } __asm { add esp, 12 } __asm { ret } }

// Points one "call [import]" of the engine at our function.
static bool net_call(const char* name, int at, void** target)
{
    BYTE* f = (BYTE*)GetProcAddress(g_engine, name);
    if (!f || f[at] != 0xFF || f[at + 1] != 0x15) { shim_log("online: %s+%x is different", name, at); return false; }
    DWORD old;
    VirtualProtect(f + at + 2, 4, PAGE_EXECUTE_READWRITE, &old);
    *(void***)(f + at + 2) = target;
    VirtualProtect(f + at + 2, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f + at, 6);
    return true;
}

// Replaces the start of an engine function. n = whole instructions covering at least 5 bytes.
static bool net_detour(const char* name, const BYTE* expect, int check, int n, void* hook, void** orig)
{
    BYTE* f = (BYTE*)GetProcAddress(g_engine, name);
    if (!f || memcmp(f, expect, check)) { shim_log("online: %s not hookable", name); return false; }
    BYTE* t = (BYTE*)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return false;
    memcpy(t, f, n);
    t[n] = 0xE9;
    *(DWORD*)(t + n + 1) = (DWORD)((f + n) - (t + n + 5));
    *orig = t;
    DWORD old;
    VirtualProtect(f, n, PAGE_EXECUTE_READWRITE, &old);
    memset(f, 0x90, n);
    f[0] = 0xE9;
    *(DWORD*)(f + 1) = (DWORD)((BYTE*)hook - (f + 5));
    VirtualProtect(f, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, n);
    return true;
}

// Test: pull and push the ball two seconds into every wait for a swing.
// Test 103: the first hit of every second own turn goes through the engine's own "missed the ball" path.
typedef int (__fastcall* UpdateFn)(BYTE*, void*);
static UpdateFn o_swingUpdate;
static int __fastcall h_swingUpdate(BYTE* self, void* edx)
{
    static int last = -1;
    if (g_swingSince && *(int*)(self + 0x34) == 3 && last != g_swingNo && !(g_swingNo / 2 % 2)) { last = g_swingNo; *(int*)(self + 0x34) = 6; shim_log("online: test, this swing misses"); }
    return o_swingUpdate(self, edx);
}
static void feed_autoswing(DWORD now, DWORD dt)
{
    static DWORD named = 0;                    // the names, before the first golfer steps up
    if (g_netOn && !g_netNamed && now - named > 200) { named = now; net_names(); }
    DWORD s = g_swingSince;
    if (!g_autoSwing || !s) return;
    DWORD t = (now - s) % 6000;
    float y = g_swingPin;
    // A number above 100 = play towards the hole: full swings far away, soft ones close by.
    static int tries; static DWORD last; if (s != last) { last = s; tries++; }
    double v = g_autoSwing == 102 && tries % 2 ? 0.02 : g_autoSwing <= 100 ? g_autoSwing : y > 230 ? 20 : y > 60 ? 6 + y * 14 / 230 : y > 25 ? 7 : 1.2 + y * 0.35;
    if (t > 1200 && t < 1800) { move_ball(0, 3 * (int)dt); }
    else if (t > 1900 && t < 2100) { static double part = 0; part += v * dt; int k = (int)part; part -= k; move_ball(0, -k); }
}

static void net_start(HMODULE engine)
{
    char v[MAX_PATH];
    g_engine = engine;
    bool on = false;
    if (GetEnvironmentVariableA("PGA_NET_RECORD", v, sizeof v)) { g_netRec = fopen(v, "wb"); on = true; }
    if (GetEnvironmentVariableA("PGA_NET_PLAY", v, sizeof v)) { g_netPlay = fopen(v, "rb"); on = true; }
    if (GetEnvironmentVariableA("PGA_NET_AUTOSWING", v, sizeof v)) g_autoSwing = atoi(v);
    if (GetEnvironmentVariableA("PGA_NET", v, sizeof v)) {
        InitializeCriticalSection(&g_netLock);
        g_netHost = sscanf(v, "host:%d:%d", &g_netPort, &g_netOthers) == 2;
        g_netOn = g_netHost || sscanf(v, "join:%60[^:]:%d", g_netAddr, &g_netPort) == 2;
        if (GetEnvironmentVariableA("PGA_NET_ME", v, sizeof v)) g_netMe = atoi(v);
        if (GetEnvironmentVariableA("PGA_NET_WAIT", v, sizeof v) && atoi(v) > 0) g_netWaitSec = max(20, min(600, atoi(v)));
        if (GetEnvironmentVariableA("PGA_NET_SEED", v, sizeof v)) g_netSeed = strtoul(v, NULL, 10);
        static void* pin = (void*)t_pin, * wind = (void*)t_wind, * seed = (void*)pick_seed, * playoff = (void*)pick_playoff;
        int same = net_call("?PinPlacement@CHole@@UAEXXZ", 0x89, &pin) + net_call("?UpdateWind@Wind1@@IAEXH@Z", 0xBF, &wind)
                 + net_call("?UpdateWind@Wind1@@IAEXH@Z", 0xD6, &wind) + net_call("?RandomizePinPlacements@CGameSettings@@QAEXXZ", 0xC7, &seed)
                 + net_call("?SetSuddenDeathNextHole@CGameSettings@@QAEXXZ", 0x8, &playoff) + net_call("?SetSuddenDeathStartingHole@CGameSettings@@QAEXXZ", 0x12, &playoff);
        shim_log("online: shared course number %lu, %d of 6 places set", g_netSeed, same);
        // Menu choices the other PCs would not see: a second try (mulligan), a conceded putt or hole.
        static const char* kLocalOnly[] = { "?IsMulliganEnabled@GvrCom@@QAE_NXZ", "?IsMulliganAvailable@PlayerCommand@@QAE_NXZ", "?UseMulligan@CPlayer@@QAE_NXZ",
            "?IsGimmieAvailable@PlayerCommand@@QAE_NXZ", "?TakeGimmie@PlayerCommand@@QAE_NXZ", "?ConcedesHole@PlayerCommand@@QAE_NXZ" };
        for (int i = 0; i < 6 && g_netOn; i++) {
            BYTE* f = (BYTE*)GetProcAddress(engine, kLocalOnly[i]);
            DWORD old;
            if (!f || !VirtualProtect(f, 3, PAGE_EXECUTE_READWRITE, &old)) { shim_log("online: %s not found", kLocalOnly[i]); continue; }
            memcpy(f, "\x31\xC0\xC3", 3);                // return false
            VirtualProtect(f, 3, old, &old);
            FlushInstructionCache(GetCurrentProcess(), f, 3);
        }
        if (g_netOn) { on = true; CreateThread(NULL, 0, net_connect, NULL, 0, NULL); CreateThread(NULL, 0, net_beat, NULL, 0, NULL); }
        shim_log("online: %s, this PC plays golfer %d", g_netOn ? (g_netHost ? "host" : "guest") : "PGA_NET not understood", g_netMe);
    }
    shim_log("controls: name screen %d", net_name_screen());
    if (!on) { if (g_testInput) net_keep_running(); return; }
    if (GetEnvironmentVariableA("PGA_NET_LIVE", v, sizeof v)) g_netLive = atoi(v) != 0;
    bool live = vtable_hook("??_7GolferHumanSwing@@6B@", 2, (void*)h_liveUpdate, &o_liveUpdate) && vtable_hook("??_7GolferReplaySwing@@6B@", 2, (void*)h_replayUpdate, &o_replayUpdate);
    if (!live) g_netLive = false;
    shim_log("online: live view %d", g_netLive);
    static const BYTE a[3] = { 0x6A, 0xFF, 0x68 }, b[6] = { 0x64, 0xA1, 0, 0, 0, 0 };
    bool x = net_detour("?Swing@HumanPlayer@@UAE_NXZ", a, 3, 7, (void*)h_humanSwing, (void**)&o_humanSwing);
    bool y = net_detour("?EndTurn@CPlayer@@UAE_NXZ", b, 6, 6, (void*)h_endTurn, (void**)&o_endTurn);
    static const BYTE c[6] = { 0x64, 0xA1, 0, 0, 0, 0 };
    if (g_autoSwing == 103) net_detour("?Update@GolferSwing@@UAE?AW4GolferStates@@XZ", c, 6, 6, (void*)h_swingUpdate, (void**)&o_swingUpdate);
    if (g_netOn || g_autoSwing) shim_log("online: keeps running in the background: %d", net_keep_running());
    shim_log("online: swing hook %d, turn hook %d, menu choices %d of 3", x, y, g_netOn ? net_follow_menu() : 0);
}
