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
//    which moves the state itself while the camera is on, and else calls the game's own fly update.
//  - Camera state (0x100 bytes): rows right / up / at at +0x00 / +0x10 / +0x20, position = +0x30 + +0x40 (two
//    parts added), the same five rows again at +0x50 (written together), last frame's copy at +0xA0,
//    +0xF0 float (field of view, inferred) + byte +0xF8 set with it (0x142E18C60).
//  - World origin: the fly camera keeps a copy of manager+0x40 and shifts its position by (old - new) when it
//    changes (floating origin). fly_update does the same with our position.
//  - Mouse: the game's keyboard / mouse device (input manager + 0x5B0) keeps analog axes as floats at +0x1E8;
//    the fly camera's look reads axes 0x0A / 0x0B. They stop after Alt+Tab until the game has seen a click, so our look
//    uses raw input, which we register ourselves (the game doesn't), and only falls back to them without it.
//  - The game draws with Vulkan, so the Tab panel goes into its frames through fc_overlay_vk.h's layer (set up in
//    DllMain, before the game makes its Vulkan instance).
//  - FreeRotation (shared setting; this game's default 1, as before): 0 = level turning about the planet's up at the
//    camera (normalize(camera - planet centre)) while the camera is inside a planet's atmosphere: the nearest planet in
//    the game's planet table (PLANETS_PATTERN) with distance from its centre < radius * (1 + AtmosphereRatio). Elsewhere
//    (space) turning stays free.
//  - Pause: the game is paused while (not in multiplayer) and (menu pause, or another pause byte, or no window focus):
//    four bytes the game checks all over (TIMESTEP_PATTERN). The camera sets the menu's byte, if the game's own "may
//    pause" check allows it. While paused the game itself keeps calling the camera manager's update (0x14033F19D).
//    It skips its whole simulation step though, and that step also loads the terrain. So while we hold the pause we set
//    the game's leftover "one more step while paused" flag every frame (STEP_PATTERN), with the simulation clock slowed to
//    almost nothing (not 0: the step divides by its time step). The pause bar is switched off (BAR_PATTERN).
//    New terrain blocks, plants, buildings and asteroids fade in, and the old ones stay until that is done. Those fades
//    run on the simulation clock too, so they would never end: move_clocks() puts them on the game's general clock, which
//    keeps running while paused. Both clocks run at the same speed in normal play.
//    Large asteroids are also sized by their distance to the player (1% when far away), so near a camera that has left the
//    player they couldn't be seen: asteroids_by_camera() makes that the distance to the camera.
//    The sky (stars, sun) turns with the time of day, which comes from the real clock and never pauses. Photo mode has the
//    sky object keep its angle (SKY_PATTERN); the camera does the same while it holds the pause. So that the sky doesn't
//    jump ahead by the length of the pause afterwards, it then reads a clock of ours that is behind by that much (SKY_READS).
//  - Mouse buttons: the game takes them from window messages only (it uses the GLFW library, which reads just the
//    movement from raw input), so wnd_proc holds them back while the camera is on.
// Settings: %APPDATA%\viewpoint-freecam\settings.ini + NoMansSky.ini; log: %LOCALAPPDATA%\viewpoint-freecam\logs\NoMansSky.log
// (common/viewpoint-freecam/fc_settings.h, fc_log.h).
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "proxies/xinput9_1_0/stub_names.h"
#include "freecam_common.h"   // common/viewpoint-freecam: log, settings files, key helpers
#include "fc_rawmouse.h"      // raw mouse input of our own
#include "fc_overlay_vk.h"    // the settings panel drawn into the game's Vulkan frames (a layer of this process)
using fc::logf;

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

extern "C" void* g_real[];
extern "C" void* g_orig_update = nullptr;
extern "C" void freecam_update_thunk();

static const int BUILD = 50;

