// Alien: Isolation (PC, 32-bit): viewpoint-freecam free camera. Stand-in xinput1_3.dll (same scheme as games/godofwar).
//
// Loaded as xinput1_3.dll next to AI.exe (install.ps1 puts it there; the game imports that Windows DLL, and Windows
// looks in the exe's folder first). Every export jumps to the original (stubs from proxies/xinput1_3_x86/, fc_proxy.h).
//
// How it works (addresses for the AI.exe with PE timestamp 0x5FD25676; code bytes are checked before use):
//  - The developers' own free camera is still in the game: the camera manager creates it (manager +0x1F0) and draws from
//    it instead of the player's camera while the manager's byte +0x221 is set. Its own movement code only runs if the
//    camera's byte +0x14D is set too; we leave that at 0 and write position and rotation ourselves.
//  - Once a frame, after the camera update, the game hands the chosen camera's view to the renderer (exe+0x41CC0, called
//    at exe+0x3C4FBE). That one call is pointed at view_hook, which moves our camera and writes the view just before.
//    The call is also made while the game is paused.
//  - Pause: the game's own list of reasons to pause (object at exe+0x130DE6C); we add and take away the reason its
//    pause menu uses (0x401).
//  - Input: the game takes keys from WM_KEYDOWN and mouse movement from raw input (WM_INPUT), both in its window
//    procedure. The window is subclassed: while the camera is on, the camera's keys and all mouse input don't reach the
//    game, and the mouse movement and wheel are read from the same messages.
//  - Picture: the level's scripts hand lighting and picture settings over every tick. While paused the game keeps the last
//    ones only if they were handed over with +0x221 set, so our pause starts PAUSE_AFTER frames after the camera opens.
//    Its two memory areas for models and textures are made larger at start, so a whole level fits (enlarge_heaps).
//  - Rooms (the game calls them zones): it loads the rooms that viewpoints are in plus the ones linked to them, and draws
//    only what is reached through open doors. The view's room comes from a ray cast down from the camera, unless the
//    camera's byte +0x150 says it has none; the player's camera has that set and gives the player's room directly, so with
//    it copied to the free camera even the player's room was unloaded (lights included). It is kept at 0.
//    While our camera is on, every loaded room is drawn (rooms_hook), the player's room is kept loaded, and while it holds
//    the pause, the ray and the room manager go on running (rooms_gate), which the game's pause otherwise stops.
//    Loading and unloading rooms puts physics commands in a queue of 10000, which the pause stops being emptied; the game
//    crashes itself when it is full. So the task that empties it runs during our pause too (physics_gate). The physics
//    themselves stay still.
//    Which rooms: the nearest first, as many as fit (loading_step). A room's place comes from the level's list of placed
//    models (WORLD\MODELS.MVR, read by the worker thread). Models and textures go into two heaps of fixed size; what
//    doesn't fit waits in the game's queue, so loading stops while there is still some room left in both.
//  - Drawing: the game sorts out what is in view in at most 128 jobs of up to 128 objects per view, and leaves the rooms
//    that come after out; a whole large level needs 370. While flying, a full batch is finished and the next one started
//    (batch_gate). What stands behind walls is judged by one ray per point of a coarse grid, which goes wrong for small,
//    far things and makes them flicker, so that check is off while flying (hidden_gate).
//  - Graphics buffers: the game can hold 64,000 of them. Each object gets one for its position, only written again when it
//    moves; objects made after they ran out share one, and were drawn wherever the last moving object put it (rooms
//    gone, flickering or turning with a fan). Those now write their position at every draw (place_gate_a / _b), and the
//    last BUFFERS_KEPT are left for models and the like (place_buffer). The same buffer holds where an object's baked
//    lighting is and its material's or light's values, also written only when they change: those too (light_changed, place_rest).
//  - Cursor: the game shows Windows' cursor and lets it go while paused; hidden and kept in the window while flying (cursor_frame).
//  - HUD: every Flash movie is drawn by one function, which skips the ones marked hidden. While our camera is on, it also
//    skips the ones drawn straight to the screen (hud_gate); those drawn on a texture (screens in the world) stay.
//  - World: metres, Y up. Rotation is a quaternion x, y, z, w; its columns are screen right, screen up, view direction.
// Settings: %APPDATA%\viewpoint-freecam\settings.ini + AlienIsolation.ini; log:
// %LOCALAPPDATA%\viewpoint-freecam\logs\AlienIsolation.log.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <vector>
#include "proxies/xinput1_3_x86/stub_names.h"
#include "freecam_common.h"
using fc::logf;
using fc::down;

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

extern "C" void* g_real[];

static const int BUILD = 9;

// ---- addresses (offsets from the exe's base) ----
const u32 IMAGE_SIZE = 0x1F9F000;
const u32 F_HANDOFF = 0x41CC0, CALL_HANDOFF = 0x3C4FBE, F_PAUSE = 0x385380, F_RESUME = 0x385450, F_UPDATE = 0x44E50;
const u32 G_GAME = 0x130D1A8,       // pointer: the game's systems; +0x58 = camera manager
          G_PAUSE = 0x130DE6C,      // pointer: +0 reasons to pause asked for, +4 the ones in effect
          G_HWND = 0x12614B8,       // the game's window
          G_ZONE_ON = 0x13682F4,    // u8: drawing locked to one zone
          G_ZONE = 0x13682F0;       // int: that zone
const u32 F_ROOMS = 0x64DBE0, CALL_ROOMS = 0x50254A,             // lists the rooms to draw; the renderer's call to it
          F_VIEWPOINT = 0x64DA90,                                // keeps a room (and what is linked to it) loaded for 20 frames
          GATE_ZONES = 0x39416D, GATE_RAYS = 0x39409C, GATE_VIEW = 0x35D828,   // pause checks: room manager, rays, the view's ray
          G_ROOMS = 0x17F87D0,      // pointer: room manager; +0x34 = its viewpoints
          G_VIEWS = 0x1376BB0;      // pointer: the renderer's views; +0x8C = the main one, its room at +0x330
const u32 G_MODELS = 0x15E3E38, G_TEXTURES = 0x15E5EC0,           // the two streamers (objects): +0x4C requests waiting, +0x60 heap
          V_HEAP_FREE = 0x20;       // heap's vtable: free bytes; heap +0x0C / +0x10 blocks taken / given back, +0xB0 blocks at most
const u32 SIZE_MODELS = 0x5491F7, SIZE_TEXTURES = 0x549357,       // where the streamers read their heap's size from the settings
          BLOCKS_MODELS = 0x549230, BLOCKS_TEXTURES = 0x54939B;   // push: blocks at most
const u32 GATE_PHYSICS = 0x385D87,  // pause check of the task that empties the physics command queue
          G_QUEUE_IN = 0x1323F54, G_QUEUE_OUT = 0x1323F58, G_QUEUE_SIZE = 0x125DF60;   // u32: commands put in / taken out so far, room for
const u32 HUD_CHECK = 0x433528, HUD_DRAW = 0x43352E, HUD_SKIP = 0x433585;   // a movie's "is it hidden", and where it goes from there
const u32 JOBS_FULL = 0x5430A8, JOBS_NEXT = 0x5430B4, JOBS_STOP = 0x54317B,   // the 128 jobs check; job made; no more jobs
          F_RUN_JOBS = 0x53B900, F_EMPTY = 0x50D3D0, F_TAKE = 0x50D3E0,        // run the jobs and wait; empty a queue; run its next entry
          G_JOBS = 0x15DBA10, G_JOBS_AFTER = 0x15DC620,                        // the jobs, and what is done with each one's result after
          G_RESULTS = 0x15CA1C0,                                               // the results, 0x200 bytes a job
          HIDDEN_GET = 0x542E57;                                               // mov eax, [ebx + 310h]: the view's "behind walls" check
const u32 PLACE_A = 0x504586, PLACE_A_WRITE = 0x504591, PLACE_A_SKIP = 0x50468E,   // "has the object moved" in the two functions that
          PLACE_B = 0x504725, PLACE_B_WRITE = 0x504730, PLACE_B_SKIP = 0x50480F,   // set up an object's draw; write its position; don't
          CALL_BUFFER = 0x53E0EF, F_BUFFER = 0x577250,             // the call that makes an object's position buffer; the function
          LIGHT_A = 0x55F391, LIGHT_B = 0x5677ED,                  // "has its baked lighting changed", two kinds of object
          F_CHANGED = 0x5022E0,                                    // what they ask (object, mark)
          F_RECORD = 0x53C170, F_WRITE = 0x574110,                 // an object's record; write values into the bound buffer
          G_GROUPS = 0x15DA1C0,                                    // the objects' groups; +0x54 their buffer numbers
          G_DEVICE = 0x17EF77C, DEV_BUFFERS_LEFT = 0x1B5234;       // pointer: the renderer's device; u16 there: buffers still free
