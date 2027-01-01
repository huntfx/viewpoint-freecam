// F5 free camera (with pause from its panel) for Redout 2 and Redout 1: stand-in xinput1_3.dll.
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
//   ExecuteConsoleCommand(GameViewport, "<command>", PC)   (Pause, HighResShot)
// The engine's offsets and code patterns, identical in Redout 1 and 2, are in fc_unreal_426_engine.h.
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

#include "fc_unreal_426_engine.h"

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
    char prt[256] = "HighResShot 1";
} RS;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &RS.speed, 0, "Flying speed at the start, in cm per second (3000 = 30 m/s). The mouse wheel changes it."},
    {"Commands", "PrintScreen", fc::ST_STR, RS.prt, sizeof RS.prt, "Console command run by Print Screen: a screenshot, saved under %LOCALAPPDATA%\\Redout2 (Redout 1: \\redout)\\Saved\\Screenshots\\\n(HighResShot 2 = twice the resolution). Works with the camera off too."},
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
static void load_settings() {   // called once
    fc::gameDefault(&fc::K.freeRotation, "1");
    fc::loadSettings(game_id(), strcmp(game_id(), "Redout2") == 0 ? "Redout 2" : "Redout", kSettings, kSettingCount);
}

// ---- window hook ----

// ---- free camera (F5, since 2026-12-21) ----
// The game's own controller stays in charge (the engine's own debug camera swaps it, which crashed the game,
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
// Redout 2 (exe name Redout2-*.exe)? Redout 1 has the same engine and the same core camera code, but no
// photo mode and none of Redout 2's game classes, so the Redout 2-only parts (fixed exe addresses) stay off.
static bool g_r2;

void fx_init(u8* base);
static bool find_freecam_code() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* exeName = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe;
    g_r2 = _wcsnicmp(exeName, L"Redout2", 7) == 0;
    logf("game: %ls (%s)", exeName, g_r2 ? "Redout 2" : "not Redout 2: photo-mode rows and race-camera watch off");
    bool ok = find_camera_code();
    fx_init(g_imageLo);
    return ok;
}

// The game's own view-target changes run, and the free camera takes the view back straight away (svt_hook in
// fc_unreal_426.h). Taking it back once a frame wasn't enough: before a race the intro camera is set again every frame.
// APlayerController::SetViewTarget calls [vtable+0x768] on its PlayerCameraManager (Redout 2 0x1436D12E1, Redout 1
// 0x142FEC9F1; engine body Redout 2 0x14369E1D0).
// Don't swallow the game's call instead: Redout 2's camera manager class (AT4CameraManager) does its
// own bookkeeping in SetViewTarget (exe+0x17976E0): it works out the ship behind the target and moves its ship
// bindings (weak ship pointer +0x2A7C, the ship's OnExploded / OnDeathBy... / OnChassisHit events) to it.
// Without it, a restart crashed on the camera manager's null `CameraRoot` component (+0x2A88).

// Redout 2's race camera manager class AT4CameraManager (vtable in the current exe) and its CameraRoot field.
const u64 AT4_PCM_VTABLE = 0x47FE1B0;
const int OFF_AT4_CAMERAROOT = 0x2A88;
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
const int OFF_COMP_WORLD = 0xA8;         // UActorComponent.WorldPrivate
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
const RowKind K_KL = K_OWN, K_KLI = RowKind(K_OWN + 1), K_MB = RowKind(K_OWN + 2), K_MBS = RowKind(K_OWN + 3);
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
    // One row for f-number and sensor width (fc_panel.h, BLUR_ROW). Offset, bit and default are the f-number's.
    {L"Depth of field", fc::BLUR_ROW, K_BLUR, 0x308, 0x16, 0x10, 0.01f, fc::BLUR_MAX, fc::BLUR_STEP, fc::BLUR_FSTOP, L"%.2f", true},
    // Exposure: 1, from r.DefaultFeature.AutoExposure.Bias (neither game's config changes it).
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
    // build 6: photo mode's own effects (not post-process fields; see "kinetic lines and motion blur" above).
    // Start values when switched on: photo mode's default is 0 for both sliders, which shows nothing.
    {L"Effects", L"Kinetic lines", K_KL, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Effects", L"Kinetic intensity", K_KLI, 0, 0, 0, 0, 1, 0.05f, 0.5f, L"%.2f"},
    {L"Motion blur", L"Motion blur", K_MB, 0, 0, 0, 0, 1, 1, 0, nullptr},
    {L"Motion blur", L"Shutter speed", K_MBS, 0, 0, 0, 0, 100, 0.05f, 1, L"%.2f"},
};
const int R_LOOK = 1, R_PAUSE = 5, R_DOF = 6, R_AF = 7, R_FD = 8, R_BLUR = 9, R_CA = 18, R_CAO = 19, R_KL = 21, R_KLI = 22, R_MB = 23, R_MBS = 24;
const int NROWS = sizeof ROWS / sizeof ROWS[0];
static_assert(ROWS[R_LOOK].kind == K_LOOK && ROWS[R_PAUSE].kind == K_PAUSE && ROWS[R_FD].off == 0x484 && ROWS[R_FD].kind == K_PP && ROWS[R_DOF].kind == K_DOF && ROWS[R_AF].kind == K_AF && ROWS[R_BLUR].kind == K_BLUR &&
              ROWS[R_CA].off == 0x214 && ROWS[R_CAO].off == 0x218 && ROWS[R_KL].kind == K_KL && ROWS[R_KLI].kind == K_KLI && ROWS[R_MB].kind == K_MB &&
              ROWS[R_MBS].kind == K_MBS, "row indices");

