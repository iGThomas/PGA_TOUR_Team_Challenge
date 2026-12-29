// [Display] HDPatch. The arcade round is 800x600. With HDPatch the engine draws a picture with the shape
// of the screen, so more of the course is visible and nothing is stretched. Two parts:
// the engine's own size (DXWrap.dll) and the places of the score display and pages. The game keeps those
// in Data\*.enc and reads each file through one call, which returns text. The text is changed there, in memory.
#pragma once
#include <string>
#include <vector>

struct HdRule { const char* path; char x, y; };    // x: L left, C centre, R right. y: T top, M middle, B bottom

// ui.enc: path of ids below the root. Everything else at the first level is a page or a message: centred.
static const HdRule kHdUi[] = {
    { "ticker", 'C', 'T' }, { "announcer", 'R', 'B' }, { "clubName", 'R', 'B' }, { "main", 0, 0 },
    { "main/playerInfo", 'C', 'B' }, { "main/clubInfo", 'R', 'B' }, { "main/Slope", 'L', 'B' }, { "main/Range", 'R', 'B' },
    { "main/overhead/body/terrain", 'L', 'B' }, { "main/overhead/body/background", 'L', 'B' }, { "main/overhead/body/ToPin", 'L', 'B' },
    { "main/overhead/body/WindInfo", 'R', 'T' }, { "main/overhead/Label/distance", 'L', 'B' }, { "main/overhead/Label/slope", 'L', 'B' },
    { "main/overhead/Label/shotdistance", 'L', 'B' }, { "main/overhead/indicators", 'L', 'B' },
    { "main/Help/Large", 'R', 'T' }, { "main/Help/Target", 'L', 'B' }, { "main/Help/Part1", 'C', 'T' }, { "main/Help/Part2", 'C', 'T' },
    { "replay/image", 'R', 'B' }, { "replay", 0, 0 } };

static std::wstring hd_attr(const std::wstring& tag, const wchar_t* name, size_t* at, size_t* len)
{
    std::wstring key = std::wstring(name) + L"=\"";
    for (size_t p = tag.find(key); p != std::wstring::npos; p = tag.find(key, p + 1)) {
        if (!p || !iswspace(tag[p - 1])) continue;
        size_t a = p + key.size(), b = tag.find(L'"', a);
        if (b == std::wstring::npos) break;
        *at = a; *len = b - a;
        return tag.substr(a, b - a);
    }
    *at = std::wstring::npos;
    return L"";
}

static void hd_add(std::wstring& tag, const wchar_t* name, int d)
{
    size_t at, len;
    std::wstring v = hd_attr(tag, name, &at, &len);
    if (!d || at == std::wstring::npos) return;
    wchar_t t[24]; _snwprintf(t, 24, L"%d", _wtoi(v.c_str()) + d);
    tag.replace(at, len, t);
}

// Returns the text with every place moved for a w x h picture. n = places moved.
static std::wstring hd_layout(const wchar_t* text, bool ui, int w, int h, int* n)
{
    int right = w - 800, bottom = h - 600;
    std::wstring in = text, out; out.reserve(in.size() + 4096);
    std::vector<std::string> path;                 // ids below the root
    int depth = 0; size_t p = 0; *n = 0;
    while (p < in.size()) {
        size_t a = in.find(L'<', p);
        if (a == std::wstring::npos) { out.append(in, p, std::wstring::npos); break; }
        out.append(in, p, a - p);
        size_t e;
        if (!in.compare(a, 4, L"<!--")) { e = in.find(L"-->", a + 4); e = e == std::wstring::npos ? in.size() : e + 3; out.append(in, a, e - a); p = e; continue; }
        e = in.find(L'>', a); e = e == std::wstring::npos ? in.size() : e + 1;
        std::wstring tag = in.substr(a, e - a); p = e;
        if (tag.size() < 3 || tag[1] == L'?' || tag[1] == L'!') { out += tag; continue; }
        if (tag[1] == L'/') { if (depth) depth--; if (!path.empty()) path.pop_back(); out += tag; continue; }
        bool closed = tag[tag.size() - 2] == L'/';
        if (depth > 0) {
            size_t at, len; std::wstring id = hd_attr(tag, L"id", &at, &len);
            std::string full;
            for (const std::string& s : path) full += s + "/";
            std::string me; for (wchar_t c : id) me += (char)c;
            full += me;
            char x = 0, y = 0;
            if (depth == 1) { x = 'C'; y = 'M'; }
            if (ui) for (const HdRule& r : kHdUi) if (full == r.path) { x = r.x; y = r.y; break; }
            int dx = x == 'C' ? right / 2 : x == 'R' ? right : 0, dy = y == 'M' ? bottom / 2 : y == 'B' ? bottom : 0;
            hd_add(tag, L"x", dx); hd_add(tag, L"y", dy);
            if (dx || dy) ++*n;
            if (!closed) path.push_back(me);
        }
        if (!closed) depth++;
        out += tag;
    }
    return out;
}

#ifndef HD_TEST
static bool g_hd = false;
static int  g_baseW = 800, g_baseH = 600;          // the size the engine works in
static int  g_shapeW = 4, g_shapeH = 3;            // the shape of the picture, 16 and 9 for most screens

