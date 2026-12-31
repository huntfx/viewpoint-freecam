// Shared free-camera code for Unreal Engine games: opening the camera, flying, closing it. Included by the game's freecam.cpp
// after its own parts, before its window hook; see fc_unreal.h.
//
// What a game (or fc_unreal_target.h, fc_unreal_417.h, fc_unreal_426.h) supplies, in the order it is called:
//   opening:      view_hook, view_note, game_opening, view_take, game_frame
//   every frame:  view_keep, game_frame, (the view is written), game_after_view
//   closing:      view_give_back, game_closing
// and OFF_PC_CAMERAMANAGER, OFF_PC_MYHUD, OFF_HUD_FLAGS, HUD_SHOW_BIT, OFF_VIEWPORT_WORLD, OFF_PCM_CAMERACACHE, OFF_PCM_LOCKEDFOV,
// VIEWS, the settings RS (speed), and two constants:
//   PAUSE_AFTER_LEVEL_CHANGE   pause too when the camera comes back by itself after a level change
//   STATUS_LINES               status lines the panel always shows (one more is added with KeepLook=0)
#pragma once
#include "fc_unreal_camera.h"

static bool view_hook(void* pcm);                    // hooks this class of camera manager; false = the camera can't work
static void view_note(void* pcm);                    // note what the game's view is held by
static void view_take(void* pc, void* pcm);
static void view_keep(void* pc, void* pcm);          // every frame: the game may have taken it back
static void view_give_back(void* pc, void* pcm);     // only called while its level is still there
static void game_opening(void* pc, u8* pov);         // before anything is changed; pov: the previous camera's view
static void game_frame(void* pc);                    // before the view is written
static void game_after_view(void* pc);
static void game_closing(void* vp, void* pc, bool here);   // before unpausing; here = false: controller or level gone, vp may be null

// What the picture is drawn from: ours, with the panel's picture settings.
static void write_view(void* pcm) {
    float* locked = (float*)((u8*)pcm + OFF_PCM_LOCKEDFOV);   // above 0 the engine uses it instead of the view's
    if (*locked > 0) {
        if (*locked != C.gameLockedFov) logf("game locked the field of view at %.1f: given back when the camera goes off", *locked);
        C.gameLockedFov = *locked;
        *locked = 0;
    }
    for (int off : VIEWS) {
        MinimalView* v = (MinimalView*)((u8*)pcm + off);
        v->x = C.x; v->y = C.y; v->z = C.z;
        v->pitch = C.pitch; v->yaw = C.yaw; v->roll = C.roll;
        v->fov = C.fov;
        pp_apply((u8*)v);
    }
    fc::blurLimitRaise(blur_ours());
}

static bool same_level(void* vp, void* pc) {
    return pc && pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world && rd(pc, OFF_PC_CAMERAMANAGER) == C.pcm;
}

// One step of closing: a fault in it doesn't keep the others from putting things back.
template <class F> static void closing_step(const char* what, F f) {
    g_stage = what;
    __try { f(); }
    __except (ex_filter(GetExceptionCode())) { logf("exception 0x%08lx closing the free camera (%s)", GetExceptionCode(), what); }
}

static void freecam_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    fc::blurLimitRaise(false);
    stop_looking();
    void *vp = nullptr, *pc = nullptr;
    bool here = false, repause = false;
    closing_step("finding the level", [&] { pc = local_controller(&vp, true); here = same_level(vp, pc); });
    widgets_show();
    if (here) {
        closing_step("the game's view", [&] {
            *(float*)((u8*)C.pcm + OFF_PCM_LOCKEDFOV) = C.gameLockedFov;
            view_give_back(pc, C.pcm);
        });
        closing_step("the HUD", [&] { if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] |= HUD_SHOW_BIT; });
    }
    closing_step("the game's own part", [&] { game_closing(vp, pc, here); });
    if (here) closing_step("the pause", [&] {
        if (C.wePaused) set_paused(pc, false);
        // opened from the pause menu and unpaused since: the menu is still there, so the pause comes back too
        repause = C.wasPaused && !is_paused(pc);
        if (repause) set_paused(pc, true);
    });
    g_stage = "off";
    if (here) logf("free camera off (%s)%s%s", why, C.hiddenHud ? ", HUD shown" : "", C.wePaused ? ", unpaused" : repause ? ", paused again" : "");
    else logf("free camera off (%s): controller / level changed, nothing to restore", why);
    fc::panelUpdate(g_hwnd, false);
}

