// Shared free-camera code for Unreal Engine 4.26 and 4.27 (Redout, Severed Steel): keeping the view, the panel's rows,
// autofocus, on-screen widgets, input. See fc_unreal.h for how the Unreal headers are included.
//
// The game's freecam.cpp has before it: fc_unreal_426_engine.h; settings RS; ROWS and the R_* row numbers (RowKind: the
// game's own kinds from K_OWN).
#pragma once
#include "fc_unreal_426_engine.h"
#include <intrin.h>

// ---- the panel's state ----
// In FPostProcessSettings, the same in every game here:
constexpr LensField LENS[NLENS] = {{0x480, 0x16, 0x80}, {0x30C, 0x16, 0x20}, {0x300, 0x09, 0x20}};
const int PP_BITS = 0x20;  // bOverride_ bits: bytes 0..0x1F (0x20: one other bit, 0x21.. BloomMethod, AutoExposureMethod)

static struct {
    bool set[NROWS];       // changed here (cleared when the player opens the camera, kept across a level change)
    float val[NROWS];
    u8 snapBits[PP_BITS];  // previous camera's override bits and the managed fields, at switch-on
    float snapF[NROWS][4];
    Blendable snapBlend[16];   // its post-process materials (kept or dropped by the game's own part)
    int snapBlendN;
    float snapW;           // its blend weight (camera depth of field / focus, a game's own effects)
} P;

// autofocus: the controller's pawn (the player, the ship) and the camera's distance to its root, every frame
static struct { bool avail; float dist; void* pawn; } AF;

// What the level's post-process volumes set here (scene_update).
static struct {
    float val[NROWS][4];
    bool touched[NROWS];  // some volume at this spot overrides the field
    int volumes, used;
} SC;

const int SLOT_PCM_SETVIEWTARGET = 0x768;
typedef u8 VisValue;
const int OFF_GVC_OVERLAY = 0x108, OFF_GVC_OVERLAYREF = 0x110;   // see "hiding the UMG widgets"
const int OFF_GVC_LAYERMGR = 0x118, OFF_GVC_LAYERMGRREF = 0x120;
const int SLATE_SETVISIBILITY = 0x1D8;

#include "fc_unreal_camera.h"
#include "fc_unreal_target.h"
#include "fc_unreal_widgets.h"
#include "fc_unreal_lens.h"

static bool view_hook(void* pcm) { hook_svt(pcm); return true; }

// Written by each game:
static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm);
static float own_row_start(int i);           // a row only this game has (from K_OWN): its value while unchanged
static void own_row_changed(int i);          // the player changed row i
static bool own_rows_need_weight();          // one of them draws through the view's picture settings
static bool keep_blendable(void* pc, void* obj);   // whether one of the previous camera's post-process materials stays
static void write_blendables(u8* pp);        // sets the weights of P.snapBlend's (0 = dropped) and the game's own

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

// ---- the panel's rows (fc_panel.h) ----
static bool af_on() { return AF.avail && P.set[R_AF] && P.val[R_AF] != 0; }

static bool look_kept() { return C.keepPP; }

// Value shown / used when the row hasn't been changed here: the inherited one if inheriting and the previous
// camera overrode it, else the engine default.
static float base_value(int i) {
    const Row& r = ROWS[i];
    if (r.kind == K_SPEED) return C.speed;
    if (r.kind == K_FOV) return C.fov;
    if (r.kind == K_ROLL) return C.roll;
    if (r.kind == K_FREE) return fc::K.freeRotation ? 1.0f : 0.0f;
    if (r.kind >= K_OWN) return own_row_start(i);
    if (r.kind == K_BLUR)   // the game's own focus and field of view: the shown value doesn't follow the other rows
        return base_value(R_DOF) != 0 ? fc::blurOf(game_fstop(), base_value(R_FD), C.startFov, game_lens(L_SENSOR)) : fc::BLUR_START;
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
    case K_ROLL: return fc::rolled(C.roll);
    case K_FOV: return fc::differs(C.fov, C.startFov);
    case K_SPEED: return fc::differs(C.speed, RS.speed);
    default: return P.set[i] && fc::differs(row_value(i), base_value(i));
    }
}

