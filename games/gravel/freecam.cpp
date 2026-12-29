// F5 free camera for Gravel (Unreal Engine 4.17): stand-in xinput1_3.dll.
// Ported from games/redout (UE 4.26), without its photo-mode settings panel.
//
// Loaded as xinput1_3.dll next to the game's exe (install.ps1 puts it there; the game imports that Windows DLL,
// and Windows looks in the exe's folder first). Every export jumps to the original (stubs from
// proxies/xinput1_3/, fc_proxy.h), so controllers work as normal.
//
// How the camera works (same method as Redout):
//   1. the camera manager's view target is set to the game's own controller (SetViewTargetWithBlend,
//      controller vtable slot 0xB48);
//   2. the camera manager's CameraStyle (+0x3A0) is set to the engine's NAME_Fixed, so UpdateViewTarget keeps the
//      previous view unchanged every frame;
//   3. once per frame (after the main loop's message pump, through an import hook on PeekMessageW; not in the
//      engine's other pumps, which run e.g. inside garbage collection) the DLL writes
//      its own position / rotation / FOV into ViewTarget.POV and CameraCache.POV; it writes the cache again right
//      after the camera manager's UpdateCamera (vtable slot 0x630, hooked), in case the game's camera code ignores
//      the Fixed style.
// All addresses were read from gravel-Win64-Shipping.exe (2022-07-27, 72,370,688 bytes); the DLL checks the bytes of
// every fixed address at start-up and turns the camera off if they don't match.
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


// ---- engine layout (UE 4.17, read from the exe) ----
const int OFF_ENGINE_GAMEVIEWPORT = 0x618;        // UEngine.GameViewport
const int OFF_VIEWPORT_WORLD = 0x80;              // UGameViewportClient.World
const int OFF_VIEWPORT_GAMEINSTANCE = 0x88;       // UGameViewportClient.GameInstance
const int OFF_GAMEINSTANCE_LOCALPLAYERS = 0x38;   // UGameInstance.LocalPlayers (TArray)
const int OFF_PLAYER_PLAYERCONTROLLER = 0x30;     // UPlayer.PlayerController
const int OFF_LOCALPLAYER_VIEWPORTCLIENT = 0x58;  // ULocalPlayer.ViewportClient (sanity check == GameViewport)
const int OFF_CONTROLLER_PAWN = 0x398;            // AController.Pawn
const int OFF_PC_MYHUD = 0x420;                   // APlayerController.MyHUD
const int OFF_PC_CAMERAMANAGER = 0x428;           // APlayerController.PlayerCameraManager
const int OFF_PCM_CAMERASTYLE = 0x3A0;            // APlayerCameraManager.CameraStyle (FName; UpdateViewTarget's compare)
const int OFF_PCM_LOCKEDFOV = 0x3AC;              // .LockedFOV (GetFOVAngle exe+0x17730F0, UnlockFOV exe+0x1785900)
const int OFF_PCM_CAMERACACHE = 0x400;            // .CameraCache (FCameraCacheEntry: TimeStamp, POV +0x10)
const int OFF_PCM_VIEWTARGET = 0xEC0;             // .ViewTarget (FTViewTarget: Target +0, POV +0x10)
const int OFF_PCM_PENDINGVIEWTARGET = 0x1430;     // .PendingViewTarget (set while a blend runs)
const int OFF_POV = 0x10;
const int OFF_POV_PPWEIGHT = 0x34;                // FMinimalViewInfo.PostProcessBlendWeight
const int OFF_HUD_FLAGS = 0x398;                  // AHUD.bShowHUD = bit 0x02 of this byte (bit setter exe+0x141B4CBF0)
const u8 HUD_SHOW_BIT = 0x02;
const int SLOT_PC_SETVIEWTARGETWITHBLEND = 0xB48; // APlayerController vtable (exec thunk's call at exe+0x1E7E010)
const int SLOT_PCM_UPDATECAMERA = 0x630;          // APlayerCameraManager vtable (body exe+0x17859F0)
const int SLOT_PCM_SETVIEWTARGET = 0x6E0;         // APlayerCameraManager vtable (body exe+0x1782A90; InitializeFor calls it)
struct MinimalView { float x, y, z, pitch, yaw, roll, fov; };  // start of FMinimalViewInfo
const int OFF_POV_PP = 0x40;                      // FMinimalViewInfo.PostProcessSettings (reflection, next to the weight 0x34)
const int PP_BITS = 0x14;                         // bOverride_ bitfields: 5 uint32 before WhiteTemp (+0x14)
const int OFF_PP_BLENDABLES = 0x4E8;              // FPostProcessSettings.WeightedBlendables.Array {Weight, Object} x 16 bytes
const int OFF_WORLD_WORLDCOMPOSITION = 0x940;     // UWorld.WorldComposition (reflection)
const int OFF_WORLD_FLUSHTYPE = 0x948;            // UWorld.FlushLevelStreamingType (UWorld::FlushLevelStreaming's TGuardValue)
const int OFF_WC_STREAMINGTHRESHOLD = 0x70;       // UWorldComposition.TilesStreamingTimeThreshold (reflection)
// Camera fade (not reflected in 4.17; from SetManualCameraFade exe+0x17823E0 / StopCameraFade exe+0x17841A0, vtable
// slots 0x740 / 0x738): FadeColor +0x3BC, FadeAmount +0x3CC, bitfield dword +0x1AA8 with bEnableFading = 0x4.
// ULocalPlayer draws the fade colour over the view only while bEnableFading is set.
const int OFF_PCM_FADEAMOUNT = 0x3CC;
const int OFF_PCM_FADEFLAGS = 0x1AA8;
const u32 FADE_ENABLED = 0x4;
// Console variables: IConsoleManager::Singleton (loaded at exe+0xD90B4), FindConsoleVariable = its vtable +0x90
// (e.g. exe+0x189E95A), IConsoleVariable::Set +0x60, GetInt +0x68, GetFloat +0x70.
const int SLOT_CM_FINDVARIABLE = 0x90, SLOT_CV_GETFLOAT = 0x70;
// FWindowsPlatformMisc::PumpMessages(bFromMainLoop) exe+0x52E3A0: from the main loop it calls PeekMessageW(PM_REMOVE)
// until empty; otherwise (e.g. FlushRenderingCommands while garbage collecting or loading) it sets
// GPumpingMessagesOutsideOfMainLoop and peeks only sent messages (PM_NOREMOVE | PM_QS_SENDMESSAGE). The free camera
// runs only in the main-loop case (build 2 also ran inside garbage collection: fatal "Illegal call to
// StaticFindObjectFast() while ... garbage collecting", 2026-12-22).
const u32 RVA_PUMPMESSAGES = 0x52E3A0, PUMPMESSAGES_SIZE = 0xA0;

