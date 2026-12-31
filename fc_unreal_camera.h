// Shared free-camera code for Unreal Engine games: mouse look, opening and closing, key handling. Included by
// fc_unreal_417.h and fc_unreal_426.h; see fc_unreal.h.
//
// Uses the game's panel rows (ROWS, P) and the functions declared below.
#pragma once
#include "fc_unreal.h"
#include "fc_rawmouse.h"

// fc_unreal_fly.h:
static void freecam_on(bool afterLevelChange = false);
static void freecam_off(const char* why);
static void freecam_frame();   // once per frame on the game thread, before the world tick
static void write_view(void* pcm);
// Written by each game:
static void toggle_pause();

static float cache_time(void* pcm) { return *(float*)((u8*)pcm + OFF_PCM_CAMERACACHE); }  // FCameraCacheEntry.TimeStamp

static bool key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// Keys the window hook takes from the game (Print Screen: handled apart).
static bool is_action_key(WPARAM wp) { return (int)wp == fc::K.open || (int)wp == fc::K.pause; }

// Keys the camera uses itself, kept from the game while it is on.
static bool is_cam_key(WPARAM vk) {
    if ((int)vk == fc::K.panel) return true;
    switch (vk) {
    case 'W': case 'A': case 'S': case 'D': case 'Q': case 'E': case 'Z': case 'X': case 'R':
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_SHIFT: case VK_CONTROL: case VK_SPACE:
        return true;
    }
    return false;
}

// Esc closes the camera as it goes down: the game must not see that press's repeats or release either, or its pause menu
// could open. Set escHeld when closing; ask esc_rest first for every message, also with the camera off.
static bool escHeld;
static bool esc_rest(UINT msg, WPARAM wp, LPARAM lp) {
    if (!escHeld || (int)wp != fc::K.exit || (msg != WM_KEYDOWN && msg != WM_KEYUP)) return false;
    if (msg == WM_KEYDOWN && (lp & (1 << 30))) return true;
    escHeld = false;
    return msg == WM_KEYUP;   // else a new press: the old one's release went elsewhere
}

// ---- panel ----
static bool is_pp_row(int i) { RowKind k = ROWS[i].kind; return k == K_DOF || k == K_PP || k == K_VEC || k == K_BLUR; }
// Whether the previous camera's own post-process set this row's field.
static bool snap_bit(int i) { return (P.snapBits[ROWS[i].bitByte] & ROWS[i].bitMask) != 0; }
static void panel_view(fc::ViewInfo& v) {
    v.x = C.x / 100; v.y = C.y / 100; v.z = C.z / 100;   // cm -> m
    v.heading = C.yaw; v.pitch = C.pitch;
}

// ---- mouse look ----
static void stop_looking() {
    if (!C.looking) return;
    C.looking = false;
    fc::rawMouseRelease();
}

static void start_looking() {
    if (C.looking) return;
    fc::rawMouseKeep(g_hwnd);
    GetCursorPos(&C.anchor);
    C.dx = C.dy = 0;
    C.looking = true;
}

// ---- opening, controller ----
static void open_pressed(const char* what) {
    if (C.on) freecam_off(what);
    else if (C.rearm) { C.rearm = false; logf("%s: switching on again after the level change cancelled", what); }
    else freecam_on();
}

// Controller buttons (key presses come from the window's messages); returns the frame's controls.
static fc::Controls read_controls() {
    fc::Controls in = fc::controls(C.on, GetForegroundWindow() == g_hwnd, fc::KeysFromMessages);
    if (in.open) open_pressed("controller");
    else if (in.exit) freecam_off("controller");
    if (!C.on) return in;
    if (in.pause) toggle_pause();
    fc::panelPoll(in);
    return in;
}
