// Shared free-camera code: what the player asks for this frame, keyboard and controller together. Header-only; 32- and
// 64-bit.
//
// Every camera calls fc::controls() once a frame and uses only the result, so a key, a button and the rules around
// them (faster / slower, what works the panel) are written once, here. Only reading the mouse stays with each game:
// each gets its movement from somewhere else; what it does with it is mouseLook().
//
//   fc::Controls in = fc::controls(cameraOn, gameFocused);
//   if (in.open) ...                              // buttons just pressed
//   fc::Look mouse = fc::mouseLook(dx, dy);       // counts since the last frame, + = right / down
//   yaw += in.lookRight * dt + mouse.right;       // rates: times the frame time
//   position += forward * in.fwd * speed * in.speed * dt;
#pragma once
#include "fc_input.h"
#include "fc_pad.h"

namespace fc {

struct Controls {
    float fwd = 0, right = 0, up = 0;         // -1..1
    float speed = 1;                          // factor on the flying speed (Fast / Slow held)
    float lookRight = 0, lookUp = 0;          // degrees a second (right stick)
    float roll = 0;                           // degrees a second, + = clockwise; Fast / Slow counted in
    float zoom = 0;                           // degrees of field of view a second, + = wider
    bool fast = false, slow = false;          // held
    bool open = false, exit = false, pause = false, panel = false;   // just pressed
    bool reset = false;                       // just pressed: the panel's selected row
    int panelKey = 0;                         // VK_UP / DOWN / LEFT / RIGHT pressed or repeating (panel shown or hidden)
    bool panelRepeat = false;                 // panelKey comes from holding it down
    float steps = 1;                          // how many steps panelKey changes a row by (panelSteps)
};

// Where a game differs; set before the first frame.
struct ControlOptions {
    bool altFliesSlow = true;                 // false = the game needs Alt: as the Slow key it only makes the panel's steps smaller
};
inline ControlOptions g_controlOptions;

// ---- which device is being used: the panel names its buttons and shows its look sensitivity ----
// The controller while it is used and the keyboard / mouse isn't, and the other way round; with both or neither it stays
// as it was. Followed with the camera off too, so the panel opens right.
inline bool g_padInUse;
inline float g_mouseMoved;                    // counts lately (mouseLook adds, deviceFrame lets it fade)
constexpr float kMouseMoved = 10;             // less than this in half a second or so: a bump, not use
constexpr float kStickMoved = 0.3f;           // same for a stick that doesn't rest in the middle

// Any key or mouse button, except the one that opens the camera: a controller player has to use that one.
inline bool keyboardUsed() {
    for (int vk = 1; vk <= VK_OEM_102; vk++) {
        if (vk == VK_CANCEL || vk == 0x07 || vk == K.open || (vk >= 0xC1 && vk <= 0xDA)) continue;   // 0xC3-0xDA: controllers
        if (down(vk)) return true;
    }
    return false;
}
inline void deviceFrame(const pad::State& p) {
    static DWORD last;
    DWORD now = GetTickCount();
    float moved = g_mouseMoved;
    g_mouseMoved *= expf(-(float)(now - last) / 500.0f);
    last = now;
    float far_ = K.padDeadZone > kStickMoved ? K.padDeadZone : kStickMoved;
    auto out = [&](float x, float y) { return x * x + y * y > far_ * far_; };
    bool padUsed = p.buttons || p.lt > pad::kTriggerDead || p.rt > pad::kTriggerDead || out(p.lx, p.ly) || out(p.rx, p.ry);
    bool keysUsed = moved > kMouseMoved || keyboardUsed();
    if (padUsed != keysUsed) g_padInUse = padUsed;
}

// The mouse's turn this frame, in degrees: MouseSensitivity and InvertY applied. dx / dy: counts, + = right / down.
struct Look { float right, up; };
inline Look mouseLook(float dx, float dy) {
    g_mouseMoved += fabsf(dx) + fabsf(dy);
    return {dx * K.mouseSens, (K.invertY ? dy : -dy) * K.mouseSens};
}

constexpr float kFast = 4.0f, kSlow = 0.25f;             // flying
constexpr float kRollFast = 2.0f, kRollSlow = 0.25f;     // rolling
constexpr float kZoomDegPerSec = 30.0f;

// Every key the camera uses: keep these from the game while it's on.
inline bool cameraKey(int vk) {
    const int keys[] = {K.open, K.exit, K.panel, K.pause, K.forward, K.back, K.left, K.right, K.up, K.down, K.zoomIn,
                        K.zoomOut, K.rollLeft, K.rollRight, K.fast, K.slow, K.reset, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT};
    if (vk == VK_F4 && down(VK_MENU)) return false;   // Alt+F4 still closes the game
    for (int k : keys) if (sameKey(vk, k)) return true;
    return false;
}

// Steps a press changes a panel row by: Fast 5, Slow a fifth.
inline float panelSteps(bool fast, bool slow) { return fast ? 5.0f : slow ? 0.2f : 1.0f; }
inline float panelSteps() { return panelSteps(down(K.fast), down(K.slow)); }   // the keyboard's

// The Exit key closes the camera as it goes down, so without this the game would see the rest of that press (still held,
// repeats, or the press itself arriving late) and open its pause menu. True until the key is let go; at least 300 ms, for
// a press that arrives late. For cameras that read the keys here (KeysPolled): ask when the game reads its keys.
inline volatile LONG g_exitPressed;           // GetTickCount of the press, 0 = none to hide
inline bool exitKeyHidden() {
    DWORD at = (DWORD)g_exitPressed;
    if (!at) return false;
    if (GetTickCount() - at < 300 || down(K.exit)) return true;
    InterlockedCompareExchange(&g_exitPressed, 0, (LONG)at);
    return false;
}

// KeysFromMessages: the game's window procedure handles key presses (Open, Exit, Pause, the panel) itself, because
// that is also where it hides them from the game; here they come from the controller only. Held keys are always read.
enum KeySource { KeysPolled, KeysFromMessages };

inline Controls controls(bool cameraOn, bool focused, KeySource keys = KeysPolled) {
    struct Action {   // a key or a controller button
        Press key, button;
        bool operator()(int vk, bool buttonDown) { bool k = key.edge(down(vk)), b = button.edge(buttonDown); return k || b; }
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
         pReset = reset(polled ? K.reset : 0, held(K.padReset));
    if (polled) {
        exitKeyHidden();                      // ends it once the key is up, even if the game doesn't ask
        if (pExit && cameraOn && focused && down(K.exit)) InterlockedExchange(&g_exitPressed, (LONG)(GetTickCount() | 1));
    }
    bool ad = polled && cameraOn && focused;
    int keyDir = arrows(ad ? dirOf(down(VK_UP), down(VK_DOWN), down(VK_LEFT), down(VK_RIGHT)) : 0);
    int padDir = dpad(cameraOn && focused ? dirOf(held(PAD_UP), held(PAD_DOWN), held(PAD_LEFT), held(PAD_RIGHT)) : 0);

    Controls c;
    if (!focused) return c;
    deviceFrame(p);
    c.open = pOpen;
    if (!cameraOn) return c;
    c.exit = pExit; c.pause = pPause; c.panel = pPanel && !(K.panel == VK_TAB && down(VK_MENU)); c.reset = pReset;
    c.fast = down(K.fast) || held(K.padFast);
    c.slow = !c.fast && ((down(K.slow) && (o.altFliesSlow || plainKey(K.slow) != VK_MENU)) || held(K.padSlow));

    float sx, sy, rx, ry;
    pad::stick(p.lx, p.ly, &sx, &sy);
    pad::stick(p.rx, p.ry, &rx, &ry);
    c.fwd = clamp1(keyPair(K.forward, K.back) + sy);
    c.right = clamp1(keyPair(K.right, K.left) + sx);
    c.up = clamp1(keyPair(K.up, K.down) + amount(K.padUp) - amount(K.padDown));
    c.speed = c.fast ? kFast : c.slow ? kSlow : 1.0f;
    c.lookRight = rx * K.padLookSpeed;
    c.lookUp = (K.padInvertY ? -ry : ry) * K.padLookSpeed;
    c.roll = clamp1(keyPair(K.rollRight, K.rollLeft) + amount(K.padRollRight) - amount(K.padRollLeft)) * K.rollSpeed *
             (c.fast ? kRollFast : c.slow ? kRollSlow : 1.0f);
    c.zoom = clamp1(keyPair(K.zoomOut, K.zoomIn) + amount(K.padZoomOut) - amount(K.padZoomIn)) * kZoomDegPerSec;
    c.panelKey = padDir ? padDir : keyDir;
    c.steps = panelSteps(c.fast, c.slow || down(K.slow));
    c.panelRepeat = padDir ? !dpad.first : keyDir && !arrows.first;
    return c;
}

}  // namespace fc
