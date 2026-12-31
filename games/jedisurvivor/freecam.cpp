// F5 free camera for Star Wars Jedi: Survivor (Respawn's Unreal Engine 4.26): stand-in xinput1_3.dll.
// Works the way the Jedi: Fallen Order camera does; the shared code is fc_unreal_417.h's.
//
// Loaded as xinput1_3.dll next to the game's exe (the game imports that Windows DLL, and Windows looks in the exe's
// folder first). Every export jumps to the original (stubs from proxies/xinput1_3/, fc_proxy.h).
//
// How the camera works:
//   The game's camera manager works the view out in its own UpdateCamera (vtable slot 0x720) and leaves it in the engine's
//   CameraCachePrivate; the renderer, streaming and GetPlayerViewPoint all read it there (GetCameraCachePOV, slot 0x6F0).
//   The DLL lets UpdateCamera run, notes the game's view and puts its own in the cache. Before the next UpdateCamera, and
//   when the camera goes off, the game's view goes back in, so the game never sees ours as its previous one. While the game
//   is paused UpdateCamera doesn't run and the view is written once per frame. The view target is left alone.
// The per-frame part runs after the main loop's message pump (import hook on PeekMessageW).
//
// The exe is in EA's wrapper, which unpacks its code at start-up. So nothing in it is looked at before the game window
// exists, and the import slot is used by address (the wrapped exe's import table lists only the wrapper's DLL).
// All addresses were read from the unpacked code (build time 0x66DF3498, 115,516,704 bytes); the DLL checks the bytes of
// every fixed address and leaves the camera off if they don't match.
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

// ---- engine layout (read from the unpacked exe) ----
const int OFF_ENGINE_GAMEVIEWPORT = 0x7F0;        // UEngine.GameViewport
const int OFF_VIEWPORT_WORLD = 0x78;              // UGameViewportClient.World
const int OFF_VIEWPORT_GAMEINSTANCE = 0x80;       // UGameViewportClient.GameInstance
const int OFF_GAMEINSTANCE_LOCALPLAYERS = 0x38;   // UGameInstance.LocalPlayers (TArray)
const int OFF_PLAYER_PLAYERCONTROLLER = 0x30;     // UPlayer.PlayerController
const int OFF_LOCALPLAYER_VIEWPORTCLIENT = 0x70;  // ULocalPlayer.ViewportClient (sanity check == GameViewport)
const int OFF_PC_MYHUD = 0x2E0;                   // APlayerController.MyHUD
const int OFF_PC_CAMERAMANAGER = 0x2E8;           // APlayerController.PlayerCameraManager
const int OFF_CONTROLLER_PAWN = 0x280;            // AController.Pawn (K2_GetPawn, exe+0x133E340)
const int OFF_ACTOR_CINEMATIC = 0x88, OFF_ACTOR_SUBCINEMATICS = 0x8A;   // see "sound"
const int OFF_PCM_LOCKEDFOV = 0x26C;              // APlayerCameraManager.LockedFOV (GetFOVAngle exe+0x37DCB70)
const int OFF_PCM_FADEAMOUNT = 0x28C;             // .FadeAmount (SetManualCameraFade exe+0x37E3EC0)
const int OFF_PCM_FADEFLAGS = 0x3000;             // bitfield dword with bEnableFading = 0x4 (same function)
const u32 FADE_ENABLED = 0x4;
const int OFF_PCM_VIEWTARGET = 0x1160;            // .ViewTarget.Target
const int OFF_PCM_CAMERACACHE = 0x2060;           // .CameraCachePrivate (FCameraCacheEntry: TimeStamp, POV +0x10)
const int OFF_POV = 0x10;
const int SLOT_PCM_UPDATECAMERA = 0x720;          // vtable; the game's own exe+0x107EC80
const int OFF_POV_PPWEIGHT = 0x3C;                // FMinimalViewInfo.PostProcessBlendWeight
const int OFF_POV_PP = 0x40;                      // .PostProcessSettings
const int PP_BITS = 0x24;                         // bOverride_ bits: bytes 0..0x23
const int OFF_PP_BLENDABLES = 0x658;              // FPostProcessSettings.WeightedBlendables.Array {Weight, Object} x 16 bytes
const int OFF_HUD_FLAGS = 0x258;                  // AHUD.bShowHUD = bit 0x02 of this byte
const u8 HUD_SHOW_BIT = 0x02;
const int SLOT_CM_FINDVARIABLE = 0, SLOT_CV_GETFLOAT = 0;   // no panel row works through a console variable here
// FWindowsPlatformMisc::PumpMessages(bFromMainLoop): from the main loop it empties the queue with PeekMessageW(PM_REMOVE).
const u32 RVA_PUMPMESSAGES = 0x1FA7730, PUMPMESSAGES_SIZE = 0x2FB;
const u32 RVA_IAT_PEEKMESSAGE = 0x4C79458;        // import slot of user32!PeekMessageW

