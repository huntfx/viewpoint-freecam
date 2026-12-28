// God of War (2018, PC): viewpoint-freecam free camera. Stand-in xinput1_4.dll (same scheme as games/redout).
//
// Loaded as xinput1_4.dll next to GoW.exe (install.ps1 puts it there; the game imports that Windows DLL, and Windows
// looks in the exe's folder first). Every export jumps to the original (stubs from proxies/xinput1_4/, fc_proxy.h).
//
// How it works (addresses for the 2022-05-25 exe; every function's first bytes are checked before use):
//  - The camera rides on the game's own photo mode, which already pauses the game and has its own camera.
//  - Photo mode's per-frame controller (exe+0x491190) gets a detour at its start (15 bytes, no rip-relative code):
//    before it runs we read the keys; after it runs we hand our view to the photo camera.
//  - F5 on: the controller starts photo mode itself when the counter at exe+0x118E05C is 0 (it is -1 otherwise), so
//    we set it to 0 just before the controller runs. F5 / Esc off: we call photo mode's stop (exe+0x4895F0) before
//    the controller runs, as the game's own exit does.
//  - Photo camera: object pointer at exe+0x2D4E338; its view = 4 rows (right, up, back, position; Y up) kept at
//    exe+0x25B2C30 and handed over by setTransform(cam, rows) (exe+0x553B90), plus a focal length (exe+0x2D286D4)
//    via setFocal(cam, focal) (exe+0x4CB9B0); fov = 2 atan(12.7 base / focal), base = [exe+0x22A93D8]+0x150.
//    The same rows also go to exe+0x5CF910(exe+0x118DED0, rows), as photo mode does (listener / culling, inferred).
//  - Photo mode keeps its camera within a radius of Kratos (float exe+0x118DCEC, 10 m); set very large while on.
//  - Input: the game reads keyboard and mouse as raw input (WM_INPUT) in its window procedure. The window is
//    subclassed: while the camera is on, the camera's keys and all mouse input don't reach the game, and the mouse
//    movement and wheel are read from the same messages.
//  - FreeRotation (shared setting, panel row): turns about the camera's own axes (fc_frame.h); yaw / pitch / roll
//    follow it.
// Settings: %APPDATA%\viewpoint-freecam\settings.ini + GodOfWar.ini; log: %LOCALAPPDATA%\viewpoint-freecam\logs\GodOfWar.log.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "proxies/xinput1_4/stub_names.h"
#include "freecam_common.h"
using fc::logf;
using fc::down;

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

extern "C" void* g_real[];

static const int BUILD = 10;

// ---- addresses (RVAs in the 2022-05-25 GoW.exe) ----
const u32 F_CONTROLLER = 0x491190, F_START = 0x489700, F_STOP = 0x4895F0, F_SET_TRANSFORM = 0x553B90,
          F_SET_FOCAL = 0x4CB9B0, F_LISTENER = 0x5CF910, F_CAM_UPDATE = 0x48BD50, F_FIND_OBJECT = 0x423190;
const u32 G_STATE = 0x2D28B04,      // u16: 0 off, 1 starting, 2 on
          G_COUNTER = 0x118E05C,    // int: 0 = start photo mode at the controller's next run
          G_CAM = 0x2D4E338,        // photo camera object
          G_ROWS = 0x25B2C30,       // 4 x float4: right, up, back, position
          G_FOCAL = 0x2D286D4,      // float: photo camera focal length
          G_TETHER = 0x118DCEC,     // float: photo camera's radius around Kratos (10)
          G_SETTINGS = 0x22A93D8,   // pointer; +0x150 = float base for focal <-> fov
          G_LISTENER = 0x118DED0,   // object passed to F_LISTENER
          G_BLOCKED = 0x22E7947,    // u8: photo mode start refuses while set
          G_CAM_CLIENT = 0x2D4E5D8, // pointer; +0x338 = the game camera photo mode starts from
          G_HERO = 0x22E7D50,       // pointer: Kratos; 0 in the main menu
          G_HANDLES = 0x22A98C0,    // 64 pointers: object tables that handles are looked up in
          G_SKIP_UI2D = 0x123B769,  // u8: developer switch, 1 = the UIOrthoHUD pass (menus, HUD) is not queued (0x140427799)
          G_SKIP_UI3D = 0x123B75F;  // u8: the same for the UIPerspCam pass (UI placed in the world) (0x14042775F)

