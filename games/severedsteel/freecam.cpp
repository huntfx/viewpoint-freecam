// F5 free camera for Severed Steel (Unreal Engine 4.27): stand-in dsound.dll.
//
// Loaded as dsound.dll next to the game's exe (install.ps1 puts it there; the game imports that Windows DLL, and Windows
// looks in the exe's folder first). Every export jumps to the original (stubs from proxies/dsound/, fc_proxy.h). Not
// xinput1_3.dll as in the other Unreal games, because this game ships its own copy of that one.
//
// Same engine version and method as games/redout/: a background thread finds the engine's functions by byte pattern and
// by name in its native-function table, then subclasses the game window ("UnrealWindow"). Window messages are handled on
// the game thread, so engine code can be called from there:
//   PC = GEngine->GameViewport->GameInstance->LocalPlayers[0]->PlayerController
// Offsets come from the exe's reflection tables, or from the code named next to them.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <intrin.h>
#include "proxies/dsound/stub_names.h"
#include "freecam_common.h"   // common/viewpoint-freecam: log, settings files
#include "fc_pad_unreal.h"
#include "fc_rawmouse.h"
#include "fc_unreal_dof.h"
using fc::logf;

typedef unsigned char u8;
typedef unsigned long long u64;
typedef unsigned int u32;

extern "C" void* g_real[];


// ---- engine access ----
struct FString { const wchar_t* data; int num; int max; };
typedef void (*ExecuteConsoleCommandFn)(void* worldContext, const FString* cmd, void* pc);

static ExecuteConsoleCommandFn g_exec;
static void** g_gengine;  // address of the GEngine global

const int OFF_ENGINE_GAMEVIEWPORT = 0x780;
const int OFF_VIEWPORT_GAMEINSTANCE = 0x80;
const int OFF_GAMEINSTANCE_LOCALPLAYERS = 0x38;
const int OFF_PLAYER_PLAYERCONTROLLER = 0x30;
const int OFF_LOCALPLAYER_VIEWPORTCLIENT = 0x70;
const int OFF_VIEWPORT_WORLD = 0x78;

// ExecuteConsoleCommand's start; bytes 0x1b.. are `mov rcx, [rip+disp32]` loading GEngine.
static const char EXEC_PATTERN[] =
    "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B FA 49 8B D8 48 8B D1 45 33 C0 "
    "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B F0 48 85 DB 75 ?? 48 85 C0 74 ?? 48 8B C8 E8";

static u8* find_pattern(u8* start, size_t size, const char* pat) {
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
            if (hit) return (u8*)1;  // not unique
            hit = start + i;
        }
    }
    return hit;
}

static bool find_engine() {
    u8* base = (u8*)GetModuleHandleW(nullptr);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (memcmp(s->Name, ".text", 5) != 0) continue;
        u8* hit = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, EXEC_PATTERN);
        if (hit == (u8*)1) { logf("pattern not unique"); return false; }
        if (!hit) { logf("pattern not found"); return false; }
        g_exec = (ExecuteConsoleCommandFn)hit;
        u8* mov = hit + 0x1b;
        g_gengine = (void**)(mov + 7 + *(int*)(mov + 3));
        logf("ExecuteConsoleCommand at exe+0x%llx, GEngine global at exe+0x%llx",
             (u64)(hit - base), (u64)((u8*)g_gengine - base));
        return true;
    }
    logf("no .text section");
    return false;
}

static void* rd(void* obj, int off) { return *(void**)((u8*)obj + off); }

// Returns the local player's current controller, or null (logs why).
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

const int OFF_PC_MYHUD = 0x2B0;         // APlayerController.MyHUD (reflection)
const int OFF_CONTROLLER_PAWN = 0x250;  // AController.Pawn (reflection)

static void run(void* vp, void* pc, const wchar_t* cmd) {
    FString s = {cmd, (int)wcslen(cmd) + 1, (int)wcslen(cmd) + 1};
    g_exec(vp, &s, pc);
}

typedef bool (*IsGamePausedFn)(void* worldContext);
typedef bool (*SetGamePausedFn)(void* worldContext, bool paused);
static IsGamePausedFn g_isPaused;
static SetGamePausedFn g_setPaused;

// Pause key / panel row.
static void toggle_pause() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc || !g_isPaused || !g_setPaused) return;
        bool want = !g_isPaused(pc);
        g_setPaused(pc, want);
        logf("pause: %s", g_isPaused(pc) != want ? "refused by the game" : want ? "on" : "off");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx while pausing", GetExceptionCode());
    }
}

// ---- settings: %APPDATA%\viewpoint-freecam\SeveredSteel.ini + the shared settings.ini ----
static struct {
    float speed = 1000;
    char prt[256] = "HighResShot 1";
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (1000 = 10 m/s). The mouse wheel changes it."},
    {"Commands", "PrintScreen", fc::ST_STR, RS.prt, sizeof RS.prt, "Console command run by Print Screen: a screenshot, saved under %LOCALAPPDATA%\\ThankYouVeryCool\\Saved\\Screenshots\\\n(HighResShot 2 = twice the resolution). Works with the camera off too."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static const char GAME_ID[] = "SeveredSteel";   // settings file and log
static void load_settings() { fc::loadSettings(GAME_ID, "Severed Steel", kSettings, kSettingCount); }   // called once

// Keys the window hook takes from the game (PrintScreen: handled apart).
static bool is_action_key(WPARAM wp) { return (int)wp == fc::K.open || (int)wp == fc::K.pause; }

static void screenshot() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        wchar_t w[256];
        MultiByteToWideChar(CP_UTF8, 0, RS.prt, -1, w, 256);
        if (!pc || !w[0]) return;
        logf("PrintScreen: %s", RS.prt);
        run(vp, pc, w);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx while taking a screenshot", GetExceptionCode());
    }
}

// ---- window hook ----
static HWND g_hwnd;
static WNDPROC g_orig;

// ---- free camera (F5) ----
// The game's own controller stays in charge (the engine's own debug camera swaps it and doesn't
// move in menus). Instead:
//   1. the camera manager's view target is set to the game's controller itself (not a CameraActor,
//      whose camera component would win over everything else), via APlayerController::SetViewTargetWithBlend
//      (virtual; slot read from its exec thunk at run time);
//   2. the camera manager's CameraStyle is set to the engine's NAME_Fixed: UpdateViewTarget then puts the
//      view target's previous POV back unchanged every frame (static FName found by pattern in that code);
//   3. once per frame (after the game thread's message pump, through an import hook on PeekMessageW)
//      the DLL writes its own position / rotation / FOV into ViewTarget.POV and the camera cache.
// Input is read by the DLL (keys polled, mouse deltas from raw input), not through Unreal, so it works
// in menus too; the keys used are hidden from the game while the camera is on.
const int OFF_PC_CAMERAMANAGER = 0x2B8;         // APlayerController.PlayerCameraManager (reflection)
const int OFF_PCM_CAMERASTYLE = 0x230;          // APlayerCameraManager.CameraStyle (FName; from UpdateViewTarget's code)
const int OFF_PCM_VIEWTARGET = 0xE90;           // APlayerCameraManager.ViewTarget (FTViewTarget: Target +0, POV +0x10)
const int OFF_PCM_PENDINGVIEWTARGET = 0x14A0;   // .PendingViewTarget (set while a blend is running)
const int OFF_PCM_CAMERACACHE = 0x1AE0;         // .CameraCachePrivate (FCameraCacheEntry: Timestamp, POV +0x10)
const int OFF_POV = 0x10;
// APlayerCameraManager.LockedFOV (not reflected; GetFOVAngle = vtable +0x6D0 reads `[rcx+0x23C]`, right
// after DefaultFOV 0x238). When > 0 the renderer uses it instead of the view's FOV, so it is kept at 0 while the camera
// is on and the game's value is given back at switch-off.
const int OFF_PCM_LOCKEDFOV = 0x23C;
struct MinimalView { float x, y, z, pitch, yaw, roll, fov; };  // start of FMinimalViewInfo
const int OFF_POV_PPWEIGHT = 0x38;  // FMinimalViewInfo.PostProcessBlendWeight (reflection; settings follow at +0x40)

// UpdateViewTarget: `mov rax,[rbx+0x230]` (CameraStyle); `cmp rax,[rip+NAME_Fixed]`; jne; lea rdx,[rbp+0x5C0] (saved POV)...
static const char FIXED_PATTERN[] =
    "48 8B 83 30 02 00 00 48 3B 05 ?? ?? ?? ?? 75 ?? 48 8D 95 C0 05 00 00 48 8D 4F 10 E8";
// UWorld::InsertPostProcessVolume:
// movsxd rbx,[rcx+PostProcessVolumes.Num]; ...; call [rax+18h] (the volume interface's GetProperties).
static const char PPV_PATTERN[] =
    "48 8B 02 4C 8B F2 48 63 99 ?? ?? ?? ?? 48 8D 54 24 20 4C 8B F9 0F 29 74 24 40 49 8B CE FF 50 18";
static int g_offPPVolumes;  // UWorld.PostProcessVolumes (TArray of interface pointers)

// Where the player's view is handed to the renderer (ULocalPlayer::CalcSceneViewInitOptions), the camera manager's
// bGameCameraCutThisFrame (+0x27E0, bit 10) is copied: `mov ecx,[rax+27E0h]; shr ecx,0Ah; and cl,1; mov [rdi+1DCh],cl`.
// A frame marked as a cut starts temporal anti-aliasing over, so it comes out jagged. The game's own cameras keep
// running behind ours while the world isn't paused and can set the bit; `and cl,1` is made `and cl,0` while flying.
static const char CUT_PATTERN[] = "8B 88 ?? ?? ?? ?? C1 E9 0A 80 E1 01 88 8F";
static u8* g_cutMask;   // the instruction's 1
static void stunt_find();
static void outline_find();
static void squash_find();
static void ignore_camera_cuts(bool ignore) {
    DWORD old;
    if (!g_cutMask || !VirtualProtect(g_cutMask, 1, PAGE_EXECUTE_READWRITE, &old)) return;
    *g_cutMask = ignore ? 0 : 1;
    VirtualProtect(g_cutMask, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_cutMask, 1);
}

typedef void (*SetViewTargetFn)(void* pc, void* target, float blendTime, int blendFunc, float blendExp, bool lockOutgoing);
static u64* g_nameFixed;        // static FName, filled the first time the engine reaches that code
static int g_slotSetViewTarget;  // byte offset in the controller's vtable
static DWORD g_gameThread;
const int OFF_HUD_FLAGS = 0x228;  // AHUD.bShowHUD = bit 0x02 of this byte (reflection SetBitFunc: or byte [rcx+0x228],2)
const u8 HUD_SHOW_BIT = 0x02;

