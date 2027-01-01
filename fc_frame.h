// FreeRotation (shared setting): the camera as three directions turned about each other, as in a spaceship.
// A game keeps its own level-mode state (forward + roll, or yaw / pitch / roll); while FreeRotation is on it builds a
// Frame from that state once, turns the Frame each frame, writes its view from the Frame and fills its level state back
// in from it (fc::levelFrom), so the panel's roll and the switch back to level mode carry on without a jump.
#pragma once
#include <math.h>

namespace fc {

struct D3 { double x, y, z; };
inline D3 operator+(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline D3 operator*(D3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
inline double dot3(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline D3 norm3(D3 a) { double l = sqrt(dot3(a, a)); return l > 1e-12 ? a * (1.0 / l) : a; }

// f = view direction, r = screen right, u = screen up (all unit, at right angles). Handedness is whatever the game's
// own vectors had: nothing here builds one direction from the other two with a cross product.
struct Frame {
    D3 f, r, u;
    // Turns `a` towards `b` by `deg` degrees (both change; the third direction stays).
    static void turn(D3& a, D3& b, double deg) {
        double k = 3.14159265358979 / 180.0, c = cos(deg * k), s = sin(deg * k);
        D3 na = a * c + b * s, nb = b * c - a * s;
        a = na; b = nb;
    }
    // Look right / up by the given degrees, then roll `rollUpToRight` degrees: positive turns the screen-up direction
    // towards screen right (each game passes its own level roll's sign, so Q / E turn the same way in both modes).
    void look(double right, double up, double rollUpToRight) {
        if (right) turn(f, r, right);
        if (up) turn(f, u, up);
        if (rollUpToRight) turn(u, r, rollUpToRight);
        tidy();
    }
    // Keeps the three at right angles and of length 1 (rounding builds up over many small turns).
    void tidy() {
        f = norm3(f);
        r = norm3(r - f * dot3(r, f));
        u = norm3(u - f * dot3(u, f) - r * dot3(u, r));
    }
};

// Level-mode roll (degrees) and forward that give this frame, for a world up `w`: roll = the angle from the level up to
// the frame's up, positive towards the level right `levelRight` (the game's own right for its forward, at no roll).
// Returns false (nothing filled in) within `limitDeg` of straight up / down, where level mode can't say.
inline bool levelRoll(const Frame& fr, D3 w, D3 levelRight, double limitDeg, double* rollDeg) {
    double k = 3.14159265358979 / 180.0;
    if (fabs(dot3(fr.f, w)) > cos(limitDeg * k)) return false;
    D3 un = norm3(w - fr.f * dot3(fr.f, w));
    *rollDeg = atan2(dot3(fr.u, levelRight), dot3(fr.u, un)) / k;
    return true;
}

// Level mode's roll stops at 90 degrees either way. Use it on every change of the roll in level mode (keys and panel) and
// on the roll taken over from free rotation, so a view that went over the top doesn't stay upside down.
inline double capRoll(double rollDeg) { return fmax(-90.0, fmin(90.0, rollDeg)); }

// Level mode stops 1 degree from straight up / down. For cameras that turn a direction instead of keeping a pitch: how much
// of a tilt (degrees, + = up) is left to do. sinPitch: the view direction's part along world up.
inline double capTilt(double sinPitch, double tilt) {
    double pitch = asin(fmax(-1.0, fmin(1.0, sinPitch))) * 180.0 / 3.14159265358979;
    return fmax(-89.0, fmin(89.0, pitch + tilt)) - pitch;
}

// Unreal Engine rotators (degrees; X forward, Y right, Z up): FRotationMatrix's axes, and back as FMatrix::Rotator
// does it. The way back is exact everywhere (straight up / down included), so an Unreal camera can write the rotator
// it gets from a Frame every frame. Positive roll turns up towards right.
inline Frame ueFrame(double pitch, double yaw, double roll) {
    double k = 3.14159265358979 / 180.0;
    double sp = sin(pitch * k), cp = cos(pitch * k), sy = sin(yaw * k), cy = cos(yaw * k), sr = sin(roll * k), cr = cos(roll * k);
    return {{cp * cy, cp * sy, sp},
            {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp},
            {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp}};
}
inline void ueRotator(const Frame& fr, double* pitch, double* yaw, double* roll) {
    double k = 3.14159265358979 / 180.0;
    *pitch = atan2(fr.f.z, sqrt(fr.f.x * fr.f.x + fr.f.y * fr.f.y)) / k;
    *yaw = atan2(fr.f.y, fr.f.x) / k;
    D3 sy = {-sin(*yaw * k), cos(*yaw * k), 0};   // right of the same pitch / yaw with no roll
    *roll = atan2(dot3(fr.u, sy), dot3(fr.r, sy)) / k;
}

}  // namespace fc
