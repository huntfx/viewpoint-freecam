// F5 free camera (with pause from its panel) for Redout 2 and Redout 1: stand-in xinput1_3.dll.
// (The Ctrl+F5 debug camera described below has no key since build 13: it crashed Redout 1. Code kept.)
//
// Loaded as xinput1_3.dll next to the game's exe (install.ps1 puts it there; the game imports that Windows DLL,
// and Windows looks in the exe's folder first). Every export jumps to the original (stubs from
// proxies/xinput1_3/, fc_proxy.h), so controllers work as normal.
//
// What it adds: a background thread finds, by byte pattern in the loaded exe,
//   UKismetSystemLibrary::ExecuteConsoleCommand(UObject* WorldContext, const FString& Cmd, APlayerController* PC)
// and from the same code the GEngine global (the function's first instruction reads it).
// It then subclasses the game window ("UnrealWindow"). Window messages are handled on the game
// thread, so on F5 the window procedure can call engine code safely:
//   PC = GEngine->GameViewport->GameInstance->LocalPlayers[0]->PlayerController
//   ExecuteConsoleCommand(GameViewport, "EnableCheats", PC)     (creates the CheatManager; standalone allows it)
//   ExecuteConsoleCommand(GameViewport, "ToggleDebugCamera", PC)   (Ctrl+F5 since 2026-12-21; F5 = free camera below)
// The player controller is looked up on every press because the debug camera takes over the local
// player: switching back has to be sent to the DebugCameraController.
// Offsets come from the exe's reflection tables (UPROPERTY offsets), identical in Redout 1 and 2:
//   UEngine.GameViewport 0x780, UGameViewportClient.GameInstance 0x80, UGameInstance.LocalPlayers 0x38,
//   UPlayer.PlayerController 0x30, ULocalPlayer.ViewportClient 0x70 (checked == GameViewport).
// Settings: %APPDATA%\viewpoint-freecam\settings.ini (shared keys) + <game>.ini; log: %LOCALAPPDATA%\viewpoint-freecam\logs\<game>.log
// (common/viewpoint-freecam/fc_settings.h, fc_log.h).
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <intrin.h>
#include "proxies/xinput1_3/stub_names.h"
#include "freecam_common.h"   // common/viewpoint-freecam: log, settings files
#include "fc_pad_unreal.h"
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
const int OFF_WORLD_GAMESTATE = 0x120;
const int OFF_GAMESTATE_PLAYERARRAY = 0x238;
const int OFF_CONTROLLER_PLAYERSTATE = 0x228;  // most likely AController.PlayerState (reflection: 0x228)

// ExecuteConsoleCommand's start; bytes 0x1b.. are `mov rcx, [rip+disp32]` loading GEngine.
// Found in Redout 2 (0x1434DCBE0) and Redout 1 (0x142DF7190).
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

// GameState.PlayerArray of the viewport's world, or null.
struct TArrayPtr { void** data; int num; int max; };
static TArrayPtr* player_array() {
    void* engine = *g_gengine;
    if (!engine) return nullptr;
    void* vp = rd(engine, OFF_ENGINE_GAMEVIEWPORT);
    if (!vp) return nullptr;
    void* world = rd(vp, OFF_VIEWPORT_WORLD);
    if (!world) return nullptr;
    void* gs = rd(world, OFF_WORLD_GAMESTATE);
    if (!gs) return nullptr;
    return (TArrayPtr*)((u8*)gs + OFF_GAMESTATE_PLAYERARRAY);
}

static void log_players(const char* tag) {
    TArrayPtr* a = player_array();
    if (!a) { logf("%s: no PlayerArray", tag); return; }
    char buf[512];
    int n = 0;
    for (int i = 0; i < a->num && i < 16; i++) n += snprintf(buf + n, sizeof(buf) - n, " %p", a->data[i]);
    buf[n] = 0;
    logf("%s: PlayerArray num %d:%s", tag, a->num, buf);
}

// The engine's map change iterates PlayerArray without null checks (crash 2026-12-20 at exe+0x36d06e0,
// writing PlayerState+0x22a). A null entry appeared after using the debug camera. Remove nulls.
static void sweep_players() {
    __try {
        TArrayPtr* a = player_array();
        if (!a || a->num <= 0 || a->num > 64) return;
        int j = 0;
        for (int i = 0; i < a->num; i++)
            if (a->data[i]) a->data[j++] = a->data[i];
        if (j != a->num) {
            logf("removed %d null PlayerArray entries (num %d -> %d)", a->num - j, a->num, j);
            a->num = j;
            log_players("  after sweep");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx in sweep", GetExceptionCode());
    }
}

// The active DebugCameraController and the HUD / PlayerState it spawned with (its PlayerState is
// added to PlayerArray at spawn). While it's on, it borrows the original controller's HUD and
// PlayerState, because game code expects Redout's own classes there.
const int OFF_PC_MYHUD = 0x2B0;  // APlayerController.MyHUD (reflection)
static void* g_dcc;
static void* g_dccWorld;
static void* g_dccOwnHud;
static void* g_dccOwnState;
static void* g_dccOrigPc;    // the game's controller the camera was switched on from
static void* g_dccOrigPawn;  // its Pawn at that moment
const int OFF_CONTROLLER_PAWN = 0x250;  // AController.Pawn (reflection)

static void wr(void* obj, int off, void* v) { *(void**)((u8*)obj + off) = v; }

static void remove_player(void* ps) {
    TArrayPtr* a = player_array();
    if (!a || !ps) return;
    for (int i = 0; i < a->num; i++)
        if (a->data[i] == ps) {
            for (int k = i; k + 1 < a->num; k++) a->data[k] = a->data[k + 1];
            a->num--;
            logf("  removed the debug camera's PlayerState %p from PlayerArray", ps);
            return;
        }
}

static void run(void* vp, void* pc, const wchar_t* cmd) {
    FString s = {cmd, (int)wcslen(cmd) + 1, (int)wcslen(cmd) + 1};
    g_exec(vp, &s, pc);
}

static void toggle_camera() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        logf("F5: controller %p (PlayerState %p)", pc, rd(pc, OFF_CONTROLLER_PLAYERSTATE));
        log_players("  before");
        run(vp, pc, L"EnableCheats");
        run(vp, pc, L"ToggleDebugCamera");
        void* vp2 = nullptr;
        void* pc2 = local_controller(&vp2);
        logf("  controller now %p (PlayerState %p)", pc2, pc2 ? rd(pc2, OFF_CONTROLLER_PLAYERSTATE) : nullptr);
        void* world = rd(vp, OFF_VIEWPORT_WORLD);
        if (world != g_dccWorld) g_dcc = nullptr;  // new level: the old DebugCameraController is gone
        if (pc2 && pc2 != pc) {
            if (pc == g_dcc) {
                // switched off: give the debug camera its own HUD / PlayerState back
                wr(pc, OFF_PC_MYHUD, g_dccOwnHud);
                wr(pc, OFF_CONTROLLER_PLAYERSTATE, g_dccOwnState);
                g_dccOrigPc = nullptr;
                logf("  switched off; debug camera's own HUD %p / PlayerState %p restored", g_dccOwnHud, g_dccOwnState);
            } else {
                // switched on: lend it the game's HUD and PlayerState (game UI casts the current
                // controller's MyHUD to its own HUD class: crash at exe+0xc5e628 on the pre-race screen)
                g_dcc = pc2;
                g_dccWorld = world;
                g_dccOrigPc = pc;
                g_dccOrigPawn = rd(pc, OFF_CONTROLLER_PAWN);
                g_dccOwnHud = rd(pc2, OFF_PC_MYHUD);
                g_dccOwnState = rd(pc2, OFF_CONTROLLER_PLAYERSTATE);
                wr(pc2, OFF_PC_MYHUD, rd(pc, OFF_PC_MYHUD));
                wr(pc2, OFF_CONTROLLER_PLAYERSTATE, rd(pc, OFF_CONTROLLER_PLAYERSTATE));
                remove_player(g_dccOwnState);
                logf("  switched on; debug camera now uses HUD %p / PlayerState %p (own %p / %p)",
                     rd(pc2, OFF_PC_MYHUD), rd(pc2, OFF_CONTROLLER_PLAYERSTATE), g_dccOwnHud, g_dccOwnState);
            }
        }
        log_players("  after");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx while running commands", GetExceptionCode());
    }
}

// Pressing Start on the pre-race screen with the camera on left the view stuck there (2026-12-20):
// the race starts on the game's own controller while the debug camera still owns the player.
// Guess: the race start gives that controller a new Pawn (the ship). If it does, switch the camera off.
static void watch_race_start() {
    if (!g_dccOrigPc) return;
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc || rd(vp, OFF_VIEWPORT_WORLD) != g_dccWorld || pc != g_dcc) { g_dccOrigPc = nullptr; return; }
        void* pawn = rd(g_dccOrigPc, OFF_CONTROLLER_PAWN);
        if (pawn == g_dccOrigPawn) return;
        logf("game controller's Pawn changed %p -> %p while the camera was on: switching it off", g_dccOrigPawn, pawn);
        toggle_camera();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx in race-start check", GetExceptionCode());
        g_dccOrigPc = nullptr;
    }
}

// Pause key / panel row: the engine's Pause exec on the local controller (AGameModeBase allows pausing in standalone).
static void toggle_pause() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        logf("pause: Pause command via controller %p", pc);
        run(vp, pc, L"Pause");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx while pausing", GetExceptionCode());
    }
}