static struct {
    bool on;
    void* pc;
    void* pcm;
    void* world;
    void* restoreTarget;  // what the game wants as view target (given back at switch-off)
    u64 restoreStyle;
    float x, y, z, pitch, yaw, fov, startFov;
    bool fr;              // FreeRotation: the view's directions are F (pitch / yaw / P.roll written from it each frame)
    fc::Frame F;
    float frP, frY, frR;  // the rotator last taken from F (anything else changed it: F is built again from it)
    float gameLockedFov;  // the game's LockedFOV (0 = none), given back at switch-off
    float speed, mouse;
    LARGE_INTEGER last;
    bool looking;
    bool lookAlways;  // MouseLook=always (default): mouse look without a button
    bool rearm;                   // level changed while on: switch on again once the new level's controller is stable
    void* rearmPc;
    int rearmFrames;
    bool wePaused;    // F5 paused the game (PauseOnOpen=1), so F5 off unpauses it
    bool wasPaused;   // the game was already paused at F5 (its pause menu), so F5 off leaves it paused
    void* hiddenHud;  // the HUD whose bShowHUD F5 cleared
    float ppWeight;   // the view's post-process weight at switch-on (depth of field and other picture settings)
    bool keepPP;      // KeepLook: start from that post-process, else drop it
    POINT anchor;
    long dx, dy;
    int retakes;
} C;

static u8* g_imageLo;
static u8* g_imageHi;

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

static bool find_freecam_code() {
    u8* base = (u8*)GetModuleHandleW(nullptr);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    g_imageLo = base;
    g_imageHi = base + nt->OptionalHeader.SizeOfImage;
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    bool ok = true;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (memcmp(s->Name, ".text", 5) != 0) continue;
        u8* hit = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, FIXED_PATTERN);
        if (!hit || hit == (u8*)1) { logf("free camera: NAME_Fixed pattern %s", hit ? "not unique" : "not found"); ok = false; }
        else {
            g_nameFixed = (u64*)(hit + 14 + *(int*)(hit + 10));
            logf("free camera: NAME_Fixed static at exe+0x%llx", (u64)((u8*)g_nameFixed - base));
        }
        u8* cut = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, CUT_PATTERN);
        if (!cut || cut == (u8*)1) logf("camera cuts: pattern %s; the game's stay on while flying", cut ? "not unique" : "not found");
        else { g_cutMask = cut + 11; logf("camera cuts: flag copied to the renderer at exe+0x%llx", (u64)(cut - base)); }
        u8* pv = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, PPV_PATTERN);
        if (!pv || pv == (u8*)1) logf("scene post-process: InsertPostProcessVolume pattern %s (panel shows engine defaults)", pv ? "not unique" : "not found");
        else {
            g_offPPVolumes = *(int*)(pv + 9) - 8;  // the Num field follows the data pointer
            logf("scene post-process: UWorld.PostProcessVolumes at +0x%x (InsertPostProcessVolume exe+0x%llx)", g_offPPVolumes, (u64)(pv - base));
        }
    }
    // SetViewTargetWithBlend's exec thunk ends with `call [r8+slot]` (41 FF 90 disp32) into the controller's vtable.
    u8* thunk = find_thunk("SetViewTargetWithBlend");
    for (int k = 0; thunk && k < 0x200 && !(thunk[k] == 0xC3 && thunk[k + 1] == 0xCC); k++)
        if (thunk[k] == 0x41 && thunk[k + 1] == 0xFF && thunk[k + 2] == 0x90) {
            g_slotSetViewTarget = *(int*)(thunk + k + 3);
            logf("free camera: SetViewTargetWithBlend thunk exe+0x%llx, vtable slot 0x%x", (u64)(thunk - base), g_slotSetViewTarget);
            break;
        }
    // UGameplayStatics::IsGamePaused / SetGamePaused(WorldContext[, bool]): the last direct call in each thunk.
    g_isPaused = (IsGamePausedFn)last_call(find_thunk("IsGamePaused"));
    g_setPaused = (SetGamePausedFn)last_call(find_thunk("SetGamePaused"));
    logf("free camera: IsGamePaused at exe+0x%llx, SetGamePaused at exe+0x%llx",
         g_isPaused ? (u64)((u8*)g_isPaused - base) : 0, g_setPaused ? (u64)((u8*)g_setPaused - base) : 0);
    stunt_find();
    outline_find();
    squash_find();
    if (!g_slotSetViewTarget) { logf("free camera: SetViewTargetWithBlend not found"); ok = false; }
    return ok;
}

// The game's own view-target changes while the camera is on: every route (Blueprint SetViewTargetWithBlend, C++
// APlayerController::SetViewTarget, sequencer camera cuts) ends in the virtual
// APlayerCameraManager::SetViewTarget(NewTarget, TransitionParams*), vtable slot 0x768. That slot is patched; the hook
// lets the game's call run (its camera manager may do its own bookkeeping there), remembers what the game wanted (given
// back at switch-off) and takes the view back straight away, before anything is drawn.
const int SLOT_PCM_SETVIEWTARGET = 0x768;
typedef void (*PcmSetViewTargetFn)(void* pcm, void* target, void* params);
static struct { void** vt; PcmSetViewTargetFn orig; } g_svt[8];
static int g_svtCount;
static bool g_ownCall;
static int g_blocked;

static PcmSetViewTargetFn svt_orig(void* pcm) {
    void** vt = *(void***)pcm;
    for (int i = 0; i < g_svtCount; i++)
        if (g_svt[i].vt == vt) return g_svt[i].orig;
    return nullptr;
}

static void set_view_target(void* pc, void* target);
static void write_view(void* pcm);

static void svt_hook(void* pcm, void* target, void* params) {
    PcmSetViewTargetFn orig = svt_orig(pcm);
    if (C.on && pcm == C.pcm && !g_ownCall) {
        if (target && target != C.pc) C.restoreTarget = target;
        if (g_blocked++ < 20)
            logf("game's view-target change to %p let through, view taken back (return address exe+0x%llx)", target,
                 (u64)((u8*)_ReturnAddress() - g_imageLo));
        if (orig) orig(pcm, target, params);
        set_view_target(C.pc, C.pc);
        // A new view target starts with the camera manager's DefaultFOV (AssignViewTarget), after this frame's own
        // write; the game does this every frame while it isn't paused, so the field of view was the default one then.
        write_view(pcm);
        return;
    }
    if (orig) orig(pcm, target, params);
}

static void hook_svt(void* pcm) {
    void** vt = *(void***)pcm;
    for (int i = 0; i < g_svtCount; i++)
        if (g_svt[i].vt == vt) return;
    if (g_svtCount == 8) { logf("free camera: too many camera manager classes, SetViewTarget not hooked"); return; }
    void** slot = &vt[SLOT_PCM_SETVIEWTARGET / 8];
    u8* fn = (u8*)*slot;
    if (fn < g_imageLo || fn >= g_imageHi) { logf("free camera: camera manager vtable slot 0x768 not in the exe (%p)", fn); return; }
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) { logf("free camera: VirtualProtect failed (%lu)", GetLastError()); return; }
    g_svt[g_svtCount].vt = vt;
    g_svt[g_svtCount].orig = (PcmSetViewTargetFn)fn;
    g_svtCount++;
    *slot = (void*)svt_hook;
    VirtualProtect(slot, 8, old, &old);
    logf("free camera: camera manager vtable exe+0x%llx: SetViewTarget (exe+0x%llx) hooked",
         (u64)((u8*)vt - g_imageLo), (u64)(fn - g_imageLo));
}

static void set_view_target(void* pc, void* target) {
    void** vt = *(void***)pc;
    g_ownCall = true;
    ((SetViewTargetFn)vt[g_slotSetViewTarget / 8])(pc, target, 0.0f, 0, 0.0f, false);
    g_ownCall = false;
}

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

static void apply_fixed_style(void* pcm) {
    u64 fixed = *g_nameFixed;
    if (!fixed) return;  // not initialized yet: the engine does that on the next frame
    u64* style = (u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE);
    if (*style != fixed) { C.restoreStyle = *style; *style = fixed; }
}

