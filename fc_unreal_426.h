// Shared free-camera code for Unreal Engine 4.26 and 4.27 (Redout, Severed Steel): finding GEngine, keeping the view,
// the panel's rows, autofocus, on-screen widgets, input. See fc_unreal.h for how the Unreal headers are included.
//
// The game's freecam.cpp has before it: its offsets and patterns; settings RS; camera state C; g_nameFixed,
// g_slotSetViewTarget and g_cutMask; Row, ROWS and the R_* row numbers (RowKind: the game's own kinds after K_AF).
#pragma once
#include "fc_unreal.h"
#include "fc_unreal_dof.h"
#include <intrin.h>

// ---- the panel's state ----
// In FPostProcessSettings, the same in every game here:
const int OFF_PP_SENSORWIDTH = 0x480, OFF_PP_MINFSTOP = 0x30C;  // DepthOfFieldSensorWidth (bit 0x16/0x80), MinFstop
// CameraShutterSpeed (1/s, bit 0x09/0x20, engine default 60). With manual exposure the picture's brightness follows
// f-number^2 * shutter * 100 / ISO, and the renderer uses the shutter for nothing else: scaled along with the f-number, so
// Intensity changes only the depth of field.
const int OFF_PP_SHUTTER = 0x300;
const float SHUTTER_DEF = 60;
const int PP_BITS = 0x20;  // bOverride_ bits: bytes 0..0x1F (0x20: one other bit, 0x21.. BloomMethod, AutoExposureMethod)

static struct {
    bool set[NROWS];       // changed here (cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    u8 snapBits[PP_BITS];  // previous camera's override bits and the managed fields, at switch-on
    float snapF[NROWS][4];
    float snapMinFstop;    // not rows, but written with the intensity
    float snapSensor;
    float snapShutter;     // not a row, but scaled with the f-number
    Blendable snapBlend[16];   // its post-process materials (kept or dropped by the game's own part)
    int snapBlendN;
    float roll;
} P;

// autofocus: the controller's pawn (the player, the ship) and the camera's distance to its root, every frame
static struct { bool avail; float dist; void* pawn; } AF;

// What the level's post-process volumes set here (scene_update).
static struct {
    float val[NROWS][4];
    bool touched[NROWS];  // some volume at this spot overrides the field
    float shutter;        // the volumes' CameraShutterSpeed (0 = not read)
    float sensor;         // the volumes' DepthOfFieldSensorWidth (0 = not read)
    int volumes, used;
} SC;

#include "fc_unreal_camera.h"

// Written by each game:
static bool freecam_input(HWND h, UINT msg, WPARAM wp, LPARAM lp, LRESULT* res);   // true if kept from the game
static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm);
static void af_update(void* pc);
static float own_row_start(int i);   // a row only this game has (RowKind after K_AF): its value while unchanged

// ---- engine access ----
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

static void screenshot() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        wchar_t w[256];
        MultiByteToWideChar(CP_UTF8, 0, RS.prt, -1, w, 256);
        if (!pc || !w[0]) return;
        logf("PrintScreen: %s", RS.prt);
        run(vp, pc, w);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("exception 0x%08lx while taking a screenshot", GetExceptionCode());
    }
}

// Camera cuts (CUT_PATTERN): the renderer is told of none while flying.
static void ignore_camera_cuts(bool ignore) {
    DWORD old;
    if (!g_cutMask || !VirtualProtect(g_cutMask, 1, PAGE_EXECUTE_READWRITE, &old)) return;
    *g_cutMask = ignore ? 0 : 1;
    VirtualProtect(g_cutMask, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), g_cutMask, 1);
}

// ---- keeping the view ----
// The game's own view-target changes while the camera is on: every route (Blueprint SetViewTargetWithBlend, C++
// APlayerController::SetViewTarget, sequencer camera cuts) ends in the virtual
// APlayerCameraManager::SetViewTarget(NewTarget, TransitionParams*), vtable slot 0x768. That slot is patched; the hook
// lets the game's call run (its camera manager may do its own bookkeeping there), remembers what the game wanted (given
// back at switch-off) and takes the view back straight away, before anything is drawn.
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

static void apply_fixed_style(void* pcm) {
    u64 fixed = *g_nameFixed;
    if (!fixed) return;  // not initialized yet: the engine does that on the next frame
    u64* style = (u64*)((u8*)pcm + OFF_PCM_CAMERASTYLE);
    if (*style != fixed) { C.restoreStyle = *style; *style = fixed; }
}