// Fixed addresses (RVAs) and the bytes expected there.
static const struct { const char* name; u32 rva; const char* bytes; } CHECKS[] = {
    {"ExecuteConsoleCommand", 0x361F580, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B FA 49 8B D8 48 8B D1 45 33 C0 48 8B 0D"},
    {"IsGamePaused", 0x3580F70, "48 83 EC 28 48 8B D1 41 B8 01 00 00 00 48 8B 0D"},  // +0xD: mov rcx,[GEngine]
    {"SetGamePaused", 0x358AA20, "40 53 48 83 EC 30 0F B6 DA 41 B8 01 00 00 00 48 8B D1 48 8B 0D"},
    {"the camera manager's UpdateCamera", 0x107EC80, "4C 8B DC 55 49 8D AB A8 F8 FF FF 48 81 EC 50 08 00 00"},
    {"GetCameraCachePOV (cache +0x2070)", 0x37DC3A0, "48 8D 81 70 20 00 00 C3"},
    {"GetFOVAngle (LockedFOV)", 0x37DCB70, "48 83 EC 28 F3 0F 10 81 6C 02 00 00"},
    {"SetManualCameraFade (fade flags)", 0x37E3EC0, "40 53 48 83 EC 20 8B 81 00 30 00 00 48 8B D9 41"},
    {"SetManualCameraFade (fade amount)", 0x37E3EDF, "F3 0F 11 89 8C 02 00 00"},
    {"FWindowsPlatformMisc::PumpMessages", 0x1FA7730, "48 8B C4 55 57 48 8D 68 A1 48 81 EC 88 00 00 00 48 89 58 10 0F B6 D9"},
    {"PumpMessages' PeekMessageW call", 0x1FA780B, "FF 15 47 1C CD 02"},
    {"post-process volume GetProperties", 0x3481B90, "48 89 5C 24 10 57 48 83 EC 20 48 83 B9 A0 FE FF"},
    {"the game's sound switch", 0xC345F0, "84 C9 74 07 33 C9"},
    {"sound: suspend", 0x3E55130, "44 0F B6 C1 45 33 C9 48 8B 0D 8A 7F C4 02 B2 01"},
    {"sound: wake up", 0x3E56070, "48 8B 0D 51 70 C4 02 45 33 C9 41 B0 01 33 D2"},
    {"sound: suspended or not", 0x3E88D79, "44 0F B6 CA 8B 15 D5 49 C1 02"},
    {"in a cutscene or not (AActor::IsInAnyCinematic)", 0x3A4CAB5, "F6 81 88 00 00 00 01 75 0E 80 B9 8A 00 00 00 00 77 05"},
    {"the controller's pawn", 0x133E340, "48 8B 81 80 02 00 00 C3"},
    {"cached draw distance settings", 0x39DB260, "48 8D 05 61 2B B3 02 C3"},
    {"r.StaticMeshLODDistanceScale read", 0x272B13F, "48 8B 05 F2 38 2A 04 F3"},
    {"streaming manager of a world", 0x38AFFB0, "48 8B 81 98 00 00 00 48 85 C0 75 29 48 8B"},
    {"streaming manager's area step", 0x389F8F0, "40 55 53 56 48 8D AC 24 20 FF FF FF 48 81 EC E0 01 00 00"},
    {"areas: always show", 0x3890610, "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 20 8B 5A 08 48 8D B9 38 03 00 00"},
    {"areas: no longer always show", 0x3897240, "48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B 32 48 8B F9 48 63 42 08"},
    {"areas: is a name in the set", 0x31C6640, "48 89 5C 24 08 48 89 74 24 10 4C 89 44 24 18 57 48 83 EC 20 8B 41 08 49 8B D8"},
    {"level piece of a definition", 0xBF4F10, "48 89 5C 24 08 48 89 7C 24 10 8B 41 08 49 8B D8 4C 8B DA"},
    {"distance to a portal", 0x38AD7F0, "48 8B C4 48 89 58 08 57 48 81 EC 90 00 00 00 0F 29 70 E8 48 8B D9 48 8B 89 10 03 00 00"},
    {"level piece's state", 0x3878B90, "48 8B 81 80 01 00 00 48 85 C0 74 18"},
};
const u32 RVA_EXEC = 0x361F580, RVA_ISPAUSED = 0x3580F70, RVA_SETPAUSED = 0x358AA20;

#include "fc_unreal.h"

static void** g_consoleManager;   // stays null: no panel row works through a console variable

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
    logf("code checks passed; GEngine global exe+0x%llx", (u64)((u8*)g_gengine - base));
    return true;
}