// Fixed addresses (RVAs) and the bytes expected there.
static const struct { const char* name; u32 rva; const char* bytes; } CHECKS[] = {
    {"ExecuteConsoleCommand", 0x15F6A00, "40 53 48 83 EC 30 49 8B C0 48 8B DA 4D 85 C0 75"},
    {"IsGamePaused", 0x1584990, "48 83 EC 28 48 8B D1 41 B8 01 00 00 00 48 8B 0D"},  // +0xD: mov rcx,[GEngine]
    {"SetGamePaused", 0x158F1D0, "40 53 48 83 EC 60 0F B6 DA 41 B8 01 00 00 00 48"},
    {"SetViewTargetWithBlend call", 0x1E7E010, "41 FF 90 48 0B 00 00 48 83 C4 40 5F 5E 5B C3 CC"},
    {"APlayerCameraManager::UpdateCamera", 0x17859F0, "40 53 48 83 EC 60 48 8B D9 0F 29 74 24 50 48 8B"},
    {"APlayerCameraManager::SetViewTarget", 0x1782A90, "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 4C"},
    // World Composition streaming. UWorld::Tick calls the update only while
    // not paused (exe+0x1630DF8: test r15b (paused); ProcessLevelStreamingVolumes; WorldComposition->UpdateStreamingState).
    {"UWorldComposition::UpdateStreamingState", 0x18F7D40, "40 55 57 41 55 48 8D AC 24 E0 F8 FF FF 48 81 EC"},
    {"UWorld::UpdateLevelStreaming", 0x18F7350, "48 8B C4 41 56 48 81 EC 00 01 00 00 80 B9 74 08"},
    {"UWorld::FlushLevelStreaming", 0x18E8700, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48"},
    {"FWindowsPlatformMisc::PumpMessages", 0x52E3A0, "48 83 EC 68 45 33 C9 45 33 C0 33 D2 84 C9 48 8D"},
    {"PumpMessages' sent-messages-only peek", 0x52E3C8, "C7 44 24 20 00 00 40 00"},
    {"SetManualCameraFade (fade flags +0x1AA8)", 0x17823E0, "40 53 48 83 EC 20 83 89 A8 1A 00 00 04 48 8B D9"},
    {"StopCameraFade (fade flags +0x1AA8)", 0x17841A0, "8B 91 A8 1A 00 00 F6 C2 04 74 1F 8B 81 F8 19 00"},
    {"console manager singleton load", 0xD90B0, "48 83 EC 38 48 8B 0D FD 35 F7 03 48 85 C9 75 0C"},
    {"FindConsoleVariable call (slot 0x90)", 0x189E957, "48 8B 01 48 8D 15 E7 65 E5 01 FF 90 90 00 00 00"},
    {"FSystemResolution::RequestResolutionChange", 0x18AD4F0, "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 4C 89 74 24 20 55 48 8B EC"},
};
// FSystemResolution::RequestResolutionChange(int resX, int resY, EWindowMode mode) exe+0x18AD4F0: writes r.SetRes
// "<x>x<y>" + "f" (0 Fullscreen) / "wf" (1 WindowedFullscreen = borderless) / "w" (2 Windowed). 7 callers
// (the game's video options via UGameUserSettings, Alt+Enter, ...). With ForceBorderless=1 the DLL turns 0 into 1.
// Its first 15 bytes are three position-independent movs to the stack (copied into the trampoline).
const u32 RVA_REQUEST_RESOLUTION = 0x18AD4F0, REQUEST_RESOLUTION_PROLOGUE = 15;
const u32 RVA_CONSOLEMANAGER_LOAD = 0xD90B4;  // mov rcx,[rip+disp32] (IConsoleManager::Singleton)
const u32 RVA_EXEC = 0x15F6A00, RVA_ISPAUSED = 0x1584990, RVA_SETPAUSED = 0x158F1D0;
const u32 RVA_WC_UPDATE = 0x18F7D40, RVA_UPDATE_LEVEL_STREAMING = 0x18F7350, RVA_FLUSH_LEVEL_STREAMING = 0x18E8700;
typedef void (*WcUpdateFn)(void* worldComposition);       // uses each local player's GetPlayerViewPoint (= camera cache)
typedef void (*UpdateLevelStreamingFn)(void* world);
typedef void (*FlushLevelStreamingFn)(void* world, int flushType);  // 1 = Full: also flushes async loading
static WcUpdateFn g_wcUpdate;
static UpdateLevelStreamingFn g_updateStreaming;
static FlushLevelStreamingFn g_flushStreaming;
// UpdateViewTarget (exe+0x1417866D9): mov rax,[rbx+0x3A0] (CameraStyle); cmp rax,[rip+NAME_Fixed]; jne; lea rdx,[rbp+0xF0]...
static const char FIXED_PATTERN[] =
    "48 8B 83 A0 03 00 00 48 3B 05 ?? ?? ?? ?? 75 ?? 48 8D 95 F0 00 00 00 48 8D 4F 10 E8";

struct FString { const wchar_t* data; int num; int max; };
typedef void (*ExecuteConsoleCommandFn)(void* worldContext, const FString* cmd, void* pc);
typedef bool (*IsGamePausedFn)(void* worldContext);
typedef bool (*SetGamePausedFn)(void* worldContext, bool paused);
typedef void (*SetViewTargetFn)(void* pc, void* target, float blendTime, int blendFunc, float blendExp, bool lockOutgoing);

static u8* g_imageLo;
static u8* g_imageHi;
static ExecuteConsoleCommandFn g_exec;
static IsGamePausedFn g_isPaused;
static SetGamePausedFn g_setPaused;
static void** g_gengine;
static void** g_consoleManager;
static u64* g_nameFixed;  // static FName, filled the first time the engine reaches that code
static bool g_ok;         // all checks passed
static DWORD g_gameThread;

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

static bool find_code() {
    u8* base = (u8*)GetModuleHandleW(nullptr);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    g_imageLo = base;
    g_imageHi = base + nt->OptionalHeader.SizeOfImage;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    logf("game: %ls (image size 0x%lx)", exe, nt->OptionalHeader.SizeOfImage);
    bool ok = true;
    for (auto& c : CHECKS) {
        int want[64];
        int n = parse_bytes(c.bytes, want);
        u8* p = base + c.rva;
        int k = 0;
        while (k < n && p + k < g_imageHi && p[k] == want[k]) k++;
        if (k != n) { logf("check failed: %s at exe+0x%x (byte %d differs): different game version?", c.name, c.rva, k); ok = false; }
    }
    if (!ok) return false;
    g_exec = (ExecuteConsoleCommandFn)(base + RVA_EXEC);
    g_isPaused = (IsGamePausedFn)(base + RVA_ISPAUSED);
    g_setPaused = (SetGamePausedFn)(base + RVA_SETPAUSED);
    g_wcUpdate = (WcUpdateFn)(base + RVA_WC_UPDATE);
    g_updateStreaming = (UpdateLevelStreamingFn)(base + RVA_UPDATE_LEVEL_STREAMING);
    g_flushStreaming = (FlushLevelStreamingFn)(base + RVA_FLUSH_LEVEL_STREAMING);
    u8* mov = base + RVA_ISPAUSED + 0xD;  // mov rcx,[rip+disp32]
    g_gengine = (void**)(mov + 7 + *(int*)(mov + 3));
    u8* cm = base + RVA_CONSOLEMANAGER_LOAD;
    g_consoleManager = (void**)(cm + 7 + *(int*)(cm + 3));
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (memcmp(s->Name, ".text", 5) != 0) continue;
        u8* hit = find_pattern(base + s->VirtualAddress, s->Misc.VirtualSize, FIXED_PATTERN);
        if (!hit || hit == (u8*)1) { logf("NAME_Fixed pattern %s", hit ? "not unique" : "not found"); return false; }
        g_nameFixed = (u64*)(hit + 14 + *(int*)(hit + 10));
    }
    logf("code checks passed; GEngine global exe+0x%llx, NAME_Fixed static exe+0x%llx",
         (u64)((u8*)g_gengine - base), (u64)((u8*)g_nameFixed - base));
    return g_nameFixed != nullptr;
}

static void* rd(void* obj, int off) { return *(void**)((u8*)obj + off); }
static bool in_image(void* p) { return (u8*)p >= g_imageLo && (u8*)p < g_imageHi; }

// What the DLL was doing (for the log when something goes wrong).
static const char* g_stage = "";

// __except filter: faults in the DLL's own reads are handled; an Unreal fatal error (RaiseException(1) from
// UE_LOG Fatal / check) is passed on, so the game reports it as it would without the DLL (build 2 swallowed one,
// and the game then showed it only when quitting).
static int ex_filter(unsigned code) {
    if (code == 1) {
        logf("Unreal fatal error (exception code 1) while the free camera was %s: passed on to the game", g_stage);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// Current value of a console variable (false if it doesn't exist in this build, e.g. r.ForceLOD in shipping).
typedef void* (*FindConsoleVariableFn)(void* cm, const wchar_t* name);
typedef float (*CvarGetFloatFn)(void* var);
static bool cvar_get(const wchar_t* name, float* out) {
    __try {
        void* cm = g_consoleManager ? *g_consoleManager : nullptr;
        if (!cm) return false;
        void* var = ((FindConsoleVariableFn)(*(void***)cm)[SLOT_CM_FINDVARIABLE / 8])(cm, name);
        if (!var) return false;
        *out = ((CvarGetFloatFn)(*(void***)var)[SLOT_CV_GETFLOAT / 8])(var);
        return true;
    } __except (ex_filter(GetExceptionCode())) {
        return false;
    }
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

static void run(void* vp, void* pc, const wchar_t* cmd) {
    FString s = {cmd, (int)wcslen(cmd) + 1, (int)wcslen(cmd) + 1};
    g_exec(vp, &s, pc);
}

static void run_cmd(const wchar_t* cmd) {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (!pc) return;
        logf("console: %ls", cmd);
        run(vp, pc, cmd);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx running %ls", GetExceptionCode(), cmd);
    }
}

// Pause key / panel row: the engine's Pause command on the local controller.
static void toggle_pause() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        logf("pause: Pause command via controller %p", pc);
        run(vp, pc, L"Pause");
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx while pausing", GetExceptionCode());
    }
}

// ---- settings: %APPDATA%\viewpoint-freecam\Gravel.ini (this game's) + the shared settings.ini ----
// Keys Open / Exit / Panel / Pause / Hud and the camera-on behaviour (pause, HUD, menus, previous look, panel) are
// shared (fc::K, common/viewpoint-freecam/fc_settings.h). Read when the game starts and each time the camera goes on.
static struct {
    float speed = 5000;
    int streamTiles = 1, hideFades = 1, borderless = 1;
    char f7[256] = "r.ViewDistanceScale 10", f8[256] = "r.ViewDistanceScale 1", f9[256] = "r.StaticMeshLODDistanceScale 0.1",
         f10[256] = "r.StaticMeshLODDistanceScale 1", f11[256] = "", prt[256] = "HighResShot 1";
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (5000 = 50 m/s). The mouse wheel changes it."},
    {"Camera", "StreamTiles", fc::ST_INT, &RS.streamTiles, 0, "1 = while paused, load the track tiles (World Composition) around the free camera, so far-away parts\nget their full-detail version; camera off reloads the tiles around the car before unpausing."},
    {"Camera", "HideFades", fc::ST_INT, &RS.hideFades, 0, "1 = the game's camera fades (e.g. to black between pre-race shots) aren't drawn while the camera is on."},
    {"Display", "ForceBorderless", fc::ST_INT, &RS.borderless, 0, "1 = whenever the game switches to fullscreen (video options, loading, Alt+Enter), it gets borderless\nfullscreen instead (the settings panel needs it only with PanelInFrame=0). Read when the game asks."},
    {"Commands", "F7", fc::ST_STR, RS.f7, sizeof RS.f7, "Console commands run by a key (F7-F11, PrintScreen), sent to the local player's controller. Several\ncommands on one key: separate with |. Read on every key press.\nr.ViewDistanceScale: how far away objects with their own cull distance are still drawn (1 = normal).\nr.StaticMeshLODDistanceScale: lower = models keep their detailed versions further away (1 = normal)."},
    {"Commands", "F8", fc::ST_STR, RS.f8, sizeof RS.f8, nullptr},
    {"Commands", "F9", fc::ST_STR, RS.f9, sizeof RS.f9, nullptr},
    {"Commands", "F10", fc::ST_STR, RS.f10, sizeof RS.f10, nullptr},
    {"Commands", "F11", fc::ST_STR, RS.f11, sizeof RS.f11, nullptr},
    {"Commands", "PrintScreen", fc::ST_STR, RS.prt, sizeof RS.prt, "Screenshot without menus, saved under %LOCALAPPDATA%\\gravel\\Saved\\Screenshots\\ (HighResShot 2 = twice\nthe resolution). Works with the camera off too."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static const char* game_id() { return "Gravel"; }
static bool borderless_now() {   // read when the game asks to change the display mode
    for (fc::Setting& s : kSettings) if (s.ptr == &RS.borderless) fc::readSettingNow(s);
    return RS.borderless != 0;
}
static void load_settings() { fc::loadSettings(game_id(), "Gravel", kSettings, kSettingCount); }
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
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx running %s commands", GetExceptionCode(), key);
    }
}