// The engine divides its width and height down to a simple shape (16:9) for its view and its cinema bars.
// A size that does not divide, such as 1066x600, moves the picture off the screen. So the closest simple
// shape is taken first, then the first even size with at least the wanted height.
static void hd_base(int w, int h, int wanted)
{
    double best = 1e9, want = (double)w / h;
    for (int b = 1; b <= 45; b++) {
        int a = (int)(want * b + 0.5);
        double off = fabs((double)a / b - want) / want + b * 1e-5;      // a simpler shape wins when nearly equal
        if (off < best) { best = off; g_shapeW = a; g_shapeH = b; }
    }
    int k = 1;
    while (g_shapeH * k < wanted || (g_shapeH * k & 1) || (g_shapeW * k & 1)) k++;
    g_baseW = g_shapeW * k; g_baseH = g_shapeH * k;
}

typedef bool (__cdecl* ReadLayout)(wchar_t**, const char*);
static ReadLayout o_readlayout;
static void* (__cdecl* g_gameMalloc)(size_t);
static void  (__cdecl* g_gameFree)(void*);

static bool __cdecl h_readlayout(wchar_t** out, const char* file)
{
    bool ok = o_readlayout(out, file);
    if (!ok || !out || !*out || !file) return ok;
    const char* n = strrchr(file, '\\'); n = n ? n + 1 : file;
    static const char* const pages[] = { "ui.", "scorecard.", "leaderboard.", "loadscreen_", "endgame.", "gameFaceUI.", "pluspoints_endofgame.", "skins." };
    for (int i = 0; i < (int)(sizeof pages / sizeof pages[0]); i++) {
        if (_strnicmp(n, pages[i], strlen(pages[i]))) continue;
        if (i == 0 && wcsstr(*out, L"id=\"ticker\" x=\"620\"")) { shim_log("hd: ui.enc of the older HD patch found, used as it is"); break; }
        int moved; std::wstring t = hd_layout(*out, i == 0, g_baseW, g_baseH, &moved);
        size_t bytes = (t.size() + 1) * sizeof(wchar_t);
        wchar_t* m = (wchar_t*)g_gameMalloc(bytes);   // the game frees this text itself
        if (!m) break;
        memcpy(m, t.c_str(), bytes);
        g_gameFree(*out); *out = m;
        shim_log("hd: %s, %d places moved", n, moved);
        break;
    }
    return ok;
}

static bool hd_write(BYTE* at, const void* data, size_t n)
{
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, data, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}

// Both places are checked before either is changed: a wide picture with the old layout would be wrong.
static void hd_install(HMODULE engine, HMODULE dx)
{
    if (!g_hd || o_readlayout) return;
    static const BYTE size[] = { 0xC7, 0x01, 0x20, 0x03, 0x00, 0x00, 0xC7, 0x02, 0x58, 0x02, 0x00, 0x00, 0xC3 };   // mode 1 = 800x600
    static const BYTE call[] = { 0x83, 0xC4, 0x08, 0x84, 0xC0 };
    static const BYTE older[] = { 0xC7, 0x01, 0x80, 0x07, 0x00, 0x00, 0xC7, 0x02, 0x38, 0x04, 0x00, 0x00, 0xC3 };  // changed to 1920x1080
    BYTE* s = (BYTE*)dx + 0x11776, * c = (BYTE*)engine + 0xDF357;
    BYTE* f = (BYTE*)GetProcAddress(engine, "?DecryptFromFile@PGATOURPlus@@SA_NPAPA_WPBD@Z");
    BYTE* bars = (BYTE*)engine + 0x118603;           // Camera::CalculateLetterBox, its cinema shape 1600:900
    if (bars[0] != 0xB8 || *(int*)(bars + 1) != 0x640 || bars[0x29] != 0xB9 || *(int*)(bars + 0x2A) != 0x384 || (memcmp(s, size, sizeof size) && memcmp(s, older, sizeof older)) || c[0] != 0xE8 || memcmp(c + 5, call, sizeof call) || c + 5 + *(int*)(c + 1) != f) {
        shim_log("hd: this version of the game is not known, using 800x600");
        g_hd = false; g_baseW = 800; g_baseH = 600;
        return;
    }
    if (!memcmp(s, older, sizeof older)) {
        g_shapeW = 16; g_shapeH = 9; g_baseW = 1920; g_baseH = 1080;
        shim_log("hd: DXWrap.dll of the older HD patch found. HudSize needs the original DXWrap.dll and ui.enc");
    }
    g_gameMalloc = *(void* (__cdecl**)(size_t))((BYTE*)engine + 0x243A84);
    g_gameFree = *(void (__cdecl**)(void*))((BYTE*)engine + 0x243A88);
    o_readlayout = (ReadLayout)f;
    int rel = (int)((BYTE*)h_readlayout - (c + 5));
    hd_write(c + 1, &rel, 4);
    hd_write(s + 2, &g_baseW, 4); hd_write(s + 8, &g_baseH, 4);
    int bw = g_shapeW * 100, bh = g_shapeH * 100;     // no bars: the picture already has the shape of the screen
    hd_write(bars + 1, &bw, 4); hd_write(bars + 0x2A, &bh, 4);
    shim_log("hd: engine size %dx%d, shape %d:%d", g_baseW, g_baseH, g_shapeW, g_shapeH);
}
#endif