// ---- settings: %APPDATA%\viewpoint-freecam\Redout2.ini / Redout.ini (this game's) + the shared settings.ini ----
// Keys Open / Exit / Panel / Pause / Hud and the camera-on behaviour (pause, HUD, menus, previous look, panel) are
// shared (fc::K, common/viewpoint-freecam/fc_settings.h). Read when the game starts and each time the camera goes on.
static struct {
    float speed = 3000;
    char f7[256] = "r.ForceLOD 0", f8[256] = "r.ForceLOD -1", f9[256] = "r.HLOD 0", f10[256] = "r.HLOD 1", f11[256] = "",
         prt[256] = "HighResShot 1";
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (3000 = 30 m/s). The mouse wheel changes it."},
    {"Commands", "F7", fc::ST_STR, RS.f7, sizeof RS.f7, "Console commands run by a key (F7-F11, PrintScreen), sent to the local player's controller. Several\ncommands on one key: separate with |. Read on every key press. Cheat commands need EnableCheats first,\ne.g. F11=EnableCheats|StreamLevelIn NeoTokyo_City_Port"},
    {"Commands", "F8", fc::ST_STR, RS.f8, sizeof RS.f8, nullptr},
    {"Commands", "F9", fc::ST_STR, RS.f9, sizeof RS.f9, nullptr},
    {"Commands", "F10", fc::ST_STR, RS.f10, sizeof RS.f10, nullptr},
    {"Commands", "F11", fc::ST_STR, RS.f11, sizeof RS.f11, nullptr},
    {"Commands", "PrintScreen", fc::ST_STR, RS.prt, sizeof RS.prt, "Screenshot, saved under %LOCALAPPDATA%\\Redout2 (Redout 1: \\redout)\\Saved\\Screenshots\\\n(HighResShot 2 = twice the resolution). Works with the camera off too."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static const char* game_id() {   // Redout 2 and Redout 1 keep separate settings files and logs
    static char id[16];
    if (!id[0]) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* n = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe;
        strcpy_s(id, _wcsnicmp(n, L"Redout2", 7) == 0 ? "Redout2" : "Redout");
    }
    return id;
}
static void load_settings() { fc::loadSettings(game_id(), strcmp(game_id(), "Redout2") == 0 ? "Redout 2" : "Redout", kSettings, kSettingCount); }
static fc::Setting* command_for(const char* key) {
    for (fc::Setting& s : kSettings) if (strcmp(s.section, "Commands") == 0 && _stricmp(s.key, key) == 0) return &s;
    return nullptr;
}
// Keys the window hook takes from the game: Open, Pause and the command keys F7-F11 (PrintScreen: handled apart).
static bool is_action_key(WPARAM wp) {
    int vk = (int)wp;
    if (vk == fc::K.open || vk == fc::K.pause) return true;
    if (vk == VK_SNAPSHOT) return false;
    char k[32];
    fc::keyName(vk, k, sizeof k);
    return command_for(k) != nullptr;
}

static void run_bound(const char* key) {
    fc::Setting* cmd = command_for(key);
    if (!cmd) return;
    fc::readSettingNow(*cmd);     // re-read on every press, so the file can be edited while the game runs
    char found[1024];
    snprintf(found, sizeof found, "%s", (char*)cmd->ptr);
    if (!found[0]) { logf("%s: nothing bound ([Commands] in %s.ini)", key, game_id()); return; }
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        for (char* cmd = strtok(found, "|"); cmd; cmd = strtok(nullptr, "|")) {
            while (*cmd == ' ') cmd++;
            wchar_t w[1024];
            MultiByteToWideChar(CP_UTF8, 0, cmd, -1, w, 1024);
            logf("%s: %s", key, cmd);
            run(vp, pc, w);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx running %s commands", GetExceptionCode(), key);
    }
}

// ---- window hook ----
static HWND g_hwnd;
static WNDPROC g_orig;

const UINT_PTR TIMER_ID = 0x46726565;  // 'Free'

// ---- free camera (F5, since 2026-12-21) ----
// The game's own controller stays in charge (the debug camera's controller swap caused both crashes
// and doesn't move in menus). Instead:
//   1. the camera manager's view target is set to the game's controller itself (not a CameraActor,
//      whose camera component would win over everything else), via APlayerController::SetViewTargetWithBlend
//      (virtual; slot read from its exec thunk at run time, 0xBE0 in both games);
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
// APlayerCameraManager.LockedFOV (not reflected; GetFOVAngle = vtable +0x6D0 reads `[rcx+0x23C]` in both games, right
// after DefaultFOV 0x238). When > 0 the renderer uses it instead of the view's FOV. Redout 1 sets it when the game
// is unpaused (F6 with the free camera on zoomed in, 2026-12-22; that it's this field is inferred), so it is
// kept at 0 while the camera is on and the game's value is given back at switch-off (build 13).
const int OFF_PCM_LOCKEDFOV = 0x23C;
struct MinimalView { float x, y, z, pitch, yaw, roll, fov; };  // start of FMinimalViewInfo
const int OFF_POV_PPWEIGHT = 0x38;  // FMinimalViewInfo.PostProcessBlendWeight (reflection; settings follow at +0x40)

// UpdateViewTarget: `mov rax,[rbx+0x230]` (CameraStyle); `cmp rax,[rip+NAME_Fixed]`; jne; lea rdx,[rbp+0x5C0] (saved POV)...
// Redout 2: 0x1436A5990, Redout 1: 0x142FC0990.
static const char FIXED_PATTERN[] =
    "48 8B 83 30 02 00 00 48 3B 05 ?? ?? ?? ?? 75 ?? 48 8D 95 C0 05 00 00 48 8D 4F 10 E8";
// UWorld::InsertPostProcessVolume (Redout 1 0x1431B6488, Redout 2 0x14389C318, unique in each):
// movsxd rbx,[rcx+PostProcessVolumes.Num]; ...; call [rax+18h] (the volume interface's GetProperties). Build 13.
static const char PPV_PATTERN[] =
    "48 8B 02 4C 8B F2 48 63 99 ?? ?? ?? ?? 48 8D 54 24 20 4C 8B F9 0F 29 74 24 40 49 8B CE FF 50 18";
static int g_offPPVolumes;  // UWorld.PostProcessVolumes (TArray of interface pointers)

// Where the player's view is handed to the renderer (ULocalPlayer::CalcSceneViewInitOptions), the camera manager's
// bGameCameraCutThisFrame (+0x27E0, bit 10) is copied: `mov ecx,[rax+27E0h]; shr ecx,0Ah; and cl,1; mov [rdi+1DCh],cl`.
// A frame marked as a cut starts temporal anti-aliasing over, so it comes out jagged. The game's own cameras keep
// running behind ours while the world isn't paused and can set the bit; `and cl,1` is made `and cl,0` while flying.
static const char CUT_PATTERN[] = "8B 88 ?? ?? ?? ?? C1 E9 0A 80 E1 01 88 8F";
static u8* g_cutMask;   // the instruction's 1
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
typedef bool (*IsGamePausedFn)(void* worldContext);
typedef bool (*SetGamePausedFn)(void* worldContext, bool paused);
static IsGamePausedFn g_isPaused;
static SetGamePausedFn g_setPaused;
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
    bool looking, ownRawInput;
    bool lookAlways, lookPaused;  // CamMouseLook=always (default): mouse look without a button; right click pauses it
    bool rearm;                   // level changed while on: switch on again once the new level's controller is stable
    void* rearmPc;
    int rearmFrames;
    bool wePaused;    // F5 paused the game (CamPause=1), so F5 off unpauses it
    void* hiddenHud;  // the HUD whose bShowHUD F5 cleared (CamHideHUD=1)
    float ppWeight;   // the view's post-process weight at switch-on (camera DoF / focus, photo-mode effects)
    bool keepPP;      // F toggles: keep that post-process (CamKeepPostProcess, default 0 = drop it)
    POINT anchor;
    long dx, dy;
    int retakes;
} C;

static u8* g_imageLo;
// Redout 2 (exe name Redout2-*.exe)? Redout 1 has the same engine and the same core camera code, but no
// photo mode and none of Redout 2's game classes, so the Redout 2-only parts (fixed exe addresses) stay off.
static bool g_r2;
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
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* exeName = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe;
    g_r2 = _wcsnicmp(exeName, L"Redout2", 7) == 0;
    logf("game: %ls (%s)", exeName, g_r2 ? "Redout 2" : "not Redout 2: photo-mode rows and race-camera watch off");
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
    if (!g_slotSetViewTarget) { logf("free camera: SetViewTargetWithBlend not found"); ok = false; }
    void fx_init(u8* base);
    fx_init(base);
    return ok;
}

// The game's own view-target changes are blocked while the camera is on (2026-12-21: before a race the
// intro camera was set again every frame, so taking the view back each frame lost). Every route
// (Blueprint SetViewTargetWithBlend, C++ APlayerController::SetViewTarget, sequencer camera cuts) ends in
// the virtual APlayerCameraManager::SetViewTarget(NewTarget, TransitionParams*): vtable slot 0x768 in both
// games (APlayerController::SetViewTarget calls [vtable+0x768] on its PlayerCameraManager; Redout 2
// 0x1436D12E1, Redout 1 0x142FEC9F1; engine body Redout 2 0x14369E1D0). That slot is patched in the
// camera manager's vtable; the hook remembers what the game wanted (given back at switch-off).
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

// Build 5: the game's call is no longer swallowed. Redout 2's camera manager class (AT4CameraManager) does its
// own bookkeeping in SetViewTarget (exe+0x17976E0): it works out the ship behind the target and moves its ship
// bindings (weak ship pointer +0x2A7C, the ship's OnExploded / OnDeathBy... / OnChassisHit events) to it.
// Swallowing the call skipped that; a restart then crashed on the camera manager's null `CameraRoot`
// component (+0x2A88). Now the game's call runs and the free camera takes
// the view back straight away, before anything is drawn with the game's target.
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