// ---- settings: %APPDATA%\viewpoint-freecam\JediSurvivor.ini (this game's) + the shared settings.ini ----
// Keys Open / Exit / Panel / Pause / Hud and the camera-on behaviour (pause, HUD, menus, previous look, panel) are
// shared (fc::K, common/viewpoint-freecam/fc_settings.h). Read when the game starts and each time the camera goes on.
static struct {
    float speed = 1000;
    int hideFades = 1;
    float detail = 4;
    int areas = 8;
    char prt[256] = "HighResShot 1";
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (1000 = 10 m/s). The mouse wheel changes it."},
    {"Camera", "HideFades", fc::ST_INT, &RS.hideFades, 0, "1 = the game's camera fades (e.g. to black) aren't drawn while the camera is on."},
    {"Camera", "DetailDistance", fc::ST_FLOAT, &RS.detail, 0, "How many times further away grass, small objects and detailed models are drawn. Lower it if the game\nruns slowly while the camera is on (1 = as in the game)."},
    {"Camera", "AreasAroundCamera", fc::ST_INT, &RS.areas, 0, "How many of the areas nearest to the camera are loaded in full, besides the game's own around the player.\nMore need more memory (0 = only the game's own)."},
    {"Commands", "PrintScreen", fc::ST_STR, RS.prt, sizeof RS.prt, "Console command run by Print Screen: a screenshot without menus, saved under %LOCALAPPDATA%\\SwGame\\Saved\\Screenshots\\ (HighResShot 2 = twice\nthe resolution). Works with the camera off too."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static const char* game_id() { return "JediSurvivor"; }
static void load_settings() { fc::loadSettings(game_id(), "Star Wars Jedi: Survivor", kSettings, kSettingCount); }

// ---- settings panel (Tab) ----
// Drawn and worked by the shared fc_panel.h; this supplies the rows. Rows: the camera itself, post-process overrides written into the view's
// FMinimalViewInfo.PostProcessSettings every frame. The settings' override bits are in its bytes 0..0x23, its size is 0x670.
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
    // Depth of field: the game's, Off (focal distance 0), or the panel's own focal distance + f-stop. It has no switch of
    // its own in this engine version: the row has the focal distance's place.
    {L"Depth of field", L"Depth of field", K_DOF, 0x4E4, 0x16, 0x10, 0, 1, false, 0, nullptr, 1},
    {L"Depth of field", L"Focal distance", K_PP, 0x4E4, 0x16, 0x10, 1, 1.1f, true, 1000, L"%.1f m", 0.01f},
    // offset, bit and default are the f-number's (fc_panel.h, BLUR_ROW)
    {L"Depth of field", fc::BLUR_ROW, K_BLUR, 0x348, 0x16, 0x20, 0.01f, fc::BLUR_STEP, true, fc::BLUR_FSTOP, L"%.2f", 1, nullptr, CV_SAME, fc::BLUR_MAX},
    {L"Picture", L"Exposure", K_PP, 0x35C, 0x0B, 0x08, NO_LO, 0.1f, false, 0, L"%+.2f", 1},
    {L"Picture", L"Contrast", K_VEC, 0x40, 0x00, 0x08, 0, 0.05f, false, 1, L"%.2f", 1},
    {L"Picture", L"Saturation", K_VEC, 0x30, 0x00, 0x04, 0, 0.05f, false, 1, L"%.2f", 1},
    {L"Picture", L"Temperature", K_PP, 0x28, 0x00, 0x01, 1, 100, false, 6500, L"%.0f K", 1},
    {L"Picture", L"Tint", K_PP, 0x2C, 0x00, 0x02, NO_LO, 0.05f, false, 0, L"%+.2f", 1},
    // defaults from FPostProcessSettings' constructor (exe+0x38A4B20)
    {L"Effects", L"Bloom", K_PP, 0x254, 0x06, 0x20, 0, 0.05f, false, 0.25f, L"%.2f", 1},
    {L"Effects", L"Vignette", K_PP, 0x448, 0x0C, 0x80, 0, 0.05f, false, 0.4f, L"%.2f", 1},
    {L"Effects", L"Chromatic aberration", K_PP, 0x24C, 0x06, 0x01, 0, 0.05f, false, 0.15f, L"%.2f", 1},
    {L"Effects", L"Grain", K_PP, 0x450, 0x0D, 0x01, 0, 0.05f, false, 0.25f, L"%.2f", 1},
};
const int NROWS = sizeof ROWS / sizeof ROWS[0];
const int R_SPEED = 0, R_LOOK = 1, R_FOV = 2, R_ROLL = 3, R_FREE = 4, R_PAUSE = 5, R_DOF = 6, R_FD = 7, R_BLUR = 8;
static_assert(ROWS[R_SPEED].kind == K_SPEED && ROWS[R_FOV].kind == K_FOV && ROWS[R_ROLL].kind == K_ROLL &&
              ROWS[R_FREE].kind == K_FREE &&
              ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_DOF].kind == K_DOF &&
              ROWS[R_FD].off == 0x4E4 && ROWS[R_BLUR].off == 0x348, "row indices");