const u32 G_PICTURE = 0x15E0B20;    // the renderer's picture settings (an object, not a pointer)
const u32 PIC_BLUR = 0x1B2D, PIC_DOF = 0x1B2E;                    // u8: motion blur / depth of field are drawn
const u32 PIC_BLUR_AMOUNT = 0x1988, PIC_DOF_AMOUNT = 0x1A34;      // float: how strong the level has them now
const u32 M_ACTIVE = 0x1D8, M_FREE = 0x1F0, M_ROOM = 0x21C, M_USE_FREE = 0x221;   // camera manager; +0x21C the player's room
const u32 CAM_ROT = 0x2C, CAM_POS = 0x3C, CAM_FOV = 0x48, CAM_NEAR = 0x4C, CAM_FAR = 0x50, CAM_OWNER = 0x148, CAM_MOVES = 0x14D, CAM_NO_ROOM = 0x150;
const u32 PAUSE_MENU = 0x401, PAUSE_ANY = 0x179FF;                // what the menu uses; what stops the game's clock

// Bytes checked at start; none of them are addresses, which Windows changes when it loads the exe elsewhere.
struct Sig { const char* name; u32 rva; int n; u8 bytes[16]; };
static const Sig kSigs[] = {
    {"view hand-off call", CALL_HANDOFF - 3, 10, {0x8B, 0x4A, 0x58, 0xE8, 0xFD, 0xCC, 0xC7, 0xFF, 0x8B, 0x0D}},
    {"view hand-off", F_HANDOFF, 16, {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC, 0x74, 0x01, 0x00, 0x00, 0x53, 0x56, 0x8B, 0xF1}},
    {"camera update", F_UPDATE, 16, {0x83, 0xEC, 0x10, 0x56, 0x8B, 0xF1, 0x80, 0xBE, 0x26, 0x02, 0x00, 0x00, 0x00, 0x0F, 0x85, 0x05}},
    {"pause", F_PAUSE, 16, {0x8B, 0x11, 0x8B, 0x44, 0x24, 0x04, 0x56, 0x8B, 0xF2, 0x23, 0xF0, 0x3B, 0xF0, 0xC6, 0x41, 0x0F}},
    {"resume", F_RESUME, 16, {0x8B, 0x11, 0x8B, 0x44, 0x24, 0x04, 0x85, 0xD0, 0x74, 0x1F, 0x56, 0x8B, 0xF0, 0xF7, 0xD6, 0x23}},
    {"rooms to draw", F_ROOMS, 5, {0x55, 0x8B, 0xEC, 0x6A, 0xFF}},
    {"rooms to draw, call", CALL_ROOMS - 2, 7, {0x6A, 0x01, 0xE8, 0x91, 0xB6, 0x14, 0x00}},
    {"room viewpoint", F_VIEWPOINT, 5, {0x55, 0x8B, 0xEC, 0x6A, 0xFF}},
    {"no-room flag", 0x506767, 6, {0x8A, 0x90, 0x6D, 0x03, 0x00, 0x00}},   // the view's bit from camera +0x150
    {"picture switches", 0x55B8F3, 7, {0x80, 0xBB, 0x2D, 0x1B, 0x00, 0x00, 0x00}},
    {"picture switches", 0x55B911, 7, {0x80, 0xBB, 0x2E, 0x1B, 0x00, 0x00, 0x00}},
    {"pause check, rooms", GATE_ZONES, 8, {0xF7, 0x40, 0x04, 0xFF, 0x79, 0x01, 0x00, 0x74}},
    {"pause check, rays", GATE_RAYS, 8, {0xF7, 0x41, 0x04, 0xFF, 0x79, 0x01, 0x00, 0x74}},
    {"pause check, physics queue", GATE_PHYSICS, 8, {0xF7, 0x40, 0x04, 0xFF, 0x79, 0x01, 0x00, 0x75}},
    {"heap, free bytes", 0x4BC790, 11, {0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8D, 0x5E, 0x7C, 0x53, 0xFF, 0x15}},
    {"heap size, models", SIZE_MODELS, 11, {0x8B, 0x78, 0x50, 0x68, 0xCC, 0x00, 0x00, 0x00, 0xC1, 0xE7, 0x14}},
    {"heap size, textures", SIZE_TEXTURES, 12, {0x8B, 0x78, 0x50, 0x8B, 0x86, 0x90, 0x20, 0x00, 0x00, 0xC1, 0xE7, 0x14}},
    {"heap blocks, models", BLOCKS_MODELS, 5, {0x68, 0x00, 0x10, 0x00, 0x00}},
    {"heap blocks, textures", BLOCKS_TEXTURES, 5, {0x68, 0x00, 0x04, 0x00, 0x00}},
    {"physics queue full", 0x3FD350, 5, {0x33, 0xC9, 0x89, 0x09, 0x3B}},
    {"movie hidden check", HUD_CHECK, 12, {0x80, 0x7E, 0x0D, 0x00, 0x75, 0x57, 0x80, 0x7E, 0x50, 0x00, 0x74, 0x21}},
    {"drawing jobs full", JOBS_FULL, 16, {0x81, 0xFA, 0x80, 0x00, 0x00, 0x00, 0x0F, 0x83, 0xC7, 0x00, 0x00, 0x00, 0x8D, 0x50, 0x01, 0x8B}},
    {"drawing jobs, stop", JOBS_STOP, 5, {0x8B, 0x7C, 0x24, 0x3C, 0x47}},
    {"drawing jobs, run", F_RUN_JOBS, 11, {0x8B, 0x44, 0x24, 0x04, 0x56, 0x6A, 0x01, 0x6A, 0xFF, 0x6A, 0x00}},
    {"drawing jobs, empty", F_EMPTY, 10, {0xC7, 0x41, 0x08, 0x00, 0x00, 0x00, 0x00, 0x33, 0xC0, 0x83}},
    {"drawing jobs, take", F_TAKE, 10, {0x8D, 0x51, 0x0C, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xF0, 0x0F}},
    {"behind walls check", HIDDEN_GET, 6, {0x8B, 0x83, 0x10, 0x03, 0x00, 0x00}},
    {"object position, draw", PLACE_A, 16, {0x83, 0xC4, 0x08, 0x84, 0xC0, 0x0F, 0x84, 0xFD, 0x00, 0x00, 0x00, 0x8B, 0x43, 0x30, 0x6A, 0x06}},
    {"object position, draw 2", PLACE_B, 16, {0x83, 0xC4, 0x08, 0x84, 0xC0, 0x0F, 0x84, 0xDF, 0x00, 0x00, 0x00, 0x8B, 0x47, 0x30, 0x6A, 0x02}},
    {"object position, buffer number", PLACE_A - 0x61, 6, {0x66, 0x83, 0x7C, 0x24, 0x0C, 0x00}},
    {"object position, buffer number 2", PLACE_B - 0x61, 6, {0x66, 0x83, 0x7C, 0x24, 0x0C, 0x00}},
    {"object position, new buffer", CALL_BUFFER, 8, {0xE8, 0x5C, 0x91, 0x03, 0x00, 0x83, 0xC4, 0x10}},
    {"baked lighting changed", LIGHT_A - 4, 9, {0x6A, 0x08, 0x8B, 0xCE, 0xE8, 0x4A, 0x2F, 0xFA, 0xFF}},
    {"baked lighting changed 2", LIGHT_B - 4, 9, {0x6A, 0x08, 0x8B, 0xCE, 0xE8, 0xEE, 0xAA, 0xF9, 0xFF}},
    {"object changed", F_CHANGED, 14, {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x49, 0x30, 0x50, 0x51, 0xE8, 0xF2, 0x9D, 0x03, 0x00}},
    {"object record", F_RECORD, 15, {0x8B, 0x44, 0x24, 0x04, 0x8B, 0xC8, 0xC1, 0xE8, 0x0D, 0xC1, 0xE9, 0x04, 0x8D, 0x04, 0x80}},
    {"buffer write", F_WRITE, 16, {0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x57, 0x8B, 0x7D, 0x0C, 0x8B, 0x84, 0xBE, 0x90, 0x04}},
    {"buffers left", F_BUFFER + 0x12, 12, {0x8B, 0x75, 0x0C, 0x33, 0xD2, 0x66, 0x39, 0x96, 0x34, 0x52, 0x1B, 0x00}},
    {"pause check, view room", GATE_VIEW, 2, {0x8B, 0x0D}},
    {"pause check, view room", GATE_VIEW + 6, 5, {0x85, 0x4A, 0x04, 0x0F, 0x85}},
};
static u8* g_base;
template <class T> static T* at(u32 rva) { return (T*)(g_base + rva); }
template <class T> static T& field(void* o, u32 offset) { return *(T*)((u8*)o + offset); }

