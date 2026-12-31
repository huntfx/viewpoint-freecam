// Shared free-camera code for Unreal Engine games: holding the view through the game's view target (Gravel, Redout, Severed
// Steel). While the camera is on:
//   1. the camera manager's view target is the game's own controller (not a CameraActor, whose camera component would win over
//      everything else), set with APlayerController::SetViewTargetWithBlend;
//   2. its CameraStyle is the engine's NAME_Fixed: UpdateViewTarget then puts the view target's previous view back unchanged
//      every frame, and write_view (fc_unreal_fly.h) writes ours into it.
// A game whose own camera code doesn't take that (the two Jedi games) writes view_note / _take / _keep / _give_back and VIEWS itself.
//
// Before it: OFF_PCM_VIEWTARGET, OFF_PCM_PENDINGVIEWTARGET, OFF_PCM_CAMERASTYLE, OFF_CONTROLLER_PAWN, the camera manager's vtable
// slot SLOT_PCM_SETVIEWTARGET, the controller's g_slotSetViewTarget and the engine's name g_nameFixed.
#pragma once
#include "fc_unreal_camera.h"
#include <intrin.h>

// The views written, in the camera manager: the view target's and the one the renderer reads.
const int VIEWS[] = {OFF_PCM_VIEWTARGET + OFF_POV, OFF_PCM_CAMERACACHE + OFF_POV};

static struct {
    void* want;    // what the game wants as view target (given back at switch-off)
    u64 style;     // the game's CameraStyle
    int retakes, blocked;   // for the log
} T;

static bool g_ownCall;
static void set_view_target(void* pc, void* target) {
    void** vt = *(void***)pc;
    g_ownCall = true;
    ((SetViewTargetFn)vt[g_slotSetViewTarget / 8])(pc, target, 0.0f, 0, 0.0f, false);
    g_ownCall = false;
}

// The game's own changes while the camera is on (replays, intros, menus): every route (Blueprint SetViewTargetWithBlend, C++
// APlayerController::SetViewTarget, sequencer camera cuts) ends in the virtual APlayerCameraManager::SetViewTarget. That slot is
// patched; the game's call runs (its camera manager may do bookkeeping of its own there: Redout crashed without), what it wanted
// is remembered, and the view is taken back straight away, before anything is drawn.
typedef void (*PcmSetViewTargetFn)(void* pcm, void* target, void* params);
static struct { void** vt; PcmSetViewTargetFn orig; } g_svt[8];   // one per camera manager class
static int g_svtCount;

static void svt_hook(void* pcm, void* target, void* params) {
    for (int i = 0; i < g_svtCount; i++)
        if (g_svt[i].vt == *(void***)pcm) { g_svt[i].orig(pcm, target, params); break; }
    if (!C.on || pcm != C.pcm || g_ownCall) return;
    if (target && target != C.pc) T.want = target;
    if (T.blocked++ < 20)
        logf("game's view-target change to %p let through, view taken back (return address exe+0x%llx)", target,
             (u64)((u8*)_ReturnAddress() - g_imageLo));
    set_view_target(C.pc, C.pc);
    write_view(pcm);   // a new view target starts with the default field of view
}

static void hook_svt(void* pcm) {
    void** vt = *(void***)pcm;
    for (int i = 0; i < g_svtCount; i++)
        if (g_svt[i].vt == vt) return;
    void** slot = &vt[SLOT_PCM_SETVIEWTARGET / 8];
    if (g_svtCount == 8 || !in_image(*slot)) { logf("camera manager: SetViewTarget (%p) not hooked", *slot); return; }
    g_svt[g_svtCount++] = {vt, (PcmSetViewTargetFn)*slot};
    logf("camera manager vtable exe+0x%llx: SetViewTarget (exe+0x%llx) hooked", (u64)((u8*)vt - g_imageLo), (u64)((u8*)*slot - g_imageLo));
    if (!fc::replacePointer(slot, (void*)svt_hook)) { g_svtCount--; logf("... failed"); }
}

static void apply_fixed_style(void* pcm) {
    u64 fixed = *g_nameFixed;
    if (!fixed) return;  // filled by the engine the first time UpdateViewTarget runs that code
    u64* style = (u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE);
    if (*style != fixed) { T.style = *style; *style = fixed; }
}

// ---- called by fc_unreal_fly.h ----
static void view_note(void* pcm) {
    void* target = rd(pcm, OFF_PCM_VIEWTARGET);
    void* pending = rd(pcm, OFF_PCM_PENDINGVIEWTARGET);
    T = {pending ? pending : target, *(u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE)};
    logf("the game was viewing %p%s, style 0x%llx (NAME_Fixed 0x%llx)", target, pending ? " (blending)" : "", T.style, *g_nameFixed);
}

static void view_take(void* pc, void* pcm) {
    set_view_target(pc, pc);
    apply_fixed_style(pcm);
}

static void view_keep(void* pc, void* pcm) {
    void* target = rd(pcm, OFF_PCM_VIEWTARGET);
    void* pending = rd(pcm, OFF_PCM_PENDINGVIEWTARGET);
    if (target != pc || pending) {
        void* wanted = pending ? pending : target;
        if (wanted != pc) T.want = wanted;
        if (T.retakes++ < 20) logf("game set the view target to %p%s: taking it back", wanted, pending ? " (blend)" : "");
        set_view_target(pc, pc);
    }
    apply_fixed_style(pcm);
}

static void view_give_back(void* pc, void* pcm) {
    *(u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE) = T.style;
    // Never the controller itself (a view stuck inside the vehicle or player): its pawn instead.
    void* target = T.want;
    if (!looks_alive(target) || target == pc) target = rd(pc, OFF_CONTROLLER_PAWN);
    if (!looks_alive(target)) target = pc;
    set_view_target(pc, target);
    logf("view target %p and camera style given back", target);
}