static void row_reset(int i) {
    if (ROWS[i].kind == K_SPEED) C.speed = RS.speed;
    else if (ROWS[i].kind == K_FOV) C.fov = C.startFov;
    else if (ROWS[i].kind == K_ROLL) C.roll = 0;
    else if (ROWS[i].kind == K_FREE) fc::readSharedNow(&fc::K.freeRotation);
    else P.set[i] = false;
}

// Any row changed that the lens depends on: from then on the blur is the Intensity row's, whatever the focus.
static bool blur_ours() { return row_value(R_DOF) != 0 && (P.set[R_DOF] || P.set[R_FD] || P.set[R_BLUR] || af_on()); }
// Left / right on the selected row (dir -1 / +1), n steps (1, 5 or 0.2).
static void switch_on(int row) { if (row_value(row) == 0) { P.val[row] = 1; P.set[row] = true; } }
static void row_change(int i, int dir, float n) {
    const Row& r = ROWS[i];
    float v = row_value(i);
    if (!r.fmt) v = v ? 0.0f : 1.0f;
    else {
        if (r.mul) v *= powf(r.kind == K_SPEED ? fc::K.wheelStep : r.step, (float)(dir * n));
        else {
            v += r.step * dir * n;
            if (fabsf(v) < r.step * 0.01f) v = 0;   // rounding: no "-0.0"
        }
        if (r.kind == K_ROLL) v = fc::K.freeRotation ? remainderf(v, 360) : (float)fc::capRoll(v);   // free: on round past 180
        if (v < r.lo) v = r.lo;
        if (v > r.hi) v = r.hi;
    }
    if (r.kind == K_SPEED) C.speed = v;
    else if (r.kind == K_FOV) C.fov = v;
    else if (r.kind == K_ROLL) C.roll = v;
    else if (r.kind == K_FREE) { fc::K.freeRotation = v != 0; logf("free rotation %s", v != 0 ? "on" : "off"); }
    else { P.val[i] = v; P.set[i] = true; }
    // changing the distance or intensity of a depth of field that's off switches it on, and so does the autofocus
    if (i == R_FD || i == R_BLUR || (i == R_AF && v != 0)) switch_on(R_DOF);
    if (i == R_FD && P.set[R_AF]) P.val[R_AF] = 0;   // a manual focal distance (starting from the auto one) ends the autofocus
    own_row_changed(i);
}

static void row_text(int i, wchar_t* v, int n) {
    float x = row_value(i);
    RowKind k = ROWS[i].kind;
    if (!ROWS[i].fmt) wcscpy_s(v, n, x ? L"On" : L"Off");
    else swprintf(v, n, k == K_BLUR ? fc::blurFmt(x) : ROWS[i].fmt, k == K_SPEED ? x / 100 : x);
    if (i == R_FD && af_on()) wcscat_s(v, n, L"  (auto)");
}

// The previous camera's picture settings, noted when the camera goes on.
static void pp_snapshot_rows(u8* pp) {
    memcpy(P.snapBits, pp, PP_BITS);
    logf("previous camera's depth of field: override bits 0x%02x, focal distance %.0f, f/%.2f, min f/%.2f, sensor width %.2f mm",
         pp[0x16], *(float*)(pp + 0x484), *(float*)(pp + 0x308), *(float*)(pp + LENS[L_MINFSTOP].off), *(float*)(pp + LENS[L_SENSOR].off));
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, ROWS[i].kind == K_VEC ? 16 : 4);
    lens_snapshot(pp);
}

// The rows' part of a view's post-process: what was noted, then the rows changed here.
static void pp_write_rows(u8* pp) {
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], ROWS[i].kind == K_VEC ? 16 : 4);
    lens_restore(pp);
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

static void pp_snapshot(u8* pov, void* pc = nullptr) {
    u8* pp = pov + OFF_POV_PP;
    P.snapW = *(float*)(pov + OFF_POV_PPWEIGHT);
    pp_snapshot_rows(pp);
    // Its post-process materials. Some are short-lived (damage, a crash) and would stay for as long as the camera is on. Only
    // matters once the view's post-process weight is 1.
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    P.snapBlendN = 0;
    for (int i = 0; i < a->num && P.snapBlendN < 16; i++, P.snapBlendN++) {
        bool keep = keep_blendable(pc, a->data[i].obj);
        P.snapBlend[P.snapBlendN] = a->data[i];
        if (!keep) P.snapBlend[P.snapBlendN].w = 0;
        logf("previous camera's post-process material %p weight %.2f: %s", a->data[i].obj, a->data[i].w, keep ? "kept" : "dropped");
    }
}

