// Shared free-camera code: raw mouse input (WM_INPUT) in a game whose engine uses it too. Header-only; include it after
// freecam_common.h.
//
// Raw mouse input is registered once per process. Unreal registers it while it captures the mouse and removes it when it
// lets go: in menus, while paused, or after Alt+Tab. The mouse then only turns the camera while a button is held. So a
// registration of our own is added whenever there is none. It's marked with RIDEV_INPUTSINK (Unreal's has no flags), and
// only that one is removed again. (RIDEV_DEVNOTIFY can't be the mark: Windows doesn't report it back.) The flag also
// delivers input while another program is in front, so release it as soon as the game isn't.
//   fc::rawMouseKeep(window)   every frame while the mouse looks around
//   fc::rawMouseRelease()      when it stops, also when the game loses focus
#pragma once
#include <windows.h>
#include "fc_log.h"

namespace fc {

const DWORD RAWMOUSE_MARK = RIDEV_INPUTSINK;

inline int rawMouseOwner() {  // -1 nobody, 0 the game, 1 us
    RAWINPUTDEVICE regs[16];
    UINT count = 16;
    int got = (int)GetRegisteredRawInputDevices(regs, &count, sizeof(RAWINPUTDEVICE));
    for (int i = 0; i < got; i++)
        if (regs[i].usUsagePage == 1 && regs[i].usUsage == 2) return (regs[i].dwFlags & RAWMOUSE_MARK) ? 1 : 0;
    return -1;
}

inline void rawMouseKeep(HWND window) {
    if (rawMouseOwner() >= 0) return;
    RAWINPUTDEVICE rid = {1, 2, RAWMOUSE_MARK, window};
    bool ok = RegisterRawInputDevices(&rid, 1, sizeof rid) != 0;
    static int logged;
    if (logged < 10) { logged++; logf("raw mouse input not registered by the game: own registration %s", ok ? "added" : "failed"); }
}

inline void rawMouseRelease() {
    if (rawMouseOwner() != 1) return;
    RAWINPUTDEVICE rid = {1, 2, RIDEV_REMOVE, nullptr};
    RegisterRawInputDevices(&rid, 1, sizeof rid);
}

}  // namespace fc
