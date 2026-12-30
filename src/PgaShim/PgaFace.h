// Game Face (the golfer maker) without a player card. Active only when the round runs with /GAMEFACE.
//   * the engine gets no card reader, and is told so without an error: an error there also makes it
//     ignore the golfer it just loaded from game.db
//   * saving goes straight to game.db, under the player's number, without the card pages
//   * a saved number is noted as GolferSaved<number> in pga_registry.ini, for the menus
#pragma once

static bool g_face = false;
static bool patch_delay_import(HMODULE mod, HMODULE target, const char* name, void* hook, void** orig);

typedef int (__cdecl* SaveGolfer)(__int64 number, char* data, int size);
static SaveGolfer o_saveGolfer;
static void* o_faceSave; static void* o_faceReader;

static int __cdecl h_face_reader(void) { return 0; }

static int __fastcall h_face_save(BYTE* self, void*, __int64 number, int* size, BYTE* body)
{
    char data[256], name[48], store[MAX_PATH];
    self[6] = body[0x10D8];                       // as the engine's own save does
    memcpy(data, self, sizeof data);
    int r = o_saveGolfer(number, data, sizeof data);
    *size = sizeof data;
    shim_log("golfer: save under %I64d, result %d", number, r);
    if (r) return -5;                             // other codes would ask for a card
    _snprintf(name, sizeof name, "GolferSaved%I64d", number);
    _snprintf(store, sizeof store, "%s\\pga_registry.ini", g_root); store[sizeof store - 1] = 0;
    WritePrivateProfileStringA("GVRShell\\PGA40", name, "\"1\"", store);
    return 0;
}

static void hook_face(HMODULE engine)
{
    if (!g_face) return;
    HMODULE exe = GetModuleHandleA(NULL);
    o_saveGolfer = (SaveGolfer)GetProcAddress(engine, "?DBSaveCustomGolfer@IAAPA@@SA?AW4IAAPAErrorCode@@_JPADH@Z");
    // "save" step of the page: the entry that checks the card now points to the step that saves
    DWORD* step = (DWORD*)((BYTE*)exe + 0x4FD34);
    DWORD old, from = (DWORD)exe + 0x4F9A0, to = (DWORD)exe + 0x4F9F8;
    bool ok = o_saveGolfer && !IsBadReadPtr(step, 4) && *step == from
        && !memcmp((void*)to, "\xBF\x0B\x00\x00\x00", 5)
        && patch_delay_import(exe, engine, "?InitializeSmartCardDevice@IAAPA@@SA?AW4IAAPAErrorCode@@XZ", (void*)h_face_reader, &o_faceReader)
        && patch_delay_import(exe, engine, "?SetSPDataToPlusDB@GvrSPConverter@@QAEH_JAAHAAUtagGolferBody@@@Z", (void*)h_face_save, &o_faceSave)
        && VirtualProtect(step, 4, PAGE_EXECUTE_READWRITE, &old);
    if (ok) { *step = to; VirtualProtect(step, 4, old, &old); }
    shim_log("golfer: saving without a card %s", ok ? "on" : "NOT available");
}