typedef void(__thiscall* HandoffFn)(void* manager);
typedef bool(__thiscall* PauseFn)(void* state, u32 reasons, int unused);
typedef bool(__thiscall* ResumeFn)(void* state, u32 reasons);
typedef void(__thiscall* RoomsFn)(void* rooms, int reachedOnly, u32 view, u32* ids, u32* count);   // count: room in ids -> found
typedef void(__thiscall* ViewpointFn)(void* rooms, u32 view, u32 room);

// ---- settings (AlienIsolation.ini) ----
static struct {
    float speed = 4.0f;    // metres a second
    int loadPaused = 1;    // go on loading rooms while the camera holds the pause
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
    {"Rooms", "LoadWhilePaused", fc::ST_INT, &S.loadPaused, 0, "1: load the rooms around the camera also while it has paused the game. 0: only while the game runs."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static volatile LONG g_settingsLoaded;

using fc::D3;
using fc::Frame;
static const D3 kUp = {0, 1, 0};
static const double kRad = 3.14159265358979 / 180.0;

// ---- camera state ----
static struct {
    bool on;
    void* manager;             // the camera manager it was opened with
    D3 pos;
    double yaw, pitch, roll;   // degrees; view direction = (cos p sin y, sin p, cos p cos y), growing yaw = right
    bool fr;                   // FreeRotation: the view is the frame below (yaw / pitch / roll are filled in from it)
    Frame F;
    float speed;
    float fov, fovGame;        // degrees: ours (once Z / X / the panel changed it) and the game's camera's now
    bool fovSet;
    bool pausedByUs;
    int pauseIn;               // frames until the pause that comes with opening the camera (0 = none due)
    DWORD lostSince;           // the game has had no camera of its own since then (0 = it has one)
    DWORD offAt;               // when the camera last went off
    LARGE_INTEGER last;
    volatile LONG mx, my, wheel;   // raw mouse counts and wheel units since the last frame (window procedure)
} C;

static bool game_focused() {
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

// ---- window: keys / mouse held back from the game while the camera is on ----
static HWND g_hwnd;
static WNDPROC g_origProc;

static bool camera_key(UINT vk) {
    if ((int)vk == fc::K.open || (int)vk == fc::K.exit || (int)vk == fc::K.panel || (fc::K.pause && (int)vk == fc::K.pause)) return true;
    switch (vk) {
    case 'W': case 'A': case 'S': case 'D': case 'Q': case 'E': case 'Z': case 'X': case 'R':
    case VK_SPACE: case VK_CONTROL: case VK_SHIFT: case VK_MENU:
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_F9:
        return true;
    }
    return false;
}

// Whether the game must not see this key press. Key-ups always pass, so nothing stays held down in the game.
static bool hold_back(UINT vk, LPARAM lp) {
    if ((int)vk == fc::K.open || (C.on && camera_key(vk))) return true;
    // The press that closed the camera can arrive after it did, and repeats while held: Esc would open the pause menu.
    return (int)vk == fc::K.exit && C.offAt && ((lp & 0x40000000) || GetTickCount() - C.offAt < 300);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INPUT:
        if (C.on) {
            alignas(8) u8 buf[sizeof(RAWINPUT) + 64];
            UINT size = sizeof buf;
            if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) break;
            RAWINPUT* ri = (RAWINPUT*)buf;
            if (ri->header.dwType != RIM_TYPEMOUSE) break;
            const RAWMOUSE& m = ri->data.mouse;
            if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                InterlockedExchangeAdd(&C.mx, m.lLastX);
                InterlockedExchangeAdd(&C.my, m.lLastY);
            }
            if (m.usButtonFlags & RI_MOUSE_WHEEL) InterlockedExchangeAdd(&C.wheel, (SHORT)m.usButtonData);
            return DefWindowProcA(h, msg, wp, lp);
        }
        break;
    case WM_SETCURSOR:
        if (C.on && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (hold_back((UINT)wp, lp)) return 0;
        break;
    case WM_CHAR: case WM_SYSCHAR:
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK: case WM_XBUTTONDBLCLK: case WM_MOUSEWHEEL:
        if (C.on) return 0;
        break;
    }
    return CallWindowProcA(g_origProc, h, msg, wp, lp);
}

static void hook_window() {
    HWND h = *at<HWND>(G_HWND);
    if (h == g_hwnd || !h || !IsWindow(h)) return;
    WNDPROC p = (WNDPROC)SetWindowLongA(h, GWL_WNDPROC, (LONG)wnd_proc);
    logf("game window %p subclassed: %s", h, p ? "ok" : "failed");
    if (!p) return;
    g_origProc = p;
    g_hwnd = h;
}

// ---- cursor ----
// While the camera is on: hidden (WM_SETCURSOR above) and held in the middle of the window, as the game does in play; loose,
// it could leave for another screen, where a click takes the focus away. The game's own limits are put back after.
static struct { bool ours; RECT game, set; } g_clip;

static void cursor_frame(bool on, bool focused) {
    if (on && focused && g_hwnd) {
        RECT now, w;
        if (!GetClipCursor(&now) || !GetWindowRect(g_hwnd, &w)) return;
        LONG x = (w.left + w.right) / 2, y = (w.top + w.bottom) / 2;
        RECT mid = {x - 1, y - 1, x + 1, y + 1};   // not quite the game's own (1 x 1), to tell them apart
        if (!g_clip.ours) PostMessageA(g_hwnd, WM_SETCURSOR, (WPARAM)g_hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        if (!g_clip.ours || !EqualRect(&now, &g_clip.set)) g_clip.game = now;   // the game changed it (pausing does)
        if (!EqualRect(&now, &mid)) ClipCursor(&mid);
        g_clip.set = mid;
        g_clip.ours = true;
    } else if (g_clip.ours) {
        g_clip.ours = false;
        RECT now;
        if (GetClipCursor(&now) && EqualRect(&now, &g_clip.set)) ClipCursor(focused ? &g_clip.game : nullptr);
        PostMessageA(g_hwnd, WM_SETCURSOR, (WPARAM)g_hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
    }
}

// ---- the game's cameras ----
static D3 d3(const float* p) { return {p[0], p[1], p[2]}; }

// Quaternion x, y, z, w <-> frame (columns of its matrix: right, up, view direction).
static Frame frame_of(const float* q) {
    double x = q[0], y = q[1], z = q[2], w = q[3];
    return {{2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)},
            {1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y)},
            {2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x)}};
}
static void quat_of(const Frame& v, float* q) {
    const D3 &r = v.r, &u = v.u, &f = v.f;
    double t = r.x + u.y + f.z, x, y, z, w;
    if (t > 0) { double s = sqrt(t + 1) * 2; w = s / 4; x = (u.z - f.y) / s; y = (f.x - r.z) / s; z = (r.y - u.x) / s; }
    else if (r.x > u.y && r.x > f.z) { double s = sqrt(1 + r.x - u.y - f.z) * 2; w = (u.z - f.y) / s; x = s / 4; y = (u.x + r.y) / s; z = (f.x + r.z) / s; }
    else if (u.y > f.z) { double s = sqrt(1 + u.y - r.x - f.z) * 2; w = (f.x - r.z) / s; x = (u.x + r.y) / s; y = s / 4; z = (f.y + u.z) / s; }
    else { double s = sqrt(1 + f.z - r.x - u.y) * 2; w = (r.y - u.x) / s; x = (f.x + r.z) / s; y = (f.y + u.z) / s; z = s / 4; }
    q[0] = (float)x; q[1] = (float)y; q[2] = (float)z; q[3] = (float)w;
}

