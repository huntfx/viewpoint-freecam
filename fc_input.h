// Shared free-camera code: key presses, held-key repeat, zoom and wheel speed. Header-only; 32- and 64-bit.
#pragma once
#include "fc_log.h"
#include <math.h>

namespace fc {

inline bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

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
