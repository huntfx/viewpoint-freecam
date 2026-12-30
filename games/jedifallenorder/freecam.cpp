// F5 free camera for Star Wars Jedi: Fallen Order (Respawn's Unreal Engine 4.21): stand-in xinput1_3.dll.
// Ported from the Gravel camera (UE 4.17).
//
// Loaded as xinput1_3.dll next to the game's exe (the game imports that Windows DLL, and Windows looks in the exe's
// folder first). Every export jumps to the original (stubs from proxies/xinput1_3/, fc_proxy.h).
//
// How the camera works (simpler than Gravel's / Redout's):
//   The game's camera manager (ARsCameraManager) works the view out in its own UpdateCamera (vtable slot 0x6A8) and
//   leaves it in the engine's CameraCachePrivate; the renderer, streaming and GetPlayerViewPoint all read it there
//   (GetCameraCachePOV, slot 0x678). The DLL lets UpdateCamera run, notes the game's view and puts its own in the cache.
//   Before the next UpdateCamera, and when the camera goes off, the game's view goes back in, so the game never sees ours
//   as its previous one. While the game is paused UpdateCamera doesn't run and the view is written once per frame.
//   The view target and CameraStyle are left alone: the game's SetViewTarget takes camera modes off a stack of its own.
// The per-frame part runs after the main loop's message pump (import hook on PeekMessageW).
//
// The game starts through starwarsjedifallenorder.exe, the same code as SwGame-Win64-Shipping.exe in EA's wrapper, which
// unpacks it at start-up. So nothing in the exe is looked at before the game window exists, and the import slot is used
// by address (the wrapped exe's import table lists only the wrapper's DLL).
// All addresses were read from SwGame-Win64-Shipping.exe (build time 0x5EB208F8, 61,243,904 bytes); the DLL checks the
// bytes of every fixed address and leaves the camera off if they don't match.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <intrin.h>
#include "proxies/xinput1_3/stub_names.h"
#include "freecam_common.h"   // shared code: log, settings files, panel, controls
#include "fc_pad_unreal.h"
#include "fc_unreal_dof.h"
using fc::logf;

typedef unsigned char u8;
typedef unsigned long long u64;
typedef unsigned int u32;

extern "C" void* g_real[];


// ---- engine layout (UE 4.21, read from the exe) ----
const int OFF_ENGINE_GAMEVIEWPORT = 0x798;        // UEngine.GameViewport
const int OFF_VIEWPORT_WORLD = 0x78;              // UGameViewportClient.World
const int OFF_VIEWPORT_GAMEINSTANCE = 0x80;       // UGameViewportClient.GameInstance
const int OFF_GAMEINSTANCE_LOCALPLAYERS = 0x38;   // UGameInstance.LocalPlayers (TArray)
const int OFF_PLAYER_PLAYERCONTROLLER = 0x30;     // UPlayer.PlayerController
const int OFF_LOCALPLAYER_VIEWPORTCLIENT = 0x70;  // ULocalPlayer.ViewportClient (sanity check == GameViewport)
const int OFF_PC_MYHUD = 0x3F8;                   // APlayerController.MyHUD
const int OFF_PC_CAMERAMANAGER = 0x400;           // APlayerController.PlayerCameraManager
const int OFF_PCM_LOCKEDFOV = 0x37C;              // APlayerCameraManager.LockedFOV (GetFOVAngle exe+0x1C5E250)
const int OFF_PCM_FADEAMOUNT = 0x39C;             // .FadeAmount (SetManualCameraFade exe+0x1C6BF50)
const int OFF_PCM_FADEFLAGS = 0x25B0;             // bitfield dword with bEnableFading = 0x4 (same function)
const u32 FADE_ENABLED = 0x4;
const int OFF_PCM_VIEWTARGET = 0xEC0;             // .ViewTarget.Target (only logged)
const int OFF_PCM_CAMERACACHE = 0x19E0;           // .CameraCachePrivate (FCameraCacheEntry: TimeStamp, POV +0x10)
const int OFF_POV = 0x10;
const int SLOT_PCM_UPDATECAMERA = 0x6A8;          // vtable; ARsCameraManager's exe+0x61F330, the engine's exe+0x1C70010
struct MinimalView { float x, y, z, pitch, yaw, roll, fov; };  // start of FMinimalViewInfo
const int OFF_POV_PPWEIGHT = 0x38;                // FMinimalViewInfo.PostProcessBlendWeight
const int OFF_POV_PP = 0x40;                      // .PostProcessSettings
const int PP_BITS = 0x1C;                         // bOverride_ bits: bytes 0..0x1B
const int OFF_PP_BLENDABLES = 0x4F8;              // FPostProcessSettings.WeightedBlendables.Array {Weight, Object} x 16 bytes
const int OFF_HUD_FLAGS = 0x368;                  // AHUD.bShowHUD = bit 0x02 of this byte
const u8 HUD_SHOW_BIT = 0x02;
// Console variables: FindConsoleVariable = the console manager's vtable +0x90, IConsoleVariable::GetFloat +0x70.
const int SLOT_CM_FINDVARIABLE = 0x90, SLOT_CV_GETFLOAT = 0x70;
// FWindowsPlatformMisc::PumpMessages(bFromMainLoop): from the main loop it calls PeekMessageW(PM_REMOVE) until empty;
// otherwise (while garbage collecting, loading) it peeks only sent messages. The camera runs only in the first case.
const u32 RVA_PUMPMESSAGES = 0xDE3D10, PUMPMESSAGES_SIZE = 0xC8;
const u32 RVA_IAT_PEEKMESSAGE = 0x2744060;        // import slot of user32!PeekMessageW