#include "fc_unreal_426.h"

static bool is_fx_row(int i) { return ROWS[i].kind >= K_KL; }
// Rows left out of the panel: photo mode's effects where they can't work at all (Redout 1 has no photo mode,
// or the exe's functions don't match). In Redout 2 outside races they stay, but can't be used (row_off).
static bool row_shown(int i) { return !(is_fx_row(i) && !FX.ok); }

static float own_row_start(int i) { return ROWS[i].def; }
// Rows that can't do anything right now (fc_panel.h, PanelDef::off): photo mode's effects outside a race, the
// autofocus without a ship, the aberration's offset without aberration.
static bool row_off(int i) {
    if (is_fx_row(i)) return !FX.avail;
    if (ROWS[i].kind == K_AF) return !AF.avail;
    if (i == R_CAO) return row_value(R_CA) <= 0;
    return false;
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

static bool keep_blendable(void* pc, void* obj) { return photo_blendable(pc, obj); }
static bool own_rows_need_weight() { return FX.avail && P.set[R_KL] && P.val[R_KL] != 0; }   // the kinetic lines' blendable

static void write_blendables(u8* pp) {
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
    if (FX.avail != was) fc::panelRedraw();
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
static void fx_update_safe(void* pc) {
    af_update_safe(pc);
    static int fails;
    __try { fx_update(pc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        FX.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in kinetic lines / motion blur", GetExceptionCode());
    }
}

static void own_row_changed(int i) {
    // changing a slider switches its effect on
    if (i == R_KLI) switch_on(R_KL);
    if (i == R_MBS) switch_on(R_MB);
}

// ---- hiding Redout 1's race HUD (build 50) ----
// Speed, health and so on aren't on-screen widgets there. The ship has a component that draws them into an atlas
// and blends that over the picture with a post-process material (/Game/Materials/00_PostProcess/HUD/Post_HUD_*);
// the opponent markers (Post_Pursuit_*) are a second component of the same kind. Each owns a post-process component
// whose first blendable's weight shows / hides it (0x141163ED0 and 0x141163E20 set it). The components' updates set
// that weight again every frame, so it can't just be written: both have a flag, set by the game when it takes them
// down, that makes their update and weight functions return at once. F5 sets that flag and weight 0. F5 off clears
// it; the next update then sets the right weight.
// Redout 2's ship HUD is part of its on-screen widgets (T4GameHUDWidget.ShipHUDWidget), hidden above.
// Classes are recognised by their vtable in Redout 1's exe; in another build of it nothing is touched.
struct ShipHudPart {
    const char* name;
    int offPawn;    // component pointer in the ship (reflection: RaceHUD, OpponentsIndicatorComponent)
    u64 vtable;     // exe offset
    int offOff;     // the "taken down" flag
    int offBuilt;   // its widgets and materials exist
    int offPP;      // its UPostProcessComponent
    void* comp;     // hidden by us (null = none)
    float weight;   // what it had
} g_shipHud[] = {
    {"race HUD", 0x7F0, 0x3E252D0, 0x12C, 0x164, 0x130},
    {"opponent markers", 0x7F8, 0x3E25708, 0x158, 0x0C9, 0x160},
};
const int OFF_PPC_SETTINGS = 0x200;       // UPostProcessComponent.Settings
const u64 RACING_HUD_VTABLE = 0x3E31350;  // ARacingHUD
const int OFF_RACINGHUD_WEIGHT = 0x338;   // the race HUD weight the game wants now (0 after the race)

static float* ship_hud_weight(ShipHudPart& h, void* comp) {
    void* pp = rd(comp, h.offPP);
    if (!looks_alive(pp)) return nullptr;
    BlendArray* a = (BlendArray*)((u8*)pp + OFF_PPC_SETTINGS + OFF_PP_BLENDABLES);
    return a->data && a->num > 0 ? &a->data[0].w : nullptr;
}

static void ship_hud_show(void* pc) {
    for (ShipHudPart& h : g_shipHud) {
        void* comp = h.comp;
        h.comp = nullptr;
        if (!comp) continue;
        __try {
            if (vt_of(comp) != h.vtable || !looks_alive(comp)) continue;
            // The race ended meanwhile: the game's request to hide them was ignored, so they stay hidden.
            void* hud = pc ? rd(pc, OFF_PC_MYHUD) : nullptr;
            bool over = vt_of(hud) == RACING_HUD_VTABLE && *(float*)((u8*)hud + OFF_RACINGHUD_WEIGHT) <= 0;
            float* w = ship_hud_weight(h, comp);
            if (w) *w = over ? 0 : h.weight;
            *((u8*)comp + h.offOff) = 0;
            logf("%s shown (weight %.2f)", h.name, w ? *w : -1.0f);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            logf("exception 0x%08lx showing the %s", GetExceptionCode(), h.name);
        }
    }
}

// Every frame while the camera is on: the ship can appear, or be replaced, later.
static void ship_hud_hide(void* pc) {
    if (g_r2) return;
    __try {
        void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
        if (!pawn) return;
        for (ShipHudPart& h : g_shipHud) {
            u8* comp = (u8*)rd(pawn, h.offPawn);
            if (comp == h.comp) continue;
            if (vt_of(comp) != h.vtable || !looks_alive(comp)) continue;   // not a ship
            if (!comp[h.offBuilt] || comp[h.offOff]) continue;             // not built yet, or already taken down
            float* w = ship_hud_weight(h, comp);
            if (!w) continue;
            if (h.comp && vt_of(h.comp) == h.vtable && looks_alive(h.comp)) *((u8*)h.comp + h.offOff) = 0;  // old ship
            h.weight = *w;
            comp[h.offOff] = 1;
            *w = 0;
            h.comp = comp;
            logf("%s hidden (component %p, weight was %.2f)", h.name, comp, h.weight);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static bool logged;
        if (!logged) logf("exception 0x%08lx hiding the race HUD", GetExceptionCode());
        logged = true;
    }
}

static void ship_hud_forget() {   // its level is gone
    for (ShipHudPart& h : g_shipHud) h.comp = nullptr;
}

// ---- opening, flying, closing (fc_unreal_fly.h) ----
const bool PAUSE_AFTER_LEVEL_CHANGE = false;   // e.g. a race starts
const int STATUS_LINES = 0;

static void game_opening(void* pc, u8* pov) {
    pp_snapshot(pov, pc);
    ignore_camera_cuts(true);
}
static void game_frame(void* pc) {
    ship_hud_hide(pc);
    fx_update_safe(pc);
}
static void game_after_view(void*) {}
static void game_closing(void* vp, void* pc, bool here) {
    ignore_camera_cuts(false);
    if (vp && rd(vp, OFF_VIEWPORT_WORLD) == C.world) ship_hud_show(pc);
    else ship_hud_forget();
    fx_blur_destroy(here);   // here = false: went with the old level
    FX.avail = FX.klWrote = false;
    FX.comp = FX.mid = nullptr;
}

#include "fc_unreal_fly.h"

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

static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm) {
    BOOL got = g_realPeek(m, h, lo, hi, rm);
    if (!got && GetCurrentThreadId() == g_gameThread) { cm_watch(); freecam_frame(); }
    return got;
}

static bool freecam_input(HWND h, UINT msg, WPARAM wp, LPARAM lp, LRESULT* res) { return camera_input(h, msg, wp, lp, res); }

const u32 RVA_IAT_PEEKMESSAGE = 0;   // by name
static void (*const PRINT_SCREEN)() = screenshot;
#include "fc_unreal_start.h"

static void panel_init() {
    fc::PanelDef& d = panel_setup(g_r2 ? L"Redout 2" : L"Redout");
    d.shown = row_shown; d.off = row_off;
}

static DWORD WINAPI worker(void*) {
    load_settings();
    fc::pad::start();
    if (!find_engine()) return 0;
    bool found = find_freecam_code();
    fc::blurLimitFind();
    panel_init();
    g_ok = found && hook_peek();
    watch_window(game_id(), 17, 0x18);   // OnControllerAnalog's place (both games), the handler's offset
    return 0;
}

// ---- stand-in xinput1_3.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog(game_id());
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_3.dll build 70 loaded (common code v%d)", game_id(), FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