struct Sig { const char* name; u32 rva; u8 bytes[16]; };
static const Sig kSigs[] = {
    {"controller", F_CONTROLLER, {0x48, 0x8B, 0xC4, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0xA0, 0x02, 0x00, 0x00, 0x48}},
    {"stop", F_STOP, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8B, 0x05, 0x0B, 0x0C, 0xBD, 0x00, 0x48, 0x33, 0xC4}},
    {"start", F_START, {0x48, 0x8B, 0xC4, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xA8, 0x98}},
    {"setTransform", F_SET_TRANSFORM, {0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x10, 0x49, 0x89, 0x6B, 0x18, 0x49, 0x89, 0x73, 0x20, 0x57}},
    {"setFocal", F_SET_FOCAL, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x05, 0x1B, 0xDA, 0xDD, 0x01, 0x48, 0x8B, 0xD9}},
    {"listener", F_LISTENER, {0x40, 0x55, 0x48, 0x8D, 0x6C, 0x24, 0xD0, 0x48, 0x81, 0xEC, 0x30, 0x01, 0x00, 0x00, 0x48, 0x8B}},
    {"camUpdate", F_CAM_UPDATE, {0x40, 0x55, 0x48, 0x8D, 0xAC, 0x24, 0x50, 0xFF, 0xFF, 0xFF, 0x48, 0x81, 0xEC, 0xB0, 0x01, 0x00}},
    {"findObject", F_FIND_OBJECT, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0x05, 0x1C, 0x8E, 0xE1, 0x00}},
};
const int PROLOGUE = 15;   // controller bytes moved to the trampoline: mov rax,rsp / push rdi / push r14 / push r15 / sub rsp,2A0h

static u8* g_base;
template <class T> static T* at(u32 rva) { return (T*)(g_base + rva); }

typedef void (*VoidFn)();
typedef void (*SetTransformFn)(void* cam, const float* rows);
typedef void (*SetFocalFn)(void* cam, float focal);
typedef void (*ListenerFn)(void* obj, const float* rows);
typedef void* (*FindObjectFn)(const char* name);
static VoidFn g_controllerOrig;   // trampoline: the moved bytes, then on into the game's controller

