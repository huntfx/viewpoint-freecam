// Shared free-camera code for Unreal Engine 4.17 to 4.21 (Gravel, Jedi: Fallen Order) and Respawn's 4.26 (Jedi: Survivor):
// console variables, the game's look, the panel's rows, camera fades, on-screen widgets, input. See fc_unreal.h for how the
// Unreal headers are included.
//
// The game's freecam.cpp has before it: its offsets, slots (SLOT_*) and addresses (RVA_*); g_consoleManager; settings RS;
// LENS; Row, ROWS and the R_* row numbers; the panel's state P; VisValue (fc_unreal_widgets.h);
// OFF_WORLD_PPVOLUMES (0 = not known, looked for in each world).
#pragma once
#include "fc_unreal_camera.h"
#include "fc_unreal_widgets.h"
#include <intrin.h>

// ---- console ----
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

// Up to 4.21 the depth of field has a method, a one-byte setting (the row's field), and Off is a console variable (the row's
// cvar). 4.26 has neither: it is on while the focal distance (the row's field) is above 0.
constexpr bool DOF_METHOD = ROWS[R_DOF].cvar != nullptr;

static int pp_size(int i) { return ROWS[i].kind == K_VEC ? 16 : (ROWS[i].kind == K_DOF && DOF_METHOD ? 1 : 4); }

// ---- the game's look ----
// Rows the panel hasn't changed show, and start from, what the game draws: its camera's own post-process when that is
// kept (KeepLook), else the level's post-process volumes blended for the free camera's position, else the engine default.
// The volumes are blended the way UWorld::AddPostProcessingSettings does it (same rule in 4.17 and 4.26):
//   for each entry of UWorld.PostProcessVolumes (TArray<IInterface_PostProcessVolume*>, sorted by priority):
//     props = GetProperties(); skip if !bIsEnabled; w = clamp(BlendWeight, 0, 1);
//     if !bIsUnbound: EncompassesPoint(view location, 0, &dist); skip if dist < 0 or dist > BlendRadius;
//                     if BlendRadius >= 1: w *= 1 - dist / BlendRadius;
//     if w > 0: each overridden float = lerp(value, volume's, w); enums (DepthOfFieldMethod) are taken as they are.
// UWorld.PostProcessVolumes' offset isn't read from the code: it is looked for in each world, as the first TArray in
// UWorld whose entries are all interfaces with one of the engine's two GetProperties (RVA_PPV_GETPROPS_A / _B).
static struct {
    float val[NROWS][4];
    bool touched[NROWS];  // some volume at this spot overrides the field
    void* world;          // world the list offset was found in
    int off;              // UWorld.PostProcessVolumes (0 = none found)
    int volumes, used;
} SC;

#include "fc_unreal_lens.h"

static bool is_ppv(void* v) {
    if (!v) return false;
    __try {
        void** vt = *(void***)v;
        if (!in_image(vt)) return false;
        void* gp = vt[3];
        if (OFF_WORLD_PPVOLUMES) return in_image(gp);   // the list is known: any kind of volume
        return gp == g_imageLo + RVA_PPV_GETPROPS_A || gp == g_imageLo + RVA_PPV_GETPROPS_B;
    } __except (EXCEPTION_EXECUTE_HANDLER) {  // a candidate that isn't a pointer to an object
        return false;
    }
}