constexpr LensField LENS[NLENS] = {{0x4E0, 0x17, 0x01}, {0x34C, 0x16, 0x40}, {0x340, 0x0A, 0x02}};   // fc_unreal_lens.h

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
// GetProperties: APostProcessVolume's, and that of a volume class of the game's own.
const int OFF_WORLD_PPVOLUMES = 0x610;   // UWorld.PostProcessVolumes (InsertPostProcessVolume exe+0x3A37BD0)
const u32 RVA_PPV_GETPROPS_A = 0x3481B90, RVA_PPV_GETPROPS_B = 0x15917F0;

// ---- hiding the UMG widgets (menus, HUD) ----
// They sit under the viewport's SGameLayerManager or its overlay: UGameViewportClient's weak pointers to both, each a
// pointer and its reference controller. SWidget::SetVisibility takes a TAttribute<EVisibility> by address:
// {u8 value, bool bIsSet at +1, empty getter delegate at +8}.
const int OFF_GVC_OVERLAY = 0x100, OFF_GVC_OVERLAYREF = 0x108;
const int OFF_GVC_LAYERMGR = 0x110, OFF_GVC_LAYERMGRREF = 0x118;
const int SLATE_SETVISIBILITY = 0x1D8;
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
static struct { int ready, total; bool lowMemory; } S;   // the areas around the camera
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
    d.game = L"Jedi: Survivor";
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
static bool view_hook(void* pcm) {
    // On the first screens the controller is there, but the menu's place isn't: the camera would start kilometres away from it.
    if (cache_time(pcm) <= 0) { logf("F5 ignored: the game's camera hasn't run yet"); return false; }
    return hook_pcm(pcm);
}
static void view_note(void* pcm) { g_updates = 0; take_game_view(pcm, true); }
static void view_take(void*, void*) {}
// While playing, the game asks Windows for raw mouse input only (RIDEV_NOLEGACY): then there are no wheel messages.
static bool wheel_only_raw() {
    RAWINPUTDEVICE regs[32];
    UINT count = 32;
    int got = (int)GetRegisteredRawInputDevices(regs, &count, sizeof(RAWINPUTDEVICE));
    for (int i = 0; i < got; i++)
        if (regs[i].usUsagePage == 1 && regs[i].usUsage == 2) return (regs[i].dwFlags & RIDEV_NOLEGACY) == RIDEV_NOLEGACY;
    return false;
}
// This engine reads raw mouse input in one go at the end of its message pump (GetRawInputBuffer) instead of from messages.
// The camera's frame comes just before that: it takes all of it first, so the game's camera doesn't turn along.
static void view_keep(void*, void*) {
    alignas(8) static u8 buf[0x4000];
    float notches = 0;
    for (int i = 0; i < 64; i++) {        // far more than a frame's worth
        UINT size = sizeof buf;
        UINT n = GetRawInputBuffer((RAWINPUT*)buf, &size, sizeof(RAWINPUTHEADER));
        if (!n || n == (UINT)-1) break;
        u8* p = buf;
        for (UINT k = 0; k < n; k++) {
            RAWINPUT* r = (RAWINPUT*)p;
            if (r->header.dwType == RIM_TYPEMOUSE) {
                const RAWMOUSE& m = r->data.mouse;
                if (C.looking && !(m.usFlags & MOUSE_MOVE_ABSOLUTE)) { C.dx += m.lLastX; C.dy += m.lLastY; }
                if (m.usButtonFlags & RI_MOUSE_WHEEL) notches += (float)(SHORT)m.usButtonData / WHEEL_DELTA;
            }
            p += (r->header.dwSize + 7) & ~7u;   // each entry starts at a multiple of 8
        }
    }
    if (notches && wheel_only_raw()) speed_notches(notches);
}
static void view_give_back(void*, void* pcm) { give_game_view(pcm); }
static void view_before_update(void* pcm) { give_game_view(pcm); }
static void view_after_update(void* pcm) {
    take_game_view(pcm);
    if (g_updates++ == 0) logf("the game's camera update ran (its view: %.0f %.0f %.0f), free camera's view written after it",
                               g_gameView.x, g_gameView.y, g_gameView.z);
}

