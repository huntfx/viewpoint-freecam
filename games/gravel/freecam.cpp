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
const int g_slotSetViewTarget = 0xB48;            // SetViewTargetWithBlend, APlayerController vtable (exec thunk's call at exe+0x1E7E010)
const int SLOT_PCM_UPDATECAMERA = 0x630;          // APlayerCameraManager vtable (body exe+0x17859F0)
const int SLOT_PCM_SETVIEWTARGET = 0x6E0;         // APlayerCameraManager vtable (body exe+0x1782A90; InitializeFor calls it)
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
static_assert(ROWS[R_SPEED].kind == K_SPEED && ROWS[R_FOV].kind == K_FOV && ROWS[R_ROLL].kind == K_ROLL &&
              ROWS[R_FREE].kind == K_FREE &&
              ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_DOF].kind == K_DOF &&
              ROWS[R_FD].off == 0x438 && ROWS[R_BLUR].off == 0x430, "row indices");

// fc_unreal_lens.h: sensor width only, 4.17 has neither a lowest f-number nor a shutter speed (bit: exe+0x17C8B30)
constexpr LensField LENS[NLENS] = {{0x434, 0x0F, 0x20}, {}, {}};

static struct {
    bool set[NROWS];      // changed here (post-process / console rows; cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    bool cvarSent[NROWS]; // console variable changed during this F5 session (set back at F5 off)
    float cvarOrig[NROWS];// its console value before this session's first change (what F5 off puts back)
    bool cvarMissingLogged[NROWS];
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
const int OFF_WORLD_PPVOLUMES = 0;   // not known, looked for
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
typedef u32 VisValue;

#include "fc_unreal_417.h"
#include "fc_unreal_target.h"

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

// ---- World Composition tiles ----
// Gravel's tracks are World Composition worlds (Maps/tracks/<Track>/<Track>_Heightmap/..._xNN_yNN + ...LOD tiles).
// The engine picks tiles by each local player's GetPlayerViewPoint (controller vtable 0x6C0 = the camera cache the
// free camera writes), but UWorld::Tick only does so while the game isn't paused. So while the camera is on and the
// game paused, the DLL runs the same update itself each frame (+ UpdateLevelStreaming to load / show them), and at
// F5 off puts the game camera's view back into the cache and flushes the streaming before unpausing, so the car has
// its ground again. FlushLevelStreamingType (UWorld +0x948) is set to Full around the last update so the
// TilesStreamingTimeThreshold cool-down (UWorldComposition +0x70) doesn't skip tiles changed a moment ago.
static bool g_streamed;   // tiles moved to the free camera (loaded again around the car at switch-off)

static void tiles_follow(void* pc, void* world) {
    static void* loggedWorld;
    void* wc = rd(world, OFF_WORLD_WORLDCOMPOSITION);
    if (!wc) return;
    if (world != loggedWorld) {
        loggedWorld = world;
        logf("World Composition %p in this level (tile cool-down %.2f s)", wc, *(float*)((u8*)wc + OFF_WC_STREAMINGTHRESHOLD));
    }
    if (!g_isPaused(pc)) { g_streamed = true; return; }  // the engine streams around the camera itself
    if (!RS.streamTiles) return;
    if (!g_streamed) logf("loading the tiles around the free camera");
    g_streamed = true;
    g_stage = "updating World Composition (frame)";
    g_wcUpdate(wc);
    g_stage = "updating level streaming (frame)";
    g_updateStreaming(world);
}

static void tiles_back(void* pc, void* pcm, void* world) {
    if (!g_streamed) return;
    g_streamed = false;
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

// ---- opening, flying, closing (fc_unreal_fly.h) ----
// Paused after a level change too: unpaused, the engine streams the track around the free camera and can take the ground away
// from under the car.
const bool PAUSE_AFTER_LEVEL_CHANGE = true;
const int STATUS_LINES = 0;

static bool view_hook(void* pcm) { hook_svt(pcm); hook_pcm(pcm); return true; }
static void view_before_update(void*) {}
static void view_after_update(void*) {}

static void game_opening(void*, u8* pov) {
    g_streamed = false;
    pp_snapshot(pov, true);
    fades_opening();
    cvars_reapply();
}
static void game_frame(void*) {}
static void game_after_view(void* pc) { tiles_follow(pc, C.world); }
static void game_closing(void*, void* pc, bool here) {
    if (!here) { g_streamed = false; return; }
    fade_unhide(C.pcm);
    cvars_restore();
    tiles_back(pc, C.pcm, C.world);
}

#include "fc_unreal_fly.h"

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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 48 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