// Whether the TArray at this offset of the world is the list. Most offsets hold something else, whose "data" may point
// nowhere: that one is passed over, and the search goes on.
static bool is_ppv_list(int off) {
    __try {
        void** data = *(void***)((u8*)C.world + off);
        int num = *(int*)((u8*)C.world + off + 8), max = *(int*)((u8*)C.world + off + 12);
        if (!data || num <= 0 || num > 1024 || max < num || max > 4096) return false;
        for (int k = 0; k < num; k++) if (!is_ppv(data[k])) return false;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void scene_find_list() {
    static int logged;
    SC.world = C.world;
    SC.off = OFF_WORLD_PPVOLUMES;
    if (SC.off) return;
    for (int off = 0x100; off < 0x1000 && !SC.off; off += 8) if (is_ppv_list(off)) SC.off = off;
    if (SC.off) { logf("game's look: UWorld.PostProcessVolumes found at +0x%x", SC.off); logged = 0; }
    else if (logged++ == 0) logf("game's look: no post-process volume list in this world yet (rows show the engine defaults; looked for again every 2 s)");
}

static void scene_update_raw() {
    static int frames;
    if (SC.world != C.world || (!SC.off && ++frames % 120 == 0)) scene_find_list();
    float val[NROWS][4];
    bool touched[NROWS] = {};
    for (int i = 0; i < NROWS; i++) { val[i][0] = val[i][1] = val[i][2] = ROWS[i].def; val[i][3] = 1; }
    float lens[NLENS];
    memcpy(lens, LENS_DEF, sizeof lens);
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
            lens_blend(lens, pr.settings, w);
            for (int i = 0; i < NROWS; i++) {
                const Row& r = ROWS[i];
                if (!is_pp_row(i) || !(pr.settings[r.bitByte] & r.bitMask)) continue;
                if (r.kind == K_DOF && DOF_METHOD) val[i][0] = pr.settings[r.off];  // enum: taken as it is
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
    memcpy(L.level, lens, sizeof lens);
    if (num != SC.volumes || used != SC.used) logf("game's look: %d post-process volume(s) in the world, %d apply here", num, used);
    SC.volumes = num; SC.used = used;
}

static void scene_update() {
    static int fails;
    float before[NROWS];
    for (int i = 0; i < NROWS; i++) before[i] = SC.touched[i] ? SC.val[i][0] : -1e30f;
    __try { scene_update_raw(); }
    __except (ex_filter(GetExceptionCode())) {
        memset(SC.touched, 0, sizeof SC.touched);
        memcpy(L.level, LENS_DEF, sizeof L.level);
        SC.off = 0;
        if (fails++ < 5) logf("exception 0x%08lx reading the level's post-process volumes", GetExceptionCode());
    }
    for (int i = 0; i < NROWS; i++)
        if ((SC.touched[i] ? SC.val[i][0] : -1e30f) != before[i]) { fc::panelRedraw(); break; }
}

static bool look_kept() { return C.keepPP && P.snapW > 0; }
static bool inherited(int i) { return look_kept() && snap_bit(i); }

// The game's value for a post-process row (not changed here).
static float game_field(int i) {
    if (inherited(i)) return ROWS[i].kind == K_DOF && DOF_METHOD ? (float)*(u8*)P.snapF[i] : P.snapF[i][0];
    if (SC.touched[i]) return SC.val[i][0];
    return ROWS[i].kind == K_DOF ? -1.0f : ROWS[i].def;  // K_DOF: -1 = method not set by the game
}
// Whether the game draws a depth of field: some part of the game's look sets the method or the focus.
// (Not the renderer's exact rule, which also depends on the method's own sizes; the engine default is none.)
static bool game_dof() {
    if (!DOF_METHOD) return (inherited(R_FD) || SC.touched[R_FD]) && game_field(R_FD) > 0;
    static const int dofRows[] = {R_DOF, R_FD, R_BLUR};
    for (int i : dofRows)
        if (inherited(i) || SC.touched[i]) return true;
    return false;
}
static float game_value(int i) {
    if (!DOF_METHOD && i == R_FD && !game_dof()) return ROWS[i].def;   // 0 = off, no distance
    if (ROWS[i].kind != K_BLUR) return game_field(i);
    return game_dof() ? fc::blurOf(game_fstop(), game_field(R_FD), C.startFov, game_lens(L_SENSOR)) : fc::BLUR_START;
}

// ---- console variables changed by a row ----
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
    if (!DOF_METHOD) return;   // pp_apply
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

// ---- the panel's rows (fc_panel.h) ----
static float row_value(int i) {
    switch (ROWS[i].kind) {
    case K_SPEED: return C.speed;
    case K_FOV: return C.fov;
    case K_ROLL: return C.roll;
    case K_FREE: return fc::K.freeRotation ? 1.0f : 0.0f;
    case K_DOF: return P.set[i] ? P.val[i] : (game_dof() ? 1.0f : 0.0f);
    default: return P.set[i] ? P.val[i] : game_value(i);
    }
}
// Any row changed that the lens depends on: from then on the blur is the Intensity row's, whatever the focus.
static bool blur_ours() { return row_value(R_DOF) != 0 && (P.set[R_DOF] || P.set[R_FD] || P.set[R_BLUR]); }

// The value isn't the starting one (what R gives): drawn white, else grey.
static bool row_edited(int i) {
    switch (ROWS[i].kind) {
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
static void row_change(int i, int dir, float n) {
    const Row& r = ROWS[i];
    float v = row_value(i);
    if (r.kind == K_FREE) { row_set(i, v != 0 ? 0.0f : 1.0f); logf("free rotation %s", fc::K.freeRotation ? "on" : "off"); return; }
    if (r.kind == K_DOF) {
        // game's depth of field <-> Off; with none in the game's look: Off <-> the panel's own (CircleDOF)
        if (P.set[i]) row_reset(i);
        else row_set(i, game_dof() ? 0.0f : 1.0f);
        logf("depth of field: %s", !P.set[i] ? "the game's" : P.val[i] != 0 ? "the panel's own" : "off");
        return;
    }
    if (r.mul) v *= powf(r.kind == K_SPEED ? fc::K.wheelStep : r.step, dir * n);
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

// The previous camera's picture settings, noted: when the camera goes on, or whenever the game has just written its own.
static void pp_snapshot(u8* pov, bool log) {
    u8* pp = pov + OFF_POV_PP;
    P.snapW = *(float*)(pov + OFF_POV_PPWEIGHT);
    memcpy(P.snapBits, pp, PP_BITS);
    for (int i = 0; i < NROWS; i++)
        if (is_pp_row(i)) memcpy(P.snapF[i], pp + ROWS[i].off, pp_size(i));
    lens_snapshot(pp);
    BlendArray* a = (BlendArray*)(pp + OFF_PP_BLENDABLES);
    P.snapBlendN = 0;
    for (int i = 0; a->data && i < a->num && P.snapBlendN < 16; i++) P.snapBlend[P.snapBlendN++] = a->data[i].w;
    if (log) logf("previous camera's post-process: weight %.2f, override bits %02x %02x %02x %02x .. %02x, %d blendable(s)",
                  P.snapW, pp[0], pp[1], pp[2], pp[3], pp[0x10], P.snapBlendN);
}

// The view's post-process: the game's (KeepLook) and / or the panel's rows.
static void pp_apply(u8* pov) {
    u8* pp = pov + OFF_POV_PP;
    float* w = (float*)(pov + OFF_POV_PPWEIGHT);
    bool ours = any_pp_set();
    for (int i = 0; i < NROWS; i++)  // managed fields back to the previous camera's values
        if (is_pp_row(i)) memcpy(pp + ROWS[i].off, P.snapF[i], pp_size(i));
    lens_restore(pp);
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
            if (P.val[i] == 0) continue;  // off: r.DepthOfFieldQuality 0 (dof_quality_apply), or below
            if (DOF_METHOD) pp[r.off] = 2;   // the panel's own: EDepthOfFieldMethod::DOFM_CircleDOF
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
    if (blur_ours()) write_blur(pp);
    if (!DOF_METHOD && P.set[R_DOF] && P.val[R_DOF] == 0) {   // off
        *(float*)(pp + ROWS[R_FD].off) = 0;
        pp[ROWS[R_FD].bitByte] |= ROWS[R_FD].bitMask;
    }
}

static void row_text(int i, wchar_t* v, int n) {
    float x = row_value(i);
    if (ROWS[i].kind == K_DOF || ROWS[i].kind == K_FREE) wcscpy_s(v, n, x != 0 ? L"On" : L"Off");
    else swprintf(v, n, ROWS[i].kind == K_BLUR ? fc::blurFmt(x) : ROWS[i].fmt, x * ROWS[i].show);
}

// ---- the game's camera fade ----
// E.g. to black between shots: ULocalPlayer draws FadeColor with alpha FadeAmount over the view while bEnableFading is
// set. FadeAmount is zeroed after the engine's camera update (so nothing is drawn) and the game's value put back before
// the next one, unless the game wrote a new one in between, so its own fade timing and audio fade carry on.
static struct { bool hide, held, logged; float saved; } FD;   // hide: the HideFades setting
static float* fade_amount(void* pcm) { return (float*)((u8*)pcm + OFF_PCM_FADEAMOUNT); }
static void fades_opening() { FD = {RS.hideFades != 0}; }
static void fade_unhide(void* pcm) {
    if (!FD.held) return;
    FD.held = false;
    if (*fade_amount(pcm) == 0) *fade_amount(pcm) = FD.saved;
}
static void fade_hide(void* pcm) {
    u32 flags = *(u32*)((u8*)pcm + OFF_PCM_FADEFLAGS);
    float* a = fade_amount(pcm);
    if (!FD.hide || !(flags & FADE_ENABLED) || *a == 0) return;
    if (!FD.logged) {
        FD.logged = true;
        logf("game's camera fade hidden (fade amount %.2f; logged once per F5)", *a);
    }
    FD.saved = *a;
    *a = 0;
    FD.held = true;
}

// ---- the game's camera update ----
// APlayerCameraManager::UpdateCamera (vtable slot SLOT_PCM_UPDATECAMERA) works out the game's own view; ours is written after it.
// Each camera manager class gets its vtable patched once (Blueprint subclasses share the C++ class's).
static void view_before_update(void* pcm);   // written by each game
static void view_after_update(void* pcm);    // before ours is written again
typedef void (*PcmUpdateCameraFn)(void* pcm, float dt);
static struct { void** vt; PcmUpdateCameraFn upd; } g_hk[8];
static int g_hkCount;

static int hk_find(void* pcm) {
    void** vt = *(void***)pcm;
    for (int i = 0; i < g_hkCount; i++)
        if (g_hk[i].vt == vt) return i;
    return -1;
}

static void upd_hook(void* pcm, float dt) {
    int i = hk_find(pcm);
    bool ours = C.on && pcm == C.pcm;
    if (ours) { __try { fade_unhide(pcm); view_before_update(pcm); } __except (ex_filter(GetExceptionCode())) {} }
    if (i >= 0 && g_hk[i].upd) g_hk[i].upd(pcm, dt);
    if (ours && C.on) {
        __try {
            view_after_update(pcm);
            write_view(pcm);
            fade_hide(pcm);
        } __except (ex_filter(GetExceptionCode())) {}
    }
}

static bool hook_pcm(void* pcm) {
    if (hk_find(pcm) >= 0) return true;
    if (g_hkCount == 8) { logf("too many camera manager classes, not hooked"); return false; }
    void** vt = *(void***)pcm;
    void** slot = &vt[SLOT_PCM_UPDATECAMERA / 8];
    if (!in_image(vt) || !in_image(*slot)) { logf("camera manager vtable %p isn't the game's, not hooked", vt); return false; }
    g_hk[g_hkCount] = {vt, (PcmUpdateCameraFn)*slot};
    g_hkCount++;
    bool ok = fc::replacePointer(slot, (void*)upd_hook);
    logf("camera manager vtable exe+0x%llx: UpdateCamera exe+0x%llx %s", (u64)((u8*)vt - g_imageLo),
         (u64)((u8*)g_hk[g_hkCount - 1].upd - g_imageLo), ok ? "hooked" : "NOT hooked");
    if (!ok) g_hkCount--;
    return ok;
}

// ---- hiding the UMG widgets (fc_unreal_widgets.h) ----
static bool ref_alive(void* ref) { return ref && in_image(*(void**)ref) && *(int*)((u8*)ref + 8) > 0; }

// Every SWidget starts {vtable, TSharedFromThis WeakThis = {this, reference controller}}.
static bool is_swidget(void* w, void* ref) {
    return w && in_image(*(void**)w) && rd(w, 8) == w && rd(w, 0x10) == ref;
}

// Finds the widget to hide: the layer manager's SWidget part (looking back from its interface pointer), else the overlay.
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

// ---- input ----
static void speed_notches(float notches) {
    C.speed = fc::wheelSpeed(C.speed, notches, fc::K.wheelStep);
    if (C.speed < 1) C.speed = 1;
    logf("free camera speed %.0f cm/s", C.speed);
    fc::panelRedraw();
}

// Import hook: Unreal pumps window messages on the game thread at the start of every frame with PeekMessageW until
// it returns FALSE; that moment drives the free camera.
typedef BOOL(WINAPI* PeekMessageWFn)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageWFn g_realPeek;

// Only the main loop's pump counts: PumpMessages(true) peeks with PM_REMOVE from inside RVA_PUMPMESSAGES. The same
// function also runs from FlushRenderingCommands etc. (PumpMessages(false), PM_QS_SENDMESSAGE), e.g. in the middle of
// garbage collection or level loading, where calling into the engine is illegal (a fatal error in Gravel).
// Jedi: Survivor empties the queue in two goes, messages up to 0xFE and from 0x100 (raw input, 0xFF, is read apart): only the
// end of the second counts. Its PM_REMOVE comes with PM_NOYIELD.
static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT rm) {
    BOOL got = g_realPeek(m, h, lo, hi, rm);
    if (!got && (rm & ~PM_NOYIELD) == PM_REMOVE && hi != 0xFE && GetCurrentThreadId() == g_gameThread) {
        u8* ret = (u8*)_ReturnAddress();
        if (ret >= g_imageLo + RVA_PUMPMESSAGES && ret < g_imageLo + RVA_PUMPMESSAGES + PUMPMESSAGES_SIZE) freecam_frame();
    }
    return got;
}

// While the free camera is on: hide its keys and mouse controls from the game. Returns true if swallowed.
static bool freecam_input(HWND h, UINT msg, WPARAM wp, LPARAM lp, LRESULT* res) {
    if (esc_rest(msg, wp, lp)) { *res = 0; return true; }
    if (!C.on) return false;
    *res = 0;
    switch (msg) {
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP: {   // SYS: with Alt held (slow)
        bool press = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        if ((int)wp == fc::K.exit && (msg == WM_KEYDOWN || msg == WM_KEYUP)) {
            if (msg == WM_KEYDOWN && !(lp & (1 << 30))) { escHeld = true; freecam_off("Esc"); }
            return true;
        }
        if (press) {
            bool first = !(lp & (1 << 30));
            if ((int)wp == fc::K.panel && first && msg == WM_KEYDOWN) fc::panelToggle();
            fc::panelKeyDown((int)wp, !first);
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
