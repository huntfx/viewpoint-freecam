// Shared free-camera code for Unreal Engine games: finding engine code, and the way to the player's controller.
// 64-bit only. Included by the game's freecam.cpp, once, after its own
//   u8 / u32 / u64, using fc::logf
//   OFF_ENGINE_GAMEVIEWPORT, OFF_VIEWPORT_GAMEINSTANCE, OFF_GAMEINSTANCE_LOCALPLAYERS, OFF_PLAYER_PLAYERCONTROLLER,
//   OFF_LOCALPLAYER_VIEWPORTCLIENT   (offsets differ between engine versions, so each game has its own)
//
// The Unreal headers use the game's names directly (offsets, panel rows, camera state C), which is why they aren't in
// namespace fc and are included in the middle of freecam.cpp. A missing name is a compile error. Order:
//   offsets -> fc_unreal.h -> panel rows (and P for 417) -> fc_unreal_417.h or fc_unreal_426.h -> the game's own part, ending with
//   its steps for fc_unreal_fly.h (game_opening, game_frame, ...) -> fc_unreal_fly.h -> fc_unreal_start.h -> start-up
// For 4.26 and 4.27 fc_unreal_426_engine.h has the offsets and includes this file.
// 417 is for 4.17 to 4.21 and Jedi: Survivor's 4.26, 426 for 4.26 and 4.27. Games that hold the view through the view target (all but the two Jedi games) also
// use fc_unreal_target.h: 426 includes it, a 417 game does so itself.
#pragma once
#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include "fc_log.h"
#include "fc_frame.h"

struct FString { const wchar_t* data; int num; int max; };
typedef void (*ExecuteConsoleCommandFn)(void* worldContext, const FString* cmd, void* pc);
typedef bool (*IsGamePausedFn)(void* worldContext);
typedef bool (*SetGamePausedFn)(void* worldContext, bool paused);
typedef void (*SetViewTargetFn)(void* pc, void* target, float blendTime, int blendFunc, float blendExp, bool lockOutgoing);

// Filled by the game's code search.
static u8* g_imageLo;     // the exe in memory
static u8* g_imageHi;
static ExecuteConsoleCommandFn g_exec;
static IsGamePausedFn g_isPaused;
static SetGamePausedFn g_setPaused;
static void** g_gengine;  // address of the GEngine global
static DWORD g_gameThread;
static HWND g_hwnd;
static WNDPROC g_orig;    // the game's window procedure
static bool g_ok;         // everything the camera needs was found
static bool g_paused;     // the game is paused (looked up once a frame)

// ---- the camera ----
struct MinimalView { float x, y, z, pitch, yaw, roll, fov; };  // start of FMinimalViewInfo
static struct {
    bool on;
    void *pc, *pcm, *world;   // the controller, camera manager and level it was opened in
    float x, y, z, pitch, yaw, roll, fov, startFov;
    bool fr;              // FreeRotation: the view's directions are F (pitch / yaw / roll written from it each frame)
    fc::Frame F;
    float frP, frY, frR;  // the rotator last taken from F (anything else changed it: F is built again from it)
    float gameLockedFov;  // the game's LockedFOV (0 = none), given back at switch-off
    float speed;
    LARGE_INTEGER last;
    bool looking;
    bool lookAlways;      // MouseLook=always (default): mouse look without a button
    POINT anchor;         // where the pointer is held while looking
    long dx, dy;
    bool rearm;           // level changed while on: switch on again once the new level's controller is stable
    void* rearmPc;
    int rearmFrames;
    bool wePaused;        // opening the camera paused the game, so closing it unpauses
    bool wasPaused;       // the game was already paused (its pause menu), so closing leaves it paused
    void* hiddenHud;      // the HUD whose bShowHUD the camera cleared
    bool keepPP;          // KeepLook: start from the previous camera's picture settings, else drop them
} C;

// What the DLL was doing (for the log when something goes wrong).
static const char* g_stage = "";

