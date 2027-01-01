// Shared free-camera code: key presses, held-key repeat, zoom and wheel speed. Header-only; 32- and 64-bit.
#pragma once
#include "fc_log.h"
#include <math.h>

namespace fc {

inline bool down(int vk) { return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; }   // 0 = no key

// ---- which key a message or the game's own reading is about ----
// Left and right Shift / Ctrl / Alt as the key Windows' messages name for both.
inline int plainKey(int vk) {
    switch (vk) {
    case VK_LSHIFT: case VK_RSHIFT: return VK_SHIFT;
    case VK_LCONTROL: case VK_RCONTROL: return VK_CONTROL;
    case VK_LMENU: case VK_RMENU: return VK_MENU;
    }
    return vk;
}
// Whether `vk` is the key a setting names. Shift, Ctrl and Alt mean either side; a side only matters if both name one.
inline bool sameKey(int vk, int setting) {
    return setting && (vk == setting || plainKey(vk) == setting || vk == plainKey(setting));
}

// A window message about a key, or about a mouse button that can be set as one (middle, 4, 5).
struct KeyEvent {
    int vk = 0;                               // 0 = the message is about something else
    bool down = false;
    bool first = false;                       // down, and not a repeat
    bool withAlt = false;                     // Alt is held too (Alt+Tab, Alt+F4); never for Alt itself
};
inline KeyEvent keyEvent(UINT msg, WPARAM wp, LPARAM lp) {
    KeyEvent e;
    switch (msg) {
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP: {
        bool right = (lp & (1 << 24)) != 0;
        UINT scan = (lp >> 16) & 0xFF;
        e.vk = (int)wp;
        if (scan && wp == VK_SHIFT) e.vk = (int)MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
        if (scan && wp == VK_CONTROL) e.vk = right ? VK_RCONTROL : VK_LCONTROL;
        if (scan && wp == VK_MENU) e.vk = right ? VK_RMENU : VK_LMENU;
        e.down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        e.first = e.down && !(lp & (1 << 30));
        e.withAlt = (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) && (lp & (1 << 29)) && wp != VK_MENU;
        return e;
    }
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP:
        e.vk = VK_MBUTTON;
        break;
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK: case WM_XBUTTONUP:
        e.vk = HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    }
    e.down = e.first = e.vk && msg != WM_MBUTTONUP && msg != WM_XBUTTONUP;
    return e;
}

// A key's number in DirectInput: its scan code, + 0x80 for the keys with an E0 one. 0 = none.
inline DWORD directInputKey(int vk) {
    switch (vk) {
    case 0: return 0;
    case VK_PAUSE: return 0xC5;
    case VK_SNAPSHOT: return 0xB7;
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:   // Windows gives the numpad's for these
    case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_DIVIDE: case VK_RCONTROL: case VK_RMENU:
        return 0x80 | (MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) & 0x7F);
    }
    return MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) & 0x7F;
}

// Edge detector: true once when something goes down.
struct Press {
    bool was = false;
    bool edge(bool d) { bool fire = d && !was; was = d; return fire; }
    bool operator()(int vk, bool enable = true) { return edge(enable && down(vk)); }
};

// Repeat of a held direction (0 = none), as in the settings panels: on press, then after 0.4 s every 60 ms. Returns
// the direction when it fires, else 0.
struct Repeat {
    int was = 0; DWORD next = 0;
    bool first = false;                       // this one is the press itself, not a repeat
    int operator()(int dir) {
        DWORD now = GetTickCount();
        bool fire = false;
        if (dir && dir != was) { fire = true; next = now + 400; }
        else if (dir && now - next < 0x80000000u) { fire = true; next = now + 60; }
        first = dir && dir != was;
        was = dir;
        return fire ? dir : 0;
    }
};

// A field of view changed by `delta` degrees, kept inside 1..179 (a projection needs 0 < fov < 180).
inline float zoom(float fovDeg, float delta) {
    float f = fovDeg + delta;
    return f < 1 ? 1 : f > 179 ? 179 : f;
}

// Mouse-wheel speed: `notches` = wheel delta / WHEEL_DELTA (up = faster), `step` per notch (1.25 in every camera).
inline float wheelSpeed(float speed, float notches, float step) { return speed * powf(step, notches); }

inline float clamp1(float v) { return v > 1 ? 1 : v < -1 ? -1 : v; }

}  // namespace fc