// Fixed addresses (RVAs) and the bytes expected there.
static const struct { const char* name; u32 rva; const char* bytes; } CHECKS[] = {
    {"ExecuteConsoleCommand", 0x1AB3FB0, "40 53 48 83 EC 30 49 8B C0 48 8B DA 4D 85 C0 75"},
    {"IsGamePaused", 0x1A3C5C0, "48 83 EC 28 48 8B D1 41 B8 01 00 00 00 48 8B 0D"},  // +0xD: mov rcx,[GEngine]
    {"SetGamePaused", 0x1A44150, "40 53 48 83 EC 30 0F B6 DA 41 B8 01 00 00 00 48"},
    {"APlayerCameraManager::UpdateCamera", 0x1C70010, "40 53 48 81 EC D0 05 00 00 0F 29 B4 24 C0 05 00"},
    {"ARsCameraManager::UpdateCamera", 0x61F330, "4C 8B DC 55 49 8D AB B8 F3 FF FF 48 81 EC 40 0D 00 00"},
    {"GetCameraCachePOV (cache +0x19F0)", 0x1C5E1B0, "40 53 48 83 EC 20 48 8B DA 48 8D 91 F0 19 00 00"},
    {"SetManualCameraFade (fade flags)", 0x1C6BF50, "40 53 48 83 EC 20 8B 81 B0 25 00 00 48 8B D9 41"},
    {"SetManualCameraFade (fade amount)", 0x1C6BF6F, "F3 0F 11 89 9C 03 00 00"},
    {"FWindowsPlatformMisc::PumpMessages", 0xDE3D10, "48 83 EC 68 45 33 C9 45 33 C0 33 D2 84 C9 48 8D 4C 24 30 75 31"},
    {"PumpMessages' sent-messages-only peek", 0xDE3D38, "C7 44 24 20 00 00 40 00"},
    {"console manager singleton load", 0x1CCB600, "48 8B 0D 09 11 A7 01"},
    {"FindConsoleVariable call (slot 0x90)", 0x1CCB607, "48 8B 01 48 8D 15 9F 4C D0 00 FF 90 90 00 00 00"},
    {"post-process volume GetProperties", 0x1C60AB0, "48 89 5C 24 08 57 48 83 EC 20 0F B6 81 24 05 00 00 48"},
    {"post-process component GetProperties", 0x1957DC0, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 0F B6 81"},
    {"viewport overlay (+0xC0)", 0x1A41A35, "48 8B BD C0 00 00 00"},
    {"game layer manager (+0xC8)", 0x1A41A98, "48 8B B5 C8 00 00 00"},
    {"SWidget::SetVisibility call (slot 0x1C8)", 0x16F0D35, "49 8B 00 FF 90 C8 01 00 00"},
    {"streaming manager of a world", 0x1CCD2C0, "48 8B 81 88 00 00 00 48 85 C0 75 29 48 8B 41 30"},
    {"find / create a level piece", 0x1CCCFE0, "48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 20 41 0F B6 F0 48 8B DA"},
    {"level piece: add reference", 0x1CAC9C0, "44 88 4C 24 20 4C 89 44 24 18 48 89 54 24 10 48 89 4C 24 08 53 56 57 41"},
    {"level piece: remove reference", 0x1CB8BD0, "48 8B C4 4C 89 40 18 48 89 48 08 53 41 55 48 83 EC 48 45 0F B6 E9"},
    {"level piece: what its references add up to", 0x1CBD6A0, "40 53 41 56 48 83 EC 68 48 89 6C 24 60 4C 8B F1 33 ED"},
    {"GetCachedScalabilityCVars", 0x1DEBF40, "48 8D 05 F1 1E 70 01 C3"},
    {"r.StaticMeshLODDistanceScale read", 0x133EEEE, "48 8B 05 E3 E2 5C 02 F3 0F 59 48 04"},
    {"FName(text)", 0xC0CF50, "40 53 48 83 EC 30 48 8B D9 48 85 D2 74 21 45 8B C8"},
};
const u32 RVA_CONSOLEMANAGER_LOAD = 0x1CCB600;  // mov rcx,[rip+disp32] (IConsoleManager::Singleton)
const u32 RVA_EXEC = 0x1AB3FB0, RVA_ISPAUSED = 0x1A3C5C0, RVA_SETPAUSED = 0x1A44150;

struct FString { const wchar_t* data; int num; int max; };
typedef void (*ExecuteConsoleCommandFn)(void* worldContext, const FString* cmd, void* pc);
typedef bool (*IsGamePausedFn)(void* worldContext);
typedef bool (*SetGamePausedFn)(void* worldContext, bool paused);

static u8* g_imageLo;
static u8* g_imageHi;
static ExecuteConsoleCommandFn g_exec;
static IsGamePausedFn g_isPaused;
static SetGamePausedFn g_setPaused;
static void** g_gengine;
static void** g_consoleManager;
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
    u8* mov = base + RVA_ISPAUSED + 0xD;  // mov rcx,[rip+disp32]
    g_gengine = (void**)(mov + 7 + *(int*)(mov + 3));
    u8* cm = base + RVA_CONSOLEMANAGER_LOAD;
    g_consoleManager = (void**)(cm + 7 + *(int*)(cm + 3));
    logf("code checks passed; GEngine global exe+0x%llx", (u64)((u8*)g_gengine - base));
    return true;
}

static void* rd(void* obj, int off) { return *(void**)((u8*)obj + off); }
static bool in_image(void* p) { return (u8*)p >= g_imageLo && (u8*)p < g_imageHi; }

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

// Pause key / panel row.
static void toggle_pause() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        bool want = !g_isPaused(pc);
        g_setPaused(pc, want);
        logf("pause: %s asked for, game is %s", want ? "on" : "off", g_isPaused(pc) ? "paused" : "running");
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx while pausing", GetExceptionCode());
    }
}

