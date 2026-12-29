// Shared free-camera code: what the player asks for this frame, keyboard and controller together. Header-only; 32- and
// 64-bit.
//
// Every camera calls fc::controls() once a frame and uses only the result, so a key, a button and the rules around
// them (faster / slower, what the panel takes over) are written once, here. Only the mouse stays with each game: each
// gets its movement from somewhere else.
//
//   fc::Controls in = fc::controls(cameraOn, gameFocused, panelShown);
//   if (in.open) ...                              // buttons just pressed
//   yaw += in.lookRight * dt + mouse;             // rates: times the frame time
//   position += forward * in.fwd * speed * in.speed * dt;
#pragma once
#include "fc_input.h"
#include "fc_pad.h"

namespace fc {

struct Controls {
    float fwd = 0, right = 0, up = 0;         // -1..1
    float speed = 1;                          // factor on the flying speed (Fast / Slow held)
    float lookRight = 0, lookUp = 0;          // degrees a second (arrow keys, right stick)
    float roll = 0;                           // degrees a second, + = E, clockwise; Fast / Slow counted in
    float zoom = 0;                           // degrees of field of view a second, + = wider
    int notches = 0;                          // speed steps this frame, as wheel notches (D-pad)
    bool fast = false, slow = false;          // held
    bool open = false, exit = false, pause = false, panel = false;   // just pressed
    bool reset = false;                       // just pressed: the panel's row (with fast: all), or roll and zoom
    int panelKey = 0;                         // panel shown: VK_UP / DOWN / LEFT / RIGHT pressed or repeating
    bool panelRepeat = false;                 // panelKey comes from holding it down
};

// Where a game differs; set before the first frame.
struct ControlOptions {
    int slowKey = VK_MENU;                    // 0 = no slow key (the game needs Alt)
    float arrowYaw = 90, arrowPitch = 60;     // arrow keys, degrees a second
};
inline ControlOptions g_controlOptions;

constexpr float kFast = 4.0f, kSlow = 0.25f;             // flying
constexpr float kRollFast = 2.0f, kRollSlow = 0.25f;     // rolling
constexpr float kZoomDegPerSec = 30.0f;

// KeysFromMessages: the game's window procedure handles key presses (Open, Exit, Pause, the panel) itself, because
// that is also where it hides them from the game; here they come from the controller only. Held keys are always read.
enum KeySource { KeysPolled, KeysFromMessages };

inline Controls controls(bool cameraOn, bool focused, bool panelShown, KeySource keys = KeysPolled) {
    struct Action {   // a key or a controller button
        Press key, button;
        bool operator()(int vk, bool buttonDown) { bool k = key.edge(vk && down(vk)), b = button.edge(buttonDown); return k || b; }
    };
    static Action open, exit, pause, panel, reset;
    static Repeat arrows, dpad;
    const bool polled = keys == KeysPolled;
    const ControlOptions& o = g_controlOptions;

    pad::holdBack(cameraOn);
    pad::State p = pad::state(cameraOn);
    auto amount = [&](int binding) { return pad::amount(p, binding); };   // 0..1: a trigger's travel, else 0 or 1
    auto held = [&](int binding) { return pad::held(p, binding); };
    auto keyPair = [](int plus, int minus) { return (float)(down(plus) - down(minus)); };
    auto dirOf = [](bool u, bool d, bool l, bool r) { return u ? VK_UP : d ? VK_DOWN : l ? VK_LEFT : r ? VK_RIGHT : 0; };

    // Presses are followed even when they don't count, so something held meanwhile isn't a press later.
    bool pOpen = open(polled ? K.open : 0, held(K.padOpen)), pExit = exit(polled ? K.exit : 0, held(K.padExit)),
         pPause = pause(polled ? K.pause : 0, held(K.padPause)), pPanel = panel(polled ? K.panel : 0, held(K.padPanel)),
         pReset = reset(polled ? 'R' : 0, held(K.padReset));
    bool ad = polled && cameraOn && focused && panelShown;
    int keyDir = arrows(ad ? dirOf(down(VK_UP), down(VK_DOWN), down(VK_LEFT), down(VK_RIGHT)) : 0);
    int padDir = dpad(cameraOn && focused ? dirOf(held(PAD_UP), held(PAD_DOWN), held(PAD_LEFT), held(PAD_RIGHT)) : 0);

    Controls c;
    if (!focused) return c;
    c.open = pOpen;
    if (!cameraOn) return c;
    c.exit = pExit; c.pause = pPause; c.panel = pPanel; c.reset = pReset;
    c.fast = down(VK_SHIFT) || held(K.padFast);
    c.slow = !c.fast && ((o.slowKey && down(o.slowKey)) || held(K.padSlow));

    float sx, sy, rx, ry;
    pad::stick(p.lx, p.ly, &sx, &sy);
    pad::stick(p.rx, p.ry, &rx, &ry);
    c.fwd = clamp1(keyPair('W', 'S') + sy);
    c.right = clamp1(keyPair('D', 'A') + sx);
    c.up = clamp1(keyPair(VK_SPACE, VK_CONTROL) + amount(K.padUp) - amount(K.padDown));
    c.speed = c.fast ? kFast : c.slow ? kSlow : 1.0f;
    c.lookRight = rx * K.padLookSpeed;
    c.lookUp = (K.padInvertY ? -ry : ry) * K.padLookSpeed;
    c.roll = clamp1(keyPair('E', 'Q') + amount(K.padRollRight) - amount(K.padRollLeft)) * K.rollSpeed *
             (c.fast ? kRollFast : c.slow ? kRollSlow : 1.0f);
    c.zoom = clamp1(keyPair('X', 'Z') + amount(K.padZoomOut) - amount(K.padZoomIn)) * kZoomDegPerSec;
    if (panelShown) {
        c.panelKey = padDir ? padDir : keyDir;
        c.panelRepeat = padDir ? !dpad.first : keyDir && !arrows.first;
    }
    else {
        c.lookRight += keyPair(VK_RIGHT, VK_LEFT) * o.arrowYaw;
        c.lookUp += keyPair(VK_UP, VK_DOWN) * o.arrowPitch;
        c.notches = (padDir == VK_UP) - (padDir == VK_DOWN);
    }
    return c;
}

}  // namespace fc