// Redout 2's race camera manager class AT4CameraManager (vtable in the current exe) and its CameraRoot field.
const u64 AT4_PCM_VTABLE = 0x47FE1B0;
const int OFF_AT4_CAMERAROOT = 0x2A88;
static u64 vt_of(void* obj) {
    if (!obj) return 0;
    __try {
        u8* vt = *(u8**)obj;
        return (vt >= g_imageLo && vt < g_imageHi) ? (u64)(vt - g_imageLo) : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
}
// Is obj of a Redout 2 class, given by its vtable's offset in Redout 2's exe? Always false in Redout 1.
static bool is_r2_class(void* obj, u64 vtRva) { return g_r2 && vt_of(obj) == vtRva; }

// ---- photo mode's kinetic lines and motion blur (build 6, Redout 2 only) ----
// Photo mode (exe+0x173A4F0 on opening, apply function exe+0x1757A20) creates both itself:
//  - motion blur: spawns its component's MotionBlurActorClass (BP_GlobalMotionBlur, an unbound post-process
//    component with a custom blur material) at the ship's root transform, sets "BlurSize" (= shutter speed,
//    0..5) through the actor's Blueprint event SetPostProcessScalarParameter, destroys it on closing;
//  - kinetic lines: a dynamic instance of KineticLinesMaterial as a post-process blendable (weight 1 on / 0
//    off); intensity (0..1) picks a point on four speed curves whose values go into four material parameters.
// The DLL does the same with the game's own functions. No pattern for these, so their first 16 bytes are
// checked at start-up (current exe); on a mismatch the rows stay unavailable.
const int OFF_SHIP_PHOTOCOMP = 0x5C78;   // AT4Ship(?)'s PhotoModeComponent (reflection)
const int OFF_PHC_BLURCLASS = 0x1F8;     // UT4PhotoModeComponent.MotionBlurActorClass
const int OFF_PHC_KLMATERIAL = 0x218;    // .KineticLinesMaterial
const int OFF_PHC_KLMID = 0x4B0;         // .KineticLinesMID (UPROPERTY: keeps our instance alive too)
const int OFF_ACTOR_ROOT = 0x130;        // AActor.RootComponent
const int OFF_SCENE_TRANSFORM = 0x1C0;   // USceneComponent.ComponentToWorld (as photo mode passes it)
const int OFF_COMP_WORLD = 0xA8;         // UActorComponent.WorldPrivate
const int OFF_PP_BLENDABLES = 0x550;     // FPostProcessSettings.WeightedBlendables.Array (16-byte {Weight, Object})
const int KL_CURVES[4] = {0x2A8, 0x330, 0x220, 0x3B8};  // FRuntimeFloatCurve, in the order of the names below
static const wchar_t* KL_PARAMS[4] = {L"04 FadeIn Start", L"03 FadeIn End", L"01 Effect Intensity",
                                      L"06 Radial Perturbation Amplitude"};
static const struct { u32 rva; const char* head; } FX_FN[] = {
    {0x1B2F0B0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x48\x8b\xd9\x48\x89\x54"},  // FName(const TCHAR*, FNAME_Add)
    {0x19A5750, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x48\x8b\x19\x48\x8b\xf9"},  // AT4MotionBlurActor::SetPostProcessScalarParameter
    {0x3510450, "\x40\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac"},  // UWorld::SpawnActor(Class, FTransform*, Params)
    {0x3888BA0, "\x33\xc0\x48\x89\x01\x80\x61\x29\xf0\x48\x89\x41\x08\x48\x89\x41"},  // FActorSpawnParameters()
    {0x3501BC0, "\x40\x53\x56\x57\x41\x54\x41\x55\x41\x57\x48\x81\xec\x18\x01\x00"},  // UWorld::DestroyActor
    {0x3545DA0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x60\x48\x8b\xda\x48\x8b\xf9"},  // UMaterialInstanceDynamic::Create
    {0x3558450, "\x48\x83\xec\x38\x48\x89\x54\x24\x20\x48\x8d\x54\x24\x20\xc6\x44"},  // UMaterialInstanceDynamic::SetScalarParameterValue
    {0x33A19F0, "\x48\x8b\x81\x80\x00\x00\x00\x48\x85\xc0\x74\x05\x48\x83\xc0\x30"},  // FRuntimeFloatCurve::GetRichCurveConst
    {0x339FF80, "\x48\x63\x41\x78\x4c\x6b\xc0\x1c\x48\x8b\x41\x70\x41\x0f\x10\x44"},  // FRichCurve::GetLastKey (no empty check)
    {0x339CD50, "\xf3\x0f\x11\x4c\x24\x10\x4c\x8b\xdc\x53\x57\x48\x83\xec\x68\x48"},  // FRichCurve::Eval
    {0x080BD60, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x63\x79\x08\x48\x8b"},  // TArray<16-byte>::ResizeGrow
};
typedef void* (*FNameW_t)(u64* out, const wchar_t* s, int find);
typedef void (*BPSetScalar_t)(void* actor, u64 name, float v);
typedef void* (*SpawnT_t)(void* world, void* cls, const void* transform, void* params);
typedef void* (*SpawnParams_t)(void* buf);
typedef bool (*Destroy_t)(void* world, void* actor, bool netForce, bool modifyLevel);
typedef void* (*MIDCreate_t)(void* parent, void* outer);
typedef void (*MIDSet_t)(void* mid, u64 name, float v);
typedef void* (*RTRich_t)(void* rtcurve);
typedef void* (*LastKey_t)(void* rich, void* out);
typedef float (*Eval_t)(void* rich, float t, float def);
typedef void (*Grow16_t)(void* arr, int oldNum);
static struct {
    bool ok;            // functions verified
    void* fn[11];
    bool named;         // FNames built (needs the engine's name table: done on first use)
    u64 nBlur, nKL[4];
    bool avail;         // this frame: a race ship with a photo-mode component
    void* comp;
    void* mid;          // kinetic-lines material instance in use
    bool klWrote;       // the Kinetic lines row has written its blendable weight since F5
    float midFor;       // intensity its parameters were set for (-1 = not yet)
    void* blur;         // our spawned BP_GlobalMotionBlur
    void* blurWorld;
    float blurFor;
} FX;

void fx_init(u8* base) {
    if (!g_r2) { FX.ok = false; logf("photo-mode effects: Redout 2 only (kinetic lines / motion blur rows unavailable)"); return; }
    FX.ok = true;
    for (int i = 0; i < 11; i++) {
        u8* p = base + FX_FN[i].rva;
        FX.fn[i] = p;
        if (memcmp(p, FX_FN[i].head, 16) != 0) {
            FX.ok = false;
            logf("photo-mode effects: function %d at exe+0x%x doesn't match (other game version?); kinetic lines / "
                 "motion blur rows unavailable", i, FX_FN[i].rva);
            return;
        }
    }
    logf("photo-mode effects: functions found (kinetic lines, motion blur)");
}

static void fx_names() {
    if (FX.named) return;
    ((FNameW_t)FX.fn[0])(&FX.nBlur, L"BlurSize", 1);
    for (int i = 0; i < 4; i++) ((FNameW_t)FX.fn[0])(&FX.nKL[i], KL_PARAMS[i], 1);
    FX.named = true;
}

struct Blendable { float w; u32 pad; void* obj; };
struct BlendArray { Blendable* data; int num, max; };

// Weight of `obj` in a view's blendables (appended when missing and w > 0).
static void blend_set(u8* pp, void* obj, float w) {
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    for (int i = 0; i < a->num; i++)
        if (a->data[i].obj == obj) { a->data[i].w = w; return; }
    if (w <= 0) return;
    int n = a->num;
    a->num = n + 1;
    if (a->num > a->max) ((Grow16_t)FX.fn[10])(a, n);
    a->data[n].w = w; a->data[n].pad = 0; a->data[n].obj = obj;
}

static void* fx_component(void* pc) {
    if (!FX.ok || !is_r2_class(C.pcm, AT4_PCM_VTABLE)) return nullptr;  // race levels only (ship pawn)
    void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
    if (!looks_alive(pawn)) return nullptr;
    void* comp = rd(pawn, OFF_SHIP_PHOTOCOMP);
    if (!looks_alive(comp) || !looks_alive(rd(comp, OFF_PHC_KLMATERIAL))) return nullptr;
    return comp;
}

static void fx_blur_destroy(bool worldAlive) {
    if (FX.blur && worldAlive && looks_alive(FX.blur)) {
        ((Destroy_t)FX.fn[4])(FX.blurWorld, FX.blur, false, true);
        logf("motion blur actor %p destroyed", FX.blur);
    }
    FX.blur = nullptr;
}

// ---- settings panel (Tab): the game's photo-mode settings that change the picture ----
// Photo mode writes them into its camera's FPostProcessSettings with bOverride_ bits; the same fields are
// written here into the view's FMinimalViewInfo.PostProcessSettings (+0x40) every frame. The previous
// camera's settings are snapshotted at switch-on: with "inherit" on (I; F until build 7) its override bits and values are the
// starting point (F5 from photo mode keeps its look), off = only the rows changed here apply.
const int OFF_POV_PP = 0x40;
const int OFF_PP_SENSORWIDTH = 0x480, OFF_PP_MINFSTOP = 0x30C;  // DepthOfFieldSensorWidth (bit 0x16/0x80), MinFstop
const int PP_BITS = 0x20;  // bOverride_ bits: bytes 0..0x1F (0x20: one other bit, 0x21.. BloomMethod, AutoExposureMethod)

enum RowKind { K_SPEED, K_FOV, K_ROLL, K_FREE, K_LOOK, K_PAUSE, K_DOF, K_PP, K_VEC, K_APERTURE, K_SENSOR, K_AF, K_KL, K_KLI, K_MB, K_MBS };
struct Row {
    const wchar_t* cat;
    const wchar_t* name;
    RowKind kind;
    int off;            // field offset in FPostProcessSettings
    int bitByte; u8 bitMask;
    float lo, hi, step;  // step: added per press (multiplied for `mul`); Shift = 5 steps
    float def;           // engine default (shown when the field isn't overridden)
    const wchar_t* fmt;
    bool mul;
};
static const float APERTURES[] = {0.5f, 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f, 1.4f, 1.6f, 1.8f, 2.0f, 2.2f, 2.5f, 2.8f, 4.0f, 5.6f, 8.0f, 11.0f, 16.0f, 22.0f, 32.0f, 45.0f, 64.0f};
static constexpr Row ROWS[] = {
    {L"Camera", L"Speed", K_SPEED, 0, 0, 0, 1, 100000000, 1.25f, 3000, L"%.1f m/s", true},   // cm/s, shown in m/s
    {L"Camera", fc::LOOK_ROW, K_LOOK, 0, 0, 0, 0, 0, 0, 0, nullptr},
    {L"Camera", L"Field of view", K_FOV, 0, 0, 0, 1, 179, 1, 90, L"%.1f\u00b0"},
    {L"Camera", L"Roll", K_ROLL, 0, 0, 0, -180, 180, 1, 0, L"%.1f\u00b0"},
    {L"Camera", L"Free rotation", K_FREE, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Camera", fc::PAUSE_ROW, K_PAUSE, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Depth of field", L"Depth of field", K_DOF, 0x484, 0x16, 0x08, 0, 1, 1, 0, nullptr},
    // build 7: autofocus = focal distance follows the camera's distance to the ship (not in photo mode)
    {L"Depth of field", L"Focus on ship", K_AF, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Depth of field", L"Focal distance", K_PP, 0x484, 0x16, 0x08, 1, 10000000, 1.1f, 500, L"%.0f", true},
    {L"Depth of field", L"Aperture", K_APERTURE, 0x308, 0x16, 0x10, 0.5f, 64, 1, 2.8f, L"f/%.3g"},
    // build 9: sensor width (mm). Same field of view + bigger sensor = longer lens = shallower depth of field.
    // Default 24.576 (engine) while the panel's depth of field is on; 36 = full frame, 70 = IMAX-like.
    {L"Depth of field", L"Sensor width", K_SENSOR, 0x480, 0x16, 0x80, 0.1f, 100000, 1.1f, 24.576f, L"%.1f mm", true},
    {L"Picture", L"Exposure", K_PP, 0x314, 0x0A, 0x80, -15, 15, 0.1f, 0, L"%+.2f"},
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
    // build 6: photo mode's own effects (not post-process fields; see "kinetic lines and motion blur" above).
    // Start values when switched on: photo mode's default is 0 for both sliders, which shows nothing.
    {L"Effects", L"Kinetic lines", K_KL, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Effects", L"Kinetic intensity", K_KLI, 0, 0, 0, 0, 1, 0.05f, 0.5f, L"%.2f"},
    {L"Motion blur", L"Motion blur", K_MB, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Motion blur", L"Shutter speed", K_MBS, 0, 0, 0, 0, 100, 0.05f, 1, L"%.2f"},
};
const int R_DOF = 6, R_AF = 7, R_FD = 8, R_AP = 9, R_SW = 10, R_CA = 19, R_CAO = 20, R_KL = 22, R_KLI = 23, R_MB = 24, R_MBS = 25;
static bool g_paused;   // the game is paused (status_update)
const int NROWS = sizeof ROWS / sizeof ROWS[0];
static_assert(ROWS[R_FD].off == 0x484 && ROWS[R_FD].kind == K_PP && ROWS[R_DOF].kind == K_DOF && ROWS[R_AF].kind == K_AF && ROWS[R_AP].kind == K_APERTURE &&
              ROWS[R_SW].kind == K_SENSOR && ROWS[R_CA].off == 0x214 && ROWS[R_CAO].off == 0x218 && ROWS[R_KL].kind == K_KL && ROWS[R_KLI].kind == K_KLI && ROWS[R_MB].kind == K_MB &&
              ROWS[R_MBS].kind == K_MBS, "row indices");

static struct {
    bool set[NROWS];       // changed here (cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    int sel;
    bool visible;          // Tab
    u8 snapBits[PP_BITS];  // previous camera's override bits and the managed fields, at switch-on
    float snapF[NROWS][4];
    float snapMinFstop;    // not a row, but lowered with the aperture
    Blendable snapBlend[16];
    int snapBlendN;
    float roll;
    HFONT font, bold;
    int fontH;               // last screen rect
} P;

// autofocus: the controller's pawn (the ship in a race) and the camera's distance to its root, every frame
static struct { bool avail; float dist; void* pawn; } AF;
static bool af_on() { return AF.avail && P.set[R_AF] && P.val[R_AF] != 0; }

// Scene values (build 13). A row the camera doesn't override shows "(scene)": until build 12 that was the engine
// default, but the level's post-process volumes are blended in by the renderer too (Redout 1: a volume's
// exposure +1 showed as "+0.0 (scene)", 2026-12-22). So the volumes are blended here the way
// UWorld::AddPostProcessingSettings does it (Redout 1 0x1431A6E8C, read from the code):
//   for each entry of UWorld.PostProcessVolumes (TArray<IInterface_PostProcessVolume*>, sorted by priority):
//     props = GetProperties() (interface vtable +0x18); skip if !bIsEnabled;
//     w = clamp(BlendWeight, 0, 1);
//     if !bIsUnbound: dist = 0; EncompassesPoint(view location, 0, &dist) (+0x10, return value unused);
//                     skip if dist < 0 or dist > BlendRadius; if BlendRadius >= 1: w *= 1 - dist / BlendRadius;
//     if w > 0: each overridden field = lerp(field, volume's value, w)  (FSceneView::OverridePostProcessSettings)
// The list's offset comes from UWorld::InsertPostProcessVolume (PPV_PATTERN; 0x578 in both games).
static bool is_pp_row(int i);
struct PPVProps { u8* settings; float priority, blendRadius, blendWeight; u8 enabled, unbound, pad[2]; };  // 0x18
typedef PPVProps* (*PPVGetProps_t)(void* self, PPVProps* out);
typedef bool (*PPVEncompasses_t)(void* self, const float* point, float sphereRadius, float* outDist);
static struct {
    float val[NROWS][4];
    bool touched[NROWS];  // some volume at this spot overrides the field
    int volumes, used;
} SC;

static void scene_update_raw() {
    float val[NROWS][4];
    bool touched[NROWS] = {};
    for (int i = 0; i < NROWS; i++) {
        float d = (ROWS[i].kind == K_DOF || i == R_FD) ? 0.0f : ROWS[i].def;  // engine focal distance default 0 = off
        val[i][0] = val[i][1] = val[i][2] = d; val[i][3] = 1;
    }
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
    if (num != SC.volumes || used != SC.used) logf("scene post-process: %d volume(s) in the world, %d apply here", num, used);
    SC.volumes = num; SC.used = used;
}

static void panel_redraw();
static void scene_update() {
    static int fails;
    float before[NROWS];
    for (int i = 0; i < NROWS; i++) before[i] = SC.touched[i] ? SC.val[i][0] : -1e30f;
    __try { scene_update_raw(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(SC.touched, 0, sizeof SC.touched);
        if (fails++ < 5) logf("exception 0x%08lx reading the scene's post-process volumes", GetExceptionCode());
    }
    for (int i = 0; i < NROWS; i++)
        if ((SC.touched[i] ? SC.val[i][0] : -1e30f) != before[i]) { panel_redraw(); break; }
}

static bool is_pp_row(int i) { RowKind k = ROWS[i].kind; return k == K_DOF || k == K_PP || k == K_VEC || k == K_APERTURE || k == K_SENSOR; }
static bool is_fx_row(int i) { return ROWS[i].kind >= K_KL; }
// Rows left out of the panel: photo mode's effects where they can't work at all (Redout 1 has no photo mode,
// or the exe's functions don't match). In Redout 2 outside races they stay, but can't be used (row_off).
static bool row_shown(int i) { return !(is_fx_row(i) && !FX.ok); }
static bool snap_bit(int i) { return (P.snapBits[ROWS[i].bitByte] & ROWS[i].bitMask) != 0; }

// Value shown / used when the row hasn't been changed here: the inherited one if inheriting and the previous
// camera overrode it, else the engine default.
static float base_value(int i) {
    const Row& r = ROWS[i];
    if (r.kind == K_SPEED) return C.speed;
    if (r.kind == K_FOV) return C.fov;
    if (r.kind == K_ROLL) return P.roll;
    if (r.kind == K_FREE) return fc::K.freeRotation ? 1.0f : 0.0f;
    if (r.kind == K_PAUSE) return g_paused ? 1.0f : 0.0f;
    if (is_fx_row(i)) return r.def;
    if (r.kind == K_SENSOR && P.set[R_DOF] && P.val[R_DOF] != 0) return r.def;  // our depth of field: engine default
    if (r.kind == K_DOF) return ((C.keepPP && snap_bit(i) && P.snapF[i][0] > 0) || (SC.touched[i] && SC.val[i][0] > 0)) ? 1.0f : 0.0f;
    if (C.keepPP && snap_bit(i)) return P.snapF[i][0];
    if (SC.touched[i] && !(i == R_FD && SC.val[i][0] <= 0)) return SC.val[i][0];  // the level's volumes (build 13)
    return r.def;
}
static float row_value(int i) {
    if (i == R_FD && af_on()) return AF.dist;
    return (ROWS[i].kind == K_FOV || ROWS[i].kind == K_ROLL || ROWS[i].kind == K_FREE || !P.set[i]) ? base_value(i) : P.val[i]; }
// Rows that can't do anything right now (fc_panel.h, PanelDef::off): photo mode's effects outside a race, the
// autofocus without a ship, the aberration's offset without aberration.
static bool row_off(int i) {
    if (is_fx_row(i)) return !FX.avail;
    if (ROWS[i].kind == K_AF) return !AF.avail;
    if (i == R_CAO) return row_value(R_CA) <= 0;
    return false;
}
static bool row_usable(int i) { return row_shown(i) && !row_off(i); }
// The value isn't the starting one (what R gives): drawn white, else grey.
static bool row_edited(int i) {
    if (i == R_FD && af_on()) return false;   // the autofocus' distance
    switch (ROWS[i].kind) {
    case K_PAUSE: return true;   // a state, not a setting
    case K_LOOK: return fc::lookEdited();
    case K_FREE: return fc::freeEdited();
    case K_ROLL: return fc::rolled(P.roll);
    case K_FOV: return fc::differs(C.fov, C.startFov);
    case K_SPEED: return fc::differs(C.speed, RS.speed);
    default: return P.set[i] && fc::differs(row_value(i), base_value(i));
    }
}

// Is `obj` one of photo mode's own blendables (its filter / kinetic lines)? Only those are inherited (build 11):
// the race camera also adds short-lived ones, e.g. the collision crack MI_PP_CollisionBrokenGlass
// (Effects/Camera/CollisionEffect/Material/), which would otherwise stay on screen for the whole session.
const u64 SHIP_VTABLE = 0x47FD300;       // the race ship pawn's class (log: autofocus pawn)
const int OFF_PHC_BLENDABLES = 0x4C0;    // UT4PhotoModeComponent.CurrentBlendables (16-byte {Weight, Object})
static bool photo_blendable(void* pc, void* obj) {
    void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
    if (!obj || !looks_alive(pawn) || !is_r2_class(pawn, SHIP_VTABLE)) return false;
    void* comp = rd(pawn, OFF_SHIP_PHOTOCOMP);
    if (!looks_alive(comp)) return false;
    if (obj == rd(comp, OFF_PHC_KLMID)) return true;
    BlendArray* a = (BlendArray*)((u8*)comp + OFF_PHC_BLENDABLES);
    for (int i = 0; i < a->num && i < 64; i++) if (a->data[i].obj == obj) return true;
    return false;
}

static void pp_snapshot(u8* pp, void* pc) {
    memcpy(P.snapBits, pp, PP_BITS);
    logf("previous camera's depth of field: override bits 0x%02x, focal distance %.0f, f/%.2f, min f/%.2f, sensor width %.2f mm",
         pp[0x16], *(float*)(pp + 0x484), *(float*)(pp + 0x308), *(float*)(pp + OFF_PP_MINFSTOP), *(float*)(pp + OFF_PP_SENSORWIDTH));
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, ROWS[i].kind == K_VEC ? 16 : 4);
    P.snapMinFstop = *(float*)(pp + OFF_PP_MINFSTOP);
    // previous camera's blendables (photo-mode filter / kinetic lines ...): their weights are put back with
    // inherit on and set to 0 with inherit off (only matters once the view's post-process weight is 1)
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    P.snapBlendN = 0;
    for (int i = 0; i < a->num && P.snapBlendN < 16; i++, P.snapBlendN++) {
        P.snapBlend[P.snapBlendN] = a->data[i];
        if (!photo_blendable(pc, a->data[i].obj)) P.snapBlend[P.snapBlendN].w = 0;  // dropped (set to weight 0)
        logf("previous camera's blendable %p weight %.2f: %s", a->data[i].obj, a->data[i].w,
             P.snapBlend[P.snapBlendN].w > 0 || a->data[i].w <= 0 ? "kept (photo mode's)" : "dropped (not photo mode's)");
    }
}

static bool any_set() {
    for (int i = 0; i < NROWS; i++) if (P.set[i] && is_pp_row(i)) return true;
    if (FX.avail && P.set[R_KL] && P.val[R_KL] != 0) return true;  // the kinetic-lines blendable needs weight 1
    return false;
}

// Rebuild the managed part of a view's post-process from the snapshot + the rows changed here.
static void pp_apply(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], ROWS[i].kind == K_VEC ? 16 : 4);
    *(float*)(pp + OFF_PP_MINFSTOP) = P.snapMinFstop;
    if (C.keepPP) memcpy(pp, P.snapBits, PP_BITS);
    else memset(pp, 0, PP_BITS);
    for (int i = 0; i < NROWS; i++) {
        const Row& r = ROWS[i];
        if (!P.set[i] || !is_pp_row(i)) continue;
        float v = P.val[i];
        if (r.kind == K_DOF) {
            if (v == 0) *(float*)(pp + r.off) = 0;  // focal distance 0 = depth of field off
            else {
                int fd = R_FD, ap = R_AP;           // on: focal distance (or autofocus) and aperture rows' values
                *(float*)(pp + ROWS[fd].off) = row_value(fd);
                *(float*)(pp + ROWS[ap].off) = row_value(ap);
                pp[ROWS[ap].bitByte] |= ROWS[ap].bitMask;
                // the engine's DepthOfFieldMinFstop (default 1.2) is the widest the lens opens: lowered with the
                // aperture so f-numbers below it aren't cut off (build 12)
                if (row_value(ap) < *(float*)(pp + OFF_PP_MINFSTOP) || !(pp[0x16] & 0x20)) {
                    *(float*)(pp + OFF_PP_MINFSTOP) = row_value(ap) < 1.2f ? row_value(ap) : 1.2f;
                    pp[0x16] |= 0x20;
                }
                // the engine's default sensor width: an inherited one (pre-race intro camera) can make the
                // sharp zone paper-thin with the free camera's own field of view (build 8; inferred)
                *(float*)(pp + OFF_PP_SENSORWIDTH) = row_value(R_SW);
                pp[0x16] |= 0x80;
            }
        } else if (r.kind == K_VEC) {
            float* f = (float*)(pp + r.off);
            f[0] = f[1] = f[2] = v; f[3] = 1;
        } else {
            *(float*)(pp + r.off) = v;
        }
        pp[r.bitByte] |= r.bitMask;
    }
    // A switched-off depth of field must stay off even when its distance / aperture rows were changed after.
    if (P.set[R_DOF] && P.val[R_DOF] == 0) *(float*)(pp + ROWS[R_DOF].off) = 0;
    // autofocus last, so it wins over an inherited depth of field and a hand-set focal distance (build 10 fix:
    // with the game's depth of field already on, the auto distance was shown but never written)
    else if (af_on() && row_value(R_DOF) != 0) {
        *(float*)(pp + ROWS[R_FD].off) = AF.dist;
        pp[ROWS[R_FD].bitByte] |= ROWS[R_FD].bitMask;
    }
    *(float*)(pov + OFF_POV_PPWEIGHT) = any_set() ? 1.0f : (C.keepPP ? C.ppWeight : 0.0f);
    // blendables: the previous camera's keep their weight only with inherit on; ours follows the panel
    // (left alone while the Kinetic lines row hasn't been touched)
    for (int k = 0; k < P.snapBlendN; k++)
        if (P.snapBlend[k].obj != FX.mid || !P.set[R_KL]) blend_set(pp, P.snapBlend[k].obj, C.keepPP ? P.snapBlend[k].w : 0.0f);
    if (FX.avail && FX.mid && P.set[R_KL]) {
        blend_set(pp, FX.mid, P.val[R_KL] != 0 ? 1.0f : 0.0f);
        FX.klWrote = true;
    } else if (FX.klWrote && FX.mid && !P.set[R_KL]) {   // row reset: the lines we added go again (the view keeps its list)
        bool inherited = false;
        for (int k = 0; k < P.snapBlendN; k++) inherited |= P.snapBlend[k].obj == FX.mid;
        if (!inherited) blend_set(pp, FX.mid, 0);
    }
}

static void panel_redraw();

// Kinetic-lines parameters for an intensity, as photo mode's apply function does it (exe+0x1757E56..):
// t = intensity * max(1, last key time of each of the four curves); each parameter = its curve at t.
static void fx_kl_params(void* comp, void* mid, float intensity) {
    void* rich[4];
    float tmax = 1.0f;
    for (int i = 0; i < 4; i++) {
        rich[i] = ((RTRich_t)FX.fn[7])((u8*)comp + KL_CURVES[i]);
        if (!rich[i] || *(int*)((u8*)rich[i] + 0x78) <= 0) { logf("kinetic lines: curve %d missing", i); return; }
        u8 key[0x20];
        ((LastKey_t)FX.fn[8])(rich[i], key);
        float t = *(float*)(key + 4);
        if (t > tmax) tmax = t;
    }
    float t = intensity * tmax;
    float v[4];
    for (int i = 0; i < 4; i++) {
        v[i] = ((Eval_t)FX.fn[9])(rich[i], t, 0.0f);
        ((MIDSet_t)FX.fn[6])(mid, FX.nKL[i], v[i]);
    }
    logf("kinetic lines: intensity %.2f -> curve time %.0f of %.0f: %s %.3f, %s %.3f, %s %.3f, %s %.3f", intensity, t,
         tmax, "fade-in start", v[0], "fade-in end", v[1], "effect intensity", v[2], "radial perturbation", v[3]);
}

// Every frame while the free camera is on (game thread), before the view is written.
static void fx_update(void* pc) {
    void* comp = fx_component(pc);
    bool was = FX.avail;
    FX.avail = comp != nullptr;
    if (FX.avail != was) panel_redraw();
    if (!comp) { FX.comp = nullptr; return; }
    fx_names();
    if (comp != FX.comp) { FX.comp = comp; FX.mid = nullptr; FX.midFor = -1; }

    // kinetic lines: photo mode's instance if it made one, else ours (kept in the component's field so the
    // garbage collector sees it; photo mode replaces it with a new one when it opens)
    if (P.set[R_KL] && P.val[R_KL] != 0) {
        void* mid = rd(comp, OFF_PHC_KLMID);
        if (!looks_alive(mid)) {
            mid = ((MIDCreate_t)FX.fn[5])(rd(comp, OFF_PHC_KLMATERIAL), comp);
            if (mid) *(void**)((u8*)comp + OFF_PHC_KLMID) = mid;
            logf("kinetic lines: material instance %p created", mid);
        }
        if (mid != FX.mid) { FX.mid = mid; FX.midFor = -1; }
        float in = row_value(R_KLI);
        if (FX.mid && in != FX.midFor) { fx_kl_params(comp, FX.mid, in); FX.midFor = in; }
    } else if (!FX.mid) {
        void* mid = rd(comp, OFF_PHC_KLMID);  // so switching it off also reaches photo mode's instance
        if (looks_alive(mid)) FX.mid = mid;
    }

    // motion blur: our own BP_GlobalMotionBlur while switched on
    bool blurOn = P.set[R_MB] && P.val[R_MB] != 0;
    if (blurOn && !FX.blur) {
        void* cls = rd(comp, OFF_PHC_BLURCLASS);
        void* world = rd(comp, OFF_COMP_WORLD);
        void* root = rd(rd(pc, OFF_CONTROLLER_PAWN), OFF_ACTOR_ROOT);
        if (cls && looks_alive(world) && looks_alive(root)) {
            alignas(16) u8 params[0x100] = {};
            ((SpawnParams_t)FX.fn[3])(params);
            FX.blur = ((SpawnT_t)FX.fn[2])(world, cls, (u8*)root + OFF_SCENE_TRANSFORM, params);
            FX.blurWorld = world;
            FX.blurFor = -1;
            logf("motion blur actor %p spawned (class %p)", FX.blur, cls);
        }
    }
    if (!blurOn && FX.blur) fx_blur_destroy(true);
    if (FX.blur) {
        float s = row_value(R_MBS);
        if (s != FX.blurFor) {
            ((BPSetScalar_t)FX.fn[1])(FX.blur, FX.nBlur, s);
            FX.blurFor = s;
            logf("motion blur: BlurSize %.2f", s);
        }
    }
}
// Autofocus distance: camera to the pawn's root component (ComponentToWorld translation at +0x10).
static void af_update(void* pc) {
    void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
    void* root = looks_alive(pawn) ? rd(pawn, OFF_ACTOR_ROOT) : nullptr;
    bool was = AF.avail;
    AF.avail = looks_alive(root);
    if (pawn != AF.pawn) { AF.pawn = pawn; logf("autofocus: pawn %p (vtable exe+0x%llx), root %p", pawn, vt_of(pawn), root); }
    if (AF.avail) {
        float* t = (float*)((u8*)root + OFF_SCENE_TRANSFORM + 0x10);
        float dx = t[0] - C.x, dy = t[1] - C.y, dz = t[2] - C.z;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        AF.dist = d < ROWS[R_FD].lo ? ROWS[R_FD].lo : d > ROWS[R_FD].hi ? ROWS[R_FD].hi : d;
        static ULONGLONG lastLog;
        if (af_on() && GetTickCount64() - lastLog > 2000) {
            lastLog = GetTickCount64();
            logf("autofocus: distance %.0f, camera (%.0f %.0f %.0f) fov %.1f, ship root (%.0f %.0f %.0f), aperture f/%.1f", d,
                 C.x, C.y, C.z, C.fov, t[0], t[1], t[2], row_value(R_AP));
        }
    }
    if (AF.avail != was) panel_redraw();
}
static void af_update_safe(void* pc) {
    static int fails;
    __try { af_update(pc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        AF.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in autofocus", GetExceptionCode());
    }
}

static void fx_try(void* pc) {
    af_update_safe(pc);
    static int fails;
    __try { fx_update(pc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        FX.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in kinetic lines / motion blur", GetExceptionCode());
    }
}
static void fx_update_safe(void* pc) {
    fx_try(pc);
    int s = fc::nearRow(P.sel, NROWS, row_usable);   // the selected row can't be used any more
    if (s != P.sel) { P.sel = s; panel_redraw(); }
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
}

// Left / right on the selected row (dir -1 / +1), n steps (1, 5 or 0.2).
static void row_change(int dir, float n) {
    int i = P.sel;
    const Row& r = ROWS[i];
    if (r.kind == K_PAUSE) { toggle_pause(); return; }
    if (r.kind == K_LOOK) { fc::lookChange(dir, n); return; }
    float v = row_value(i);
    switch (r.kind) {
    case K_DOF: case K_AF: case K_KL: case K_MB: case K_FREE: v = v ? 0.0f : 1.0f; break;
    case K_APERTURE: {
        if (n < 1) { v = fmaxf(r.lo, fminf(r.hi, v * powf(1.26f, dir * n))); break; }   // between the listed ones (1.26 = 2/3 stop)
        int k = 0, cnt = (int)(sizeof APERTURES / sizeof APERTURES[0]);
        for (int j = 0; j < cnt; j++) if (fabsf(APERTURES[j] - v) < fabsf(APERTURES[k] - v)) k = j;
        k += dir * (n > 1 ? 3 : 1);
        v = APERTURES[k < 0 ? 0 : k >= cnt ? cnt - 1 : k];
        break;
    }
    default:
        if (r.mul) v *= powf(r.kind == K_SPEED ? fc::K.wheelStep : r.step, (float)(dir * n));
        else {
            float grid = r.step * fminf(n, 1);   // values stay on multiples of the step (of its fifth, for small steps)
            v = roundf((v + r.step * dir * n) / grid) * grid + 0.0f;   // + 0: no "-0.0"
        }
        if (v < r.lo) v = r.lo;
        if (v > r.hi) v = r.hi;
    }
    if (r.kind == K_SPEED) C.speed = v;
    else if (r.kind == K_FOV) C.fov = v;
    else if (r.kind == K_ROLL) P.roll = v;
    else if (r.kind == K_FREE) { fc::K.freeRotation = v != 0; logf("free rotation %s", v != 0 ? "on" : "off"); }
    else { P.val[i] = v; P.set[i] = true; }
    // changing the distance or aperture of a depth of field that's off switches it on (as in photo mode)
    if ((i == R_FD || i == R_AP || i == R_SW) && row_value(R_DOF) == 0) { P.val[R_DOF] = 1; P.set[R_DOF] = true; }
    // autofocus on switches depth of field on; a manual focal distance (starting from the auto one) ends it
    if (i == R_AF && v != 0 && row_value(R_DOF) == 0) { P.val[R_DOF] = 1; P.set[R_DOF] = true; }
    if (i == R_FD && P.set[R_AF]) P.val[R_AF] = 0;
    // same for the effects: changing a slider switches its effect on
    if (i == R_KLI && row_value(R_KL) == 0) { P.val[R_KL] = 1; P.set[R_KL] = true; }
    if (i == R_MBS && row_value(R_MB) == 0) { P.val[R_MB] = 1; P.set[R_MB] = true; }
}

static void row_reset(int i) {
    if (ROWS[i].kind == K_SPEED) C.speed = RS.speed;
    else if (ROWS[i].kind == K_FOV) C.fov = C.startFov;
    else if (ROWS[i].kind == K_ROLL) P.roll = 0;
    else if (ROWS[i].kind == K_FREE) fc::readSharedNow(&fc::K.freeRotation);
    else if (ROWS[i].kind == K_LOOK) fc::lookReset();
    else if (ROWS[i].kind == K_PAUSE) return;   // R leaves the pause alone
    else P.set[i] = false;
}

// The Game row's paused / running, looked up once a frame with a controller known to be right; the numbers are
// repainted twice a second.
static void status_update(void* pc) {
    static DWORD last;
    if (P.visible) fc::panelDevice();
    bool p = g_isPaused && g_isPaused(pc);
    DWORD now = GetTickCount();
    if (p == g_paused && now - last < 500) return;
    g_paused = p; last = now;
    fc::surfaceRedraw();
}

// Paints the whole panel into `mem` (w x h); fc_overlay.h shows it in the game's frame or in its own window.
static void panel_paint(HDC mem, int w, int h) {
    RECT rc = {0, 0, w, h};
    HBRUSH bg = CreateSolidBrush(RGB(16, 18, 24));
    FillRect(mem, &rc, bg);
    DeleteObject(bg);
    SetBkMode(mem, TRANSPARENT);
    int lh = P.fontH + P.fontH / 3, pad = P.fontH / 2, y = pad;
    RECT t;
    SelectObject(mem, P.bold);
    SetTextColor(mem, RGB(255, 255, 255));
    t = {pad, y, rc.right - pad, y + lh};
    wchar_t title[64];
    fc::panelTitle(title, g_r2 ? L"Redout 2" : L"Redout");
    DrawTextW(mem, title, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(mem, P.font);
    y += lh;
    if (!C.keepPP) {   // KeepLook=0: the previous camera's look was dropped
        SetTextColor(mem, RGB(150, 150, 160));
        t = {pad, y, rc.right - pad, y + lh};
        DrawTextW(mem, L"game's settings ignored (ini)", -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
    const wchar_t* cat = nullptr;
    for (int i = 0; i < NROWS; i++) {
        if (!row_shown(i)) continue;
        if (!cat || wcscmp(cat, ROWS[i].cat) != 0) {
            cat = ROWS[i].cat;
            y += lh / 4;
            SelectObject(mem, P.bold);
            SetTextColor(mem, RGB(240, 170, 60));
            t = {pad, y, rc.right - pad, y + lh};
            DrawTextW(mem, cat, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SelectObject(mem, P.font);
            y += lh;
        }
        bool off = row_off(i), sel = i == P.sel && !off;
        if (sel) {
            RECT sr = {pad / 2, y, rc.right - pad / 2, y + lh};
            HBRUSH sb = CreateSolidBrush(RGB(60, 70, 100));
            FillRect(mem, &sr, sb);
            DeleteObject(sb);
        }
        SetTextColor(mem, off ? fc::col::dim : fc::col::text);
        t = {pad * 2, y, rc.right - pad, y + lh};
        DrawTextW(mem, ROWS[i].kind == K_LOOK ? fc::lookName() : ROWS[i].name, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        wchar_t v[48];
        float x = row_value(i);
        RowKind kind = ROWS[i].kind;
        if (kind == K_PAUSE) wcscpy(v, fc::pauseText(x != 0));
        else if (kind == K_LOOK) fc::lookText(v, 48);
        else if (kind == K_DOF || kind == K_AF || kind == K_KL || kind == K_MB || kind == K_FREE) wcscpy(v, x ? L"On" : L"Off");
        else swprintf(v, 48, ROWS[i].fmt, kind == K_SPEED ? x / 100 : x);
        if (i == R_FD && af_on()) wcscat(v, L"  (auto)");
        if (sel) { wchar_t w[64]; swprintf(w, 64, L"\u25C2 %s \u25B8", v); wcscpy(v, w); }
        SetTextColor(mem, off || !row_edited(i) ? fc::col::dim : fc::col::text);
        DrawTextW(mem, v, -1, &t, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
    // Status block and help lines: the shared ones (fc_panel.h)
    fc::PanelLine st[fc::STATUS_COMMON];
    fc::ViewInfo vi;
    vi.x = C.x / 100; vi.y = C.y / 100; vi.z = C.z / 100;   // cm -> m
    vi.heading = C.yaw; vi.pitch = C.pitch;
    int ns = fc::commonStatus(st, vi);
    y += lh / 4;
    SelectObject(mem, P.bold);
    SetTextColor(mem, fc::col::heading);
    t = {pad, y, rc.right - pad, y + lh};
    DrawTextW(mem, L"Status", -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    SelectObject(mem, P.font);
    y += lh;
    for (int i = 0; i < ns; i++) {
        SetTextColor(mem, st[i].color);
        t = {pad * 2, y, rc.right - pad, y + lh};
        DrawTextW(mem, st[i].name, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        DrawTextW(mem, st[i].value, -1, &t, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
    y += lh / 3;
    SetTextColor(mem, RGB(150, 150, 160));
    wchar_t help[fc::HELP_LINES][96];
    fc::helpText(help);
    for (const wchar_t (&s)[96] : help) {
        t = {pad, y, rc.right - pad, y + lh};
        DrawTextW(mem, s, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
}

static int panel_height() {
    int lh = P.fontH + P.fontH / 3, cats = 0, rows = 0;
    const wchar_t* cat = nullptr;
    for (int i = 0; i < NROWS; i++) {
        if (!row_shown(i)) continue;
        rows++;
        if (!cat || wcscmp(cat, ROWS[i].cat) != 0) { cat = ROWS[i].cat; cats++; }
    }
    return P.fontH + lh * (1 + (C.keepPP ? 0 : 1) + rows + cats + 1 + fc::STATUS_COMMON + fc::HELP_LINES) + (cats + 1) * lh / 4 + lh / 3;
}

// Shows / hides / moves the panel to the game window's top-left; called on the game thread (fc_overlay.h: drawn into
// the game's frame, or a window whose messages the game's own message pump dispatches).
static void panel_update() {
    bool want = C.on && P.visible && g_hwnd;
    if (want) {
        RECT cr;
        GetClientRect(g_hwnd, &cr);
        int fh = cr.bottom / 48;
        if (fh < 13) fh = 13;
        if (fh > 32) fh = 32;
        int oldFh = P.fontH;   // the longest panel (every row shown) is taller than the window at that size: made to fit
        for (P.fontH = fh; fh > 8 && panel_height() + 2 * fh > cr.bottom; P.fontH = fh) fh--;
        P.fontH = oldFh;
        if (!P.font || fh != P.fontH) {
            if (P.font) DeleteObject(P.font);
            if (P.bold) DeleteObject(P.bold);
            P.fontH = fh;
            P.font = CreateFontW(-fh, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            P.bold = CreateFontW(-fh, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            fc::surfaceRedraw();
        }
    }
    int m = P.fontH;
    fc::surfaceUpdate(g_hwnd, want, m, m, P.fontH * 19, want ? panel_height() : 0, panel_paint);
}

static void panel_redraw() { fc::surfaceRedraw(); }

static void stop_looking() {
    if (!C.looking) return;
    C.looking = false;
    if (C.ownRawInput) {
        RAWINPUTDEVICE rid = {1, 2, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&rid, 1, sizeof rid);
        C.ownRawInput = false;
    }
}

static void start_looking() {
    if (C.looking) return;
    // Mouse deltas come from raw input (WM_INPUT). Use the game's registration if it has one, else add ours.
    RAWINPUTDEVICE regs[16];
    UINT count = 16;
    bool have = false;
    int got = (int)GetRegisteredRawInputDevices(regs, &count, sizeof(RAWINPUTDEVICE));
    for (int i = 0; i < got; i++)
        if (regs[i].usUsagePage == 1 && regs[i].usUsage == 2) have = true;
    if (!have) {
        RAWINPUTDEVICE rid = {1, 2, 0, g_hwnd};
        C.ownRawInput = RegisterRawInputDevices(&rid, 1, sizeof rid) != 0;
    }
    GetCursorPos(&C.anchor);
    C.dx = C.dy = 0;
    C.looking = true;
}

// ---- hiding the UMG widgets (menus, race HUD; build 14) ----
// Every UMG widget on screen lives under one Slate widget, the viewport's SGameLayerManager: AddToViewport goes
// into its overlay (UGameViewportClient.ViewportOverlayWidget), AddToPlayerScreen into its per-player canvas. It
// is the child of the SViewport that draws the 3D scene, so hiding it hides all widgets and leaves the scene.
// Read from both exes:
//   UGameViewportClient::RemoveAllViewportWidgets (Redout 2 0x143452C50, Redout 1 0x142D6DDC0) pins
//   TWeakPtr<SOverlay> ViewportOverlayWidget at +0x108 (+0x110 its reference controller) and
//   TWeakPtr<IGameLayerManager> GameLayerManagerPtr at +0x118 / +0x120 (then calls ClearWidgets, slot +0x50).
//   UWidget::SetVisibility (Redout 2 0x142FB6A70, Redout 1 0x1428CE390) calls SWidget::SetVisibility through
//   Slate vtable slot +0x1D8 with a TAttribute<EVisibility> {value byte, bIsSet byte = 1, empty getter (8 + 4 bytes)}
//   passed by address; EVisibility constants (Redout 2 0x145898B3C): Visible 0x19, Collapsed 2, Hidden 4,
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
    ignore_camera_cuts(false);
    stop_looking();
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        widgets_show(vp);
        if (pc && pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world && rd(pc, OFF_PC_CAMERAMANAGER) == C.pcm) {
            *(u64*)((u8*)C.pcm + OFF_PCM_CAMERASTYLE) = C.restoreStyle;
            *(float*)((u8*)C.pcm + OFF_PCM_LOCKEDFOV) = C.gameLockedFov;
            // Never give back the controller itself: viewing the controller is the first-person view stuck
            // inside the ship (seen 2026-12-21). Use the controller's pawn (the ship) instead.
            void* target = C.restoreTarget;
            if (!looks_alive(target) || target == pc) target = rd(pc, OFF_CONTROLLER_PAWN);
            if (!looks_alive(target)) target = pc;
            set_view_target(pc, target);
            if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] |= HUD_SHOW_BIT;
            if (C.wePaused && g_setPaused) g_setPaused(pc, false);
            fx_blur_destroy(true);
            logf("free camera off (%s): view target %p, camera style restored%s%s", why, target,
                 C.hiddenHud ? ", HUD shown" : "", C.wePaused ? ", unpaused" : "");
        } else {
            logf("free camera off (%s): controller / level changed, nothing to restore", why);
            fx_blur_destroy(false);  // went with the old level
        }
        FX.avail = false;
        FX.comp = nullptr;
        FX.mid = nullptr;
        FX.klWrote = false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx switching the free camera off", GetExceptionCode());
    }
    panel_update();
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
    if (g_dccOrigPc) { logf("F5: the debug camera (Ctrl+F5) is on; switch it off first"); return; }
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
        pp_snapshot((u8*)cache + OFF_POV_PP, pc);
        scene_update();
        P.roll = 0;
        C.fr = false;
        if (!afterLevelChange) P.visible = fc::K.panelOnStart != 0;
        if (C.pitch > 180) C.pitch -= 360;
        char look[32];
        snprintf(look, sizeof look, "%s", fc::K.mouseLook);
        C.lookAlways = _stricmp(look, "hold") != 0;
        C.lookPaused = false;
        C.retakes = 0;
        g_blocked = 0;
        hook_svt(pcm);
        C.wePaused = false;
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
        fx_update_safe(pc);
        write_view(pcm);
        C.on = true;
        ignore_camera_cuts(true);
        status_update(pc);
        panel_update();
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

// After a level change (e.g. the race start), wait until the new controller has a camera manager and has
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

// Diagnostics (build 5), every frame whether the camera is on or not: Redout 2's AT4CameraManager (vtable
// exe+0x47FE1B0 in the current exe) keeps the ship's `CameraRoot` component at +0x2A88; a restart with it null
// crashed (Crash 3). Log when it goes null or the view target becomes the controller itself (the first-person
// view), with what the camera was doing, so the cause can be pinned down next time.
static void cm_watch() {
    static void *lastPcm, *lastRoot, *lastTarget;
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        void* pcm = pc ? rd(pc, OFF_PC_CAMERAMANAGER) : nullptr;
        if (!pcm || !is_r2_class(pcm, AT4_PCM_VTABLE)) { lastPcm = nullptr; return; }
        void* root = rd(pcm, OFF_AT4_CAMERAROOT);
        void* target = rd(pcm, OFF_PCM_VIEWTARGET);
        void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
        if (pcm != lastPcm) {
            logf("watch: race camera manager %p, CameraRoot %p, view target %p (vtable exe+0x%llx), pawn %p", pcm,
                 root, target, vt_of(target), pawn);
        } else {
            if (root != lastRoot)
                logf("watch: CameraRoot %p -> %p (free camera %s; view target %p, pawn %p)", lastRoot, root,
                     C.on ? "on" : "off", target, pawn);
            if (target != lastTarget && target == pc && !C.on)
                logf("watch: the game is viewing the controller itself with the free camera off "
                     "(first-person view; pawn %p, CameraRoot %p)", pawn, root);
        }
        lastPcm = pcm; lastRoot = root; lastTarget = target;
    } __except (EXCEPTION_EXECUTE_HANDLER) { lastPcm = nullptr; }
}

static void open_pressed(const char* what) {
    if (C.on) freecam_off(what);
    else if (C.rearm) { C.rearm = false; logf("%s: switching on again after the level change cancelled", what); }
    else freecam_on();
}
static void panel_toggle() { P.visible = !P.visible; panel_update(); }
// Panel keys: arrows and R; `steps` = fc::panelSteps(). R with the panel hidden resets roll and zoom.
static void panel_key(WPARAM wp, float steps, bool repeat = false) {
    if (repeat && ROWS[P.sel].kind == K_PAUSE && (wp == VK_LEFT || wp == VK_RIGHT)) return;   // held: one change only
    if (!P.visible) {
        if (wp == 'R') { P.roll = 0; C.fov = C.startFov; }
        return;
    }
    if (wp == VK_UP) P.sel = fc::stepRow(P.sel, NROWS, -1, row_usable);
    else if (wp == VK_DOWN) P.sel = fc::stepRow(P.sel, NROWS, 1, row_usable);
    else if (!row_usable(P.sel)) return;   // went away this frame: the press wasn't meant for another row
    else if (wp == VK_LEFT) row_change(-1, steps);
    else if (wp == VK_RIGHT) row_change(1, steps);
    else if (wp == 'R') row_reset(P.sel);
    else return;
    panel_redraw();
}
static void speed_notches(float notches) {
    C.speed = fc::wheelSpeed(C.speed, notches, fc::K.wheelStep);
    if (C.speed < 1) C.speed = 1;
    if (C.speed > 100000000) C.speed = 100000000;
    logf("free camera speed %.0f", C.speed);
    panel_redraw();
}
// Controller buttons (key presses come from the window's messages); returns the frame's controls.
static fc::Controls read_controls() {
    fc::Controls in = fc::controls(C.on, GetForegroundWindow() == g_hwnd, P.visible, fc::KeysFromMessages);
    if (in.open) open_pressed("controller");
    else if (in.exit) freecam_off("controller");
    if (!C.on) return in;
    if (in.panel) panel_toggle();
    if (in.pause) toggle_pause();
    if (in.panelKey) panel_key(in.panelKey, in.steps, in.panelRepeat);
    if (in.reset) panel_key('R', 1);
    if (in.notches) speed_notches((float)in.notches);
    return in;
}

// Once per frame on the game thread, before the world tick.
static void freecam_frame() {
    cm_watch();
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

        if (!fc::K.freeRotation) {   // back to level mode: upright if it was upside down (fc::uprightRoll)
            if (C.fr) P.roll = (float)fc::uprightRoll(P.roll);
            C.fr = false;
        }
        if (GetForegroundWindow() == g_hwnd) {
            const float rad = 3.14159265f / 180.0f;
            float lookR = in.lookRight * dt, lookU = in.lookUp * dt, roll = in.roll * dt;   // degrees: right, up, clockwise
            C.fov += in.zoom * dt;
            bool wantLook = C.lookAlways ? !C.lookPaused : key(VK_RBUTTON);
            if (wantLook && !C.looking) start_looking();
            if (!wantLook && C.looking) stop_looking();
            if (C.looking) {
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
                P.roll += roll;
                if (P.roll > 180) P.roll -= 360;
                if (P.roll < -180) P.roll += 360;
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
        fx_update_safe(pc);
        scene_update();
        write_view(pcm);
        static float shownFov, shownRoll;
        if (C.fov != shownFov || P.roll != shownRoll) { shownFov = C.fov; shownRoll = P.roll; panel_redraw(); }
        static float shownDist;  // autofocus distance shown in the panel: redrawn on a 1% change
        if (af_on() && fabsf(AF.dist - shownDist) > shownDist * 0.01f) { shownDist = AF.dist; panel_redraw(); }
        status_update(pc);
        panel_update();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx in the free camera's frame update; switching it off", GetExceptionCode());
        C.on = false;
        ignore_camera_cuts(false);
        stop_looking();
    }
}

// Import hook: Unreal pumps window messages on the game thread at the start of every frame with
// PeekMessageW until it returns FALSE; that moment drives the free camera.
typedef BOOL(WINAPI* PeekMessageWFn)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageWFn g_realPeek;

static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm) {
    BOOL got = g_realPeek(m, h, lo, hi, rm);
    if (!got && GetCurrentThreadId() == g_gameThread) freecam_frame();  // also when off: cm_watch()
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

static bool is_cam_key(WPARAM vk) {
    if ((int)vk == fc::K.panel) return true;
    switch (vk) {
    case 'W': case 'A': case 'S': case 'D': case 'Q': case 'E': case 'Z': case 'X': case 'R':
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_SHIFT: case VK_CONTROL: case VK_SPACE:
        return true;
    }
    return false;
}

// While the free camera is on: hide its keys and mouse controls from the game. Returns true if swallowed.
static bool freecam_input(HWND h, UINT msg, WPARAM wp, LPARAM lp, LRESULT* res) {
    if (!C.on) return false;
    *res = 0;
    switch (msg) {
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP: {   // SYS: with Alt held (slow)
        bool press = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        if ((int)wp == fc::K.exit && (msg == WM_KEYDOWN || msg == WM_KEYUP)) {  // Esc leaves the camera; the game sees neither the press nor the release
            if (msg == WM_KEYDOWN && !(lp & (1 << 30))) freecam_off("Esc");
            return true;
        }
        if (press) {
            bool first = !(lp & (1 << 30));
            if ((int)wp == fc::K.panel && first && msg == WM_KEYDOWN) panel_toggle();
            if (first || wp != 'R') panel_key(wp, fc::panelSteps(), !first);   // auto-repeat for the arrows
        }
        return is_cam_key(wp) || wp == VK_MENU;   // Alt+F4 etc. still pass
    }
    case WM_CHAR:
        return wp < 128 && strchr("wasdqezxrWASDQEZXR \t", (int)wp) && wp;
    case WM_RBUTTONDOWN:
        if (C.lookAlways) C.lookPaused = !C.lookPaused;  // pause / resume mouse look (to use the cursor)
        return true;
    case WM_RBUTTONUP: return true;
    case WM_RBUTTONDBLCLK: return true;
    case WM_MOUSEMOVE: return C.looking;
    case WM_MOUSEWHEEL: {
        speed_notches((float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
        return true;
    }
    case WM_INPUT: {
        if (!C.looking) return false;
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            C.dx += ri.data.mouse.lLastX;
            C.dy += ri.data.mouse.lLastY;
            *res = DefWindowProcW(h, msg, wp, lp);
            return true;
        }
        return false;
    }
    }
    return false;
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == TIMER_ID) { sweep_players(); watch_race_start(); return 0; }
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && is_action_key(wp)) {
        if (msg == WM_KEYDOWN && !(lp & (1 << 30))) {
            // Ctrl+F5 debug camera removed (build 13): it crashed Redout 1 right after switching on (2026-12-22)
            // and the F5 free camera does the job. Ctrl+F5 now acts as F5 (toggle_camera() stays, unused).
            if ((int)wp == fc::K.open) open_pressed("F5");
            else if ((int)wp == fc::K.pause) toggle_pause();
            else { char k[32]; fc::keyName((int)wp, k, sizeof k); run_bound(k); }
        }
        return 0;  // the game does not see the camera's keys (Open, Pause, command keys)
    }
    // Print Screen: Windows normally sends only the key-up (the key-down goes to the system), so act on that.
    if (wp == VK_SNAPSHOT && (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)) {
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP) run_bound("PrintScreen");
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
    if (find_freecam_code()) hook_peek();
    for (;;) {
        HWND h = nullptr;
        EnumWindows(find_window, (LPARAM)&h);
        if (h && h != g_hwnd) {
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)wndproc);
            if (prev) {
                g_orig = prev;
                g_hwnd = h;
                g_gameThread = GetWindowThreadProcessId(h, nullptr);
                fc::pad::unreal::start(h, 17);   // OnControllerAnalog's place (both games)
                SetTimer(h, TIMER_ID, USER_TIMER_MINIMUM, nullptr);  // sweep on the game thread
                logf("hooked game window %p; keys from %ls\\settings.ini / %s.ini", h, fc::g_settingsDir, game_id());
            }
        }
        Sleep(1000);
    }
}

// ---- stand-in xinput1_3.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog(game_id());
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 44 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
