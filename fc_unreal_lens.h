// Shared free-camera code for Unreal Engine games: the lens the depth of field's Intensity row needs (fc_unreal_dof.h has the
// formula). Included by fc_unreal_417.h and fc_unreal_426.h; see fc_unreal.h.
//
// Three settings of FPostProcessSettings aren't rows, but change along with the f-number. LENS says where they are; an engine
// version without one has {} there.
//   sensor width: Intensity is worked out for the engine's default one
//   lowest f-number: the widest the lens opens; lowered along, so the f-number isn't cut off
//   shutter speed (1/s): with manual exposure the picture's brightness follows f-number^2 * shutter * 100 / ISO, and the
//     renderer uses the shutter for nothing else: scaled along, so Intensity changes only the depth of field
//
// Before it: LENS, the panel's rows and state P, and the level's settings SC.
#pragma once
#include "fc_unreal_dof.h"

const float LENS_DEF[NLENS] = {fc::BLUR_SENSOR, 1.2f, 60};   // the engine's defaults
static struct {
    float snap[NLENS];                                       // the previous camera's, noted with its rows
    float level[NLENS] = {LENS_DEF[0], LENS_DEF[1], LENS_DEF[2]};   // what the level's post-process volumes make of them
} L;

static bool look_kept();   // the previous camera's picture settings count
static float row_value(int i);

static void lens_snapshot(const u8* pp) {
    for (int k = 0; k < NLENS; k++) if (LENS[k].off) L.snap[k] = *(const float*)(pp + LENS[k].off);
}
static void lens_restore(u8* pp) {   // the values; the override bits go back with the rows'
    for (int k = 0; k < NLENS; k++) if (LENS[k].off) *(float*)(pp + LENS[k].off) = L.snap[k];
}
// One volume's part in the level's values.
static void lens_blend(float* v, const u8* settings, float w) {
    for (int k = 0; k < NLENS; k++)
        if (LENS[k].off && (settings[LENS[k].bitByte] & LENS[k].bitMask)) v[k] += (*(const float*)(settings + LENS[k].off) - v[k]) * w;
}

// The game's own lens.
static float game_lens(int k) { return look_kept() && (P.snapBits[LENS[k].bitByte] & LENS[k].bitMask) ? L.snap[k] : L.level[k]; }
static float game_fstop() {
    if (look_kept() && snap_bit(R_BLUR)) return P.snapF[R_BLUR][0];
    return SC.touched[R_BLUR] ? SC.val[R_BLUR][0] : fc::BLUR_FSTOP;
}

static void lens_set(u8* pp, int k, float v) {
    if (!LENS[k].off) return;
    *(float*)(pp + LENS[k].off) = v;
    pp[LENS[k].bitByte] |= LENS[k].bitMask;
}
// The Intensity row's lens. pp has the previous camera's values and bits (or none) from before.
static void write_blur(u8* pp) {
    const LensField& lowest = LENS[L_MINFSTOP];
    float f = fc::blurFstop(row_value(R_BLUR), row_value(R_FD), C.fov), was = game_fstop();
    *(float*)(pp + ROWS[R_BLUR].off) = f;
    pp[ROWS[R_BLUR].bitByte] |= ROWS[R_BLUR].bitMask;
    lens_set(pp, L_SENSOR, fc::BLUR_SENSOR);
    if (lowest.off && (f < *(float*)(pp + lowest.off) || !(pp[lowest.bitByte] & lowest.bitMask)))
        lens_set(pp, L_MINFSTOP, fminf(f, LENS_DEF[L_MINFSTOP]));
    if (was > 0 && was != f) lens_set(pp, L_SHUTTER, game_lens(L_SHUTTER) * (was / f) * (was / f));
}
