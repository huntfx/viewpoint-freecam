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
//  - Picture rows: the numbers behind photo mode's own menu, written straight in every frame. Photo mode hands them to
//    the renderer itself. Each starts at the game's value, which is put back when the camera goes off.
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

static const int BUILD = 36;

// ---- addresses (RVAs in the 2022-05-25 GoW.exe) ----
const u32 F_CONTROLLER = 0x491190, F_START = 0x489700, F_STOP = 0x4895F0, F_SET_TRANSFORM = 0x553B90,
          F_SET_FOCAL = 0x4CB9B0, F_LISTENER = 0x5CF910, F_CAM_UPDATE = 0x48BD50, F_FIND_OBJECT = 0x423190,
          F_FOCUS = 0x48B2A0,       // sets the focal distance to the nearest part of the chosen character (G_DOF_MODE >= 2)
          F_SHOW_MODEL = 0x48B0B0, F_SHOW_WORN = 0x48AD30;   // show / hide every mesh of a model; of what a character wears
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
// Photo mode's picture numbers (its menu's functions: 0x140940AF0 to 0x140940E10, SetLutIndex 0x140762AB0, SetLutWeight 0x140762A70).
const u32 G_DOF_MODE = 0x2D28AA4,   // int: 0 off, 1 focal distance set by hand, 2 + n: focus on character n of the list
          G_TARGETS = 0x4FC49A0,    // 0x28 bytes each, starting with the name: "Hero", "Son", "Monster 1", ...
          G_TARGET_COUNT = 0x2D27ACC,
          G_EXPOSURE = 0x2D28984,   // float, added to the level's own exposure; the menu allows -1 to 1, the renderer anything
          G_FILTER = 0x118DFD8,     // int: number of the colour table, -1 = none (loaded by name at 0x1404DDF30)
          G_FILTER_W = 0x105EEC8, G_FILTER_W2 = 0x2D28AE4,   // float: its weight, 0 to 1; the second is the script's copy
          G_FILTER_TABLE = 0x22A9850,   // pointer: the loaded colour table
          G_VIG_ON = 0x2D27BF7,     // u8
          G_VIG_LIGHT = 0x118DD38, G_VIG_FALLOFF = 0x118DD40, G_VIG_SIZE = 0x118DD48,   // float, then u8 "use the level's";
                                    // light: what is left of the picture's brightness at the edge, 1 = no vignette
          G_GRAIN_ON = 0x2D286C4,   // u8
          G_GRAIN = 0x118E2E8,      // float, then u8 as above; the menu shows 5 times this number
          G_SHOW_HERO = 0x118DFDC, G_SHOW_SON = 0x1188B42, G_SHOW_ENEMIES = 0x118C95A,   // u8: 1 = shown
          G_HAS_HERO = 0x2D286C5, G_HAS_SON = 0x2D27BF6;   // u8: in the list at G_TARGETS, which has Kratos, Atreus, then the rest
// Photo camera's lens, at [camera + 0x180]:
const int LENS_FOCUS = 0x98,        // float: focal distance in metres; u8 at +4 and after the f-number: 1 = use the value from elsewhere
          LENS_FSTOP = 0xA0, LENS_DOF = 0xAD, LENS_DOF2 = 0xAE;   // float; u8 depth of field on; u8 the menu clears with it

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
    {"focus", F_FOCUS, {0x4C, 0x8B, 0xDC, 0x48, 0x81, 0xEC, 0xF8, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x05, 0x57, 0xEF, 0xBC}},
    {"showModel", F_SHOW_MODEL, {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x68, 0x18, 0x56, 0x57, 0x41, 0x54, 0x41}},
    {"showWorn", F_SHOW_WORN, {0x40, 0x55, 0x56, 0x48, 0x83, 0xEC, 0x38, 0xF6, 0x81, 0x81, 0x3B, 0x00, 0x00, 0x01, 0x0F, 0xB6}},
};
const int PROLOGUE = 15;   // controller bytes moved to the trampoline: mov rax,rsp / push rdi / push r14 / push r15 / sub rsp,2A0h

static u8* g_base;
template <class T> static T* at(u32 rva) { return (T*)(g_base + rva); }