// ---- settings (GodOfWar.ini) ----
static struct {
    float speed = 8.0f;    // metres a second
    float mouse = 0.1f;    // degrees per mouse count
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
    {"Camera", "MouseSensitivity", fc::ST_FLOAT, &S.mouse, 0, "Mouse look: degrees per mouse count."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static volatile LONG g_settingsLoaded;

// ---- small vector maths ----
struct V3 { double x, y, z; };
static V3 v3(const float* p) { return {p[0], p[1], p[2]}; }
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator-(V3 a) { return {-a.x, -a.y, -a.z}; }
static V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
static double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V3 norm(V3 a) { double l = sqrt(dot(a, a)); return l > 1e-12 ? a * (1.0 / l) : a; }
static void put(float* p, V3 a) { p[0] = (float)a.x; p[1] = (float)a.y; p[2] = (float)a.z; }
static const V3 kUp = {0, 1, 0};
static const double kRad = 3.14159265358979 / 180.0;

// ---- camera state ----
static struct {
    bool on;            // our camera is on
    bool startedByUs;   // photo mode was opened by F5 (so F5 off closes it again)
    bool hideUi;        // the game's UI passes are skipped while the camera is on (H toggles)
    bool needInit;
    V3 pos;
    double yaw, pitch, roll;   // degrees; forward = (cos p sin y, sin p, cos p cos y)
    bool fr;            // FreeRotation: the view is the frame below (yaw / pitch / roll are filled in from it)
    fc::Frame F;
    double hand;        // +1 if right x up = back (right-handed rows), else -1
    double yawSign;     // +1 if a growing yaw turns towards the right row
    float w[4];         // w components of the four rows at the start
    float speed;
    float fov, fovGame; // degrees: ours (once Z / X / the panel changed it) and the game's at the start
    bool fovSet;
    float tetherSaved;
    LARGE_INTEGER last;
    volatile LONG mx, my, wheel;   // raw mouse counts and wheel units since the last frame (window procedure)
} C;

static bool game_focused() {
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

static float base_for_focal() {
    u8* s = *at<u8*>(G_SETTINGS);
    float b = s ? *(float*)(s + 0x150) : 1.0f;
    return b > 0 ? b : 1.0f;
}
static float focal_to_fov(float focal) { return (float)(2.0 * atan(12.7 * base_for_focal() / focal) / kRad); }
static float fov_to_focal(float fov) { return (float)(12.7 * base_for_focal() / tan(fov * 0.5 * kRad)); }

// ---- window: keys / mouse held back from the game while the camera is on ----
static HWND g_hwnd;
static WNDPROC g_origProc;

static bool camera_key(UINT vk) {
    if ((int)vk == fc::K.open || (int)vk == fc::K.exit || (int)vk == fc::K.panel || (int)vk == fc::K.hud) return true;
    switch (vk) {
    case 'W': case 'A': case 'S': case 'D': case 'Q': case 'E': case 'Z': case 'X': case 'R':
    case VK_SPACE: case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_MENU: case VK_LMENU: case VK_RMENU: case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_F9:
        return true;
    }
    return false;
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT) {
        alignas(8) u8 buf[sizeof(RAWINPUT) + 64];
        UINT size = sizeof buf;
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
            RAWINPUT* ri = (RAWINPUT*)buf;
            if (ri->header.dwType == RIM_TYPEKEYBOARD) {
                UINT vk = ri->data.keyboard.VKey;
                bool up = (ri->data.keyboard.Flags & RI_KEY_BREAK) != 0;
                // F5 never reaches the game; the other camera keys only while it is on (key-ups always pass).
                if (!up && ((int)vk == fc::K.open || (C.on && camera_key(vk)))) return DefWindowProcA(h, msg, wp, lp);
            } else if (ri->header.dwType == RIM_TYPEMOUSE && C.on) {
                const RAWMOUSE& m = ri->data.mouse;
                if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                    InterlockedAdd(&C.mx, m.lLastX);
                    InterlockedAdd(&C.my, m.lLastY);
                }
                if (m.usButtonFlags & RI_MOUSE_WHEEL) InterlockedAdd(&C.wheel, (SHORT)m.usButtonData);
                return DefWindowProcA(h, msg, wp, lp);
            }
        }
    }
    if (C.on) {
        if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && camera_key((UINT)wp)) return 0;
        if (msg == WM_MOUSEWHEEL) return 0;
    }
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && (int)wp == fc::K.open) return 0;
    return CallWindowProcA(g_origProc, h, msg, wp, lp);
}

static BOOL CALLBACK find_window(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r;
    GetClientRect(h, &r);
    if (r.right - r.left < 320) return TRUE;
    g_hwnd = h;
    return FALSE;
}

static void hook_window() {
    if (g_origProc) return;
    static DWORD nextTry;
    DWORD now = GetTickCount();
    if (now - nextTry >= 0x80000000u) return;
    nextTry = now + 1000;
    g_hwnd = nullptr;
    EnumWindows(find_window, 0);
    if (!g_hwnd) return;
    g_origProc = (WNDPROC)SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, (LONG_PTR)wnd_proc);
    char cls[64] = "";
    GetClassNameA(g_hwnd, cls, sizeof cls);
    logf("game window %p (class %s) subclassed: %s", g_hwnd, cls, g_origProc ? "ok" : "failed");
}