// ---- the panel's rows (fc_panel.h) ----
static bool af_on() { return AF.avail && P.set[R_AF] && P.val[R_AF] != 0; }

static float game_fstop() {
    if (C.keepPP && snap_bit(R_BLUR)) return P.snapF[R_BLUR][0];
    return SC.touched[R_BLUR] ? SC.val[R_BLUR][0] : fc::BLUR_FSTOP;
}
static float game_sensor() {
    if (C.keepPP && (P.snapBits[0x16] & 0x80)) return P.snapSensor;
    return SC.sensor > 0 ? SC.sensor : fc::BLUR_SENSOR;
}

// Value shown / used when the row hasn't been changed here: the inherited one if inheriting and the previous
// camera overrode it, else the engine default.
static float base_value(int i) {
    const Row& r = ROWS[i];
    if (r.kind == K_SPEED) return C.speed;
    if (r.kind == K_FOV) return C.fov;
    if (r.kind == K_ROLL) return P.roll;
    if (r.kind == K_FREE) return fc::K.freeRotation ? 1.0f : 0.0f;
    if (r.kind > K_AF) return own_row_start(i);
    if (r.kind == K_BLUR)   // the game's own focus and field of view: the shown value doesn't follow the other rows
        return base_value(R_DOF) != 0 ? fc::blurOf(game_fstop(), base_value(R_FD), C.startFov, game_sensor()) : fc::BLUR_START;
    if (r.kind == K_DOF) return ((C.keepPP && snap_bit(i) && P.snapF[i][0] > 0) || (SC.touched[i] && SC.val[i][0] > 0)) ? 1.0f : 0.0f;
    if (C.keepPP && snap_bit(i)) return P.snapF[i][0];
    if (SC.touched[i] && !(i == R_FD && SC.val[i][0] <= 0)) return SC.val[i][0];  // the level's volumes
    return r.def;
}

static float row_value(int i) {
    if (i == R_FD && af_on()) return AF.dist;
    return (ROWS[i].kind == K_FOV || ROWS[i].kind == K_ROLL || ROWS[i].kind == K_FREE || !P.set[i]) ? base_value(i) : P.val[i]; }
// The value isn't the starting one (what R gives): drawn white, else grey.
static bool row_edited(int i) {
    if (i == R_FD && af_on()) return false;   // the autofocus' distance
    switch (ROWS[i].kind) {
    case K_FREE: return fc::freeEdited();
    case K_ROLL: return fc::rolled(P.roll);
    case K_FOV: return fc::differs(C.fov, C.startFov);
    case K_SPEED: return fc::differs(C.speed, RS.speed);
    default: return P.set[i] && fc::differs(row_value(i), base_value(i));
    }
}

static void row_reset(int i) {
    if (ROWS[i].kind == K_SPEED) C.speed = RS.speed;
    else if (ROWS[i].kind == K_FOV) C.fov = C.startFov;
    else if (ROWS[i].kind == K_ROLL) P.roll = 0;
    else if (ROWS[i].kind == K_FREE) fc::readSharedNow(&fc::K.freeRotation);
    else P.set[i] = false;
}

// Any row changed that the lens depends on: from then on the blur is the Intensity row's, whatever the focus.
static bool blur_ours() { return row_value(R_DOF) != 0 && (P.set[R_DOF] || P.set[R_FD] || P.set[R_BLUR] || af_on()); }
// The Intensity row's lens: its f-number on the engine's default sensor.
static void write_blur(u8* pp) {
    float f = fc::blurFstop(row_value(R_BLUR), row_value(R_FD), C.fov), &minF = *(float*)(pp + OFF_PP_MINFSTOP);
    *(float*)(pp + ROWS[R_BLUR].off) = f;
    pp[ROWS[R_BLUR].bitByte] |= ROWS[R_BLUR].bitMask;
    // DepthOfFieldMinFstop (engine default 1.2) is the widest the lens opens: lowered along, so f isn't cut off
    if (f < minF || !(pp[0x16] & 0x20)) { minF = fminf(f, 1.2f); pp[0x16] |= 0x20; }
    *(float*)(pp + OFF_PP_SENSORWIDTH) = fc::BLUR_SENSOR;
    pp[0x16] |= 0x80;
    // Same brightness as with the scene's own lens.
    float was = game_fstop();
    if (was > 0 && was != f) {
        float shutter = C.keepPP && (P.snapBits[0x09] & 0x20) ? P.snapShutter : SC.shutter > 0 ? SC.shutter : SHUTTER_DEF;
        *(float*)(pp + OFF_PP_SHUTTER) = shutter * (was / f) * (was / f);
        pp[0x09] |= 0x20;
    }
}