// ---- free camera state ----
static HWND g_hwnd;
static WNDPROC g_orig;

static struct {
    bool on;
    void* pc;
    void* pcm;
    void* world;
    void* restoreTarget;  // what the game wants as view target (given back at switch-off)
    u64 restoreStyle;
    float x, y, z, pitch, yaw, roll, fov, startFov;
    bool fr;              // FreeRotation: the view's directions are F (pitch / yaw / roll written from it each frame)
    fc::Frame F;
    float frP, frY, frR;  // the rotator last taken from F (anything else changed it: F is built again from it)
    float gameLockedFov;
    float speed, mouse;
    LARGE_INTEGER last;
    bool looking;
    bool lookAlways, lookPaused;
    bool rearm;
    void* rearmPc;
    int rearmFrames;
    bool wePaused;
    void* hiddenHud;
    bool keepPP;
    POINT anchor;
    long dx, dy;
    int retakes;
    bool streamed;        // the DLL moved World Composition's tiles to the free camera (reload around the car at F5 off)
    bool fadeHeld;        // bEnableFading cleared by the DLL after the engine's camera update (put back before the next one)
    bool fadeLogged;
} C;

static void run_cmd(const wchar_t* cmd);

// ---- settings panel (Tab) ----
// Painted with GDI at the window's top-left, shown by the shared fc_overlay.h (in the game's frame, or a window in
// windowed / borderless mode). Rows: the camera itself, post-process overrides written into the view's
// FMinimalViewInfo.PostProcessSettings (+0x40) every frame, and detail settings (console variables, tile streaming).
// FPostProcessSettings in 4.17 (read from the exe's property data):
// override bits are uint32 bitfields at +0..+0x13; fields from +0x14; size 0x500.
enum RowKind { K_SPEED, K_LOOK, K_FOV, K_ROLL, K_FREE, K_PAUSE, K_DOF, K_PP, K_VEC };
enum CvarConv { CV_SAME, CV_RECIP, CV_NEG };  // console value = shown value, 1 / shown value, -shown value
struct Row {
    const wchar_t* cat;
    const wchar_t* name;
    RowKind kind;
    int off;                // field offset in FPostProcessSettings
    int bitByte; u8 bitMask;
    float lo;               // lowest value (maths limits only; no upper caps)
    float step; bool mul;   // per press (multiplied when `mul`); Shift = 5 steps
    float def;              // engine default, the starting point when a row is first changed
    const wchar_t* fmt;
    float show;             // shown value = value * show (cm -> m)
    const wchar_t* cvar;    // console variable the row changes (K_DOF: r.DepthOfFieldQuality for Off)
    CvarConv conv;          // how the shown value maps to the console value
    float hi;               // highest value, only where the engine has one (0 = none)
};
constexpr float NO_LO = -1e30f;
static constexpr Row ROWS[] = {
    {L"Camera", L"Speed", K_SPEED, 0, 0, 0, 0.01f, 1.25f, true, 5000, L"%.1f m/s", 0.01f},
    {L"Camera", fc::LOOK_ROW, K_LOOK, 0, 0, 0, 0, 0, false, 0, nullptr, 1},
    {L"Camera", L"Field of view", K_FOV, 0, 0, 0, 1, 1, false, 90, L"%.1f\u00b0", 1},
    {L"Camera", L"Roll", K_ROLL, 0, 0, 0, NO_LO, 1, false, 0, L"%.1f\u00b0", 1},
    {L"Camera", L"Free rotation", K_FREE, 0, 0, 0, 0, 1, false, 0, nullptr, 1},
    {L"Camera", fc::PAUSE_ROW, K_PAUSE, 0, 0, 0, 0, 1, false, 0, nullptr, 1},
    // Depth of field: the game's (its own method and values), Off (r.DepthOfFieldQuality 0), or the panel's own:
    // method CircleDOF (2) with focal distance + f-stop, as the engine's camera actors do in 4.17
    {L"Depth of field", L"Depth of field", K_DOF, 0x428, 0x10, 0x80, 0, 1, false, 0, nullptr, 1, L"r.DepthOfFieldQuality"},
    {L"Depth of field", L"Focal distance", K_PP, 0x438, 0x0F, 0x08, 1, 1.1f, true, 1000, L"%.1f m", 0.01f},
    {L"Depth of field", L"Aperture", K_PP, 0x430, 0x0F, 0x10, 0.01f, 1.2599f, true, 4, L"f/%.3g", 1},
    {L"Picture", L"Exposure", K_PP, 0x314, 0x09, 0x80, NO_LO, 0.1f, false, 0, L"%+.2f", 1},
    {L"Picture", L"Contrast", K_VEC, 0x30, 0x00, 0x08, 0, 0.05f, false, 1, L"%.2f", 1},
    {L"Picture", L"Saturation", K_VEC, 0x20, 0x00, 0x04, 0, 0.05f, false, 1, L"%.2f", 1},
    {L"Picture", L"Temperature", K_PP, 0x14, 0x00, 0x01, 1, 100, false, 6500, L"%.0f K", 1},
    {L"Picture", L"Tint", K_PP, 0x18, 0x00, 0x02, NO_LO, 0.05f, false, 0, L"%+.2f", 1},
    {L"Effects", L"Bloom", K_PP, 0x20C, 0x05, 0x40, 0, 0.05f, false, 0.675f, L"%.2f", 1},
    {L"Effects", L"Vignette", K_PP, 0x3C8, 0x0B, 0x01, 0, 0.05f, false, 0.4f, L"%.2f", 1},
    {L"Effects", L"Chromatic aberration", K_PP, 0x204, 0x05, 0x04, 0, 0.05f, false, 0, L"%.2f", 1},
    {L"Effects", L"Grain", K_PP, 0x3D0, 0x0B, 0x02, 0, 0.05f, false, 0, L"%.2f", 1},
};
const int NROWS = sizeof ROWS / sizeof ROWS[0];
const int R_SPEED = 0, R_LOOK = 1, R_FOV = 2, R_ROLL = 3, R_FREE = 4, R_PAUSE = 5, R_DOF = 6, R_FD = 7, R_AP = 8;
static bool g_paused;   // the game is paused (status_update)
static_assert(ROWS[R_SPEED].kind == K_SPEED && ROWS[R_FOV].kind == K_FOV && ROWS[R_ROLL].kind == K_ROLL &&
              ROWS[R_FREE].kind == K_FREE &&
              ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_DOF].kind == K_DOF &&
              ROWS[R_FD].off == 0x438 && ROWS[R_AP].off == 0x430, "row indices");

static struct {
    bool set[NROWS];      // changed here (post-process / console rows; cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    int sel;
    bool visible;         // Tab
    bool cvarSent[NROWS]; // console variable changed during this F5 session (set back at F5 off)
    float cvarOrig[NROWS];// its console value before this session's first change (what F5 off puts back)
    bool cvarMissingLogged[NROWS];
    bool streamIni;       // CamStreamTiles, read at switch-on
    bool fadeIni;         // CamHideFades, read at switch-on
    // previous camera's post-process at switch-on: weight, override bits, managed fields, blendable weights
    float snapW;
    u8 snapBits[PP_BITS];
    float snapF[NROWS][4];
    float snapBlend[16];
    int snapBlendN;
    HFONT font, bold;
    int fontH;
} P;

struct Blendable { float w; u32 pad; void* obj; };
struct BlendArray { Blendable* data; int num, max; };

static bool is_pp_row(int i) { RowKind k = ROWS[i].kind; return k == K_DOF || k == K_PP || k == K_VEC; }
static int pp_size(int i) { return ROWS[i].kind == K_VEC ? 16 : (ROWS[i].kind == K_DOF ? 1 : 4); }
static bool stream_on() { return P.streamIni; }
static bool fades_hidden() { return P.fadeIni; }