// ---- logging ----
static void log_rows(const char* when) {
    const float* r = at<float>(G_ROWS);
    logf("%s: photo state %d, camera %p, focal %.3f (fov %.2f), tether %.1f, blocked %d", when, *at<u16>(G_STATE),
         *at<void*>(G_CAM), *at<float>(G_FOCAL), focal_to_fov(*at<float>(G_FOCAL)), *at<float>(G_TETHER), *at<u8>(G_BLOCKED));
    for (int i = 0; i < 4; i++)
        logf("  row %d: %10.4f %10.4f %10.4f %10.4f", i, r[4 * i], r[4 * i + 1], r[4 * i + 2], r[4 * i + 3]);
}

// ---- our camera ----
static V3 forward_of(double yaw, double pitch) {
    double cp = cos(pitch * kRad);
    return {cp * sin(yaw * kRad), sin(pitch * kRad), cp * cos(yaw * kRad)};
}
static V3 level_right(V3 f) { return norm(cross(f, kUp)) * C.hand; }
static fc::D3 d3(V3 a) { return {a.x, a.y, a.z}; }
static V3 v3(fc::D3 a) { return {a.x, a.y, a.z}; }

// The level view as a frame {forward, right row, up row}. Roll (E = +) turns up towards the right row (build 7 had it
// the other way, and Q / E were reversed in game).
static fc::Frame level_frame() {
    V3 f = forward_of(C.yaw, C.pitch);
    V3 rn = level_right(f), un = cross(rn, f) * C.hand;
    double cr = cos(C.roll * kRad), sr = sin(C.roll * kRad);
    return {d3(f), d3(rn * cr - un * sr), d3(un * cr + rn * sr)};
}
// yaw / pitch / roll from the frame, except within 1 degree of straight up / down (they keep their last values).
static void level_from_frame() {
    V3 f = v3(C.F.f);
    double roll;
    if (!fc::levelRoll(C.F, d3(kUp), d3(level_right(f)), 1.0, &roll)) return;
    C.pitch = asin(fmax(-1.0, fmin(1.0, f.y))) / kRad;
    C.yaw = atan2(f.x, f.z) / kRad;
    C.roll = roll;
}

static void init_from_rows() {
    const float* r = at<float>(G_ROWS);
    V3 R = norm(v3(r)), U = norm(v3(r + 4)), B = norm(v3(r + 8));
    C.pos = v3(r + 12);
    for (int i = 0; i < 4; i++) C.w[i] = r[4 * i + 3];
    C.hand = dot(cross(R, U), B) >= 0 ? 1.0 : -1.0;
    V3 f = -B;
    C.pitch = asin(fmax(-1.0, fmin(1.0, f.y))) / kRad;
    C.yaw = atan2(f.x, f.z) / kRad;
    V3 rn = level_right(f), un = cross(rn, f) * C.hand;
    C.roll = atan2(-dot(R, un), dot(R, rn)) / kRad;
    C.fr = false;
    V3 dfdy = {cos(C.yaw * kRad), 0, -sin(C.yaw * kRad)};
    C.yawSign = dot(dfdy, rn) >= 0 ? 1.0 : -1.0;
    C.fovGame = focal_to_fov(*at<float>(G_FOCAL));
    if (!(C.fovGame > 1 && C.fovGame < 179)) C.fovGame = 60.0f;
    C.fov = C.fovGame;
    C.fovSet = false;
    C.speed = S.speed;
    C.tetherSaved = *at<float>(G_TETHER);
    *at<float>(G_TETHER) = 1e7f;
    QueryPerformanceCounter(&C.last);
    InterlockedExchange(&C.mx, 0);
    InterlockedExchange(&C.my, 0);
    InterlockedExchange(&C.wheel, 0);
    log_rows("camera on, start view");
    logf("start: pos %.3f %.3f %.3f, yaw %.2f pitch %.2f roll %.2f, rows %s-handed, yaw sign %+.0f, fov %.2f, speed %.2f",
         C.pos.x, C.pos.y, C.pos.z, C.yaw, C.pitch, C.roll, C.hand > 0 ? "right" : "left", C.yawSign, C.fovGame, C.speed);
}