static void log_camera(const char* what, void* cam) {
    if (!cam) { logf("  %s: none", what); return; }
    const float *p = &field<float>(cam, CAM_POS), *q = &field<float>(cam, CAM_ROT);
    logf("  %s %p: pos %.3f %.3f %.3f, rotation %.4f %.4f %.4f %.4f, fov %.2f, near %.4f, far %.1f, bytes +14C..+157 %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
         what, cam, p[0], p[1], p[2], q[0], q[1], q[2], q[3], field<float>(cam, CAM_FOV), field<float>(cam, CAM_NEAR),
         field<float>(cam, CAM_FAR), field<u8>(cam, 0x14C), field<u8>(cam, 0x14D), field<u8>(cam, 0x14E), field<u8>(cam, 0x14F),
         field<u8>(cam, 0x150), field<u8>(cam, 0x151), field<u8>(cam, 0x152), field<u8>(cam, 0x153), field<u8>(cam, 0x154),
         field<u8>(cam, 0x155), field<u8>(cam, 0x156), field<u8>(cam, 0x157));
}
static u32 view_room();
static u32 rooms_loaded();
static u32 player_room(void* mgr);
static void log_state(const char* when, void* mgr) {
    void* ps = *at<void*>(G_PAUSE);
    logf("%s: manager %p, uses free camera %d, zone lock %d (zone %d), pause reasons %x / %x", when, mgr, field<u8>(mgr, M_USE_FREE),
         *at<u8>(G_ZONE_ON), *at<int>(G_ZONE), ps ? field<u32>(ps, 0) : 0, ps ? field<u32>(ps, 4) : 0);
    log_camera("game camera", field<void*>(mgr, M_ACTIVE));
    log_camera("free camera", field<void*>(mgr, M_FREE));
    logf("  rooms: view in %d, player in %d, %u loaded or loading", (int)view_room(), (int)player_room(mgr), rooms_loaded());
    u8* pic = at<u8>(G_PICTURE);
    logf("  picture: motion blur %d x %.3f, depth of field %d x %.3f, bytes +1B2C..+1B38 %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x, +1B60..+1B64 %02x %02x %02x %02x %02x",
         pic[PIC_BLUR], field<float>(pic, PIC_BLUR_AMOUNT), pic[PIC_DOF], field<float>(pic, PIC_DOF_AMOUNT), pic[0x1B2C], pic[0x1B2D],
         pic[0x1B2E], pic[0x1B2F], pic[0x1B30], pic[0x1B31], pic[0x1B32], pic[0x1B33], pic[0x1B34], pic[0x1B35], pic[0x1B36], pic[0x1B37],
         pic[0x1B38], pic[0x1B60], pic[0x1B61], pic[0x1B62], pic[0x1B63], pic[0x1B64]);
}

static volatile u8 g_flying;      // the camera is on, for the code that runs on other threads
static volatile LONG g_batches;   // drawing batches past the first since the last log line
static volatile LONG g_shared;    // objects made without a position buffer since the last log line
static u32 buffers_left() {
    u8* dev = *at<u8*>(G_DEVICE);
    return dev ? field<u16>(dev, DEV_BUFFERS_LEFT) : 0;
}

// ---- rooms ----
static volatile u8 g_roomsRun;   // 1: the pause doesn't stop the rooms (our pause, camera on)
static volatile u8 g_physicsRun; // 1: nor the emptying of the physics command queue

// The game's list of rooms to draw; its second argument asks for only those reached from the view.
static void __fastcall rooms_hook(void* rooms, void*, int reachedOnly, u32 view, u32* ids, u32* count) {
    if (C.on) reachedOnly = 0;
    ((RoomsFn)(g_base + F_ROOMS))(rooms, reachedOnly, view, ids, count);
}

// Stands in for "is the game paused" (test [pause + 4], 0x179FF) in front of the room code: ZF clear = paused.
static void** g_pauseAt;
static __declspec(naked) void rooms_gate() {
    __asm {
        cmp byte ptr [g_roomsRun], 0
        jne run
        push eax
        mov eax, g_pauseAt
        mov eax, [eax]
        test dword ptr [eax + 4], 0x179FF
        pop eax
        ret
    run:
        cmp eax, eax
        ret
    }
}

static __declspec(naked) void physics_gate() {   // the same, for the physics command queue
    __asm {
        cmp byte ptr [g_physicsRun], 0
        jne run
        push eax
        mov eax, g_pauseAt
        mov eax, [eax]
        test dword ptr [eax + 4], 0x179FF
        pop eax
        ret
    run:
        cmp eax, eax
        ret
    }
}
static u32 physics_waiting() { return *at<volatile u32>(G_QUEUE_IN) - *at<volatile u32>(G_QUEUE_OUT); }

static u32 free_mb() {   // address space the game has left; it is 32-bit, so 4 GB in all
    volatile MEMORYSTATUSEX m = {sizeof m};   // volatile: without it, cl /O1 (32-bit) reads the result before the call
    BOOL ok = GlobalMemoryStatusEx((MEMORYSTATUSEX*)&m);
    return ok ? (u32)(m.ullAvailVirtual >> 20) : ~0u;
}

// Where the rooms are.
struct Room { u32 id; float lo[3], hi[3]; };
static std::vector<Room> g_places;          // written by the worker while g_placesState is 1, else the game thread's
static std::vector<u32> g_levelIds;         // the same: the level's rooms, sorted
static volatile LONG g_placesState;         // 0 nothing asked for, 1 asked for, 2 ready

static bool in_level(u32 id) { return id > 1 && std::binary_search(g_levelIds.begin(), g_levelIds.end(), id); }

// MODELS.MVR: u32 file size, u32 count, u32 record size at +0x10; records from +0x20: matrix with the position at +48,
// room at +296. Returns how many of the first records (all if out is given) are in rooms of this level.
static int read_models(const wchar_t* path, u32 most, std::vector<Room>* out) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 0;
    struct P { u32 id; float p[3]; };
    std::vector<P> found;
    u32 head[8] = {};
    DWORD got = 0;
    int hits = 0;
    if (ReadFile(f, head, sizeof head, &got, nullptr) && got == sizeof head && head[4] >= 300 && head[4] <= 4096) {
        u32 size = head[4], left = head[1] < most ? head[1] : most, chunk = 512;
        std::vector<u8> buf(size * chunk);
        while (left) {
            u32 n = left < chunk ? left : chunk;
            if (!ReadFile(f, buf.data(), n * size, &got, nullptr) || got != n * size) break;
            for (u32 i = 0; i < n; i++) {
                const u8* r = &buf[i * size];
                P q;
                memcpy(&q.id, r + 296, 4);
                memcpy(q.p, r + 48, 12);
                if (!in_level(q.id)) continue;
                hits++;
                if (out) found.push_back(q);
            }
            left -= n;
        }
    }
    CloseHandle(f);
    if (!out) return hits;
    // A room's box leaves out the outer 5% of its models on each side: a few are placed far away from the rest.
    std::sort(found.begin(), found.end(), [](const P& a, const P& b) { return a.id < b.id; });
    std::vector<float> v;
    for (size_t a = 0, b; a < found.size(); a = b) {
        for (b = a; b < found.size() && found[b].id == found[a].id; b++) {}
        Room r;
        r.id = found[a].id;
        for (int k = 0; k < 3; k++) {
            v.clear();
            for (size_t i = a; i < b; i++) v.push_back(found[i].p[k]);
            std::sort(v.begin(), v.end());
            size_t cut = v.size() / 20;
            r.lo[k] = v[cut];
            r.hi[k] = v[v.size() - 1 - cut];
        }
        out->push_back(r);
    }
    return hits;
}