static u64 vt_of(void* obj) {
    if (!obj) return 0;
    __try {
        u8* vt = *(u8**)obj;
        return (vt >= g_imageLo && vt < g_imageHi) ? (u64)(vt - g_imageLo) : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}

struct Blendable { float w; u32 pad; void* obj; };
struct BlendArray { Blendable* data; int num, max; };

// ---- settings panel (Tab): picture settings ----
// Written into the view's FMinimalViewInfo.PostProcessSettings (+0x40) with their bOverride_ bits every frame. The previous
// camera's settings are noted when the camera goes on and are the starting point (KeepLook=1), or only the rows changed
// here apply (KeepLook=0).
const int OFF_ACTOR_ROOT = 0x130;      // AActor.RootComponent
const int OFF_SCENE_LOCATION = 0x1D0;  // USceneComponent.ComponentToWorld's translation (as K2_GetActorLocation reads it)
const int OFF_PP_BLENDABLES = 0x550;   // FPostProcessSettings.WeightedBlendables.Array (16-byte {Weight, Object})
const int OFF_POV_PP = 0x40;
const int OFF_PP_SENSORWIDTH = 0x480, OFF_PP_MINFSTOP = 0x30C;  // DepthOfFieldSensorWidth (bit 0x16/0x80), MinFstop
// CameraShutterSpeed (1/s, bit 0x09/0x20, engine default 60). With manual exposure the picture's brightness follows
// f-number^2 * shutter * 100 / ISO, and the renderer uses the shutter for nothing else: scaled along with the f-number, so
// Intensity changes only the depth of field.
const int OFF_PP_SHUTTER = 0x300;
const float SHUTTER_DEF = 60;
const int PP_BITS = 0x20;  // bOverride_ bits: bytes 0..0x1F (0x20: one other bit, 0x21.. BloomMethod, AutoExposureMethod)

enum RowKind { K_SPEED, K_FOV, K_ROLL, K_FREE, K_LOOK, K_PAUSE, K_DOF, K_PP, K_VEC, K_BLUR, K_AF, K_SL, K_SLI };
struct Row {
    const wchar_t* cat;
    const wchar_t* name;
    RowKind kind;
    int off;            // field offset in FPostProcessSettings
    int bitByte; u8 bitMask;
    float lo, hi, step;  // step: added per press (multiplied for `mul`); Shift = 5 steps
    float def;           // shown when the field isn't overridden. Picture rows: the engine's own default
    const wchar_t* fmt;
    bool mul;
};
static constexpr Row ROWS[] = {
    {L"Camera", L"Speed", K_SPEED, 0, 0, 0, 1, 100000000, 1.25f, 1000, L"%.1f m/s", true},   // cm/s, shown in m/s
    {L"Camera", fc::LOOK_ROW, K_LOOK, 0, 0, 0, 0, 0, 0, 0, nullptr},
    {L"Camera", L"Field of view", K_FOV, 0, 0, 0, 1, 179, 1, 90, L"%.1f\u00b0"},
    {L"Camera", L"Roll", K_ROLL, 0, 0, 0, -180, 180, 1, 0, L"%.1f\u00b0"},
    {L"Camera", L"Free rotation", K_FREE, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Camera", fc::PAUSE_ROW, K_PAUSE, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Depth of field", L"Depth of field", K_DOF, 0x484, 0x16, 0x08, 0, 1, 1, 0, nullptr},
    // focal distance follows the camera's distance to the player
    {L"Depth of field", L"Focus on player", K_AF, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Depth of field", L"Focal distance", K_PP, 0x484, 0x16, 0x08, 1, 10000000, 1.1f, 500, L"%.0f", true},
    // One row for f-number and sensor width (fc_panel.h, BLUR_ROW). Offset, bit and default are the f-number's.
    {L"Depth of field", fc::BLUR_ROW, K_BLUR, 0x308, 0x16, 0x10, 0.01f, fc::BLUR_MAX, fc::BLUR_STEP, fc::BLUR_FSTOP, L"%.2f", true},
    // Exposure: 1, from r.DefaultFeature.AutoExposure.Bias (the game's config doesn't change it).
    {L"Picture", L"Exposure", K_PP, 0x314, 0x0A, 0x80, -15, 15, 0.1f, 1, L"%+.2f"},
    {L"Picture", L"Brightness", K_VEC, 0x60, 0x00, 0x40, 0, 20, 0.05f, 1, L"%.2f"},
    {L"Picture", L"Contrast", K_VEC, 0x40, 0x00, 0x10, 0, 20, 0.05f, 1, L"%.2f"},
    {L"Picture", L"Highlights", K_PP, 0x170, 0x03, 0x01, -10, 10, 0.05f, 0.5f, L"%.2f"},
    {L"Picture", L"Shadows", K_PP, 0x464, 0x16, 0x01, 0, 100, 0.1f, 1, L"%.2f"},
    {L"Picture", L"Temperature", K_PP, 0x24, 0x00, 0x02, 500, 50000, 250, 6500, L"%.0f K"},
    {L"Picture", L"Tint", K_PP, 0x28, 0x00, 0x04, -10, 10, 0.05f, 0, L"%+.2f"},
    {L"Effects", L"Vignette", K_PP, 0x400, 0x0C, 0x08, 0, 10, 0.05f, 0.4f, L"%.2f"},
    {L"Effects", L"Chromatic aberration", K_PP, 0x214, 0x05, 0x40, 0, 100, 0.1f, 0, L"%.2f"},
    {L"Effects", L"Aberration offset", K_PP, 0x218, 0x05, 0x80, 0, 1, 0.05f, 0, L"%.2f"},
    {L"Effects", L"Grain", K_PP, 0x408, 0x0C, 0x10, 0, 10, 0.05f, 0, L"%.2f"},
    // the lines the game shows during stunts (not post-process fields; see "stunt lines" below)
    {L"Effects", L"Stunt lines", K_SL, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Effects", L"Stunt intensity", K_SLI, 0, 0, 0, 0, 100, 0.05f, 1, L"%.2f"},   // 1 = the game's own
};
const int R_LOOK = 1, R_PAUSE = 5, R_DOF = 6, R_AF = 7, R_FD = 8, R_BLUR = 9, R_CA = 18, R_CAO = 19, R_SL = 21, R_SLI = 22;
static bool g_paused;   // the game is paused (looked up once a frame)
const int NROWS = sizeof ROWS / sizeof ROWS[0];
static_assert(ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_FD].off == 0x484 && ROWS[R_FD].kind == K_PP && ROWS[R_DOF].kind == K_DOF && ROWS[R_AF].kind == K_AF && ROWS[R_BLUR].kind == K_BLUR &&
              ROWS[R_CA].off == 0x214 && ROWS[R_CAO].off == 0x218 && ROWS[R_SL].kind == K_SL && ROWS[R_SLI].kind == K_SLI, "row indices");

static struct {
    bool set[NROWS];       // changed here (cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    u8 snapBits[PP_BITS];  // previous camera's override bits and the managed fields, at switch-on
    float snapF[NROWS][4];
    float snapMinFstop;    // not rows, but written with the intensity
    float snapSensor;
    float snapShutter;     // not a row, but scaled with the f-number
    void* snapBlend[16];
    int snapBlendN;
    float roll;
} P;

// autofocus: the controller's pawn (the player) and the camera's distance to its root, every frame
static struct { bool avail; float dist; void* pawn; } AF;
static bool af_on() { return AF.avail && P.set[R_AF] && P.val[R_AF] != 0; }

// ---- stunt lines ----
// The game's screen effects belong to one actor (its class: Chameleon), which adds a dynamic instance of each effect's
// material to the level's post-process volume (weight 1). The stunt lines' instance is always there; the player's own update
// sets its MainBlend parameter to 0 or 1 every frame while the game runs. So the game's instance is left alone: while a row is
// set, the volume's entry holds an instance of our own (lines on) or weight 0 (lines off), and it is put back after.
const int OFF_PLAYER_CHAMELEON = 0x15C8;    // the player's .Chameleon (reflection)
const int OFF_CH_LINEMATERIAL = 0x270;      // AChameleon.SpeedLineMaterial
const int OFF_CH_VOLUME = 0x430;            // .PostProcessVolume
const int OFF_CH_LINEMID = 0x460;           // .SpeedLineDynamicMaterial
const int OFF_PPV_BLENDABLES = 0x7B0;       // APostProcessVolume.Settings (+0x260) .WeightedBlendables (+0x550)
const int OFF_MI_SCALARS = 0xE0;            // UMaterialInstance.ScalarParameterValues: 0x24 bytes each, name +0, value +0x10
static const char MIDCREATE_PATTERN[] =     // UMaterialInstanceDynamic::Create(parent, outer)
    "48 89 5C 24 08 57 48 83 EC 60 48 8B DA 48 8B F9 48 85 D2 75 08 E8 ?? ?? ?? ?? 48 8B D8 48 8D 15 ?? ?? ?? ?? "
    "48 8B CB E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D0 48 8D 4C 24 20 E8 ?? ?? ?? ?? 48 8D 4C 24 20 48 89 5C 24 28 "
    "E8 ?? ?? ?? ?? 45 33 C0 48 8B D7";
static const char MIDSCALAR_PATTERN[] =     // ::SetScalarParameterValue(FName, float); the vector / texture ones differ only after it
    "48 83 EC 38 48 89 54 24 20 48 8D 54 24 20 C6 44 24 28 02 C7 44 24 2C FF FF FF FF E8 ?? ?? ?? ?? 48 83 C4 38 C3 "
    "CC CC CC CC CC CC CC CC CC CC CC E9 ?? ?? ?? ?? CC CC CC CC CC CC CC CC CC CC CC 48 89 5C 24 10 48 89 6C 24 18 "
    "56 57 41 56 48 83 EC 30 44 8B 0A 48 8D 99 E0 00 00 00";
static const char FNAME_PATTERN[] =         // FName(const char*, EFindName)
    "48 89 5C 24 08 57 48 83 EC 30 48 8B D9 48 89 54 24 20 33 C9 41 8B F8 4C 8B CA 48 85 D2 74 15 48 C7 C0 FF FF FF FF "
    "48 FF C0 38 0C 02 75 F8";
typedef void* (*MidCreateFn)(void* parent, void* outer);
typedef void (*MidScalarFn)(void* mid, u64 name, float v);
typedef u64* (*FNameFn)(u64* out, const char* text, int find);
static struct {
    MidCreateFn create; MidScalarFn scalar; FNameFn fname;
    u64 nBlend;          // "MainBlend"
    bool avail;          // this player has the effect
    bool gameOn;         // what the game itself shows
    void* volume;        // entry changed in this volume (null = nothing changed)
    void* actor;         // its Chameleon, for when the player is gone (died) before the entry is put back
    void* gameMid;       // the game's instance, put back after
    void* mine;          // ours; only the volume's entry keeps it alive
    float gameWeight, sent;
} SL;

static void stunt_find() {
    u8* base = g_imageLo;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u8* f[3] = {};
    const char* pat[3] = {MIDCREATE_PATTERN, MIDSCALAR_PATTERN, FNAME_PATTERN};
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++)
        if (memcmp(s->Name, ".text", 5) == 0)
            for (int k = 0; k < 3; k++) f[k] = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, pat[k]);
    for (int k = 0; k < 3; k++)
        if (!f[k] || f[k] == (u8*)1) { logf("stunt lines: function %d %s; rows unavailable", k, f[k] ? "not unique" : "not found"); return; }
    SL.create = (MidCreateFn)f[0]; SL.scalar = (MidScalarFn)f[1]; SL.fname = (FNameFn)f[2];
    logf("stunt lines: functions at exe+0x%llx, +0x%llx, +0x%llx", (u64)(f[0] - base), (u64)(f[1] - base), (u64)(f[2] - base));
}

static float row_value(int i);

// Every frame while the camera is on; restore: the camera goes off.
static void stunt_update(void* pc, bool restore) {
    SL.avail = false;
    if (!SL.create) return;
    void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
    void* ch = looks_alive(pawn) ? rd(pawn, OFF_PLAYER_CHAMELEON) : nullptr;
    if (!looks_alive(ch) && SL.volume) ch = SL.actor;
    void* vol = looks_alive(ch) ? rd(ch, OFF_CH_VOLUME) : nullptr;
    void* mid = looks_alive(vol) ? rd(ch, OFF_CH_LINEMID) : nullptr;
    if (SL.volume && vol != SL.volume) { SL.volume = SL.mine = nullptr; }     // another level: the old one is gone
    if (!looks_alive(mid)) return;
    if (SL.volume && mid != SL.gameMid) {      // a new player in the same level brought its own effects: ours goes out of use
        BlendArray* o = (BlendArray*)((u8*)vol + OFF_PPV_BLENDABLES);
        for (int i = 0; o->data && i < o->num && i < 256; i++) if (SL.mine && o->data[i].obj == SL.mine) o->data[i].w = 0;
        SL.volume = SL.mine = nullptr;
    }
    BlendArray* a = (BlendArray*)((u8*)vol + OFF_PPV_BLENDABLES);
    if (!a->data || a->num < 1 || a->num > 256) return;
    Blendable* e = nullptr;
    for (int i = 0; i < a->num && !e; i++)
        if (a->data[i].obj == (SL.volume && SL.mine ? SL.mine : mid)) e = &a->data[i];
    if (!e) return;                                                            // also a check that the offsets are right
    if (!SL.nBlend) SL.fname(&SL.nBlend, "MainBlend", 1);
    float blend = 0;
    u8* sc = *(u8**)((u8*)mid + OFF_MI_SCALARS);
    int nsc = *(int*)((u8*)mid + OFF_MI_SCALARS + 8);
    for (int i = 0; sc && i < nsc && nsc < 256; i++)
        if (*(u64*)(sc + i * 0x24) == SL.nBlend) blend = *(float*)(sc + i * 0x24 + 0x10);
    bool on = blend > 0 && (SL.volume ? SL.gameWeight : e->w) > 0;
    if (on != SL.gameOn) { SL.gameOn = on; fc::panelRedraw(); }
    SL.avail = true;

    bool ours = !restore && (P.set[R_SL] || P.set[R_SLI]);
    bool show = ours && row_value(R_SL) != 0;
    if (ours && !SL.volume) { SL.volume = vol; SL.actor = ch; SL.gameMid = mid; SL.gameWeight = e->w; }
    if (!SL.volume) return;
    if (show) {
        if (!SL.mine) {
            void* m = SL.create(rd(ch, OFF_CH_LINEMATERIAL), ch);
            if (!m) return;
            SL.mine = m; SL.sent = -1;
            logf("stunt lines: own instance %p in place of the game's %p", m, SL.gameMid);
        }
        float v = row_value(R_SLI);
        if (v != SL.sent) { SL.scalar(SL.mine, SL.nBlend, v); SL.sent = v; }
        e->obj = SL.mine; e->w = 1;
    } else {
        e->obj = SL.gameMid; e->w = ours ? 0 : SL.gameWeight;
        SL.mine = nullptr;
        if (!ours) { SL.volume = nullptr; logf("stunt lines: the game's own again"); }
    }
}
static void stunt_update_safe(void* pc, bool restore = false) {
    static int fails;
    bool was = SL.avail;
    __try { stunt_update(pc, restore); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        SL.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in the stunt lines", GetExceptionCode());
    }
    if (SL.avail != was) fc::panelRedraw();
}

