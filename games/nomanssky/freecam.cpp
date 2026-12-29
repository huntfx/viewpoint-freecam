// No Man's Sky: viewpoint-freecam free camera. Stand-in xinput9_1_0.dll (same scheme as games/redout).
//
// Loaded as xinput9_1_0.dll next to the game's exe (install.ps1 puts it there; the game imports that Windows DLL,
// and Windows looks in the exe's folder first). Every export jumps to the original (stubs from
// proxies/xinput9_1_0/, fc_proxy.h), so controllers work as normal.
//
// How it works (addresses for the 2026-12-21 exe):
//  - cGcCameraManager's constructor stores `this` in a global (pattern MGR_PATTERN). A background thread
//    waits for it, checks the object's RTTI name, then gives the object a copy of its vtable whose
//    slot +0x10 (per-frame update) goes through freecam_update_thunk (hook.asm) -> freecam_on_frame.
//    So all camera calls below run on the game thread, inside the camera manager's own update.
//  - The game's "detached debug camera" mode (manager+0x3FB0 = 1, applied by manager vtable +0xE8) keeps the
//    game camera with the player and draws the view from a second camera state (manager+0x230). While it is on,
//    the manager's update calls the fly camera behaviour (manager+0x5E0) as update(fly, dt, state) through the
//    behaviour's vtable +0x20. The fly behaviour also gets a copied vtable: that slot goes to fly_update below,
//    which either moves the state itself (F5, our controls) or calls the game's own fly update (Ctrl+F5).
//  - Camera state (0x100 bytes): rows right / up / at at +0x00 / +0x10 / +0x20, position = +0x30 + +0x40 (two
//    parts added), the same five rows again at +0x50 (written together), last frame's copy at +0xA0,
//    +0xF0 float (field of view, inferred) + byte +0xF8 set with it (0x142E18C60).
//  - World origin: the fly camera keeps a copy of manager+0x40 and shifts its position by (old - new) when it
//    changes (floating origin). fly_update does the same with our position.
//  - Mouse: the game's keyboard / mouse device (input manager + 0x5B0) keeps analog axes as floats at +0x1E8;
//    the fly camera's look reads axes 0x0A / 0x0B.
//  - The game draws with Vulkan, so the Tab panel goes into its frames through fc_overlay_vk.h's layer (set up in
//    DllMain, before the game makes its Vulkan instance).
//  - FreeRotation (shared setting; this game's default 1, as before): 0 = level turning about the planet's up at the
//    camera (normalize(camera - planet centre)) while the camera is inside a planet's atmosphere: the nearest planet in
//    the game's planet table (PLANETS_PATTERN) with distance from its centre < radius + AtmosphereHeight. Elsewhere
//    (space) turning stays free.
// Settings: %APPDATA%\viewpoint-freecam\settings.ini + NoMansSky.ini; log: %LOCALAPPDATA%\viewpoint-freecam\logs\NoMansSky.log
// (common/viewpoint-freecam/fc_settings.h, fc_log.h).
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "proxies/xinput9_1_0/stub_names.h"
#include "freecam_common.h"   // common/viewpoint-freecam: log, settings files, key helpers
#include "fc_overlay_vk.h"    // the settings panel drawn into the game's Vulkan frames (a layer of this process)
using fc::logf;

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

extern "C" void* g_real[];
extern "C" void* g_orig_update = nullptr;
extern "C" void freecam_update_thunk();

static const int BUILD = 37;

// ---- patterns (all unique in .text of the 2026-12-21 exe) ----
// cGcCameraManager ctor: movups [rdi+0A40h],xmm0 ; mov [g_cameraManager],rdi ; movaps xmm1,...
static const char MGR_PATTERN[] = "0F 11 87 40 0A 00 00 48 89 3D ?? ?? ?? ?? 0F 28 0D";
// cGcCameraBehaviourFly update: cmp dword ptr [appState],5 ; movdqa xmm13,...  (logged only)
static const char STATE_PATTERN[] = "83 3D ?? ?? ?? ?? 05 66 44 0F 6F 2D";
// "Is the HUD hidden" getter (0x14093DBF0): cmp byte ptr [rax+4Ch],0 ; jne ; mov rax,[app] ; movzx eax,byte ptr
// [rax+HUDHidden] ; ret. HUDHidden = the user setting cGcUserSettingsData.HUDHidden (options menu HUD choice "hidden";
// settings at app+0x307C68, field +0x6D68). The settings save clears it before writing, so it never reaches the save.
static const char HUD_PATTERN[] = "80 78 4C 00 75 0F 48 8B 05 ?? ?? ?? ?? 0F B6 80 ?? ?? ?? ?? C3";
// expected start of manager vtable +0xE8 (apply debug camera mode); the disp32 after it is the mode offset
// The game's planet table: an object passed as `this` to a position query (lea rcx,[table] in two copies of the same
// code, both the same address: exe+0x724A030 in the 2026-12-21 exe). From +0x10, 0x30-byte slots per planet of the
// current system: centre (3 floats, the same coordinates as the camera's absolute position), +0x10 radius. Unused
// slots have radius 0. Live reads 2026-12-24: 6 planets; the one the player stood on had radius 130,048 with the
// player 130,050..130,280 from its centre; the other five read 98,304 (real or a placeholder until loaded: unchecked).
static const char PLANETS_PATTERN[] = "4C 8D 44 24 20 41 B9 03 00 00 00 48 8D 54 24 40 48 8D 0D ?? ?? ?? ?? 0F 10 88 C0 03 00 00";
const int PLANET_SLOTS = 16, PLANET_STRIDE = 0x30;
static const u8 APPLY_START[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x44, 0x8B, 0x81};
// at apply+0x99: mov rcx,[inputManager]
static const int APPLY_INPUT_AT = 0x99;

const int SLOT_UPDATE = 0x10, SLOT_APPLY = 0xE8;
const int FLY_SLOT_UPDATE = 0x20;
const int OFF_ORIGIN = 0x40, OFF_ACTIVE_BITS = 0x128, OFF_GAME_STATE = 0x130, OFF_DEBUG_STATE = 0x230;
const int OFF_DETACHED = 0x330, OFF_FLY = 0x5E0;
const int OFF_INPUT_DEVICE = 0x5B0, OFF_AXES = 0x1E8, AXIS_MOUSE_X = 0x0A, AXIS_MOUSE_Y = 0x0B;
const int ST_FOV = 0xF0, ST_FOV_SET = 0xF8;
const char* MGR_RTTI = ".?AVcGcCameraManager@@";
const char* FLY_RTTI = ".?AVcGcCameraBehaviourFly@@";