typedef void (*VoidFn)();
typedef void (*SetTransformFn)(void* cam, const float* rows);
typedef void (*SetFocalFn)(void* cam, float focal);
typedef void (*ListenerFn)(void* obj, const float* rows);
typedef void* (*FindObjectFn)(const char* name);
typedef void (*ShowFn)(void* object, bool shown);
static VoidFn g_controllerOrig;   // trampoline: the moved bytes, then on into the game's controller

// ---- settings (GodOfWar.ini) ----
static struct {
    float speed = 8.0f;    // metres a second
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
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
    bool fovSet, fovRestore;   // fovRestore: put the start lens back once (nothing else rewrites it, so just stopping keeps ours)
    float focalGame;           // the lens at the start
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

// Whether the game must not see this key press. Key-ups always pass, so nothing stays held down in the game.
static bool hold_back(UINT vk) {
    return fc::sameKey(vk, fc::K.open) || (C.on && fc::cameraKey(vk)) || (fc::sameKey(vk, fc::K.exit) && fc::exitKeyHidden());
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
                if (!up && hold_back(vk)) return DefWindowProcA(h, msg, wp, lp);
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
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && hold_back((UINT)wp)) return 0;
    if (msg == WM_MOUSEWHEEL && C.on) return 0;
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

// ---- depth of field, picture and effects ----
// A row follows the game's value until it is changed; every opening of the camera starts there again.
enum Pic { P_DOF, P_TARGET, P_FOCUS, P_BLUR, P_EXPOSURE, P_FILTER, P_FILTER_W, P_VIGNETTE, P_VIG_FALLOFF, P_VIG_SIZE, P_GRAIN,
           P_HERO, P_SON, P_ENEMIES, PICS };
static struct { float game, own; bool set, written; } g_pic[PICS];
static float pic(int i) { return g_pic[i].set ? g_pic[i].own : g_pic[i].game; }
static void pic_set(int i, float v) { g_pic[i].own = v; g_pic[i].set = true; }
static const wchar_t* const kFilter[] = {L"None", L"Atreus", L"Black and white", L"Cool", L"Cross", L"Kratos", L"Sepia", L"Vibrant",
                                         L"Warm", L"Blurange", L"Old", L"Pastel", L"Silhouette"};   // the game's number + 1
const int FILTERS = sizeof kFilter / sizeof *kFilter;
const float FOCUS_START = 5;        // metres; where the game has no depth of field of its own
const float GRAIN_SHOWN = 5;
static bool g_hid;                  // somebody was hidden since the camera opened
static float g_focusNow = FOCUS_START;   // the focal distance in use, also while it follows a character
static struct { bool ours; int mode; float focus, fstop; u8 focusFrom, fstopFrom, on, on2; } g_lensGame;   // the game's, while ours is used

static int targets() { int n = *at<int>(G_TARGET_COUNT); return n < 0 ? 0 : n > 32 ? 32 : n; }
static void target_name(int i, wchar_t* v, int n) {   // i: 0 = nobody, then the game's list
    if (i < 1 || i > targets()) { swprintf(v, n, L"Off"); return; }
    const char* name = (const char*)at<u8>(G_TARGETS) + 0x28 * (i - 1);
    if (!strncmp(name, "Hero", 16)) swprintf(v, n, L"Kratos");
    else if (!strncmp(name, "Son", 16)) swprintf(v, n, L"Atreus");
    else if (!strncmp(name, "Monster ", 8)) swprintf(v, n, L"Enemy %.8hs", name + 8);
    else swprintf(v, n, L"%.16hs", name);
}

// f-number <-> intensity (radius of the blur far behind the focus, in % of the picture's width), the same formula both ways.
// The renderer (0x140411719): radius in pixels = F^2 / (f-number (distance - F)) / 2 x picture height / sensor height, in mm.
static float lens_swap(float v, float metres) {
    u8* s = *at<u8*>(G_SETTINGS);
    float sensor = s ? 25.4f * *(float*)(s + 0x154) : 0;   // its height
    RECT rc = {};
    if (g_hwnd) GetClientRect(g_hwnd, &rc);
    float shape = rc.right > 0 && rc.bottom > 0 ? (float)rc.bottom / rc.right : 9 / 16.f;
    double F = *at<float>(G_FOCAL), gap = metres * 1000.0 - F;
    if (!(sensor > 0) || !(v > 0)) return 0;
    return (float)(50 * F * F / (v * (gap > 1 ? gap : 1)) * shape / sensor);
}

static void write_focus(u8* lens) {
    auto num = [lens](int off) -> float& { return *(float*)(lens + off); };
    auto& G = g_lensGame;
    int* mode = at<int>(G_DOF_MODE);
    bool ours = g_pic[P_DOF].set || g_pic[P_TARGET].set || g_pic[P_FOCUS].set || g_pic[P_BLUR].set;
    if (!ours) {
        if (G.ours) {
            *mode = G.mode;
            num(LENS_FOCUS) = G.focus; lens[LENS_FOCUS + 4] = G.focusFrom;
            num(LENS_FSTOP) = G.fstop; lens[LENS_FSTOP + 4] = G.fstopFrom;
            lens[LENS_DOF] = G.on; lens[LENS_DOF2] = G.on2;
            G.ours = false;
        }
        bool usable = lens[LENS_DOF] && num(LENS_FOCUS) > 0;
        float blur = usable ? lens_swap(num(LENS_FSTOP), num(LENS_FOCUS)) : 0;
        g_pic[P_DOF].game = lens[LENS_DOF] != 0;
        g_pic[P_TARGET].game = (float)(*mode >= 2 ? *mode - 1 : 0);
        g_pic[P_FOCUS].game = g_focusNow = usable ? num(LENS_FOCUS) : FOCUS_START;
        g_pic[P_BLUR].game = blur > 0 ? blur : fc::BLUR_START;
        return;
    }
    if (!G.ours) G = {true, *mode, num(LENS_FOCUS), num(LENS_FSTOP), lens[LENS_FOCUS + 4], lens[LENS_FSTOP + 4], lens[LENS_DOF], lens[LENS_DOF2]};
    bool on = pic(P_DOF) != 0;
    int target = (int)pic(P_TARGET);
    if (target > targets()) target = 0;
    *mode = !on ? 0 : target ? target + 1 : 1;
    lens[LENS_DOF] = on;
    lens[LENS_DOF2] = 0;
    if (!on) return;
    lens[LENS_FOCUS + 4] = lens[LENS_FSTOP + 4] = 0;
    if (target) ((VoidFn)(g_base + F_FOCUS))();   // from the view just written
    else num(LENS_FOCUS) = fmaxf(pic(P_FOCUS), (*at<float>(G_FOCAL) + 1) / 1000);   // closer than the lens is long: no picture
    g_focusNow = num(LENS_FOCUS);
    float fstop = lens_swap(pic(P_BLUR), g_focusNow);
    if (fstop > 0) num(LENS_FSTOP) = fstop;
}

static float pic_read(int i) {
    switch (i) {
    case P_EXPOSURE: return *at<float>(G_EXPOSURE);
    case P_FILTER: { int f = *at<int>(G_FILTER) + 1; return (float)(f > 0 && f < FILTERS ? f : 0); }
    case P_FILTER_W: return *at<float>(G_FILTER_W);
    case P_VIGNETTE: return *at<u8>(G_VIG_ON) ? 1 - *at<float>(G_VIG_LIGHT) : 0;
    case P_VIG_FALLOFF: return *at<float>(G_VIG_FALLOFF);
    case P_VIG_SIZE: return *at<float>(G_VIG_SIZE);
    case P_GRAIN: return *at<u8>(G_GRAIN_ON) ? *at<float>(G_GRAIN) * GRAIN_SHOWN : 0;
    case P_HERO: return *at<u8>(G_SHOW_HERO) != 0;
    case P_SON: return *at<u8>(G_SHOW_SON) != 0;
    case P_ENEMIES: return *at<u8>(G_SHOW_ENEMIES) != 0;
    }
    return 0;
}
static void pic_write(int i, float v) {
    auto put_own = [](u32 rva, float x) { *at<float>(rva) = x; *at<u8>(rva + 4) = 0; };   // as the menu does
    switch (i) {
    case P_EXPOSURE: *at<float>(G_EXPOSURE) = v; break;
    case P_FILTER: *at<int>(G_FILTER) = (int)v - 1; break;
    case P_FILTER_W: *at<float>(G_FILTER_W) = *at<float>(G_FILTER_W2) = v; break;
    case P_VIGNETTE: *at<u8>(G_VIG_ON) = v > 0; put_own(G_VIG_LIGHT, 1 - v); break;
    case P_VIG_FALLOFF: put_own(G_VIG_FALLOFF, v); break;
    case P_VIG_SIZE: put_own(G_VIG_SIZE, v); break;
    case P_GRAIN: *at<u8>(G_GRAIN_ON) = v > 0; put_own(G_GRAIN, v / GRAIN_SHOWN); break;
    case P_HERO: *at<u8>(G_SHOW_HERO) = v != 0; break;
    case P_SON: *at<u8>(G_SHOW_SON) = v != 0; break;
    case P_ENEMIES: *at<u8>(G_SHOW_ENEMIES) = v != 0; break;
    }
}

// Every frame after the view, and once more with everything unset when the camera goes off. lens: null = the camera is gone.
static void write_picture(u8* lens) {
    if (lens) write_focus(lens);
    for (int i = P_EXPOSURE; i < PICS; i++) {
        auto& p = g_pic[i];
        if (p.set) pic_write(i, p.own);
        else if (p.written) pic_write(i, p.game);
        else p.game = pic_read(i);
        p.written = p.set;
        if (i >= P_HERO && !pic(i)) g_hid = true;
    }
    static int filter = -1, wait;   // the game loads the colour table a little later
    int f = *at<int>(G_FILTER);
    if (f != filter) { filter = f; wait = 10; }
    else if (wait && !--wait && f >= 0) logf("filter %d: colour table %p", f, *at<void*>(G_FILTER_TABLE));
}
// Photo mode marks every mesh of the listed characters as shown or hidden in each of its frames (0x14048A7D0), and nothing
// does once it is closed: whoever was hidden would stay so. So everybody is shown when the camera closes photo mode, or finds
// it closed. Cloth, effects and weapons in hand come back by themselves.
// closed: photo mode ended earlier, so a character may be gone: only those whose model is still theirs.
static void show_everybody(bool closed) {
    auto peek = [](const u8* p, int off) -> u8* {   // the pointer at p + off, null if it can't be read
        u8* v = nullptr;
        return p && ReadProcessMemory(GetCurrentProcess(), p + off, &v, sizeof v, nullptr) ? v : nullptr;
    };
    int shown = 0, n = targets();
    for (int i = 0; i < n; i++) {
        u8* entry = at<u8>(G_TARGETS) + 0x28 * i;
        u8 *who = *(u8**)(entry + 0x10), *model = *(u8**)(entry + 0x18);
        if (!who || !model || (closed && peek(peek(who, 8), 0x238) != model)) continue;   // where the list got it (0x140490C59)
        void* root = closed ? peek(model, 0x50) : *(void**)(model + 0x50);
        if (!root) continue;
        ((ShowFn)(g_base + F_SHOW_MODEL))(root, true);
        ((ShowFn)(g_base + F_SHOW_WORN))(who, true);
        shown++;
    }
    logf("shown again: %d of %d characters", shown, n);
}

static u8* lens_of(void* cam) { return cam ? *(u8**)((u8*)cam + 0x180) : nullptr; }

static void log_picture(u8* lens) {
    const float* s = (const float*)(*at<u8*>(G_SETTINGS) + 0x150);
    logf("picture: dof mode %d, on %d, focus %.3f m, f/%.2f, sensor %.4f x %.4f in, sharpness %.5f; exposure %.2f, filter %d (%.2f / %.2f)",
         *at<int>(G_DOF_MODE), lens[LENS_DOF], *(float*)(lens + LENS_FOCUS), *(float*)(lens + LENS_FSTOP), s[0], s[1], s[2],
         *at<float>(G_EXPOSURE), *at<int>(G_FILTER), *at<float>(G_FILTER_W), *at<float>(G_FILTER_W2));
    logf("  vignette %d: light %.2f, falloff %.2f, size %.2f; grain %d: %.3f; %d to focus on", *at<u8>(G_VIG_ON), *at<float>(G_VIG_LIGHT),
         *at<float>(G_VIG_FALLOFF), *at<float>(G_VIG_SIZE), *at<u8>(G_GRAIN_ON), *at<float>(G_GRAIN), targets());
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
    C.focalGame = *at<float>(G_FOCAL);
    C.fovGame = focal_to_fov(C.focalGame);
    if (!(C.fovGame > 1 && C.fovGame < 179)) C.fovGame = 60.0f;
    C.fov = C.fovGame;
    C.fovSet = C.fovRestore = false;
    C.speed = S.speed;
    C.tetherSaved = *at<float>(G_TETHER);
    *at<float>(G_TETHER) = 1e7f;
    memset(g_pic, 0, sizeof g_pic);
    g_lensGame.ours = g_hid = false;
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
    if (C.fovSet || C.fovRestore) {
        float focal = C.fovSet ? fov_to_focal(C.fov) : C.focalGame;
        C.fovRestore = false;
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

static void move(float dt, bool focused, const fc::Controls& in) {
    LONG mx = InterlockedExchange(&C.mx, 0), my = InterlockedExchange(&C.my, 0);
    LONG wheel = InterlockedExchange(&C.wheel, 0);
    if (wheel) {
        C.speed = fc::wheelSpeed(C.speed, (float)wheel / WHEEL_DELTA, fc::K.wheelStep);
        logf("speed %.2f m/s", C.speed);
        fc::panelRedraw();
    }
    if (!focused) return;
    bool look = _stricmp(fc::K.mouseLook, "hold") != 0 || down(VK_RBUTTON);
    if (!look) mx = my = 0;
    fc::Look mouse = fc::mouseLook((float)mx, (float)my);
    float right = mouse.right + in.lookRight * dt, up = mouse.up + in.lookUp * dt, roll = in.roll * dt;   // degrees
    if (!fc::K.freeRotation) {   // level mode: roll within 90 degrees, also just after free rotation
        C.roll = fc::capRoll(C.roll);
        C.fr = false;
    }
    else if (!C.fr) { C.F = level_frame(); C.fr = true; }
    if (C.fr) {   // FreeRotation: about the camera's own axes; right = towards the right row, roll sign as above
        C.F.look(right, up, roll);
        level_from_frame();
        right = up = roll = 0;
    }
    C.yaw += C.yawSign * right;
    C.pitch += up;
    if (C.pitch > 89) C.pitch = 89;
    if (C.pitch < -89) C.pitch = -89;
    if (C.yaw > 180) C.yaw -= 360;
    if (C.yaw < -180) C.yaw += 360;
    if (!C.fr) C.roll = fc::capRoll(C.roll + roll);   // E = clockwise
    if (in.zoom) {
        C.fov = fc::zoom(C.fov, in.zoom * dt);
        C.fovSet = true;
        fc::panelRedraw();
    }
    double step = (double)C.speed * in.speed * dt;
    if (C.fr) { C.pos = C.pos + (v3(C.F.f) * in.fwd + v3(C.F.r) * in.right + v3(C.F.u) * in.up) * step; return; }   // up = screen up
    V3 f = forward_of(C.yaw, C.pitch);
    V3 side = level_right(f);
    C.pos = C.pos + (f * in.fwd + side * in.right + kUp * in.up) * step;
}

// ---- settings panel (Tab) ----
enum { R_SPEED, R_LOOK, R_FOV, R_ROLL, R_FREE, R_PICTURE, ROWS = R_PICTURE + PICS };   // from R_PICTURE on: enum Pic
static const wchar_t* const kRowName[ROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", L"Roll", L"Free rotation",
    L"Depth of field", L"Focus on", L"Focal distance", fc::BLUR_ROW, L"Exposure", L"Filter", L"Filter strength",
    L"Vignette", L"Vignette falloff", L"Vignette size", L"Grain", L"Kratos", L"Atreus", L"Enemies"};
static const wchar_t* const kRowCat[ROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera",
    L"Depth of field", L"Depth of field", L"Depth of field", L"Depth of field", L"Picture", L"Picture", L"Picture",
    L"Effects", L"Effects", L"Effects", L"Effects", L"Characters", L"Characters", L"Characters"};
static void pic_change(int i, int dir, float k) {
    float v = pic(i);
    switch (i) {
    case P_DOF: case P_HERO: case P_SON: case P_ENEMIES: v = !v; break;
    case P_TARGET: { int n = targets() + 1; v = (float)(((int)v + dir + n) % n); break; }
    case P_FOCUS: v = fmaxf(0.01f, g_focusNow * powf(1.1f, dir * k)); pic_set(P_TARGET, 0); break;   // by hand from where it is now
    case P_BLUR: v = fmaxf(0.01f, fminf(fc::BLUR_MAX, v * powf(fc::BLUR_STEP, dir * k))); break;
    case P_EXPOSURE: v += 0.1f * dir * k; break;
    case P_FILTER: v = (float)(((int)v + dir + FILTERS) % FILTERS); break;
    case P_FILTER_W: case P_VIGNETTE: v = fmaxf(0, fminf(1, v + 0.05f * dir * k)); break;   // shares of the picture
    case P_VIG_FALLOFF: v = fmaxf(0, v + 0.05f * dir * k); break;
    case P_VIG_SIZE: v = fmaxf(0, v + 0.5f * dir * k); break;
    case P_GRAIN: v = fmaxf(0, v + 0.1f * dir * k); break;
    }
    pic_set(i, v);
    if (i >= P_TARGET && i <= P_BLUR && !pic(P_DOF)) pic_set(P_DOF, 1);
}
static void pic_text(int i, wchar_t* v, int n) {
    switch (i) {
    case P_DOF: swprintf(v, n, L"%ls", pic(i) ? L"On" : L"Off"); break;
    case P_TARGET: target_name((int)pic(i), v, n); break;
    case P_FOCUS: swprintf(v, n, L"%.2f m", pic(P_DOF) ? g_focusNow : pic(i)); break;
    case P_BLUR: swprintf(v, n, fc::blurFmt(pic(i)), pic(i)); break;
    case P_HERO: case P_SON: case P_ENEMIES: swprintf(v, n, L"%ls", pic(i) ? L"Shown" : L"Hidden"); break;
    case P_EXPOSURE: swprintf(v, n, L"%+.2f", pic(i)); break;
    case P_FILTER: swprintf(v, n, L"%ls", kFilter[(int)pic(i)]); break;
    default: swprintf(v, n, L"%.2f", pic(i));
    }
}
static bool row_off(int r) {   // changing it would do nothing right now
    switch (r - R_PICTURE) {
    case P_TARGET: return !targets();
    case P_FILTER_W: return !pic(P_FILTER);
    case P_VIG_FALLOFF: case P_VIG_SIZE: return !(pic(P_VIGNETTE) > 0);
    case P_HERO: return !*at<u8>(G_HAS_HERO);
    case P_SON: return !*at<u8>(G_HAS_SON);
    case P_ENEMIES: return targets() <= (*at<u8>(G_HAS_HERO) != 0) + (*at<u8>(G_HAS_SON) != 0);
    }
    return false;
}
static void row_text(int r, wchar_t* v, int n) {
    if (r >= R_PICTURE) { pic_text(r - R_PICTURE, v, n); return; }
    switch (r) {
    case R_SPEED: swprintf(v, n, L"%.2f m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00B0", C.fovSet ? C.fov : C.fovGame); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00B0", fc::shownRoll(C.roll)); break;
    case R_FREE: swprintf(v, n, L"%ls", fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void row_change(int r, int dir, float k) {   // k: steps (1, 5 or 0.2)
    if (r >= R_PICTURE) { pic_change(r - R_PICTURE, dir, k); return; }
    switch (r) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: C.fov = fmaxf(1, fminf(179, (C.fovSet ? C.fov : C.fovGame) + dir * k)); C.fovSet = true; break;
    case R_ROLL: if (C.fr) { C.F.look(0, 0, dir * k); level_from_frame(); } else C.roll = fc::capRoll(C.roll + dir * k); break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; break;
    }
}
static void reset_fov() {
    C.fov = C.fovGame;
    if (C.fovSet) C.fovRestore = true;
    C.fovSet = false;
}
static void row_reset(int r) {
    if (r >= R_PICTURE) { g_pic[r - R_PICTURE].set = false; return; }
    switch (r) {
    case R_SPEED: C.speed = S.speed; break;
    case R_FOV: reset_fov(); break;
    case R_ROLL: C.roll = 0; C.fr = false; break;   // free: the frame is built again with no roll
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); break;
    }
}
static bool row_edited(int r) {   // the value isn't the starting one (what R gives)
    if (r >= R_PICTURE) { auto& p = g_pic[r - R_PICTURE]; return p.set && fc::differs(p.own, p.game); }
    switch (r) {
    case R_SPEED: return fc::differs(C.speed, S.speed);
    case R_FOV: return C.fovSet && fc::differs(C.fov, C.fovGame);
    case R_ROLL: return fc::rolled(C.roll);
    case R_FREE: return fc::freeEdited();
    }
    return false;
}
static void view_info(fc::ViewInfo& v) {
    v.x = C.pos.x; v.y = C.pos.y; v.z = C.pos.z;
    v.heading = C.yaw * C.yawSign;
    v.pitch = C.pitch;
}
static void panel_setup() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"God of War";
    d.rows = ROWS;
    d.rowName = kRowName;
    d.rowCat = kRowCat;
    d.text = row_text;
    d.change = row_change;
    d.reset = row_reset;
    d.edited = row_edited;
    d.view = view_info;
    d.off = row_off;
    d.lookRow = R_LOOK;
}

// ---- the controller detour (game thread) ----
static fc::Controls g_in;   // this frame's keys and controller (read in before_controller)
static u64 g_frames;
static int g_lastState = -1;
static bool g_startRequested;

// The game never writes these bytes itself, so 0 is always its own value.
static void apply_ui() {
    u8 v = C.on ? 1 : 0;
    *at<u8>(G_SKIP_UI2D) = v;
    *at<u8>(G_SKIP_UI3D) = v;
}

static void turn_off(const char* why) {
    if (!C.on) return;
    C.on = false;
    *at<float>(G_TETHER) = C.tetherSaved;
    for (auto& p : g_pic) p.set = false;
    if (!C.needInit) write_picture(*at<u16>(G_STATE) ? lens_of(*at<void*>(G_CAM)) : nullptr);   // the game's values again
    bool stop = C.startedByUs && *at<u16>(G_STATE) != 0;
    bool closed = *at<u16>(G_STATE) == 0;
    if (g_hid && !C.needInit && (stop || closed)) show_everybody(closed);   // else photo mode goes on and does it itself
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

    g_in = fc::controls(C.on, focused);
    if (!g_in.open && !g_in.exit) return;
    if (C.on) { turn_off(g_in.open ? "F5" : "Esc"); return; }
    if (!g_in.open) return;
    if (!InterlockedCompareExchange(&g_settingsLoaded, 0, 0)) { logf("F5: settings not loaded yet"); return; }
    if (state == 0) {
        if (const char* missing = not_ready()) { logf("F5 ignored: the game is still loading (%s missing)", missing); return; }
    }
    fc::reloadSettings();   // the start values are set from them in the camera's first frame
    C.on = true;
    C.needInit = true;
    C.startedByUs = state == 0;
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
        u8* lens = lens_of(cam);
        if (C.needInit) {
            init_from_rows();
            C.needInit = false;
            if (lens && *at<void*>(G_SETTINGS)) log_picture(lens);
        }
        float dt = frame_dt();
        if (focused) fc::panelPoll(g_in);
        move(dt, focused, g_in);
        write_view(cam);
        write_picture(lens);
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
    fc::loadSettings("GodOfWar", "God of War", kSettings, kSettingCount);
    fc::pad::start();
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
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", %s xinput1_4.dll build %d loaded (common code v%d)", "GodOfWar", BUILD, FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_4");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    g_base = (u8*)GetModuleHandleW(nullptr);
    // Hooked here, before the game's code runs, so no thread can be inside the bytes being replaced.
    if (!check_sigs()) logf("not hooking: this isn't the GoW.exe the camera was made for (2022-05-25)");
    else install_hook();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
