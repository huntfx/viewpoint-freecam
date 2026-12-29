// Dying Light (2015, PC, v1.55): viewpoint-freecam free camera. Stand-in xinput1_3.dll (same scheme as games/redout).
//
// Loaded as xinput1_3.dll next to DyingLightGame.exe (install.ps1 puts it there): the engine (engine_x64_rwdi.dll)
// imports that Windows DLL, and Windows looks in the exe's folder first. Every export jumps to the original (stubs
// from proxies/xinput1_3/, fc_proxy.h).
//
// How it works (made on v1.55, Steam build 24076292; nothing is at a fixed address, every hooked spot is found by name
// and its bytes checked before use, so builds with the same code at other addresses work too):
//  - The engine exports its camera interface by C++ name, so most calls are looked up with GetProcAddress:
//    IGame::GetActiveLevel, ILevel::GetActiveCamera (the camera the level's active view draws),
//    IBaseCamera::FromForwardUpPos (builds the camera's world matrix, its view matrix and the derived data in one go),
//    SetFOV / GetFOV (degrees), GetInvCameraMatrix (3 rows x 4: columns right, up, back, position: the camera looks along minus column 2,
//    and FromForwardUpPos's "forward" is that back vector; seen in game with build 3, where using it as forward reversed W / S, A / D and pitch),
//    IGame::TimersStop / TimersStart (F6) and ILevel::ShowUIManager / IsUIManagerVisible (H): the calls the game's
//    own developer free camera makes (GameDI's toggle) to stop the clocks and hide the UI while it flies.
//  - The game: CreateGame stores the engine's game object (CGame) in an engine global (CreateGame+0x12F:
//    mov [rip+x], rax; bytes checked; other builds: every such store in CreateGame's first bytes, which must agree) and
//    returns [CGame+0x98], the IGame the exported IGame functions take (its +8 points back at the CGame). The 0x98 is
//    read from CreateGame's own `mov rax, [rax+0x98]`; each tick checks the back-pointer before using it.
//  - Per-frame tick: the game DLL's camera manager (class CameraManagerDI, one object) updates the current camera in
//    its IGSObject::OnPostUpdate (vtable slot 129: camera = [this+0x50], if byte [camera+0x58] then
//    camera->vfunc[9]()). The vtable is found by the class's RTTI name; that slot is pointed at our function: the
//    game's runs first, then our view is written into the drawn camera, so nothing of the game's runs after it in
//    the camera update.
//  - Input: the engine loads dinput8.dll itself and reads keyboard and mouse through DirectInput. Its import of
//    GetProcAddress is pointed at ours, which hands back our DirectInput8Create; that one patches the created objects'
//    shared method tables in place (as games/titanquest): while the camera is on the game's keyboard and mouse
//    devices report nothing pressed, and the mouse movement / wheel goes to the camera. F5 never reaches the game.
//  - FreeRotation (shared setting, panel row): turns about the camera's own axes (fc_frame.h); fwd / roll follow it.
// Settings: %APPDATA%\viewpoint-freecam\settings.ini + DyingLight.ini; log: %LOCALAPPDATA%\viewpoint-freecam\logs\DyingLight.log.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "proxies/xinput1_3/stub_names.h"
#include "freecam_common.h"
using fc::logf;
using fc::down;

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

extern "C" void* g_real[];

static const int BUILD = 29;

// ---- the game DLL's camera manager (found by RTTI name; v1.55: vtable game+0x14807F8, function game+0x3479B0) ----
const u32 MGR_SLOT = 129;
static const u8 kPostUpdateBytes[] = {0x48, 0x8B, 0x49, 0x50, 0x48, 0x85, 0xC9, 0x74, 0x0D, 0x80, 0x79, 0x58, 0x00,
                                      0x74, 0x07, 0x48, 0x8B, 0x01, 0x48, 0xFF, 0x60, 0x48, 0xC3};
const u32 CREATEGAME_STORE = 0x12F;   // CreateGame + this: 48 89 05 rel32 (mov [game global], rax)

typedef void* (*GetPtrFn)(void* self);
typedef void (*VoidFn)(void* self);
typedef bool (*BoolFn)(void* self);
typedef float (*GetFloatFn)(void* self);
typedef void (*SetFloatFn)(void* self, float v);
typedef const float* (*GetMtxFn)(void* self);
typedef void (*FromFupFn)(void* self, const float* fwd, const float* up, const float* pos);
typedef void (*SetBoolFn)(void* self, bool v);

static struct {
    GetPtrFn getActiveLevel, getActiveCamera;
    FromFupFn fromForwardUpPos;
    SetFloatFn setFov;
    GetFloatFn getFov, getNear, getFar;
    GetMtxFn getInvMatrix;
    VoidFn timersStop, timersStart;   // IGame
    BoolFn isTimerFrozen;              // ILevel
    SetBoolFn showUi;                  // ILevel::ShowUIManager
    BoolFn isUiVisible;                // ILevel::IsUIManagerVisible
    void** game;          // the engine global holding the engine's game object (CGame)
    u32 igameOff;         // CGame + this = IGame* (CreateGame returns it; v1.55 / v1.52: 0x98)
} E;
static VoidFn g_origPostUpdate;

// The game interface the exported IGame functions take: [CGame + igameOff], whose +8 points back at the CGame.
// Anything else (no game yet, being torn down) counts as no game.
static void* get_game() {
    u8* cg = E.game ? (u8*)*E.game : nullptr;
    if (!cg) return nullptr;
    void* ig = *(void**)(cg + E.igameOff);
    if (!ig || *(void**)((u8*)ig + 8) != cg) {
        static bool said;
        if (!said) { said = true; logf("game interface not valid yet (CGame %p, IGame %p): waiting", cg, ig); }
        return nullptr;
    }
    return ig;
}
static volatile LONG g_ready;   // engine functions found, settings loaded, manager hooked