// ---- the game's look (build 5) ----
// Rows the panel hasn't changed show, and start from, what the game draws: the previous camera's own
// post-process when it's kept (F / CamKeepPostProcess, the default since build 5), else the level's post-process
// volumes blended for the free camera's position, else the engine default. Build 4 showed engine defaults
// ("0.0 (game)" chromatic aberration while the level's volume had 0.2, 2026-12-22).
// The volumes are blended the way UWorld::AddPostProcessingSettings does it (same rule in 4.17 and Redout's 4.26):
//   for each entry of UWorld.PostProcessVolumes (TArray<IInterface_PostProcessVolume*>, sorted by priority):
//     props = GetProperties() (interface vtable +0x18); skip if !bIsEnabled; w = clamp(BlendWeight, 0, 1);
//     if !bIsUnbound: EncompassesPoint(view location, 0, &dist) (+0x10); skip if dist < 0 or dist > BlendRadius;
//                     if BlendRadius >= 1: w *= 1 - dist / BlendRadius;
//     if w > 0: each overridden float = lerp(value, volume's, w); enums (DepthOfFieldMethod) are taken as they are.
// GetProperties of the two volume classes in this exe: APostProcessVolume exe+0x14CAA60 (interface at actor +0x3F0,
// flags dword +0x90C: bEnabled 0x1, bUnbound 0x2; Settings +0x400, Priority / BlendRadius / BlendWeight +0x900..),
// and a second volume actor exe+0x1776180 (interface +0x3C8, Settings +0x3D0). Props struct: Settings* +0,
// Priority +8, BlendRadius +0xC, BlendWeight +0x10, bIsEnabled +0x14, bIsUnbound +0x15.
// UWorld.PostProcessVolumes' offset wasn't found in the code (the 4.26 pattern doesn't match), so the DLL finds it
// in each world: the first TArray in UWorld whose entries are all interfaces with one of those GetProperties.
const u32 RVA_PPV_GETPROPS_A = 0x14CAA60, RVA_PPV_GETPROPS_B = 0x1776180;
struct PPVProps { u8* settings; float priority, blendRadius, blendWeight; u8 enabled, unbound, pad[2]; };  // 0x18
typedef PPVProps* (*PPVGetProps_t)(void* self, PPVProps* out);
typedef bool (*PPVEncompasses_t)(void* self, const float* point, float sphereRadius, float* outDist);
static struct {
    float val[NROWS][4];
    bool touched[NROWS];  // some volume at this spot overrides the field
    void* world;          // world the list offset was found in
    int off;              // UWorld.PostProcessVolumes (0 = none found)
    int volumes, used;
} SC;

static bool is_ppv(void* v) {
    if (!v) return false;
    __try {
        void** vt = *(void***)v;
        if (!in_image(vt)) return false;
        void* gp = vt[3];
        return gp == g_imageLo + RVA_PPV_GETPROPS_A || gp == g_imageLo + RVA_PPV_GETPROPS_B;
    } __except (EXCEPTION_EXECUTE_HANDLER) {  // a candidate that isn't a pointer to an object
        return false;
    }
}

static void scene_find_list() {
    static int logged;
    SC.world = C.world;
    SC.off = 0;
    for (int off = 0x100; off < 0x1000; off += 8) {
        void** data = *(void***)((u8*)C.world + off);
        int num = *(int*)((u8*)C.world + off + 8), max = *(int*)((u8*)C.world + off + 12);
        if (!data || num <= 0 || num > 1024 || max < num || max > 4096) continue;
        bool all = true;
        for (int k = 0; k < num && all; k++) all = is_ppv(data[k]);
        if (all) { SC.off = off; break; }
    }
    if (SC.off) { logf("game's look: UWorld.PostProcessVolumes found at +0x%x", SC.off); logged = 0; }
    else if (logged++ == 0) logf("game's look: no post-process volume list in this world yet (rows show the engine defaults; looked for again every 2 s)");
}

static void scene_update_raw() {
    static int frames;
    if (SC.world != C.world || (!SC.off && ++frames % 120 == 0)) scene_find_list();
    float val[NROWS][4];
    bool touched[NROWS] = {};
    for (int i = 0; i < NROWS; i++) { val[i][0] = val[i][1] = val[i][2] = ROWS[i].def; val[i][3] = 1; }
    int used = 0, num = 0;
    if (SC.off) {
        void** data = *(void***)((u8*)C.world + SC.off);
        num = *(int*)((u8*)C.world + SC.off + 8);
        if (num < 0 || num > 1024) num = 0;
        for (int k = 0; k < num && data; k++) {
            void* v = data[k];
            if (!is_ppv(v)) continue;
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
                if (r.kind == K_DOF) val[i][0] = pr.settings[r.off];  // enum: taken as it is
                else {
                    const float* f = (const float*)(pr.settings + r.off);
                    for (int c = 0; c < (r.kind == K_VEC ? 4 : 1); c++) val[i][c] += (f[c] - val[i][c]) * w;
                }
                touched[i] = true;
            }
        }
    }
    memcpy(SC.val, val, sizeof val);
    memcpy(SC.touched, touched, sizeof touched);
    if (num != SC.volumes || used != SC.used) logf("game's look: %d post-process volume(s) in the world, %d apply here", num, used);
    SC.volumes = num; SC.used = used;
}

static void panel_redraw();
static void scene_update() {
    static int fails;
    float before[NROWS];
    for (int i = 0; i < NROWS; i++) before[i] = SC.touched[i] ? SC.val[i][0] : -1e30f;
    __try { scene_update_raw(); }
    __except (ex_filter(GetExceptionCode())) {
        memset(SC.touched, 0, sizeof SC.touched);
        SC.off = 0;
        if (fails++ < 5) logf("exception 0x%08lx reading the level's post-process volumes", GetExceptionCode());
    }
    for (int i = 0; i < NROWS; i++)
        if ((SC.touched[i] ? SC.val[i][0] : -1e30f) != before[i]) { panel_redraw(); break; }
}

static bool snap_bit(int i) { return (P.snapBits[ROWS[i].bitByte] & ROWS[i].bitMask) != 0; }
static bool inherited(int i) { return C.keepPP && P.snapW > 0 && snap_bit(i); }

// The game's value for a post-process row (not changed here).
static float game_value(int i) {
    if (inherited(i)) return ROWS[i].kind == K_DOF ? (float)*(u8*)P.snapF[i] : P.snapF[i][0];
    if (SC.touched[i]) return SC.val[i][0];
    return ROWS[i].kind == K_DOF ? -1.0f : ROWS[i].def;  // K_DOF: -1 = method not set by the game
}
// Whether the game draws a depth of field: some part of the game's look sets the method or the focus.
// (Not the renderer's exact rule, which also depends on the method's own sizes; the engine default is none.)
static bool game_dof() {
    static const int dofRows[] = {R_DOF, R_FD, R_AP};
    for (int i : dofRows)
        if (inherited(i) || SC.touched[i]) return true;
    return false;
}

// Shown value <-> console value (both conversions are their own inverse).
static float cv_conv(const Row& r, float v) {
    if (r.conv == CV_RECIP) return v != 0 ? 1.0f / v : 0.0f;
    if (r.conv == CV_NEG) return -v;
    return v;
}
// Before a console row's first change in an F5 session: remember the value the game had, for F5 off.
static void cvar_remember(int i) {
    if (P.cvarSent[i]) return;
    float now;
    if (cvar_get(ROWS[i].cvar, &now)) P.cvarOrig[i] = now;
    else {
        P.cvarOrig[i] = cv_conv(ROWS[i], ROWS[i].def);
        if (!P.cvarMissingLogged[i]) {
            P.cvarMissingLogged[i] = true;
            logf("console variable %ls not found in this build (the setting will do nothing)", ROWS[i].cvar);
        }
    }
    P.cvarSent[i] = true;
}
static void cvar_put_back(int i) {
    if (!ROWS[i].cvar || !P.cvarSent[i]) return;
    wchar_t cmd[128];
    swprintf(cmd, 128, L"%s %g", ROWS[i].cvar, P.cvarOrig[i]);
    run_cmd(cmd);
    P.cvarSent[i] = false;
}
// Depth of field Off = r.DepthOfFieldQuality 0 ("0: Off" in its help text; covers whatever method the game's
// look uses). Put back at F5 off and whenever the row leaves Off.
static void dof_quality_apply() {
    if (P.set[R_DOF] && P.val[R_DOF] == 0) {
        if (!P.cvarSent[R_DOF]) {
            cvar_remember(R_DOF);
            wchar_t cmd[128];
            swprintf(cmd, 128, L"%s 0", ROWS[R_DOF].cvar);
            run_cmd(cmd);
        }
    } else {
        cvar_put_back(R_DOF);
    }
}

static float row_value(int i) {
    switch (ROWS[i].kind) {
    case K_SPEED: return C.speed;
    case K_FOV: return C.fov;
    case K_ROLL: return C.roll;
    case K_FREE: return fc::K.freeRotation ? 1.0f : 0.0f;
    case K_LOOK: return 0;   // its text comes from fc::lookText
    case K_PAUSE: return g_paused ? 1.0f : 0.0f;
    case K_DOF: return P.set[i] ? P.val[i] : (game_dof() ? 1.0f : 0.0f);
    default: return P.set[i] ? P.val[i] : game_value(i);
    }
}

// The value isn't the starting one (what R gives): drawn white, else grey.
static bool row_edited(int i) {
    switch (ROWS[i].kind) {
    case K_PAUSE: return true;   // a state, not a setting
    case K_LOOK: return fc::lookEdited();
    case K_FREE: return fc::freeEdited();
    case K_ROLL: return fc::rolled(C.roll);
    case K_FOV: return fc::differs(C.fov, C.startFov);
    case K_SPEED: return fc::differs(C.speed, RS.speed);
    case K_DOF: return P.set[i] && (P.val[i] != 0) != game_dof();
    default: return P.set[i] && fc::differs(P.val[i], game_value(i));
    }
}

static void row_set(int i, float v) {
    const Row& r = ROWS[i];
    if (r.lo != NO_LO && v < r.lo) v = r.lo;
    if (r.hi != 0 && v > r.hi) v = r.hi;
    if (r.kind == K_FOV && v > 179) v = 179;  // the view maths (tan of half the angle) breaks at 180
    if (r.kind == K_ROLL) { while (v > 180) v -= 360; while (v < -180) v += 360; }
    switch (r.kind) {
    case K_SPEED: C.speed = v; return;
    case K_FOV: C.fov = v; return;
    case K_ROLL: C.roll = v; return;
    case K_FREE: fc::K.freeRotation = v != 0; return;
    default: break;
    }
    P.val[i] = v;
    P.set[i] = true;
    // changing the focal distance or aperture: depth of field on (the game's, or the panel's own if the game has none)
    if ((i == R_FD || i == R_AP) && P.set[R_DOF] && P.val[R_DOF] == 0) P.set[R_DOF] = false;
    if ((i == R_FD || i == R_AP) && !P.set[R_DOF] && !game_dof()) { P.val[R_DOF] = 1; P.set[R_DOF] = true; }
    dof_quality_apply();
}

