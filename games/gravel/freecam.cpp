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
#include "fc_unreal_dof.h"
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

#include "fc_unreal.h"

static void** g_consoleManager;
static u64* g_nameFixed;  // static FName, filled the first time the engine reaches that code
static bool g_ok;         // all checks passed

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

// ---- settings: %APPDATA%\viewpoint-freecam\Gravel.ini (this game's) + the shared settings.ini ----
// Keys Open / Exit / Panel / Pause / Hud and the camera-on behaviour (pause, HUD, menus, previous look, panel) are
// shared (fc::K, common/viewpoint-freecam/fc_settings.h). Read when the game starts and each time the camera goes on.
static struct {
    float speed = 5000;
    int streamTiles = 1, hideFades = 1, borderless = 1;
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (5000 = 50 m/s). The mouse wheel changes it."},
    {"Camera", "StreamTiles", fc::ST_INT, &RS.streamTiles, 0, "1 = while paused, load the track tiles (World Composition) around the free camera, so far-away parts\nget their full-detail version; camera off reloads the tiles around the car before unpausing."},
    {"Camera", "HideFades", fc::ST_INT, &RS.hideFades, 0, "1 = the game's camera fades (e.g. to black between pre-race shots) aren't drawn while the camera is on."},
    {"Display", "ForceBorderless", fc::ST_INT, &RS.borderless, 0, "1 = whenever the game switches to fullscreen (video options, loading, Alt+Enter), it gets borderless\nfullscreen instead (the settings panel needs it only with PanelInFrame=0). Read when the game asks."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static const char* game_id() { return "Gravel"; }
static bool borderless_now() {   // read when the game asks to change the display mode
    for (fc::Setting& s : kSettings) if (s.ptr == &RS.borderless) fc::readSettingNow(s);
    return RS.borderless != 0;
}
static void load_settings() { fc::loadSettings(game_id(), "Gravel", kSettings, kSettingCount); }

// ---- free camera state ----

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
    bool wasPaused;   // the game was already paused at F5 (its pause menu), so F5 off leaves it paused
    void* hiddenHud;
    bool keepPP;
    POINT anchor;
    long dx, dy;
    int retakes;
    bool streamed;        // the DLL moved World Composition's tiles to the free camera (reload around the car at F5 off)
    bool fadeHeld;        // bEnableFading cleared by the DLL after the engine's camera update (put back before the next one)
    bool fadeLogged;
} C;

// ---- settings panel (Tab) ----
// Painted with GDI at the window's top-left, shown by the shared fc_overlay.h (in the game's frame, or a window in
// windowed / borderless mode). Rows: the camera itself, post-process overrides written into the view's
// FMinimalViewInfo.PostProcessSettings (+0x40) every frame, and detail settings (console variables, tile streaming).
// FPostProcessSettings in 4.17 (read from the exe's property data):
// override bits are uint32 bitfields at +0..+0x13; fields from +0x14; size 0x500.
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
    // offset, bit and default are the f-number's (fc_panel.h, BLUR_ROW)
    {L"Depth of field", fc::BLUR_ROW, K_BLUR, 0x430, 0x0F, 0x10, 0.01f, fc::BLUR_STEP, true, fc::BLUR_FSTOP, L"%.2f", 1, nullptr, CV_SAME, fc::BLUR_MAX},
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
const int R_SPEED = 0, R_LOOK = 1, R_FOV = 2, R_ROLL = 3, R_FREE = 4, R_PAUSE = 5, R_DOF = 6, R_FD = 7, R_BLUR = 8;
static bool g_paused;   // the game is paused (looked up once a frame)
static_assert(ROWS[R_SPEED].kind == K_SPEED && ROWS[R_FOV].kind == K_FOV && ROWS[R_ROLL].kind == K_ROLL &&
              ROWS[R_FREE].kind == K_FREE &&
              ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_DOF].kind == K_DOF &&
              ROWS[R_FD].off == 0x438 && ROWS[R_BLUR].off == 0x430, "row indices");

static struct {
    bool set[NROWS];      // changed here (post-process / console rows; cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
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
} P;

// ---- the game's look (fc_unreal_417.h) ----
// GetProperties of the two volume classes in this exe: APostProcessVolume exe+0x14CAA60 (interface at actor +0x3F0,
// flags dword +0x90C: bEnabled 0x1, bUnbound 0x2; Settings +0x400, Priority / BlendRadius / BlendWeight +0x900..),
// and a second volume actor exe+0x1776180 (interface +0x3C8, Settings +0x3D0). Props struct: Settings* +0,
// Priority +8, BlendRadius +0xC, BlendWeight +0x10, bIsEnabled +0x14, bIsUnbound +0x15.
// UWorld.PostProcessVolumes' offset wasn't found in the code (the 4.26 pattern doesn't match), so it is looked for.
const u32 RVA_PPV_GETPROPS_A = 0x14CAA60, RVA_PPV_GETPROPS_B = 0x1776180;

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