// ---- settings (DyingLight.ini) ----
static struct {
    float speed = 10.0f;   // metres a second
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;

// ---- small vector maths ----
struct V3 { double x, y, z; };
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
static double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static double len(V3 a) { return sqrt(dot(a, a)); }
static V3 norm(V3 a) { double l = len(a); return l > 1e-12 ? a * (1.0 / l) : a; }
static void put(float* p, V3 a) { p[0] = (float)a.x; p[1] = (float)a.y; p[2] = (float)a.z; p[3] = 0; }
static const double kRad = 3.14159265358979 / 180.0;

// ---- camera state ----
static struct {
    bool on;
    bool needInit;
    bool pausedByUs;
    bool uiHidden;      // we hid the level's UI; put back when the camera goes off
    void* uiLevel;      // the level whose UI we hid
    void* level;        // level and camera the view was taken from
    void* cam;
    V3 pos, fwd;        // our view: position and forward (unit)
    V3 W;               // world up (the axis the game camera's up was closest to at the start)
    double roll;        // degrees, E = clockwise
    bool fr;            // FreeRotation: the view is the frame below (fwd / roll are filled in from it)
    fc::Frame F;
    float speed;
    float fov, fovGame;
    bool fovSet, fovRestore;   // fovRestore: put the start value back once (just stopping could keep ours)
    float wrote[3];     // position written last tick (to spot other writers)
    bool haveWrote;
    u64 foreignWrites;
    LARGE_INTEGER last;
    volatile LONG mx, my, wheel;   // DirectInput mouse counts since the last tick
} C;

static volatile LONG64 g_ticks;       // manager ticks so far
static volatile LONG64 g_lastTickMs;  // GetTickCount64 at the last tick

static bool game_focused() {
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

// ---- game window (for the panel) ----
static HWND g_hwnd;
static BOOL CALLBACK find_window(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r;
    GetClientRect(h, &r);
    if (r.right - r.left < 320) return TRUE;
    wchar_t cls[32];
    if (GetClassNameW(h, cls, 32) && !wcscmp(cls, L"FreecamPanel")) return TRUE;
    g_hwnd = h;
    return FALSE;
}
static void find_game_window() {
    static DWORD nextTry;
    DWORD now = GetTickCount();
    if (g_hwnd && IsWindow(g_hwnd)) return;
    if (now - nextTry >= 0x80000000u) return;
    nextTry = now + 1000;
    g_hwnd = nullptr;
    EnumWindows(find_window, 0);
    if (g_hwnd) {
        char cls[64] = "";
        GetClassNameA(g_hwnd, cls, sizeof cls);
        DWORD tid = GetWindowThreadProcessId(g_hwnd, nullptr);
        logf("game window %p (class %s, thread %lu; camera tick on thread %lu)", g_hwnd, cls, tid, GetCurrentThreadId());
    }
}

// ---- DirectInput: the game's keyboard and mouse held back while the camera is on ----
static const GUID kSysKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
static const GUID kSysMouse = {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
struct DIOBJDATA { DWORD dwOfs, dwData, dwTimeStamp, dwSequence; UINT_PTR uAppData; };
typedef HRESULT(WINAPI* DI8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID*, void*);
typedef HRESULT(WINAPI* CreateDeviceFn)(void*, REFGUID, void**, void*);
typedef HRESULT(WINAPI* GetStateFn)(void*, DWORD, void*);
typedef HRESULT(WINAPI* GetDataFn)(void*, DWORD, DIOBJDATA*, DWORD*, DWORD);

static DI8CreateFn g_realDI8Create;
static CreateDeviceFn g_realCreateDevice;
struct DevTable { void** vt; GetStateFn getState; GetDataFn getData; };
static DevTable g_devTables[4];
static void* volatile g_kbDev[4];
static void* volatile g_mouseDev[4];
static volatile LONG g_seenKbState, g_seenKbData, g_seenMouseState, g_seenMouseData;

static bool patchSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}
static bool in(void* const volatile* list, void* dev) {
    for (int i = 0; i < 4; i++) if (list[i] && list[i] == dev) return true;
    return false;
}
static void add(void* volatile* list, void* dev) {
    for (int i = 0; i < 4; i++) if (!list[i] || list[i] == dev) { list[i] = dev; return; }
}
static const DevTable* table_of(void* self) {
    void** vt = *(void***)self;
    for (const DevTable& t : g_devTables) if (t.vt == vt) return &t;
    return nullptr;
}
static DWORD toggleScan() { return MapVirtualKeyA(fc::K.open, 0 /*MAPVK_VK_TO_VSC*/); }
// The Esc press that switched the camera off is kept from the game too: the game may read its keyboard after our tick
// in the same frame (or a buffered press later), which opened its menu. Held back for 0.5 s, or while the key stays down.
static volatile LONG64 g_exitAtMs;
static bool eat_exit() {
    LONG64 t = InterlockedCompareExchange64(&g_exitAtMs, 0, 0);
    if (!t) return false;
    if ((LONG64)GetTickCount64() - t < 500 || (GetAsyncKeyState(fc::K.exit) & 0x8000)) return true;
    InterlockedExchange64(&g_exitAtMs, 0);
    return false;
}
static DWORD exitScan() { return MapVirtualKeyA(fc::K.exit, 0 /*MAPVK_VK_TO_VSC*/); }

static HRESULT WINAPI devGetState(void* self, DWORD cb, void* data) {
    const DevTable* t = table_of(self);
    if (!t) return E_FAIL;
    HRESULT hr = t->getState(self, cb, data);
    if (FAILED(hr) || !data) return hr;
    if (in(g_kbDev, self)) {
        if (!InterlockedExchange(&g_seenKbState, 1)) logf("game reads the keyboard with GetDeviceState (%lu bytes)", cb);
        if (C.on) memset(data, 0, cb);
        else if (cb >= 256) {
            DWORD s = toggleScan(); if (s < cb) ((BYTE*)data)[s] = 0;
            if (eat_exit()) { DWORD x = exitScan(); if (x < cb) ((BYTE*)data)[x] = 0; }
        }
    } else if (in(g_mouseDev, self)) {
        if (!InterlockedExchange(&g_seenMouseState, 1)) logf("game reads the mouse with GetDeviceState (%lu bytes)", cb);
        if (C.on && cb >= 12) {
            LONG* m = (LONG*)data;
            InterlockedAdd(&C.mx, m[0]);
            InterlockedAdd(&C.my, m[1]);
            InterlockedAdd(&C.wheel, m[2]);
            memset(data, 0, cb);
        }
    }
    return hr;
}

static HRESULT WINAPI devGetData(void* self, DWORD cb, DIOBJDATA* rg, DWORD* inOut, DWORD flags) {
    const DevTable* t = table_of(self);
    if (!t) return E_FAIL;
    HRESULT hr = t->getData(self, cb, rg, inOut, flags);
    if (FAILED(hr) || !rg || !inOut || cb < 8 || (flags & 1 /*DIGDD_PEEK*/)) return hr;
    bool kb = in(g_kbDev, self), mouse = !kb && in(g_mouseDev, self);
    if (!kb && !mouse) return hr;
    if (kb && !InterlockedExchange(&g_seenKbData, 1)) logf("game reads the keyboard with GetDeviceData");
    if (mouse && !InterlockedExchange(&g_seenMouseData, 1)) logf("game reads the mouse with GetDeviceData");
    DWORD ts = toggleScan(), n = *inOut, kept = 0;
    DWORD xs = kb && eat_exit() ? exitScan() : 0xFFFFFFFF;
    for (DWORD i = 0; i < n; i++) {
        DIOBJDATA* e = (DIOBJDATA*)((char*)rg + i * cb);
        bool drop = false;
        if (kb) {
            bool press = (e->dwData & 0x80) != 0;
            drop = e->dwOfs == ts || (C.on && press) || (press && e->dwOfs == xs);   // releases pass, so nothing sticks
        } else if (C.on) {
            if (e->dwOfs == 0) { InterlockedAdd(&C.mx, (LONG)e->dwData); drop = true; }
            else if (e->dwOfs == 4) { InterlockedAdd(&C.my, (LONG)e->dwData); drop = true; }
            else if (e->dwOfs == 8) { InterlockedAdd(&C.wheel, (LONG)e->dwData); drop = true; }
            else drop = (e->dwData & 0x80) != 0;               // button presses
        }
        if (drop) continue;
        if (kept != i) memmove((char*)rg + kept * cb, e, cb);
        kept++;
    }
    *inOut = kept;
    return hr;
}

static void hook_device(void* dev, const char* what) {
    void** vt = *(void***)dev;
    for (DevTable& t : g_devTables) if (t.vt == vt) return;   // this method table is ours already
    for (DevTable& t : g_devTables) {
        if (t.vt) continue;
        t.getState = (GetStateFn)vt[9];
        t.getData = (GetDataFn)vt[10];
        t.vt = vt;
        bool ok = patchSlot(&vt[9], (void*)&devGetState) && patchSlot(&vt[10], (void*)&devGetData);
        logf("%s device method table %p patched in place: %s", what, vt, ok ? "ok" : "FAILED");
        return;
    }
    logf("%s device: no room for another method table", what);
}

static HRESULT WINAPI diCreateDevice(void* self, REFGUID guid, void** dev, void* outer) {
    HRESULT hr = g_realCreateDevice(self, guid, dev, outer);
    if (SUCCEEDED(hr) && dev && *dev) {
        if (IsEqualGUID(guid, kSysKeyboard)) { add(g_kbDev, *dev); hook_device(*dev, "keyboard"); logf("DirectInput keyboard %p", *dev); }
        else if (IsEqualGUID(guid, kSysMouse)) { add(g_mouseDev, *dev); hook_device(*dev, "mouse"); logf("DirectInput mouse %p", *dev); }
        else logf("DirectInput device {%08lX-...} %p (left alone)", guid.Data1, *dev);
    } else {
        logf("DirectInput CreateDevice {%08lX-...}: hr=0x%08lX", guid.Data1, hr);
    }
    return hr;
}

static HRESULT WINAPI di8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, void* outer) {
    HRESULT hr = g_realDI8Create(inst, ver, riid, out, outer);
    if (SUCCEEDED(hr) && out && *out) {
        void** vt = *(void***)*out;
        if (vt[3] != (void*)&diCreateDevice) {
            g_realCreateDevice = (CreateDeviceFn)vt[3];
            bool ok = patchSlot(&vt[3], (void*)&diCreateDevice);
            logf("DirectInput8Create: method table %p patched in place: %s", vt, ok ? "ok" : "FAILED");
        }
    } else {
        logf("DirectInput8Create failed: hr=0x%08lX", hr);
    }
    return hr;
}

// The engine's GetProcAddress import points here.
static FARPROC WINAPI engineGetProcAddress(HMODULE h, LPCSTR name) {
    FARPROC r = GetProcAddress(h, name);
    if (r && ((ULONG_PTR)name >> 16) && !strcmp(name, "DirectInput8Create")) {
        g_realDI8Create = (DI8CreateFn)r;
        logf("engine looked up DirectInput8Create: handing it ours");
        return (FARPROC)&di8Create;
    }
    return r;
}

// Points one import of `mod` (by DLL and function name) at `fn`. Returns the old target or null.
static void* patch_import(HMODULE mod, const char* dll, const char* func, void* fn) {
    u8* b = (u8*)mod;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(b + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char*)(b + d->Name), dll)) continue;
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA* slots = (IMAGE_THUNK_DATA*)(b + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(b + names->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, func)) continue;
            void* old = (void*)slots->u1.Function;
            if (!patchSlot((void**)&slots->u1.Function, fn)) return nullptr;
            return old;
        }
    }
    return nullptr;
}