static u8* rip_target(u32 rva) { u8* p = g_imageLo + rva; return p + 7 + *(int*)(p + 3); }

// ---- sound ----
// Pausing stops the world but not the sound (Wwise), so a cutscene's speech and music ran ahead of its picture. While the camera
// is on and the game paused in a cutscene, the sound is stopped with the switch the game itself uses when its window loses the
// focus. Anywhere else the place's sounds go on, and so does everything during a pause of the game's own (F5 from its pause menu).
// A cutscene: the sequence marks everyone and every camera it holds (bit 0 = the main sequence is a cinematic, count = parts of it
// that are). The player isn't in all of them, so the camera the game looks through counts as well.
const u32 RVA_SOUND = 0xC345F0, RVA_SOUND_SUSPEND = 0x3E55130, RVA_SOUND_STATE = 0x3E88D7C;
typedef void (*SoundSwitchFn)(bool off);
static struct { bool off, menu, told; int asked; } Q;   // off: stopped by us; menu: paused by the game before we came; told: logged

static bool in_cinematic(void* actor) {
    const u8* a = (const u8*)actor;
    return a && ((a[OFF_ACTOR_CINEMATIC] & 1) || a[OFF_ACTOR_SUBCINEMATICS]);
}
static bool sound_there() { return *(void**)rip_target(RVA_SOUND_SUSPEND + 7) != nullptr; }
static void sound_on() {
    if (!Q.off) return;
    Q.off = false;
    // with another window in front the sound is off anyway; the game turns it on when it gets the focus back
    if (sound_there() && GetForegroundWindow() == g_hwnd) ((SoundSwitchFn)(g_imageLo + RVA_SOUND))(false);
    logf("sound on again");
}
static void sound_frame(void* pc) {
    if (!is_paused(pc)) { Q.menu = Q.told = false; sound_on(); return; }
    if (Q.menu) return;
    bool player = in_cinematic(rd(pc, OFF_CONTROLLER_PAWN)), camera = in_cinematic(rd(C.pcm, OFF_PCM_VIEWTARGET));
    if (!Q.told) logf("paused %s (in a sequence: player %s, camera %s)", player || camera ? "in a cutscene" : "outside a cutscene, the sound goes on",
                      player ? "yes" : "no", camera ? "yes" : "no");
    Q.told = true;
    if (!player && !camera) { sound_on(); return; }
    if (!sound_there() || GetForegroundWindow() != g_hwnd) return;
    // the switch works a little later, on the sound's own thread; after Alt+Tab the game has turned the sound on itself
    if (Q.off && (*(int*)rip_target(RVA_SOUND_STATE) || ++Q.asked < 10)) return;
    if (!Q.off) logf("sound off");
    Q.off = true;
    Q.asked = 0;
    ((SoundSwitchFn)(g_imageLo + RVA_SOUND))(true);
}