// The previous camera's picture settings, noted when the camera goes on.
static void pp_snapshot_rows(u8* pp) {
    memcpy(P.snapBits, pp, PP_BITS);
    logf("previous camera's depth of field: override bits 0x%02x, focal distance %.0f, f/%.2f, min f/%.2f, sensor width %.2f mm",
         pp[0x16], *(float*)(pp + 0x484), *(float*)(pp + 0x308), *(float*)(pp + OFF_PP_MINFSTOP), *(float*)(pp + OFF_PP_SENSORWIDTH));
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, ROWS[i].kind == K_VEC ? 16 : 4);
    P.snapMinFstop = *(float*)(pp + OFF_PP_MINFSTOP);
    P.snapSensor = *(float*)(pp + OFF_PP_SENSORWIDTH);
    P.snapShutter = *(float*)(pp + OFF_PP_SHUTTER);
}

// The rows' part of a view's post-process: what was noted, then the rows changed here.
static void pp_write_rows(u8* pp) {
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], ROWS[i].kind == K_VEC ? 16 : 4);
    *(float*)(pp + OFF_PP_MINFSTOP) = P.snapMinFstop;
    *(float*)(pp + OFF_PP_SENSORWIDTH) = P.snapSensor;
    *(float*)(pp + OFF_PP_SHUTTER) = P.snapShutter;
    if (C.keepPP) memcpy(pp, P.snapBits, PP_BITS);
    else memset(pp, 0, PP_BITS);
    for (int i = 0; i < NROWS; i++) {
        const Row& r = ROWS[i];
        if (!P.set[i] || !is_pp_row(i)) continue;
        float v = P.val[i];
        if (r.kind == K_DOF) {
            if (v == 0) *(float*)(pp + r.off) = 0;  // focal distance 0 = depth of field off
            else {
                int fd = R_FD;                      // on: the focal distance row's value (or autofocus)
                *(float*)(pp + ROWS[fd].off) = row_value(fd);
            }
        } else if (r.kind == K_BLUR) {
            continue;                               // write_blur, below
        } else if (r.kind == K_VEC) {
            float* f = (float*)(pp + r.off);
            f[0] = f[1] = f[2] = v; f[3] = 1;
        } else {
            *(float*)(pp + r.off) = v;
        }
        pp[r.bitByte] |= r.bitMask;
    }
    if (blur_ours()) write_blur(pp);
    // A switched-off depth of field must stay off even when its distance / intensity rows were changed after.
    if (P.set[R_DOF] && P.val[R_DOF] == 0) *(float*)(pp + ROWS[R_DOF].off) = 0;
    // autofocus last, so it wins over an inherited depth of field and a hand-set focal distance
    else if (af_on() && row_value(R_DOF) != 0) {
        *(float*)(pp + ROWS[R_FD].off) = AF.dist;
        pp[ROWS[R_FD].bitByte] |= ROWS[R_FD].bitMask;
    }
}

// ---- the level's picture settings ----
// Scene values: what a row the camera doesn't override shows. The level's post-process volumes are blended in by the
// renderer, so they are blended here the way UWorld::AddPostProcessingSettings does it:
//   for each entry of UWorld.PostProcessVolumes (TArray<IInterface_PostProcessVolume*>, sorted by priority):
//     props = GetProperties() (interface vtable +0x18); skip if !bIsEnabled;
//     w = clamp(BlendWeight, 0, 1);
//     if !bIsUnbound: dist = 0; EncompassesPoint(view location, 0, &dist) (+0x10, return value unused);
//                     skip if dist < 0 or dist > BlendRadius; if BlendRadius >= 1: w *= 1 - dist / BlendRadius;
//     if w > 0: each overridden field = lerp(field, volume's value, w)  (FSceneView::OverridePostProcessSettings)
// The list's offset comes from UWorld::InsertPostProcessVolume (PPV_PATTERN).
static void scene_update_raw() {
    float val[NROWS][4];
    bool touched[NROWS] = {};
    for (int i = 0; i < NROWS; i++) {
        float d = (ROWS[i].kind == K_DOF || i == R_FD) ? 0.0f : ROWS[i].def;  // engine focal distance default 0 = off
        val[i][0] = val[i][1] = val[i][2] = d; val[i][3] = 1;
    }
    float shutter = SHUTTER_DEF;
    float sensor = fc::BLUR_SENSOR;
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
            if (pr.settings[0x16] & 0x80) sensor += (*(const float*)(pr.settings + OFF_PP_SENSORWIDTH) - sensor) * w;
            if (pr.settings[0x09] & 0x20) shutter += (*(const float*)(pr.settings + OFF_PP_SHUTTER) - shutter) * w;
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
    SC.sensor = sensor;
    SC.shutter = shutter;
    if (num != SC.volumes || used != SC.used) logf("scene post-process: %d volume(s) in the world, %d apply here", num, used);
    SC.volumes = num; SC.used = used;
}