// __except filter: faults in the DLL's own reads are handled; an Unreal fatal error (RaiseException(1) from
// UE_LOG Fatal / check) is passed on, so the game reports it as it would without the DLL.
static int ex_filter(unsigned code) {
    if (code == 1) {
        logf("Unreal fatal error (exception code 1) while the free camera was %s: passed on to the game", g_stage);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static bool is_paused(void* pc) { return g_isPaused && g_isPaused(pc); }
static bool set_paused(void* pc, bool p) { return g_setPaused && g_setPaused(pc, p); }

// FPostProcessSettings.WeightedBlendables.Array
struct Blendable { float w; u32 pad; void* obj; };
struct BlendArray { Blendable* data; int num, max; };

// Where fc_unreal_lens.h's settings are in FPostProcessSettings, one table per engine version: LENS[NLENS].
enum { L_SENSOR, L_MINFSTOP, L_SHUTTER, NLENS };   // DepthOfFieldSensorWidth, DepthOfFieldMinFstop, CameraShutterSpeed
struct LensField { int off, bitByte; u8 bitMask; };

// The post-process volumes' interface, IInterface_PostProcessVolume: GetProperties is vtable +0x18, EncompassesPoint +0x10.
// 0x18 bytes are written, 0x1C in Fallen Order; room to spare.
struct PPVProps { u8* settings; float priority, blendRadius, blendWeight; u8 enabled, unbound, pad[2]; u32 extra[4]; };
typedef PPVProps* (*PPVGetProps_t)(void* self, PPVProps* out);
typedef bool (*PPVEncompasses_t)(void* self, const float* point, float sphereRadius, float* outDist);

// How much a volume counts at the camera's place, 0 = not at all (UWorld::AddPostProcessingSettings' rule); fills in its properties.
static float volume_weight(void* v, PPVProps* pr) {
    void** vt = *(void***)v;
    *pr = {};
    ((PPVGetProps_t)vt[3])(v, pr);
    if (!pr->enabled || !pr->settings) return 0;
    float w = pr->blendWeight < 0 ? 0 : pr->blendWeight > 1 ? 1 : pr->blendWeight;
    if (!pr->unbound) {
        float pt[3] = {C.x, C.y, C.z}, dist = 0;
        ((PPVEncompasses_t)vt[2])(v, pt, 0.0f, &dist);
        if (dist < 0 || dist > pr->blendRadius) return 0;
        if (pr->blendRadius >= 1) w *= 1 - dist / pr->blendRadius;
    }
    return w;
}

// ---- finding code ----
// "48 8B ?? 0F" -> bytes, -1 for ??.
static int parse_bytes(const char* pat, int* out) {
    int n = 0;
    for (const char* p = pat; *p;) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (p[0] == '?') { out[n++] = -1; p += 2; }
        else { out[n++] = (int)strtoul(p, nullptr, 16); p += 2; }
    }
    return n;
}

// Where the pattern is; null if nowhere, 1 if in more than one place.
static u8* find_pattern(u8* start, size_t size, const char* pat) {
    int bytes[128];
    int n = parse_bytes(pat, bytes);
    u8* hit = nullptr;
    for (size_t i = 0; i + n <= size; i++) {
        int k = 0;
        while (k < n && (bytes[k] < 0 || start[i + k] == bytes[k])) k++;
        if (k == n) {
            if (hit) return (u8*)1;  // not unique
            hit = start + i;
        }
    }
    return hit;
}

static void image_bounds() {
    g_imageLo = (u8*)GetModuleHandleW(nullptr);
    g_imageHi = g_imageLo + ((IMAGE_NT_HEADERS*)(g_imageLo + ((IMAGE_DOS_HEADER*)g_imageLo)->e_lfanew))->OptionalHeader.SizeOfImage;
}
// Where the pattern is in the exe's code; null (and a log line about `what`) unless it is in exactly one place.
static u8* find_code_pattern(const char* pat, const char* what) {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_imageLo + ((IMAGE_DOS_HEADER*)g_imageLo)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u8* hit = nullptr;
    for (int i = 0; i < nt->FileHeader.NumberOfSections && !hit; i++)
        if (memcmp(s[i].Name, ".text", 6) == 0) hit = find_pattern(g_imageLo + s[i].VirtualAddress, s[i].Misc.VirtualSize, pat);
    if (hit && hit != (u8*)1) return hit;
    logf("%s: code pattern %s", what, hit ? "not unique" : "not found");
    return nullptr;
}

static void* rd(void* obj, int off) { return *(void**)((u8*)obj + off); }
static bool in_image(void* p) { return (u8*)p >= g_imageLo && (u8*)p < g_imageHi; }

// UFunction exec thunk by name: UE's native-function table pairs a pointer to the ASCII name with the
// thunk. Each name has two such entries; the other one is a short getter starting `sub rsp,28h; mov rax,[rip+..]`.
static u8* find_thunk(const char* name) {
    u8* base = g_imageLo;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    int nsec = nt->FileHeader.NumberOfSections;
    size_t n = strlen(name) + 1;  // with the terminating zero
    for (int i = 0; i < nsec; i++) {  // only the sections: gaps between them may be unreadable
        u8* lo = base + s[i].VirtualAddress;
        u8* hi = lo + s[i].Misc.VirtualSize;
        for (u8* p = lo + 1; p + n < hi; p++) {
            if (p[0] != (u8)name[0] || p[-1] != 0 || memcmp(p, name, n) != 0) continue;
            for (int j = 0; j < nsec; j++) {
                u8* qlo = base + s[j].VirtualAddress;
                u8* qhi = qlo + s[j].Misc.VirtualSize;
                for (u8* q = qlo; q + 16 <= qhi; q += 8) {
                    if (*(u8**)q != p) continue;
                    u8* thunk = *(u8**)(q + 8);
                    if (thunk < base || thunk >= g_imageHi) continue;
                    if (memcmp(thunk, "\x48\x83\xEC\x28\x48\x8B\x05", 7) == 0) continue;  // the getter
                    return thunk;
                }
            }
        }
    }
    logf("free camera: %s not found in the native-function table", name);
    return nullptr;
}

// Target of the last `call rel32` (E8) before the function's `ret; int3`.
static u8* last_call(u8* fn) {
    if (!fn) return nullptr;
    u8* target = nullptr;
    for (int k = 0; k < 0x200 && !(fn[k] == 0xC3 && fn[k + 1] == 0xCC); k++)
        if (fn[k] == 0xE8) {
            u8* t = fn + k + 5 + *(int*)(fn + k + 1);
            if (t >= g_imageLo && t < g_imageHi) target = t;
        }
    return target;
}

// ---- objects ----
// A pointer the game might have freed while the camera was on: vtable inside the exe and not being destroyed
// (UObject.ObjectFlags +8: RF_BeginDestroyed 0x8000, RF_FinishDestroyed 0x10000).
static bool looks_alive(void* obj) {
    if (!obj) return false;
    __try {
        u8* vt = *(u8**)obj;
        if (vt < g_imageLo || vt >= g_imageHi) return false;
        return (*(unsigned*)((u8*)obj + 8) & 0x18000) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// An object's class as its vtable's place in the exe; 0 = no object, 1 = not one of the exe's.
static u64 vt_of(void* obj) {
    if (!obj) return 0;
    __try {
        u8* vt = *(u8**)obj;
        return (vt >= g_imageLo && vt < g_imageHi) ? (u64)(vt - g_imageLo) : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}

// The local player's controller, or null (logs why unless quiet).
static void* local_controller(void** viewportOut, bool quiet = false) {
    void* engine = *g_gengine;
    if (!engine) { if (!quiet) logf("GEngine not set yet"); return nullptr; }
    void* vp = rd(engine, OFF_ENGINE_GAMEVIEWPORT);
    if (!vp) { if (!quiet) logf("no GameViewport"); return nullptr; }
    void* gi = rd(vp, OFF_VIEWPORT_GAMEINSTANCE);
    if (!gi) { if (!quiet) logf("no GameInstance"); return nullptr; }
    void** players = (void**)rd(gi, OFF_GAMEINSTANCE_LOCALPLAYERS);
    int count = *(int*)((u8*)gi + OFF_GAMEINSTANCE_LOCALPLAYERS + 8);
    if (!players || count < 1) { if (!quiet) logf("no local players (%d)", count); return nullptr; }
    void* lp = players[0];
    if (rd(lp, OFF_LOCALPLAYER_VIEWPORTCLIENT) != vp) {
        if (!quiet) logf("sanity check failed: LocalPlayer.ViewportClient %p != GameViewport %p (offsets wrong?)",
                         rd(lp, OFF_LOCALPLAYER_VIEWPORTCLIENT), vp);
        return nullptr;
    }
    *viewportOut = vp;
    return rd(lp, OFF_PLAYER_PLAYERCONTROLLER);
}

// ---- console commands, window ----
static void run(void* vp, void* pc, const wchar_t* cmd) {
    FString s = {cmd, (int)wcslen(cmd) + 1, (int)wcslen(cmd) + 1};
    g_exec(vp, &s, pc);
}

static BOOL CALLBACK find_window(HWND h, LPARAM out) {
    DWORD pid;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
    wchar_t cls[64];
    GetClassNameW(h, cls, 64);
    if (wcscmp(cls, L"UnrealWindow") != 0) return TRUE;
    *(HWND*)out = h;
    return FALSE;
}