static void freecam_on(bool afterLevelChange) {
    // Opened by the player: everything starts from the files (or the game's own look). Back by itself after a level
    // change: the player's values stay (a changed field of view too).
    float keptFov = afterLevelChange && C.fov != C.startFov ? C.fov : 0;
    if (!afterLevelChange) {
        fc::reloadSettings();
        memset(P.set, 0, sizeof P.set);
        C.speed = RS.speed;
    }
    if (!g_ok) { logf("F5: free camera unavailable (code checks failed, see the start of this log)"); return; }
    volatile bool started = false;   // from here on there is something to put back
    __try {
        g_stage = "opening";
        void* vp = nullptr;
        void* pc = local_controller(&vp);
        if (!pc) return;
        void* pcm = rd(pc, OFF_PC_CAMERAMANAGER);
        if (!pcm) { logf("F5: controller %p has no camera manager", pc); return; }
        u8* pov = (u8*)pcm + OFF_PCM_CAMERACACHE + OFF_POV;
        const MinimalView v = *(MinimalView*)pov;
        if (cache_time(pcm) <= 0 || (v.x == 0 && v.y == 0 && v.z == 0))   // allowed: only logged
            logf("F5: the game's camera is at 0,0,0 or hasn't run yet (timestamp %.2f): level probably still loading", cache_time(pcm));
        if (!view_hook(pcm)) return;
        C.pc = pc;
        C.pcm = pcm;
        C.world = rd(vp, OFF_VIEWPORT_WORLD);
        C.x = v.x; C.y = v.y; C.z = v.z;
        C.pitch = v.pitch > 180 ? v.pitch - 360 : v.pitch; C.yaw = v.yaw; C.roll = 0;
        C.fr = false;
        C.fov = C.startFov = (v.fov > 1 && v.fov < 179) ? v.fov : 90.0f;
        C.gameLockedFov = *(float*)((u8*)pcm + OFF_PCM_LOCKEDFOV);
        if (C.gameLockedFov > 1 && C.gameLockedFov < 179) {  // what was on screen
            C.fov = C.startFov = C.gameLockedFov;
            logf("F5: the game had locked the field of view at %.1f", C.gameLockedFov);
        }
        if (keptFov > 0) C.fov = keptFov;
        C.keepPP = fc::K.keepLook != 0;
        fc::P.def.statusMax = STATUS_LINES + (C.keepPP ? 0 : 1);   // panel_status
        if (!afterLevelChange) fc::P.visible = fc::K.panelOnStart != 0;
        C.lookAlways = _stricmp(fc::K.mouseLook, "hold") != 0;
        C.wePaused = false;
        C.wasPaused = !afterLevelChange && is_paused(pc);
        C.hiddenHud = nullptr;
        view_note(pcm);
        started = true;
        game_opening(pc, pov);
        if (fc::K.pauseOnOpen != 0 && (!afterLevelChange || PAUSE_AFTER_LEVEL_CHANGE) && !is_paused(pc)) {
            C.wePaused = set_paused(pc, true) && is_paused(pc);
            logf("F5: pause %s", C.wePaused ? "on" : "refused by the game");
        }
        u8* hud = (u8*)rd(pc, OFF_PC_MYHUD);
        if (hud && (hud[OFF_HUD_FLAGS] & HUD_SHOW_BIT)) {
            hud[OFF_HUD_FLAGS] &= ~HUD_SHOW_BIT;
            C.hiddenHud = hud;
        }
        widgets_hide(vp);
        QueryPerformanceCounter(&C.last);
        view_take(pc, pcm);
        C.on = true;
        game_frame(pc);
        scene_update();
        write_view(pcm);
        logf("F5: free camera on; controller %p (vtable exe+0x%llx), camera manager %p (vtable exe+0x%llx), "
             "at (%.0f %.0f %.0f) pitch %.1f yaw %.1f fov %.1f", pc, (u64)(*(u8**)pc - g_imageLo), pcm, (u64)(*(u8**)pcm - g_imageLo),
             C.x, C.y, C.z, C.pitch, C.yaw, C.fov);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx switching the free camera on (%s)", GetExceptionCode(), g_stage);
        C.on = started;
        freecam_off("error while opening");
    }
}

// After a level change, wait until the new controller has a camera manager whose camera runs, and stayed the same for 60 frames.
static void freecam_rearm() {
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        void* pcm = pc ? rd(pc, OFF_PC_CAMERAMANAGER) : nullptr;
        if (!pcm || cache_time(pcm) <= 0 || (pc == C.pc && rd(vp, OFF_VIEWPORT_WORLD) == C.world)) { C.rearmPc = nullptr; C.rearmFrames = 0; return; }
        if (pc != C.rearmPc) { C.rearmPc = pc; C.rearmFrames = 0; return; }
        if (++C.rearmFrames < 60) return;
        C.rearm = false;
        logf("new level's controller %p is stable and its camera runs: switching the free camera on again", pc);
        freecam_on(true);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx while waiting to switch the free camera on again", GetExceptionCode());
        C.rearm = false;
    }
}