// ---- our camera ----
static V3 col(const float* m, int c) { return {m[c], m[4 + c], m[8 + c]}; }   // 3 rows x 4

static V3 level_up(V3 f) { return norm(C.W - f * dot(f, C.W)); }       // up, without roll
static V3 right_of(V3 f, V3 un) { return norm(cross(f, un)); }         // = the matrix's column 0

static void log_camera(const char* when, void* cam) {
    if (!cam || !*(void**)((u8*)cam + 8)) { logf("%s: no camera", when); return; }
    const float* m = E.getInvMatrix(cam);
    logf("%s: camera %p, fov %.2f, near %.3f, far %.1f", when, cam, E.getFov(cam), E.getNear(cam), E.getFar(cam));
    for (int r = 0; r < 3; r++) logf("  row %d: %10.4f %10.4f %10.4f %12.4f", r, m[4 * r], m[4 * r + 1], m[4 * r + 2], m[4 * r + 3]);
}

static bool init_from(void* level, void* cam) {
    const float* m = E.getInvMatrix(cam);
    V3 L = col(m, 0), U = col(m, 1), F = col(m, 2);
    if (len(F) < 0.5 || len(U) < 0.5) { logf("camera matrix looks empty: not starting"); return false; }
    C.level = level;
    C.cam = cam;
    C.pos = col(m, 3);
    C.fwd = norm(F * -1.0);   // column 2 points backwards
    // World up: the axis the game camera's up vector is closest to (expected: Y).
    double ax = fabs(U.x), ay = fabs(U.y), az = fabs(U.z);
    if (ay >= ax && ay >= az) C.W = {0, U.y >= 0 ? 1.0 : -1.0, 0};
    else if (az >= ax) C.W = {0, 0, U.z >= 0 ? 1.0 : -1.0};
    else C.W = {U.x >= 0 ? 1.0 : -1.0, 0, 0};
    V3 un = level_up(C.fwd), rn = right_of(C.fwd, un);
    C.roll = atan2(dot(norm(U), rn), dot(norm(U), un)) / kRad;
    C.fr = false;
    C.fovGame = E.getFov(cam);
    if (!(C.fovGame > 1 && C.fovGame < 179)) C.fovGame = 60.0f;
    C.fov = C.fovGame;
    C.fovSet = C.fovRestore = false;
    C.speed = S.speed;
    C.haveWrote = false;
    C.foreignWrites = 0;
    QueryPerformanceCounter(&C.last);
    InterlockedExchange(&C.mx, 0);
    InterlockedExchange(&C.my, 0);
    InterlockedExchange(&C.wheel, 0);
    log_camera("camera on, start view", cam);
    V3 Lx = cross(U, F);
    logf("start: pos %.3f %.3f %.3f, world up %+.0f %+.0f %+.0f, roll %.2f, fov %.2f, speed %.2f; right = up x back: %s",
         C.pos.x, C.pos.y, C.pos.z, C.W.x, C.W.y, C.W.z, C.roll, C.fovGame, C.speed,
         dot(norm(Lx), norm(L)) > 0.99 ? "yes" : "NO");
    return true;
}