// Scene values: what a row the camera doesn't override shows. The level's post-process volumes are blended in by the
// renderer, so they are blended here the way UWorld::AddPostProcessingSettings does it:
//   for each entry of UWorld.PostProcessVolumes (TArray<IInterface_PostProcessVolume*>, sorted by priority):
//     props = GetProperties() (interface vtable +0x18); skip if !bIsEnabled;
//     w = clamp(BlendWeight, 0, 1);
//     if !bIsUnbound: dist = 0; EncompassesPoint(view location, 0, &dist) (+0x10, return value unused);
//                     skip if dist < 0 or dist > BlendRadius; if BlendRadius >= 1: w *= 1 - dist / BlendRadius;
//     if w > 0: each overridden field = lerp(field, volume's value, w)  (FSceneView::OverridePostProcessSettings)
// The list's offset comes from UWorld::InsertPostProcessVolume (PPV_PATTERN).
static bool is_pp_row(int i);
struct PPVProps { u8* settings; float priority, blendRadius, blendWeight; u8 enabled, unbound, pad[2]; };  // 0x18
typedef PPVProps* (*PPVGetProps_t)(void* self, PPVProps* out);
typedef bool (*PPVEncompasses_t)(void* self, const float* point, float sphereRadius, float* outDist);
static struct {
    float val[NROWS][4];
    bool touched[NROWS];  // some volume at this spot overrides the field
    float shutter;        // the volumes' CameraShutterSpeed (0 = not read)
    float sensor;         // the volumes' DepthOfFieldSensorWidth (0 = not read)
    int volumes, used;
} SC;

static void scene_update_raw() {
    float val[NROWS][4];
    bool touched[NROWS] = {};
    for (int i = 0; i < NROWS; i++) {
        float d = (ROWS[i].kind == K_DOF || i == R_FD) ? 0.0f : ROWS[i].def;  // engine focal distance default 0 = off
        val[i][0] = val[i][1] = val[i][2] = d; val[i][3] = 1;
    }
    float shutter = SHUTTER_DEF;
    float sensor = fc::BLUR_SENSOR;
    int used = 0, num = 0;
    if (g_offPPVolumes && C.world) {
        void** data = *(void***)((u8*)C.world + g_offPPVolumes);
        num = *(int*)((u8*)C.world + g_offPPVolumes + 8);
        if (num < 0 || num > 4096) num = 0;
        for (int k = 0; k < num && data; k++) {
            void* v = data[k];
            if (!v) continue;
            void** vt = *(void***)v;
            PPVProps pr = {};
            ((PPVGetProps_t)vt[3])(v, &pr);
            if (!pr.enabled || !pr.settings) continue;
            float w = pr.blendWeight < 0 ? 0 : pr.blendWeight > 1 ? 1 : pr.blendWeight;
            if (!pr.unbound) {
                float pt[3] = {C.x, C.y, C.z}, dist = 0;
                ((PPVEncompasses_t)vt[2])(v, pt, 0.0f, &dist);
                if (dist < 0 || dist > pr.blendRadius) continue;
                if (pr.blendRadius >= 1) w *= 1 - dist / pr.blendRadius;
            }
            if (w <= 0) continue;
            used++;
            if (pr.settings[0x16] & 0x80) sensor += (*(const float*)(pr.settings + OFF_PP_SENSORWIDTH) - sensor) * w;
            if (pr.settings[0x09] & 0x20) shutter += (*(const float*)(pr.settings + OFF_PP_SHUTTER) - shutter) * w;
            for (int i = 0; i < NROWS; i++) {
                const Row& r = ROWS[i];
                if (!is_pp_row(i) || !(pr.settings[r.bitByte] & r.bitMask)) continue;
                const float* s = (const float*)(pr.settings + r.off);
                for (int c = 0; c < (r.kind == K_VEC ? 4 : 1); c++) val[i][c] += (s[c] - val[i][c]) * w;
                touched[i] = true;
            }
        }
    }
    memcpy(SC.val, val, sizeof val);
    memcpy(SC.touched, touched, sizeof touched);
    SC.sensor = sensor;
    SC.shutter = shutter;
    if (num != SC.volumes || used != SC.used) logf("scene post-process: %d volume(s) in the world, %d apply here", num, used);
    SC.volumes = num; SC.used = used;
}

static void scene_update() {
    static int fails;
    float before[NROWS];
    for (int i = 0; i < NROWS; i++) before[i] = SC.touched[i] ? SC.val[i][0] : -1e30f;
    __try { scene_update_raw(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(SC.touched, 0, sizeof SC.touched);
        SC.sensor = 0;
        SC.shutter = 0;
        if (fails++ < 5) logf("exception 0x%08lx reading the scene's post-process volumes", GetExceptionCode());
    }
    for (int i = 0; i < NROWS; i++)
        if ((SC.touched[i] ? SC.val[i][0] : -1e30f) != before[i]) { fc::panelRedraw(); break; }
}

// ---- drawn outlines in the depth of field ----
// The game's drawn look (cel shading, outlines) is a set of post-process materials that run between the depth of field and
// the tonemapper (UMaterial.BlendableLocation 1, BL_BeforeTonemapping), so their lines stay sharp on a blurred background.
// While the depth of field is ours they run just before it instead (2, BL_BeforeTranslucency: same inputs, same compiled
// shader). The engine reads the byte every frame. Screen effects (stunt lines, damage) run after the tonemapper (0): left alone.
const int OFF_MAT_LOCATION = 0x20E;         // UMaterial.BlendableLocation
const int OFF_MAT_BLENDABLE = 0x28;         // UMaterialInterface's IBlendableInterface vtable
const int VT_MAT_GETMATERIAL = 0x270;       // UMaterialInterface::GetMaterial (the base material of an instance)
static const char MATBLEND_PATTERN[] =      // UMaterialInterface::OverrideBlendableSettings; up to its MaterialDomain check
    "40 53 56 57 41 56 48 83 EC 58 48 8B 41 D8 48 8D 71 D8 0F 29 74 24 40 4C 8D B2 ?? ?? ?? ?? 48 8B CE 0F 28 F2 48 8B DA "
    "FF 90 70 02 00 00 48 8B F8 48 85 C0 0F 84 ?? ?? ?? ?? 80 B8 50 01 00 00 04";
static struct { u8* fn; struct { u8* mat; void* vt; } moved[16]; int n; } OL;

static void outline_find() {
    u8* base = g_imageLo;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u8* f = nullptr;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++)
        if (memcmp(s->Name, ".text", 5) == 0) f = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, MATBLEND_PATTERN);
    // where it reads the location: movzx eax, byte [rdi+20Eh]
    static const u8 READ[] = {0x0F, 0xB6, 0x87, OFF_MAT_LOCATION & 0xFF, OFF_MAT_LOCATION >> 8, 0, 0};
    if (!f || f == (u8*)1 || memcmp(f + 0xC3, READ, sizeof READ) != 0) { logf("outlines: engine function not found; they stay sharp"); return; }
    OL.fn = f;
    logf("outlines: engine function at exe+0x%llx", (u64)(f - base));
}

static void outline_move(void* obj) {
    if (!looks_alive(obj)) return;
    void** iface = *(void***)((u8*)obj + OFF_MAT_BLENDABLE);
    if ((u8*)iface < g_imageLo || (u8*)iface >= g_imageHi - 32) return;
    bool material = false;
    for (int k = 0; k < 4; k++) material |= iface[k] == OL.fn;
    if (!material) return;                  // some other kind of blendable
    u8* m = ((u8* (*)(void*))(*(void***)obj)[VT_MAT_GETMATERIAL / 8])(obj);
    if (!looks_alive(m) || m[OFF_MAT_LOCATION] != 1 || OL.n >= 16) return;
    OL.moved[OL.n].mat = m; OL.moved[OL.n++].vt = *(void**)m;
    m[OFF_MAT_LOCATION] = 2;
    logf("outlines: material %p drawn before the depth of field", m);
}

// Every frame while the camera is on; false when it goes off.
static void outline_blur(bool on) {
    if (!OL.fn) return;
    __try {
        if (!on) {
            if (OL.n) logf("outlines: %d material(s) back to the game's order", OL.n);
            while (OL.n) {
                auto& o = OL.moved[--OL.n];
                if (looks_alive(o.mat) && *(void**)o.mat == o.vt && o.mat[OFF_MAT_LOCATION] == 2) o.mat[OFF_MAT_LOCATION] = 1;
            }
            return;
        }
        if (!g_offPPVolumes || !C.world) return;
        void** vols = *(void***)((u8*)C.world + g_offPPVolumes);
        int num = *(int*)((u8*)C.world + g_offPPVolumes + 8);
        for (int k = 0; vols && k < num && num <= 4096; k++) {
            if (!vols[k]) continue;
            PPVProps pr = {};
            ((PPVGetProps_t)(*(void***)vols[k])[3])(vols[k], &pr);
            if (!pr.enabled || !pr.settings) continue;
            BlendArray* a = (BlendArray*)(pr.settings + OFF_PP_BLENDABLES);
            for (int i = 0; a->data && i < a->num && a->num <= 256; i++) outline_move(a->data[i].obj);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int fails;
        if (fails++ < 5) logf("exception 0x%08lx moving the outlines", GetExceptionCode());
    }
}

// ---- the player's true depth ----
// The game's first-person trick against the arms and guns poking into walls: the vertex shaders of the player and the guns pull
// them towards the camera (to DepthScale = 8% of their distance; same place on screen) and size them as if the field of view
// were WeaponFov (100). Seen from outside, the player is then in front of everything for the depth of field, so always blurred.
// Both are shared material parameters (a UMaterialParameterCollection) the game never sets itself. While the camera is on:
// DepthScale 1 and WeaponFov = the picture's own field of view, which makes the shader's formula leave every point where it is.
const int OFF_WORLD_MPCS = 0x188;           // UWorld.ParameterCollectionInstances (TArray, reflection)
const int OFF_MPCI_COLLECTION = 0x30;       // UMaterialParameterCollectionInstance's collection (from the setter's code)
const int OFF_MPC_SCALARS = 0x38;           // UMaterialParameterCollection.ScalarParameters: 0x1C bytes each, name +0, default +0x18
static const char MPCSCALAR_PATTERN[] =     // UMaterialParameterCollectionInstance::SetScalarParameterValue(FName, float)
    "F3 0F 11 54 24 18 48 89 54 24 10 53 55 56 48 83 EC 40 48 8B 41 30 48 8B DA 0F 29 74 24 30 48 8B F1 0F 28 F2 "
    "48 63 50 40 85 D2 7E ?? 48 8B 40 38";
typedef bool (*MpcScalarFn)(void* instance, u64 name, float v);   // does nothing if the value is already that
static struct { MpcScalarFn set; u64 nDepth, nFov; bool on; } SQ;

static void squash_find() {
    u8* base = g_imageLo;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u8* f = nullptr;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++)
        if (memcmp(s->Name, ".text", 5) == 0) f = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, MPCSCALAR_PATTERN);
    if (!f || f == (u8*)1 || !SL.fname) { logf("player's depth: engine function %s; the player stays blurred", f == (u8*)1 ? "not unique" : "not found"); return; }
    SQ.set = (MpcScalarFn)f;
    logf("player's depth: engine function at exe+0x%llx", (u64)(f - base));
}

