// Shared free-camera code: the sound of a paused cutscene (Respawn's Unreal games, sound by Wwise). Header-only; include it after
// fc_unreal_417.h and the game's rip_target.
//
// Pausing stops the world but not the sound (Wwise), so a cutscene's speech and music ran ahead of its picture. While the camera
// is on and the game paused in a cutscene, the sound is stopped with the switch the game itself uses when its window loses the
// focus. Anywhere else the place's sounds go on, and so does everything during a pause of the game's own (F5 from its pause menu).
// A cutscene: the sequence marks everyone and every camera it holds (a bit = the main sequence is a cinematic, count = parts of it
// that are). The player isn't in all of them, so the camera the game looks through counts as well.
//
// The game gives: OFF_CONTROLLER_PAWN, OFF_PCM_VIEWTARGET, OFF_ACTOR_CINEMATIC, CINEMATIC_BIT, OFF_ACTOR_SUBCINEMATICS,
//   RVA_SOUND (the switch), RVA_SOUND_SUSPEND + 7 (mov reading the sound engine's pointer), RVA_SOUND_STATE (instruction reading
//   whether the sound is off: 0 = on). The last two are for rip_target.
// It calls: sound_opening(pc), sound_frame(pc) every frame while the camera is on, sound_on() when it closes.
#pragma once

typedef void (*SoundSwitchFn)(bool off);
static struct { bool off, menu, told; int asked; } Q;   // off: stopped by us; menu: paused by the game before we came; told: logged

static bool in_cinematic(void* actor) {
    const u8* a = (const u8*)actor;
    return a && ((a[OFF_ACTOR_CINEMATIC] & CINEMATIC_BIT) || a[OFF_ACTOR_SUBCINEMATICS]);
}
static bool sound_there() { return *(void**)rip_target(RVA_SOUND_SUSPEND + 7) != nullptr; }
static void sound_opening(void* pc) { Q.menu = is_paused(pc); Q.told = false; }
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
    if (Q.off && (*rip_target(RVA_SOUND_STATE) || ++Q.asked < 10)) return;
    if (!Q.off) logf("sound off");
    Q.off = true;
    Q.asked = 0;
    ((SoundSwitchFn)(g_imageLo + RVA_SOUND))(true);
}