static void slate_set_vis(void* widget, u32 v) {
    alignas(16) u8 attr[0x80] = {};
    *(u32*)attr = v;
    attr[4] = 1;
    ((SlateSetVisFn)(*(void***)widget)[SLATE_SETVISIBILITY / 8])(widget, attr);
}

#include "fc_unreal_417.h"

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

static bool stream_on() { return P.streamIni; }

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

// ---- the panel (fc_panel.h) ----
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
    d.game = L"Gravel";
    d.rows = NROWS; d.rowName = names; d.rowCat = cats;
    d.text = row_text; d.change = row_change; d.reset = row_reset; d.edited = row_edited;
    d.view = panel_view; d.status = panel_status;
    d.paused = [] { return g_paused; }; d.togglePause = toggle_pause;
    d.pauseRow = R_PAUSE; d.lookRow = R_LOOK;
}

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

// ---- World Composition tiles ----
// Gravel's tracks are World Composition worlds (Maps/tracks/<Track>/<Track>_Heightmap/..._xNN_yNN + ...LOD tiles).
// The engine picks tiles by each local player's GetPlayerViewPoint (controller vtable 0x6C0 = the camera cache the
// free camera writes), but UWorld::Tick only does so while the game isn't paused. So while the camera is on and the
// game paused, the DLL runs the same update itself each frame (+ UpdateLevelStreaming to load / show them), and at
// F5 off puts the game camera's view back into the cache and flushes the streaming before unpausing, so the car has
// its ground again. FlushLevelStreamingType (UWorld +0x948) is set to Full around the last update so the
// TilesStreamingTimeThreshold cool-down (UWorldComposition +0x70) doesn't skip tiles changed a moment ago.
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
            // opened from the pause menu and unpaused since: the menu is still there, so the pause comes back too
            bool repause = C.wasPaused && !g_isPaused(pc);
            if (repause) g_setPaused(pc, true);
            logf("free camera off (%s): view target %p, camera style restored%s%s", why, target,
                 C.hiddenHud ? ", HUD shown" : "", C.wePaused ? ", unpaused" : repause ? ", paused again" : "");
        } else {
            C.streamed = false;
            logf("free camera off (%s): controller / level changed, nothing to restore", why);
        }
        g_stage = "off";
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx switching the free camera off", GetExceptionCode());
    }
    fc::panelUpdate(g_hwnd, false);
}

static void freecam_on(bool afterLevelChange) {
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
        fc::P.def.statusMax = C.keepPP ? 0 : 1;   // panel_status
        char look[32];
        snprintf(look, sizeof look, "%s", fc::K.mouseLook);
        C.lookAlways = _stricmp(look, "hold") != 0;
        C.lookPaused = false;
        C.retakes = 0;
        C.streamed = false;
        g_blocked = 0;
        hook_pcm(pcm);
        pp_snapshot((u8*)cache);
        if (!afterLevelChange) fc::P.visible = fc::K.panelOnStart != 0;
        P.streamIni = RS.streamTiles != 0;
        P.fadeIni = RS.hideFades != 0;
        C.fadeHeld = false;
        C.fadeLogged = false;
        g_stage = "switching on (console values)";
        cvars_reapply();
        C.wePaused = false;
        C.wasPaused = !afterLevelChange && g_isPaused(pc);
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
                fc::rawMouseKeep(g_hwnd);  // the engine may have removed it since the last frame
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
        tiles_follow(pc, C.world);
        g_stage = "reading the level's post-process volumes (frame)";
        scene_update();
        g_stage = "drawing the panel (frame)";
        static float shownFov, shownRoll, shownSpeed;
        if (C.fov != shownFov || C.roll != shownRoll || C.speed != shownSpeed) {
            shownFov = C.fov; shownRoll = C.roll; shownSpeed = C.speed;
            fc::panelRedraw();
        }
        g_paused = g_isPaused(pc);
        fc::panelUpdate(g_hwnd, true);
        g_stage = "on";
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx in the free camera's frame update (%s); switching it off", GetExceptionCode(), g_stage);
        g_stage = "switching off after an error";
        freecam_off("error in the frame update");  // puts view target, style, pause, HUD, widgets, tiles back
    }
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
    LRESULT res;
    if (freecam_input(h, msg, wp, lp, &res)) return res;
    return CallWindowProcW(g_orig, h, msg, wp, lp);
}

static DWORD WINAPI worker(void*) {
    load_settings();
    fc::pad::start();
    g_ok = find_code();
    panel_init();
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 44 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