// ---- areas around the camera ----
// A planet is cut into named areas, each a list of pieces (sublevels), with low-detail "vista" pieces standing in for the ones
// that aren't loaded. The game picks areas by the player's distance to the portals between them. Its streaming manager also has
// a set of areas to show whatever the player's place: it loads their pieces and takes the vistas away once all are there. The
// camera puts the areas nearest to it in that set, and takes out only what it has put in.
// Areas and pieces can be freed by the game between frames, so only names are kept: each step starts from the world.
const u32 RVA_MANAGER = 0x38AFFB0, RVA_AREAS_ADD = 0x3890610, RVA_AREAS_REMOVE = 0x3897240, RVA_AREAS_FIND = 0x31C6640;
const u32 RVA_PIECE_FIND = 0xBF4F10, RVA_PORTAL_DISTANCE = 0x38AD7F0, RVA_PIECE_STATE = 0x3878B90;
const int OFF_MGR_PIECEMAP = 0x38, OFF_MGR_ROOT = 0x100, OFF_MGR_PORTALS = 0x1D0, OFF_MGR_STATE = 0x1F0, OFF_MGR_SHOWN = 0x338;
const int OFF_PIECE_DEF = 0x28, OFF_DEF_AREAS = 0x50, OFF_DEF_LIGHTING = 0xC8;
const int OFF_PORTAL_AREAS = 0x250, OFF_PORTAL_BOX = 0x310;   // the areas in front of it and behind it
const int ST_FAILED = 3, ST_LOADED = 7, ST_HIDDEN = 11;       // RsStreamingState_*; 12 = visible
struct Arr { u8* data; int num, max; };
struct AreaPiece { u8 a[0x70]; void* def; };
struct Area { u64 name; Arr pieces; u8 rest[0x40]; };
static_assert(sizeof(AreaPiece) == 0x78 && sizeof(Area) == 0x58, "layouts read from the exe");
typedef void* (*ManagerFn)(void* world);
typedef void (*AreaNamesFn)(void* mgr, const Arr* names);
typedef void (*SetFindFn)(void* set, int* index, u64 key);
typedef float (*PortalDistanceFn)(void* portal, const float* pos);
typedef int (*PieceStateFn)(void* piece);

const int LOAD_AT_ONCE = 2;
const u64 GIVE_UP_MS = 30000;              // an area still not there after this long no longer holds the next ones up
const int KEEP_EXTRA = 2;                  // an area is let go only when it is this many places too far down the list
const int MAX_AREAS = 1024;
const u64 KEEP_FREE = 1000ull << 20;       // nothing more is loaded with less than this free
static u64 free_memory() {
    MEMORYSTATUSEX m = {sizeof m};
    GlobalMemoryStatusEx(&m);
    return m.ullAvailPhys < m.ullAvailPageFile ? m.ullAvailPhys : m.ullAvailPageFile;
}
static u64 (*g_memory)() = free_memory;    // the offline test puts its own here
static struct { struct { u64 name, since; bool late; } ours[MAX_AREAS]; int n, frame; void* mgr; bool broken; } A;   // ours: names we put in the game's set

