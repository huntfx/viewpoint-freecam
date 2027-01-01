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
const int OFF_CONTROLLER_PAWN = 0x390;            // AController.Pawn (K2_GetPawn, exe+0x70F520)
const int OFF_ACTOR_CINEMATIC = 0xB6, OFF_ACTOR_SUBCINEMATICS = 0xB8;   // see fc_unreal_sound.h
const u8 CINEMATIC_BIT = 0x80;
const int OFF_PCM_LOCKEDFOV = 0x37C;              // APlayerCameraManager.LockedFOV (GetFOVAngle exe+0x1C5E250)
const int OFF_PCM_FADEAMOUNT = 0x39C;             // .FadeAmount (SetManualCameraFade exe+0x1C6BF50)
const int OFF_PCM_FADEFLAGS = 0x25B0;             // bitfield dword with bEnableFading = 0x4 (same function)
const u32 FADE_ENABLED = 0x4;
const int OFF_PCM_VIEWTARGET = 0xEC0;             // .ViewTarget.Target
const int OFF_PCM_CAMERACACHE = 0x19E0;           // .CameraCachePrivate (FCameraCacheEntry: TimeStamp, POV +0x10)
const int OFF_POV = 0x10;
const int SLOT_PCM_UPDATECAMERA = 0x6A8;          // vtable; ARsCameraManager's exe+0x61F330, the engine's exe+0x1C70010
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
    {"the game's sound switch", 0x533BF0, "84 C9 74 07 33 C9 E9 E5 D0 C2 01 E9 D0 DD C2 01"},
    {"sound: suspend", 0x2160CE0, "44 0F B6 C1 45 33 C9 48 8B 0D 6A 16 83 01 B2 01"},
    {"sound: suspended or not", 0x21A875B, "0F B6 15 54 B1 7E 01 3A CA"},
    {"in a cutscene or not (AActor::IsInAnyCinematic)", 0x1E4E5F5, "80 B9 B6 00 00 00 00 7C 0E 80 B9 B8 00 00 00 00 77 05"},
    {"the controller's pawn", 0x70F520, "48 8B 81 90 03 00 00 C3"},
    {"FName(text)", 0xC0CF50, "40 53 48 83 EC 30 48 8B D9 48 85 D2 74 21 45 8B C8"},
};
const u32 RVA_CONSOLEMANAGER_LOAD = 0x1CCB600;  // mov rcx,[rip+disp32] (IConsoleManager::Singleton)
const u32 RVA_EXEC = 0x1AB3FB0, RVA_ISPAUSED = 0x1A3C5C0, RVA_SETPAUSED = 0x1A44150;

#include "fc_unreal.h"

static void** g_consoleManager;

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

// ---- settings panel (Tab) ----
// Drawn and worked by the shared fc_panel.h; this supplies the rows. Rows: the camera itself, post-process overrides written into the view's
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
static struct { u64 name; int frame, ready, total; bool lowMemory; } S;   // distant scenery; name: FName of our references
static_assert(ROWS[R_SPEED].kind == K_SPEED && ROWS[R_FOV].kind == K_FOV && ROWS[R_ROLL].kind == K_ROLL &&
              ROWS[R_FREE].kind == K_FREE &&
              ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_DOF].kind == K_DOF &&
              ROWS[R_FD].off == 0x45C && ROWS[R_BLUR].off == 0x310, "row indices");

// fc_unreal_lens.h; the renderer's use of them: brightness exe+0x11FDC1D, sensor width exe+0x11FDF4A
constexpr LensField LENS[NLENS] = {{0x458, 0x18, 0x10}, {0x314, 0x18, 0x04}, {0x308, 0x11, 0x02}};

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
// GetProperties of the engine's two volume classes in this exe: APostProcessVolume exe+0x1C60AB0 (interface at actor
// +0x398) and UPostProcessComponent exe+0x1957DC0 (interface +0x2C8). Props struct: Settings* +0, Priority +8,
// BlendRadius +0xC, BlendWeight +0x10, bIsEnabled +0x14, bIsUnbound +0x15, and in this game one more dword at +0x18.
const int OFF_WORLD_PPVOLUMES = 0;   // not known, looked for
const u32 RVA_PPV_GETPROPS_A = 0x1C60AB0, RVA_PPV_GETPROPS_B = 0x1957DC0;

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
typedef u8 VisValue;

#include "fc_unreal_417.h"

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

// The game's own post-process back into the view (before its next camera update, and when the camera goes off).
static void pp_restore(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    *(float*)(pov + OFF_POV_PPWEIGHT) = P.snapW;
    memcpy(pp, P.snapBits, PP_BITS);
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], pp_size(i));
    lens_restore(pp);
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    if (a->data && a->num == P.snapBlendN) for (int i = 0; i < a->num; i++) a->data[i].w = P.snapBlend[i];
}