static void scene_update() {
    static int fails;
    float before[NROWS];
    for (int i = 0; i < NROWS; i++) before[i] = SC.touched[i] ? SC.val[i][0] : -1e30f;
    __try { scene_update_raw(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(SC.touched, 0, sizeof SC.touched);
        SC.sensor = 0;
        SC.shutter = 0;
        if (fails++ < 5) logf("exception 0x%08lx reading the scene's post-process volumes", GetExceptionCode());
    }
    for (int i = 0; i < NROWS; i++)
        if ((SC.touched[i] ? SC.val[i][0] : -1e30f) != before[i]) { fc::panelRedraw(); break; }
}

static void af_update_safe(void* pc) {
    static int fails;
    __try { af_update(pc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        AF.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in autofocus", GetExceptionCode());
    }
}

// KeepLook=0: a line saying so (statusMax, set when the camera goes on).
static int panel_status(fc::PanelLine* o, int max) {
    if (max < 1) return 0;
    o->name = L"Game's look";
    wcscpy_s(o->value, L"ignored (KeepLook=0)");
    o->color = fc::col::status;
    return 1;
}

// ---- hiding the UMG widgets (menus, HUD) ----
// Every UMG widget on screen lives under one Slate widget, the viewport's SGameLayerManager: AddToViewport goes
// into its overlay (UGameViewportClient.ViewportOverlayWidget), AddToPlayerScreen into its per-player canvas. It
// is the child of the SViewport that draws the 3D scene, so hiding it hides all widgets and leaves the scene.
// Read from the exes:
//   UGameViewportClient::RemoveAllViewportWidgets (Redout 2 0x143452C50, Redout 1 0x142D6DDC0, Severed Steel
//   exe+0x31D1DD0) pins
//   TWeakPtr<SOverlay> ViewportOverlayWidget at +0x108 (+0x110 its reference controller) and
//   TWeakPtr<IGameLayerManager> GameLayerManagerPtr at +0x118 / +0x120 (then calls ClearWidgets, slot +0x50).
//   UWidget::SetVisibility (Redout 2 0x142FB6A70, Redout 1 0x1428CE390; Severed Steel's call is at exe+0x2D6000F) calls
//   SWidget::SetVisibility through Slate vtable slot +0x1D8 with a TAttribute<EVisibility> {value byte, bIsSet byte = 1,
//   empty getter (8 + 4 bytes)} passed by address; EVisibility constants (Redout 2 0x145898B3C): Visible 0x19,
//   Collapsed 2, Hidden 4, HitTestInvisible 1, SelfHitTestInvisible 0x11.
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

// ---- level changes ----
// After a level change (e.g. a race starts), wait until the new controller has a camera manager and has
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

// ---- input ----
static void speed_notches(float notches) {
    C.speed = fc::wheelSpeed(C.speed, notches, fc::K.wheelStep);
    if (C.speed < 1) C.speed = 1;
    if (C.speed > 100000000) C.speed = 100000000;
    logf("free camera speed %.0f", C.speed);
    fc::panelRedraw();
}

// Import hook: Unreal pumps window messages on the game thread at the start of every frame with
// PeekMessageW until it returns FALSE; that moment drives the free camera.
typedef BOOL(WINAPI* PeekMessageWFn)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageWFn g_realPeek;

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

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && is_action_key(wp)) {
        if (msg == WM_KEYDOWN && !(lp & (1 << 30))) {
            if ((int)wp == fc::K.open) open_pressed("F5");
            else toggle_pause();
        }
        return 0;  // the game does not see the camera's keys (Open, Pause)
    }
    // Print Screen: Windows normally sends only the key-up (the key-down goes to the system), so act on that.
    if (wp == VK_SNAPSHOT && (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)) {
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP) screenshot();
        return 0;
    }
    LRESULT res;
    if (freecam_input(h, msg, wp, lp, &res)) return res;
    return CallWindowProcW(g_orig, h, msg, wp, lp);
}