static void write_view(void* cam) {
    fc::Frame v = C.fr ? C.F : level_frame();
    V3 f = v3(v.f), R = v3(v.r), U = v3(v.u);
    alignas(16) float rows[16];
    put(rows, R); put(rows + 4, U); put(rows + 8, -f); put(rows + 12, C.pos);
    for (int i = 0; i < 4; i++) rows[4 * i + 3] = C.w[i];
    memcpy(at<float>(G_ROWS), rows, sizeof rows);
    ((SetTransformFn)(g_base + F_SET_TRANSFORM))(cam, rows);
    if (C.fovSet) {
        float focal = fov_to_focal(C.fov);
        *at<float>(G_FOCAL) = focal;
        ((SetFocalFn)(g_base + F_SET_FOCAL))(cam, focal);
    }
    ((ListenerFn)(g_base + F_LISTENER))(at<void>(G_LISTENER), rows);
}

static float frame_dt() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
    C.last = now;
    return dt > 0.1f ? 0.1f : dt < 0 ? 0 : dt;
}

static void move(float dt, bool focused) {
    LONG mx = InterlockedExchange(&C.mx, 0), my = InterlockedExchange(&C.my, 0);
    LONG wheel = InterlockedExchange(&C.wheel, 0);
    if (wheel) {
        C.speed = fc::wheelSpeed(C.speed, (float)wheel / WHEEL_DELTA, fc::K.wheelStep);
        logf("speed %.2f m/s", C.speed);
        fc::panelRedraw();
    }
    if (!focused) return;
    bool look = _stricmp(fc::K.mouseLook, "hold") != 0 || down(VK_RBUTTON);
    bool arrows = !fc::P.visible;
    if (!look) mx = my = 0;
    float mult = down(VK_SHIFT) ? 4.0f : down(VK_MENU) ? 0.25f : 1.0f;
    if (!fc::K.freeRotation) {   // back to level mode: upright if it was upside down (fc::uprightRoll)
        if (C.fr) C.roll = fc::uprightRoll(C.roll);
        C.fr = false;
    }
    else if (!C.fr) { C.F = level_frame(); C.fr = true; }
    if (C.fr) {   // FreeRotation: about the camera's own axes; right = towards the right row, roll sign as above
        C.F.look(mx * S.mouse + (arrows ? (down(VK_RIGHT) - down(VK_LEFT)) * 90.0f * dt : 0),
                 (fc::K.invertY ? my : -my) * S.mouse + (arrows ? (down(VK_UP) - down(VK_DOWN)) * 60.0f * dt : 0),
                 (down('E') - down('Q')) * fc::K.rollSpeed * mult * dt);
        level_from_frame();
        mx = my = 0;
        arrows = false;
    }
    C.yaw += C.yawSign * (mx * S.mouse + (arrows ? (down(VK_RIGHT) - down(VK_LEFT)) * 90.0f * dt : 0));
    C.pitch += (fc::K.invertY ? my : -my) * S.mouse + (arrows ? (down(VK_UP) - down(VK_DOWN)) * 60.0f * dt : 0);
    if (C.pitch > 89) C.pitch = 89;
    if (C.pitch < -89) C.pitch = -89;
    if (C.yaw > 180) C.yaw -= 360;
    if (C.yaw < -180) C.yaw += 360;
    if (!C.fr) C.roll += (down('E') - down('Q')) * fc::K.rollSpeed * mult * dt;   // E = clockwise
    if (C.roll > 180) C.roll -= 360;
    if (C.roll < -180) C.roll += 360;
    if (fc::zoomHeld()) {
        C.fov = fc::zoom(C.fov, dt);
        C.fovSet = true;
        fc::panelRedraw();
    }
    double step = (double)C.speed * mult * dt;
    int fw = down('W') - down('S'), sd = down('D') - down('A'), ud = down(VK_SPACE) - down(VK_CONTROL);
    if (C.fr) { C.pos = C.pos + (v3(C.F.f) * fw + v3(C.F.r) * sd + v3(C.F.u) * ud) * step; return; }   // Space / Ctrl: screen up
    V3 f = forward_of(C.yaw, C.pitch);
    V3 side = level_right(f);
    C.pos = C.pos + (f * fw + side * sd + kUp * ud) * step;
}