// The level's file is the one whose models are in the rooms the game has now.
static void find_places(const wchar_t* data) {
    wchar_t best[MAX_PATH] = L"", path[MAX_PATH];
    int most = 0;
    for (const wchar_t* sub : {L"", L"DLC\\"}) {
        WIN32_FIND_DATAW d;
        swprintf(path, MAX_PATH, L"%ls\\ENV\\PRODUCTION\\%ls*", data, sub);
        HANDLE h = FindFirstFileW(path, &d);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == L'.') continue;
            swprintf(path, MAX_PATH, L"%ls\\ENV\\PRODUCTION\\%ls%ls\\WORLD\\MODELS.MVR", data, sub, d.cFileName);
            int hits = read_models(path, 2000, nullptr);
            if (hits > most) { most = hits; wcscpy_s(best, path); }
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    if (most) read_models(best, ~0u, &g_places);
    const wchar_t* name = wcsstr(best, L"PRODUCTION\\");
    logf("rooms: level %ls, places of %u of its %u rooms read", name ? name + 11 : L"not found", (u32)g_places.size(), (u32)g_levelIds.size());
}
static void places_worker() {
    if (InterlockedCompareExchange(&g_placesState, 0, 0) != 1) return;
    wchar_t dir[MAX_PATH];
    GetModuleFileNameW(nullptr, dir, MAX_PATH);
    wchar_t* cut = wcsrchr(dir, L'\\');
    if (cut) wcscpy_s(cut, MAX_PATH - (cut - dir), L"\\DATA");
    find_places(dir);
    InterlockedExchange(&g_placesState, 2);
}

// The game's list of rooms: manager +0x18 -> +8 count, +0xC references; reference +0xC -> room, its id at +0xC.
static void level_rooms(void* rooms, std::vector<u32>& ids) {
    ids.clear();
    void* list = field<void*>(rooms, 0x18);
    if (!list) return;
    void** refs = field<void**>(list, 0xC);
    for (u32 i = 0, n = field<u32>(list, 8); refs && i < n; i++) {
        void* z = refs[i] ? field<void*>(refs[i], 0xC) : nullptr;
        if (z) ids.push_back(field<u32>(z, 0xC));
    }
    std::sort(ids.begin(), ids.end());
}

// How full the game's memory for models / textures is.
struct Heap { u32 freeMb, blocks, blocksMost, sizeMb; };
static Heap heap_state(u32 streamer) {
    void* h = *at<void*>(streamer + 0x60);
    if (!h) return {~0u, 0, 0, 0};
    typedef u32(__thiscall* FreeFn)(void*);
    FreeFn f = *(FreeFn*)((u8*)*(void**)h + V_HEAP_FREE);
    return {f(h) >> 20, field<u32>(h, 0xC) - field<u32>(h, 0x10), field<u32>(h, 0xB0), field<u32>(h, 4) >> 20};
}
static bool below(const Heap& h, u32 mb) { return h.freeMb < mb || (h.blocksMost && h.blocks > h.blocksMost - h.blocksMost / 16); }
static const u32 FREE_MB_MIN = 500;                    // address space
static const u32 ADD_MODELS = 16, ADD_TEXTURES = 40;   // MB free: enough to ask for one more room
static const u32 LOW_MODELS = 8, LOW_TEXTURES = 20;    // less: let one go

static const u32 MUCH_MODELS = 48, MUCH_TEXTURES = 96;   // more: no need to wait for one room before asking for the next
static const u32 WAITING_MOST = 64;                    // requests waiting at a time then

// The rooms held, and the choice of the next one to load or let go. At most one change each time.
static std::vector<u32> g_held;
static Heap g_models, g_textures;
static double away(const Room& r) {   // metres from the camera to the room's box
    double p[3] = {C.pos.x, C.pos.y, C.pos.z}, s = 0;
    for (int k = 0; k < 3; k++) { double d = fmax(0.0, fmax(r.lo[k] - p[k], p[k] - r.hi[k])); s += d * d; }
    return sqrt(s);
}
static bool holds(u32 id) { return std::find(g_held.begin(), g_held.end(), id) != g_held.end(); }
static void let_go(u32 id) { g_held.erase(std::remove(g_held.begin(), g_held.end(), id), g_held.end()); }

static void loading_step(u32 here, u32 mb) {
    static DWORD changed;     // when g_held last changed
    static bool full;         // a room was let go for lack of memory ...
    static D3 fullAt;         // ... with the camera here
    DWORD now = GetTickCount();
    if (g_held.empty()) full = false;
    g_models = heap_state(G_MODELS);
    g_textures = heap_state(G_TEXTURES);
    if (in_level(here)) {   // a room the file doesn't have: taken to be where the camera first met it
        bool known = false;
        for (const Room& r : g_places) if (r.id == here) known = true;
        float p[3] = {(float)C.pos.x, (float)C.pos.y, (float)C.pos.z};
        if (!known) g_places.push_back({here, {p[0], p[1], p[2]}, {p[0], p[1], p[2]}});
    }
    const Room *next = nullptr, *last = nullptr;
    double nextAway = 0, lastAway = 0;
    for (const Room& r : g_places) {
        if (!in_level(r.id)) continue;
        double d = r.id == here ? 0 : away(r);
        if (holds(r.id)) {
            if (r.id != here && (!last || d > lastAway)) { last = &r; lastAway = d; }
        } else if (!next || d < nextAway) { next = &r; nextAway = d; }
    }
    if (now - changed < 100) return;
    // The game's own "still loading" (+0x10) is no use here: it waits for the rooms' scripts, which the pause stops.
    u32 waiting = *at<u32>(G_MODELS + 0x4C) + *at<u32>(G_TEXTURES + 0x4C);
    bool settled = !waiting;
    bool tight = below(g_models, ADD_MODELS) || below(g_textures, ADD_TEXTURES) || mb < FREE_MB_MIN + 100;
    bool low = below(g_models, LOW_MODELS) || below(g_textures, LOW_TEXTURES) || mb < FREE_MB_MIN ||
               (tight && !settled && now - changed > 8000);   // something waits that doesn't fit
    if (low) {
        if (!last || now - changed < 1500) return;   // the memory of the one before takes a moment to come back
        logf("rooms: nearly full (%u MB for models, %u MB for textures, %u MB of address space free): the one %.0f m away let go, %u held",
             g_models.freeMb, g_textures.freeMb, mb, lastAway, (u32)g_held.size() - 1);
        let_go(last->id);
        changed = now;
        full = true;
        fullAt = C.pos;
        return;
    }
    if (!next) return;
    bool much = !below(g_models, MUCH_MODELS) && !below(g_textures, MUCH_TEXTURES) && mb > FREE_MB_MIN + 200 &&
                waiting < WAITING_MOST;
    if (!much && now - changed < (settled ? 500u : 5000u) && next->id != here) return;
    if (tight) {
        if (!last || lastAway < nextAway + 5) return;
        let_go(last->id);   // make room for a nearer one
        changed = now;
        return;
    }
    D3 m = C.pos - fullAt;
    if (full && fc::dot3(m, m) < 64 && (!last || nextAway >= lastAway)) return;   // it didn't fit from here a moment ago
    full = false;
    g_held.push_back(next->id);
    changed = now;
}

static u32 view_room() {
    void* views = *at<void*>(G_VIEWS);
    void* v = views ? field<void*>(views, 0x8C) : nullptr;
    return v ? field<u32>(v, 0x330) : ~0u;
}
static u32 rooms_loaded() {
    static u32 ids[512];
    u32 n = 512;
    void* rooms = *at<void*>(G_ROOMS);
    if (!rooms) return 0;
    ((RoomsFn)(g_base + F_ROOMS))(rooms, 0, 0, ids, &n);
    return n;
}

static u32 player_room(void* mgr) {   // the character the game's camera belongs to; else the last one the game used
    void* src = field<void*>(mgr, M_ACTIVE);
    void* who = src ? field<void*>(src, CAM_OWNER) : nullptr;
    u32 r = who ? field<u32>(who, 0x1B0) : ~0u;
    return r != ~0u ? r : field<u32>(mgr, M_ROOM);
}