// The field of view the picture really has across, in degrees. As in the renderer's FMinimalViewInfo projection: with the game's
// AspectRatioAxisConstraint (keep the height, 0) a window wider than the camera's AspectRatio shows more at the sides.
const int OFF_PC_PLAYER = 0x298, OFF_LP_AXIS = 0x94;            // APlayerController.Player; ULocalPlayer.AspectRatioAxisConstraint
const int OFF_POV_ASPECT = 0x2C, OFF_POV_ASPECTFIXED = 0x30;    // FMinimalViewInfo.AspectRatio, bConstrainAspectRatio (bit 1)
static float wide_fov(float fov, float viewAspect, int w, int h, bool keepsWidth) {
    if (keepsWidth || viewAspect <= 0 || w <= 0 || h <= 0) return fov;
    const double half = 3.14159265358979 / 360;
    return (float)(atan(tan(fov * half) * w / h / viewAspect) / half);
}
static float shown_fov() {
    u8* view = (u8*)C.pcm + OFF_PCM_CAMERACACHE + OFF_POV;
    void* lp = rd(C.pc, OFF_PC_PLAYER);
    int axis = looks_alive(lp) ? *((u8*)lp + OFF_LP_AXIS) : 0;
    RECT r = {};
    GetClientRect(g_hwnd, &r);
    bool keepsWidth = (view[OFF_POV_ASPECTFIXED] & 1) || axis == 1 || (axis == 2 && r.right > r.bottom);
    return wide_fov(C.fov, *(float*)(view + OFF_POV_ASPECT), r.right, r.bottom, keepsWidth);
}

// on: every frame while the camera is on. Off: the collection's own values back.
static void squash_world(void* world, bool on) {
    if (!SQ.set || !world) return;
    if (!SQ.nDepth) { SL.fname(&SQ.nDepth, "DepthScale", 1); SL.fname(&SQ.nFov, "WeaponFov", 1); }
    void** list = *(void***)((u8*)world + OFF_WORLD_MPCS);
    int num = *(int*)((u8*)world + OFF_WORLD_MPCS + 8), found = 0;
    for (int k = 0; list && k < num && num <= 1024; k++) {
        void* mpc = looks_alive(list[k]) ? rd(list[k], OFF_MPCI_COLLECTION) : nullptr;
        if (!looks_alive(mpc)) continue;
        u8* p = *(u8**)((u8*)mpc + OFF_MPC_SCALARS);
        int n = *(int*)((u8*)mpc + OFF_MPC_SCALARS + 8);
        float *depth = nullptr, *fov = nullptr;
        for (int i = 0; p && i < n && n <= 1024; i++, p += 0x1C) {
            if (*(u64*)p == SQ.nDepth) depth = (float*)(p + 0x18);
            if (*(u64*)p == SQ.nFov) fov = (float*)(p + 0x18);
        }
        if (!depth || !fov) continue;
        found++;
        SQ.set(list[k], SQ.nDepth, on ? 1.0f : *depth);
        SQ.set(list[k], SQ.nFov, on ? shown_fov() : *fov);
        if (on != SQ.on) logf("player's depth: %s (the game's: depth x%.2f, field of view %.0f)", on ? "true" : "the game's again", *depth, *fov);
    }
    if (on && !SQ.on && !found) { static bool said; if (!said) logf("player's depth: settings not found in this level"); said = true; }
    SQ.on = on && found;
}
static void squash_update(void* world, bool on) {
    static int fails;
    __try { squash_world(world, on); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (fails++ < 5) logf("exception 0x%08lx setting the player's depth", GetExceptionCode());
    }
}

static bool is_pp_row(int i) { RowKind k = ROWS[i].kind; return k == K_DOF || k == K_PP || k == K_VEC || k == K_BLUR; }
static bool snap_bit(int i) { return (P.snapBits[ROWS[i].bitByte] & ROWS[i].bitMask) != 0; }

// The game's own lens, found the same way as base_value.
static float base_value(int i);
static float game_fstop() {
    if (C.keepPP && snap_bit(R_BLUR)) return P.snapF[R_BLUR][0];
    return SC.touched[R_BLUR] ? SC.val[R_BLUR][0] : fc::BLUR_FSTOP;
}
static float game_sensor() {
    if (C.keepPP && (P.snapBits[0x16] & 0x80)) return P.snapSensor;
    return SC.sensor > 0 ? SC.sensor : fc::BLUR_SENSOR;
}

// Value shown / used when the row hasn't been changed here: the inherited one if inheriting and the previous
// camera overrode it, else the engine default.
static float base_value(int i) {
    const Row& r = ROWS[i];
    if (r.kind == K_SPEED) return C.speed;
    if (r.kind == K_FOV) return C.fov;
    if (r.kind == K_ROLL) return P.roll;
    if (r.kind == K_FREE) return fc::K.freeRotation ? 1.0f : 0.0f;
    if (r.kind == K_SL) return SL.avail && SL.gameOn ? 1.0f : 0.0f;
    if (r.kind == K_BLUR)   // the game's own focus and field of view: the shown value doesn't follow the other rows
        return base_value(R_DOF) != 0 ? fc::blurOf(game_fstop(), base_value(R_FD), C.startFov, game_sensor()) : fc::BLUR_START;
    if (r.kind == K_DOF) return ((C.keepPP && snap_bit(i) && P.snapF[i][0] > 0) || (SC.touched[i] && SC.val[i][0] > 0)) ? 1.0f : 0.0f;
    if (C.keepPP && snap_bit(i)) return P.snapF[i][0];
    if (SC.touched[i] && !(i == R_FD && SC.val[i][0] <= 0)) return SC.val[i][0];  // the level's volumes
    return r.def;
}
static float row_value(int i) {
    if (i == R_FD && af_on()) return AF.dist;
    return (ROWS[i].kind == K_FOV || ROWS[i].kind == K_ROLL || ROWS[i].kind == K_FREE || !P.set[i]) ? base_value(i) : P.val[i]; }
// Rows that can't do anything right now (fc_panel.h, PanelDef::off): the autofocus
// without a player, the aberration's offset without aberration.
static bool row_off(int i) {
    if (ROWS[i].kind == K_AF) return !AF.avail;
    if (i == R_SL || i == R_SLI) return !SL.avail;
    if (i == R_CAO) return row_value(R_CA) <= 0;
    return false;
}
// The value isn't the starting one (what R gives): drawn white, else grey.
static bool row_edited(int i) {
    if (i == R_FD && af_on()) return false;   // the autofocus' distance
    switch (ROWS[i].kind) {
    case K_FREE: return fc::freeEdited();
    case K_ROLL: return fc::rolled(P.roll);
    case K_FOV: return fc::differs(C.fov, C.startFov);
    case K_SPEED: return fc::differs(C.speed, RS.speed);
    default: return P.set[i] && fc::differs(row_value(i), base_value(i));
    }
}

static void pp_snapshot(u8* pp) {
    memcpy(P.snapBits, pp, PP_BITS);
    logf("previous camera's depth of field: override bits 0x%02x, focal distance %.0f, f/%.2f, min f/%.2f, sensor width %.2f mm",
         pp[0x16], *(float*)(pp + 0x484), *(float*)(pp + 0x308), *(float*)(pp + OFF_PP_MINFSTOP), *(float*)(pp + OFF_PP_SENSORWIDTH));
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, ROWS[i].kind == K_VEC ? 16 : 4);
    P.snapMinFstop = *(float*)(pp + OFF_PP_MINFSTOP);
    P.snapSensor = *(float*)(pp + OFF_PP_SENSORWIDTH);
    P.snapShutter = *(float*)(pp + OFF_PP_SHUTTER);
    // Its post-process materials: dropped (weight 0), since they can be short-lived (damage, slow motion) and would stay
    // for as long as the camera is on. Only matters once the view's post-process weight is 1.
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    P.snapBlendN = 0;
    for (int i = 0; i < a->num && P.snapBlendN < 16; i++, P.snapBlendN++) {
        P.snapBlend[P.snapBlendN] = a->data[i].obj;
        logf("previous camera's post-process material %p weight %.2f: dropped", a->data[i].obj, a->data[i].w);
    }
}

static bool any_set() {
    for (int i = 0; i < NROWS; i++) if (P.set[i] && is_pp_row(i)) return true;
    return false;
}

// Any row changed that the lens depends on: from then on the blur is the Intensity row's, whatever the focus.
static bool blur_ours() { return row_value(R_DOF) != 0 && (P.set[R_DOF] || P.set[R_FD] || P.set[R_BLUR] || af_on()); }
// The Intensity row's lens: its f-number on the engine's default sensor.
static void write_blur(u8* pp) {
    float f = fc::blurFstop(row_value(R_BLUR), row_value(R_FD), C.fov), &minF = *(float*)(pp + OFF_PP_MINFSTOP);
    *(float*)(pp + ROWS[R_BLUR].off) = f;
    pp[ROWS[R_BLUR].bitByte] |= ROWS[R_BLUR].bitMask;
    // DepthOfFieldMinFstop (engine default 1.2) is the widest the lens opens: lowered along, so f isn't cut off
    if (f < minF || !(pp[0x16] & 0x20)) { minF = fminf(f, 1.2f); pp[0x16] |= 0x20; }
    *(float*)(pp + OFF_PP_SENSORWIDTH) = fc::BLUR_SENSOR;
    pp[0x16] |= 0x80;
}