static bool in_shown_set(void* mgr, u64 name) {
    int i = -1;
    ((SetFindFn)(g_imageLo + RVA_AREAS_FIND))((u8*)mgr + OFF_MGR_SHOWN, &i, name);
    return i != -1;
}
static int ours_at(u64 name) {
    for (int i = 0; i < A.n; i++) if (A.ours[i].name == name) return i;
    return -1;
}
static void area_add(void* mgr, u64 name) {
    Arr a = {(u8*)&name, 1, 1};
    ((AreaNamesFn)(g_imageLo + RVA_AREAS_ADD))(mgr, &a);
    A.ours[A.n++] = {name, GetTickCount64(), false};
}
static void area_remove(void* mgr, int i) {
    u64 name = A.ours[i].name;
    A.ours[i] = A.ours[--A.n];
    Arr a = {(u8*)&name, 1, 1};
    ((AreaNamesFn)(g_imageLo + RVA_AREAS_REMOVE))(mgr, &a);
}
// log: say what is still missing
static bool area_ready(void* mgr, const Area* area, bool log = false) {
    for (int i = 0; i < area->pieces.num; i++) {
        u8* def = (u8*)((AreaPiece*)area->pieces.data)[i].def;
        if (!def) continue;
        int at = -1;
        ((SetFindFn)(g_imageLo + RVA_PIECE_FIND))((u8*)mgr + OFF_MGR_PIECEMAP, &at, (u64)def);
        void* piece = at < 0 ? nullptr : *(void**)(*(u8**)((u8*)mgr + OFF_MGR_PIECEMAP) + at * 0x18 + 8);
        // lighting pieces of an area the player isn't in stay loaded without being shown
        int state = piece ? ((PieceStateFn)(g_imageLo + RVA_PIECE_STATE))(piece) : -1;
        bool lighting = def[OFF_DEF_LIGHTING] || def[OFF_DEF_LIGHTING + 1];
        if (state == ST_FAILED || state >= (lighting ? ST_LOADED : ST_HIDDEN)) continue;
        if (log) logf("areas: area %llx not ready after %d s: piece %d of %d is in state %d%s", area->name, (int)(GIVE_UP_MS / 1000), i + 1,
                      area->pieces.num, state, lighting ? " (lighting)" : "");
        return false;
    }
    return true;
}

struct Near { const Area* area; float d; };
// The areas of the level that have a portal, nearest to the camera first.
static int areas_ranked(void* mgr, Near* out) {
    void* root = rd(mgr, OFF_MGR_ROOT);
    u8* def = root ? (u8*)rd(root, OFF_PIECE_DEF) : nullptr;
    if (!def) return 0;
    Arr *all = (Arr*)(def + OFF_DEF_AREAS), *portals = (Arr*)((u8*)mgr + OFF_MGR_PORTALS);
    int n = 0;
    for (int i = 0; i < all->num && n < MAX_AREAS; i++)
        if (((Area*)all->data)[i].name) out[n++] = {(Area*)all->data + i, 1e30f};
    const float pos[3] = {C.x, C.y, C.z};
    for (int i = 0; i < portals->num; i++) {
        void* p = ((void**)portals->data)[i];
        if (!p || !rd(p, OFF_PORTAL_BOX)) continue;
        float d = ((PortalDistanceFn)(g_imageLo + RVA_PORTAL_DISTANCE))(p, pos);
        const u64* side = (u64*)((u8*)p + OFF_PORTAL_AREAS);
        for (int k = 0; k < n; k++)
            if ((out[k].area->name == side[0] || out[k].area->name == side[1]) && d < out[k].d) out[k].d = d;
    }
    int m = 0;
    for (int i = 0; i < n; i++) {
        Near v = out[i];
        if (v.d >= 1e30f) continue;
        int k = m++;
        for (; k > 0 && out[k - 1].d > v.d; k--) out[k] = out[k - 1];
        out[k] = v;
    }
    return m;
}