// ---- settings panel (Tab) ----
enum { R_SPEED, R_FOV, R_ROLL, R_FREE, R_MOUSE, ROWS };
static const wchar_t* const kRowName[ROWS] = {L"Speed", L"Field of view", L"Roll", L"Free rotation", L"Mouse"};
static const wchar_t* const kRowCat[ROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera"};
static void row_text(int r, wchar_t* v, int n) {
    switch (r) {
    case R_SPEED: swprintf(v, n, L"%.2f m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00B0", C.fovSet ? C.fov : C.fovGame); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00B0", C.roll); break;
    case R_FREE: swprintf(v, n, L"%ls", fc::K.freeRotation ? L"On" : L"Off"); break;
    case R_MOUSE: swprintf(v, n, L"%.3f\u00B0", S.mouse); break;
    }
}
static void row_change(int r, int dir, bool big) {
    int k = big ? 5 : 1;
    switch (r) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, (float)(dir * k)); break;
    case R_FOV: C.fov = fmaxf(1, fminf(179, (C.fovSet ? C.fov : C.fovGame) + dir * k)); C.fovSet = true; break;
    case R_ROLL: if (C.fr) { C.F.look(0, 0, dir * k); level_from_frame(); } else C.roll += dir * k; break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; break;
    case R_MOUSE: S.mouse *= powf(1.1f, (float)(dir * k)); break;
    }
}
static void row_reset(int r) {
    switch (r) {
    case R_SPEED: C.speed = S.speed; break;
    case R_FOV: C.fov = C.fovGame; C.fovSet = false; break;
    case R_ROLL: C.roll = 0; C.fr = false; break;   // free: the frame is built again with no roll
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); break;
    case R_MOUSE: fc::readSettingNow(kSettings[1]); break;
    }
}
static bool row_dim(int r) { return r == R_FOV && !C.fovSet; }
static int status(fc::PanelLine* o, int max) {
    if (max < 2) return 0;
    o[0].name = L"Position";
    swprintf(o[0].value, 80, L"%.1f  %.1f  %.1f", C.pos.x, C.pos.y, C.pos.z);
    o[0].color = fc::col::status;
    o[1].name = L"Frame";
    swprintf(o[1].value, 80, L"%.1f ms", fc::P.frameMs);
    o[1].color = fc::col::status;
    return 2;
}
static void panel_setup() {
    fc::PanelDef& d = fc::P.def;
    d.title = L"God of War free camera";
    d.rows = ROWS;
    d.rowName = kRowName;
    d.rowCat = kRowCat;
    d.text = row_text;
    d.change = row_change;
    d.reset = row_reset;
    d.dim = row_dim;
    d.statusTitle = L"Status";
    d.statusMax = 2;
    d.status = status;
}

// ---- the controller detour (game thread) ----
static fc::Press g_open, g_exit, g_dump, g_resetKey, g_hudKey;
static u64 g_frames;
static int g_lastState = -1;
static bool g_startRequested;

// The game never writes these bytes itself, so 0 is always its own value.
static void apply_ui() {
    u8 v = C.on && C.hideUi ? 1 : 0;
    *at<u8>(G_SKIP_UI2D) = v;
    *at<u8>(G_SKIP_UI3D) = v;
}