// Which way the camera looks along the state's "at" row (row 2): forward = kAtSign * at. -1 is a guess
// (OpenGL-style); Ctrl+F5 logs how the game's own fly camera moves, which settles it.
static float kAtSign = -1.0f;

static u8* g_base;
static void** g_mgrGlobal;
static u8* g_planets;   // PLANETS_PATTERN
static volatile int* g_appState;
static void** g_inputGlobal;
static void** g_appGlobal;   // application object pointer (HUD_PATTERN)
static int g_offHudHidden;   // app+0x30E9D0 in this build
static int g_offMode;  // 0x3FB0 in this build
static void** g_newVtable;
static void** g_flyVtable;
typedef void (*FlyUpdateFn)(void* fly, float dt, u8* state);
static FlyUpdateFn g_origFlyUpdate;

// ---- settings (NoMansSky.ini) ----
static struct {
    float speed = 50.0f;   // metres a second
    float atmosphere = 1276.0f;   // height above a planet's radius where level turning stops (game: AtmosphereEndHeight)
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
    {"Camera", "AtmosphereHeight", fc::ST_FLOAT, &S.atmosphere, 0,
     "With FreeRotation=0: turning stays level (about the planet's up) up to this height above a planet's surface\n"
     "radius, and is free above it (space). 1276 = the game's own top of the atmosphere on normal planets\n"
     "(AtmosphereEndHeight; gas giants: 2476)."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static decltype(S) g_iniS;   // as read from the ini (the panel's R puts these back)

static u8* find_pattern(u8* start, size_t size, const char* pat, bool first = false) {
    int bytes[128], n = 0;
    for (const char* p = pat; *p;) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (p[0] == '?') { bytes[n++] = -1; p += 2; }
        else { bytes[n++] = (int)strtoul(p, nullptr, 16); p += 2; }
    }
    u8* hit = nullptr;
    for (size_t i = 0; i + n <= size; i++) {
        int k = 0;
        while (k < n && (bytes[k] < 0 || start[i + k] == bytes[k])) k++;
        if (k == n) {
            if (first) return start + i;
            if (hit) return (u8*)1;  // not unique
            hit = start + i;
        }
    }
    return hit;
}

static u8* rip_target(u8* insn, int dispOff, int len) { return insn + len + *(int*)(insn + dispOff); }

// The planet table from PLANETS_PATTERN: the pattern is in two copies of the same code, so every hit must give the
// same address.
static u8* find_planets(u8* t, size_t n) {
    u8* table = nullptr;
    for (size_t at = 0; at < n;) {
        u8* hit = find_pattern(t + at, n - at, PLANETS_PATTERN, true);
        if (!hit) break;
        u8* tgt = rip_target(hit + 16, 3, 7);
        if (table && tgt != table) return nullptr;
        table = tgt;
        at = (size_t)(hit - t) + 1;
    }
    return table;
}

static bool find_code() {
    g_base = (u8*)GetModuleHandleW(nullptr);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (memcmp(s->Name, ".text", 5) != 0) continue;
        u8* t = g_base + s->VirtualAddress;
        size_t n = s->Misc.VirtualSize;
        u8* a = find_pattern(t, n, MGR_PATTERN);
        u8* b = find_pattern(t, n, STATE_PATTERN);
        u8* h = find_pattern(t, n, HUD_PATTERN);
        logf("patterns: manager %p, app state %p, HUD hidden %p (1 = not unique)", a, b, h);
        if (h && h != (u8*)1) {
            g_appGlobal = (void**)rip_target(h + 6, 3, 7);
            g_offHudHidden = *(int*)(h + 0x10);
            logf("HUD hidden setting at app+0x%x (app global exe+0x%llx)", g_offHudHidden, (u64)((u8*)g_appGlobal - g_base));
        } else {
            logf("HUD setting not found: the HUD stays on");
        }
        g_planets = find_planets(t, n);
        if (g_planets) logf("planet table exe+0x%llx", (u64)(g_planets - g_base));
        else logf("planet table not found: FreeRotation=0 stays free");
        if (!a || a == (u8*)1) return false;
        g_mgrGlobal = (void**)rip_target(a + 7, 3, 7);
        if (b && b != (u8*)1) g_appState = (volatile int*)rip_target(b, 2, 7);
        logf("manager global exe+0x%llx", (u64)((u8*)g_mgrGlobal - g_base));
        return true;
    }
    logf("no .text section");
    return false;
}