// Rebuild the managed part of a view's post-process from the snapshot + the rows changed here.
static void pp_apply(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], ROWS[i].kind == K_VEC ? 16 : 4);
    *(float*)(pp + OFF_PP_MINFSTOP) = P.snapMinFstop;
    *(float*)(pp + OFF_PP_SENSORWIDTH) = P.snapSensor;
    *(float*)(pp + OFF_PP_SHUTTER) = P.snapShutter;
    if (C.keepPP) memcpy(pp, P.snapBits, PP_BITS);
    else memset(pp, 0, PP_BITS);
    for (int i = 0; i < NROWS; i++) {
        const Row& r = ROWS[i];
        if (!P.set[i] || !is_pp_row(i)) continue;
        float v = P.val[i];
        if (r.kind == K_DOF) {
            if (v == 0) *(float*)(pp + r.off) = 0;  // focal distance 0 = depth of field off
            else {
                int fd = R_FD;                      // on: the focal distance row's value (or autofocus)
                *(float*)(pp + ROWS[fd].off) = row_value(fd);
            }
        } else if (r.kind == K_BLUR) {
            continue;                               // write_blur, below
        } else if (r.kind == K_VEC) {
            float* f = (float*)(pp + r.off);
            f[0] = f[1] = f[2] = v; f[3] = 1;
        } else {
            *(float*)(pp + r.off) = v;
        }
        pp[r.bitByte] |= r.bitMask;
    }
    if (blur_ours()) write_blur(pp);
    if (blur_ours()) {   // the f-number is ours: same brightness as with the scene's own
        float was = game_fstop(), now = *(float*)(pp + ROWS[R_BLUR].off);
        float shutter = C.keepPP && (P.snapBits[0x09] & 0x20) ? P.snapShutter : SC.shutter > 0 ? SC.shutter : SHUTTER_DEF;
        if (was > 0 && now > 0 && was != now) {
            *(float*)(pp + OFF_PP_SHUTTER) = shutter * (was / now) * (was / now);
            pp[0x09] |= 0x20;
        }
    }
    // A switched-off depth of field must stay off even when its distance / intensity rows were changed after.
    if (P.set[R_DOF] && P.val[R_DOF] == 0) *(float*)(pp + ROWS[R_DOF].off) = 0;
    // autofocus last, so it wins over an inherited depth of field and a hand-set focal distance
    else if (af_on() && row_value(R_DOF) != 0) {
        *(float*)(pp + ROWS[R_FD].off) = AF.dist;
        pp[ROWS[R_FD].bitByte] |= ROWS[R_FD].bitMask;
    }
    *(float*)(pov + OFF_POV_PPWEIGHT) = any_set() ? 1.0f : (C.keepPP ? C.ppWeight : 0.0f);
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);   // the previous camera's materials (pp_snapshot)
    for (int i = 0; i < a->num; i++)
        for (int k = 0; k < P.snapBlendN; k++)
            if (a->data[i].obj == P.snapBlend[k]) a->data[i].w = 0;
}