// ---- settings: %APPDATA%\viewpoint-freecam\JediFallenOrder.ini (this game's) + the shared settings.ini ----
// Keys Open / Exit / Panel / Pause / Hud and the camera-on behaviour (pause, HUD, menus, previous look, panel) are
// shared (fc::K, common/viewpoint-freecam/fc_settings.h). Read when the game starts and each time the camera goes on.
static struct {
    float speed = 1000;
    int hideFades = 1;
    float detail = 10;
    char prt[256] = "HighResShot 1";
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (1000 = 10 m/s). The mouse wheel changes it."},
    {"Camera", "HideFades", fc::ST_INT, &RS.hideFades, 0, "1 = the game's camera fades (e.g. to black) aren't drawn while the camera is on."},
    {"Camera", "DetailDistance", fc::ST_FLOAT, &RS.detail, 0, "How many times further away grass, small objects and detailed models are drawn. Lower it if the game\nruns slowly while the camera is on (1 = as in the game)."},
    {"Commands", "PrintScreen", fc::ST_STR, RS.prt, sizeof RS.prt, "Console command run by Print Screen: a screenshot without menus, saved under %LOCALAPPDATA%\\SwGame\\Saved\\Screenshots\\ (HighResShot 2 = twice\nthe resolution). Works with the camera off too."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static const char* game_id() { return "JediFallenOrder"; }
static void load_settings() { fc::loadSettings(game_id(), "Star Wars Jedi: Fallen Order", kSettings, kSettingCount); }
// Keys the window hook takes from the game (Print Screen: handled apart).
static bool is_action_key(WPARAM wp) { return (int)wp == fc::K.open || (int)wp == fc::K.pause; }

// ---- free camera state ----
static HWND g_hwnd;
static WNDPROC g_orig;

static struct {
    bool on;
    void* pc;
    void* pcm;
    void* world;
    MinimalView game;     // the game's own view as of its last camera update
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
    bool fadeHeld;        // bEnableFading cleared by the DLL after the engine's camera update (put back before the next one)
    bool fadeLogged;
    int updates;          // game camera updates seen since the camera went on
} C;

static void run_cmd(const wchar_t* cmd);

// ---- settings panel (Tab) ----
// Painted with GDI at the window's top-left, shown by the shared fc_overlay.h (in the game's frame, or a window in
// windowed / borderless mode). Rows: the camera itself, post-process overrides written into the view's
// FMinimalViewInfo.PostProcessSettings (+0x40) every frame, and detail settings (console variables, tile streaming).
// FPostProcessSettings in this game (JediFallenOrder/data/classes.txt): override bits in bytes 0..0x1B, size 0x510.
enum RowKind { K_SPEED, K_LOOK, K_FOV, K_ROLL, K_FREE, K_PAUSE, K_DOF, K_PP, K_VEC, K_BLUR };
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
    {L"Camera", L"Speed", K_SPEED, 0, 0, 0, 0.01f, 1.25f, true, 1000, L"%.1f m/s", 0.01f},
    {L"Camera", fc::LOOK_ROW, K_LOOK, 0, 0, 0, 0, 0, false, 0, nullptr, 1},
    {L"Camera", L"Field of view", K_FOV, 0, 0, 0, 1, 1, false, 90, L"%.1f\u00b0", 1},
    {L"Camera", L"Roll", K_ROLL, 0, 0, 0, NO_LO, 1, false, 0, L"%.1f\u00b0", 1},
    {L"Camera", L"Free rotation", K_FREE, 0, 0, 0, 0, 1, false, 0, nullptr, 1},
    {L"Camera", fc::PAUSE_ROW, K_PAUSE, 0, 0, 0, 0, 1, false, 0, nullptr, 1},
    // Depth of field: the game's (its own method and values), Off (r.DepthOfFieldQuality 0), or the panel's own:
    // method CircleDOF (2) with focal distance + f-stop, as the engine's camera actors do
    {L"Depth of field", L"Depth of field", K_DOF, 0x1F, 0x19, 0x40, 0, 1, false, 0, nullptr, 1, L"r.DepthOfFieldQuality"},
    {L"Depth of field", L"Focal distance", K_PP, 0x45C, 0x18, 0x01, 1, 1.1f, true, 1000, L"%.1f m", 0.01f},
    // offset, bit and default are the f-number's (fc_panel.h, BLUR_ROW)
    {L"Depth of field", fc::BLUR_ROW, K_BLUR, 0x310, 0x18, 0x02, 0.01f, fc::BLUR_STEP, true, fc::BLUR_FSTOP, L"%.2f", 1, nullptr, CV_SAME, fc::BLUR_MAX},
    {L"Picture", L"Exposure", K_PP, 0x320, 0x12, 0x08, NO_LO, 0.1f, false, 0, L"%+.2f", 1},
    {L"Picture", L"Contrast", K_VEC, 0x40, 0x00, 0x08, 0, 0.05f, false, 1, L"%.2f", 1},
    {L"Picture", L"Saturation", K_VEC, 0x30, 0x00, 0x04, 0, 0.05f, false, 1, L"%.2f", 1},
    {L"Picture", L"Temperature", K_PP, 0x20, 0x00, 0x01, 1, 100, false, 6500, L"%.0f K", 1},
    {L"Picture", L"Tint", K_PP, 0x24, 0x00, 0x02, NO_LO, 0.05f, false, 0, L"%+.2f", 1},
    {L"Effects", L"Bloom", K_PP, 0x224, 0x06, 0x02, 0, 0.05f, false, 0.675f, L"%.2f", 1},
    {L"Effects", L"Vignette", K_PP, 0x3F0, 0x13, 0x10, 0, 0.05f, false, 0.4f, L"%.2f", 1},
    {L"Effects", L"Chromatic aberration", K_PP, 0x21C, 0x05, 0x10, 0, 0.05f, false, 0, L"%.2f", 1},
    {L"Effects", L"Grain", K_PP, 0x3F8, 0x13, 0x20, 0, 0.05f, false, 0, L"%.2f", 1},
};
const int NROWS = sizeof ROWS / sizeof ROWS[0];
const int R_SPEED = 0, R_LOOK = 1, R_FOV = 2, R_ROLL = 3, R_FREE = 4, R_PAUSE = 5, R_DOF = 6, R_FD = 7, R_BLUR = 8;
static bool g_paused;   // the game is paused (status_update)
static struct { u64 name; int frame, ready, total; bool lowMemory; } S;   // distant scenery; name: FName of our references
static_assert(ROWS[R_SPEED].kind == K_SPEED && ROWS[R_FOV].kind == K_FOV && ROWS[R_ROLL].kind == K_ROLL &&
              ROWS[R_FREE].kind == K_FREE &&
              ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_DOF].kind == K_DOF &&
              ROWS[R_FD].off == 0x45C && ROWS[R_BLUR].off == 0x310, "row indices");