static void row_reset(int i);
static void row_change(int dir, float n) {
    int i = P.sel;
    const Row& r = ROWS[i];
    if (r.kind == K_PAUSE) { toggle_pause(); return; }
    if (r.kind == K_LOOK) { fc::lookChange(dir, n); return; }
    float v = row_value(i);
    if (r.kind == K_FREE) { row_set(i, v != 0 ? 0.0f : 1.0f); logf("free rotation %s", fc::K.freeRotation ? "on" : "off"); return; }
    if (r.kind == K_DOF) {
        // game's depth of field <-> Off; with none in the game's look: Off <-> the panel's own (CircleDOF)
        if (P.set[i]) row_reset(i);
        else row_set(i, game_dof() ? 0.0f : 1.0f);
        logf("depth of field: %s", !P.set[i] ? "the game's" : P.val[i] != 0 ? "the panel's own (CircleDOF)" : "off (r.DepthOfFieldQuality 0)");
        return;
    }
    if (r.mul) v *= powf(r.step, dir * n);
    else {
        v += dir * n * r.step;
        if (fabsf(v) < r.step * 0.01f) v = 0;   // rounding: no "-0.0"
    }
    row_set(i, v);
}

static void row_reset(int i) {
    const Row& r = ROWS[i];
    switch (r.kind) {
    case K_SPEED: C.speed = RS.speed; return;
    case K_FOV: C.fov = C.startFov; return;
    case K_ROLL: C.roll = 0; return;
    case K_FREE: fc::readSharedNow(&fc::K.freeRotation); return;
    case K_LOOK: fc::lookReset(); return;
    case K_PAUSE: return;   // R leaves the pause alone
    default: break;
    }
    P.set[i] = false;
    dof_quality_apply();
}

// The console variable the panel changed goes back to the game's own value at F5 off (it'd stay on for the race
// otherwise); it's sent again when the camera comes back after a level change.
static void cvars_restore() {
    for (int i = 0; i < NROWS; i++) cvar_put_back(i);
}
static void cvars_reapply() { dof_quality_apply(); }

static bool any_pp_set() {
    for (int i = 0; i < NROWS; i++) if (P.set[i] && is_pp_row(i)) return true;
    return false;
}

static void pp_snapshot(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    P.snapW = *(float*)(pov + OFF_POV_PPWEIGHT);
    memcpy(P.snapBits, pp, PP_BITS);
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, pp_size(i));
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    P.snapBlendN = 0;
    for (int i = 0; a->data && i < a->num && P.snapBlendN < 16; i++) P.snapBlend[P.snapBlendN++] = a->data[i].w;
    logf("previous camera's post-process: weight %.2f, override bits %02x %02x %02x %02x .. %02x, %d blendable(s)",
         P.snapW, pp[0], pp[1], pp[2], pp[3], pp[0x10], P.snapBlendN);
}

// The view's post-process: the previous camera's (F / CamKeepPostProcess) and / or the panel's rows.
static void pp_apply(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    float* w = (float*)(pov + OFF_POV_PPWEIGHT);
    bool ours = any_pp_set();
    for (int i = 0; i < NROWS; i++)  // managed fields back to the previous camera's values
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], pp_size(i));
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    bool sameBlend = a->data && a->num == P.snapBlendN;
    if (C.keepPP) {
        *w = P.snapW;
        memcpy(pp, P.snapBits, PP_BITS);
        if (sameBlend) for (int i = 0; i < a->num; i++) a->data[i].w = P.snapBlend[i];
        if (ours && *w <= 0) {  // the previous camera had no post-process of its own: only ours
            memset(pp, 0, PP_BITS);
            if (sameBlend) for (int i = 0; i < a->num; i++) a->data[i].w = 0;
        }
        if (ours) *w = 1;  // the panel's values in full (a kept weight below 1 would only blend them part way)
    } else {
        *w = ours ? 1.0f : 0.0f;
        memset(pp, 0, PP_BITS);
        if (a->data && a->num > 0 && a->num < 1024) for (int i = 0; i < a->num; i++) a->data[i].w = 0;
    }
    if (!ours) return;
    for (int i = 0; i < NROWS; i++) {
        const Row& r = ROWS[i];
        if (!P.set[i] || !is_pp_row(i)) continue;
        if (r.kind == K_DOF) {
            if (P.val[i] == 0) continue;  // off: r.DepthOfFieldQuality 0 (dof_quality_apply)
            pp[r.off] = 2;                // the panel's own: EDepthOfFieldMethod::DOFM_CircleDOF
            pp[r.bitByte] |= r.bitMask;
            static const int fdAp[] = {R_FD, R_AP};
            for (int j : fdAp) {  // with focal distance and aperture, set or the game's / default
                *(float*)(pp + ROWS[j].off) = row_value(j);
                pp[ROWS[j].bitByte] |= ROWS[j].bitMask;
            }
            continue;
        }
        float* f = (float*)(pp + r.off);
        if (r.kind == K_VEC) f[0] = f[1] = f[2] = f[3] = P.val[i];
        else *f = P.val[i];
        pp[r.bitByte] |= r.bitMask;
    }
}

