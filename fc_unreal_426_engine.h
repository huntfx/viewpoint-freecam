// Shared free-camera code for Unreal Engine 4.26 and 4.27 (Redout, Severed Steel): where things are in the engine, and
// finding its code. Include it after the game's u8 / u32 / u64 and fc::logf, before the panel's rows; it includes
// fc_unreal.h. fc_unreal_426.h is the rest.
//
// The offsets are the same in all three exes. "Reflection" = read from the exe's own property tables.
#pragma once

const int OFF_ENGINE_GAMEVIEWPORT = 0x780;        // UEngine.GameViewport
const int OFF_VIEWPORT_WORLD = 0x78;
const int OFF_VIEWPORT_GAMEINSTANCE = 0x80;       // UGameViewportClient.GameInstance
const int OFF_GAMEINSTANCE_LOCALPLAYERS = 0x38;   // UGameInstance.LocalPlayers
const int OFF_PLAYER_PLAYERCONTROLLER = 0x30;     // UPlayer.PlayerController
const int OFF_LOCALPLAYER_VIEWPORTCLIENT = 0x70;  // ULocalPlayer.ViewportClient (checked == GameViewport)

#include "fc_unreal.h"

const int OFF_PC_MYHUD = 0x2B0;                 // APlayerController.MyHUD (reflection)
const int OFF_CONTROLLER_PAWN = 0x250;          // AController.Pawn (reflection)
const int OFF_PC_CAMERAMANAGER = 0x2B8;         // APlayerController.PlayerCameraManager (reflection)
const int OFF_PCM_CAMERASTYLE = 0x230;          // APlayerCameraManager.CameraStyle (FName; from UpdateViewTarget's code)
const int OFF_PCM_VIEWTARGET = 0xE90;           // APlayerCameraManager.ViewTarget (FTViewTarget: Target +0, POV +0x10)
const int OFF_PCM_PENDINGVIEWTARGET = 0x14A0;   // .PendingViewTarget (set while a blend is running)
const int OFF_PCM_CAMERACACHE = 0x1AE0;         // .CameraCachePrivate (FCameraCacheEntry: Timestamp, POV +0x10)
const int OFF_POV = 0x10;
// APlayerCameraManager.LockedFOV (not reflected; GetFOVAngle = vtable +0x6D0 reads `[rcx+0x23C]`, right after DefaultFOV
// 0x238). When > 0 the renderer uses it instead of the view's FOV, so it is kept at 0 while the camera is on and the
// game's value is given back at switch-off. Redout 1 sets it when the game is unpaused (that it's this field is inferred).
const int OFF_PCM_LOCKEDFOV = 0x23C;
const int OFF_POV_PPWEIGHT = 0x38;              // FMinimalViewInfo.PostProcessBlendWeight (reflection)
const int OFF_POV_PP = 0x40;                    // .PostProcessSettings
const int OFF_PP_BLENDABLES = 0x550;            // FPostProcessSettings.WeightedBlendables.Array (16-byte {Weight, Object})
const int OFF_ACTOR_ROOT = 0x130;               // AActor.RootComponent
const int OFF_SCENE_TRANSFORM = 0x1C0;          // USceneComponent.ComponentToWorld
const int OFF_SCENE_LOCATION = OFF_SCENE_TRANSFORM + 0x10;   // its translation (as K2_GetActorLocation reads it)
const int OFF_HUD_FLAGS = 0x228;                // AHUD.bShowHUD = bit 0x02 of this byte (reflection SetBitFunc: or byte [rcx+0x228],2)
const u8 HUD_SHOW_BIT = 0x02;

// ---- code patterns ----
// UKismetSystemLibrary::ExecuteConsoleCommand(UObject* WorldContext, const FString& Cmd, APlayerController* PC); bytes 0x1b..
// are `mov rcx, [rip+disp32]` loading GEngine. Redout 2: 0x1434DCBE0, Redout 1: 0x142DF7190.
static const char EXEC_PATTERN[] =
    "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B FA 49 8B D8 48 8B D1 45 33 C0 "
    "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B F0 48 85 DB 75 ?? 48 85 C0 74 ?? 48 8B C8 E8";
// UpdateViewTarget: `mov rax,[rbx+0x230]` (CameraStyle); `cmp rax,[rip+NAME_Fixed]`; jne; lea rdx,[rbp+0x5C0] (saved POV)...
// Redout 2: 0x1436A5990, Redout 1: 0x142FC0990.
static const char FIXED_PATTERN[] =
    "48 8B 83 30 02 00 00 48 3B 05 ?? ?? ?? ?? 75 ?? 48 8D 95 C0 05 00 00 48 8D 4F 10 E8";