static void turn_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    *at<float>(G_TETHER) = C.tetherSaved;
    bool stop = C.startedByUs && *at<u16>(G_STATE) != 0;
    if (stop) ((VoidFn)(g_base + F_STOP))();
    logf("camera off (%s)%s", why, stop ? "; photo mode closed" : "");
}

// The object a handle stands for, or null (same steps as the game's inlined lookup, e.g. at 0x1406F0140).
static void* from_handle(u64 h) {
    if (!(h & 1) || (h & 0xFC000000000ull)) return nullptr;
    u32 index = (u32)(h >> 18) & 0xFFFFF, table = (u16)(h >> 1);
    for (int i = 0; i < 64; i++) {
        u8* t = at<u8*>(G_HANDLES)[i];
        if (!t || *(u32*)t != table) continue;
        t += (h >> 17) & 1 ? 0x20 : 8;
        return index < *(u32*)(t + 0x10) ? (*(void***)t)[index] : nullptr;
    }
    return nullptr;
}

// Whether photo mode can start now; otherwise what is missing. Its start ends with a HUD refresh (0x1406F00F0) that
// uses three "goindicator" objects without checking they exist: once Kratos exists but the HUD's data isn't loaded yet
// (a level still loading), that crashes the game. The refresh is skipped without Kratos (main menu).
static const char* not_ready() {
    u8* client = *at<u8*>(G_CAM_CLIENT);
    if (!client || !*(void**)(client + 0x338)) return "the game camera";
    if (!*at<void*>(G_SETTINGS)) return "the camera settings";
    if (!*at<void*>(G_HERO)) return nullptr;
    static const struct { const char* name; u32 handles; } kNeeded[] = {
        {"goindicator", 0x2C2A490}, {"goindicatorDanger", 0x2C2A470}, {"goindicatorRanged", 0x2C2A450}};
    for (auto& n : kNeeded) {
        const u64* h = at<u64>(n.handles);
        if (from_handle(h[0]) && from_handle(h[1]) && from_handle(h[2])) continue;
        if (!((FindObjectFn)(g_base + F_FIND_OBJECT))(n.name)) return n.name;
    }
    return nullptr;
}

static void before_controller() {
    g_frames++;
    if (g_frames == 1) logf("photo-mode controller running");
    hook_window();
    bool focused = game_focused();
    int state = *at<u16>(G_STATE);
    if (state != g_lastState) {
        logf("photo state %d -> %d (frame %llu)", g_lastState, state, g_frames);
        g_lastState = state;
    }
    if (C.on && !C.needInit && state == 0) turn_off("the game left photo mode");
    if (g_dump(VK_F9, focused)) log_rows("F9");

    bool open = g_open(fc::K.open, focused);
    bool exit = g_exit(fc::K.exit, focused && C.on);
    if (!open && !exit) return;
    if (C.on) { turn_off(open ? "F5" : "Esc"); return; }
    if (!open) return;
    if (!InterlockedCompareExchange(&g_settingsLoaded, 0, 0)) { logf("F5: settings not loaded yet"); return; }
    if (state == 0) {
        if (const char* missing = not_ready()) { logf("F5 ignored: the game is still loading (%s missing)", missing); return; }
    }
    C.on = true;
    C.needInit = true;
    C.startedByUs = state == 0;
    C.hideUi = fc::K.hideMenus != 0;
    if (state == 0) {
        *at<int>(G_COUNTER) = 0;   // the controller starts photo mode in this same run
        g_startRequested = true;
        logf("F5: asking photo mode to start (blocked flag %d)", *at<u8>(G_BLOCKED));
    } else {
        logf("F5: taking over the game's photo mode (state %d)", state);
    }
    fc::P.visible = fc::K.panelOnStart != 0;
}