// The Game row's paused / running, looked up once a frame with a controller known to be right; the numbers are
// repainted twice a second.
static void status_update(void* pc) {
    static DWORD last;
    if (P.visible) fc::panelDevice();
    bool p = g_isPaused(pc);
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
    fc::panelTitle(title, L"Gravel");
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
        if (i == P.sel) {
            RECT sr = {pad / 2, y, rc.right - pad / 2, y + lh};
            HBRUSH sb = CreateSolidBrush(RGB(60, 70, 100));
            FillRect(mem, &sr, sb);
            DeleteObject(sb);
        }
        RowKind kind = ROWS[i].kind;
        SetTextColor(mem, fc::col::text);
        t = {pad * 2, y, rc.right - pad, y + lh};
        DrawTextW(mem, kind == K_LOOK ? fc::lookName() : ROWS[i].name, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        wchar_t v[64];
        float x = row_value(i);
        if (kind == K_PAUSE) wcscpy(v, fc::pauseText(x != 0));
        else if (kind == K_LOOK) fc::lookText(v, 64);
        else if (kind == K_DOF || kind == K_FREE) wcscpy(v, x != 0 ? L"On" : L"Off");
        else swprintf(v, 64, ROWS[i].fmt, x * ROWS[i].show);
        if (i == P.sel) { wchar_t w2[80]; swprintf(w2, 80, L"\u25C2 %s \u25B8", v); wcscpy(v, w2); }
        SetTextColor(mem, row_edited(i) ? fc::col::text : fc::col::dim);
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
    int lh = P.fontH + P.fontH / 3, cats = 0;
    const wchar_t* cat = nullptr;
    for (int i = 0; i < NROWS; i++)
        if (!cat || wcscmp(cat, ROWS[i].cat) != 0) { cat = ROWS[i].cat; cats++; }
    return P.fontH + lh * (1 + (C.keepPP ? 0 : 1) + NROWS + cats + 1 + fc::STATUS_COMMON + fc::HELP_LINES) + (cats + 1) * lh / 4 + lh / 3;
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

// ---- camera manager vtable hooks: SetViewTarget (0x6E0) and UpdateCamera (0x630) ----
// The game's own view-target changes (replays, race intro, menus) still run; the free camera takes the view back
// straight away (Redout's "Crash 3" came from swallowing them). Each camera manager class gets its vtable patched once.
typedef void (*PcmSetViewTargetFn)(void* pcm, void* target, void* params);
typedef void (*PcmUpdateCameraFn)(void* pcm, float dt);
static struct { void** vt; PcmSetViewTargetFn svt; PcmUpdateCameraFn upd; } g_hk[8];
static int g_hkCount;
static bool g_ownCall;
static int g_blocked;

static int hk_find(void* pcm) {
    void** vt = *(void***)pcm;
    for (int i = 0; i < g_hkCount; i++)
        if (g_hk[i].vt == vt) return i;
    return -1;
}

static void set_view_target(void* pc, void* target) {
    void** vt = *(void***)pc;
    g_ownCall = true;
    ((SetViewTargetFn)vt[SLOT_PC_SETVIEWTARGETWITHBLEND / 8])(pc, target, 0.0f, 0, 0.0f, false);
    g_ownCall = false;
}

static void svt_hook(void* pcm, void* target, void* params) {
    int i = hk_find(pcm);
    PcmSetViewTargetFn orig = i >= 0 ? g_hk[i].svt : nullptr;
    if (orig) orig(pcm, target, params);
    if (C.on && pcm == C.pcm && !g_ownCall) {
        if (target && target != C.pc) C.restoreTarget = target;
        if (g_blocked++ < 20)
            logf("game's view-target change to %p let through, view taken back (return address exe+0x%llx)", target,
                 (u64)((u8*)_ReturnAddress() - g_imageLo));
        set_view_target(C.pc, C.pc);
    }
}

static void write_view(void* pcm);

// The game's camera fade (e.g. to black between pre-race shots, sequencer fade tracks): ULocalPlayer draws FadeColor
// with alpha FadeAmount over the view while bEnableFading is set. The DLL zeroes FadeAmount after the engine's camera
// update (so nothing is drawn) and puts the game's value back before the next update, unless the game wrote a new one
// in between, so the game's own fade timing / audio fade carry on as without the free camera.
static float g_fadeSaved;
static float* fade_amount(void* pcm) { return (float*)((u8*)pcm + OFF_PCM_FADEAMOUNT); }
static void fade_unhide(void* pcm) {
    if (!C.fadeHeld) return;
    C.fadeHeld = false;
    if (*fade_amount(pcm) == 0) *fade_amount(pcm) = g_fadeSaved;
}
static void fade_hide(void* pcm) {
    u32 flags = *(u32*)((u8*)pcm + OFF_PCM_FADEFLAGS);
    float* a = fade_amount(pcm);
    if (!(flags & FADE_ENABLED) || *a == 0) return;
    if (!C.fadeLogged) {
        C.fadeLogged = true;
        logf("game's camera fade hidden (fade amount %.2f; logged once per F5)", *a);
    }
    g_fadeSaved = *a;
    *a = 0;
    C.fadeHeld = true;
}

static void upd_hook(void* pcm, float dt) {
    int i = hk_find(pcm);
    bool ours = C.on && pcm == C.pcm;
    if (ours) { __try { fade_unhide(pcm); } __except (ex_filter(GetExceptionCode())) {} }
    if (i >= 0 && g_hk[i].upd) g_hk[i].upd(pcm, dt);
    if (ours) {
        __try {
            write_view(pcm);
            if (fades_hidden()) fade_hide(pcm);
        } __except (ex_filter(GetExceptionCode())) {}
    }
}

static bool patch_slot(void** vt, int slot, void* fn, void** orig) {
    void** p = &vt[slot / 8];
    if (!in_image(*p)) { logf("camera manager vtable slot 0x%x not in the exe (%p)", slot, *p); return false; }
    DWORD old;
    if (!VirtualProtect(p, 8, PAGE_READWRITE, &old)) { logf("VirtualProtect failed (%lu)", GetLastError()); return false; }
    *orig = *p;
    *p = fn;
    VirtualProtect(p, 8, old, &old);
    return true;
}

static void hook_pcm(void* pcm) {
    if (hk_find(pcm) >= 0) return;
    if (g_hkCount == 8) { logf("too many camera manager classes, not hooked"); return; }
    void** vt = *(void***)pcm;
    auto& h = g_hk[g_hkCount];
    h.vt = vt;
    void* o1 = nullptr;
    void* o2 = nullptr;
    bool a = patch_slot(vt, SLOT_PCM_SETVIEWTARGET, (void*)svt_hook, &o1);
    bool b = patch_slot(vt, SLOT_PCM_UPDATECAMERA, (void*)upd_hook, &o2);
    h.svt = (PcmSetViewTargetFn)o1;
    h.upd = (PcmUpdateCameraFn)o2;
    g_hkCount++;
    logf("camera manager vtable exe+0x%llx hooked: SetViewTarget %s (exe+0x%llx), UpdateCamera %s (exe+0x%llx)",
         (u64)((u8*)vt - g_imageLo), a ? "ok" : "FAILED", (u64)((u8*)o1 - g_imageLo), b ? "ok" : "FAILED",
         (u64)((u8*)o2 - g_imageLo));
}

static bool looks_alive(void* obj) {
    if (!obj) return false;
    __try {
        u8* vt = *(u8**)obj;
        if (!in_image(vt)) return false;
        return (*(unsigned*)((u8*)obj + 8) & 0x18000) == 0;  // RF_BeginDestroyed | RF_FinishDestroyed
    } __except (ex_filter(GetExceptionCode())) { return false; }
}

static void apply_fixed_style(void* pcm) {
    u64 fixed = *g_nameFixed;
    if (!fixed) return;  // filled by the engine the first time UpdateViewTarget runs that code
    u64* style = (u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE);
    if (*style != fixed) { C.restoreStyle = *style; *style = fixed; }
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
        v->pitch = C.pitch; v->yaw = C.yaw; v->roll = C.roll;
        v->fov = C.fov;
        pp_apply((u8*)v);
    }
}

// Raw mouse input (WM_INPUT) is registered per process. The engine registers it while it captures the mouse and
// removes it when it lets go (FWindowsApplication::SetHighPrecisionMouseMode): in Gravel's menus / pause that is
// only while the left button is held, so build 3's camera turned only with the button down (2026-12-22). The DLL
// registers its own whenever none is there, marked with RIDEV_DEVNOTIFY (the engine's has no flags), and removes
// only that one again.
const DWORD OWN_RAWINPUT_MARK = RIDEV_DEVNOTIFY;

static int mouse_raw_input() {  // -1 none, 0 the engine's, 1 the DLL's
    RAWINPUTDEVICE regs[16];
    UINT count = 16;
    int got = (int)GetRegisteredRawInputDevices(regs, &count, sizeof(RAWINPUTDEVICE));
    for (int i = 0; i < got; i++)
        if (regs[i].usUsagePage == 1 && regs[i].usUsage == 2) return (regs[i].dwFlags & OWN_RAWINPUT_MARK) ? 1 : 0;
    return -1;
}

static void ensure_raw_input() {
    if (mouse_raw_input() >= 0) return;
    RAWINPUTDEVICE rid = {1, 2, OWN_RAWINPUT_MARK, g_hwnd};
    bool ok = RegisterRawInputDevices(&rid, 1, sizeof rid) != 0;
    static int logged;
    if (logged++ < 3) logf("raw mouse input not registered by the game: own registration %s", ok ? "added" : "failed");
}

static void stop_looking() {
    if (!C.looking) return;
    C.looking = false;
    if (mouse_raw_input() == 1) {
        RAWINPUTDEVICE rid = {1, 2, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&rid, 1, sizeof rid);
    }
}

static void start_looking() {
    if (C.looking) return;
    ensure_raw_input();
    GetCursorPos(&C.anchor);
    C.dx = C.dy = 0;
    C.looking = true;
}

// ---- hiding the UMG widgets (menus, race HUD) ----
// All UMG widgets on screen sit under the viewport's SGameLayerManager (AddToPlayerScreen) or its overlay
// (AddToViewport). UGameViewportClient fields, from RemoveAllViewportWidgets (exe+0x158C960):
//   TWeakPtr<SOverlay> ViewportOverlayWidget +0xC0 (reference controller +0xC8),
//   TWeakPtr<IGameLayerManager> GameLayerManagerPtr +0xD0 (+0xD8).
// SWidget::SetVisibility is Slate vtable slot 0x1B8 (UWidget::SetVisibility exe+0x140F46A20), taking a
// TAttribute<EVisibility> by address: {u32 value, bool bIsSet at +4, empty getter delegate}. EVisibility values
// (exe+0x143FB7350): Visible 0x19, Collapsed 2, Hidden 4, HitTestInvisible 1, SelfHitTestInvisible 0x11.
// 4.17 makes widgets with MakeShareable(new ...), so the object isn't next to its reference controller. Instead every
// SWidget starts {vtable, TSharedFromThis WeakThis = {this, reference controller}}: the layer manager's SWidget part
// is found by looking back from its interface pointer for that self-reference.
const int OFF_GVC_OVERLAY = 0xC0, OFF_GVC_OVERLAYREF = 0xC8;
const int OFF_GVC_LAYERMGR = 0xD0, OFF_GVC_LAYERMGRREF = 0xD8;
const int SLATE_SETVISIBILITY = 0x1B8;
const u32 VIS_VISIBLE = 0x19, VIS_HIDDEN = 0x04;
typedef void (*SlateSetVisFn)(void* widget, void* attr);
static struct {
    void* vp;
    void* ref;
    void* widget;
    u32 restore;
    bool hidden;
} W;

static bool valid_vis(u32 v) { return v == 0x19 || v == 2 || v == 4 || v == 1 || v == 0x11; }

static bool ref_alive(void* ref) { return ref && in_image(*(void**)ref) && *(int*)((u8*)ref + 8) > 0; }

static bool is_swidget(void* w, void* ref) {
    return w && in_image(*(void**)w) && rd(w, 8) == w && rd(w, 0x10) == ref;
}

static void slate_set_vis(void* widget, u32 v) {
    alignas(16) u8 attr[0x80] = {};
    *(u32*)attr = v;
    attr[4] = 1;
    ((SlateSetVisFn)(*(void***)widget)[SLATE_SETVISIBILITY / 8])(widget, attr);
}

static void* widgets_root(void* vp, void** refOut, const char** what) {
    void* ov = rd(vp, OFF_GVC_OVERLAY);
    void* ovRef = rd(vp, OFF_GVC_OVERLAYREF);
    if (!ref_alive(ovRef) || !is_swidget(ov, ovRef)) {
        logf("widgets: viewport overlay %p (controller %p) doesn't look like a widget; not hiding", ov, ovRef);
        return nullptr;
    }
    void* setVis = (*(void***)ov)[SLATE_SETVISIBILITY / 8];
    u8* lm = (u8*)rd(vp, OFF_GVC_LAYERMGR);
    void* lmRef = rd(vp, OFF_GVC_LAYERMGRREF);
    if (lm && ref_alive(lmRef)) {
        for (int back = 0; back <= 0x1000; back += 8) {
            u8* c = lm - back;
            __try {
                if (is_swidget(c, lmRef) && (*(void***)c)[SLATE_SETVISIBILITY / 8] == setVis) {
                    *refOut = lmRef;
                    *what = "game layer manager";
                    logf("widgets: game layer manager SWidget %p (interface %p = +0x%x), overlay %p, SetVisibility exe+0x%llx",
                         c, lm, back, ov, (u64)((u8*)setVis - g_imageLo));
                    return c;
                }
            } __except (ex_filter(GetExceptionCode())) { break; }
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
        const int N = 0x300;
        static u8 before[N];
        memcpy(before, w, N);
        slate_set_vis(w, VIS_HIDDEN);
        int found = -1;
        for (int i = 0x18; i + 5 <= N; i += 4)
            if (*(u32*)(w + i) == VIS_HIDDEN && *(u32*)(before + i) != VIS_HIDDEN && valid_vis(*(u32*)(before + i)) && w[i + 4] == 1) {
                found = i;
                break;
            }
        W.vp = vp;
        W.ref = ref;
        W.widget = w;
        W.hidden = true;
        if (found >= 0) {
            W.restore = *(u32*)(before + found);
            logf("widgets hidden (%s; visibility field +0x%x was 0x%02x)", what, found, W.restore);
        } else {
            W.restore = VIS_VISIBLE;
            logf("widgets hidden (%s; previous visibility not found, will set Visible at switch-off)", what);
        }
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx hiding the widgets", GetExceptionCode());
    }
}

static void widgets_show() {
    if (!W.hidden) return;
    W.hidden = false;
    __try {
        void* engine = *g_gengine;
        void* vp = engine ? rd(engine, OFF_ENGINE_GAMEVIEWPORT) : nullptr;
        if (vp != W.vp || (rd(vp, OFF_GVC_LAYERMGRREF) != W.ref && rd(vp, OFF_GVC_OVERLAYREF) != W.ref) || !ref_alive(W.ref)) {
            logf("widgets: viewport or widget changed, nothing to show again");
            return;
        }
        slate_set_vis(W.widget, W.restore);
        logf("widgets shown (visibility 0x%02x)", W.restore);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx showing the widgets", GetExceptionCode());
    }
}

// ---- World Composition tiles ----
// Gravel's tracks are World Composition worlds (Maps/tracks/<Track>/<Track>_Heightmap/..._xNN_yNN + ...LOD tiles).
// The engine picks tiles by each local player's GetPlayerViewPoint (controller vtable 0x6C0 = the camera cache the
// free camera writes), but UWorld::Tick only does so while the game isn't paused. So while the camera is on and the
// game paused, the DLL runs the same update itself each frame (+ UpdateLevelStreaming to load / show them), and at
// F5 off puts the game camera's view back into the cache and flushes the streaming before unpausing, so the car has
// its ground again. FlushLevelStreamingType (UWorld +0x948) is set to Full around the last update so the
// TilesStreamingTimeThreshold cool-down (UWorldComposition +0x70) doesn't skip tiles changed a moment ago.
static float cache_time(void* pcm) { return *(float*)((u8*)pcm + OFF_PCM_CAMERACACHE); }  // FCameraCacheEntry.TimeStamp

static void tiles_follow(void* pc, void* world) {
    static void* loggedWorld;
    void* wc = rd(world, OFF_WORLD_WORLDCOMPOSITION);
    if (!wc) return;
    if (world != loggedWorld) {
        loggedWorld = world;
        logf("World Composition %p in this level (tile cool-down %.2f s)", wc, *(float*)((u8*)wc + OFF_WC_STREAMINGTHRESHOLD));
    }
    if (!g_isPaused(pc)) { C.streamed = true; return; }  // the engine streams around the camera itself
    if (!stream_on()) return;
    if (!C.streamed) logf("loading the tiles around the free camera");
    C.streamed = true;
    g_stage = "updating World Composition (frame)";
    g_wcUpdate(wc);
    g_stage = "updating level streaming (frame)";
    g_updateStreaming(world);
}

static void tiles_back(void* pc, void* pcm, void* world) {
    if (!C.streamed) return;
    C.streamed = false;
    void* wc = rd(world, OFF_WORLD_WORLDCOMPOSITION);
    if (!wc) return;
    // the game camera's own view into the cache (the hooked slot calls the engine's; C.on is already false)
    ((PcmUpdateCameraFn)(*(void***)pcm)[SLOT_PCM_UPDATECAMERA / 8])(pcm, 0.0f);
    MinimalView* cache = (MinimalView*)((u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV);
    int* flushType = (int*)((u8*)world + OFF_WORLD_FLUSHTYPE);
    int was = *flushType;
    LARGE_INTEGER t0, t1, f;
    QueryPerformanceCounter(&t0);
    *flushType = 1;
    g_stage = "loading the tiles around the game camera (F5 off)";
    g_wcUpdate(wc);
    g_flushStreaming(world, 1);
    *flushType = was;
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&f);
    logf("tiles around the game camera (%.0f %.0f %.0f) loaded again in %.0f ms", cache->x, cache->y, cache->z,
         (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart);
}

// ---- switching on / off ----
static void freecam_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    stop_looking();
    __try {
        widgets_show();
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (pc && pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world && rd(pc, OFF_PC_CAMERAMANAGER) == C.pcm) {
            *(u64*)((u8*)C.pcm + OFF_PCM_CAMERASTYLE) = C.restoreStyle;
            *(float*)((u8*)C.pcm + OFF_PCM_LOCKEDFOV) = C.gameLockedFov;
            // Never give back the controller itself (that's a first-person view from inside the vehicle).
            void* target = C.restoreTarget;
            if (!looks_alive(target) || target == pc) target = rd(pc, OFF_CONTROLLER_PAWN);
            if (!looks_alive(target)) target = pc;
            set_view_target(pc, target);
            if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] |= HUD_SHOW_BIT;
            fade_unhide(C.pcm);
            g_stage = "switching off (console values back)";
            cvars_restore();
            __try { tiles_back(pc, C.pcm, C.world); }
            __except (ex_filter(GetExceptionCode())) { logf("exception 0x%08lx loading the tiles around the car again", GetExceptionCode()); }
            if (C.wePaused) g_setPaused(pc, false);
            logf("free camera off (%s): view target %p, camera style restored%s%s", why, target,
                 C.hiddenHud ? ", HUD shown" : "", C.wePaused ? ", unpaused" : "");
        } else {
            C.streamed = false;
            logf("free camera off (%s): controller / level changed, nothing to restore", why);
        }
        g_stage = "off";
    } __except (ex_filter(GetExceptionCode())) {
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
    if (!g_ok) { logf("F5: free camera unavailable (code checks failed, see the start of this log)"); return; }
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        void* pcm = rd(pc, OFF_PC_CAMERAMANAGER);
        if (!pcm) { logf("F5: controller %p has no camera manager", pc); return; }
        {
            // Loading screen: build 1 had a black pre-race part + the car under the floor after F5 here (likely the
            // game switching to fullscreen during loading, and / or the frame update running in nested pumps). Build 2
            // meant to refuse it while the camera cache timestamp is 0, but on the loading screen it was already > 0
            // (view at 0,0,0) and F5 there worked (2026-12-22, 17:48), so it's allowed; only logged.
            MinimalView* c0 = (MinimalView*)((u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV);
            if (cache_time(pcm) <= 0 || (c0->x == 0 && c0->y == 0 && c0->z == 0))
                logf("F5: the game's camera is at 0,0,0 or hasn't run yet (timestamp %.2f): level probably still loading",
                     cache_time(pcm));
        }
        void* target = rd(pcm, OFF_PCM_VIEWTARGET);
        void* pending = rd(pcm, OFF_PCM_PENDINGVIEWTARGET);
        C.pc = pc;
        C.pcm = pcm;
        C.world = rd(vp, OFF_VIEWPORT_WORLD);
        C.restoreTarget = pending ? pending : target;
        C.restoreStyle = *(u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE);
        MinimalView* cache = (MinimalView*)((u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV);
        C.x = cache->x; C.y = cache->y; C.z = cache->z;
        C.pitch = cache->pitch; C.yaw = cache->yaw; C.roll = 0;
        C.fr = false;
        if (C.pitch > 180) C.pitch -= 360;
        C.fov = C.startFov = (cache->fov > 1 && cache->fov < 179) ? cache->fov : 90.0f;
        C.gameLockedFov = *(float*)((u8*)pcm + OFF_PCM_LOCKEDFOV);
        if (C.gameLockedFov > 1 && C.gameLockedFov < 179) {
            C.fov = C.startFov = C.gameLockedFov;
            logf("F5: the game had locked the field of view at %.1f", C.gameLockedFov);
        }
        if (keptFov > 0) C.fov = keptFov;
        C.keepPP = fc::K.keepLook != 0;
        char look[32];
        snprintf(look, sizeof look, "%s", fc::K.mouseLook);
        C.lookAlways = _stricmp(look, "hold") != 0;
        C.lookPaused = false;
        C.retakes = 0;
        C.streamed = false;
        g_blocked = 0;
        hook_pcm(pcm);
        pp_snapshot((u8*)cache);
        if (!afterLevelChange) P.visible = fc::K.panelOnStart != 0;
        P.streamIni = RS.streamTiles != 0;
        P.fadeIni = RS.hideFades != 0;
        C.fadeHeld = false;
        C.fadeLogged = false;
        g_stage = "switching on (console values)";
        cvars_reapply();
        C.wePaused = false;
        // paused after a level change too (until 2026-12-22 it wasn't): unpaused, the engine streams the track
        // around the free camera and can take the ground away from under the car
        if (fc::K.pauseOnOpen != 0 && !g_isPaused(pc)) {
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
        C.on = true;
        write_view(pcm);
        logf("F5: free camera on; controller %p (vtable exe+0x%llx), camera manager %p (vtable exe+0x%llx), was viewing %p%s, "
             "style 0x%llx, at (%.0f %.0f %.0f) pitch %.1f yaw %.1f fov %.1f, pp weight %.2f, NAME_Fixed 0x%llx",
             pc, (u64)(*(u8**)pc - g_imageLo), pcm, (u64)(*(u8**)pcm - g_imageLo), target, pending ? " (blending)" : "",
             C.restoreStyle, C.x, C.y, C.z, C.pitch, C.yaw, C.fov, *(float*)((u8*)cache + OFF_POV_PPWEIGHT), *g_nameFixed);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx switching the free camera on", GetExceptionCode());
        C.on = false;
    }
}

static bool key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// After a level change, wait until the new controller has a camera manager and stayed the same for 60 frames.
static void freecam_rearm() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        void* pcm = pc ? rd(pc, OFF_PC_CAMERAMANAGER) : nullptr;
        if (!pc || !pcm || cache_time(pcm) <= 0 || (pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world)) { C.rearmPc = nullptr; C.rearmFrames = 0; return; }
        if (pc != C.rearmPc) { C.rearmPc = pc; C.rearmFrames = 0; return; }
        if (++C.rearmFrames < 60) return;
        C.rearm = false;
        logf("new level's controller %p is stable and its camera runs: switching the free camera on again", pc);
        freecam_on(true);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx while waiting to switch the free camera on again", GetExceptionCode());
        C.rearm = false;
    }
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
        if (wp == 'R') { C.roll = 0; C.fov = C.startFov; }
        return;
    }
    if (wp == VK_UP) P.sel = (P.sel + NROWS - 1) % NROWS;
    else if (wp == VK_DOWN) P.sel = (P.sel + 1) % NROWS;
    else if (wp == VK_LEFT) row_change(-1, steps);
    else if (wp == VK_RIGHT) row_change(1, steps);
    else if (wp == 'R') row_reset(P.sel);
    else return;
    panel_redraw();
}
static void speed_notches(float notches) {
    C.speed = fc::wheelSpeed(C.speed, notches, fc::K.wheelStep);
    if (C.speed < 1) C.speed = 1;
    logf("free camera speed %.0f cm/s", C.speed);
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
    fc::Controls in = read_controls();
    if (!C.on) { if (C.rearm) freecam_rearm(); return; }
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (!pc || pc != C.pc || rd(vp, OFF_VIEWPORT_WORLD) != C.world || rd(pc, OFF_PC_CAMERAMANAGER) != C.pcm) {
            freecam_off("level or controller changed");
            if (fc::K.keepOnLevelChange != 0) { C.rearm = true; C.rearmPc = nullptr; C.rearmFrames = 0; }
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
            if (C.fr) C.roll = (float)fc::uprightRoll(C.roll);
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
                ensure_raw_input();  // the engine may have removed it since the last frame
                fc::Look mouse = fc::mouseLook((float)C.dx, (float)C.dy);
                lookR += mouse.right;
                lookU += mouse.up;
                SetCursorPos(C.anchor.x, C.anchor.y);
            }
            if (fc::K.freeRotation) {   // about the camera's own axes; the rotator is written from the frame
                if (!C.fr || C.pitch != C.frP || C.yaw != C.frY || C.roll != C.frR) { C.F = fc::ueFrame(C.pitch, C.yaw, C.roll); C.fr = true; }
                C.F.look(lookR, lookU, roll);
                double p, y, rl;
                fc::ueRotator(C.F, &p, &y, &rl);
                C.pitch = C.frP = (float)p; C.yaw = C.frY = (float)y; C.roll = C.frR = (float)rl;
            } else {
                C.yaw += lookR;
                C.pitch += lookU;
                C.roll += roll;
                if (C.roll > 180) C.roll -= 360;
                if (C.roll < -180) C.roll += 360;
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
        g_stage = "moving (frame)";
        if (C.pitch > 89 && !fc::K.freeRotation) C.pitch = 89;   // straight up / down would flip the yaw / pitch maths
        if (C.pitch < -89 && !fc::K.freeRotation) C.pitch = -89;
        if (C.yaw > 180) C.yaw -= 360;
        if (C.yaw < -180) C.yaw += 360;
        if (C.fov < 1) C.fov = 1;          // the camera's own clamp
        if (C.fov > 179) C.fov = 179;
        write_view(pcm);
        tiles_follow(pc, C.world);
        g_stage = "reading the level's post-process volumes (frame)";
        scene_update();
        g_stage = "drawing the panel (frame)";
        static float shownFov, shownRoll, shownSpeed;
        if (C.fov != shownFov || C.roll != shownRoll || C.speed != shownSpeed) {
            shownFov = C.fov; shownRoll = C.roll; shownSpeed = C.speed;
            panel_redraw();
        }
        status_update(pc);
        panel_update();
        g_stage = "on";
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx in the free camera's frame update (%s); switching it off", GetExceptionCode(), g_stage);
        g_stage = "switching off after an error";
        freecam_off("error in the frame update");  // puts view target, style, pause, HUD, widgets, tiles back
    }
}

// Import hook: Unreal pumps window messages on the game thread at the start of every frame with PeekMessageW until
// it returns FALSE; that moment drives the free camera.
typedef BOOL(WINAPI* PeekMessageWFn)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageWFn g_realPeek;

// Only the main loop's pump counts: PumpMessages(true) peeks with PM_REMOVE from inside exe+0x52E3A0. The same
// function also runs from FlushRenderingCommands etc. (PumpMessages(false), PM_QS_SENDMESSAGE), e.g. in the middle of
// garbage collection or level loading, where calling into the engine is illegal (build 2's fatal error).
static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm) {
    BOOL got = g_realPeek(m, h, lo, hi, rm);
    if (!got && rm == PM_REMOVE && GetCurrentThreadId() == g_gameThread) {
        u8* ret = (u8*)_ReturnAddress();
        if (ret >= g_imageLo + RVA_PUMPMESSAGES && ret < g_imageLo + RVA_PUMPMESSAGES + PUMPMESSAGES_SIZE) freecam_frame();
    }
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
            logf("PeekMessageW import hooked");
            return true;
        }
    }
    logf("PeekMessageW import not found");
    return false;
}