static struct {
    bool set[NROWS];      // changed here (post-process / console rows; cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    int sel;
    bool visible;         // Tab
    bool cvarSent[NROWS]; // console variable changed during this F5 session (set back at F5 off)
    float cvarOrig[NROWS];// its console value before this session's first change (what F5 off puts back)
    bool cvarMissingLogged[NROWS];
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

static bool is_pp_row(int i) { RowKind k = ROWS[i].kind; return k == K_DOF || k == K_PP || k == K_VEC || k == K_BLUR; }
static int pp_size(int i) { return ROWS[i].kind == K_VEC ? 16 : (ROWS[i].kind == K_DOF ? 1 : 4); }
static bool fades_hidden() { return P.fadeIni; }

// ---- the game's look ----
// Rows the panel hasn't changed show, and start from, what the game draws: its camera's own post-process when that is
// kept (KeepLook), else the level's post-process volumes blended for the free camera's position, else the engine default.
// The volumes are blended the way UWorld::AddPostProcessingSettings does it (rule read in 4.17 and 4.26):
//   for each entry of UWorld.PostProcessVolumes (TArray<IInterface_PostProcessVolume*>, sorted by priority):
//     props = GetProperties() (interface vtable +0x18); skip if !bIsEnabled; w = clamp(BlendWeight, 0, 1);
//     if !bIsUnbound: EncompassesPoint(view location, 0, &dist) (+0x10); skip if dist < 0 or dist > BlendRadius;
//                     if BlendRadius >= 1: w *= 1 - dist / BlendRadius;
//     if w > 0: each overridden float = lerp(value, volume's, w); enums (DepthOfFieldMethod) are taken as they are.
// GetProperties of the engine's two volume classes in this exe: APostProcessVolume exe+0x1C60AB0 (interface at actor
// +0x398) and UPostProcessComponent exe+0x1957DC0 (interface +0x2C8). Props struct: Settings* +0, Priority +8,
// BlendRadius +0xC, BlendWeight +0x10, bIsEnabled +0x14, bIsUnbound +0x15, and in this game one more dword at +0x18.
// UWorld.PostProcessVolumes' offset isn't read from the code: the DLL finds it
// in each world: the first TArray in UWorld whose entries are all interfaces with one of those GetProperties.
const u32 RVA_PPV_GETPROPS_A = 0x1C60AB0, RVA_PPV_GETPROPS_B = 0x1957DC0;
struct PPVProps { u8* settings; float priority, blendRadius, blendWeight; u8 enabled, unbound, pad[2]; u32 extra[4]; };  // 0x1C written; room to spare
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
static float game_field(int i) {
    if (inherited(i)) return ROWS[i].kind == K_DOF ? (float)*(u8*)P.snapF[i] : P.snapF[i][0];
    if (SC.touched[i]) return SC.val[i][0];
    return ROWS[i].kind == K_DOF ? -1.0f : ROWS[i].def;  // K_DOF: -1 = method not set by the game
}
// Whether the game draws a depth of field: some part of the game's look sets the method or the focus.
// (Not the renderer's exact rule, which also depends on the method's own sizes; the engine default is none.)
static bool game_dof() {
    static const int dofRows[] = {R_DOF, R_FD, R_BLUR};
    for (int i : dofRows)
        if (inherited(i) || SC.touched[i]) return true;
    return false;
}
static float game_value(int i) {
    if (ROWS[i].kind != K_BLUR) return game_field(i);
    return game_dof() ? fc::blurOf(game_field(i), game_field(R_FD), C.startFov) : fc::BLUR_START;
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
// Any row changed that the lens depends on: from then on the blur is the Intensity row's, whatever the focus.
static bool blur_ours() { return row_value(R_DOF) != 0 && (P.set[R_DOF] || P.set[R_FD] || P.set[R_BLUR]); }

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
    if (r.kind == K_ROLL && !fc::K.freeRotation) v = (float)fc::capRoll(v);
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
    // changing the focal distance or intensity: depth of field on (the game's, or the panel's own if the game has none)
    if ((i == R_FD || i == R_BLUR) && P.set[R_DOF] && P.val[R_DOF] == 0) P.set[R_DOF] = false;
    if ((i == R_FD || i == R_BLUR) && !P.set[R_DOF] && !game_dof()) { P.val[R_DOF] = 1; P.set[R_DOF] = true; }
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

// The console variable the panel changed goes back to the game's own value at F5 off (it'd stay on
// otherwise); it's sent again when the camera comes back after a level change.
static void cvars_restore() {
    for (int i = 0; i < NROWS; i++) cvar_put_back(i);
}
static void cvars_reapply() { dof_quality_apply(); }

static bool any_pp_set() {
    for (int i = 0; i < NROWS; i++) if (P.set[i] && is_pp_row(i)) return true;
    return false;
}

static void pp_snapshot(u8* pov, bool log) {
    u8* pp = pov + OFF_POV_PP;
    P.snapW = *(float*)(pov + OFF_POV_PPWEIGHT);
    memcpy(P.snapBits, pp, PP_BITS);
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, pp_size(i));
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    P.snapBlendN = 0;
    for (int i = 0; a->data && i < a->num && P.snapBlendN < 16; i++) P.snapBlend[P.snapBlendN++] = a->data[i].w;
    if (log) logf("previous camera's post-process: weight %.2f, override bits %02x %02x %02x %02x .. %02x, %d blendable(s)",
         P.snapW, pp[0], pp[1], pp[2], pp[3], pp[0x10], P.snapBlendN);
}

// The game's own post-process back into the view (before its next camera update, and when the camera goes off).
static void pp_restore(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    *(float*)(pov + OFF_POV_PPWEIGHT) = P.snapW;
    memcpy(pp, P.snapBits, PP_BITS);
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], pp_size(i));
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    if (a->data && a->num == P.snapBlendN) for (int i = 0; i < a->num; i++) a->data[i].w = P.snapBlend[i];
}