// The view moved and turned by this frame's controls.
static void fly(const fc::Controls& in) {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
    C.last = now;
    if (dt > 0.1f) dt = 0.1f;

    if (!fc::K.freeRotation) {   // level mode: roll within 90 degrees, also just after free rotation
        C.roll = (float)fc::capRoll(C.roll);
        C.fr = false;
    }
    if (GetForegroundWindow() == g_hwnd) {
        float lookR = in.lookRight * dt, lookU = in.lookUp * dt, roll = in.roll * dt;   // degrees: right, up, clockwise
        C.fov += in.zoom * dt;
        bool wantLook = C.lookAlways || key(VK_RBUTTON);
        if (wantLook && !C.looking) start_looking();
        if (!wantLook && C.looking) stop_looking();
        if (C.looking) {
            fc::rawMouseKeep(g_hwnd);  // the engine may have removed it since the last frame (Alt+Tab)
            fc::Look mouse = fc::mouseLook((float)C.dx, (float)C.dy);
            lookR += mouse.right;
            lookU += mouse.up;
            SetCursorPos(C.anchor.x, C.anchor.y);
        }
        if (fc::K.freeRotation) {   // about the camera's own axes; the rotator is written from the frame
            if (!C.fr || C.pitch != C.frP || C.yaw != C.frY || C.roll != C.frR) { C.F = fc::ueFrame(C.pitch, C.yaw, C.roll); C.fr = true; }
            C.F.look(lookR, lookU, roll);
            double p, y, rl;
            fc::ueRotator(C.F, &p, &y, &rl);
            C.pitch = C.frP = (float)p; C.yaw = C.frY = (float)y; C.roll = C.frR = (float)rl;
        } else {
            C.yaw += lookR;
            C.pitch += lookU;
            C.roll = (float)fc::capRoll(C.roll + roll);
        }
        float step = C.speed * in.speed * dt;
        float f = in.fwd, r = in.right, u = in.up;
        if (C.fr) {   // Space / Ctrl along the screen's up
            fc::D3 d = C.F.f * f + C.F.r * r + C.F.u * u;
            C.x += (float)d.x * step; C.y += (float)d.y * step; C.z += (float)d.z * step;
        } else {
            const float rad = 3.14159265f / 180.0f;
            float cp = cosf(C.pitch * rad), sp = sinf(C.pitch * rad), cy = cosf(C.yaw * rad), sy = sinf(C.yaw * rad);
            C.x += (cp * cy * f - sy * r) * step;
            C.y += (cp * sy * f + cy * r) * step;
            C.z += (sp * f + u) * step;
        }
    } else {
        stop_looking();
    }
    C.dx = C.dy = 0;
    if (!fc::K.freeRotation) {   // straight up / down would flip the yaw / pitch maths
        if (C.pitch > 89) C.pitch = 89;
        if (C.pitch < -89) C.pitch = -89;
    }
    if (C.yaw > 180) C.yaw -= 360;
    if (C.yaw < -180) C.yaw += 360;
    if (C.fov < 1) C.fov = 1;          // the camera's own clamp
    if (C.fov > 179) C.fov = 179;
}

// Once per frame on the game thread, before the world tick.
static void freecam_frame() {
    fc::Controls in = read_controls();
    if (!C.on) { if (C.rearm) freecam_rearm(); return; }
    __try {
        void* vp = nullptr;
        void* pc = local_controller(&vp, true);
        if (!same_level(vp, pc)) {
            freecam_off("level or controller changed");
            if (fc::K.keepOnLevelChange != 0) { C.rearm = true; C.rearmPc = nullptr; C.rearmFrames = 0; }
            return;
        }
        g_stage = "keeping the view";
        view_keep(pc, C.pcm);
        if (C.hiddenHud && rd(pc, OFF_PC_MYHUD) == C.hiddenHud) ((u8*)C.hiddenHud)[OFF_HUD_FLAGS] &= ~HUD_SHOW_BIT;
        g_stage = "moving";
        fly(in);
        g_stage = "the game's own part";
        game_frame(pc);
        scene_update();
        g_stage = "writing the view";
        write_view(C.pcm);
        g_stage = "the game's own part, after the view";
        game_after_view(pc);
        g_stage = "drawing the panel";
        static float shownFov, shownRoll, shownSpeed;
        if (C.fov != shownFov || C.roll != shownRoll || C.speed != shownSpeed) {
            shownFov = C.fov; shownRoll = C.roll; shownSpeed = C.speed;
            fc::panelRedraw();
        }
        g_paused = is_paused(pc);
        fc::panelUpdate(g_hwnd, true);
        g_stage = "on";
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx in the free camera's frame update (%s); switching it off", GetExceptionCode(), g_stage);
        freecam_off("error in the frame update");
    }
}