// ---- patterns (all unique in .text of the 2026-12-21 exe) ----
// cGcCameraManager ctor: movups [rdi+0A40h],xmm0 ; mov [g_cameraManager],rdi ; movaps xmm1,...
static const char MGR_PATTERN[] = "0F 11 87 40 0A 00 00 48 89 3D ?? ?? ?? ?? 0F 28 0D";
// cGcCameraBehaviourFly update: cmp dword ptr [appState],5 ; movdqa xmm13,...  (logged only)
static const char STATE_PATTERN[] = "83 3D ?? ?? ?? ?? 05 66 44 0F 6F 2D";
// "Is the HUD hidden" getter (0x14093DBF0): cmp byte ptr [rax+4Ch],0 ; jne ; mov rax,[app] ; movzx eax,byte ptr
// [rax+HUDHidden] ; ret. HUDHidden = the user setting cGcUserSettingsData.HUDHidden (options menu HUD choice "hidden";
// settings at app+0x307C68, field +0x6D68). The settings save clears it before writing, so it never reaches the save.
static const char HUD_PATTERN[] = "80 78 4C 00 75 0F 48 8B 05 ?? ?? ?? ?? 0F B6 80 ?? ?? ?? ?? C3";
// The function that hands the frame's time step on, 0 while paused (0x1402DE020): cmp byte ptr [multiplayer],0 ; ... ;
// cmp byte ptr [menuPause],0 ; jne ; cmp byte ptr [otherPause],0 ; jne ; cmp byte ptr [focus],0 ; jne
static const char TIMESTEP_PATTERN[] = "48 83 EC 38 80 3D ?? ?? ?? ?? 00 0F 29 74 24 20 0F 28 F1 75 ?? 80 3D ?? ?? ?? ?? 00 75 ?? "
                                       "80 3D ?? ?? ?? ?? 00 75 ?? 80 3D ?? ?? ?? ?? 00 75";
// "May the game be paused" (0x1402DDE60, no arguments): the menu asks it before it sets its pause byte.
static const char MAYPAUSE_PATTERN[] = "40 53 48 83 EC 20 80 3D ?? ?? ?? ?? 00 74 1C 48 8B 05 ?? ?? ?? ?? 48 8B 88 ?? ?? ?? ?? "
                                       "48 8B 01 FF 50 30 84 C0 74 04 B3 01";