static bool any_set() {
    for (int i = 0; i < NROWS; i++) if (P.set[i] && is_pp_row(i)) return true;
    return own_rows_need_weight();
}

// Rebuild the managed part of a view's post-process from the snapshot + the rows changed here.
static void pp_apply(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    pp_write_rows(pp);
    *(float*)(pov + OFF_POV_PPWEIGHT) = any_set() ? 1.0f : (C.keepPP ? P.snapW : 0.0f);
    write_blendables(pp);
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
    float lens[NLENS];
    memcpy(lens, LENS_DEF, sizeof lens);
    int used = 0, num = 0;
    if (g_offPPVolumes && C.world) {
        void** data = *(void***)((u8*)C.world + g_offPPVolumes);
        num = *(int*)((u8*)C.world + g_offPPVolumes + 8);
        if (num < 0 || num > 4096) num = 0;
        for (int k = 0; k < num && data; k++) {
            void* v = data[k];
            if (!v) continue;
            PPVProps pr;
            float w = volume_weight(v, &pr);
            if (w <= 0) continue;
            used++;
            lens_blend(lens, pr.settings, w);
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
    memcpy(L.level, lens, sizeof lens);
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
        memcpy(L.level, LENS_DEF, sizeof L.level);
        if (fails++ < 5) logf("exception 0x%08lx reading the scene's post-process volumes", GetExceptionCode());
    }
    for (int i = 0; i < NROWS; i++)
        if ((SC.touched[i] ? SC.val[i][0] : -1e30f) != before[i]) { fc::panelRedraw(); break; }
}

// Autofocus distance: camera to the pawn's root component.
static void af_update(void* pc) {
    void* pawn = rd(pc, OFF_CONTROLLER_PAWN);
    void* root = looks_alive(pawn) ? rd(pawn, OFF_ACTOR_ROOT) : nullptr;
    bool was = AF.avail;
    AF.avail = looks_alive(root);
    if (pawn != AF.pawn) { AF.pawn = pawn; logf("autofocus: pawn %p (vtable exe+0x%llx), root %p", pawn, vt_of(pawn), root); }
    if (AF.avail) {
        float* t = (float*)((u8*)root + OFF_SCENE_LOCATION);
        float dx = t[0] - C.x, dy = t[1] - C.y, dz = t[2] - C.z;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        AF.dist = d < ROWS[R_FD].lo ? ROWS[R_FD].lo : d > ROWS[R_FD].hi ? ROWS[R_FD].hi : d;
        static ULONGLONG lastLog;
        if (af_on() && GetTickCount64() - lastLog > 2000) {
            lastLog = GetTickCount64();
            logf("autofocus: distance %.0f, camera (%.0f %.0f %.0f) fov %.1f, pawn's root (%.0f %.0f %.0f), blur intensity %.2f", d,
                 C.x, C.y, C.z, C.fov, t[0], t[1], t[2], row_value(R_BLUR));
        }
    }
    if (AF.avail != was) fc::panelRedraw();
}

static void af_update_safe(void* pc) {
    static int fails;
    __try { af_update(pc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        AF.avail = false;
        if (fails++ < 5) logf("exception 0x%08lx in autofocus", GetExceptionCode());
    }
    static float shown;   // the distance shown in the panel: redrawn on a 1% change
    if (af_on() && fabsf(AF.dist - shown) > shown * 0.01f) { shown = AF.dist; fc::panelRedraw(); }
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

// A shared widget pointer + its reference controller, if the widget is alive and laid out as MakeShared makes it.
static bool ref_alive(void* ref) { return ref && in_image(*(void**)ref) && *(int*)((u8*)ref + 8) > 0; }   // shared count 0: being destroyed
static void* slate_full_object(void* ref) {
    return ref_alive(ref) ? (u8*)ref + 0x10 : nullptr;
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