// UWorld::InsertPostProcessVolume (Redout 1 0x1431B6488, Redout 2 0x14389C318, unique in each):
// movsxd rbx,[rcx+PostProcessVolumes.Num]; ...; call [rax+18h] (the volume interface's GetProperties).
static const char PPV_PATTERN[] =
    "48 8B 02 4C 8B F2 48 63 99 ?? ?? ?? ?? 48 8D 54 24 20 4C 8B F9 0F 29 74 24 40 49 8B CE FF 50 18";
// Where the player's view is handed to the renderer (ULocalPlayer::CalcSceneViewInitOptions), the camera manager's
// bGameCameraCutThisFrame (+0x27E0, bit 10) is copied: `mov ecx,[rax+27E0h]; shr ecx,0Ah; and cl,1; mov [rdi+1DCh],cl`.
// A frame marked as a cut starts temporal anti-aliasing over, so it comes out jagged. The game's own cameras keep
// running behind ours while the world isn't paused and can set the bit; `and cl,1` is made `and cl,0` while flying.
static const char CUT_PATTERN[] = "8B 88 ?? ?? ?? ?? C1 E9 0A 80 E1 01 88 8F";

static int g_offPPVolumes;       // UWorld.PostProcessVolumes (TArray of interface pointers)
static u8* g_cutMask;            // CUT_PATTERN's 1
static u64* g_nameFixed;         // static FName, filled the first time the engine reaches that code
static int g_slotSetViewTarget;  // SetViewTargetWithBlend: byte offset in the controller's vtable (0xBE0 in both Redouts)

static bool find_engine() {
    image_bounds();
    u8* hit = find_code_pattern(EXEC_PATTERN, "ExecuteConsoleCommand");
    if (!hit) return false;
    g_exec = (ExecuteConsoleCommandFn)hit;
    u8* mov = hit + 0x1b;
    g_gengine = (void**)(mov + 7 + *(int*)(mov + 3));
    logf("ExecuteConsoleCommand at exe+0x%llx, GEngine global at exe+0x%llx", (u64)(hit - g_imageLo), (u64)((u8*)g_gengine - g_imageLo));
    return true;
}

// Everything the camera needs besides find_engine; false if something it can't do without is missing.
static bool find_camera_code() {
    image_bounds();
    u8* base = g_imageLo;
    bool ok = true;
    if (u8* hit = find_code_pattern(FIXED_PATTERN, "free camera: NAME_Fixed")) {
        g_nameFixed = (u64*)(hit + 14 + *(int*)(hit + 10));
        logf("free camera: NAME_Fixed static at exe+0x%llx", (u64)((u8*)g_nameFixed - base));
    } else ok = false;
    if (u8* cut = find_code_pattern(CUT_PATTERN, "camera cuts (the game's stay on while flying)")) {
        g_cutMask = cut + 11;
        logf("camera cuts: flag copied to the renderer at exe+0x%llx", (u64)(cut - base));
    }
    if (u8* pv = find_code_pattern(PPV_PATTERN, "scene post-process (panel shows engine defaults): InsertPostProcessVolume")) {
        g_offPPVolumes = *(int*)(pv + 9) - 8;  // the Num field follows the data pointer
        logf("scene post-process: UWorld.PostProcessVolumes at +0x%x (InsertPostProcessVolume exe+0x%llx)", g_offPPVolumes, (u64)(pv - base));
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
    return ok;
}

// ---- the panel's rows ----
enum RowKind : int {
    K_SPEED, K_FOV, K_ROLL, K_FREE, K_LOOK, K_PAUSE, K_DOF, K_PP, K_VEC, K_BLUR, K_AF,
    K_OWN   // from here on: the game's own kinds
};
struct Row {
    const wchar_t* cat;
    const wchar_t* name;
    RowKind kind;
    int off;            // field offset in FPostProcessSettings
    int bitByte; u8 bitMask;
    float lo, hi, step;  // step: added per press (multiplied for `mul`); Shift = 5 steps
    float def;           // shown when the field isn't overridden. Picture rows: the engine's own default, from the
                         // FPostProcessSettings constructor (Redout 1 0x143033E90, Redout 2 0x143718BA0; same values)
    const wchar_t* fmt;  // null: an On / Off row (or look sensitivity / Game, which fc_panel.h does)
    bool mul;
};