static const char* rtti_name(void* obj) {
    __try {
        void** vt = *(void***)obj;
        u8* col = (u8*)vt[-1];
        u32 tdRva = *(u32*)(col + 12);
        return (const char*)(g_base + tdRva + 0x10);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

template <typename F> static F vfn(void* obj, int slot) { return (F)(*(void***)obj)[slot / 8]; }

// ---- small vector maths ----
struct V3 { double x, y, z; };
static V3 v3(const float* p) { return {p[0], p[1], p[2]}; }
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
static double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V3 norm(V3 a) { double l = sqrt(dot(a, a)); return l > 1e-12 ? a * (1.0 / l) : a; }
static void put(float* p, V3 a) { p[0] = (float)a.x; p[1] = (float)a.y; p[2] = (float)a.z; }
static const V3 kWorldUp = {0, 1, 0};  // the game's fly camera uses (0, 1, 0) as its up (constant 0x144C09520)
static const double kRad = 3.14159265358979 / 180.0;

// ---- camera ----
static struct {
    bool on;            // our camera (F5) is on
    bool gameFly;       // the game's own fly camera (Ctrl+F5) is on
    bool needInit;      // take the start view from the state on the next fly update
    V3 pos;             // absolute position (state +0x30 + +0x40)
    // The view's own directions (forward = kAtSign * at row, right row, up row = at x right). Mouse / arrows / Q / E
    // turn them about the camera's own axes (six degrees of freedom: no fixed "up", as in a spaceship).
    V3 F, R, Up;
    // FreeRotation=0 (level): view direction + roll (degrees, up towards right, E = +) against the planet's up W,
    // which follows the camera; F / R / Up are built from them each update.
    bool lvl;
    V3 fwdL, Wprev;
    double roll;
    int planet;         // slot in the planet table whose atmosphere the camera is in; -1 = none (free); -2 = not yet known
    float speed;
    float fov;          // degrees; only written once Z / X or the panel changes it
    bool fovSet;
    float gameFov;      // the state's value when the camera went on
    bool fovRestore;    // write gameFov back once (panel R)
    float w[4];         // w components of the first four rows at the start
    LARGE_INTEGER last;
    volatile LONG wheel;  // WHEEL_DELTA units, from the window procedure
    volatile LONG mx, my; // mouse counts, same
    bool hudOurs;         // we set the game's HUDHidden setting (put back when the camera goes off)
    u8 hudOld;
} C;

static float axis(int i) {
    u8* im = g_inputGlobal ? (u8*)*g_inputGlobal : nullptr;
    if (!im) return 0;
    return *(float*)(im + OFF_INPUT_DEVICE + OFF_AXES + 4 * i);
}

static bool game_focused() {
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

// ---- mouse wheel: subclass the game's window ----
static HWND g_hwnd;
static WNDPROC g_origProc;
static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEWHEEL && C.on) {
        InterlockedAdd(&C.wheel, GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    }
    if (msg == WM_INPUT && C.on) {   // the game asked for these; they still go on to it
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            InterlockedAdd(&C.mx, ri.data.mouse.lLastX);
            InterlockedAdd(&C.my, ri.data.mouse.lLastY);
        }
    }
    // Camera keys don't reach the game while the camera is on (key-up still passes, so nothing sticks).
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && C.on) {
        switch (wp) {
        case 'W': case 'A': case 'S': case 'D': case 'Q': case 'E': case 'Z': case 'X': case 'R':
        case VK_SPACE: case VK_CONTROL: case VK_SHIFT: case VK_MENU:
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_F9:
            return 0;
        }
        if ((int)wp == fc::K.panel) return 0;
    }
    return CallWindowProcW(g_origProc, h, msg, wp, lp);
}
static BOOL CALLBACK find_window(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r;
    GetClientRect(h, &r);
    if (r.right - r.left < 320) return TRUE;
    g_hwnd = h;
    return FALSE;
}
static void hook_window() {
    if (g_origProc) return;
    EnumWindows(find_window, 0);
    if (!g_hwnd) { logf("game window not found: no mouse wheel speed"); return; }
    g_origProc = (WNDPROC)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)wnd_proc);
    char cls[64] = "";
    GetClassNameA(g_hwnd, cls, sizeof cls);
    logf("game window %p (class %s) subclassed for the mouse wheel: %s", g_hwnd, cls, g_origProc ? "ok" : "failed");
}

// ---- logging helpers ----
static void log_floats(const char* name, const u8* p, int bytes) {
    for (int o = 0; o < bytes; o += 16) {
        const float* f = (const float*)(p + o);
        const u32* u = (const u32*)(p + o);
        logf("  %s+0x%03x: %12.5g %12.5g %12.5g %12.5g   (%08x %08x %08x %08x)", name, o, f[0], f[1], f[2], f[3],
             u[0], u[1], u[2], u[3]);
    }
}