// Start of the simulation step, paused case (0x14033DBFF): cmp byte ptr [stepOnce],bpl ; jne ; mov byte ptr [stepOnce],bpl ;
// lea rcx,[simulation clock] ; mov byte ptr [clock+0x31],1 ; call
static const char STEP_PATTERN[] = "40 38 2D ?? ?? ?? ?? 75 ?? 40 88 2D ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 01 E8";
static const int CLOCK_SCALE = 0x24, CLOCK_PAUSED = 0x31;   // clock: +0x18 frame time, +0x1C time, +0x24 speed
// The moving bar at the bottom of the screen while paused (0x140342A22): ... ; cmp byte ptr [RenderHud],0 ; je ;
// cmp byte ptr [multiplayer],0. This is the only code that reads the RenderHud debug option.
static const char BAR_PATTERN[] = "80 78 4C 00 0F 85 ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 00 F3 44 0F 10 15";
// The clocks' start-up code (0x1402CB398): xor edx,edx ; lea rcx,[general clock] ; call ; mov dl,1 ; lea rcx,[third clock] ;
// call ; lea rcx,[simulation clock] ; mov byte ptr [..],dil (the last part tells it from similar code elsewhere)
static const char CLOCKS_PATTERN[] = "33 D2 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? B2 01 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? 40 88 3D";
static const int CLOCK_TIME = 0x1C, CLOCK_PREV = 0x20;   // the time now and the frame before
// Code to move from the simulation clock to the general clock. at = where the address of a clock's field stands in the instruction (4 bytes,
// relative to the end of the instruction, which is right after them), field = which field.
static const struct { const char* name; const char* pattern; int count; int at[2]; int field[2]; } MOVES[] = {
    // terrain block fade (0x1402C9820), its two directions: movss xmm,[clock speed] ; mulss xmm,[clock frame time] ; ...
    {"terrain fade 1", "F3 0F 10 05 ?? ?? ?? ?? F3 0F 59 05 ?? ?? ?? ?? F3 0F 58 41 08 0F 2F 41 0C F3 0F 11 41 08",
     1, {4}, {CLOCK_SCALE}},
    {"terrain fade 2", "F3 0F 10 0D ?? ?? ?? ?? F3 0F 59 0D ?? ?? ?? ?? 80 79 1C 00 F3 0F 58 49 08 F3 0F 10 51 0C",
     1, {4}, {CLOCK_SCALE}},
    // fade between two levels of detail of a model (0x14189F190): start time and time now
    {"model fade", "F3 0F 10 05 ?? ?? ?? ?? 0F 28 CA F3 0F 58 CA F3 0F 11 81 00 03 00 00 F3 0F 11 89 FC 02 00 00 F3 0F 10 15 ?? ?? ?? ?? "
                   "F3 0F 5C 91 00 03 00 00", 2, {4, 35}, {CLOCK_TIME, CLOCK_TIME}},
    // asteroid fade: start time (0x141643F8D) and time now (0x14163558D)
    {"asteroid fade start", "F3 0F 10 05 ?? ?? ?? ?? 49 8B C0 66 0F 6F 0D ?? ?? ?? ?? 4C 8D 44 24 20 4C 63 F2 48 8B", 1, {4}, {CLOCK_TIME}},
    {"asteroid fade", "F3 0F 10 0D ?? ?? ?? ?? 41 0F 28 C2 F3 0F 5C 0E 41 0F 28 D9 F3 41 0F 59 CE F3 0F 5F C1", 1, {4}, {CLOCK_TIME}},
    // Things drawn in large numbers (asteroids, probably plants and rocks too) are faded in, and between levels of detail, on the
    // graphics card (shaders/computecull). It gets the time now and the time of the frame before from here (0x1419852F6) and
    // uses only the difference, so on the slowed clock new ones stayed invisible.
    {"fades on the graphics card", "F3 0F 10 0D ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? 66 41 3B C3 74 0C 49 8B", 2, {4, 12}, {CLOCK_TIME, CLOCK_PREV}},
};
// Photo mode freezing the sky (0x1409922A6): mov rcx,[app] ; mov dword ptr [rcx+sky mode],2 (keep the angle; 0 = time of
// day) ; mov rax,[universe time, seconds] ; mov [rcx+sky time],rax (0 = use the universe time) ; lea rcx,[rsp+40h]
static const char SKY_PATTERN[] = "48 8B 0D ?? ?? ?? ?? C7 81 ?? ?? ?? ?? 02 00 00 00 48 8B 05 ?? ?? ?? ?? 48 89 81 ?? ?? ?? ?? 48 8D 4C 24 40";
// Where the sky object reads the universe time (u64 seconds, then a float with the part of a second). at = the addresses in
// those instructions, field = which part they read.
static const struct { const char* name; const char* pattern; int count; int at[4]; int field[4]; } SKY_READS[] = {
    // time of day (0x1413436E6): movsxd r9,[day length] ; ... ; (time + the save's offset) mod day length
    {"sky angle", "4C 63 0D ?? ?? ?? ?? 45 85 C9 0F 8E ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? 33 D2 F3 0F 10 0D ?? ?? ?? ?? 48 8B 83",
     3, {0x14, 0x1E, 0x65}, {0, 4, 8}},
    // while the menu's pause is on it notes the time, and afterwards moves its passing objects on by the time since (0x141346CC9)
    {"sky catch-up", "0F 10 05 ?? ?? ?? ?? 0F 11 81 ?? ?? ?? ?? E9 ?? ?? ?? ?? 48 8B 81",
     4, {3, 0x67, 0x6F, 0x78}, {0, 0, 4, 8}},
};
// Asteroid update (0x141634EAA): call [camera state] ; mov rcx,[app] ; movups xmm7,[rcx+player position] ; add rcx,camera
// manager ; movaps [rsp+0D0h],xmm7 ; mov rax,[rcx] ; call [camera state again] ; ... movups xmm0,[rax+30h] ; movups xmm1,[rax+40h]
static const char ASTEROID_PATTERN[] = "FF 50 48 48 8B 0D ?? ?? ?? ?? 0F 10 B9 ?? ?? ?? ?? 48 81 C1 ?? ?? ?? ?? 0F 29 BC 24 D0 00 00 00 48 8B 01 FF 50 48";
// expected start of manager vtable +0xE8 (apply debug camera mode); the disp32 after it is the mode offset
// The game's planet table: an object passed as `this` to a position query (lea rcx,[table] in two copies of the same
// code, both the same address: exe+0x724A030 in the 2026-12-21 exe). From +0x10, 0x30-byte slots per planet of the
// current system: centre (3 floats, the same coordinates as the camera's absolute position), +0x10 radius. Unused
// slots have radius 0. Live reads 2026-12-24: 6 planets; the one the player stood on had radius 130,048 with the
// player 130,050..130,280 from its centre. +0x340: the slots in use (ints), +0x380: how many (as the game's
// own lookup, 0x142D1B1F0, goes through them). Other slots can keep the planets of the system before (seen 2026-12-30: 4 in use, slots 4 and 5 left over).
static const char PLANETS_PATTERN[] = "4C 8D 44 24 20 41 B9 03 00 00 00 48 8D 54 24 40 48 8D 0D ?? ?? ?? ?? 0F 10 88 C0 03 00 00";
const int PLANET_SLOTS = 16, PLANET_STRIDE = 0x30, PLANET_ORDER = 0x340, PLANET_COUNT = 0x380;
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

// Which way the camera looks along the state's "at" row (row 2): forward = kAtSign * at (OpenGL-style;
// checked against how the game's own fly camera moves).
static float kAtSign = -1.0f;