static fc::D3 d3(V3 a) { return {a.x, a.y, a.z}; }
static V3 v3(fc::D3 a) { return {a.x, a.y, a.z}; }

// The level view (fwd + roll) as a frame: roll turns up towards the level right (E = +).
static fc::Frame level_frame() {
    V3 un = level_up(C.fwd), rn = right_of(C.fwd, un);
    double cr = cos(C.roll * kRad), sr = sin(C.roll * kRad);
    return {d3(C.fwd), d3(rn * cr - un * sr), d3(un * cr + rn * sr)};
}
// fwd / roll from the frame, except within 1 degree of straight up / down (they keep their last values there).
static void level_from_frame() {
    V3 f = v3(C.F.f);
    double roll;
    if (fc::levelRoll(C.F, d3(C.W), d3(right_of(f, level_up(f))), 1.0, &roll)) { C.fwd = f; C.roll = roll; }
}

static void write_view(void* cam) {
    fc::Frame v = C.fr ? C.F : level_frame();
    alignas(16) float f[4], u[4], p[4];
    put(f, v3(v.f) * -1.0); put(u, v3(v.u)); put(p, C.pos);   // the engine takes the back vector
    E.fromForwardUpPos(cam, f, u, p);
    if (C.fovSet || C.fovRestore) E.setFov(cam, C.fovSet ? C.fov : C.fovGame);
    C.fovRestore = false;
    memcpy(C.wrote, p, sizeof C.wrote);
    C.haveWrote = true;
}

static float frame_dt() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
    C.last = now;
    return dt > 0.1f ? 0.1f : dt < 0 ? 0 : dt;
}