static void rooms_frame(void* mgr) {   // every frame, camera on or off
    static bool held;
    static u32 most;
    u32 waiting = physics_waiting(), size = *at<u32>(G_QUEUE_SIZE);
    bool ours = C.on && C.pausedByUs;
    g_physicsRun = ours;
    // Should the queue fill up all the same: no more room changes until it has emptied.
    bool hold = ours && size && waiting > (held ? size / 8 : size / 2);
    if (hold != held) logf("rooms: loading %s, %u of %u physics commands waiting", hold ? "held" : "goes on", waiting, size);
    held = hold;
    g_roomsRun = ours && S.loadPaused && !hold;
    if (!C.on) { g_held.clear(); most = 0; return; }
    if (waiting > most) most = waiting;
    void* rooms = *at<void*>(G_ROOMS);
    u32 r = view_room();
    if (rooms) {
        ViewpointFn keep = (ViewpointFn)(g_base + F_VIEWPOINT);
        u32 p = player_room(mgr);
        if (p != ~0u) keep(rooms, 0, p);
        for (u32 id : g_held) if (id != p) keep(rooms, 0, id);
    }
    static u32 room, loaded, held_n;
    static DWORD next, nextStep, nextLine;
    DWORD now = GetTickCount();
    if ((int)(now - nextStep) < 0) return;
    nextStep = now + 100;
    u32 mb = free_mb();
    LONG places = InterlockedCompareExchange(&g_placesState, 0, 0);
    if (rooms && places != 1) {
        static std::vector<u32> ids;
        level_rooms(rooms, ids);
        if (ids != g_levelIds) {   // another level
            g_levelIds = ids;
            g_places.clear();
            g_held.clear();
            InterlockedExchange(&g_placesState, ids.empty() ? 0 : 1);
        } else if (places == 2 && !hold && (!ours || S.loadPaused)) loading_step(r, mb);
    }
    if ((int)(now - next) < 0) return;
    next = now + 500;
    u32 n = rooms_loaded();
    if (r != room || n != loaded || (u32)g_held.size() != held_n || (int)(now - nextLine) > 0) {
        logf("rooms: camera in %d, %u of %u loaded or loading, %u held, at %.1f %.1f %.1f; free: models %u of %u MB, textures %u of %u MB, address space %u MB; blocks %u / %u, %u / %u; waiting: %u + %u requests, %d; at most %u physics commands; %ld extra drawing batches; graphics buffers left %u, new objects without one %ld",
             (int)r, n, (u32)g_levelIds.size(), (u32)g_held.size(), C.pos.x, C.pos.y, C.pos.z, g_models.freeMb, g_models.sizeMb, g_textures.freeMb, g_textures.sizeMb, mb,
             g_models.blocks, g_models.blocksMost, g_textures.blocks, g_textures.blocksMost, *at<u32>(G_MODELS + 0x4C), *at<u32>(G_TEXTURES + 0x4C),
             rooms ? field<int>(rooms, 0xC) : 0, most, InterlockedExchange(&g_batches, 0), buffers_left(), InterlockedExchange(&g_shared, 0));
        nextLine = now + 10000;
    }
    room = r;
    loaded = n;
    held_n = (u32)g_held.size();
}

// ---- drawing ----
static void *g_jobsNext, *g_jobsStop, *g_results;

// What the game does once at the end of the view, for the 128 jobs so far.
static void __cdecl finish_batch() {
    typedef int(__cdecl* RunFn)(void* jobs, int wait);
    typedef void(__thiscall* EmptyFn)(void* queue);
    typedef bool(__thiscall* TakeFn)(void* queue);
    ((RunFn)(g_base + F_RUN_JOBS))(at<void>(G_JOBS), 1);
    ((EmptyFn)(g_base + F_EMPTY))(at<void>(G_JOBS));
    while (((TakeFn)(g_base + F_TAKE))(at<void>(G_JOBS_AFTER))) {}
    ((EmptyFn)(g_base + F_EMPTY))(at<void>(G_JOBS_AFTER));
    InterlockedIncrement(&g_batches);
}
// Stands in for "128 jobs made: stop" (edx = jobs made so far; eax, ecx = how far the room's objects are). Starting over
// sets what the game sets for job 0: the count, the result's place and the job's two entries on the stack (esi, edi).
static __declspec(naked) void batch_gate() {
    __asm {
        cmp edx, 0x80
        jb next
        cmp byte ptr [g_flying], 0
        je stop
        push eax
        push ecx
        call finish_batch
        pop ecx
        pop eax
        xor edx, edx
        mov dword ptr [esp + 0x18], edx
        mov edi, g_results
        mov dword ptr [esp + 0x14], edi
        lea edi, [esp + 0xA20]
        lea esi, [esp + 0x102C]
    next:
        jmp dword ptr [g_jobsNext]
    stop:
        jmp dword ptr [g_jobsStop]
    }
}

// ---- objects without a position buffer of their own ----
static const u32 BUFFERS_KEPT = 10000;   // not used for positions; a whole large level needs about 39,000 for everything else
static void *g_placeA, *g_placeASkip, *g_placeB, *g_placeBSkip;
// Stands in for the game's "make a buffer" for positions. The number 0 is the game's own answer when there are none left.
static u16* __cdecl place_buffer(u16* number, u8* dev, void* what, int data) {
    typedef u16*(__cdecl* MakeFn)(u16*, u8*, void*, int);
    if (field<u16>(dev, DEV_BUFFERS_LEFT) > BUFFERS_KEPT) return ((MakeFn)(g_base + F_BUFFER))(number, dev, what, data);
    InterlockedIncrement(&g_shared);
    *number = 0;
    return number;
}
// Stand in for "add esp, 8 / test al, al / jz": al = the object has moved, word [esp + 0Ch] = the number of its buffer.
static __declspec(naked) void place_gate_a() {
    __asm {
        add esp, 8
        test al, al
        jne write
        cmp word ptr [esp + 0x0C], 0
        je write
        jmp dword ptr [g_placeASkip]
    write:
        jmp dword ptr [g_placeA]
    }
}
// The second function (edi = the object, esi = what it is drawn with) only writes the position. The first also writes the
// object's 5 or 6 other values, which one with its own buffer still has there from before.
static void __cdecl place_rest(u8* obj, void** context) {
    typedef u32*(__cdecl* RecordFn)(u32 id);
    typedef void(__cdecl* WriteFn)(void* dev, int slot, int start, u32 values, u32 count);
    u32* rec = ((RecordFn)(g_base + F_RECORD))(field<u32>(obj, 0x30));   // +0 the values (in the object), +4 how many
    if (rec[0] - (u32)obj < 0x100 && rec[1] <= 6) ((WriteFn)(g_base + F_WRITE))(*context, 10, 5, rec[0], rec[1]);
}
static __declspec(naked) void place_gate_b() {
    __asm {
        add esp, 8
        cmp word ptr [esp + 0x0C], 0
        je shared
        test al, al
        jne write
        jmp dword ptr [g_placeBSkip]
    shared:
        push esi
        push edi
        call place_rest
        add esp, 8
    write:
        jmp dword ptr [g_placeB]
    }
}
// Stands in for "has the object's baked lighting changed" before the place of its lighting is written.
static bool __fastcall light_changed(u8* obj, void*, u32 mark) {
    typedef u32(__thiscall* ChangedFn)(void* obj, u32 mark);
    if ((u8)((ChangedFn)(g_base + F_CHANGED))(obj, mark)) return true;
    u32 id = field<u32>(obj, 0x30);
    return !field<u16*>(at<u8*>(G_GROUPS)[id >> 4 & 0x1FF], 0x54)[id >> 13];
}
static __declspec(naked) void hidden_gate() {   // none while flying; ebx = the view
    __asm {
        xor eax, eax
        cmp byte ptr [g_flying], 0
        jne done
        mov eax, [ebx + 0x310]
    done:
        ret
    }
}

// ---- HUD ----
static volatile u8 g_hideHud;
static void *g_hudDraw, *g_hudSkip;
// Stands in for "is this movie hidden" (esi = the movie: +0x0D hidden, +0x50 drawn on a texture). Runs on the threads
// that draw them.
static __declspec(naked) void hud_gate() {
    __asm {
        cmp byte ptr [esi + 0x0D], 0
        jne skip
        cmp byte ptr [g_hideHud], 0
        je draw
        cmp byte ptr [esi + 0x50], 0
        je skip
    draw:
        jmp dword ptr [g_hudDraw]
    skip:
        jmp dword ptr [g_hudSkip]
    }
}

// ---- pause ----
static const int PAUSE_AFTER = 4;
static bool is_paused() {
    void* s = *at<void*>(G_PAUSE);
    return s && (field<u32>(s, 0) & PAUSE_ANY);
}
static void set_pause(bool on) {
    void* s = *at<void*>(G_PAUSE);
    if (!s) return;
    if (on && !is_paused()) {
        ((PauseFn)(g_base + F_PAUSE))(s, PAUSE_MENU, 0);
        C.pausedByUs = true;
        logf("game paused");
    } else if (!on && C.pausedByUs) {
        ((ResumeFn)(g_base + F_RESUME))(s, PAUSE_MENU);
        C.pausedByUs = false;
        logf("game running");
    } else if (!on && is_paused()) logf("the game paused itself (its menu?): left alone");
}
static void toggle_pause() { C.pauseIn = 0; set_pause(!is_paused()); }