static u8* g_base;
static void** g_mgrGlobal;
static u8* g_planets;   // PLANETS_PATTERN
static volatile int* g_appState;
static void** g_inputGlobal;
static void** g_appGlobal;   // application object pointer (HUD_PATTERN)
static int g_offHudHidden;   // app+0x30E9D0 in this build
static volatile u8 *g_multiplayer, *g_menuPause, *g_otherPause, *g_hasFocus;   // TIMESTEP_PATTERN; all null = no pause
static bool (*g_mayPause)();
static volatile u8* g_stepOnce;        // STEP_PATTERN; null = nothing loads while paused
static volatile float* g_clockScale;
static volatile u64* g_universeTime;   // SKY_PATTERN; null = the sky keeps turning while paused
static int g_offSkyMode, g_offSkyTime; // from the application object
struct SkyClock { u64 sec; float part, unused; };   // laid out as the game's universe time
static volatile SkyClock* g_skyClock;  // ours, near the exe; null = the sky jumps to the real time after a pause
static u8* g_skyReads[2];              // SKY_READS found in the exe
static volatile u8* g_pauseBar;        // BAR_PATTERN; null = the bar stays
static int g_offMode;  // 0x3FB0 in this build
static void** g_newVtable;
static void** g_flyVtable;
typedef void (*FlyUpdateFn)(void* fly, float dt, u8* state);
static FlyUpdateFn g_origFlyUpdate;