static void move(float dt, bool focused, const fc::Controls& in) {
    LONG mx = InterlockedExchange(&C.mx, 0), my = InterlockedExchange(&C.my, 0);
    LONG wheel = InterlockedExchange(&C.wheel, 0);
    if (wheel || in.notches) {
        C.speed = fc::wheelSpeed(C.speed, (float)wheel / WHEEL_DELTA + in.notches, fc::K.wheelStep);
        logf("speed %.2f m/s", C.speed);
        fc::panelRedraw();
    }
    if (!focused) return;
    bool look = _stricmp(fc::K.mouseLook, "hold") != 0 || down(VK_RBUTTON);
    if (!look) mx = my = 0;
    fc::Look mouse = fc::mouseLook((float)mx, (float)my);
    double yaw = mouse.right + in.lookRight * dt;        // + = right
    double pitch = mouse.up + in.lookUp * dt;            // + = up
    double roll = in.roll * dt;
    if (!fc::K.freeRotation) {   // back to level mode: upright if it was upside down (fc::uprightRoll)
        if (C.fr) C.roll = fc::uprightRoll(C.roll);
        C.fr = false;
    }
    else if (!C.fr) { C.F = level_frame(); C.fr = true; }
    if (C.fr) {   // FreeRotation: about the camera's own axes
        C.F.look(yaw, pitch, roll);
        level_from_frame();
        yaw = pitch = roll = 0;
    }
    if (yaw) {   // turn about world up: horizontal part rotated towards the right
        V3 f = C.fwd, vert = C.W * dot(f, C.W), h = f - vert;
        double hl = len(h);
        if (hl > 1e-6) {
            V3 rn = norm(cross(f, C.W));
            C.fwd = norm(vert + h * cos(yaw * kRad) + rn * (hl * sin(yaw * kRad)));
        }
    }
    if (pitch) {   // tilt towards world up; kept 1 degree away from straight up / down
        V3 f = C.fwd, un = level_up(f);
        V3 nf = norm(f * cos(pitch * kRad) + un * sin(pitch * kRad));
        if (fabs(dot(nf, C.W)) < cos(1.0 * kRad)) C.fwd = nf;
    }
    C.roll += roll;
    if (C.roll > 180) C.roll -= 360;
    if (C.roll < -180) C.roll += 360;
    if (in.zoom) {
        C.fov = fc::zoom(C.fovSet ? C.fov : C.fovGame, in.zoom * dt);
        C.fovSet = true;
        fc::panelRedraw();
    }
    double step = (double)C.speed * in.speed * dt;
    V3 rn = norm(cross(C.fwd, C.W));
    if (C.fr) C.pos = C.pos + (v3(C.F.f) * in.fwd + v3(C.F.r) * in.right + v3(C.F.u) * in.up) * step;   // up = screen up
    else C.pos = C.pos + (C.fwd * in.fwd + rn * in.right + C.W * in.up) * step;
}