// ---- our camera ----
static D3 forward_of(double yaw, double pitch) {
    double cp = cos(pitch * kRad);
    return {cp * sin(yaw * kRad), sin(pitch * kRad), cp * cos(yaw * kRad)};
}
static D3 level_right(double yaw) { return {cos(yaw * kRad), 0, -sin(yaw * kRad)}; }
static double yaw_of(D3 f) { return atan2(f.x, f.z) / kRad; }
static double pitch_of(D3 f) { return asin(fmax(-1.0, fmin(1.0, f.y))) / kRad; }

// The level view as a frame. Roll (E = +) turns up towards right.
static Frame level_frame() {
    D3 f = forward_of(C.yaw, C.pitch), rn = level_right(C.yaw);
    D3 un = fc::norm3(kUp - f * fc::dot3(f, kUp));
    double cr = cos(C.roll * kRad), sr = sin(C.roll * kRad);
    return {f, rn * cr - un * sr, un * cr + rn * sr};
}
// yaw / pitch / roll from a frame, except within 1 degree of straight up / down (they keep their last values).
static void level_from(const Frame& v) {
    double roll, yaw = yaw_of(v.f);
    if (!fc::levelRoll(v, kUp, level_right(yaw), 1.0, &roll)) return;
    C.pitch = pitch_of(v.f);
    C.yaw = yaw;
    C.roll = roll;
}

static float frame_dt() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = (float)((double)(now.QuadPart - C.last.QuadPart) / (double)freq.QuadPart);
    C.last = now;
    return dt > 0.1f ? 0.1f : dt < 0 ? 0 : dt;
}

static void turn_on(void* mgr, void* src) {
    fc::reloadSettings();
    log_state("camera on, before", mgr);
    C.manager = mgr;
    C.pos = d3(&field<float>(src, CAM_POS));
    C.yaw = C.pitch = C.roll = 0;
    level_from(frame_of(&field<float>(src, CAM_ROT)));
    C.fr = false;
    C.fovSet = false;
    C.fov = C.fovGame = field<float>(src, CAM_FOV);
    C.speed = S.speed;
    C.pausedByUs = false;
    C.lostSince = 0;
    QueryPerformanceCounter(&C.last);
    InterlockedExchange(&C.mx, 0);
    InterlockedExchange(&C.my, 0);
    InterlockedExchange(&C.wheel, 0);
    C.on = true;
    logf("start: pos %.3f %.3f %.3f, yaw %.2f pitch %.2f roll %.2f, fov %.2f, speed %.2f", C.pos.x, C.pos.y, C.pos.z, C.yaw,
         C.pitch, C.roll, C.fov, C.speed);
    fc::P.visible = fc::K.panelOnStart != 0;
    C.pauseIn = fc::K.pauseOnOpen ? PAUSE_AFTER : 0;
}

static void turn_off(void* mgr, const char* why) {
    if (!C.on) return;
    C.on = false;
    C.offAt = GetTickCount();
    field<u8>(mgr, M_USE_FREE) = 0;
    if (C.pausedByUs) set_pause(false);
    logf("camera off (%s)", why);
}

static void move(float dt, bool focused, const fc::Controls& in) {
    LONG mx = InterlockedExchange(&C.mx, 0), my = InterlockedExchange(&C.my, 0);
    LONG wheel = InterlockedExchange(&C.wheel, 0);
    if (!focused) return;
    if (wheel || in.notches) {
        C.speed = fc::wheelSpeed(C.speed, (float)wheel / WHEEL_DELTA + in.notches, fc::K.wheelStep);
        fc::panelRedraw();
    }
    if (_stricmp(fc::K.mouseLook, "hold") == 0 && !down(VK_RBUTTON)) mx = my = 0;
    fc::Look mouse = fc::mouseLook((float)mx, (float)my);
    double right = mouse.right + in.lookRight * dt, up = mouse.up + in.lookUp * dt, roll = in.roll * dt;   // degrees
    if (!fc::K.freeRotation) {   // back to level mode: upright if it was upside down (fc::uprightRoll)
        if (C.fr) C.roll = fc::uprightRoll(C.roll);
        C.fr = false;
    }
    else if (!C.fr) { C.F = level_frame(); C.fr = true; }
    if (C.fr) {
        C.F.look(right, up, roll);
        level_from(C.F);
    } else {
        C.yaw = remainder(C.yaw + right, 360);
        C.pitch = fmax(-89.0, fmin(89.0, C.pitch + up));
        C.roll = remainder(C.roll + roll, 360);
    }
    if (in.zoom) {
        C.fov = fc::zoom(C.fov, in.zoom * dt);
        C.fovSet = true;
        fc::panelRedraw();
    }
    double step = (double)C.speed * in.speed * dt;
    if (C.fr) C.pos = C.pos + (C.F.f * in.fwd + C.F.r * in.right + C.F.u * in.up) * step;   // up = screen up
    else C.pos = C.pos + (forward_of(C.yaw, C.pitch) * in.fwd + level_right(C.yaw) * in.right + kUp * in.up) * step;
}

// src: the game's own camera, or null while it has none.
static void write_view(void* mgr, void* cam, void* src) {
    if (src) {   // near / far as the game has them
        C.fovGame = field<float>(src, CAM_FOV);
        if (!C.fovSet) C.fov = C.fovGame;
        field<float>(cam, CAM_NEAR) = field<float>(src, CAM_NEAR);
        field<float>(cam, CAM_FAR) = field<float>(src, CAM_FAR);
    }
    quat_of(C.fr ? C.F : level_frame(), &field<float>(cam, CAM_ROT));
    float* p = &field<float>(cam, CAM_POS);
    p[0] = (float)C.pos.x; p[1] = (float)C.pos.y; p[2] = (float)C.pos.z;
    field<float>(cam, CAM_FOV) = C.fov;
    field<u8>(cam, CAM_MOVES) = 0;
    field<u8>(cam, CAM_NO_ROOM) = 0;
    field<u8>(mgr, M_USE_FREE) = 1;
}