// The view's post-process: the game's (KeepLook) and / or the panel's rows.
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
            *(float*)(pp + ROWS[R_FD].off) = row_value(R_FD);   // set, or the game's / default
            pp[ROWS[R_FD].bitByte] |= ROWS[R_FD].bitMask;
            continue;
        }
        if (r.kind == K_BLUR) continue;   // below
        float* f = (float*)(pp + r.off);
        if (r.kind == K_VEC) f[0] = f[1] = f[2] = f[3] = P.val[i];
        else *f = P.val[i];
        pp[r.bitByte] |= r.bitMask;
    }
    if (blur_ours()) {
        *(float*)(pp + ROWS[R_BLUR].off) = fc::blurFstop(row_value(R_BLUR), row_value(R_FD), C.fov);
        pp[ROWS[R_BLUR].bitByte] |= ROWS[R_BLUR].bitMask;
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
    fc::panelTitle(title, L"Jedi: Fallen Order");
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
        else swprintf(v, 64, ROWS[i].kind == K_BLUR ? fc::blurFmt(x) : ROWS[i].fmt, x * ROWS[i].show);
        if (i == P.sel) { wchar_t w2[80]; swprintf(w2, 80, L"\u25C2 %s \u25B8", v); wcscpy(v, w2); }
        SetTextColor(mem, row_edited(i) ? fc::col::text : fc::col::dim);
        DrawTextW(mem, v, -1, &t, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
    // Status block and help lines: the shared ones (fc_panel.h)
    fc::PanelLine st[fc::STATUS_COMMON + 1];
    fc::ViewInfo vi;
    vi.x = C.x / 100; vi.y = C.y / 100; vi.z = C.z / 100;   // cm -> m
    vi.heading = C.yaw; vi.pitch = C.pitch;
    int ns = fc::commonStatus(st, vi);
    st[ns].name = L"Areas loaded"; st[ns].color = fc::col::status;
    swprintf(st[ns++].value, 80, S.lowMemory ? L"%d of %d (low memory)" : L"%d of %d", S.ready, S.total);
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
    return P.fontH + lh * (1 + (C.keepPP ? 0 : 1) + NROWS + cats + 1 + fc::STATUS_COMMON + 1 + fc::HELP_LINES) + (cats + 1) * lh / 4 + lh / 3;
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
    fc::surfaceUpdate(g_hwnd, want, m, m, P.fontH * 20, want ? panel_height() : 0, panel_paint);
}

static void panel_redraw() { fc::surfaceRedraw(); }

// ---- camera manager: UpdateCamera (vtable slot 0x6A8) ----
// Each camera manager class gets its vtable patched once (Blueprint subclasses share the C++ class's).
typedef void (*PcmUpdateCameraFn)(void* pcm, float dt);
static struct { void** vt; PcmUpdateCameraFn upd; } g_hk[8];
static int g_hkCount;

static int hk_find(void* pcm) {
    void** vt = *(void***)pcm;
    for (int i = 0; i < g_hkCount; i++)
        if (g_hk[i].vt == vt) return i;
    return -1;
}

static u8* cache_pov(void* pcm) { return (u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV; }

// The game's view and post-process, as its camera update left them.
static void take_game_view(void* pcm, bool log = false) {
    memcpy(&C.game, cache_pov(pcm), sizeof C.game);
    pp_snapshot(cache_pov(pcm), log);
}
static void give_game_view(void* pcm) {
    memcpy(cache_pov(pcm), &C.game, sizeof C.game);
    pp_restore(cache_pov(pcm));
}
static void write_view(void* pcm) {
    // GetFOVAngle prefers LockedFOV to the cache's field of view
    float* locked = (float*)((u8*)pcm + OFF_PCM_LOCKEDFOV);
    if (*locked > 0) {
        if (*locked != C.gameLockedFov) logf("game locked the field of view at %.1f: put back when the camera goes off", *locked);
        C.gameLockedFov = *locked;
        *locked = 0;
    }
    MinimalView* v = (MinimalView*)cache_pov(pcm);
    v->x = C.x; v->y = C.y; v->z = C.z;
    v->pitch = C.pitch; v->yaw = C.yaw; v->roll = C.roll;
    v->fov = C.fov;
    pp_apply((u8*)v);
    fc::blurLimitRaise(blur_ours());
}

// The game's camera fade: ULocalPlayer draws FadeColor with alpha FadeAmount over the view while bEnableFading is set.
// FadeAmount is zeroed after the camera update and the game's value put back before the next one (unless the game wrote
// a new one in between), so its own fade timing carries on.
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
    if (ours) { __try { fade_unhide(pcm); give_game_view(pcm); } __except (ex_filter(GetExceptionCode())) {} }
    if (i >= 0 && g_hk[i].upd) g_hk[i].upd(pcm, dt);
    if (ours && C.on) {
        __try {
            take_game_view(pcm);
            write_view(pcm);
            if (fades_hidden()) fade_hide(pcm);
            if (C.updates++ == 0) logf("the game's camera update ran (its view: %.0f %.0f %.0f), free camera's view written after it",
                                       C.game.x, C.game.y, C.game.z);
        } __except (ex_filter(GetExceptionCode())) {}
    }
}

static bool hook_pcm(void* pcm) {
    if (hk_find(pcm) >= 0) return true;
    if (g_hkCount == 8) { logf("too many camera manager classes, not hooked"); return false; }
    void** vt = *(void***)pcm;
    void** slot = &vt[SLOT_PCM_UPDATECAMERA / 8];
    if (!in_image(vt) || !in_image(*slot)) { logf("camera manager vtable %p isn't the game's, not hooked", vt); return false; }
    g_hk[g_hkCount].vt = vt;
    g_hk[g_hkCount].upd = (PcmUpdateCameraFn)*slot;
    g_hkCount++;
    bool ok = fc::replacePointer(slot, (void*)upd_hook);
    logf("camera manager vtable exe+0x%llx: UpdateCamera exe+0x%llx %s", (u64)((u8*)vt - g_imageLo),
         (u64)((u8*)g_hk[g_hkCount - 1].upd - g_imageLo), ok ? "hooked" : "NOT hooked");
    if (!ok) g_hkCount--;
    return ok;
}

// Raw mouse input (WM_INPUT) is registered per process. The engine registers it while it captures the mouse and
// removes it when it lets go (FWindowsApplication::SetHighPrecisionMouseMode). The DLL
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

// ---- hiding the UMG widgets (menus, HUD) ----
// All UMG widgets on screen sit under the viewport's SGameLayerManager (AddToPlayerScreen) or its overlay
// (AddToViewport). UGameViewportClient fields, from RemoveAllViewportWidgets (exe+0x1A41A10):
//   TWeakPtr<SOverlay> ViewportOverlayWidget +0xB8 (reference controller +0xC0),
//   TWeakPtr<IGameLayerManager> GameLayerManagerPtr +0xC8 (+0xD0).
// SWidget::SetVisibility is Slate vtable slot 0x1C8 (UWidget::SetVisibility exe+0x16F0CB0), taking a
// TAttribute<EVisibility> by address: {u8 value, bool bIsSet at +1, empty getter delegate at +8}. EVisibility values
// (exe+0x347AC54): Visible 0x19, Collapsed 2, Hidden 4, HitTestInvisible 1, SelfHitTestInvisible 0x11.
// Every SWidget starts {vtable, TSharedFromThis WeakThis = {this, reference controller}}: the layer manager's SWidget
// part is found by looking back from its interface pointer for that self-reference.
const int OFF_GVC_OVERLAY = 0xB8, OFF_GVC_OVERLAYREF = 0xC0;
const int OFF_GVC_LAYERMGR = 0xC8, OFF_GVC_LAYERMGRREF = 0xD0;
const int SLATE_SETVISIBILITY = 0x1C8;
const u8 VIS_VISIBLE = 0x19, VIS_HIDDEN = 0x04;
typedef void (*SlateSetVisFn)(void* widget, void* attr);
static struct {
    void* vp;
    void* ref;
    void* widget;
    u8 restore;
    bool hidden;
} W;

static bool valid_vis(u32 v) { return v == 0x19 || v == 2 || v == 4 || v == 1 || v == 0x11; }

static bool ref_alive(void* ref) { return ref && in_image(*(void**)ref) && *(int*)((u8*)ref + 8) > 0; }

static bool is_swidget(void* w, void* ref) {
    return w && in_image(*(void**)w) && rd(w, 8) == w && rd(w, 0x10) == ref;
}

static void slate_set_vis(void* widget, u8 v) {
    alignas(16) u8 attr[0x80] = {};
    attr[0] = v;
    attr[1] = 1;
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
        for (int i = 0x18; i + 2 <= N; i++)
            if (w[i] == VIS_HIDDEN && before[i] != VIS_HIDDEN && valid_vis(before[i]) && w[i + 1] == 1) {
                found = i;
                break;
            }
        W.vp = vp;
        W.ref = ref;
        W.widget = w;
        W.hidden = true;
        if (found >= 0) {
            W.restore = before[found];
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

// ---- distant scenery ----
// The game cuts a planet into pieces (sublevels). Its streaming manager keeps for each piece a list of named references
// {who, name, wanted state, detail level}; the highest state and the most detailed level asked for win. Areas around the
// player add and remove references as the player walks. The camera adds its own (named ViewpointFreecam) and later removes
// only those, so whatever the game asked for stays. The manager runs every frame, paused or not.
// Which pieces: a planet / district definition has named areas, each listing pieces and how they are wanted there. Loaded are
// - containers (bIsLevelContainer: a place with everything in it) that some area shows, and
// - loose static pieces (bIsStatic) that one area shows and another only holds ready (loaded, not shown). That is terrain
//   and the like; skyboxes and lighting are static too, but are never held ready.
// Pieces and definitions can be freed by the game between frames, so no pointer to one is kept: each step starts from the world.
const u32 RVA_MANAGER = 0x1CCD2C0, RVA_FINDPIECE = 0x1CCCFE0, RVA_ADDREF = 0x1CAC9C0, RVA_REMOVEREF = 0x1CB8BD0;
const u32 RVA_FNAME = 0xC0CF50;
const int OFF_MGR_PIECES = 0x28, OFF_MGR_STATE = 0x1C8;                      // TArray of pieces; 1 = active
const int OFF_PIECE_DEF = 0x28, OFF_PIECE_STATE = 0x104, OFF_PIECE_REFS = 0x120, OFF_PIECE_CURRENTLOD = 0x138;
const int OFF_PIECE_LOD = 0x230, OFF_PIECE_DESIRED = 0x250;                  // wanted detail level (-1 full) and state
const int OFF_DEF_STATIC = 0x30, OFF_DEF_CONTAINER = 0x31, OFF_DEF_AREAS = 0x68;
const int ST_FAILED = 3, ST_VISIBLE = 12;                                    // RsStreamingState_*
const u8 LOAD_VISIBLE = 0, LOAD_UNLOADED = 3;                                // LoadEntry.type; between them: hidden, loaded
struct Arr { u8* data; int num, max; };
struct PieceRef { void* parent; u64 name; int state, lod; u8 keepOnAreaChange, dropWithParent, exclusive, applyLod; u32 pad; };
struct LoadEntry { void* def; int lod; u8 type; u8 pad[3]; };
struct Area { u64 name; u8 flags[0x18]; Arr entries; };
static_assert(sizeof(PieceRef) == 0x20 && sizeof(LoadEntry) == 0x10 && sizeof(Area) == 0x30, "layouts read from the exe");
typedef void* (*ManagerFn)(void* world);
typedef void* (*FindPieceFn)(void* mgr, void* def, bool create);
typedef void (*AddRefFn)(void* piece, const PieceRef* ref, void* order, u8 zero);
typedef bool (*RemoveRefFn)(void* piece, u64 name, void* parent, u8 anyParent);
typedef u64* (*FNameFn)(u64* out, const wchar_t* text, int add);

const int LOAD_AT_ONCE = 2;
static u64 free_memory() {
    MEMORYSTATUSEX m = {sizeof m};
    GlobalMemoryStatusEx(&m);
    return m.ullAvailPhys < m.ullAvailPageFile ? m.ullAvailPhys : m.ullAvailPageFile;
}
static u64 (*g_memory)() = free_memory;   // the offline test puts its own here
const u64 KEEP_FREE = 500ull << 20;        // nothing more is loaded with less than this free

static int pi(void* piece, int off) { return *(int*)((u8*)piece + off); }
static bool wanted_in_full(void* p) { return pi(p, OFF_PIECE_DESIRED) == ST_VISIBLE && pi(p, OFF_PIECE_LOD) == -1; }
static bool piece_ready(void* p) {
    void* lod = rd(p, OFF_PIECE_CURRENTLOD);
    return wanted_in_full(p) && pi(p, OFF_PIECE_STATE) == ST_VISIBLE && (!lod || lod == p);
}

static void* scenery_manager(void* world) {
    if (!S.name) ((FNameFn)(g_imageLo + RVA_FNAME))(&S.name, L"ViewpointFreecam", 1);
    return world && S.name ? ((ManagerFn)(g_imageLo + RVA_MANAGER))(world) : nullptr;
}

static void scenery_release() {
    void* mgr = S.total ? scenery_manager(C.world) : nullptr;
    if (!mgr) return;
    Arr* all = (Arr*)((u8*)mgr + OFF_MGR_PIECES);
    int gone = 0;
    for (int i = all->num - 1; i >= 0; i--)
        if (void* p = ((void**)all->data)[i]) gone += ((RemoveRefFn)(g_imageLo + RVA_REMOVEREF))(p, S.name, nullptr, 1);
    logf("scenery: %d areas given back", gone);
}

struct Wanted { void *def, *parent; bool shown, heldReady; };
const int MAX_WANTED = 512;
// The pieces of every planet / district that is there, in the order its areas list them.
static int scenery_wanted(void* mgr, Wanted* w) {
    Arr* all = (Arr*)((u8*)mgr + OFF_MGR_PIECES);
    int n = 0;
    for (int i = 0; i < all->num; i++) {
        void* owner = ((void**)all->data)[i];
        u8* def = owner ? (u8*)rd(owner, OFF_PIECE_DEF) : nullptr;
        if (!def || def[OFF_DEF_CONTAINER] || pi(owner, OFF_PIECE_STATE) != ST_VISIBLE) continue;
        Arr* areas = (Arr*)(def + OFF_DEF_AREAS);
        int first = n;
        bool places = false;
        for (int a = 0; a < areas->num; a++) {
            Arr* es = &((Area*)areas->data + a)->entries;
            for (int k = 0; k < es->num; k++) {
                LoadEntry* e = (LoadEntry*)es->data + k;
                u8* d = (u8*)e->def;
                if (!d || e->type >= LOAD_UNLOADED || (!d[OFF_DEF_CONTAINER] && !d[OFF_DEF_STATIC])) continue;
                places |= d[OFF_DEF_CONTAINER] != 0;
                int t = first;
                while (t < n && w[t].def != d) t++;
                if (t == n) {
                    if (n == MAX_WANTED) continue;
                    w[n++] = {d, owner, false, false};
                }
                if (e->type == LOAD_VISIBLE) w[t].shown = true; else w[t].heldReady = true;
            }
        }
        if (!places) n = first;   // not a place: cutscene sets, the ship
    }
    int out = 0;
    for (int t = 0; t < n; t++) {
        bool ok = w[t].shown && (((u8*)w[t].def)[OFF_DEF_CONTAINER] || w[t].heldReady);
        for (int k = 0; ok && k < out; k++) ok = w[k].def != w[t].def;   // two districts can share a piece
        if (ok) w[out++] = w[t];
    }
    return out;
}

// Once per frame while the camera is on, whether the game is paused or not.
static void scenery_frame() {
    if (++S.frame % 5) return;
    void* mgr = scenery_manager(C.world);
    if (!mgr || pi(mgr, OFF_MGR_STATE) != 1) return;
    FindPieceFn find = (FindPieceFn)(g_imageLo + RVA_FINDPIECE);
    static Wanted w[MAX_WANTED];
    int n = scenery_wanted(mgr, w), ready = 0, loading = 0;
    for (int i = 0; i < n; i++) {
        void* p = find(mgr, w[i].def, false);
        if (!p || !wanted_in_full(p)) continue;
        if (piece_ready(p)) ready++;
        else if (pi(p, OFF_PIECE_STATE) != ST_FAILED) loading++;
    }
    bool low = ready + loading < n && g_memory() < KEEP_FREE;
    if (ready != S.ready && !loading) logf("scenery: %d of %d areas loaded", ready, n);
    if (low && !S.lowMemory) logf("scenery: stopped at %d of %d areas, little memory left", ready, n);
    S.ready = ready; S.total = n; S.lowMemory = low;
    for (int i = 0; i < n && loading < LOAD_AT_ONCE && !low; i++) {
        void* p = find(mgr, w[i].def, true);
        if (!p || wanted_in_full(p)) continue;
        // As the game's area loader fills it in, but kept when the game switches areas (keepOnAreaChange) and dropped
        // with the planet / district it belongs to (dropWithParent).
        PieceRef ref = {w[i].parent, S.name, ST_VISIBLE, -1, 1, 1, 0, 1, 0};
        ((AddRefFn)(g_imageLo + RVA_ADDREF))(p, &ref, nullptr, 0);
        loading += wanted_in_full(p);
    }
}

static float cache_time(void* pcm) { return *(float*)((u8*)pcm + OFF_PCM_CAMERACACHE); }  // FCameraCacheEntry.TimeStamp

// ---- detail further away ----
// The engine keeps the draw distance settings in one block (GetCachedScalabilityCVars). Buildings here are groups of
// models (RsInstanceMergedActor) swapped for one simple merged model from 20 m on; the engine's merged-model code
// multiplies that distance by the block's field of view scales if the "affects HLOD" value is set.
// Written straight into the block: console commands would keep the game's own graphics options from changing it later.
struct DrawDistance { float view, viewSq; int scalesMerged; float meshLod, unused, minAngle, minScale, maxAngle, maxScale; };
const u32 RVA_SCALABILITY = 0x1DEBF40;   // lea rax,[block]; ret
const int OFF_SCALABILITY_DRAWDISTANCE = 0x18;
const u32 RVA_MESHLOD_LOAD = 0x133EEEE;  // mov rax,[data of r.StaticMeshLODDistanceScale]: {game thread, render thread}
static struct { bool on; DrawDistance game, ours; float gameMeshLod; } D;

static u8* rip_target(u32 rva) { u8* p = g_imageLo + rva; return p + 7 + *(int*)(p + 3); }

static void detail_on() {
    if (!(RS.detail > 0)) return;
    DrawDistance* now = (DrawDistance*)(rip_target(RVA_SCALABILITY) + OFF_SCALABILITY_DRAWDISTANCE);
    if (D.on && !memcmp(now, &D.ours, sizeof *now)) return;
    D.game = D.ours = *now;   // first time, or the engine has filled it in again after a settings change
    D.ours.view *= RS.detail;
    D.ours.viewSq = D.ours.view * D.ours.view;
    D.ours.scalesMerged = 1;
    D.ours.minScale *= RS.detail;
    D.ours.maxScale *= RS.detail;
    *now = D.ours;
    float* lod = *(float**)rip_target(RVA_MESHLOD_LOAD);
    if (!D.on) D.gameMeshLod = lod[0];
    lod[0] = lod[1] = D.gameMeshLod / RS.detail;   // lower = detailed models further away
    if (!D.on) logf("detail: %g times further away (draw distance %g -> %g)", RS.detail, D.game.view, D.ours.view);
    D.on = true;
}

static void detail_off() {
    if (!D.on) return;
    DrawDistance* now = (DrawDistance*)(rip_target(RVA_SCALABILITY) + OFF_SCALABILITY_DRAWDISTANCE);
    if (!memcmp(now, &D.ours, sizeof *now)) *now = D.game;
    float* lod = *(float**)rip_target(RVA_MESHLOD_LOAD);
    lod[0] = lod[1] = D.gameMeshLod;
    D.on = false;
}

// ---- switching on / off ----
static void freecam_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    fc::blurLimitRaise(false);
    stop_looking();
    __try {
        widgets_show();
        detail_off();
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (vp && rd(vp, OFF_VIEWPORT_WORLD) == C.world) scenery_release();   // before unpausing
        S.ready = S.total = 0;
        if (pc && pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world && rd(pc, OFF_PC_CAMERAMANAGER) == C.pcm) {
            give_game_view(C.pcm);
            *(float*)((u8*)C.pcm + OFF_PCM_LOCKEDFOV) = C.gameLockedFov;
            if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] |= HUD_SHOW_BIT;
            fade_unhide(C.pcm);
            g_stage = "switching off (console values back)";
            cvars_restore();
            if (C.wePaused) g_setPaused(pc, false);
            logf("free camera off (%s) after %d game camera updates%s%s", why, C.updates,
                 C.hiddenHud ? ", HUD shown" : "", C.wePaused ? ", unpaused" : "");
        } else {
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
            MinimalView* c0 = (MinimalView*)((u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV);
            if (cache_time(pcm) <= 0 || (c0->x == 0 && c0->y == 0 && c0->z == 0))
                logf("F5: the game's camera is at 0,0,0 or hasn't run yet (timestamp %.2f): level probably still loading",
                     cache_time(pcm));
        }
        void* target = rd(pcm, OFF_PCM_VIEWTARGET);
        if (!hook_pcm(pcm)) return;
        C.pc = pc;
        C.pcm = pcm;
        C.world = rd(vp, OFF_VIEWPORT_WORLD);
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
        C.updates = 0;
        take_game_view(pcm, true);
        if (!afterLevelChange) P.visible = fc::K.panelOnStart != 0;
        P.fadeIni = RS.hideFades != 0;
        C.fadeHeld = false;
        C.fadeLogged = false;
        g_stage = "switching on (console values)";
        cvars_reapply();
        C.wePaused = false;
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
        C.on = true;
        write_view(pcm);
        logf("F5: free camera on; controller %p (vtable exe+0x%llx), camera manager %p (vtable exe+0x%llx), viewing %p, "
             "at (%.0f %.0f %.0f) pitch %.1f yaw %.1f fov %.1f, pp weight %.2f",
             pc, (u64)(*(u8**)pc - g_imageLo), pcm, (u64)(*(u8**)pcm - g_imageLo), target,
             C.x, C.y, C.z, C.pitch, C.yaw, C.fov, P.snapW);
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
// Panel keys: arrows and R; `steps` = fc::panelSteps(). The same with the panel hidden.
static void panel_key(WPARAM wp, float steps, bool repeat = false) {
    if (repeat && ROWS[P.sel].kind == K_PAUSE && (wp == VK_LEFT || wp == VK_RIGHT)) return;   // held: one change only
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
    fc::Controls in = fc::controls(C.on, GetForegroundWindow() == g_hwnd, fc::KeysFromMessages);
    if (in.open) open_pressed("controller");
    else if (in.exit) freecam_off("controller");
    if (!C.on) return in;
    if (in.panel) panel_toggle();
    if (in.pause) toggle_pause();
    if (in.panelKey) panel_key(in.panelKey, in.steps, in.panelRepeat);
    if (in.reset) panel_key('R', 1);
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
        if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] &= ~HUD_SHOW_BIT;

        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
        C.last = now;
        if (dt > 0.1f) dt = 0.1f;

        if (!fc::K.freeRotation) {   // level mode: roll within 90 degrees, also just after free rotation
            C.roll = (float)fc::capRoll(C.roll);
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
                C.roll = (float)fc::capRoll(C.roll + roll);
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
        g_stage = "drawing detail further away (frame)";
        detail_on();
        g_stage = "loading scenery (frame)";
        scenery_frame();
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

// Only the main loop's pump counts: PumpMessages(true) peeks with PM_REMOVE from inside exe+0xDE3D10. The same
// function also runs from FlushRenderingCommands etc. (PumpMessages(false), PM_QS_SENDMESSAGE), e.g. in the middle of
// garbage collection or level loading, where calling into the engine is illegal.
static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm) {
    BOOL got = g_realPeek(m, h, lo, hi, rm);
    if (!got && rm == PM_REMOVE && GetCurrentThreadId() == g_gameThread) {
        u8* ret = (u8*)_ReturnAddress();
        if (ret >= g_imageLo + RVA_PUMPMESSAGES && ret < g_imageLo + RVA_PUMPMESSAGES + PUMPMESSAGES_SIZE) freecam_frame();
    }
    return got;
}

static bool hook_peek() {
    void** slot = (void**)(g_imageLo + RVA_IAT_PEEKMESSAGE);
    if (!*slot || !fc::moduleAt(*slot)) { logf("PeekMessageW's import slot holds %p, not a function: camera not started", *slot); return false; }
    g_realPeek = (PeekMessageWFn)*slot;
    bool ok = fc::replacePointer(slot, (void*)peek_hook);
    logf("PeekMessageW import (%s) %s", fc::Where((void*)g_realPeek).text, ok ? "hooked" : "NOT hooked");
    return ok;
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
    // Right button: hidden from the game (MouseLook=hold looks while it is held).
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

static void screenshot() {
    if (!g_ok) return;
    wchar_t w[256];
    MultiByteToWideChar(CP_UTF8, 0, RS.prt, -1, w, 256);
    if (w[0]) run_cmd(w);
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && is_action_key(wp)) {
        if (msg == WM_KEYDOWN && !(lp & (1 << 30))) {
            if ((int)wp == fc::K.open) {
                open_pressed("F5");
            } else if (g_ok) {
                toggle_pause();
            }
        }
        return 0;  // the game does not see the camera's keys (Open, Pause)
    }
    // Print Screen: Windows normally sends only the key-up to apps, so act on that.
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
    for (;;) {
        HWND h = nullptr;
        EnumWindows(find_window, (LPARAM)&h);
        if (h && h != g_hwnd) {
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)wndproc);
            if (prev) {
                g_orig = prev;
                g_hwnd = h;
                g_gameThread = GetWindowThreadProcessId(h, nullptr);
                static bool looked;   // only now: until the window exists EA's wrapper may still be unpacking the code
                if (!looked) { looked = true; fc::blurLimitFind(); g_ok = find_code() && hook_peek(); }
                fc::pad::unreal::start(h, 16, 0x18);   // OnControllerAnalog's place (XInput poller exe+0xDE54F0), the handler's offset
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 14 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