static void areas_step() {
    void* mgr = C.world ? ((ManagerFn)(g_imageLo + RVA_MANAGER))(C.world) : nullptr;
    if (!mgr || *(int*)((u8*)mgr + OFF_MGR_STATE) != 1) return;
    if (mgr != A.mgr) { A.mgr = mgr; A.n = 0; }   // a new level's: nothing of ours in it
    static Near list[MAX_AREAS];
    int n = areas_ranked(mgr, list), want = RS.areas < n ? RS.areas : n;
    for (int i = A.n - 1; i >= 0; i--) {
        int at = 0;
        while (at < n && list[at].area->name != A.ours[i].name) at++;
        if (at >= want + KEEP_EXTRA || at == n) area_remove(mgr, i);
    }
    int ready = 0, loading = 0, missing = 0;
    for (int i = 0; i < want; i++) {
        if (area_ready(mgr, list[i].area)) { ready++; continue; }
        int o = ours_at(list[i].area->name);
        if (o < 0) { missing++; continue; }
        if (GetTickCount64() - A.ours[o].since < GIVE_UP_MS) loading++;
        else if (!A.ours[o].late) { A.ours[o].late = true; area_ready(mgr, list[i].area, true); }
    }
    bool low = missing && g_memory() < KEEP_FREE;
    for (int i = 0; i < want && !low && loading < LOAD_AT_ONCE; i++) {
        u64 name = list[i].area->name;
        if (ours_at(name) >= 0 || in_shown_set(mgr, name)) continue;
        loading += !area_ready(mgr, list[i].area);
        area_add(mgr, name);
    }
    if (ready != S.ready || want != S.total || low != S.lowMemory) {
        logf("areas: %d of the %d nearest loaded (%d in the level, %d kept by the camera)%s", ready, want, n, A.n, low ? ", low memory" : "");
        S = {ready, want, low};
        fc::panelRedraw();
    }
}
// Every few frames while the camera is on, whether the game is paused or not. A fault here only stops the loading.
static void areas_frame() {
    if (A.broken || RS.areas <= 0 || A.frame++ % 10) return;
    __try { areas_step(); }
    __except (ex_filter(GetExceptionCode())) { A.broken = true; logf("exception 0x%08lx choosing areas: no more are loaded", GetExceptionCode()); }
}
static void areas_release(bool sameWorld) {
    if (sameWorld && A.n && ((ManagerFn)(g_imageLo + RVA_MANAGER))(C.world) == A.mgr) {
        logf("areas: %d given back", A.n);
        while (A.n) area_remove(A.mgr, A.n - 1);
    }
    A.n = 0;
    A.mgr = nullptr;
    S = {};
}

// ---- detail further away ----
// The engine keeps the draw distance settings in one block. Written straight into it: console commands would keep the game's own
// graphics options from changing it later. The last four values are the field of view scales; with "scales merged" set they also
// move the distance at which groups of models are swapped for one simple merged model.
struct DrawDistance { float view, viewSq; int scalesMerged; float meshLod, unused, minAngle, minScale, maxAngle, maxScale; };
const u32 RVA_SCALABILITY = 0x39DB260;    // lea rax,[block]; ret
const int OFF_SCALABILITY_DRAWDISTANCE = 0x18;
const u32 RVA_MESHLOD_LOAD = 0x272B13F;   // mov rax,[data of r.StaticMeshLODDistanceScale]: {game thread, render thread}
static struct { bool on; DrawDistance game, ours; float gameMeshLod; } D;

static void detail_on() {
    if (!(RS.detail > 0) || RS.detail == 1) return;
    DrawDistance* now = (DrawDistance*)(rip_target(RVA_SCALABILITY) + OFF_SCALABILITY_DRAWDISTANCE);
    float* lod = *(float**)rip_target(RVA_MESHLOD_LOAD);
    if (!lod || (D.on && !memcmp(now, &D.ours, sizeof *now))) return;
    D.game = D.ours = *now;   // first time, or the engine has filled it in again after a settings change
    D.ours.view *= RS.detail;
    D.ours.viewSq = D.ours.view * D.ours.view;
    D.ours.scalesMerged = 1;
    D.ours.minScale *= RS.detail;
    D.ours.maxScale *= RS.detail;
    *now = D.ours;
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

// ---- opening, flying, closing (fc_unreal_fly.h) ----
const bool PAUSE_AFTER_LEVEL_CHANGE = true;
const int STATUS_LINES = 1;   // Areas loaded

static void game_opening(void* pc, u8*) {
    fades_opening();
    Q.menu = is_paused(pc);
    Q.told = false;
    S = {};
    A.frame = 0;
    A.broken = false;
}
static void game_frame(void*) {}
static void game_after_view(void* pc) {
    sound_frame(pc);
    detail_on();
    areas_frame();
}
static void game_closing(void* vp, void*, bool here) {
    sound_on();
    detail_off();
    if (here) fade_unhide(C.pcm);
    areas_release(vp && rd(vp, OFF_VIEWPORT_WORLD) == C.world);   // before unpausing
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
                fc::pad::unreal::start(h, 17, 0x18);   // OnControllerAnalog's place, the handler's offset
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 3 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