// ---- settings panel (Tab) ----
enum { R_SPEED, R_LOOK, R_FOV, R_ROLL, R_FREE, R_PAUSE, ROWS };
static const wchar_t* const kRowName[ROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", L"Roll", L"Free rotation", fc::PAUSE_ROW};
static const wchar_t* const kRowCat[ROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera", L"Camera"};
static void row_text(int r, wchar_t* v, int n) {
    switch (r) {
    case R_SPEED: swprintf(v, n, L"%.2f m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00B0", C.fov); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00B0", fc::shownRoll(C.roll)); break;
    case R_FREE: swprintf(v, n, L"%ls", fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void row_change(int r, int dir, float k) {   // k: steps (1, 5 or 0.2)
    switch (r) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: C.fov = fc::zoom(C.fov, dir * k); C.fovSet = true; break;
    case R_ROLL: if (C.fr) { C.F.look(0, 0, dir * k); level_from(C.F); } else C.roll = remainder(C.roll + dir * k, 360); break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; break;
    }
}
static void reset_fov() { C.fov = C.fovGame; C.fovSet = false; }
static void reset_roll() { C.roll = 0; C.fr = false; }   // free: the frame is built again with no roll
static void reset_view() { reset_roll(); reset_fov(); }
static void row_reset(int r) {
    switch (r) {
    case R_SPEED: C.speed = S.speed; break;
    case R_FOV: reset_fov(); break;
    case R_ROLL: reset_roll(); break;
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); break;
    }
}
static bool row_edited(int r) {   // the value isn't the starting one (what R gives)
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
    v.heading = C.yaw;
    v.pitch = C.pitch;
}
static void panel_setup() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"Alien: Isolation";
    d.rows = ROWS;
    d.rowName = kRowName;
    d.rowCat = kRowCat;
    d.text = row_text;
    d.change = row_change;
    d.reset = row_reset;
    d.resetView = reset_view;
    d.edited = row_edited;
    d.view = view_info;
    d.lookRow = R_LOOK;
    d.pauseRow = R_PAUSE;
    d.paused = is_paused;
    d.togglePause = toggle_pause;
}

// ---- once a frame, just before the game hands its view to the renderer (game thread) ----
static volatile LONG g_frames;

static void camera_frame(void* mgr) {
    static fc::Press dump;
    if (InterlockedIncrement(&g_frames) == 1) logf("view hand-off running");
    if (!InterlockedCompareExchange(&g_settingsLoaded, 0, 0)) return;
    hook_window();
    bool focused = game_focused();
    void* src = field<void*>(mgr, M_ACTIVE);
    void* cam = field<void*>(mgr, M_FREE);
    if (dump(VK_F9, focused)) log_state("F9", mgr);

    if (C.on) {   // a level change: the manager drops its cameras
        DWORD now = GetTickCount() | 1;
        if (src) C.lostSince = 0;
        else if (!C.lostSince) C.lostSince = now;
        if (mgr != C.manager || !cam) turn_off(mgr, "the game replaced its camera manager");
        else if (C.lostSince && now - C.lostSince > 1000) turn_off(mgr, "the game has no camera: level change?");
    }

    fc::Controls in = fc::controls(C.on, focused, fc::P.visible);
    if (C.on && (in.open || in.exit)) turn_off(mgr, in.open ? "open key" : "exit key");
    else if (!C.on && in.open) {
        if (src && cam && !rooms_loaded()) logf("F5 ignored: no level loaded (main menu?)");
        else if (src && cam) turn_on(mgr, src);
        else logf("F5 ignored: no camera to start from (game's %p, free %p)", src, cam);
    } else if (C.on) {
        if (C.pauseIn && --C.pauseIn == 0) set_pause(true);
        if (in.pause) toggle_pause();
        if (focused) fc::panelPoll(in);
        move(frame_dt(), focused, in);
    }
    if (C.on) write_view(mgr, cam, src);
    cursor_frame(C.on, focused);
    g_hideHud = g_flying = C.on;
    rooms_frame(mgr);
    if (g_hwnd) fc::panelUpdate(g_hwnd, C.on);
}

// __fastcall with an unused second argument = __thiscall: the manager comes in ecx.
static void __fastcall view_hook(void* mgr, void*) {
    if (mgr) camera_frame(mgr);
    ((HandoffFn)(g_base + F_HANDOFF))(mgr);
}

// ---- setup ----
static bool check_sigs() {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    logf("exe at %p, timestamp %08lx, image size 0x%lx", g_base, nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    if (nt->OptionalHeader.SizeOfImage != IMAGE_SIZE) { logf("image size isn't 0x%x", IMAGE_SIZE); return false; }
    bool ok = true;
    for (const Sig& s : kSigs) {
        const u8* b = g_base + s.rva;
        if (memcmp(b, s.bytes, s.n) == 0) continue;
        logf("%s (exe+0x%x) not as expected: %02x %02x %02x %02x %02x %02x %02x %02x", s.name, s.rva, b[0], b[1], b[2], b[3],
             b[4], b[5], b[6], b[7]);
        ok = false;
    }
    return ok;
}

static bool patch(u32 rva, const void* bytes, int n) {
    u8* p = g_base + rva;
    DWORD old;
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) { logf("VirtualProtect exe+0x%x failed (%lu)", rva, GetLastError()); return false; }
    memcpy(p, bytes, n);
    VirtualProtect(p, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}
static bool patch_call(u32 rva, const void* target, int n) {   // a call to target, filled up to n bytes with nops
    u8 b[16];
    memset(b, 0x90, sizeof b);
    b[0] = 0xE8;
    LONG rel = (LONG)((const u8*)target - (g_base + rva + 5));   // relative to the next instruction
    memcpy(b + 1, &rel, 4);
    return patch(rva, b, n);
}

static bool patch_jump(u32 rva, const void* target, int n) {
    u8 b[16];
    memset(b, 0x90, sizeof b);
    b[0] = 0xE9;
    LONG rel = (LONG)((const u8*)target - (g_base + rva + 5));
    memcpy(b + 1, &rel, 4);
    return patch(rva, b, n);
}

// The game makes one memory area for models and one for textures, 128 and 300 MB, while the largest levels have 265 and 556 MB
// of them. Done before the game makes them: room for a whole level.
static const u32 MODELS_MB = 320, TEXTURES_MB = 640, MODELS_BLOCKS = 0x4000, TEXTURES_BLOCKS = 0x2000;
static bool enlarge_heaps() {
    MEMORYSTATUSEX m = {sizeof m};
    GlobalMemoryStatusEx(&m);
    if (m.ullTotalVirtual >> 20 < 3500 || m.ullAvailPageFile >> 20 < 4096) {
        logf("rooms: the game's own memory sizes kept (%u MB of address space, %u MB of memory left on this PC)",
             (u32)(m.ullTotalVirtual >> 20), (u32)(m.ullAvailPageFile >> 20));
        return true;
    }
    u8 models[11] = {0x68, 0xCC, 0, 0, 0, 0xBF, 0, 0, 0, 0, 0x90};                       // push 0CCh; mov edi, size; nop
    u8 textures[12] = {0xBF, 0, 0, 0, 0, 0x8B, 0x86, 0x90, 0x20, 0, 0, 0x90};           // mov edi, size; mov eax, [esi+2090h]; nop
    u32 a = MODELS_MB << 20, b = TEXTURES_MB << 20;
    memcpy(models + 6, &a, 4);
    memcpy(textures + 1, &b, 4);
    return patch(SIZE_MODELS, models, 11) && patch(SIZE_TEXTURES, textures, 12) &&
           patch(BLOCKS_MODELS + 1, &MODELS_BLOCKS, 4) && patch(BLOCKS_TEXTURES + 1, &TEXTURES_BLOCKS, 4);
}

static bool install_hook() {
    g_pauseAt = at<void*>(G_PAUSE);
    g_hudDraw = at<void>(HUD_DRAW);
    g_hudSkip = at<void>(HUD_SKIP);
    bool ok = patch_call(CALL_ROOMS, &rooms_hook, 5) && patch_call(GATE_ZONES, &rooms_gate, 7) &&
              patch_call(GATE_RAYS, &rooms_gate, 7) && patch_call(GATE_VIEW, &rooms_gate, 9) &&
              patch_call(GATE_PHYSICS, &physics_gate, 7) && patch_jump(HUD_CHECK, &hud_gate, 6);
    g_jobsNext = at<void>(JOBS_NEXT);
    g_jobsStop = at<void>(JOBS_STOP);
    g_results = at<void>(G_RESULTS);
    ok = ok && patch_jump(JOBS_FULL, &batch_gate, 12) && patch_call(HIDDEN_GET, &hidden_gate, 6);
    g_placeA = at<void>(PLACE_A_WRITE);
    g_placeASkip = at<void>(PLACE_A_SKIP);
    g_placeB = at<void>(PLACE_B_WRITE);
    g_placeBSkip = at<void>(PLACE_B_SKIP);
    ok = ok && patch_jump(PLACE_A, &place_gate_a, 11) && patch_jump(PLACE_B, &place_gate_b, 11) &&
         patch_call(CALL_BUFFER, &place_buffer, 5) && patch_call(LIGHT_A, &light_changed, 5) && patch_call(LIGHT_B, &light_changed, 5);
    ok = ok && enlarge_heaps() && patch_call(CALL_HANDOFF, &view_hook, 5);
    if (ok) logf("view hand-off, rooms and HUD hooked (exe+0x%x, +0x%x, +0x%x)", CALL_HANDOFF, CALL_ROOMS, HUD_CHECK);
    return ok;
}

static DWORD WINAPI worker(void*) {
    fc::loadSettings("AlienIsolation", kSettings, kSettingCount);
    fc::pad::start();
    panel_setup();
    InterlockedExchange(&g_settingsLoaded, 1);
    for (int i = 0; i < 600 && !g_frames; i++) Sleep(500);
    if (!g_frames) logf("the view hand-off has not run after 5 min: F5 only works once it runs");
    for (;; Sleep(100)) places_worker();
}

// ---- stand-in xinput1_3.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog("AlienIsolation");
    logf("---- viewpoint-freecam %s xinput1_3.dll build %d loaded (common code v%d)", "AlienIsolation", BUILD, FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput1_3");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    g_base = (u8*)GetModuleHandleW(nullptr);
    // Hooked here, before the game's code runs, so no thread can be inside the bytes being replaced.
    if (!check_sigs() || !install_hook()) { logf("camera not available: this isn't the AI.exe it was made for"); return TRUE; }
    fc::pad::hookImports();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
