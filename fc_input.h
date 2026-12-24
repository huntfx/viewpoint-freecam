// Shared free-camera code: key polling and the behaviour every camera shares. Header-only; 32- and 64-bit.
#pragma once
#include "fc_log.h"
#include <math.h>

namespace fc {

inline bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// Edge detector: true once when the key goes down (and `enable` holds).
struct Press {
    bool was = false;
    bool operator()(int vk, bool enable = true) {
        bool d = enable && down(vk);
        bool fire = d && !was;
        was = d;
        return fire;
    }
};

// Held-key repeat as in the settings panels: fires on press, then after 0.4 s every 60 ms.
struct Repeat {
    bool was = false; DWORD next = 0;
    bool operator()(int vk, bool repeat = true) {
        bool d = down(vk), fire = false;
        DWORD now = GetTickCount();
        if (d && !was) { fire = true; next = now + 400; }
        else if (d && repeat && now - next < 0x80000000u) { fire = true; next = now + 60; }
        was = d;
        return fire;
    }
};

// Z / X zoom (field of view), as in every camera: Z narrows, X widens, 30 degrees a second while held.
// Returns the new field of view in degrees, kept inside 1..179 (a projection needs 0 < fov < 180).
constexpr float kZoomDegPerSec = 30.0f;
inline bool zoomHeld() { return down('Z') || down('X'); }
inline float zoom(float fovDeg, float dt) {
    int zx = (int)down('X') - (int)down('Z');
    if (!zx) return fovDeg;
    float f = fovDeg + zx * kZoomDegPerSec * dt;
    return f < 1 ? 1 : f > 179 ? 179 : f;
}

// Q / E roll, as in every camera that can roll: E = clockwise, degrees a second while held (before Shift / Alt).
constexpr float kRollDegPerSec = 45.0f;

// Mouse-wheel speed: `notches` = wheel delta / WHEEL_DELTA (up = faster), `step` per notch (1.25 in every camera).
inline float wheelSpeed(float speed, float notches, float step) { return speed * powf(step, notches); }

}  // namespace fc