// ---- borderless instead of exclusive fullscreen (ForceBorderless) ----
typedef void (*RequestResolutionFn)(int resX, int resY, int windowMode);
static RequestResolutionFn g_realRequestResolution;  // trampoline

static void request_resolution_hook(int x, int y, int mode) {
    static const char* const NAMES[] = {"fullscreen", "borderless", "windowed"};
    const char* asked = mode >= 0 && mode <= 2 ? NAMES[mode] : "?";
    if (mode == 0 && borderless_now() != 0) {
        logf("game asks for %dx%d fullscreen: borderless instead (ForceBorderless)", x, y);
        mode = 1;
    } else {
        logf("game asks for %dx%d %s", x, y, asked);
    }
    g_realRequestResolution(x, y, mode);
}

// Inline hook: the function's entry becomes mov rax,imm64; jmp rax (rax is free at entry); the trampoline holds
// the 15 copied prologue bytes and jumps back behind them.
static bool hook_request_resolution() {
    u8* f = g_imageLo + RVA_REQUEST_RESOLUTION;
    u8* t = (u8*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) { logf("borderless hook: VirtualAlloc failed (%lu)", GetLastError()); return false; }
    memcpy(t, f, REQUEST_RESOLUTION_PROLOGUE);
    u8* j = t + REQUEST_RESOLUTION_PROLOGUE;
    j[0] = 0x48; j[1] = 0xB8; *(u64*)(j + 2) = (u64)(f + REQUEST_RESOLUTION_PROLOGUE); j[10] = 0xFF; j[11] = 0xE0;
    g_realRequestResolution = (RequestResolutionFn)t;
    u8 patch[REQUEST_RESOLUTION_PROLOGUE];
    memset(patch, 0xCC, sizeof patch);
    patch[0] = 0x48; patch[1] = 0xB8; *(u64*)(patch + 2) = (u64)request_resolution_hook; patch[10] = 0xFF; patch[11] = 0xE0;
    DWORD old;
    if (!VirtualProtect(f, sizeof patch, PAGE_EXECUTE_READWRITE, &old)) {
        logf("borderless hook: VirtualProtect failed (%lu)", GetLastError());
        return false;
    }
    memcpy(f, patch, sizeof patch);
    VirtualProtect(f, sizeof patch, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, sizeof patch);
    logf("borderless hook on FSystemResolution::RequestResolutionChange (ForceBorderless=%d)", (int)borderless_now());
    return true;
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
        if ((int)wp == fc::K.exit && (msg == WM_KEYDOWN || msg == WM_KEYUP)) {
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
        return wp && wp < 128 && strchr("wasdqezxrWASDQEZXR \t", (int)wp);
    // Right button: hidden from the game. It no longer pauses mouse look (build 3): the game keeps the cursor hidden
    // and captured, so pausing gave nothing to point with. CamMouseLook=hold still looks only while it's held.
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
        return true;
    case WM_MOUSEMOVE:
        return C.looking;
    case WM_MOUSEWHEEL:
        speed_notches((float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
        return true;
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
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && is_action_key(wp)) {
        if (msg == WM_KEYDOWN && !(lp & (1 << 30))) {
            if ((int)wp == fc::K.open) {
                open_pressed("F5");
            } else if ((int)wp == fc::K.pause) {
                if (g_ok) toggle_pause();
            } else {
                char k[32];
                fc::keyName((int)wp, k, sizeof k);
                run_bound(k);
            }
        }
        return 0;  // the game does not see the camera's keys (Open, Pause, command keys)
    }
    // Print Screen: Windows normally sends only the key-up to apps, so act on that.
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
    g_ok = find_code();
    if (g_ok) { hook_request_resolution(); hook_peek(); }
    for (;;) {
        HWND h = nullptr;
        EnumWindows(find_window, (LPARAM)&h);
        if (h && h != g_hwnd) {
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)wndproc);
            if (prev) {
                g_orig = prev;
                g_hwnd = h;
                g_gameThread = GetWindowThreadProcessId(h, nullptr);
                fc::pad::unreal::start(h, 16, 0x20);   // OnControllerAnalog's place, the handler's offset (Unreal 4.17)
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 33 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