// Autofocus distance: camera to the pawn's root component (ComponentToWorld translation at +0x10).
static void af_update(void* pc) {
    void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
    void* root = looks_alive(pawn) ? rd(pawn, OFF_ACTOR_ROOT) : nullptr;
    bool was = AF.avail;
    AF.avail = looks_alive(root);
    if (pawn != AF.pawn) { AF.pawn = pawn; logf("autofocus: pawn %p (vtable exe+0x%llx), root %p", pawn, vt_of(pawn), root); }
    if (AF.avail) {
        float* t = (float*)((u8*)root + OFF_SCENE_LOCATION);
        float dx = t[0] - C.x, dy = t[1] - C.y, dz = t[2] - C.z;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        AF.dist = d < ROWS[R_FD].lo ? ROWS[R_FD].lo : d > ROWS[R_FD].hi ? ROWS[R_FD].hi : d;
        static ULONGLONG lastLog;
        if (af_on() && GetTickCount64() - lastLog > 2000) {
            lastLog = GetTickCount64();
            logf("autofocus: distance %.0f, camera (%.0f %.0f %.0f) fov %.1f, player (%.0f %.0f %.0f), blur intensity %.2f", d,
                 C.x, C.y, C.z, C.fov, t[0], t[1], t[2], row_value(R_BLUR));
        }
    }
    if (AF.avail != was) fc::panelRedraw();
}
static void af_update_safe(void* pc) {
    static int fails;
    __try { af_update(pc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        AF.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in autofocus", GetExceptionCode());
    }
}

static void write_view(void* pcm) {
    float* locked = (float*)((u8*)pcm + OFF_PCM_LOCKEDFOV);
    if (*locked > 0) {
        if (*locked != C.gameLockedFov)
            logf("game locked the field of view at %.1f (LockedFOV): free camera keeps its own %.1f until F5 off", *locked, C.fov);
        C.gameLockedFov = *locked;
        *locked = 0;
    }
    MinimalView* views[2] = {(MinimalView*)((u8*)pcm + OFF_PCM_VIEWTARGET + OFF_POV),
                             (MinimalView*)((u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV)};
    for (MinimalView* v : views) {
        v->x = C.x; v->y = C.y; v->z = C.z;
        v->pitch = C.pitch; v->yaw = C.yaw; v->roll = P.roll;
        v->fov = C.fov;
        pp_apply((u8*)v);
    }
    fc::blurLimitRaise(blur_ours());
    outline_blur(blur_ours());
    squash_update(C.world, true);
}

// Left / right on the selected row (dir -1 / +1), n steps (1, 5 or 0.2).
static void row_change(int i, int dir, float n) {
    const Row& r = ROWS[i];
    float v = row_value(i);
    switch (r.kind) {
    case K_DOF: case K_AF: case K_FREE: case K_SL: v = v ? 0.0f : 1.0f; break;
    default:
        if (r.mul) v *= powf(r.kind == K_SPEED ? fc::K.wheelStep : r.step, (float)(dir * n));
        else {
            float grid = r.step * fminf(n, 1);   // values stay on multiples of the step (of its fifth, for small steps)
            v = roundf((v + r.step * dir * n) / grid) * grid + 0.0f;   // + 0: no "-0.0"
        }
        if (r.kind == K_ROLL) v = fc::K.freeRotation ? remainderf(v, 360) : (float)fc::capRoll(v);   // free: on round past 180
        if (v < r.lo) v = r.lo;
        if (v > r.hi) v = r.hi;
    }
    if (r.kind == K_SPEED) C.speed = v;
    else if (r.kind == K_FOV) C.fov = v;
    else if (r.kind == K_ROLL) P.roll = v;
    else if (r.kind == K_FREE) { fc::K.freeRotation = v != 0; logf("free rotation %s", v != 0 ? "on" : "off"); }
    else { P.val[i] = v; P.set[i] = true; }
    // changing the distance or intensity of a depth of field that's off switches it on
    if ((i == R_FD || i == R_BLUR) && row_value(R_DOF) == 0) { P.val[R_DOF] = 1; P.set[R_DOF] = true; }
    if (i == R_SLI && row_value(R_SL) == 0) { P.val[R_SL] = 1; P.set[R_SL] = true; }
    // autofocus on switches depth of field on; a manual focal distance (starting from the auto one) ends it
    if (i == R_AF && v != 0 && row_value(R_DOF) == 0) { P.val[R_DOF] = 1; P.set[R_DOF] = true; }
    if (i == R_FD && P.set[R_AF]) P.val[R_AF] = 0;
}

static void row_reset(int i) {
    if (ROWS[i].kind == K_SPEED) C.speed = RS.speed;
    else if (ROWS[i].kind == K_FOV) C.fov = C.startFov;
    else if (ROWS[i].kind == K_ROLL) P.roll = 0;
    else if (ROWS[i].kind == K_FREE) fc::readSharedNow(&fc::K.freeRotation);
    else P.set[i] = false;
}

// ---- the panel (fc_panel.h) ----
static void row_text(int i, wchar_t* v, int n) {
    float x = row_value(i);
    RowKind k = ROWS[i].kind;
    if (k == K_DOF || k == K_AF || k == K_FREE || k == K_SL) wcscpy_s(v, n, x ? L"On" : L"Off");
    else swprintf(v, n, k == K_BLUR ? fc::blurFmt(x) : ROWS[i].fmt, k == K_SPEED ? x / 100 : x);
    if (i == R_FD && af_on()) wcscat_s(v, n, L"  (auto)");
}
static void panel_view(fc::ViewInfo& v) {
    v.x = C.x / 100; v.y = C.y / 100; v.z = C.z / 100;   // cm -> m
    v.heading = C.yaw; v.pitch = C.pitch;
}
// KeepLook=0: a line saying so (statusMax, set when the camera goes on).
static int panel_status(fc::PanelLine* o, int max) {
    if (max < 1) return 0;
    o->name = L"Game's look";
    wcscpy_s(o->value, L"ignored (KeepLook=0)");
    o->color = fc::col::status;
    return 1;
}
static void panel_init() {
    static const wchar_t *names[NROWS], *cats[NROWS];
    for (int i = 0; i < NROWS; i++) { names[i] = ROWS[i].name; cats[i] = ROWS[i].cat; }
    fc::PanelDef& d = fc::P.def;
    d.game = L"Severed Steel";
    d.rows = NROWS; d.rowName = names; d.rowCat = cats;
    d.text = row_text; d.change = row_change; d.reset = row_reset; d.edited = row_edited;
    d.off = row_off;
    d.view = panel_view; d.status = panel_status;
    d.paused = [] { return g_paused; }; d.togglePause = toggle_pause;
    d.pauseRow = R_PAUSE; d.lookRow = R_LOOK;
}

static void stop_looking() {
    if (!C.looking) return;
    C.looking = false;
    fc::rawMouseRelease();
}

static void start_looking() {
    if (C.looking) return;
    fc::rawMouseKeep(g_hwnd);
    GetCursorPos(&C.anchor);
    C.dx = C.dy = 0;
    C.looking = true;
}

// ---- hiding the UMG widgets (menus, most of the HUD) ----
// Every UMG widget on screen lives under one Slate widget, the viewport's SGameLayerManager: AddToViewport goes
// into its overlay (UGameViewportClient.ViewportOverlayWidget), AddToPlayerScreen into its per-player canvas. It
// is the child of the SViewport that draws the 3D scene, so hiding it hides all widgets and leaves the scene.
// Read from the exe:
//   UGameViewportClient::RemoveAllViewportWidgets (exe+0x31D1DD0) pins
//   TWeakPtr<SOverlay> ViewportOverlayWidget at +0x108 (+0x110 its reference controller) and
//   TWeakPtr<IGameLayerManager> GameLayerManagerPtr at +0x118 / +0x120 (then calls ClearWidgets, slot +0x50).
//   SWidget::SetVisibility is Slate vtable slot +0x1D8 (called at exe+0x2D6000F), taking a TAttribute<EVisibility> {value byte, bIsSet byte = 1, empty getter (8 + 4 bytes)}
//   passed by address; EVisibility constants: Visible 0x19, Collapsed 2, Hidden 4,
//   HitTestInvisible 1, SelfHitTestInvisible 0x11.
// The layer-manager pointer points at its IGameLayerManager part, not its SWidget part. Slate creates widgets with
// MakeShared, so the whole object starts right after the 0x10-byte reference controller; that is checked on the
// overlay (a plain SWidget) first. The SWidget part is then the candidate whose vtable has the overlay's
// SetVisibility in slot 0x1D8. If anything doesn't check out, only the overlay is hidden.
// The widget's own visibility value is found by comparing its memory before and after SetVisibility(Hidden), and
// given back at switch-off.
const int OFF_GVC_OVERLAY = 0x108, OFF_GVC_OVERLAYREF = 0x110;
const int OFF_GVC_LAYERMGR = 0x118, OFF_GVC_LAYERMGRREF = 0x120;
const int SLATE_SETVISIBILITY = 0x1D8;
const u8 VIS_VISIBLE = 0x19, VIS_HIDDEN = 0x04;
struct VisAttr { u8 value; u8 isSet; u8 pad[6]; void* getterData; int getterSize; int pad2; };
typedef void (*SlateSetVisFn)(void* widget, VisAttr* attr);
static struct {
    void* vp;        // viewport client the widget belongs to
    void* ref;       // its reference controller (checked again before touching the widget)
    void* widget;    // the SWidget that was hidden
    u8 restore;      // its visibility before
    bool hidden;
} W;

static bool valid_vis(u8 v) { return v == 0x19 || v == 2 || v == 4 || v == 1 || v == 0x11; }

static bool in_image(void* p) { return (u8*)p >= g_imageLo && (u8*)p < g_imageHi; }

// A shared widget pointer + its reference controller, if the widget is alive and laid out as MakeShared makes it.
static void* slate_full_object(void* ref) {
    if (!ref || !in_image(*(void**)ref)) return nullptr;
    if (*(int*)((u8*)ref + 8) <= 0) return nullptr;  // shared count: 0 = being destroyed
    return (u8*)ref + 0x10;
}

static void slate_set_vis(void* widget, u8 v) {
    VisAttr a = {};
    a.value = v;
    a.isSet = 1;
    SlateSetVisFn fn = (SlateSetVisFn)(*(void***)widget)[SLATE_SETVISIBILITY / 8];
    fn(widget, &a);
}

// Finds the widget to hide: the layer manager's SWidget part, else the overlay. Null if neither checks out.
static void* widgets_root(void* vp, void** refOut, const char** what) {
    void* ov = rd(vp, OFF_GVC_OVERLAY);
    void* ovRef = rd(vp, OFF_GVC_OVERLAYREF);
    if (!ov || slate_full_object(ovRef) != ov || !in_image(*(void**)ov)) {
        logf("widgets: viewport overlay %p (controller %p) doesn't look like a MakeShared widget; not hiding", ov, ovRef);
        return nullptr;
    }
    void* setVis = (*(void***)ov)[SLATE_SETVISIBILITY / 8];
    void* lm = rd(vp, OFF_GVC_LAYERMGR);
    void* lmRef = rd(vp, OFF_GVC_LAYERMGRREF);
    u8* full = (u8*)slate_full_object(lmRef);
    if (lm && full && (u8*)lm >= full && (u8*)lm < full + 0x1000) {
        // Interface first (pointer == object start): the SWidget part follows its 8-byte vtable pointer.
        // SWidget first: it is the object start.
        u8* cands[2] = {(u8*)lm == full ? full + 8 : full, (u8*)lm == full ? full : full + 8};
        for (u8* c : cands) {
            void* vt = *(void**)c;
            if (in_image(vt) && ((void**)vt)[SLATE_SETVISIBILITY / 8] == setVis) {
                *refOut = lmRef;
                *what = "game layer manager";
                logf("widgets: game layer manager %p (interface %p, SWidget part +0x%llx), overlay %p, SetVisibility %p",
                     full, lm, (unsigned long long)(c - full), ov, setVis);
                return c;
            }
        }
    }
    logf("widgets: game layer manager %p (controller %p) not recognised; hiding only the viewport overlay %p", lm, lmRef, ov);
    *refOut = ovRef;
    *what = "viewport overlay";
    return ov;
}

static void widgets_hide(void* vp) {
    if (W.hidden || !vp) return;
    __try {
        void* ref = nullptr;
        const char* what = "";
        u8* w = (u8*)widgets_root(vp, &ref, &what);
        if (!w) return;
        const int N = 0x300;  // SWidget's own fields come first; the visibility attribute is among them
        static u8 before[N];
        memcpy(before, w, N);
        slate_set_vis(w, VIS_HIDDEN);
        int found = -1;
        for (int i = 8; i < N - 1; i++)
            if (w[i] == VIS_HIDDEN && before[i] != VIS_HIDDEN && valid_vis(before[i]) && w[i + 1] == 1) { found = i; break; }
        W.vp = vp;
        W.ref = ref;
        W.widget = w;
        W.hidden = true;
        if (found >= 0) {
            W.restore = before[found];
            logf("widgets hidden (%s; visibility field +0x%x was 0x%02x)", what, found, W.restore);
        } else {
            W.restore = VIS_VISIBLE;  // nothing changed: it was hidden already, or the field wasn't recognised
            logf("widgets hidden (%s; previous visibility not found, will set Visible at switch-off)", what);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx hiding the widgets", GetExceptionCode());
    }
}

static void widgets_show(void*) {
    if (!W.hidden) return;
    W.hidden = false;
    __try {
        void* engine = *g_gengine;
        void* vp = engine ? rd(engine, OFF_ENGINE_GAMEVIEWPORT) : nullptr;
        // The layer manager lives as long as the game window, so normally it is still the same one.
        if (vp != W.vp || (rd(vp, OFF_GVC_LAYERMGRREF) != W.ref && rd(vp, OFF_GVC_OVERLAYREF) != W.ref) ||
            !slate_full_object(W.ref)) {
            logf("widgets: viewport or widget changed, nothing to show again");
            return;
        }
        slate_set_vis(W.widget, W.restore);
        logf("widgets shown (visibility 0x%02x)", W.restore);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx showing the widgets", GetExceptionCode());
    }
}

static void freecam_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    fc::blurLimitRaise(false);
    outline_blur(false);
    ignore_camera_cuts(false);
    stop_looking();
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        widgets_show(vp);
        if (vp) squash_update(rd(vp, OFF_VIEWPORT_WORLD), false);
        if (pc && pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world && rd(pc, OFF_PC_CAMERAMANAGER) == C.pcm) {
            stunt_update_safe(pc, true);
            *(u64*)((u8*)C.pcm + OFF_PCM_CAMERASTYLE) = C.restoreStyle;
            *(float*)((u8*)C.pcm + OFF_PCM_LOCKEDFOV) = C.gameLockedFov;
            // Never give back the controller itself: that would be a view stuck where the controller
            // is. Use the controller's pawn (the player) instead.
            void* target = C.restoreTarget;
            if (!looks_alive(target) || target == pc) target = rd(pc, OFF_CONTROLLER_PAWN);
            if (!looks_alive(target)) target = pc;
            set_view_target(pc, target);
            if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] |= HUD_SHOW_BIT;
            if (C.wePaused && g_setPaused) g_setPaused(pc, false);
            // opened from the pause menu and unpaused since: the menu is still there, so the pause comes back too
            bool repause = C.wasPaused && g_isPaused && g_setPaused && !g_isPaused(pc);
            if (repause) g_setPaused(pc, true);
            logf("free camera off (%s): view target %p, camera style restored%s%s", why, target,
                 C.hiddenHud ? ", HUD shown" : "", C.wePaused ? ", unpaused" : repause ? ", paused again" : "");
        } else {
            logf("free camera off (%s): controller / level changed, nothing to restore", why);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx switching the free camera off", GetExceptionCode());
    }
    fc::panelUpdate(g_hwnd, false);
}

static void freecam_on(bool afterLevelChange = false) {
    // Opened by the player: everything starts from the files (or the game's own look). Back by itself after a level
    // change: the player's values stay (a changed field of view too).
    float keptFov = afterLevelChange && C.fov != C.startFov ? C.fov : 0;
    if (!afterLevelChange) {
        fc::reloadSettings();
        memset(P.set, 0, sizeof P.set);
        C.speed = RS.speed;
    }
    if (!g_nameFixed || !g_slotSetViewTarget) { logf("F5: free camera unavailable (code not found)"); return; }
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        void* pcm = rd(pc, OFF_PC_CAMERAMANAGER);
        if (!pcm) { logf("F5: controller %p has no camera manager", pc); return; }
        void* target = rd(pcm, OFF_PCM_VIEWTARGET);
        void* pending = rd(pcm, OFF_PCM_PENDINGVIEWTARGET);
        C.pc = pc;
        C.pcm = pcm;
        C.world = rd(vp, OFF_VIEWPORT_WORLD);
        C.restoreTarget = pending ? pending : target;
        C.restoreStyle = *(u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE);
        MinimalView* cache = (MinimalView*)((u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV);
        C.x = cache->x; C.y = cache->y; C.z = cache->z;
        C.pitch = cache->pitch; C.yaw = cache->yaw;
        C.fov = C.startFov = (cache->fov > 1 && cache->fov < 179) ? cache->fov : 90.0f;
        C.gameLockedFov = *(float*)((u8*)pcm + OFF_PCM_LOCKEDFOV);
        if (C.gameLockedFov > 1 && C.gameLockedFov < 179) {  // what was on screen
            C.fov = C.startFov = C.gameLockedFov;
            logf("F5: the game had locked the field of view at %.1f", C.gameLockedFov);
        }
        C.ppWeight = *(float*)((u8*)cache + OFF_POV_PPWEIGHT);
        if (keptFov > 0) C.fov = keptFov;
        C.keepPP = fc::K.keepLook != 0;
        fc::P.def.statusMax = C.keepPP ? 0 : 1;   // panel_status
        pp_snapshot((u8*)cache + OFF_POV_PP);
        scene_update();
        P.roll = 0;
        C.fr = false;
        if (!afterLevelChange) fc::P.visible = fc::K.panelOnStart != 0;
        if (C.pitch > 180) C.pitch -= 360;
        char look[32];
        snprintf(look, sizeof look, "%s", fc::K.mouseLook);
        C.lookAlways = _stricmp(look, "hold") != 0;
        C.retakes = 0;
        g_blocked = 0;
        hook_svt(pcm);
        C.wePaused = false;
        C.wasPaused = !afterLevelChange && g_isPaused && g_isPaused(pc);
        if (!afterLevelChange && fc::K.pauseOnOpen != 0 && g_isPaused && g_setPaused && !g_isPaused(pc)) {
            bool ok = g_setPaused(pc, true);
            C.wePaused = ok && g_isPaused(pc);
            logf("F5: pause %s", C.wePaused ? "on" : "refused by the game");
        }
        C.hiddenHud = nullptr;
        u8* hud = (u8*)rd(pc, OFF_PC_MYHUD);
        if (hud && (hud[OFF_HUD_FLAGS] & HUD_SHOW_BIT)) {
            hud[OFF_HUD_FLAGS] &= ~HUD_SHOW_BIT;
            C.hiddenHud = hud;
        }
        widgets_hide(vp);
        QueryPerformanceCounter(&C.last);
        set_view_target(pc, pc);
        apply_fixed_style(pcm);
        af_update_safe(pc);
        stunt_update_safe(pc);
        write_view(pcm);
        C.on = true;
        ignore_camera_cuts(true);
        g_paused = g_isPaused && g_isPaused(pc);
        fc::panelUpdate(g_hwnd, true);
        logf("F5: free camera on; controller %p, camera manager %p, was viewing %p%s, style 0x%llx, "
             "at (%.0f %.0f %.0f) pitch %.1f yaw %.1f fov %.1f, NAME_Fixed 0x%llx",
             pc, pcm, target, pending ? " (blending)" : "", C.restoreStyle, C.x, C.y, C.z, C.pitch, C.yaw, C.fov,
             *g_nameFixed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx switching the free camera on", GetExceptionCode());
        C.on = false;
    }
}

static bool key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// After a level change , wait until the new controller has a camera manager and has
// stayed the same for 60 frames, then switch on again from the new level's view.
static void freecam_rearm() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (!pc || !rd(pc, OFF_PC_CAMERAMANAGER) || (pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world)) { C.rearmPc = nullptr; C.rearmFrames = 0; return; }
        if (pc != C.rearmPc) { C.rearmPc = pc; C.rearmFrames = 0; return; }
        if (++C.rearmFrames < 60) return;
        C.rearm = false;
        logf("new level's controller %p is stable: switching the free camera on again (without pausing)", pc);
        freecam_on(true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx while waiting to switch the free camera on again", GetExceptionCode());
        C.rearm = false;
    }
}

static void open_pressed(const char* what) {
    if (C.on) freecam_off(what);
    else if (C.rearm) { C.rearm = false; logf("%s: switching on again after the level change cancelled", what); }
    else freecam_on();
}
static void speed_notches(float notches) {
    C.speed = fc::wheelSpeed(C.speed, notches, fc::K.wheelStep);
    if (C.speed < 1) C.speed = 1;
    if (C.speed > 100000000) C.speed = 100000000;
    logf("free camera speed %.0f", C.speed);
    fc::panelRedraw();
}
// Controller buttons (key presses come from the window's messages); returns the frame's controls.
static fc::Controls read_controls() {
    fc::Controls in = fc::controls(C.on, GetForegroundWindow() == g_hwnd, fc::KeysFromMessages);
    if (in.open) open_pressed("controller");
    else if (in.exit) freecam_off("controller");
    if (!C.on) return in;
    if (in.pause) toggle_pause();
    fc::panelPoll(in);
    return in;
}

// Once per frame on the game thread, before the world tick.
static void freecam_frame() {
    fc::Controls in = read_controls();
    if (!C.on) { if (C.rearm) freecam_rearm(); return; }
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (!pc || pc != C.pc || rd(vp, OFF_VIEWPORT_WORLD) != C.world || rd(pc, OFF_PC_CAMERAMANAGER) != C.pcm) {
            freecam_off("level or controller changed");
            if (fc::K.keepOnLevelChange != 0) {
                C.rearm = true;
                C.rearmPc = nullptr;
                C.rearmFrames = 0;
            }
            return;
        }
        void* pcm = C.pcm;
        void* target = rd(pcm, OFF_PCM_VIEWTARGET);
        void* pending = rd(pcm, OFF_PCM_PENDINGVIEWTARGET);
        if (target != pc || pending) {
            void* wanted = pending ? pending : target;
            if (wanted != pc) C.restoreTarget = wanted;
            if (C.retakes++ < 20) logf("game set the view target to %p%s: taking it back", wanted, pending ? " (blend)" : "");
            set_view_target(pc, pc);
        }
        apply_fixed_style(pcm);
        if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] &= ~HUD_SHOW_BIT;

        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
        C.last = now;
        if (dt > 0.1f) dt = 0.1f;

        if (!fc::K.freeRotation) {   // level mode: roll within 90 degrees, also just after free rotation
            P.roll = (float)fc::capRoll(P.roll);
            C.fr = false;
        }
        if (GetForegroundWindow() == g_hwnd) {
            const float rad = 3.14159265f / 180.0f;
            float lookR = in.lookRight * dt, lookU = in.lookUp * dt, roll = in.roll * dt;   // degrees: right, up, clockwise
            C.fov += in.zoom * dt;
            bool wantLook = C.lookAlways || key(VK_RBUTTON);
            if (wantLook && !C.looking) start_looking();
            if (!wantLook && C.looking) stop_looking();
            if (C.looking) {
                fc::rawMouseKeep(g_hwnd);  // the engine may have removed it since the last frame (Alt+Tab)
                fc::Look mouse = fc::mouseLook((float)C.dx, (float)C.dy);
                lookR += mouse.right;
                lookU += mouse.up;
                SetCursorPos(C.anchor.x, C.anchor.y);
            }
            if (fc::K.freeRotation) {   // about the camera's own axes; the rotator is written from the frame
                if (!C.fr || C.pitch != C.frP || C.yaw != C.frY || P.roll != C.frR) { C.F = fc::ueFrame(C.pitch, C.yaw, P.roll); C.fr = true; }
                C.F.look(lookR, lookU, roll);
                double pt, yw, rl;
                fc::ueRotator(C.F, &pt, &yw, &rl);
                C.pitch = C.frP = (float)pt; C.yaw = C.frY = (float)yw; P.roll = C.frR = (float)rl;
            } else {
                C.yaw += lookR;
                C.pitch += lookU;
                P.roll = (float)fc::capRoll(P.roll + roll);
            }
            float step = C.speed * in.speed * dt;
            float f = in.fwd, r = in.right, u = in.up;
            if (C.fr) {   // Space / Ctrl along the screen's up
                fc::D3 d = C.F.f * f + C.F.r * r + C.F.u * u;
                C.x += (float)d.x * step; C.y += (float)d.y * step; C.z += (float)d.z * step;
            } else {
                float cp = cosf(C.pitch * rad), sp = sinf(C.pitch * rad), cy = cosf(C.yaw * rad), sy = sinf(C.yaw * rad);
                C.x += (cp * cy * f - sy * r) * step;
                C.y += (cp * sy * f + cy * r) * step;
                C.z += (sp * f + u) * step;
            }
        } else {
            stop_looking();
        }
        C.dx = C.dy = 0;
        if (C.pitch > 89 && !fc::K.freeRotation) C.pitch = 89;
        if (C.pitch < -89 && !fc::K.freeRotation) C.pitch = -89;
        if (C.yaw > 180) C.yaw -= 360;
        if (C.yaw < -180) C.yaw += 360;
        if (C.fov < 1) C.fov = 1;
        if (C.fov > 179) C.fov = 179;
        af_update_safe(pc);
        stunt_update_safe(pc);
        scene_update();
        write_view(pcm);
        static float shownFov, shownRoll;
        if (C.fov != shownFov || P.roll != shownRoll) { shownFov = C.fov; shownRoll = P.roll; fc::panelRedraw(); }
        static float shownDist;  // autofocus distance shown in the panel: redrawn on a 1% change
        if (af_on() && fabsf(AF.dist - shownDist) > shownDist * 0.01f) { shownDist = AF.dist; fc::panelRedraw(); }
        g_paused = g_isPaused && g_isPaused(pc);
        fc::panelUpdate(g_hwnd, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx in the free camera's frame update; switching it off", GetExceptionCode());
        C.on = false;
        fc::blurLimitRaise(false);
        outline_blur(false);
        squash_update(C.world, false);
        ignore_camera_cuts(false);
        stop_looking();
        fc::panelUpdate(g_hwnd, false);
    }
}