// ---- settings (NoMansSky.ini) ----
static struct {
    float speed = 50.0f;   // metres a second
    // Height where level turning stops, as a part of the planet's radius. 0.08 = the edge of the atmosphere as seen: the
    // game draws that shell at radius * 1.08 on every planet (0x1416ACFBF: mulss radius, 1.08).
    float atmosphere = 0.08f;
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
    {"Camera", "AtmosphereRatio", fc::ST_FLOAT, &S.atmosphere, 0,
     "With FreeRotation=0: turning stays level (about the planet's up) up to this height above a planet's surface,\n"
     "as a part of the planet's radius, and is free above it (space). 0.08 = the visible edge of the atmosphere."},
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

// MOVES: only the addresses in those instructions change. Once, at startup.
static void move_clocks(u8* t, size_t n, u8* simClock) {
    u8* c = find_pattern(t, n, CLOCKS_PATTERN);
    if (!c || c == (u8*)1 || rip_target(c + 0x1C, 3, 7) != simClock) {
        logf("general clock not found (%p): terrain won't finish loading while paused", c);
        return;
    }
    u8* general = rip_target(c + 2, 3, 7);
    logf("general clock exe+0x%llx", (u64)(general - g_base));
    for (auto& f : MOVES) {
        u8* hit = find_pattern(t, n, f.pattern);
        bool ok = hit && hit != (u8*)1;
        for (int i = 0; ok && i < f.count; i++) ok = rip_target(hit, f.at[i], f.at[i] + 4) == simClock + f.field[i];
        for (int i = 0; ok && i < f.count; i++) {
            u8* at = hit + f.at[i];
            int disp = (int)(general + f.field[i] - (at + 4));
            DWORD old;
            ok = VirtualProtect(at, 4, PAGE_EXECUTE_READWRITE, &old);
            if (!ok) break;
            memcpy(at, &disp, 4);
            VirtualProtect(at, 4, old, &old);
            FlushInstructionCache(GetCurrentProcess(), at, 4);
        }
        logf("%s: %s", f.name, ok ? "on the general clock" : "NOT changed");
    }
}

// The sky's time reads (SKY_READS): find them all, and memory for our clock that their 32-bit addresses can reach.
static void find_sky_reads(u8* t, size_t n, size_t imageSize) {
    for (int k = 0; k < 2; k++) {
        auto& f = SKY_READS[k];
        u8* hit = find_pattern(t, n, f.pattern);
        bool ok = hit && hit != (u8*)1;
        for (int i = 0; ok && i < f.count; i++) ok = rip_target(hit, f.at[i], f.at[i] + 4) == (u8*)g_universeTime + f.field[i];
        if (!ok) { logf("%s not found (%p): the sky jumps after a pause", f.name, hit); return; }
        g_skyReads[k] = hit;
    }
    u8* p = (u8*)(((u64)g_base + imageSize + 0xFFFF) & ~0xFFFFull);
    for (; !g_skyClock && p < g_base + 0x7F000000; p += 0x10000)
        g_skyClock = (volatile SkyClock*)VirtualAlloc(p, sizeof(SkyClock), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    logf("sky clock at %p", (void*)g_skyClock);
}

// Large asteroids: size by distance to the camera instead of the player. Once, at startup.
static void asteroids_by_camera(u8* t, size_t n) {
    u8* hit = find_pattern(t, n, ASTEROID_PATTERN);
    bool ok = hit && hit != (u8*)1;
    if (ok) {
        // The first call already returned the camera state (rax), so the second one makes room.
        u8 code[35] = {0x0F, 0x10, 0x78, 0x30,                             // movups xmm7,[rax+30h]
                       0x0F, 0x58, 0x78, 0x40,                             // addps xmm7,[rax+40h] (absolute position)
                       0x0F, 0x29, 0xBC, 0x24, 0xD0, 0x00, 0x00, 0x00};    // movaps [rsp+0D0h],xmm7
        memset(code + 16, 0x90, sizeof code - 16);
        DWORD old;
        ok = VirtualProtect(hit + 3, sizeof code, PAGE_EXECUTE_READWRITE, &old);
        if (ok) {
            memcpy(hit + 3, code, sizeof code);
            VirtualProtect(hit + 3, sizeof code, old, &old);
            FlushInstructionCache(GetCurrentProcess(), hit + 3, sizeof code);
        }
    }
    logf("large asteroids: %s", ok ? "sized by distance to the camera" : "NOT changed, too small to see away from the player");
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
        asteroids_by_camera(t, n);
        u8* ts = find_pattern(t, n, TIMESTEP_PATTERN);
        u8* mp = find_pattern(t, n, MAYPAUSE_PATTERN);
        if (ts && ts != (u8*)1 && mp && mp != (u8*)1) {
            g_multiplayer = rip_target(ts + 4, 2, 7);
            g_menuPause = rip_target(ts + 0x15, 2, 7);
            g_otherPause = rip_target(ts + 0x1E, 2, 7);
            g_hasFocus = rip_target(ts + 0x27, 2, 7);
            g_mayPause = (bool (*)())mp;
            logf("pause bytes: menu exe+0x%llx, other +0x%llx, focus +0x%llx, multiplayer +0x%llx", (u64)(g_menuPause - g_base),
                 (u64)(g_otherPause - g_base), (u64)(g_hasFocus - g_base), (u64)(g_multiplayer - g_base));
            u8* st = find_pattern(t, n, STEP_PATTERN);
            u8* bar = find_pattern(t, n, BAR_PATTERN);
            if (st && st != (u8*)1) {
                u8* clock = rip_target(st + 0x10, 3, 7);
                if (rip_target(st + 0x17, 2, 7) == clock + CLOCK_PAUSED) {
                    g_stepOnce = rip_target(st, 3, 7);
                    g_clockScale = (volatile float*)(clock + CLOCK_SCALE);
                    move_clocks(t, n, clock);
                }
            }
            if (bar && bar != (u8*)1 && rip_target(bar + 0x17, 2, 7) == g_multiplayer) g_pauseBar = rip_target(bar + 0xA, 2, 7);
            u8* sky = find_pattern(t, n, SKY_PATTERN);
            if (sky && sky != (u8*)1 && (void**)rip_target(sky, 3, 7) == g_appGlobal) {
                g_offSkyMode = *(int*)(sky + 9);
                g_offSkyTime = *(int*)(sky + 0x1B);
                g_universeTime = (volatile u64*)rip_target(sky + 0x11, 3, 7);
                logf("sky: mode at app+0x%x, time at app+0x%x", g_offSkyMode, g_offSkyTime);
                find_sky_reads(t, n, nt->OptionalHeader.SizeOfImage);
            } else {
                logf("sky code not found (%p): the stars keep turning while paused", sky);
            }
            logf("loading while paused: step flag exe+0x%llx, clock speed +0x%llx; pause bar +0x%llx (0 = not found)",
                 g_stepOnce ? (u64)(g_stepOnce - g_base) : 0, g_clockScale ? (u64)((u8*)g_clockScale - g_base) : 0,
                 g_pauseBar ? (u64)(g_pauseBar - g_base) : 0);
        } else {
            logf("pause code not found (%p, %p): the camera can't pause the game", ts, mp);
        }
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
    bool pauseOurs;       // we changed the menu's pause byte (put back when the camera goes off)
    u8 pauseOld, pauseSet;   // its value before, and the one we wrote last
    bool holding;         // paused by us: clock slowed, bar off
    float clockOld;
    u8 barOld;
    u64 skyTime;          // the time we stopped the sky at; 0 = not stopped by us
} C;

// ---- pause (game thread, except is_paused / g_canPause, which the panel reads) ----
static volatile bool g_canPause;   // updated each frame while the camera is on
static bool is_paused() { return g_menuPause && !*g_multiplayer && (*g_menuPause || *g_otherPause || !*g_hasFocus); }
static bool may_pause() { return g_menuPause && !*g_multiplayer && g_mayPause(); }
// While paused by us: let the simulation step run so terrain keeps loading, with its clock (almost) stopped.
// A ship at 300 m/s then moves 0.3 mm a second, less per frame than its position can hold.
static const float HOLD_SPEED = 0.000001f;
// Our sky clock: the universe time less the time spent paused. Every frame on the game thread, camera on or off. The sky only
// reads it from the first pause on. With other players it goes back to the real time, so the sky is the same for everyone.
static void sky_clock() {
    static double behind;
    static bool used;
    if (!g_skyClock) return;
    double now = (double)*g_universeTime + *(volatile float*)(g_universeTime + 1);
    if (*g_multiplayer) behind = 0;
    else if (C.holding && used) { behind = now - ((double)g_skyClock->sec + g_skyClock->part); return; }
    double t = now - behind;
    g_skyClock->sec = (u64)t;
    g_skyClock->part = (float)(t - (double)(u64)t);
    if (!C.holding || used) return;
    used = true;
    for (int k = 0; k < 2; k++) {
        auto& f = SKY_READS[k];
        bool ok = true;
        for (int i = 0; ok && i < f.count; i++) {
            u8* at = g_skyReads[k] + f.at[i];
            int disp = (int)((u8*)g_skyClock + f.field[i] - (at + 4));
            DWORD old;
            ok = VirtualProtect(at, 4, PAGE_EXECUTE_READWRITE, &old);
            if (!ok) break;
            memcpy(at, &disp, 4);
            VirtualProtect(at, 4, old, &old);
            FlushInstructionCache(GetCurrentProcess(), at, 4);
        }
        logf("%s: %s", f.name, ok ? "on our clock" : "NOT changed");
    }
}
static void sky_hold(bool want) {
    u8* app = g_universeTime ? (u8*)*g_appGlobal : nullptr;
    if (!app) return;
    volatile int* mode = (volatile int*)(app + g_offSkyMode);
    volatile u64* time = (volatile u64*)(app + g_offSkyTime);
    if (want && *mode == 0) {
        *time = C.skyTime = *g_universeTime;
        *mode = 2;
    } else if (!want && C.skyTime) {
        if (*mode == 2 && *time == C.skyTime) { *mode = 0; *time = 0; }   // else photo mode has it now
        C.skyTime = 0;
    }
    logf("sky mode %d", *mode);
}
static void pause_hold() {
    bool want = C.pauseOurs && *g_menuPause && is_paused();
    if (want != C.holding) {
        C.holding = want;
        if (g_clockScale) {
            if (want) C.clockOld = *g_clockScale;
            *g_clockScale = want ? C.clockOld * HOLD_SPEED : C.clockOld;
            logf("simulation clock speed %g", *g_clockScale);
        }
        if (g_pauseBar) {
            if (want) C.barOld = *g_pauseBar;
            *g_pauseBar = want ? 0 : C.barOld;
        }
        sky_hold(want);
        if (!want && g_skyClock) logf("sky goes on from %.1f s behind the real time", (double)*g_universeTime - (double)g_skyClock->sec);
    }
    if (g_stepOnce) *g_stepOnce = want;   // the game clears it after each step
}
static void set_pause(bool want) {
    if (!g_menuPause) return;
    if (want && !may_pause()) { logf("pause: not allowed by the game (multiplayer %d)", *g_multiplayer); return; }
    if (!C.pauseOurs) { C.pauseOld = *g_menuPause; C.pauseOurs = true; }
    *g_menuPause = C.pauseSet = want;
    pause_hold();
    logf("pause %s, game is %s", want ? "on" : "off", is_paused() ? "paused" : "running");
}
static void toggle_pause() { if (g_menuPause) set_pause(!*g_menuPause); }
static void pause_restore() {
    if (!C.pauseOurs) return;
    C.pauseOurs = false;
    pause_hold();
    if (*g_menuPause != C.pauseSet) { logf("pause: changed by the game since, left as it is"); return; }
    *g_menuPause = C.pauseOld;
    logf("pause byte put back to %d, game is %s", C.pauseOld, is_paused() ? "paused" : "running");
}
static void pause_watch() {   // once per frame while the camera is on
    g_canPause = may_pause();
    pause_hold();
    static bool last;
    bool now = is_paused();
    if (now != last) {
        last = now;
        logf("game %s (menu %d, other %d, focus %d)", now ? "paused" : "running", *g_menuPause, *g_otherPause, *g_hasFocus);
    }
}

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
    if (msg == WM_INPUT && C.on) {   // ours (fc_rawmouse.h); the game ignores them
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            InterlockedAdd(&C.mx, ri.data.mouse.lLastX);
            InterlockedAdd(&C.my, ri.data.mouse.lLastY);
        }
    }
    if (msg == WM_SETCURSOR && C.on && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
    // Mouse buttons don't reach the game, or a click back into the window would fire the weapon (button-up still passes).
    if (C.on) {
        switch (msg) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
        case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK: return 0;
        case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: return TRUE;
        }
    }
    // Camera keys don't reach the game while the camera is on (key-up still passes, so nothing sticks).
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && C.on) {
        switch (wp) {
        case 'W': case 'A': case 'S': case 'D': case 'Q': case 'E': case 'Z': case 'X': case 'R':
        case VK_SPACE: case VK_CONTROL: case VK_SHIFT: case VK_MENU:
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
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

// ---- mouse while the camera is on ----
// After Alt+Tab the game leaves the mouse free until it is clicked, and that click doesn't reach it (wnd_proc). So the
// camera reads the mouse itself, and holds a free pointer in the middle of the window, where it can't leave for another
// screen. While the game holds the pointer itself (its limits lie inside the window) it is left alone.
// After Alt+Tab the game also sets its arrow again all the time, so while the camera is on its SetCursor calls hide it instead.
static HCURSOR (WINAPI* g_setCursor)(HCURSOR);
static HCURSOR WINAPI set_cursor(HCURSOR c) { return g_setCursor(C.on && game_focused() ? nullptr : c); }
static void hook_cursor() {
    fc::forEachImport(GetModuleHandleW(nullptr), [](const char*, const char* fn, void** slot) {
        if ((ULONG_PTR)fn < 0x10000 || strcmp(fn, "SetCursor") != 0 || g_setCursor) return;
        g_setCursor = (HCURSOR (WINAPI*)(HCURSOR))*slot;
        if (!fc::replacePointer(slot, (void*)set_cursor)) g_setCursor = nullptr;
    });
    logf("mouse pointer: %s", g_setCursor ? "the game's SetCursor calls go through the camera" : "SetCursor import not found, it may show after Alt+Tab");
}

static void mouse_frame(bool on) {
    static bool ours;
    static RECT held;
    RECT now, w;
    if (on && g_hwnd) {
        fc::rawMouseKeep(g_hwnd);
        // Still visible from before the camera was on: wnd_proc hides it.
        CURSORINFO ci = {sizeof ci};
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor) {
            PostMessageW(g_hwnd, WM_SETCURSOR, (WPARAM)g_hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
            static int shown;
            if (shown < 10) { shown++; logf("mouse pointer was visible: hiding it"); }
        }
        if (!GetClipCursor(&now) || !GetWindowRect(g_hwnd, &w)) return;
        if (ours && EqualRect(&now, &held)) return;
        ours = false;
        RECT both;
        if (IntersectRect(&both, &now, &w) && EqualRect(&both, &now)) return;
        LONG x = (w.left + w.right) / 2, y = (w.top + w.bottom) / 2;
        SetRect(&held, x - 1, y - 1, x + 1, y + 1);
        ours = ClipCursor(&held) != 0;
        static int logged;
        if (logged < 10) { logged++; logf("mouse pointer was free: held in the middle of the window"); }
    } else {
        fc::rawMouseRelease();
        if (!ours) return;
        ours = false;
        if (GetClipCursor(&now) && EqualRect(&now, &held)) ClipCursor(nullptr);
        PostMessageW(g_hwnd, WM_SETCURSOR, (WPARAM)g_hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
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
// radius, if that is below AtmosphereRatio * radius (4% more to leave the planet it is already on, so the edge doesn't
// flicker). W = the up at the camera there. Returns the planet's slot, or -1 (space, no table, unreadable).
// g_nearH / g_nearR / g_nearI: height above the radius, radius and slot of the nearest planet (for the log).
static int planet_count() {   // slots in use; call inside __try
    int n = *(const int*)(g_planets + PLANET_COUNT);
    return n < 0 ? 0 : n > PLANET_SLOTS ? PLANET_SLOTS : n;
}
static int planet_slot(int k) {   // the k-th slot in use, -1 = not a slot
    int i = ((const int*)(g_planets + PLANET_ORDER))[k];
    return i >= 0 && i < PLANET_SLOTS ? i : -1;
}
static double g_nearH, g_nearR;
static int g_nearI = -1;
static int planet_up(V3 camPos, V3* W) {
    g_nearI = -1;
    if (!g_planets) return -1;
    __try {
        int best = -1;
        double bestH = 0;
        V3 bestD = {0, 0, 0};
        for (int k = 0, n = planet_count(); k < n; k++) {
            int i = planet_slot(k);
            if (i < 0) continue;
            const float* e = (const float*)(g_planets + 0x10 + i * PLANET_STRIDE);
            double r = e[4];
            if (!(r > 1000 && r < 1e7)) continue;
            V3 c = {e[0], e[1], e[2]};
            if (!(c.x == c.x && c.y == c.y && c.z == c.z)) continue;
            V3 d = camPos - c;
            double h = sqrt(dot(d, d)) - r;
            if (g_nearI < 0 || h < g_nearH) { g_nearI = i; g_nearH = h; g_nearR = r; }
            if (h < r * S.atmosphere * (i == C.planet ? 1.04 : 1.0) && (best < 0 || h < bestH)) { best = i; bestH = h; bestD = d; }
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
        int n = planet_count();
        logf("planet table: %d in use", n);
        for (int k = 0; k < n; k++) {
            int i = planet_slot(k);
            if (i < 0) continue;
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
    if (C.on) { own_update((u8*)*g_mgrGlobal, state); return; }
    g_origFlyUpdate(fly, dt, state);
}

// ---- settings panel (Tab while the camera is on; common/viewpoint-freecam/fc_panel.h) ----
// No Man's Sky draws with Vulkan, so the shared code shows the panel as its own window over the game (windowed /
// borderless only). Keys are polled; the window procedure keeps Tab and the arrows from the game.
enum { R_SPEED, R_LOOK, R_FOV, R_ROLL, R_FREE, R_PAUSE, NROWS };
static const wchar_t* kRowName[NROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", L"Roll", L"Free rotation", fc::PAUSE_ROW};
static const wchar_t* kRowCat[NROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera", L"Camera"};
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
    case R_SPEED: swprintf(v, n, L"%.2f m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00b0", C.fovSet ? C.fov : C.gameFov); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00b0", fc::shownRoll(level_view().roll)); break;
    case R_FREE: wcscpy_s(v, n, fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void rowChange(int i, int dir, float k) {   // k: steps (1, 5 or 0.2)
    switch (i) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: {
        float f = (C.fovSet ? C.fov : C.gameFov) + dir * k;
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
static bool rowOff(int i) { return i == R_PAUSE && !g_canPause; }   // multiplayer, or the game says no
static void panelInit() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"No Man's Sky";
    d.rows = NROWS; d.rowName = kRowName; d.rowCat = kRowCat;
    d.text = rowText; d.change = rowChange; d.reset = rowReset; d.resetView = resetView; d.edited = rowEdited;
    d.lookRow = R_LOOK;
    d.view = viewInfo;
    d.pauseRow = R_PAUSE;
    d.off = rowOff;
}

// ---- per-frame, on the game thread (manager update) ----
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
    sky_clock();
    int st = g_appState ? *g_appState : 0;
    if (st != g_lastState) {
        logf("app state %d -> %d", g_lastState, st);
        g_lastState = st;
    }
    int mode = *(int*)(m + g_offMode);
    if (mode != g_lastMode) {
        if (g_lastMode != -1) log_cams(m, "debug camera mode changed by the game");
        g_lastMode = mode;
        if (!mode && C.on) {
            C.on = false;
            hud_restore();
            pause_restore();
            logf("camera off (the game left the mode)");
        }
    }

    bool focused = game_focused();
    mouse_frame(C.on && focused);
    g_in = fc::controls(C.on, focused, fc::P.visible);
    if (C.on && g_menuPause) {
        if (g_in.pause) toggle_pause();
        pause_watch();
    }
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
    if (!g_in.open && !g_in.exit) return;

    if (C.on) {
        C.on = false;
        hud_restore();
        pause_restore();
        set_mode(m, 0);
        log_cams(m, "camera off");
        return;
    }
    if (!g_flyVtable) { logf("fly camera not hooked: F5 does nothing"); return; }
    hook_window();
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
    if (fc::K.pauseOnOpen && !is_paused()) set_pause(true);
}

// ---- setup thread ----
static DWORD WINAPI worker(void*) {
    fc::gameDefault(&fc::K.freeRotation, "1");   // this camera has always turned about its own axes
    fc::loadSettings("NoMansSky", "No Man's Sky", kSettings, kSettingCount);
    fc::pad::start();
    g_iniS = S;
    panelInit();
    hook_cursor();
    if (!find_code()) { logf("giving up: code patterns not found (game updated?)"); return 0; }
    if (g_menuPause) { fc::P.def.paused = is_paused; fc::P.def.togglePause = toggle_pause; }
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
    logf("hooked camera manager update");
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput9_1_0.dll build %d loaded (common code v%d)", "NoMansSky", BUILD, FC_COMMON_VERSION);
    fc::vk::arm("NoMansSky", inst);
    HMODULE h = fc::loadOriginal("xinput9_1_0");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