// ---- the panel (fc_panel.h) ----
// Areas loaded, and with KeepLook=0 a line saying so (statusMax, set when the camera goes on).
static int panel_status(fc::PanelLine* o, int max) {
    int n = 0;
    if (n < max) {
        o[n].name = L"Areas loaded";
        swprintf(o[n].value, 80, S.lowMemory ? L"%d of %d (low memory)" : L"%d of %d", S.ready, S.total);
        o[n++].color = fc::col::status;
    }
    if (n < max) {
        o[n].name = L"Game's look";
        wcscpy_s(o[n].value, L"ignored (KeepLook=0)");
        o[n++].color = fc::col::status;
    }
    return n;
}
static void panel_init() {
    static const wchar_t *names[NROWS], *cats[NROWS];
    for (int i = 0; i < NROWS; i++) { names[i] = ROWS[i].name; cats[i] = ROWS[i].cat; }
    fc::PanelDef& d = fc::P.def;
    d.game = L"Jedi: Fallen Order";
    d.rows = NROWS; d.rowName = names; d.rowCat = cats;
    d.text = row_text; d.change = row_change; d.reset = row_reset; d.edited = row_edited;
    d.view = panel_view; d.status = panel_status; d.statusMax = 1;
    d.paused = [] { return g_paused; }; d.togglePause = toggle_pause;
    d.pauseRow = R_PAUSE; d.lookRow = R_LOOK;
}

// ---- holding the view (fc_unreal_fly.h) ----
// In the camera cache only, where the renderer, streaming and the game read it. Around the game's camera update (upd_hook,
// fc_unreal_417.h) its own view and post-process go back in, so it never sees ours as its previous one.
const int VIEWS[] = {OFF_PCM_CAMERACACHE + OFF_POV};
static MinimalView g_gameView;   // the game's own as of its last camera update
static int g_updates;            // game camera updates seen since the camera went on
static u8* cache_pov(void* pcm) { return (u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV; }

// The game's view and post-process, as its camera update left them.
static void take_game_view(void* pcm, bool log = false) {
    memcpy(&g_gameView, cache_pov(pcm), sizeof g_gameView);
    pp_snapshot(cache_pov(pcm), log);
}
static void give_game_view(void* pcm) {
    memcpy(cache_pov(pcm), &g_gameView, sizeof g_gameView);
    pp_restore(cache_pov(pcm));
}
static bool view_hook(void* pcm) { return hook_pcm(pcm); }
static void view_note(void* pcm) { g_updates = 0; take_game_view(pcm, true); }
static void view_take(void*, void*) {}
static void view_keep(void*, void*) {}
static void view_give_back(void*, void* pcm) { give_game_view(pcm); }
static void view_before_update(void* pcm) { give_game_view(pcm); }
static void view_after_update(void* pcm) {
    take_game_view(pcm);
    if (g_updates++ == 0) logf("the game's camera update ran (its view: %.0f %.0f %.0f), free camera's view written after it",
                               g_gameView.x, g_gameView.y, g_gameView.z);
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

// ---- sound ----
const u32 RVA_SOUND = 0x533BF0, RVA_SOUND_SUSPEND = 0x2160CE0, RVA_SOUND_STATE = 0x21A875B;
#include "fc_unreal_sound.h"

// ---- opening, flying, closing (fc_unreal_fly.h) ----
const bool PAUSE_AFTER_LEVEL_CHANGE = true;
const int STATUS_LINES = 1;   // Areas loaded

static void game_opening(void* pc, u8*) {
    fades_opening();
    sound_opening(pc);
    cvars_reapply();
}
static void game_frame(void*) {}
static void game_after_view(void* pc) {
    sound_frame(pc);
    detail_on();
    scenery_frame();
}
static void game_closing(void* vp, void*, bool here) {
    sound_on();
    detail_off();
    if (here) { fade_unhide(C.pcm); cvars_restore(); }
    if (vp && rd(vp, OFF_VIEWPORT_WORLD) == C.world) scenery_release();   // before unpausing
    S.ready = S.total = 0;
}

#include "fc_unreal_fly.h"

static bool hook_peek() {
    void** slot = (void**)(g_imageLo + RVA_IAT_PEEKMESSAGE);
    if (!*slot || !fc::moduleAt(*slot)) { logf("PeekMessageW's import slot holds %p, not a function: camera not started", *slot); return false; }
    g_realPeek = (PeekMessageWFn)*slot;
    bool ok = fc::replacePointer(slot, (void*)peek_hook);
    logf("PeekMessageW import (%s) %s", fc::Where((void*)g_realPeek).text, ok ? "hooked" : "NOT hooked");
    return ok;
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

static DWORD WINAPI worker(void*) {
    panel_init();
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 21 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