// Import hook: Unreal pumps window messages on the game thread at the start of every frame with
// PeekMessageW until it returns FALSE; that moment drives the free camera.
typedef BOOL(WINAPI* PeekMessageWFn)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageWFn g_realPeek;

static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm) {
    BOOL got = g_realPeek(m, h, lo, hi, rm);
    // Only the main pump, which takes messages out (PM_REMOVE, from inside the exe): the engine also peeks without
    // removing while it waits for rendering or loading, e.g. in the middle of garbage collection.
    u8* ret = (u8*)_ReturnAddress();
    if (!got && (rm & PM_REMOVE) && GetCurrentThreadId() == g_gameThread && ret >= g_imageLo && ret < g_imageHi)
        freecam_frame();  // also when off: the controller's Open button
    return got;
}

static bool hook_peek() {
    u8* base = (u8*)GetModuleHandleW(nullptr);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((char*)(base + d->Name), "user32.dll") != 0) continue;
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        IMAGE_THUNK_DATA* slots = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((char*)ibn->Name, "PeekMessageW") != 0) continue;
            DWORD old;
            VirtualProtect(&slots->u1.Function, 8, PAGE_READWRITE, &old);
            g_realPeek = (PeekMessageWFn)slots->u1.Function;
            slots->u1.Function = (ULONGLONG)peek_hook;
            VirtualProtect(&slots->u1.Function, 8, old, &old);
            logf("free camera: PeekMessageW import hooked");
            return true;
        }
    }
    logf("free camera: PeekMessageW import not found");
    return false;
}

// While the free camera is on, the game gets no key or button presses: this is a shooter, so nearly every key and mouse
// button does something to the player. Releases still reach it, so nothing held when the camera opened stays stuck.
// With MouseLook=hold the left button reaches the game while the right one is up. Returns true if swallowed.
static bool freecam_input(HWND h, UINT msg, WPARAM wp, LPARAM lp, LRESULT* res) {
    static bool escHeld;   // Esc closed the camera: the game doesn't see its release or repeats either
    if (escHeld && (int)wp == fc::K.exit && (msg == WM_KEYDOWN || msg == WM_KEYUP)) {
        if (msg == WM_KEYUP) escHeld = false;
        if (msg == WM_KEYUP || (lp & (1 << 30))) { *res = 0; return true; }
        escHeld = false;   // a new press: its release went elsewhere
    }
    if (!C.on) return false;
    *res = 0;
    switch (msg) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {   // SYS: with Alt held (slow)
        bool first = !(lp & (1 << 30));
        if ((int)wp == fc::K.exit && msg == WM_KEYDOWN) {
            if (first) { escHeld = true; freecam_off("Esc"); }
            return true;
        }
        if ((int)wp == fc::K.panel && first && msg == WM_KEYDOWN) fc::panelToggle();
        fc::panelKeyDown((int)wp, !first);
        return !(msg == WM_SYSKEYDOWN && (wp == VK_F4 || wp == VK_RETURN));   // Alt+F4 and Alt+Enter still pass
    }
    case WM_CHAR: case WM_SYSCHAR:
        return true;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: return true;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
        return C.looking || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
    case WM_MOUSEMOVE: return C.looking;
    case WM_MOUSEWHEEL: {
        speed_notches((float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
        return true;
    }
    case WM_INPUT: {
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            if (C.looking) { C.dx += ri.data.mouse.lLastX; C.dy += ri.data.mouse.lLastY; }
            *res = DefWindowProcW(h, msg, wp, lp);
            return true;   // also while not looking (MouseLook=hold), or it would turn the player
        }
        return false;
    }
    }
    return false;
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && is_action_key(wp)) {
        if (msg == WM_KEYDOWN && !(lp & (1 << 30))) {
            if ((int)wp == fc::K.open) open_pressed("F5");
            else toggle_pause();
        }
        return 0;  // the game does not see the camera's keys (Open, Pause)
    }
    // Print Screen: Windows normally sends only the key-up (the key-down goes to the system), so act on that.
    if (wp == VK_SNAPSHOT && (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)) {
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP) screenshot();
        return 0;
    }
    LRESULT res;
    if (freecam_input(h, msg, wp, lp, &res)) return res;
    return CallWindowProcW(g_orig, h, msg, wp, lp);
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

static DWORD WINAPI worker(void*) {
    load_settings();
    fc::pad::start();
    if (!find_engine()) return 0;
    bool found = find_freecam_code();
    fc::blurLimitFind();
    panel_init();
    if (found) hook_peek();
    for (;;) {
        HWND h = nullptr;
        EnumWindows(find_window, (LPARAM)&h);
        if (h && h != g_hwnd) {
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)wndproc);
            if (prev) {
                g_orig = prev;
                g_hwnd = h;
                g_gameThread = GetWindowThreadProcessId(h, nullptr);
                fc::pad::unreal::start(h, 17);   // OnControllerAnalog's place (from the XInput poller, exe+0x1B392A8: calls +0x88, +0x90, +0x98)
                logf("hooked game window %p; keys from %ls\\settings.ini / %s.ini", h, fc::g_settingsDir, GAME_ID);
            }
        }
        Sleep(1000);
    }
}

// ---- stand-in dsound.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog(GAME_ID);
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", SeveredSteel dsound.dll build 13 loaded (common code v%d)", FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("dsound");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