// Planet-up search (F9): unit vectors in the application object (the camera manager sits at app+0x92CE40, app size
// 0x986A30, 2026-12-21 exe) that are at right angles to the game camera's right row and roughly along its up row.
// On foot the game camera is level, so the planet's up is one of them; two F9 presses at different places on a
// planet show which offset keeps matching.
const u64 APP_TO_MGR = 0x92CE40, APP_SIZE = 0x986A30;
// The planet's up at the player (F9 searches only): the same unit vector is kept in ~17 places in the application
// object (F9 scan, 2026-12-24, on foot); this is one of them (16-byte aligned). Build 17's level mode used it with a
// planet centre copy at app+0x57AAE0, which stayed on the first planet; build 18 reads the planet table instead.
const u64 APP_PLANET_UP = 0x57A820;
static int scan_up(u8* app, V3 right, V3 up, u32* offs, float (*vals)[3], int maxN) {
    int n = 0;
    __try {
        for (u64 o = 0; o + 16 <= APP_SIZE && n < maxN; o += 4) {
            const float* f = (const float*)(app + o);
            if (!(f[0] == f[0]) || !(f[1] == f[1]) || !(f[2] == f[2])) continue;
            double l = (double)f[0] * f[0] + (double)f[1] * f[1] + (double)f[2] * f[2];
            if (l < 0.998 || l > 1.002) continue;
            V3 v = {f[0], f[1], f[2]};
            if (fabs(dot(v, right)) > 0.02 || dot(v, up) < 0.3) continue;
            offs[n] = (u32)o; vals[n][0] = f[0]; vals[n][1] = f[1]; vals[n][2] = f[2]; n++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = -1 - n;
    }
    return n;
}

// Planet-centre search (F9): positions X in the application object with the player straight "up" from them:
// normalize(P - X) = planet up, P = the game camera's absolute position (close enough to the player's on foot:
// tolerance 0.5 degrees, distance 100 m .. 10,000 km). Floats (4-aligned) and doubles (8-aligned).
static int scan_centre(u8* app, V3 P, V3 U, u32* offs, double (*vals)[4], int maxN) {
    int n = 0;
    __try {
        for (u64 o = 0; o + 24 <= APP_SIZE && n < maxN; o += 4) {
            for (int dbl = 0; dbl < 2; dbl++) {
                if (dbl && (o & 7)) continue;
                V3 X;
                if (dbl) { const double* d = (const double*)(app + o); X = {d[0], d[1], d[2]}; }
                else { const float* f = (const float*)(app + o); X = {f[0], f[1], f[2]}; }
                if (!(X.x == X.x) || !(X.y == X.y) || !(X.z == X.z)) continue;
                V3 d = P - X;
                double l = sqrt(dot(d, d));
                if (l < 100 || l > 1e7 || dot(d, U) < l * 0.99996) continue;
                offs[n] = (u32)o | (dbl ? 0x80000000u : 0);
                vals[n][0] = X.x; vals[n][1] = X.y; vals[n][2] = X.z; vals[n][3] = l;
                if (++n >= maxN) break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = -1 - n;
    }
    return n;
}

static void log_planets();
static void dump(u8* m) {
    logf("---- F9 dump: mode %d, detached %d, our camera %d, game fly camera %d, active cameras 0x%08x",
         *(int*)(m + g_offMode), m[OFF_DETACHED], C.on, C.gameFly, *(u32*)(m + OFF_ACTIVE_BITS));
    log_floats("origin (mgr+0x40)", m + OFF_ORIGIN, 16);
    log_floats("game state", m + OFF_GAME_STATE, 0x100);
    log_floats("debug state", m + OFF_DEBUG_STATE, 0x100);
    log_floats("fly", m + OFF_FLY, 0x200);
    u8* im = g_inputGlobal ? (u8*)*g_inputGlobal : nullptr;
    if (im) log_floats("input axes", im + OFF_INPUT_DEVICE + OFF_AXES, 0x80);
    if (C.on) logf("our camera: pos %.3f %.3f %.3f, forward %.4f %.4f %.4f, up %.4f %.4f %.4f, speed %.2f, fov %.2f (%s)",
                   C.pos.x, C.pos.y, C.pos.z, C.F.x, C.F.y, C.F.z, C.Up.x, C.Up.y, C.Up.z, C.speed, C.fov,
                   C.fovSet ? "ours" : "game's");

    u8* gs = m + OFF_GAME_STATE;
    V3 right = norm(v3((float*)gs)), up = norm(v3((float*)(gs + 0x10)));
    static u32 offs[400];
    static float vals[400][3];
    int n = scan_up(m - APP_TO_MGR, right, up, offs, vals, 400);
    bool fault = n < 0;
    if (fault) n = -1 - n;
    logf("planet table (exe+0x%llx):", g_planets ? (u64)(g_planets - g_base) : 0);
    log_planets();
    logf("planet-up search: game camera right %.4f %.4f %.4f, up %.4f %.4f %.4f; %d unit vectors at right angles to right%s",
         right.x, right.y, right.z, up.x, up.y, up.z, n, fault ? " (stopped at an unreadable address)" : "");
    for (int i = 0; i < n; i++)
        logf("  app+0x%06x (%s+0x%x): %.5f %.5f %.5f  (. up row %.4f)", offs[i],
             offs[i] >= APP_TO_MGR && offs[i] < APP_TO_MGR + 0x4000 ? "manager" : "app",
             offs[i] >= APP_TO_MGR && offs[i] < APP_TO_MGR + 0x4000 ? (u32)(offs[i] - APP_TO_MGR) : offs[i],
             vals[i][0], vals[i][1], vals[i][2], dot({vals[i][0], vals[i][1], vals[i][2]}, up));

    const float* pu = (const float*)(m - APP_TO_MGR + APP_PLANET_UP);
    V3 U = {pu[0], pu[1], pu[2]};
    V3 P = v3((float*)(gs + 0x30)) + v3((float*)(gs + 0x40));
    static u32 coffs[200];
    static double cvals[200][4];
    int cn = scan_centre(m - APP_TO_MGR, P, U, coffs, cvals, 200);
    fault = cn < 0;
    if (fault) cn = -1 - cn;
    logf("planet-centre search: game camera at %.2f %.2f %.2f, planet up (app+0x%llx) %.5f %.5f %.5f; %d candidates%s",
         P.x, P.y, P.z, APP_PLANET_UP, U.x, U.y, U.z, cn, fault ? " (stopped at an unreadable address)" : "");
    for (int i = 0; i < cn; i++)
        logf("  app+0x%06x %s: %.3f %.3f %.3f  (distance %.2f)", coffs[i] & 0x7FFFFFFF,
             coffs[i] & 0x80000000u ? "doubles" : "floats", cvals[i][0], cvals[i][1], cvals[i][2], cvals[i][3]);
}

// ---- Ctrl+F5: the game's fly camera, with a log of how it moves (to check kAtSign and the mouse axes) ----
static struct {
    V3 pos, at;
    bool have;
    V3 dPos, dAt;
    double ax, ay;
    int keys;
    DWORD next;
} CALIB;

static void calibrate(u8* st) {
    V3 pos = v3((float*)(st + 0x30)) + v3((float*)(st + 0x40));
    V3 r0 = norm(v3((float*)st)), r1 = norm(v3((float*)(st + 0x10))), at = norm(v3((float*)(st + 0x20)));
    if (CALIB.have) {
        CALIB.dPos = CALIB.dPos + (pos - CALIB.pos);
        CALIB.dAt = CALIB.dAt + (at - CALIB.at);
    }
    CALIB.pos = pos; CALIB.at = at; CALIB.have = true;
    CALIB.ax += axis(AXIS_MOUSE_X); CALIB.ay += axis(AXIS_MOUSE_Y);
    int k = (fc::down('W') << 0) | (fc::down('S') << 1) | (fc::down('A') << 2) | (fc::down('D') << 3) |
            (fc::down('E') << 4) | (fc::down('Q') << 5);
    CALIB.keys |= k;
    DWORD now = GetTickCount();
    if (now - CALIB.next < 0x80000000u) {
        if (CALIB.keys || CALIB.ax != 0 || CALIB.ay != 0) {
            double d = sqrt(dot(CALIB.dPos, CALIB.dPos));
            logf("game fly camera, last 0.25 s: keys %s%s%s%s%s%s moved %.3f: along right %+.3f up %+.3f at %+.3f; "
                 "mouse axes x %+.4f y %+.4f; look turned: towards right %+.4f, towards up %+.4f",
                 CALIB.keys & 1 ? "W" : "", CALIB.keys & 2 ? "S" : "", CALIB.keys & 4 ? "A" : "", CALIB.keys & 8 ? "D" : "",
                 CALIB.keys & 16 ? "E" : "", CALIB.keys & 32 ? "Q" : "", d, dot(CALIB.dPos, r0), dot(CALIB.dPos, r1),
                 dot(CALIB.dPos, at), CALIB.ax, CALIB.ay, dot(CALIB.dAt, r0), dot(CALIB.dAt, r1));
        }
        CALIB.dPos = CALIB.dAt = {0, 0, 0};
        CALIB.ax = CALIB.ay = 0;
        CALIB.keys = 0;
        CALIB.next = now + 250;
    }
}

// ---- our camera ----
// Turn the camera in the plane of two of its own directions: a goes towards b by deg degrees (b goes towards -a).
static void turn(V3& a, V3& b, double deg) {
    double c = cos(deg * kRad), s = sin(deg * kRad);
    V3 na = a * c + b * s, nb = b * c - a * s;
    a = na; b = nb;
}
// Keep the three directions at right angles and of length 1 (rounding builds up over many small turns).
static void tidy() {
    C.F = norm(C.F);
    C.R = norm(C.R - C.F * dot(C.R, C.F));
    C.Up = cross(norm(C.F * kAtSign), C.R);   // up row = at x right, as in the game's own state
}

// ---- FreeRotation=0: level turning about the planet's up ----
// The planet whose atmosphere the camera is in: the one in the game's planet table with the lowest height above its
// radius, if that is below AtmosphereHeight (50 units more to leave the planet it is already on, so the edge doesn't
// flicker). W = the up at the camera there. Returns the planet's slot, or -1 (space, no table, unreadable).
// g_nearH / g_nearR / g_nearI: height above the radius, radius and slot of the nearest planet (for the log).
static double g_nearH, g_nearR;
static int g_nearI = -1;
static int planet_up(V3 camPos, V3* W) {
    g_nearI = -1;
    if (!g_planets) return -1;
    __try {
        int best = -1;
        double bestH = 0;
        V3 bestD = {0, 0, 0};
        for (int i = 0; i < PLANET_SLOTS; i++) {
            const float* e = (const float*)(g_planets + 0x10 + i * PLANET_STRIDE);
            double r = e[4];
            if (!(r > 1000 && r < 1e7)) continue;
            V3 c = {e[0], e[1], e[2]};
            if (!(c.x == c.x && c.y == c.y && c.z == c.z)) continue;
            V3 d = camPos - c;
            double h = sqrt(dot(d, d)) - r;
            if (g_nearI < 0 || h < g_nearH) { g_nearI = i; g_nearH = h; g_nearR = r; }
            if (h < S.atmosphere + (i == C.planet ? 50 : 0) && (best < 0 || h < bestH)) { best = i; bestH = h; bestD = d; }
        }
        if (best < 0 || dot(bestD, bestD) < 1) return -1;
        *W = norm(bestD);
        return best;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static void log_planets() {
    if (!g_planets) { logf("planet table: not found"); return; }
    __try {
        for (int i = 0; i < PLANET_SLOTS; i++) {
            const float* e = (const float*)(g_planets + 0x10 + i * PLANET_STRIDE);
            if (!(e[4] > 0)) continue;
            V3 d = C.pos - V3{e[0], e[1], e[2]};
            logf("  planet %d: centre %.0f %.0f %.0f, radius %.1f, +0x0C %.3f, +0x14 %.3f; camera height %.1f", i,
                 e[0], e[1], e[2], e[4], e[3], e[5], sqrt(dot(d, d)) - e[4]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("  planet table unreadable");
    }
}
static V3 lvl_up(V3 f, V3 W) { return norm(W - f * dot(f, W)); }
static V3 lvl_right(V3 f, V3 un) { return norm(cross(un, f * kAtSign)); }   // up row = at x right, so right = up x at
// v turned by the rotation that takes unit A to unit B (about A x B).
static V3 rotate_between(V3 v, V3 A, V3 B) {
    V3 k = cross(A, B);
    double s = sqrt(dot(k, k)), c = dot(A, B);
    if (s < 1e-12) return v;
    k = k * (1.0 / s);
    return v * c + cross(k, v) * s + k * (dot(k, v) * (1 - c));
}
// Level state from the current view (F / R / Up); within 1 degree of straight up / down, tipped back to 89 degrees.
// A view past 90 degrees of roll comes back upright: turning keeps the roll, so it would stay upside down.
static void lvl_enter(V3 W) {
    V3 f = C.F;
    double fw = dot(f, W);
    if (fabs(fw) > cos(1.0 * kRad)) {
        double sg = fw > 0 ? 1 : -1;
        V3 h = norm((C.Up - W * dot(C.Up, W)) * -sg);   // looking up, the top of the screen points back
        f = norm(h * cos(89 * kRad) + W * (sg * sin(89 * kRad)));
        C.roll = 0;
    } else {
        V3 un = lvl_up(f, W), rn = lvl_right(f, un);
        C.roll = fc::uprightRoll(atan2(dot(C.Up, rn), dot(C.Up, un)) / kRad);
    }
    C.fwdL = f;
}

static void init_from_state(u8* m, u8* st) {
    V3 r0 = v3((float*)st), r1 = norm(v3((float*)(st + 0x10))), at = v3((float*)(st + 0x20));
    C.F = at * kAtSign;
    C.R = r0;
    tidy();
    C.lvl = false;
    C.planet = -2;
    double match = dot(C.Up, r1);   // should be 1: the start view is the game's
    for (int r = 0; r < 4; r++) C.w[r] = ((float*)(st + 0x10 * r))[3];
    C.pos = v3((float*)(st + 0x30)) + v3((float*)(st + 0x40));
    C.fov = C.gameFov = *(float*)(st + ST_FOV);
    C.fovSet = C.fovRestore = false;
    QueryPerformanceCounter(&C.last);
    InterlockedExchange(&C.wheel, 0);
    float* o = (float*)(m + OFF_ORIGIN);
    logf("camera on: pos %.3f %.3f %.3f (second part %.3f %.3f %.3f, origin %.3f %.3f %.3f), forward %.4f %.4f %.4f, "
         "up %.4f %.4f %.4f (up row match %.6f), state fov %.4f, speed %.2f",
         C.pos.x, C.pos.y, C.pos.z, ((float*)(st + 0x40))[0], ((float*)(st + 0x40))[1], ((float*)(st + 0x40))[2],
         o[0], o[1], o[2], C.F.x, C.F.y, C.F.z, C.Up.x, C.Up.y, C.Up.z, match, C.fov, C.speed);
    log_planets();
}

static void write_state(u8* m, u8* st) {
    V3 at = C.F * kAtSign, right = C.R, up = C.Up;
    // Position: second part = the current world origin (manager+0x40, as in the game camera's state), first part =
    // the rest. Keeping the start value there made the view jump between two places every frame (build 5).
    const float* o = (const float*)(m + OFF_ORIGIN);
    float rows[5][4];
    put(rows[0], right); put(rows[1], up); put(rows[2], at);
    put(rows[3], C.pos - v3(o));
    for (int r = 0; r < 4; r++) rows[r][3] = C.w[r];
    memcpy(rows[4], o, 16);
    memmove(st + 0xA0, st + 0x50, 0x50);   // last frame's copy, as the game's fly camera does
    memcpy(st + 0x50, rows, 0x50);
    memcpy(st, rows, 0x50);
    // The fly object's own copies of the view (they stayed at the start spot in build 5, while the view moved):
    // +0x30..+0x60 rows + absolute position (what the apply function writes), +0x70..+0xB0 rows + local position +
    // origin cell (what OnActivate 0x140668830 writes, and what fly vtable +0x40 reads), +0x130..+0x170 the same again.
    u8* fly = m + OFF_FLY;
    memcpy(fly + 0x30, rows, 0x30);
    float absPos[4];
    put(absPos, C.pos);
    absPos[3] = rows[3][3] + rows[4][3];
    memcpy(fly + 0x60, absPos, 16);
    memcpy(fly + 0x70, rows, 0x50);
    memcpy(fly + 0x130, rows, 0x50);
    if (C.fovSet || C.fovRestore) {
        *(float*)(st + ST_FOV) = C.fovSet ? C.fov : C.gameFov;
        st[ST_FOV_SET] = 1;
        C.fovRestore = false;
    }
}

static fc::Controls g_in;   // this frame's keys and controller (freecam_on_frame); the update below can run twice on it
static int g_axisLogs;
// Mouse counts since the last call (+ = right / down), from the window's raw input. Until some have come, from the game's
// own axes (+x = right, +y = up), whose scale isn't known in counts: kAxisCounts keeps 5 degrees a unit at the default
// MouseSensitivity, close to the game's fly camera (about 5.6).
constexpr float kAxisCounts = 50.0f;
static void mouse_counts(float dt, float* dx, float* dy) {
    static bool raw;
    LONG rx = InterlockedExchange(&C.mx, 0), ry = InterlockedExchange(&C.my, 0);
    float ax = axis(AXIS_MOUSE_X), ay = axis(AXIS_MOUSE_Y);
    if ((rx || ry || fabsf(ax) > 1e-4f || fabsf(ay) > 1e-4f) && g_axisLogs < 40) {
        g_axisLogs++;
        logf("mouse: %+ld %+ld counts, game's axes %+.4f %+.4f (dt %.4f)", rx, ry, ax, ay, dt);
    }
    if (!raw && (rx || ry)) { raw = true; logf("mouse look from raw input"); }
    if (raw) { *dx = (float)rx; *dy = (float)ry; }
    else { *dx = ax * kAxisCounts; *dy = -ay * kAxisCounts; }
}
static void own_update(u8* m, u8* st) {
    if (C.needInit) { init_from_state(m, st); C.needInit = false; }

    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
    C.last = now;
    if (dt > 0.1f) dt = 0.1f;

    LONG wheel = InterlockedExchange(&C.wheel, 0);
    if (wheel) {
        C.speed = fc::wheelSpeed(C.speed, (float)wheel / WHEEL_DELTA, fc::K.wheelStep);
        logf("speed %.2f m/s", C.speed);
    }

    if (game_focused()) {
        const fc::Controls& in = g_in;
        float mx, my;
        mouse_counts(dt, &mx, &my);
        fc::Look mouse = fc::mouseLook(mx, my);
        // Every turn is about the camera's own axes: left / right about its up
        // row, up / down about its right row, Q / E about its view direction (build 9 turned left / right about a
        // fixed up, so looking down it spun the view round the middle of the screen).
        double yaw = mouse.right + in.lookRight * dt;
        double pitch = mouse.up + in.lookUp * dt;
        double roll = -in.roll * dt;   // here + = anticlockwise
        double step = (double)C.speed * in.speed * dt;
        V3 W;
        int src = fc::K.freeRotation ? -1 : planet_up(C.pos, &W);
        if (!fc::K.freeRotation && src != C.planet) {
            if (src >= 0) logf("level turning: in planet %d's atmosphere (height %.0f above its radius %.0f)", src, g_nearH, g_nearR);
            else if (g_nearI >= 0) logf("level turning: outside every atmosphere, turning stays free (nearest: planet %d, height %.0f above its radius %.0f)", g_nearI, g_nearH, g_nearR);
            else logf("level turning: no planet table: turning stays free");
        }
        if (src >= 0) {
            // FreeRotation=0: about the planet's up, as Dying Light does about world up. The level view follows W as
            // the camera moves round the planet (turned by W's own change).
            if (!C.lvl || src != C.planet) lvl_enter(W);
            else C.fwdL = norm(rotate_between(C.fwdL, C.Wprev, W));
            C.lvl = true;
            C.Wprev = W;
            V3 f = C.fwdL;
            if (yaw) {   // turn about W: horizontal part towards the level right
                V3 vert = W * dot(f, W), h = f - vert;
                double hl = sqrt(dot(h, h));
                if (hl > 1e-6) f = norm(vert + h * cos(yaw * kRad) + lvl_right(f, lvl_up(f, W)) * (hl * sin(yaw * kRad)));
            }
            if (pitch) {   // towards the level up; kept 1 degree away from straight up / down
                V3 nf = norm(f * cos(pitch * kRad) + lvl_up(f, W) * sin(pitch * kRad));
                if (fabs(dot(nf, W)) < cos(1.0 * kRad)) f = nf;
            }
            C.roll -= roll;   // E = + (up towards right)
            if (C.roll > 180) C.roll -= 360;
            if (C.roll < -180) C.roll += 360;
            C.fwdL = f;
            V3 un = lvl_up(f, W), rn = lvl_right(f, un);
            double cr = cos(C.roll * kRad), sr = sin(C.roll * kRad);
            C.F = f;
            C.Up = un * cr + rn * sr;
            C.R = rn * cr - un * sr;
            // W / S along the view, A / D along the level right, Space / Ctrl along the planet's up.
            C.pos = C.pos + (f * in.fwd + rn * in.right + W * in.up) * step;
        } else {
            C.lvl = false;
            if (yaw) turn(C.F, C.R, yaw);        // forward towards right
            if (pitch) turn(C.F, C.Up, pitch);   // forward towards up
            if (roll) turn(C.R, C.Up, roll);     // right towards up (Q)
            tidy();
            // W / S along the view, A / D along the right row, Space / Ctrl along the up row (top of the screen).
            C.pos = C.pos + (C.F * in.fwd + C.R * in.right + C.Up * in.up) * step;
        }
        if (!fc::K.freeRotation) C.planet = src;

        if (in.zoom) {
            if (!C.fovSet && !(C.fov > 1 && C.fov < 179)) C.fov = 75.0f;  // not a degree value: start from 75
            C.fov = fc::zoom(C.fov, in.zoom * dt);
            C.fovSet = true;
        }
    }
    write_state(m, st);
}

static void fly_update(void* fly, float dt, u8* state) {
    if (C.gameFly) {
        g_origFlyUpdate(fly, dt, state);
        calibrate(state);
        return;
    }
    if (C.on) { own_update((u8*)*g_mgrGlobal, state); return; }
    g_origFlyUpdate(fly, dt, state);
}

// ---- settings panel (Tab while the camera is on; common/viewpoint-freecam/fc_panel.h) ----
// No Man's Sky draws with Vulkan, so the shared code shows the panel as its own window over the game (windowed /
// borderless only). Keys are polled; the window procedure keeps Tab and the arrows from the game.
enum { R_SPEED, R_LOOK, R_ROLL, R_FREE, R_FOV, NROWS };
static const wchar_t* kRowName[NROWS] = {L"Fly speed", fc::LOOK_ROW, L"Roll", L"Free rotation", L"Field of view"};
static const wchar_t* kRowCat[NROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Lens"};
// The view against a level one: about the planet's up inside an atmosphere, about the game's own up axis (y) in space.
struct Level { V3 W, right, up; double roll, pitch; };   // right / up: the screen's without roll; degrees
static Level level_view() {
    Level l;
    if (planet_up(C.pos, &l.W) < 0) l.W = kWorldUp;
    l.up = lvl_up(C.F, l.W);
    l.right = lvl_right(C.F, l.up);
    l.roll = atan2(dot(C.Up, l.right), dot(C.Up, l.up)) / kRad;
    l.pitch = asin(fmax(-1.0, fmin(1.0, dot(C.F, l.W)))) / kRad;
    return l;
}
static void add_roll(double deg) {   // + = up towards right (E); level mode builds the view from C.roll again
    turn(C.Up, C.R, deg);
    C.roll += deg;
}
static bool rowEdited(int i) {   // the value isn't the starting one (what R gives)
    switch (i) {
    case R_SPEED: return fc::differs(C.speed, g_iniS.speed);
    case R_FOV: return C.fovSet && fc::differs(C.fov, C.gameFov);
    case R_ROLL: return fc::rolled(level_view().roll);
    case R_FREE: return fc::freeEdited();
    }
    return false;
}
static void rowText(int i, wchar_t* v, int n) {
    switch (i) {
    case R_SPEED: swprintf(v, n, L"%.3g m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.0f\u00b0", C.fovSet ? C.fov : C.gameFov); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00b0", fc::shownRoll(level_view().roll)); break;
    case R_FREE: wcscpy_s(v, n, fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void rowChange(int i, int dir, float k) {   // k: steps (1, 5 or 0.2)
    switch (i) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: {
        float f = (C.fovSet ? C.fov : C.gameFov) + 5.0f * dir * k;
        if (f < 1) f = 1;             // a projection needs 0 < fov < 180
        if (f > 179) f = 179;
        C.fov = f;
        C.fovSet = true;
        break;
    }
    case R_ROLL: add_roll(dir * k); break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; C.planet = -2; break;
    }
}
static void resetFov() {
    if (C.fovSet) { C.fovSet = false; C.fovRestore = true; }
    C.fov = C.gameFov;   // the next zoom starts from here
}
static void resetView() {   // upright about the planet's up, inside an atmosphere; in space there is no "level" to go back to
    V3 W;
    if (planet_up(C.pos, &W) >= 0) {
        lvl_enter(W);
        C.roll = 0;
        C.F = C.fwdL;
        C.Up = lvl_up(C.F, W);
        C.R = lvl_right(C.F, C.Up);
    }
    resetFov();
}
static void rowReset(int i) {
    switch (i) {
    case R_SPEED: C.speed = g_iniS.speed; break;
    case R_FOV: resetFov(); break;
    case R_ROLL: add_roll(-level_view().roll); C.roll = 0; break;
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); C.planet = -2; break;
    }
}
static void viewInfo(fc::ViewInfo& v) {
    Level l = level_view();
    // Heading 0: towards the game's z axis along the ground (x where z points straight up or down).
    V3 a = fabs(l.W.z) < 0.9 ? V3{0, 0, 1} : V3{1, 0, 0};
    V3 north = norm(a - l.W * dot(a, l.W)), east = lvl_right(north, l.W);
    v.x = C.pos.x; v.y = C.pos.y; v.z = C.pos.z;
    v.heading = atan2(dot(C.F, east), dot(C.F, north)) / kRad;
    v.pitch = l.pitch;
}
static void panelInit() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"No Man's Sky";
    d.rows = NROWS; d.rowName = kRowName; d.rowCat = kRowCat;
    d.text = rowText; d.change = rowChange; d.reset = rowReset; d.resetView = resetView; d.edited = rowEdited;
    d.lookRow = R_LOOK;
    d.view = viewInfo;   // no pause key yet: no Game row
}

// ---- per-frame, on the game thread (manager update) ----
static fc::Press g_dump;
static int g_lastState = -12345;
static int g_lastMode = -1;
static u64 g_frames;

static void log_cams(u8* m, const char* when) {
    logf("%s: app state %d, mode %d, detached %d, active cameras 0x%08x", when, g_appState ? *g_appState : -1,
         *(int*)(m + g_offMode), m[OFF_DETACHED], *(u32*)(m + OFF_ACTIVE_BITS));
}

// The game's own "HUD hidden" option, set while the camera is on and put back after.
static u8* hud_byte() {
    u8* app = g_appGlobal ? (u8*)*g_appGlobal : nullptr;
    return app ? app + g_offHudHidden : nullptr;
}
static void hud_hide() {
    u8* b = hud_byte();
    if (!b || C.hudOurs || *b) return;
    C.hudOld = *b;
    *b = 1;
    C.hudOurs = true;
    logf("HUD hidden");
}
static void hud_restore() {
    u8* b = hud_byte();
    if (!C.hudOurs) return;
    C.hudOurs = false;
    if (b) *b = C.hudOld;
    logf("HUD shown");
}

static void set_mode(u8* m, int want) {
    *(int*)(m + g_offMode) = want;
    vfn<void (*)(void*)>(m, SLOT_APPLY)(m);
    g_lastMode = want;
}

extern "C" void freecam_on_frame(void* mgr) {
    u8* m = (u8*)mgr;
    g_frames++;
    int st = g_appState ? *g_appState : 0;
    if (st != g_lastState) {
        logf("app state %d -> %d", g_lastState, st);
        g_lastState = st;
    }
    int mode = *(int*)(m + g_offMode);
    if (mode != g_lastMode) {
        if (g_lastMode != -1) log_cams(m, "debug camera mode changed by the game");
        g_lastMode = mode;
        if (!mode && (C.on || C.gameFly)) {
            C.on = C.gameFly = false;
            hud_restore();
            logf("camera off (the game left the mode)");
        }
    }

    bool focused = game_focused();
    g_in = fc::controls(C.on || C.gameFly, focused, fc::P.visible);
    if (C.on && g_in.notches) { C.speed = fc::wheelSpeed(C.speed, (float)g_in.notches, fc::K.wheelStep); logf("speed %.2f m/s", C.speed); }
    {
        static LARGE_INTEGER last;
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        float dt = last.QuadPart ? (float)(now.QuadPart - last.QuadPart) / (float)freq.QuadPart : 0.0f;
        last = now;
        if (C.on && focused) fc::panelPoll(g_in);
        fc::panelUpdate(g_hwnd, C.on);
    }
    if (g_dump(VK_F9, focused)) dump(m);
    if (!g_in.open && !g_in.exit) return;

    if (C.on || C.gameFly) {
        bool wasOwn = C.on;
        C.on = C.gameFly = false;
        hud_restore();
        set_mode(m, 0);
        log_cams(m, wasOwn ? "camera off" : "game fly camera off");
        return;
    }
    if (!g_flyVtable) { logf("fly camera not hooked: F5 does nothing"); return; }
    hook_window();
    if (fc::down(VK_CONTROL)) {
        C.gameFly = true;
        CALIB.have = false;
        CALIB.next = GetTickCount() + 250;
        set_mode(m, 1);
        log_cams(m, "Ctrl+F5: the game's own fly camera on (its keys: W/A/S/D/E/Q, Up/Down speed); movement logged");
        return;
    }
    fc::reloadSettings();
    g_iniS = S;

    C.on = true;
    C.needInit = true;
    C.mx = C.my = 0;
    C.speed = S.speed;
    fc::P.visible = fc::K.panelOnStart != 0;
    set_mode(m, 1);
    log_cams(m, "camera on");
    hud_hide();
}

// ---- setup thread ----
static DWORD WINAPI worker(void*) {
    fc::gameDefault(&fc::K.freeRotation, "1");   // this camera has always turned about its own axes
    fc::loadSettings("NoMansSky", kSettings, kSettingCount);
    fc::pad::start();
    g_iniS = S;
    panelInit();
    if (!find_code()) { logf("giving up: code patterns not found (game updated?)"); return 0; }
    void* mgr = nullptr;
    for (int i = 0; i < 600 && !(mgr = *g_mgrGlobal); i++) Sleep(500);
    if (!mgr) { logf("camera manager not created after 5 min"); return 0; }
    const char* name = rtti_name(mgr);
    logf("camera manager at %p, RTTI %s", mgr, name ? name : "(unreadable)");
    if (!name || strcmp(name, MGR_RTTI) != 0) { logf("unexpected class, not hooking"); return 0; }

    void** vt = *(void***)mgr;
    u8* apply = (u8*)vt[SLOT_APPLY / 8];
    if (memcmp(apply, APPLY_START, sizeof APPLY_START) != 0) { logf("vtable +0xE8 not as expected, not hooking"); return 0; }
    g_offMode = *(int*)(apply + sizeof APPLY_START);
    logf("debug camera mode field at manager+0x%x", g_offMode);
    u8* in = apply + APPLY_INPUT_AT;
    if (in[0] == 0x48 && in[1] == 0x8B && in[2] == 0x0D) {
        g_inputGlobal = (void**)rip_target(in, 3, 7);
        logf("input manager global exe+0x%llx", (u64)((u8*)g_inputGlobal - g_base));
    } else {
        logf("input manager load not found at apply+0x%x: no mouse look", APPLY_INPUT_AT);
    }

    // fly camera behaviour: copied vtable, update slot -> fly_update
    u8* fly = (u8*)mgr + OFF_FLY;
    const char* fname = rtti_name(fly);
    logf("fly camera at manager+0x%x, RTTI %s", OFF_FLY, fname ? fname : "(unreadable)");
    if (fname && strcmp(fname, FLY_RTTI) == 0) {
        void** fvt = *(void***)fly;
        const int FN = 32;
        void** fcopy = (void**)VirtualAlloc(nullptr, (FN + 1) * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        memcpy(fcopy, fvt - 1, (FN + 1) * sizeof(void*));
        g_flyVtable = fcopy + 1;
        g_origFlyUpdate = (FlyUpdateFn)fvt[FLY_SLOT_UPDATE / 8];
        g_flyVtable[FLY_SLOT_UPDATE / 8] = (void*)fly_update;
        InterlockedExchangePointer((void**)fly, g_flyVtable);
        logf("hooked fly camera update (game's at exe+0x%llx)", (u64)((u8*)g_origFlyUpdate - g_base));
    } else {
        logf("unexpected fly camera class, not hooking it");
    }

    const int N = 128;  // more than the vtable has; extra entries are copied but never used
    void** copy = (void**)VirtualAlloc(nullptr, (N + 1) * sizeof(void*), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    memcpy(copy, vt - 1, (N + 1) * sizeof(void*));  // [-1] = RTTI locator
    g_newVtable = copy + 1;
    g_orig_update = vt[SLOT_UPDATE / 8];
    g_newVtable[SLOT_UPDATE / 8] = (void*)freecam_update_thunk;
    InterlockedExchangePointer((void**)mgr, g_newVtable);
    logf("hooked camera manager update; F5 = free camera, Ctrl+F5 = the game's fly camera (movement logged), F9 = dump");
    for (int i = 0; i < 300; i++) {
        Sleep(1000);
        if (g_frames) { logf("update hook running (%llu frames so far)", g_frames); break; }
    }
    if (!g_frames) logf("update hook has not run after 5 min");
    return 0;
}

// ---- stand-in xinput9_1_0.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    if (!fc::vk::besideExe(inst)) return TRUE;   // loaded as a Vulkan layer by a process the game started: do nothing
    fc::setDir(inst);
    fc::openLog("NoMansSky");
    logf("---- viewpoint-freecam %s xinput9_1_0.dll build %d loaded (common code v%d)", "NoMansSky", BUILD, FC_COMMON_VERSION);
    fc::vk::arm("NoMansSky", inst);
    HMODULE h = fc::loadOriginal("xinput9_1_0");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