// ---- settings panel (Tab) ----
enum { R_SPEED, R_LOOK, R_FOV, R_ROLL, R_FREE, R_PAUSE, ROWS };
static const wchar_t* const kRowName[ROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", L"Roll", L"Free rotation", fc::PAUSE_ROW};
static const wchar_t* const kRowCat[ROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera", L"Camera"};
static void row_text(int r, wchar_t* v, int n) {
    switch (r) {
    case R_SPEED: swprintf(v, n, L"%.2f m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00B0", C.fovSet ? C.fov : C.fovGame); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00B0", fc::shownRoll(C.roll)); break;
    case R_FREE: swprintf(v, n, L"%ls", fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void row_change(int r, int dir, float k) {   // k: steps (1, 5 or 0.2)
    switch (r) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: C.fov = fmaxf(1, fminf(179, (C.fovSet ? C.fov : C.fovGame) + dir * k)); C.fovSet = true; break;
    case R_ROLL: if (C.fr) { C.F.look(0, 0, dir * k); level_from_frame(); } else C.roll += dir * k; break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; break;
    }
}
static void reset_fov() {
    C.fov = C.fovGame;
    if (C.fovSet) C.fovRestore = true;
    C.fovSet = false;
}
static void reset_view() { C.roll = 0; C.fr = false; reset_fov(); }
static void row_reset(int r) {
    switch (r) {
    case R_SPEED: C.speed = S.speed; break;
    case R_FOV: reset_fov(); break;
    case R_ROLL: C.roll = 0; C.fr = false; break;   // free: the frame is built again from fwd with no roll
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); break;
    }
}
static bool row_edited(int r) {   // the value isn't the starting one (what R gives)
    switch (r) {
    case R_SPEED: return fc::differs(C.speed, S.speed);
    case R_FOV: return C.fovSet && fc::differs(C.fov, C.fovGame);
    case R_ROLL: return fc::rolled(C.roll);
    case R_FREE: return fc::freeEdited();
    }
    return false;
}
static void view_info(fc::ViewInfo& v) {
    V3 north = fabs(C.W.y) > 0.5 ? V3{0, 0, 1} : V3{0, 1, 0};   // heading 0: along the game's z (y if z is up)
    V3 east = norm(cross(north, C.W));                          // the level right when facing north
    v.x = C.pos.x; v.y = C.pos.y; v.z = C.pos.z;
    v.heading = atan2(dot(C.fwd, east), dot(C.fwd, north)) / kRad;
    v.pitch = asin(fmax(-1.0, fmin(1.0, dot(C.fwd, C.W)))) / kRad;
}
static bool is_paused() { return C.pausedByUs || (C.on && C.level && E.isTimerFrozen(C.level)); }
// Can't do anything right now: Game while the game itself has stopped the level's timer (set_paused leaves it alone).
static bool row_off(int r) { return r == R_PAUSE && !C.pausedByUs && C.level && E.isTimerFrozen(C.level); }
static void set_paused(void* level, bool want, const char* why);
static void toggle_pause() { set_paused(C.level, !C.pausedByUs, "panel"); }
static void panel_setup() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"Dying Light";
    d.rows = ROWS;
    d.rowName = kRowName;
    d.rowCat = kRowCat;
    d.text = row_text;
    d.change = row_change;
    d.reset = row_reset;
    d.resetView = reset_view;
    d.edited = row_edited;
    d.off = row_off;
    d.view = view_info;
    d.paused = is_paused;
    d.togglePause = toggle_pause;
    d.pauseRow = R_PAUSE;
    d.lookRow = R_LOOK;
}

// ---- pause (F6): every level's timer stopped, as the game's developer free camera does ----
static void set_paused(void* level, bool want, const char* why) {
    void* game = get_game();
    if (!game || want == C.pausedByUs) return;
    if (want && level && E.isTimerFrozen(level)) { logf("pause: the level's timer is stopped already (by the game): left alone"); return; }
    if (want) E.timersStop(game); else E.timersStart(game);
    C.pausedByUs = want;
    logf("game %s (%s); level timer frozen now: %d", want ? "paused" : "resumed", why, level ? E.isTimerFrozen(level) : -1);
    fc::panelRedraw();
}

// ---- HUD: the level's UI manager hidden, as the game's developer free camera does ----
static void set_ui_hidden(void* level, bool hide, const char* why) {
    if (hide == C.uiHidden) return;
    if (hide) {
        if (!level || !E.isUiVisible(level)) { logf("HUD: the level's UI is hidden already (by the game): left alone"); return; }
        E.showUi(level, false);
        C.uiLevel = level;
    } else {
        // Only the level we hid it in, and only if it still is the active one (a level change drops it).
        void* game = get_game();
        void* now = game ? E.getActiveLevel(game) : nullptr;
        if (now && now == C.uiLevel) E.showUi(now, true);
        else logf("HUD: the level changed since it was hidden: not shown again by us");
        C.uiLevel = nullptr;
    }
    C.uiHidden = hide;
    logf("HUD %s (%s)", hide ? "hidden" : "shown", why);
}

// ---- the tick (camera manager's OnPostUpdate) ----
static fc::Press g_dump;
static DWORD g_tickThread;
static bool g_panelOk = true;

static void turn_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    set_paused(C.level, false, "camera off");
    set_ui_hidden(nullptr, false, "camera off");
    logf("camera off (%s); %llu ticks where something else had moved the camera since our last write", why, C.foreignWrites);
}

static void before_update(void* level, void* cam, bool focused, const fc::Controls& in) {
    if (C.on && !C.needInit && C.haveWrote && cam == C.cam) {
        const float* m = E.getInvMatrix(cam);
        float dx = m[3] - C.wrote[0], dy = m[7] - C.wrote[1], dz = m[11] - C.wrote[2];
        if (dx * dx + dy * dy + dz * dz > 1e-6f) {
            if (C.foreignWrites < 5 || C.foreignWrites % 600 == 0)
                logf("camera moved by something else since our last write (%.3f %.3f %.3f -> %.3f %.3f %.3f)",
                     C.wrote[0], C.wrote[1], C.wrote[2], m[3], m[7], m[11]);
            C.foreignWrites++;
        }
    }
    if (g_dump(VK_F9, focused)) log_camera("F9", cam);
    if (in.pause) set_paused(level, !C.pausedByUs, "Pause key");
    if (!in.open && !in.exit) return;
    if (C.on) {
        if (!in.open) InterlockedExchange64(&g_exitAtMs, (LONG64)GetTickCount64());
        if ((C.fovSet || C.fovRestore) && cam == C.cam) E.setFov(cam, C.fovGame);   // before the game's own update
        turn_off(in.open ? "F5" : "Esc");
        return;
    }
    if (!in.open) return;
    if (!level || !cam) { logf("F5: no level / camera yet (level %p, camera %p)", level, cam); return; }
    // The game stops the level's timer itself while its menu is open (single player); starting there left the menu on screen.
    if (E.isTimerFrozen(level)) { logf("F5: the game is paused (its menu is open?): camera not started"); return; }
    fc::reloadSettings();   // the start values are set from them in the camera's first frame
    C.on = true;
    C.needInit = true;
    fc::P.visible = fc::K.panelOnStart != 0;
    logf("F5: camera on");
}

static void after_update(void* mgr, void* level, void* cam, bool focused, const fc::Controls& in) {
    if (C.on && C.needInit) {
        void* mgrCam = *(void**)((u8*)mgr + 0x50);
        logf("manager %p: its camera %p, the level's drawn camera %p%s", mgr, mgrCam, cam, mgrCam == cam ? "" : " (different)");
        if (!init_from(level, cam)) C.on = false;
        else {
            set_ui_hidden(level, true, "camera on");
            if (fc::K.pauseOnOpen) set_paused(level, true, "camera on, PauseOnOpen=1");
        }
        C.needInit = false;
    }
    if (C.on && (level != C.level || cam != C.cam)) turn_off(level != C.level ? "the level changed" : "the game switched camera");
    if (C.on) {
        float dt = frame_dt();
        if (focused) fc::panelPoll(in);
        move(dt, focused, in);
        write_view(cam);
    }
    find_game_window();
    if (g_hwnd && g_panelOk) {
        // The panel's window fallback must run on the window's thread; drawing into the frame works from any thread.
        bool sameThread = GetWindowThreadProcessId(g_hwnd, nullptr) == GetCurrentThreadId();
        if (!sameThread && (!fc::K.panelInFrame || fc::ov::O.status == fc::ov::Unavailable)) {
            logf("settings panel off: the camera tick isn't on the window's thread and the panel can't be drawn into the frame");
            g_panelOk = false;
        } else {
            fc::panelUpdate(g_hwnd, C.on);
        }
    }
}

static void mgr_post_update(void* mgr) {
    if (!InterlockedCompareExchange(&g_ready, 0, 0)) { g_origPostUpdate(mgr); return; }
    static void* first;
    if (!first) first = mgr;
    if (mgr != first) {   // only one manager drives the camera (a second one would move it twice a frame)
        static void* seen;
        if (seen != mgr) { seen = mgr; logf("another camera manager %p ticks (ours: %p): left alone", mgr, first); }
        g_origPostUpdate(mgr);
        return;
    }
    LONG64 n = InterlockedIncrement64(&g_ticks);
    InterlockedExchange64(&g_lastTickMs, (LONG64)GetTickCount64());
    if (n == 1) { g_tickThread = GetCurrentThreadId(); logf("camera manager %p ticking (thread %lu)", mgr, g_tickThread); }
    void* game = get_game();
    void* level = game ? E.getActiveLevel(game) : nullptr;
    void* cam = level ? E.getActiveCamera(level) : nullptr;
    if (cam && !*(void**)((u8*)cam + 8)) cam = nullptr;   // no engine object behind it
    bool focused = game_focused();
    fc::Controls in = fc::controls(C.on, focused, fc::P.visible);
    before_update(level, cam, focused, in);
    g_origPostUpdate(mgr);
    if (C.on || C.needInit) {   // the game's update may have changed the drawn camera
        level = game ? E.getActiveLevel(game) : nullptr;
        cam = level ? E.getActiveCamera(level) : nullptr;
        if (cam && !*(void**)((u8*)cam + 8)) cam = nullptr;
    }
    if (C.on && !cam) turn_off("no camera");
    after_update(mgr, level, cam, focused, in);
}

// ---- setup ----
template <class F> static bool get(HMODULE m, const char* name, F& out) {
    out = (F)GetProcAddress(m, name);
    if (!out) logf("engine export missing: %s", name);
    return out != nullptr;
}

static bool find_engine(HMODULE eng) {
    bool ok = true;
    ok &= get(eng, "?GetActiveLevel@IGame@@QEAAPEAVILevel@@XZ", E.getActiveLevel);
    ok &= get(eng, "?GetActiveCamera@ILevel@@QEBAPEAVIBaseCamera@@XZ", E.getActiveCamera);
    ok &= get(eng, "?FromForwardUpPos@IBaseCamera@@UEAAXAEBVvec3@@00@Z", E.fromForwardUpPos);
    ok &= get(eng, "?SetFOV@IBaseCamera@@QEAAXM@Z", E.setFov);
    ok &= get(eng, "?GetFOV@IBaseCamera@@QEAAMXZ", E.getFov);
    ok &= get(eng, "?GetClipNear@IBaseCamera@@QEAAMXZ", E.getNear);
    ok &= get(eng, "?GetClipFar@IBaseCamera@@QEAAMXZ", E.getFar);
    ok &= get(eng, "?GetInvCameraMatrix@IBaseCamera@@QEAAAEBVmtx34@@XZ", E.getInvMatrix);
    ok &= get(eng, "?TimersStop@IGame@@QEAAXXZ", E.timersStop);
    ok &= get(eng, "?TimersStart@IGame@@QEAAXXZ", E.timersStart);
    ok &= get(eng, "?IsTimerFrozen@ILevel@@QEBA_NXZ", E.isTimerFrozen);
    ok &= get(eng, "?ShowUIManager@ILevel@@QEAAX_N@Z", E.showUi);
    ok &= get(eng, "?IsUIManagerVisible@ILevel@@QEBA_NXZ", E.isUiVisible);
    u8* cg = (u8*)GetProcAddress(eng, "CreateGame");
    if (!cg) { logf("engine export missing: CreateGame"); return false; }
    u8* st = cg + CREATEGAME_STORE;
    if (st[0] == 0x48 && st[1] == 0x89 && st[2] == 0x05) {
        E.game = (void**)(st + 7 + *(int*)(st + 3));
    } else {
        // Another build: every `mov [rip+x], rax` in CreateGame's first bytes; v1.55 has two, both into the global.
        int n = 0;
        void** found = nullptr;
        for (int i = 0; i < 0x400; i++) {
            if (cg[i] != 0x48 || cg[i + 1] != 0x89 || cg[i + 2] != 0x05) continue;
            void** t = (void**)(cg + i + 7 + *(int*)(cg + i + 3));
            if (found && t != found) { logf("CreateGame: stores into more than one global: game object not found"); return false; }
            found = t;
            n++;
        }
        if (n < 2) { logf("CreateGame+0x%x not as expected (%02x %02x %02x), %d stores found: game object not found",
                          CREATEGAME_STORE, st[0], st[1], st[2], n); return false; }
        E.game = found;
    }
    // CreateGame ends with `mov rax, [global]; mov rax, [rax + off]` (returns the IGame): take off from there.
    E.igameOff = 0;
    for (int i = 0; i < 0x400 && !E.igameOff; i++) {
        if (cg[i] != 0x48 || cg[i + 1] != 0x8B || cg[i + 2] != 0x05) continue;
        if ((void**)(cg + i + 7 + *(int*)(cg + i + 3)) != E.game) continue;
        u8* n = cg + i + 7;
        if (n[0] == 0x48 && n[1] == 0x8B && n[2] == 0x80) E.igameOff = *(u32*)(n + 3);
    }
    if (!E.igameOff || E.igameOff > 0x10000) { logf("CreateGame: where it reads the game interface wasn't found: game object not found"); return false; }
    logf("game object global at engine+0x%llx, game interface at +0x%x of it", (u64)((u8*)E.game - (u8*)eng), E.igameOff);
    return ok;
}

// The vtable (this+0) of class `name` in a loaded module, from its RTTI: type descriptor ".?AV<name>@@", the complete
// object locator at offset 0 that names it, and the vtable slot just after the pointer to that locator.
static void** find_vtable(HMODULE mod, const char* name) {
    u8* b = (u8*)mod;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    char tdName[128];
    snprintf(tdName, sizeof tdName, ".?AV%s@@", name);
    size_t tl = strlen(tdName) + 1;
    auto readable = [&](u8* p, size_t n) {   // inside one section of the image
        for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
            u8* s = b + sec[i].VirtualAddress;
            if (p >= s && p + n <= s + sec[i].Misc.VirtualSize) return true;
        }
        return false;
    };
    for (int si = 0; si < nt->FileHeader.NumberOfSections; si++) {
        if (sec[si].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
        u8* s = b + sec[si].VirtualAddress;
        size_t n = sec[si].Misc.VirtualSize;
        for (size_t i = 0; i + tl <= n; i++) {
            if (s[i] != '.' || memcmp(s + i, tdName, tl)) continue;
            u32 tdRva = (u32)(s + i - 0x10 - b);              // type descriptor: vtable ptr, spare, then the name
            for (int sj = 0; sj < nt->FileHeader.NumberOfSections; sj++) {
                if (sec[sj].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
                u8* t = b + sec[sj].VirtualAddress;
                size_t m = sec[sj].Misc.VirtualSize;
                for (size_t k = 0; k + 24 <= m; k += 4) {
                    u32* col = (u32*)(t + k);                  // signature, offset, cd offset, td rva, chd rva, self rva
                    if (col[3] != tdRva || col[0] != 1 || col[1] != 0 || col[5] != (u32)((u8*)col - b)) continue;
                    // the vtable's -1 slot points at this locator
                    for (int sv = 0; sv < nt->FileHeader.NumberOfSections; sv++) {
                        if (sec[sv].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
                        u8* v = b + sec[sv].VirtualAddress;
                        size_t vn = sec[sv].Misc.VirtualSize;
                        for (size_t q = 0; q + 16 <= vn; q += 8)
                            if (*(u8**)(v + q) == (u8*)col && readable(v + q + 8, 8)) return (void**)(v + q + 8);
                    }
                }
            }
        }
    }
    return nullptr;
}

static bool hook_manager(HMODULE gm) {
    u8* g = (u8*)gm;
    void** vt = find_vtable(gm, "CameraManagerDI");
    if (!vt) { logf("CameraManagerDI's vtable not found (RTTI): not hooking"); return false; }
    void** slot = vt + MGR_SLOT;
    u8* fn = (u8*)*slot;
    logf("CameraManagerDI vtable at game+0x%llx, slot %u -> game+0x%llx", (u64)((u8*)vt - g), MGR_SLOT, (u64)(fn - g));
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g + ((IMAGE_DOS_HEADER*)g)->e_lfanew);
    if (fn < g || fn + sizeof kPostUpdateBytes > g + nt->OptionalHeader.SizeOfImage) {
        logf("CameraManagerDI's slot %u points outside the game DLL (%p): not hooking", MGR_SLOT, fn);
        return false;
    }
    if (memcmp(fn, kPostUpdateBytes, sizeof kPostUpdateBytes)) {
        logf("CameraManagerDI::OnPostUpdate not as expected: %02x %02x %02x %02x: not hooking", fn[0], fn[1], fn[2], fn[3]);
        return false;
    }
    g_origPostUpdate = (VoidFn)fn;
    bool ok = patchSlot(slot, (void*)&mgr_post_update);
    logf("camera manager's OnPostUpdate (vtable slot %u) hooked: %s", MGR_SLOT, ok ? "ok" : "FAILED");
    return ok;
}

static DWORD WINAPI worker(void*) {
    HMODULE gm = nullptr, eng = nullptr;
    for (int i = 0; i < 1200 && !(gm && eng); i++) {
        gm = GetModuleHandleA("gamedll_x64_rwdi.dll");
        eng = GetModuleHandleA("engine_x64_rwdi.dll");
        if (!(gm && eng)) Sleep(50);
    }
    if (!gm || !eng) { logf("game DLL / engine not loaded after 60 s: camera off for this session"); return 0; }
    fc::loadSettings("DyingLight", kSettings, kSettingCount);
    fc::pad::start();
    panel_setup();
    if (!find_engine(eng) || !hook_manager(gm)) { logf("this build of Dying Light differs where the camera hooks in: camera off"); return 0; }
    InterlockedExchange(&g_ready, 1);
    // Watcher: if pausing stops the tick, F6 / F5 / Esc still resume the game from here.
    fc::Press w6, w5, wEsc;
    for (;;) {
        Sleep(20);
        bool stale = GetTickCount64() - (u64)InterlockedCompareExchange64(&g_lastTickMs, 0, 0) > 300;
        bool focused = game_focused();
        bool k6 = w6(fc::K.pause, focused), k5 = w5(fc::K.open, focused), kE = wEsc(fc::K.exit, focused);
        if (C.on && C.pausedByUs && stale && (k6 || k5 || kE)) {
            logf("the camera tick stopped while paused: resuming from the watcher");
            set_paused(C.level, false, "watcher");
        }
    }
}

// ---- stand-in xinput1_3.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog("DyingLight");
    logf("---- viewpoint-freecam %s xinput1_3.dll build %d loaded (common code v%d)", "DyingLight", BUILD, FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    // The engine imports us, so it is mapped (and its imports bound) but hasn't run yet: point its GetProcAddress
    // import at ours before it looks up DirectInput8Create.
    HMODULE eng = GetModuleHandleA("engine_x64_rwdi.dll");
    void* old = eng ? patch_import(eng, "KERNEL32.dll", "GetProcAddress", (void*)&engineGetProcAddress) : nullptr;
    logf("engine %p: GetProcAddress import %s", eng, old ? "hooked" : "NOT hooked (keys and mouse will reach the game)");
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
