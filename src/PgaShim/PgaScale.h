// [Display] Resolution. The round is built for 800x600: its HUD, texts and pause menu use fixed pixel
// positions. The engine keeps working in 800x600 and the picture is enlarged between the engine and
// Direct3D: the back buffer and its depth buffer get the real size, and view ports, clear and
// clip rectangles and flat (already positioned) vertices are multiplied on the way.
#pragma once
#include <unordered_map>

static float g_sx = 1, g_sy = 1;
static bool  g_scaling = false;                  // the device was created at the larger size
static bool  g_bigTarget = true;                 // drawing goes to the enlarged picture, not to a texture
static DWORD g_fvf = 0;
static int   g_noRoom = 0;                       // functions hooked at their start, see hook_slot

// Hooks a Direct3D function by its place in the interface. Direct3D restores its own function table,
// so the function is changed, not the table. A function hooked before is chained.
// Windows 11 leaves 5 free bytes before each function. Windows 10 often does not: writing there broke the
// function before it and crashed every round, so those get a jump at their start instead.
static bool hook_slot(void* obj, int slot, void* hook, void** orig)
{
    BYTE* f = (BYTE*)(*(void***)obj)[slot];
    DWORD old;
    if (!VirtualProtect(f - 5, 12, PAGE_EXECUTE_READWRITE, &old)) return false;
    bool ok = true;
    BYTE* jump = f[0] == 0xE9 ? f : (*(WORD*)f == 0xF9EB && f[-5] == 0xE9) ? f - 5 : NULL;
    if (jump) {
        void* before = jump + 5 + *(int*)(jump + 1);
        if (before != hook) { *orig = before; *(DWORD*)(jump + 1) = (DWORD)((BYTE*)hook - (jump + 5)); }
    } else if (f[0] == 0x8B && f[1] == 0xFF && (!memcmp(f - 5, "\xCC\xCC\xCC\xCC\xCC", 5) || !memcmp(f - 5, "\x90\x90\x90\x90\x90", 5))) {
        *orig = f + 2;
        f[-5] = 0xE9; *(DWORD*)(f - 4) = (DWORD)((BYTE*)hook - f);
        *(WORD*)f = 0xF9EB;
    } else if (f[0] == 0x8B && f[1] == 0xFF && f[2] >= 0x50 && f[2] <= 0x57 && f[3] == 0x8B && f[4] >= 0xC0) {
        BYTE* t = (BYTE*)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (t) {                                 // mov edi, edi; push r; mov r, r: 5 bytes, movable
            memcpy(t, f, 5);
            t[5] = 0xE9; *(DWORD*)(t + 6) = (DWORD)((f + 5) - (t + 10));
            *orig = t;
            f[0] = 0xE9; *(DWORD*)(f + 1) = (DWORD)((BYTE*)hook - (f + 5));
            g_noRoom++;
        } else ok = false;
    } else if (f[0] == 0x6A && f[2] == 0xB8) {   // push n; mov eax, address
        BYTE* t = (BYTE*)VirtualAlloc(NULL, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (t) {
            memcpy(t, f, 7);
            t[7] = 0xE9; *(DWORD*)(t + 8) = (DWORD)((f + 7) - (t + 12));
            *orig = t;
            f[0] = 0xE9; *(DWORD*)(f + 1) = (DWORD)((BYTE*)hook - (f + 5));
            f[5] = f[6] = 0x90;
        } else ok = false;
    } else {
        shim_log("display: Direct3D function %d not hookable (%02x %02x %02x %02x %02x)", slot, f[0], f[1], f[2], f[3], f[4]);
        ok = false;
    }
    VirtualProtect(f - 5, 12, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f - 5, 12);
    return ok;
}

static bool flat_fvf(DWORD fvf) { return (fvf & 0x400E) == 4; }        // D3DFVF_XYZRHW
static UINT fvf_stride(DWORD fvf)
{
    UINT n = 16 + ((fvf & 0x20) ? 4 : 0) + ((fvf & 0x40) ? 4 : 0) + ((fvf & 0x80) ? 4 : 0);
    static const UINT tex[4] = { 8, 12, 16, 4 };
    for (UINT i = 0; i < ((fvf >> 8) & 15); i++) n += tex[(fvf >> (16 + i * 2)) & 3];
    return n;
}

static void scale_vertices(BYTE* to, const BYTE* from, UINT bytes, UINT stride)
{
    memcpy(to, from, bytes);
    for (UINT o = 0; o + 8 <= bytes; o += stride) {
        const float* s = (const float*)(from + o); float* d = (float*)(to + o);
        d[0] = (s[0] + 0.5f) * g_sx - 0.5f;      // Direct3D 9 counts from the middle of a pixel
        d[1] = (s[1] + 0.5f) * g_sy - 0.5f;
    }
}

// Buffers with flat vertices: the engine writes to a copy at 800x600, the card gets the enlarged one.
struct FlatBuffer { void* vb; BYTE* copy; UINT size, stride; DWORD fvf; BYTE* real; UINT off, len; bool write; void* small; bool stale; };
static std::unordered_map<void*, FlatBuffer*> g_flat;
static FlatBuffer* g_stream = NULL;              // the flat buffer that is set for drawing
static UINT g_streamOff = 0, g_streamStride = 0;

static void flat_drop(void* vb)
{
    std::unordered_map<void*, FlatBuffer*>::iterator i = g_flat.find(vb);
    if (i == g_flat.end()) return;
    FlatBuffer* b = i->second;
    g_flat.erase(i);
    if (g_stream == b) g_stream = NULL;
    if (b->small) VCALL(b->small, 2, ULONG (STDMETHODCALLTYPE*)(void*))(b->small);
    HeapFree(GetProcessHeap(), 0, b->copy);
    delete b;
}

// A released buffer's address can come back for a different buffer that was made without passing
// hs_vbcreate. Its real size and type are checked on every use: trusting the old size overwrote memory.
static FlatBuffer* flat_find(void* vb)
{
    std::unordered_map<void*, FlatBuffer*>::iterator i = g_flat.find(vb);
    if (i == g_flat.end()) return NULL;
    FlatBuffer* b = i->second;
    DWORD k[6] = { 0 };                          // D3DVERTEXBUFFER_DESC: 4 = size, 5 = vertex type
    if (VCALL(vb, 13, HRESULT (STDMETHODCALLTYPE*)(void*, DWORD*))(vb, k) >= 0 && k[4] == b->size && k[5] == b->fvf) return b;
    static int told = 0;
    if (told < 3) { told++; shim_log("display: address of a %u byte buffer reused for %lu bytes, type 0x%lx", b->size, k[4], k[5]); }
    flat_drop(vb);
    return NULL;
}

typedef HRESULT (STDMETHODCALLTYPE* SVbCreate)(void*, UINT, DWORD, DWORD, DWORD, void**, HANDLE*);
typedef HRESULT (STDMETHODCALLTYPE* SVbLock)(void*, UINT, UINT, void**, DWORD);
typedef HRESULT (STDMETHODCALLTYPE* SVbUnlock)(void*);
typedef HRESULT (STDMETHODCALLTYPE* SDepth)(void*, UINT, UINT, DWORD, DWORD, DWORD, BOOL, void**, HANDLE*);
typedef HRESULT (STDMETHODCALLTYPE* STarget)(void*, DWORD, void*);
typedef HRESULT (STDMETHODCALLTYPE* SClear)(void*, DWORD, const RECT*, DWORD, DWORD, float, DWORD);
typedef HRESULT (STDMETHODCALLTYPE* SViewport)(void*, const DWORD*);
typedef HRESULT (STDMETHODCALLTYPE* SScissor)(void*, const RECT*);
typedef HRESULT (STDMETHODCALLTYPE* SDraw)(void*, DWORD, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE* SDrawIdx)(void*, DWORD, INT, UINT, UINT, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE* SDrawUp)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (STDMETHODCALLTYPE* SDrawIdxUp)(void*, DWORD, UINT, UINT, UINT, const void*, DWORD, const void*, UINT);
typedef HRESULT (STDMETHODCALLTYPE* SFvf)(void*, DWORD);
typedef HRESULT (STDMETHODCALLTYPE* SDecl)(void*, void*);
typedef HRESULT (STDMETHODCALLTYPE* SStream)(void*, UINT, void*, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE* SStretch)(void*, void*, const RECT*, void*, const RECT*, DWORD);
static SVbCreate s_vbcreate; static SDepth s_depth; static STarget s_target;
static SClear s_clear; static SViewport s_viewport; static SScissor s_scissor; static SDraw s_draw; static SDrawIdx s_drawidx;
static SDrawUp s_drawup; static SDrawIdxUp s_drawidxup; static SFvf s_fvf; static SDecl s_decl; static SStream s_stream; static SStretch s_stretch;

static void* flat_lock(void* vb, UINT off, UINT len, void* real, DWORD flags)
{
    FlatBuffer* b = flat_find(vb);
    if (!b || off >= b->size) return real;
    b->real = (BYTE*)real; b->off = off; b->len = len ? min(len, b->size - off) : b->size - off;
    b->write = !(flags & 0x10);                  // D3DLOCK_READONLY
    return b->copy + off;
}

static void flat_unlock(void* vb)
{
    FlatBuffer* b = flat_find(vb);
    if (!b || !b->real) return;
    if (b->write) {
        if (b->off % b->stride) shim_log("display: flat buffer locked inside a vertex (%u of %u)", b->off, b->stride);
        scale_vertices(b->real, b->copy + b->off, b->len, b->stride);
        b->stale = true;
    }
    b->real = NULL;
}

// Direct3D has several kinds of vertex buffer (managed, dynamic, ...), each with its own functions.
enum { VB_KINDS = 6 };
static SVbLock s_vblock[VB_KINDS]; static SVbUnlock s_vbunlock[VB_KINDS];
template <int K> static HRESULT STDMETHODCALLTYPE hs_vblock(void* vb, UINT off, UINT len, void** out, DWORD flags)
{
    HRESULT r = s_vblock[K](vb, off, len, out, flags);
    if (r >= 0 && out) *out = flat_lock(vb, off, len, *out, flags);
    return r;
}
template <int K> static HRESULT STDMETHODCALLTYPE hs_vbunlock(void* vb) { flat_unlock(vb); return s_vbunlock[K](vb); }

static void hook_buffer_kind(void* vb)
{
    static void* locks[VB_KINDS], *unlocks[VB_KINDS]; static int nl = 0, nu = 0;
    static void* const hl[VB_KINDS] = { (void*)hs_vblock<0>, (void*)hs_vblock<1>, (void*)hs_vblock<2>, (void*)hs_vblock<3>, (void*)hs_vblock<4>, (void*)hs_vblock<5> };
    static void* const hu[VB_KINDS] = { (void*)hs_vbunlock<0>, (void*)hs_vbunlock<1>, (void*)hs_vbunlock<2>, (void*)hs_vbunlock<3>, (void*)hs_vbunlock<4>, (void*)hs_vbunlock<5> };
    void** vt = *(void***)vb;
    int i;
    for (i = 0; i < nl && locks[i] != vt[11]; i++) {}
    if (i == nl && nl < VB_KINDS) { locks[nl] = vt[11]; hook_slot(vb, 11, hl[nl], (void**)&s_vblock[nl]); nl++; if (g_trace) shim_log("display: buffer kind %d", nl); }
    for (i = 0; i < nu && unlocks[i] != vt[12]; i++) {}
    if (i == nu && nu < VB_KINDS) { unlocks[nu] = vt[12]; hook_slot(vb, 12, hu[nu], (void**)&s_vbunlock[nu]); nu++; }
}

static HRESULT STDMETHODCALLTYPE hs_vbcreate(void* d, UINT size, DWORD usage, DWORD fvf, DWORD pool, void** out, HANDLE* sh)
{
    HRESULT r = s_vbcreate(d, size, usage, fvf, pool, out, sh);
    if (r < 0 || !out || !*out) return r;
    flat_drop(*out);                             // the address of a released buffer comes back
    if (!flat_fvf(fvf)) return r;
    hook_buffer_kind(*out);
    BYTE* copy = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    if (!copy) return r;
    FlatBuffer* b = new FlatBuffer();
    b->vb = *out; b->copy = copy; b->size = size; b->fvf = fvf; b->stride = fvf_stride(fvf);
    g_flat[*out] = b;
    static size_t told = 256;
    if (g_trace && g_flat.size() >= told) { shim_log("display: %u flat buffers", (UINT)g_flat.size()); told *= 2; }
    return r;
}

static HRESULT STDMETHODCALLTYPE hs_depth(void* d, UINT w, UINT h, DWORD fmt, DWORD ms, DWORD q, BOOL dis, void** out, HANDLE* sh)
{
    if (w == 800 && h == 600) { w = g_resW; h = g_resH; }
    if (g_trace) shim_log("display: depth buffer %ux%u", w, h);
    return s_depth(d, w, h, fmt, ms, q, dis, out, sh);
}

static bool big_surface(void* s)
{
    DWORD k[8] = { 0 };
    return s && VCALL(s, 12, HRESULT (STDMETHODCALLTYPE*)(void*, DWORD*))(s, k) >= 0 && (int)k[6] == g_resW && (int)k[7] == g_resH;
}

static HRESULT STDMETHODCALLTYPE hs_target(void* d, DWORD i, void* s)
{
    HRESULT r = s_target(d, i, s);
    if (r >= 0 && i == 0) g_bigTarget = big_surface(s);
    return r;
}

static RECT scale_rect(const RECT* a)
{
    RECT r = { (LONG)(a->left * g_sx + 0.5f), (LONG)(a->top * g_sy + 0.5f), (LONG)(a->right * g_sx + 0.5f), (LONG)(a->bottom * g_sy + 0.5f) };
    return r;
}

static HRESULT STDMETHODCALLTYPE hs_clear(void* d, DWORD n, const RECT* a, DWORD f, DWORD c, float z, DWORD st)
{
    RECT r[16];
    if (a && n && n <= 16 && g_bigTarget) { for (DWORD i = 0; i < n; i++) r[i] = scale_rect(a + i); a = r; }
    return s_clear(d, n, a, f, c, z, st);
}

static HRESULT STDMETHODCALLTYPE hs_viewport(void* d, const DWORD* v)
{
    if (!v || !g_bigTarget) return s_viewport(d, v);
    DWORD k[6]; memcpy(k, v, sizeof k);
    RECT a = { (LONG)v[0], (LONG)v[1], (LONG)(v[0] + v[2]), (LONG)(v[1] + v[3]) }, r = scale_rect(&a);
    k[0] = r.left; k[1] = r.top; k[2] = min(r.right, (LONG)g_resW) - r.left; k[3] = min(r.bottom, (LONG)g_resH) - r.top;
    return s_viewport(d, k);
}

static HRESULT STDMETHODCALLTYPE hs_scissor(void* d, const RECT* a)
{
    if (!a || !g_bigTarget) return s_scissor(d, a);
    RECT r = scale_rect(a);
    return s_scissor(d, &r);
}

static HRESULT STDMETHODCALLTYPE hs_stretch(void* d, void* a, const RECT* ra, void* b, const RECT* rb, DWORD f)
{
    RECT x, y;
    bool ba = big_surface(a), bb = big_surface(b);
    static int told = 0;
    if (g_trace && told < 6) { told++; shim_log("display: picture copy, from the screen %d, to the screen %d, rectangles %d %d", ba, bb, ra != NULL, rb != NULL); }
    if (ra && ba) { x = scale_rect(ra); ra = &x; }
    if (rb && bb) { y = scale_rect(rb); rb = &y; }
    return s_stretch(d, a, ra, b, rb, f);
}

static HRESULT STDMETHODCALLTYPE hs_fvf(void* d, DWORD fvf) { g_fvf = fvf; return s_fvf(d, fvf); }
static HRESULT STDMETHODCALLTYPE hs_decl(void* d, void* p) { g_fvf = 0; return s_decl(d, p); }
static HRESULT STDMETHODCALLTYPE hs_stream(void* d, UINT n, void* vb, UINT off, UINT stride)
{
    if (n == 0) { g_stream = vb ? flat_find(vb) : NULL; g_streamOff = off; g_streamStride = stride; }
    return s_stream(d, n, vb, off, stride);
}

// Flat shapes drawn into a texture keep their own size: those draws use a buffer that is not enlarged.
static bool flat_small(void* d)
{
    FlatBuffer* b = g_stream;
    if (g_bigTarget || !b || !flat_fvf(g_fvf)) return false;
    if (!b->small && s_vbcreate(d, b->size, 0, 0, 1 /*managed*/, &b->small, NULL) < 0) return false;
    if (b->stale) {
        void* p = NULL;
        if (VCALL(b->small, 11, SVbLock)(b->small, 0, 0, &p, 0) >= 0) { memcpy(p, b->copy, b->size); VCALL(b->small, 12, SVbUnlock)(b->small); }
        b->stale = false;
    }
    static bool told = false;
    if (g_trace && !told) { told = true; shim_log("display: flat shapes are also drawn into a texture"); }
    s_stream(d, 0, b->small, g_streamOff, g_streamStride);
    return true;
}
static void flat_back(void* d) { s_stream(d, 0, g_stream->vb, g_streamOff, g_streamStride); }

static void tell_unknown_flat(void)
{
    if (g_trace && g_bigTarget) {                // each vertex type that is drawn on the picture, once
        static DWORD seen[24]; static int n = 0;
        DWORD k = g_fvf | (g_stream ? 0x80000000 : 0); int i;
        for (i = 0; i < n && seen[i] != k; i++) {}
        if (i == n && n < 24) { seen[n++] = k; shim_log("display: drawn on the picture: type 0x%lx, flat buffer %d", g_fvf, g_stream != NULL); }
    }
    static bool told = false;
    if (told || g_stream || !flat_fvf(g_fvf)) return;
    told = true; shim_log("display: flat shapes from an unknown buffer (type 0x%lx)", g_fvf);
}

static HRESULT STDMETHODCALLTYPE hs_draw(void* d, DWORD t, UINT a, UINT n)
{
    tell_unknown_flat();
    bool s = flat_small(d);
    HRESULT r = s_draw(d, t, a, n);
    if (s) flat_back(d);
    return r;
}
static HRESULT STDMETHODCALLTYPE hs_drawidx(void* d, DWORD t, INT b, UINT m, UINT v, UINT a, UINT n)
{
    tell_unknown_flat();
    bool s = flat_small(d);
    HRESULT r = s_drawidx(d, t, b, m, v, a, n);
    if (s) flat_back(d);
    return r;
}

static const void* scaled_copy(const void* v, UINT count, UINT stride)
{
    static BYTE* mem = NULL; static UINT size = 0;
    UINT need = count * stride;
    if (need > size) { free(mem); size = need + 4096; mem = (BYTE*)malloc(size); if (!mem) { size = 0; return v; } }
    scale_vertices(mem, (const BYTE*)v, need, stride);
    return mem;
}
static UINT vertex_count(DWORD type, UINT n) { return type == 1 ? n : type == 2 ? n * 2 : type == 3 ? n + 1 : type == 4 ? n * 3 : n + 2; }

static HRESULT STDMETHODCALLTYPE hs_drawup(void* d, DWORD t, UINT n, const void* v, UINT stride)
{
    if (v && stride >= 16 && g_bigTarget && flat_fvf(g_fvf)) v = scaled_copy(v, vertex_count(t, n), stride);
    g_stream = NULL;                             // Direct3D clears stream 0 after this call
    return s_drawup(d, t, n, v, stride);
}
static HRESULT STDMETHODCALLTYPE hs_drawidxup(void* d, DWORD t, UINT mi, UINT nv, UINT n, const void* i, DWORD f, const void* v, UINT stride)
{
    if (v && stride >= 16 && g_bigTarget && flat_fvf(g_fvf)) v = scaled_copy(v, mi + nv, stride);
    g_stream = NULL;
    return s_drawidxup(d, t, mi, nv, n, i, f, v, stride);
}

// Windows can take the device away (sleep, driver restart); the engine then asks for it again at 800x600.
typedef HRESULT (STDMETHODCALLTYPE* SReset)(void*, BYTE*);
static SReset s_reset;
static HRESULT STDMETHODCALLTYPE hs_reset(void* d, BYTE* pp)
{
    make_windowed(pp);
    bool ours = pp && *(int*)pp == 800 && *(int*)(pp + 4) == 600;
    if (ours) { *(int*)pp = g_resW; *(int*)(pp + 4) = g_resH; }
    HRESULT r = s_reset(d, pp);
    if (ours) { *(int*)pp = 800; *(int*)(pp + 4) = 600; }
    g_bigTarget = true; g_stream = NULL;
    shim_log("display: device reset = 0x%08lx", r);
    return r;
}

static void scale_device(void* dev)
{
    static const struct { int slot; void* hook; void** orig; } k[] = {
        { 16, (void*)hs_reset, (void**)&s_reset }, { 26, (void*)hs_vbcreate, (void**)&s_vbcreate }, { 29, (void*)hs_depth, (void**)&s_depth }, { 34, (void*)hs_stretch, (void**)&s_stretch },
        { 37, (void*)hs_target, (void**)&s_target }, { 43, (void*)hs_clear, (void**)&s_clear }, { 47, (void*)hs_viewport, (void**)&s_viewport },
        { 75, (void*)hs_scissor, (void**)&s_scissor }, { 81, (void*)hs_draw, (void**)&s_draw }, { 82, (void*)hs_drawidx, (void**)&s_drawidx },
        { 83, (void*)hs_drawup, (void**)&s_drawup }, { 84, (void*)hs_drawidxup, (void**)&s_drawidxup }, { 87, (void*)hs_decl, (void**)&s_decl },
        { 89, (void*)hs_fvf, (void**)&s_fvf }, { 100, (void*)hs_stream, (void**)&s_stream } };
    int n = 0;
    for (int i = 0; i < (int)(sizeof k / sizeof k[0]); i++) if (hook_slot(dev, k[i].slot, k[i].hook, k[i].orig)) n++;
    shim_log("display: round drawn at %dx%d (%d of %d drawing hooks, %d without free space)", g_resW, g_resH, n, (int)(sizeof k / sizeof k[0]), g_noRoom);
}