static void after_controller() {
    int state = *at<u16>(G_STATE);
    void* cam = *at<void*>(G_CAM);
    if (g_startRequested) {
        g_startRequested = false;
        if (state == 0 || !cam) {
            logf("photo mode did not start (state %d, camera %p, blocked flag %d): camera stays off", state, cam,
                 *at<u8>(G_BLOCKED));
            C.on = false;
            C.needInit = false;
        }
    }
    bool focused = game_focused();
    if (C.on && state != 0 && cam) {
        if (C.needInit) { init_from_rows(); C.needInit = false; }
        float dt = frame_dt();
        if (focused) {
            fc::panelPoll(dt);
            if (!fc::P.visible && g_resetKey('R', true)) { C.roll = 0; C.fr = false; C.fov = C.fovGame; C.fovSet = false; logf("roll and zoom reset"); }
            if (g_hudKey(fc::K.hud, true)) { C.hideUi = !C.hideUi; logf("game UI %s", C.hideUi ? "hidden" : "shown"); }
        }
        move(dt, focused);
        write_view(cam);
    }
    apply_ui();
    if (g_hwnd) fc::panelUpdate(g_hwnd, C.on);
}

static void controller_hook() {
    before_controller();
    g_controllerOrig();
    after_controller();
}

// ---- setup ----
static bool check_sigs() {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    u32 size = nt->OptionalHeader.SizeOfImage;
    if (size < G_BLOCKED + 16) { logf("the exe is too small (0x%x bytes) to be GoW.exe", size); return false; }
    bool ok = true;
    for (const Sig& s : kSigs) {
        if (memcmp(g_base + s.rva, s.bytes, sizeof s.bytes) != 0) {
            const u8* b = g_base + s.rva;
            logf("%s (exe+0x%x) not as expected: %02x %02x %02x %02x %02x %02x %02x %02x", s.name, s.rva, b[0], b[1], b[2],
                 b[3], b[4], b[5], b[6], b[7]);
            ok = false;
        }
    }
    return ok;
}

static bool install_hook() {
    u8* target = g_base + F_CONTROLLER;
    u8* tramp = (u8*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) { logf("no memory for the trampoline"); return false; }
    memcpy(tramp, target, PROLOGUE);
    u8 jmp[14] = {0xFF, 0x25, 0, 0, 0, 0};
    *(u64*)(jmp + 6) = (u64)(target + PROLOGUE);
    memcpy(tramp + PROLOGUE, jmp, sizeof jmp);
    g_controllerOrig = (VoidFn)tramp;

    u8 patch[PROLOGUE];
    memset(patch, 0x90, sizeof patch);
    *(u64*)(jmp + 6) = (u64)&controller_hook;
    memcpy(patch, jmp, sizeof jmp);
    DWORD old;
    if (!VirtualProtect(target, PROLOGUE, PAGE_EXECUTE_READWRITE, &old)) { logf("VirtualProtect failed (%lu)", GetLastError()); return false; }
    memcpy(target, patch, PROLOGUE);
    VirtualProtect(target, PROLOGUE, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, PROLOGUE);
    logf("photo-mode controller hooked (exe+0x%x)", F_CONTROLLER);
    return true;
}

static DWORD WINAPI worker(void*) {
    fc::loadSettings("GodOfWar", kSettings, kSettingCount);
    panel_setup();
    InterlockedExchange(&g_settingsLoaded, 1);
    for (int i = 0; i < 600 && !g_frames; i++) Sleep(500);
    if (!g_frames) logf("photo-mode controller has not run after 5 min: F5 only works once it runs");
    return 0;
}

// ---- stand-in xinput1_4.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog("GodOfWar");
    logf("---- viewpoint-freecam %s xinput1_4.dll build %d loaded (common code v%d)", "GodOfWar", BUILD, FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_4");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    g_base = (u8*)GetModuleHandleW(nullptr);
    // Hooked here, before the game's code runs, so no thread can be inside the bytes being replaced.
    if (!check_sigs()) logf("not hooking: this isn't the GoW.exe the camera was made for (2022-05-25)");
    else install_hook();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
