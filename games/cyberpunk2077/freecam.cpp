// Cyberpunk 2077: viewpoint-freecam free camera. Stand-in xinput9_1_0.dll (same scheme as games/nomanssky).
//
// Loaded as xinput9_1_0.dll next to Cyberpunk2077.exe (install.ps1 puts it there; the game imports that Windows DLL, and
// Windows looks in the exe's folder first). Every export jumps to the original (stubs from proxies/xinput9_1_0/).
//
// Finding the game's functions: the game ships bin\x64\cyberpunk2077_addresses.json, which lists every function and
// global by the SHA-256 of its C++ name. For the exe this was made with the addresses are built in; for any other version
// they are looked up in that file by the same hashes. Nothing is hooked unless the file belongs to the exe and the
// game's tables hold the expected functions. Only pointers in tables are swapped, except for four calls
// (world detail and wide field of view below).
//
// How it works:
//  - The camera system keeps the view the renderer gets at +0x60 (RenderView below). Each rendered frame the renderer
//    collects it through the camera system's vtable (slot 0x1D0, "hand-off"). Our hook moves the camera and writes our
//    view there first, then recalculates its matrices and the culling frustum (+0x440) with the game's own functions.
//  - The camera system's tick (called through a table of function pointers) writes the game's view there; after it we
//    note that view and put ours back, so whatever reads the view between the two sees ours too.
//  - Axes: X right, Y forward, Z up at no rotation, metres. Positions are whole numbers, 131072 to the metre, so the
//    world ends at 16384 m. The field of view is the vertical one.
//  - Pause: what the game's system menu does: time slowed to a millionth through the time system's list of named
//    slow-downs, under a name of our own, and sounds paused under the same name. If the game itself holds time still (the
//    phone menu does), that can't be undone here: the panel's Game row stays on "paused" and can't be used.
//  - UI: it is made of layers, and every pass over them (update, draw, put on screen) first asks each one through its
//    vtable (slot 0x140) whether it belongs to the screen (0) or to something in the world (1). While the camera is on
//    the HUD, pop-ups and videos answer 2, so every pass skips them. The same question tells us whether a menu or loading
//    screen is up, where the camera stays closed.
//  - People and cars: the game makes them around V and draws flat stand-ins further out. While the camera is on, the
//    functions that choose those places get the camera's position (camera system slots 0x218 and 0x238), and the one for
//    the full models is told there is no player (player system slot 0x1E0): then it uses the camera by itself. The game
//    has a fixed number of models and moves them to where they are needed, but never one that is near V: the functions
//    that decide this get the camera's position too. Every other caller of these three gets the game's own answer.
//  - Sound: V's camera tells the sound system where the ears are, through an update function in a table. While the camera
//    is on, that function sends the camera's place instead.
//  - World loading: each frame the game lists up to 5 places to load the world around. The camera is added as another.
//  - World detail: what that finds is then thinned out by two more distance checks, measured from V alone. The first drops
//    objects V is too far from, the second drops the coarse stand-ins V is close to. Far from V the camera would lose the
//    fine objects and keep the stand-ins. The two calls that make these checks go to functions of ours, which run the game's
//    own check: the first for V's place and the camera's, keeping what either finds, the second for the camera's alone.
//    Fine objects around V aren't drawn from far away, so there the stand-ins are needed.
//  - Wide field of view: each view made for the renderer carries a factor (+0x24) of max(1, 1.7 tan^2(fov / 2)), and an
//    object is left out once its squared distance times that factor passes its limit. The game's own fields of view stay
//    near 1; at 152 degrees it is 27 and hardly anything is left. The two calls that make a frame's views go to a function
//    of ours, which sets the factor to 1 while the camera is on.
//  - Graphics buffers: the renderer has room for 32768, and the game crashes when they run out, which loading around two
//    places can do. So the free ones are counted: the fewer there are, the shorter the camera's distances for world detail, and if
//    that isn't enough, the world isn't loaded around the camera until there are more again.
//  - Input: the game reads keyboard and mouse as raw input. GetRawInputData and PeekMessageW are replaced in the exe's
//    import table: while the camera is on, presses and mouse movement don't get through. Key-down messages do: the game
//    does nothing with them, and Steam's overlay looks for its keys (F12, Shift+Tab) when they are dispatched.
//  - Depth of field: the hand-off copies the game's into the frame; ours is written over that copy, worked out from distance
//    and intensity (photo mode's f-number) as photo mode does.
//  - Picture and effects: for every frame the game works out all its picture values (the areas' and weather's, blended) and
//    keeps them in the frame. After that function (scene vtable slot 0x128) the rows that were changed are written there.
//    Neither changes anything the game keeps, so there is nothing to put back.
//  - FreeRotation (shared setting, panel row): turns about the camera's own axes (fc_frame.h).
//
// Threads: the hand-off and the tick run on the game's worker threads (g_lock guards the camera); the panel is updated
// on the window's thread, from PeekMessageW.
// Settings: %APPDATA%\viewpoint-freecam\settings.ini + Cyberpunk2077.ini; log: ...\logs\Cyberpunk2077.log.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <intrin.h>
#include <utility>
#include "proxies/xinput9_1_0/stub_names.h"
#include "freecam_common.h"
using fc::logf;
using fc::down;

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

extern "C" void* g_real[];

static const int BUILD = 22;

// ---- addresses ----
enum Sym { HANDOFF, RECOMPUTE, FRUSTUM, TICK, TICK_TABLE, CAMERA_VT, TIME_VT, SLOW_VT, SLOW_SET, SLOW_UNSET,
           STREAM_VT, STREAM_UPDATE, CAM_POS, CAM_TRANSFORM, PLAYER_VT, PLAYER_GET, CROWD_AREAS, CROWD_AREA, CROWD_FAR_1,
           CROWD_FAR_2, CROWD_FAR_3, CROWD_UPDATE, CROWD_REUSE_1, CROWD_REUSE_2, ENGINE, LISTENER, LISTENER_SEND, SOUND_PAUSE,
           SOUND_RESUME, CAM_ACTIVE, CAM_BLEND, CAM_FRUSTUM, DETAIL_VT, DETAIL_ATTACH, DETAIL_VIEW, ANIM_VIEW, FADE_VT, FADE_STEP,
           PICTURE_VT, PICTURE, FOCUS_VALUES, WORLD_PICK, NEAR_ONE, NEAR_MANY, MAKE_VIEW, FRAME_VIEWS, MAKE_BUFFER,
           L_WATERMARK, L_NOTES, L_MENU, L_VIDEO, L_HUD, L_PHOTO, L_LOADING, SYMS };
struct Symbol { const char* name; const char* sha; u32 rva; };   // rva: in the exe with the time stamp below
static Symbol g_sym[SYMS] = {
    {"camera hand-off", "37dd06b07413fc176aa3b36ff7ef9b4e8fe98b9801c8c3303b1cd5ef733a13a1", 0x23E4290},
    {"view recalculation", "d0d3d51b6e00e0f0744b8de3bc8ac422ff31f14eb824385503085081cc68f3c4", 0x5E3A90},
    {"frustum from matrix", "e97cb5b3f6b2743cabd1bbfd9acfbcba6411b49a100ce726ff004e50de555a3a", 0x2F6880},
    {"camera tick", "5ce9aead9196b4f49db141a0ab189dc63237d60ce1f9c9e2a0d0dfea2137e1e1", 0x23EC410},
    {"camera tick's table", "4c140e8e75592c800c2b0df855b0e4fb6c5728353289f97a1f520fcf94a07883", 0x4D5A708},
    {"camera system vtable", "78db4552ee8065a33ba4e9a11389e4aed21b9fc83cb242174163c1c615238356", 0x47FCB18},
    {"time system vtable", "db50d8bf00705b4729fa22b1ed94a6c63346e7706517745c8a1837f5e834725d", 0x4784338},
    {"slow-down list vtable", "229d56f45c59bffd5623bfd50f225dea51d2d9db46c22bf501d58f8e77f2bd2c", 0x4557830},
    {"slow-down set", "50a43b81c5c631b855cc6022158f38d8d22e89dce60a4e4c7e5fe03c54a9a29a", 0xE24A00},
    {"slow-down unset", "aedb1f124814af3b09fd4bc7aa7a7bb37e3848b9004115ce1f40e3c2102b6dea", 0xE24D80},
    {"world loading vtable", "0a5627349caaa0e449b93392dbf9e9397e5b301947b7256963fc867f2273e777", 0x4568378},
    {"world loading update", "ff080a323171a8e66dffe340d0d1925a803ca07043990ead4dd11955ccce0e2f", 0xE80880},
    {"camera position", "f3886a353a7ff468d12ad06ac2a5ca528114ee6c57a8ce2280c495bea77c16d3", 0x23E4EF0},
    {"camera transform", "0ef887d3def8482e34c83ca99079e392a2f51a46fc19b9f44f908aecede9bcac", 0x23E5810},
    {"player system vtable", "71b8dba386690c9019fdcd39ea32f33e81478c739fbe402258fa235c7b4f35d3", 0x499ED28},   // the class in use; its base has a table too
    {"player getter", "d11155a3257ae4696605f68467842701fe75b472ea42c360b8131c79b571dcbc", 0x21B8B70},
    {"crowd areas", "e16c730d121af05ef0091a3e1fd75f8ae32546c6bcb81393867709a09271ec49", 0x2781D50},
    {"crowd area", "811d7c351b19a864e0383607928a112da7cc1e0f66e5fc5d009170ccc7839b0a", 0x27932C0},
    {"distant crowd 1", "4c52ae44e49b501b5f8a193a4a44fb8edaa78ae06217b175c227b932da74026e", 0x27B65F0},
    {"distant crowd 2", "4d46e3b700b99f9ed4d852dcda3f4659beab6ffdac910ae140465c138b1c8d17", 0x27B7870},
    {"distant crowd 3", "f7b3a17c7dcf720e6e348662897680b4c37270d24526a1336d885c7917bec2ec", 0x27B58F0},
    {"crowd update", "cc218444d47e3cae3f4edcbc290c674afc66a042dcd0d2105808bfca7bffab8c", 0x2786F20},
    {"crowd reuse 1", "06605e45b3314a4c33199b9c1a96d3c84217e7795236c8aae845cd91e7370b40", 0x27AEC60},
    {"crowd reuse 2", "4fa336b332bba764437870b57732407fd0c97672fa48dec68568b523e3a48518", 0x27AEE60},
    {"engine", "347be984cccfcc3d23c0f65e3184ff09d7f0d335563e76fa4672d23f71242dc9", 0x4FC5C20},
    {"listener update", "19c8b115e5c94be93f68b35d6b30f98039d99be346b0216b3829f23e35c4de4c", 0x20D48C0},
    {"listener send", "d217b4471105c05a92bace5dbd51f10d999eec5e77ecdf3cba40eef2273feb85", 0x38C17F0},
    {"sound pause", "32f3b8f963d0206ea8c4772136a005149e465b915f32898ebe82d4faf116e344", 0x9FB080},
    {"sound resume", "0b7bcd691a0f1427026f850c892b5119e83958bebb61018bcba29555bbdc1e51", 0x9FB000},
    {"active camera", "5b2e492710795d0678a0edfc4eb61a3bbaa2b113ed572500817934928cd2a3cd", 0x23E4E70},
    {"blended camera transform", "b365196463aced9b9109128694d8410e5941efb05ca5581bc1a5b946754e15ae", 0x23E58F0},
    {"camera view volume", "0dffdae3260b2ad370e320e3cd2f771d152a4a10e5f1e2c56dd3bd8a0cb02fb3", 0x23E5AE0},
    {"model detail vtable", "81cba84d60b6d22933b0d32197769c164ebad2710d97753a17452d76e78e0776", 0x4694E70},
    {"model detail start", "1a67bc99ca47121e38a3840f4543fc204ff4897c93cbab1ee6ed502187390d89", 0x1762EA0},
    {"model detail viewpoint", "002012ce04e9c737af9322fedf84fed5e4cd2c1057a572fb0b5c65891cec3819", 0x1764110},
    {"animation detail viewpoint", "0603851caa1fba52413ae5fec2f097a9ccab0dc5fa9a96342751a15b464780fd", 0x1899B20},
    {"model fade vtable", "527c1e53f3227f45ba1821308f6a72b1e4778413d9fce8f42b9b8dfc333eb482", 0x49A7118},
    {"model fade step", "24b8ed3a8d7e7a847a5325e882c47ede7d199fe3791025854ef2fcb16d3cd427", 0x33F24E0},
    {"scene vtable", "bbc5242ceba58ef31d758eecd43ddaa4c804af9af123dba599267ac7c5ff49cc", 0x4693BA0},
    {"picture values", "bff9400bb3ebe31f7ed6eceb916538597811fb47f8d162e8355e085077a9ac48", 0x1759E50},
    {"depth of field values", "8b635a14d4ff57f221ff55a98873958caf70c92aa0c515c14dbe38e21b02138b", 0x357AC00},   // not needed to run
    {"world choice", "3cc895794c467fa8c179b321df0dfdda4e43a893884f7c733ad72217dbe8512a", 0xFA4BF0},          // nor are these six
    {"distance check", "77e27e8d97ecd95291f3c09e2c1912b7dcc49bec60baceaaef5973f90caad25c", 0xFB54C0},
    {"distance check, several places", "a228cd6dd44296fe469bc1811cb7a6604cef1e0232333f157088241c14b35e38", 0xFB5D70},
    {"make a view", "ae1433e7cd46086106fb682b55b72fadcd913641535457881c1846e523caf03a", 0x5E2CD0},
    {"views of a frame", "c40c46b96bc749f72ffafc81e2937811e280e5c73652be1708ee9add8fabcda6", 0x34642E0},
    {"make a graphics buffer", "ef833929b4954f69424c3daadd72b292119d8731d2772bcce45fbe983dc5b8d9", 0x38E7720},
    {"watermark layer", "011f6a6d0ab2917a1669220d3f72cb39306de3d00305e09712a4b184cfca4291", 0x45045E8},
    {"notification layer", "6eee418086721393aeb5fd3bcc4d0662574ecd1d9d64db4f445e413bcd5fc7e2", 0x4516818},
    {"menu layer", "97aa4895e8cdf6cd9db3d56083c927a2e69ebad9735f3a985c7e58ade7987912", 0x452F890},
    {"video layer", "2f2c8987999cc1e44e84544e8a2b58ed5eb6757dd38e0e7e3732347e78278b27", 0x45087B0},
    {"HUD layer", "3d2063374baa6e0a077cf0db34fba755f69a9a108843dcebf8d3874956fc1cc6", 0x4526960},
    {"photo mode layer", "60ef3663ea54eca7390b8574cea83278a294e9e1c54e1d501268775dbf774ae9", 0x452B0D8},
    {"loading layer", "a34ef65f505a693bf893ee2b0ee7a51636f26636ec9499d2be674d56e33d2e9a", 0x45225B0},
};
const DWORD KNOWN_STAMP = 0x6B0DCF48;   // game version 2.51

static u8* g_base;
static void* sym(Sym s) { return g_base + g_sym[s].rva; }
static IMAGE_NT_HEADERS* exe_headers() { return (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew); }

// ---- the game's structures ----
struct RenderView {          // camera system +0x60
    int pos[3]; int pad0;    // 131072 = 1 m
    float quat[4];           // x, y, z, w
    float fov;               // degrees, vertical
    float hideScale;         // squared distances count this many times when objects are left out (1 or more)
    float aspect, zoom;      // zoom: the picture's scale on top of the field of view (aiming)
};
static_assert(offsetof(RenderView, fov) == 0x20 && offsetof(RenderView, hideScale) == 0x24 && offsetof(RenderView, zoom) == 0x2C, "RenderView layout");
const int CS_GAME = 0x40, CS_VIEW = 0x60, CS_VIEWPROJ = 0x230, CS_FRUSTUM = 0x440, CS_COUNT = 0x54;
const int SLOT_HANDOFF = 0x1D0, SLOT_CAM_POS = 0x218, SLOT_CAM_TRANSFORM = 0x238, SLOT_PLAYER = 0x1E0, SLOT_STREAM = 0x10;
const int SLOT_CAM_ACTIVE = 0x210, SLOT_CAM_BLEND = 0x240, SLOT_CAM_FRUSTUM = 0x258, SLOT_DETAIL_ATTACH = 0x178, SLOT_FADE = 0x08;
const int DT_CAMERA = 0x78, DT_POS = 0x124, DT_FOV = 0x130;   // model detail: camera system; float[3] and degrees, used when no camera is active
const int SC_CLOCK = 0x18, SC_PART = 0x1C, SC_FADE = 0x267BB8;   // renderer's scene: fade clock (256ths of a fade), its fraction, seconds a fade takes
const int SLOT_PICTURE = 0x128;
// The frame's picture values. Floats, except the two switches (u8).
const int PIC_EXPOSURE = 0x630, PIC_EXPOSURE_ADD = 0x634, PIC_CONTRAST = 0x660, PIC_SATURATION = 0x668, PIC_GRAIN = 0x700 /* 4 */,
          PIC_BLOOM = 0x7B0, PIC_FRINGE_ON = 0xA10, PIC_FRINGE = 0xA18 /* x, y */, PIC_VIGNETTE_ON = 0xA28,
          PIC_VIGNETTE_RADIUS = 0xA2C, PIC_VIGNETTE_POWER = 0xA30;
struct FocusValues { float amount, nearBlur, nearFocus, farBlur, farFocus; u8 useNear, useFar; };   // metres
const int VIEW_FOCUS = 0x50;                       // in the frame's camera, the hand-off's second output
const int LAYER_PLACE = 0x140, LAYER_SHOWN = 0xB0;   // UI layer: vtable slot (0 = screen, 1 = world), u8 it is visible
const int TS_GAME = 0x40, TS_SLOW = 0xD0;          // time system: its game, the slow-down list
const int GAME_KIND = 0xC0;                        // u8: 2 and 3 = the script function leaves time alone
const int SLOW_SLOT_SET = 0x10, SLOW_SLOT_UNSET = 0x18;
const int SLOW_LOCK = 0x08, SLOW_ENTRIES = 0x10, SLOW_COUNT = 0x1C;   // u8: readers, 0xFF = being changed; pointer; u32
struct SlowDown { void* vt; u64 name; float target; u8 pad0[0x10]; float scale; u8 pad1[0x60]; };
static_assert(offsetof(SlowDown, scale) == 0x24 && sizeof(SlowDown) == 0x88, "SlowDown layout");
const int ENGINE_SOUND = 0xC8;                     // engine: its sound system
const int SND_EARS = 0x10, SND_OVERRIDE = 0x70, SND_PAUSERS = 0x218, SND_LOCK = 0x221;   // Ears; u8; u32 (room for 6); u8
struct Ears { float pos[4], forward[4], up[4]; };
const double PER_METRE = 131072.0, WORLD_END = 16000.0;

struct Observer {            // a place to load the world around
    float pos[3], posAhead[3];                     // posAhead: moved along the velocity
    float vel[2];
    u8 kind, pad0[15];
    float boxMin[4], boxMax[4];                    // min > max = no box: use the position
    u8 flag, pad1[15];
};
static_assert(sizeof(Observer) == 0x60 && offsetof(Observer, boxMin) == 0x30 && offsetof(Observer, flag) == 0x50, "Observer layout");
struct StreamFrame { u8 head[0x10]; Observer obs[5]; int count; };
static_assert(offsetof(StreamFrame, count) == 0x1F0, "StreamFrame layout");

typedef u64 (*HandoffFn)(u8* cs, void* ctx);
typedef u64 (*TickFn)(void* a, void* b, void* c, void* d);
typedef u64 (*StreamFn)(void* self, void* a, StreamFrame** ctx, void* d);
typedef void (*RecomputeFn)(void* view);
typedef void (*FrustumFn)(void* frustum, const void* viewProj);
typedef void* (*GetSystemFn)(void* game, void* type);
typedef void (*SlowSetFn)(void* list, u64 name, float scale, float seconds, u64 easeIn, u64 easeOut, void* listener);
typedef u64 (*SlowUnsetFn)(void* list, u64 name, u64 easeOut);
typedef void (*ListenerFn)(u8* self, void* a, void* b, void* c);
typedef void (*ListenerSendFn)(void* unused, const float* pos, const float* forward, const float* up);
typedef void (*SoundPauseFn)(u8* sound, u64 name);
static ListenerFn g_listenerOrig;
static HandoffFn g_handoffOrig;
static TickFn g_tickOrig;
static StreamFn g_streamOrig;

// ---- settings (Cyberpunk2077.ini) ----
static struct {
    float speed = 8.0f;    // metres a second
} S;
static fc::Setting kSettings[] = {
    {"Camera", "Speed", fc::ST_FLOAT, &S.speed, 0, "Flying speed at the start, in metres per second. The mouse wheel changes it."},
};
static const int kSettingCount = sizeof kSettings / sizeof *kSettings;
static volatile LONG g_ready;      // settings loaded, everything hooked

// ---- small vector maths ----
struct V3 { double x, y, z; };
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
static double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V3 norm(V3 a) { double l = sqrt(dot(a, a)); return l > 1e-12 ? a * (1.0 / l) : a; }
static fc::D3 d3(V3 a) { return {a.x, a.y, a.z}; }
static V3 v3(fc::D3 a) { return {a.x, a.y, a.z}; }
static const V3 kUp = {0, 0, 1};
static const double kRad = 3.14159265358979 / 180.0;

// ---- camera state (g_lock) ----
static SRWLOCK g_lock = SRWLOCK_INIT;
static volatile DWORD g_lockedBy;      // thread id: lets a crash inside frame() let go of it
static void lock() { AcquireSRWLockExclusive(&g_lock); g_lockedBy = GetCurrentThreadId(); }
static void unlock() { g_lockedBy = 0; ReleaseSRWLockExclusive(&g_lock); }
static struct {
    volatile bool on;
    u8* cs;                    // the camera system it flies in
    V3 pos;
    double yaw, pitch, roll;   // degrees; yaw grows to the right, 0 = +Y
    bool fr;                   // FreeRotation: the view is the frame below (yaw / pitch / roll are filled in from it)
    fc::Frame F;
    float speed, fov, fovGame;
    alignas(16) float viewProj[16];   // the drawn view's, for functions that ask between two frames
    RenderView game;           // the game's own view, as last written by its tick
    LARGE_INTEGER last;
    volatile bool wantPause;
} C;
static volatile LONG g_mx, g_my, g_wheel;   // raw mouse counts and wheel units since the last frame
static volatile DWORD g_frameAt;            // the last hand-off of the camera's own camera system

static bool game_focused() {
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}
// The camera is on and its frames are coming (they stop on a loading screen: then the game gets its input and UI back).
static bool flying() { return C.on && GetTickCount() - g_frameAt < 500; }

// Runs fn(arg); a crash in it is logged and the camera stops. The game has its own vectored exception handler, which ends
// the game at a memory fault before this is asked: so never read a pointer here to find out whether it is good.
static LONG note_crash(const char* what, EXCEPTION_POINTERS* e) {
    logf("%s: exception %08lx at %s", what, e->ExceptionRecord->ExceptionCode, fc::Where(e->ExceptionRecord->ExceptionAddress).text);
    return EXCEPTION_EXECUTE_HANDLER;
}
template <class Arg> static bool guarded(const char* what, void (*fn)(Arg), Arg arg) {
    __try { fn(arg); return true; }
    __except (note_crash(what, GetExceptionInformation())) { return false; }
}

// ---- view <-> yaw / pitch / roll ----
static V3 forward_of(double yaw, double pitch) {
    double cp = cos(pitch * kRad);
    return {cp * sin(yaw * kRad), cp * cos(yaw * kRad), sin(pitch * kRad)};
}
static V3 level_right(V3 f) { return norm(cross(f, kUp)); }
static fc::Frame level_frame() {   // roll: + = clockwise (up turns towards the right)
    V3 f = forward_of(C.yaw, C.pitch), r = level_right(f), u = cross(r, f);
    double cr = cos(C.roll * kRad), sr = sin(C.roll * kRad);
    return {d3(f), d3(r * cr - u * sr), d3(u * cr + r * sr)};
}
// yaw / pitch / roll from the frame, except within 1 degree of straight up / down (they keep their last values).
static void level_from_frame() {
    V3 f = v3(C.F.f);
    double roll;
    if (!fc::levelRoll(C.F, d3(kUp), d3(level_right(f)), 1.0, &roll)) return;
    C.pitch = asin(fmax(-1.0, fmin(1.0, f.z))) / kRad;
    C.yaw = atan2(f.x, f.y) / kRad;
    C.roll = roll;
}
// Unit quaternion of the rotation that takes X, Y, Z to right, forward, up.
static void quat_of(const fc::Frame& v, float* q) {
    V3 r = v3(v.r), f = v3(v.f), u = v3(v.u);
    double m[3][3] = {{r.x, f.x, u.x}, {r.y, f.y, u.y}, {r.z, f.z, u.z}}, o[4], t = m[0][0] + m[1][1] + m[2][2];
    if (t > 0) {
        double s = sqrt(t + 1) * 2;
        o[3] = s / 4; o[0] = (m[2][1] - m[1][2]) / s; o[1] = (m[0][2] - m[2][0]) / s; o[2] = (m[1][0] - m[0][1]) / s;
    } else {
        int i = m[1][1] > m[0][0] ? 1 : 0;
        if (m[2][2] > m[i][i]) i = 2;
        int j = (i + 1) % 3, k = (i + 2) % 3;
        double s = sqrt(fmax(0.0, m[i][i] - m[j][j] - m[k][k] + 1)) * 2;
        o[3] = (m[k][j] - m[j][k]) / s; o[i] = s / 4; o[j] = (m[j][i] + m[i][j]) / s; o[k] = (m[k][i] + m[i][k]) / s;
    }
    for (int i = 0; i < 4; i++) q[i] = (float)o[i];
}
static fc::Frame frame_of(const float* q) {
    double x = q[0], y = q[1], z = q[2], w = q[3];
    return {d3(norm({2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x)})),
            d3(norm({1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y)})),
            d3(norm({2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)}))};
}

// ---- writing the view ----
static void refresh(u8* cs) {
    ((RecomputeFn)sym(RECOMPUTE))(cs + CS_VIEW);
    ((FrustumFn)sym(FRUSTUM))(cs + CS_FRUSTUM, cs + CS_VIEWPROJ);
}
static void write_view(u8* cs) {
    RenderView* v = (RenderView*)(cs + CS_VIEW);
    const double p[3] = {C.pos.x, C.pos.y, C.pos.z};
    for (int i = 0; i < 3; i++) v->pos[i] = (int)lround(p[i] * PER_METRE);
    quat_of(C.fr ? C.F : level_frame(), v->quat);
    v->fov = C.fov;
    v->zoom = 1;
    refresh(cs);
    memcpy(C.viewProj, cs + CS_VIEWPROJ, sizeof C.viewProj);
}
static void write_game_view(u8* cs) {
    memcpy(cs + CS_VIEW, &C.game, sizeof C.game);
    refresh(cs);
}

// ---- pause ----
static u64 name_hash(const char* s) {   // the game's names: 64-bit FNV-1a
    u64 h = 0xCBF29CE484222325ull;
    for (; *s; s++) h = (h ^ (u8)*s) * 0x100000001B3ull;
    return h;
}
static u64 pause_name() { static const u64 n = name_hash("viewpoint-freecam"); return n; }
static bool g_pauseSet;      // hand-off thread
static volatile bool g_held; // the game itself keeps time (nearly) still
static u8* sound_system() {
    u8* engine = *(u8**)sym(ENGINE);
    return engine ? *(u8**)(engine + ENGINE_SOUND) : nullptr;
}
static void* slow_list(u8* cs, bool say) {
    void** game = *(void***)(cs + CS_GAME);
    if (!game) return nullptr;
    void* type = (*(void* (**)(void*))sym(TIME_VT))(nullptr);   // its type getter ignores `this`
    u8* ts = type ? (u8*)((GetSystemFn)(*(void***)game)[1])(game, type) : nullptr;
    if (!ts || *(void**)ts != sym(TIME_VT)) { if (say) logf("pause: no time system (%p)", ts); return nullptr; }
    u8* g = *(u8**)(ts + TS_GAME);
    if (g && (u8)(g[GAME_KIND] - 2) <= 1) { if (say) logf("pause: not possible here"); return nullptr; }
    void* list = *(void**)(ts + TS_SLOW);
    if (!list || *(void**)list != sym(SLOW_VT)) { if (say) logf("pause: no slow-down list (%p)", list); return nullptr; }
    return list;
}
static void apply_pause(u8* cs) {
    bool want = C.on && C.wantPause;
    if (want == g_pauseSet) return;
    void* list = slow_list(cs, true);
    u8* sound = sound_system();
    if (!want && sound) ((SoundPauseFn)sym(SOUND_RESUME))(sound, pause_name());
    if (!list) {
        C.wantPause = g_pauseSet = false;
        return;
    }
    void** vt = *(void***)list;
    if (want) {
        void* none[2] = {};
        ((SlowSetFn)vt[SLOW_SLOT_SET / 8])(list, pause_name(), 1e-6f, -1.0f, 0, 0, none);   // the values the system menu uses
        if (sound && *(u32*)(sound + SND_PAUSERS) < 6) ((SoundPauseFn)sym(SOUND_PAUSE))(sound, pause_name());
    } else ((SlowUnsetFn)vt[SLOW_SLOT_UNSET / 8])(list, pause_name(), 0);
    g_pauseSet = want;
    logf("game %s", want ? "paused" : "running");
}
// Notes whether the game's own slow-downs keep time still. They are multiplied; the strongest slow motion in play is well
// above a twentieth.
static void watch_time(u8* cs) {
    u8* list = (u8*)slow_list(cs, false);
    if (!list) { g_held = false; return; }
    volatile char* readers = (volatile char*)(list + SLOW_LOCK);
    char n = *readers;
    if ((u8)n >= 0x7F || _InterlockedCompareExchange8(readers, n + 1, n) != n) return;   // busy: next frame
    struct { u64 name; float target, scale; } other[8];
    int others = 0;
    const SlowDown* e = *(SlowDown**)(list + SLOW_ENTRIES);
    float all = 1;
    u64 names = 0;
    for (u32 i = 0, count = *(u32*)(list + SLOW_COUNT); e && i < count; i++) {
        if (e[i].name == pause_name()) continue;
        all *= e[i].scale;
        names = names * 31 + e[i].name;
        if (others < 8) other[others++] = {e[i].name, e[i].target, e[i].scale};
    }
    _InterlockedExchangeAdd8(readers, -1);
    bool held = all < 0.05f;
    static u64 last;
    if (names != last || held != g_held) {
        for (int i = 0; i < others; i++) logf("time: the game's slow-down %016llx, scale %g now, %g wanted", other[i].name, other[i].scale, other[i].target);
        logf("time: %s", held ? "held still by the game" : others ? "slowed by the game" : "not slowed by the game");
    }
    last = names;
    g_held = held;
}

// ---- hooks: UI layers ----
struct Layer { Sym vt; bool hide; int (*orig)(u8*); volatile DWORD seenAt, shownAt; };
static Layer g_layer[] = {{L_WATERMARK, true}, {L_NOTES, true}, {L_MENU, false}, {L_VIDEO, true}, {L_HUD, true}, {L_PHOTO, true},
                          {L_LOADING, false}};
const int LAYERS = sizeof g_layer / sizeof *g_layer, MENU = 2, LOADING = 6;
// Several threads ask, some of them more than once a frame.
template <int I> static int layer_hook(u8* self) {
    Layer& l = g_layer[I];
    l.seenAt = GetTickCount();
    if (self[LAYER_SHOWN]) l.shownAt = l.seenAt;
    return l.hide && flying() ? 2 : l.orig(self);
}
static bool shown(const Layer& l) { return l.shownAt && (int)(l.seenAt - l.shownAt) < 100 && GetTickCount() - l.shownAt < 1000; }
static const char* screen_up() {   // the camera is no use on these
    return shown(g_layer[MENU]) ? "a menu is open" : shown(g_layer[LOADING]) ? "a loading screen or start-up video is showing" : nullptr;
}
static void log_layers(const char* when) {
    char t[300] = "";
    for (const Layer& l : g_layer) {
        strcat_s(t, ", ");
        strcat_s(t, g_sym[l.vt].name);
        strcat_s(t, !l.seenAt ? " never seen" : shown(l) ? " visible" : " hidden");
    }
    logf("%s: %s", when, t + 2);
}
template <int... I> static bool hook_layers(std::integer_sequence<int, I...>) {
    int (*const hooks[])(u8*) = {&layer_hook<I>...};
    bool ok = true;
    for (int i = 0; i < LAYERS; i++) {
        void** slot = (void**)((u8*)sym(g_layer[i].vt) + LAYER_PLACE);
        g_layer[i].orig = (int (*)(u8*))*slot;
        ok = fc::replacePointer(slot, (void*)hooks[i]) && ok;
    }
    return ok;
}

// ---- depth of field, picture and effects ----
// A row follows the game's value until it is changed; every opening of the camera starts there again.
enum Pic { P_DOF, P_FOCUS, P_BLUR, P_RANGE, P_EXPOSURE, P_CONTRAST, P_SATURATION, P_BLOOM, P_VIGNETTE, P_FRINGE, P_GRAIN, PICS };
static struct { volatile float game, own; volatile bool set; } g_pic[PICS];
static float pic(int i) { return g_pic[i].set ? g_pic[i].own : g_pic[i].game; }
// Blur grows evenly from 0 at the sharp zone's ends to its full size at the "blur" distances. That size (radius in pixels) =
// amount x a share of the picture's height: twice BLUR_SHARE sideways, four times upwards, both / sqrt 2. The share is one number
// in the exe, changed here for the Intensity row; the amount alone isn't enough: 1 is only 0.45% of a 16:9 picture's width, and
// above sqrt 2 the sharp picture shows through the blur (the shader mixes the two by (amount / sqrt 2) ^ 1/16).
const float BLUR_SHARE = 0.004f, AMOUNT_FULL = 1.41421356f;
// Where the game has no depth of field of its own: photo mode's distance, sharp from the camera to twice that.
const float FOCUS_START = 8, FOCUS_BAND = 1;
const float BLUR_MOST = 100;                       // % of the picture's width
const float VIGNETTE_POWER = 2.5f, VIGNETTE_RADIUS = 3.33f;
static float* g_share;                             // the exe's BLUR_SHARE; null = not found
static float g_aspect = 16 / 9.f;                  // width / height
static bool g_ownFocus;                            // this frame's depth of field is ours
static float blur_width(float amount, float share) { return 100 * amount * 2 * share / g_aspect; }   // % of the width, mean of both directions
static void set_share(float v) {
    DWORD old;
    if (!g_share || *g_share == v || !VirtualProtect(g_share, 4, PAGE_READWRITE, &old)) return;
    *g_share = v;
    VirtualProtect(g_share, 4, old, &old);
}
// The function's one `mulss xmm, [rip + ..]` with that number.
static void find_share() {
    IMAGE_NT_HEADERS* nt = exe_headers();
    const u8 *f = (u8*)sym(FOCUS_VALUES), *end = g_base + nt->OptionalHeader.SizeOfImage - 4;
    for (const u8* p = f; g_sym[FOCUS_VALUES].rva && p < f + 0x3F0; p++) {
        if (p[0] != 0xF3 || p[1] != 0x0F || p[2] != 0x59 || (p[3] & 0xC7) != 0x05) continue;
        const u8* at = p + 8 + *(const int*)(p + 4);
        if (at > g_base && at < end && *(const float*)at == BLUR_SHARE) { g_share = (float*)at; break; }
    }
    if (g_share) logf("blur size at exe+0x%llx", (u64)((u8*)g_share - g_base));
    else logf("blur size not found: the blur can't get larger than %.2f%% of the picture's width", blur_width(AMOUNT_FULL, BLUR_SHARE));
}
static void reset_picture() {
    for (auto& p : g_pic) p.set = false;
    g_pic[P_FOCUS].game = FOCUS_START;
    g_pic[P_BLUR].game = fc::BLUR_START;
    g_pic[P_RANGE].game = FOCUS_BAND * 100;
}
// Sharp within `band` of the distance; full blur a whole distance behind that and half of one in front, where a real lens' blur
// that starts growing as fast would be as large.
static FocusValues focus_values(float dist, float band, float amount) {
    FocusValues v;
    v.amount = amount;
    v.farFocus = dist * (1 + band);
    v.farBlur = v.farFocus + dist;
    v.nearFocus = dist * (1 - band);                // 0 or less: nothing in front is blurred
    v.nearBlur = v.nearFocus - dist / 2;
    v.useNear = v.useFar = 1;
    return v;
}
static void write_focus(u8* view) {
    FocusValues& v = *(FocusValues*)(view + VIEW_FOCUS);
    bool on = v.amount > 0 && (v.useNear || v.useFar);
    g_pic[P_DOF].game = on;
    bool usable = on && v.useFar && v.farFocus > 0;   // the game's own, as distance, intensity and range
    float band = usable && v.useNear && v.nearFocus > 0 && v.nearFocus <= v.farFocus ?
                 (v.farFocus - v.nearFocus) / (v.farFocus + v.nearFocus) : FOCUS_BAND;
    g_pic[P_FOCUS].game = usable ? v.farFocus / (1 + band) : FOCUS_START;
    g_pic[P_BLUR].game = usable ? blur_width(v.amount, BLUR_SHARE) : fc::BLUR_START;
    g_pic[P_RANGE].game = band * 100;
    if (!pic(P_DOF)) v.amount = 0;
    else if (!on || g_pic[P_FOCUS].set || g_pic[P_BLUR].set || g_pic[P_RANGE].set) {
        float full = pic(P_BLUR) / blur_width(AMOUNT_FULL, BLUR_SHARE);   // 1 = the largest without changing the share
        FocusValues o = focus_values(pic(P_FOCUS), pic(P_RANGE) / 100, AMOUNT_FULL * (g_share ? 1 : fminf(1, full)));
        memcpy(&v, &o, offsetof(FocusValues, useFar) + 1);
        set_share(BLUR_SHARE * full);
        g_ownFocus = true;
    }
}
static void write_picture(u8* frame) {
    auto at = [frame](int off) -> float& { return *(float*)(frame + off); };
    float &power = at(PIC_VIGNETTE_POWER), &radius = at(PIC_VIGNETTE_RADIUS), *fringe = &at(PIC_FRINGE), *grain = &at(PIC_GRAIN);
    g_pic[P_EXPOSURE].game = at(PIC_EXPOSURE) + at(PIC_EXPOSURE_ADD);
    g_pic[P_CONTRAST].game = at(PIC_CONTRAST);
    g_pic[P_SATURATION].game = at(PIC_SATURATION);
    g_pic[P_BLOOM].game = at(PIC_BLOOM);
    g_pic[P_VIGNETTE].game = frame[PIC_VIGNETTE_ON] ? power / VIGNETTE_POWER : 0;
    g_pic[P_FRINGE].game = frame[PIC_FRINGE_ON] ? fmaxf(fringe[0], fringe[1]) : 0;
    g_pic[P_GRAIN].game = fmaxf(grain[0], fmaxf(grain[1], grain[2]));
    if (g_pic[P_EXPOSURE].set) at(PIC_EXPOSURE_ADD) = g_pic[P_EXPOSURE].own - at(PIC_EXPOSURE);
    if (g_pic[P_CONTRAST].set) at(PIC_CONTRAST) = g_pic[P_CONTRAST].own;
    if (g_pic[P_SATURATION].set) at(PIC_SATURATION) = g_pic[P_SATURATION].own;
    if (g_pic[P_BLOOM].set) at(PIC_BLOOM) = g_pic[P_BLOOM].own;
    if (g_pic[P_VIGNETTE].set) {   // more than the game's: both grow as in photo mode; less: both shrink towards 0
        float own = g_pic[P_VIGNETTE].own, was = g_pic[P_VIGNETTE].game;
        if (!was) power = radius = 0;
        if (own >= was) radius += (own - was) * VIGNETTE_RADIUS;
        else radius *= own / was;
        power = own * VIGNETTE_POWER;
        frame[PIC_VIGNETTE_ON] = own > 0;
    }
    if (g_pic[P_FRINGE].set) {
        float own = g_pic[P_FRINGE].own, was = g_pic[P_FRINGE].game;
        for (int i = 0; i < 2; i++) fringe[i] = was ? fringe[i] * own / was : own;
        frame[PIC_FRINGE_ON] = own > 0;
    }
    if (g_pic[P_GRAIN].set) {
        float add = g_pic[P_GRAIN].own - g_pic[P_GRAIN].game;
        for (int i = 0; i < 3; i++) grain[i] = fmaxf(0, grain[i] + add);
    }
}
typedef u64 (*PictureFn)(void* scene, u8* frame, void* c, void* d);
static PictureFn g_pictureOrig;
static u64 picture_hook(void* scene, u8* frame, void* c, void* d) {
    u64 r = g_pictureOrig(scene, frame, c, d);
    static volatile bool broken;
    if (!broken && flying() && frame && !guarded("picture", write_picture, frame)) broken = true;
    static volatile LONG said;
    if (flying() && !broken && !InterlockedExchange(&said, 1))
        logf("picture: the game's exposure %+.3f, contrast %.3f, saturation %.3f, bloom %.4f, vignette %.3f (radius %.3f), fringing %.3f, grain %.3f",
             g_pic[P_EXPOSURE].game, g_pic[P_CONTRAST].game, g_pic[P_SATURATION].game, g_pic[P_BLOOM].game, g_pic[P_VIGNETTE].game,
             *(float*)(frame + PIC_VIGNETTE_RADIUS), g_pic[P_FRINGE].game, g_pic[P_GRAIN].game);
    return r;
}

// ---- on / off ----
static void turn_on(u8* cs) {
    log_layers("F5");
    if (const char* why = screen_up()) { logf("F5 ignored: %s", why); return; }
    RenderView* v = (RenderView*)(cs + CS_VIEW);
    if (!(v->fov > 0 && v->fov < 179)) { logf("F5 ignored: the game's camera has no usable field of view (%.2f)", v->fov); return; }
    fc::reloadSettings();
    C.game = *v;
    C.cs = cs;
    C.pos = {v->pos[0] / PER_METRE, v->pos[1] / PER_METRE, v->pos[2] / PER_METRE};
    C.F = frame_of(v->quat);
    C.yaw = C.pitch = C.roll = 0;
    level_from_frame();
    C.fr = false;
    float zoom = v->zoom > 0 ? v->zoom : 1;
    C.fov = C.fovGame = (float)(2 * atan(tan(v->fov * 0.5 * kRad) / zoom) / kRad);
    C.speed = S.speed;
    reset_picture();
    QueryPerformanceCounter(&C.last);
    InterlockedExchange(&g_mx, 0);
    InterlockedExchange(&g_my, 0);
    InterlockedExchange(&g_wheel, 0);
    C.wantPause = fc::K.pauseOnOpen != 0;
    fc::P.visible = fc::K.panelOnStart != 0;
    g_frameAt = GetTickCount();
    C.on = true;
    logf("camera on: camera system %p, pos %.2f %.2f %.2f, quat %.4f %.4f %.4f %.4f, yaw %.1f pitch %.1f roll %.1f, "
         "fov %.2f (game %.2f, zoom %.2f), aspect %.3f", cs, C.pos.x, C.pos.y, C.pos.z, v->quat[0], v->quat[1], v->quat[2],
         v->quat[3], C.yaw, C.pitch, C.roll, C.fov, v->fov, v->zoom, v->aspect);
}
static void turn_off(const char* why, u8* cs) {
    C.on = false;
    if (cs) write_game_view(cs);   // the tick may not run for a while (a menu is open)
    logf("camera off (%s)", why);
}

// ---- moving ----
static float frame_dt() {
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = (float)(now.QuadPart - C.last.QuadPart) / (float)freq.QuadPart;
    C.last = now;
    return dt > 0.1f ? 0.1f : dt < 0 ? 0 : dt;
}
static void move(float dt, bool focused, const fc::Controls& in) {
    LONG mx = InterlockedExchange(&g_mx, 0), my = InterlockedExchange(&g_my, 0), wheel = InterlockedExchange(&g_wheel, 0);
    if (wheel) {
        C.speed = fc::wheelSpeed(C.speed, (float)wheel / WHEEL_DELTA, fc::K.wheelStep);
        fc::panelRedraw();
    }
    if (!focused) return;
    if (_stricmp(fc::K.mouseLook, "hold") == 0 && !down(VK_RBUTTON)) mx = my = 0;
    fc::Look mouse = fc::mouseLook((float)mx, (float)my);
    float right = mouse.right + in.lookRight * dt, up = mouse.up + in.lookUp * dt, roll = in.roll * dt;   // degrees
    if (!fc::K.freeRotation) {   // level mode: roll within 90 degrees, also just after free rotation
        C.roll = fc::capRoll(C.roll);
        C.fr = false;
    } else if (!C.fr) { C.F = level_frame(); C.fr = true; }
    if (C.fr) {
        C.F.look(right, up, roll);
        level_from_frame();
    } else {
        C.yaw = remainder(C.yaw + right, 360.0);
        C.pitch = fmax(-89.0, fmin(89.0, C.pitch + up));
        C.roll = fc::capRoll(C.roll + roll);
    }
    if (in.zoom) { C.fov = fc::zoom(C.fov, in.zoom * dt); fc::panelRedraw(); }
    double step = (double)C.speed * in.speed * dt;
    V3 f = C.fr ? v3(C.F.f) : forward_of(C.yaw, C.pitch), r = C.fr ? v3(C.F.r) : level_right(f), u = C.fr ? v3(C.F.u) : kUp;
    C.pos = C.pos + (f * in.fwd + r * in.right + u * in.up) * step;
    double* p[3] = {&C.pos.x, &C.pos.y, &C.pos.z};
    for (double* a : p) *a = fmax(-WORLD_END, fmin(WORLD_END, *a));
}

static void toggle_pause() {
    if (g_held) logf("pause left alone: the game itself holds time still");
    else C.wantPause = !C.wantPause;
}

// ---- sound: where it is heard from ----
static volatile DWORD g_earsAt;      // the game's last listener update while the camera was on
static bool g_earsMoved;             // g_ears holds the game's own place (sound lock)
static Ears g_ears;
static void camera_transform(float* pos, float* quat, fc::Frame* frame = nullptr) {
    AcquireSRWLockShared(&g_lock);
    V3 p = C.pos;
    fc::Frame f = C.fr ? C.F : level_frame();
    ReleaseSRWLockShared(&g_lock);
    pos[0] = (float)p.x; pos[1] = (float)p.y; pos[2] = (float)p.z;
    if (quat) quat_of(f, quat);
    if (frame) *frame = f;
}
// The camera's place (on) or the game's last one (off), into the sound system and on to the sound engine.
static void place_ears(bool on) {
    u8* sound = sound_system();
    if (!sound) return;
    Ears e = {};
    if (on) {
        fc::Frame f;
        camera_transform(e.pos, nullptr, &f);
        V3 fw = v3(f.f), up = v3(f.u);
        e.pos[3] = 1;
        e.forward[0] = (float)fw.x; e.forward[1] = (float)fw.y; e.forward[2] = (float)fw.z;
        e.up[0] = (float)up.x; e.up[1] = (float)up.y; e.up[2] = (float)up.z;
    }
    volatile char* busy = (volatile char*)(sound + SND_LOCK);
    while (_InterlockedCompareExchange8(busy, (char)0xFF, 0) != 0) YieldProcessor();
    Ears* now = (Ears*)(sound + SND_EARS);
    if (on && !g_earsMoved) g_ears = *now;
    if (on || g_earsMoved) {
        if (!on) e = g_ears;
        *now = e;
        if (!sound[SND_OVERRIDE]) ((ListenerSendFn)sym(LISTENER_SEND))(nullptr, e.pos, e.forward, e.up);
    }
    g_earsMoved = on;
    _InterlockedExchange8(busy, 0);
}
static void listener_hook(u8* self, void* a, void* b, void* c) {
    if (flying()) {
        u64 id = *(u64*)(self + 0x120);            // the function's own test for being the one that counts
        u8* owner = *(u8**)(self + 0x128);
        if (id && owner && *(u64*)(owner + 0x360) == id) {
            if (!g_earsAt) logf("sound: heard from the camera");
            g_earsAt = GetTickCount() | 1;
            place_ears(true);
            return;
        }
    }
    g_listenerOrig(self, a, b, c);
}
// The table the listener's update is in has no name in the address list: the function is in only one table.
static void** find_listener_slot() {
    IMAGE_NT_HEADERS* nt = exe_headers();
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    void* fn = sym(LISTENER);
    void** found = nullptr;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (memcmp(sec[i].Name, ".rdata", 7) != 0) continue;
        void** p = (void**)(g_base + sec[i].VirtualAddress);
        for (void** end = p + sec[i].Misc.VirtualSize / 8; p < end; p++) {
            if (*p != fn) continue;
            if (found) return nullptr;
            found = p;
        }
    }
    return found;
}

// ---- hooks: hand-off and tick (game worker threads) ----
static void frame(u8* cs) {
    static bool first = true;
    if (first) { first = false; logf("hand-off running (camera system %p)", cs); }
    if (!g_ready || !*(int*)(cs + CS_COUNT)) return;
    if (C.on && cs != C.cs) {   // another world: the one we flew in is gone, or drawn beside it
        if (GetTickCount() - g_frameAt < 1000) return;
        lock();
        turn_off("the game loaded another world", nullptr);
        unlock();
    }
    bool focused = game_focused();
    lock();
    fc::Controls in = fc::controls(C.on, focused);
    const char* screen = C.on ? screen_up() : nullptr;
    if (screen) turn_off(screen, cs);
    else if (C.on && (in.open || in.exit)) turn_off(in.open ? "Open key" : "Exit key", cs);
    else if (!C.on && in.open) turn_on(cs);
    else if (C.on) {
        g_frameAt = GetTickCount();
        watch_time(cs);
        if (in.pause) toggle_pause();
        if (focused) fc::panelPoll(in);
        move(frame_dt(), focused, in);
    }
    if (C.on) write_view(cs);
    unlock();
    if (g_listenerOrig) {   // the game's listener update may stand still while paused
        if (C.on) { if (GetTickCount() - g_earsAt > 50) place_ears(true); }
        else if (g_earsMoved) { place_ears(false); g_earsAt = 0; }
    }
    if (!guarded("pause", apply_pause, cs)) C.wantPause = g_pauseSet = false;
}
static float view_aspect(u8* cs) {
    float a = ((RenderView*)(cs + CS_VIEW))->aspect;
    return a > 0.1f && a < 20 ? a : 16 / 9.f;
}
static u64 handoff_hook(u8* cs, void* ctx) {
    static bool broken;
    if (!broken && !guarded("camera frame", frame, cs)) {
        broken = true;
        C.on = false;
        if (g_lockedBy == GetCurrentThreadId()) unlock();
        logf("camera switched off until the game is restarted");
    }
    u64 r = g_handoffOrig(cs, ctx);
    static bool noFocus;   // ctx: two pointers, the frame and its camera
    if (!noFocus && !broken && C.on && cs == C.cs && *(int*)(cs + CS_COUNT) && ctx && ((u8**)ctx)[1] &&
        (g_aspect = view_aspect(cs), g_ownFocus = false, !guarded("depth of field", write_focus, ((u8**)ctx)[1]))) noFocus = true;
    if (cs == C.cs || !C.on) {
        if (!C.on || noFocus || broken) g_ownFocus = false;
        if (!g_ownFocus) set_share(BLUR_SHARE);   // the game's own depth of field
    }
    return r;
}

static void after_tick(u8* cs) {
    lock();
    if (C.on && cs == C.cs) {
        C.game = *(RenderView*)(cs + CS_VIEW);
        write_view(cs);
    }
    unlock();
}
static u64 tick_hook(void* a, void* b, void* c, void* d) {   // *a = the camera system
    u8* cs = *(u8**)a;
    u64 r = g_tickOrig(a, b, c, d);
    if (C.on && cs == C.cs) after_tick(cs);
    return r;
}

// ---- free graphics buffers ----
// The renderer keeps its buffers in one table of a fixed size, with a list of the free places in front.
const int BUFFERS = 0x8000, BUFFERS_FREE = 0x08;
const int FULL_FROM = 6656, NOTHING_AT = 1536;       // free ones: the full distances from here up, none of them from here down
const int STOP_LOADING = 1024, LOAD_AGAIN = 2560;
static u8** g_renderer;
static int g_buffers;          // offset of the table in the renderer
static float g_reach = 1;      // the camera's distances for world detail, as a share of the game's
static bool g_noRoom;          // don't load around the camera at all
static bool find_buffers() {   // from the start of the function that takes a place: mov r13, [renderer] and lea r12, [r13+table]
    if (!g_sym[MAKE_BUFFER].rva) return false;
    u8* f = (u8*)sym(MAKE_BUFFER);
    static const u8 load[] = {0x4C, 0x8B, 0x2D}, table[] = {0x4D, 0x8D, 0xA5};
    int l = -1, t = -1;
    for (int i = 0; i < 0x60 && t < 0; i++) {
        if (l < 0 && !memcmp(f + i, load, 3)) l = i;
        else if (l >= 0 && !memcmp(f + i, table, 3)) t = i;
    }
    if (t < 0) return false;
    g_renderer = (u8**)(f + l + 7 + *(int*)(f + l + 3));
    g_buffers = *(int*)(f + t + 3);
    return true;
}
static int free_buffers() { return g_renderer && *g_renderer ? *(volatile int*)(*g_renderer + g_buffers + BUFFERS_FREE) : BUFFERS; }
// The distances follow the number of free buffers expected shortly, going by how fast they are being used up: a change takes a
// second or more to show in that number, and going by the number alone overshoots. For the same reason they grow slowly.
// Small changes are left alone, so that objects don't come and go.
static void watch_buffers(int left, float secs) {
    const float AHEAD = 1.5f, SMOOTH = 0.3f;   // seconds
    const float MOST = 2560;                   // ahead of the count: a short burst with plenty left changes nothing
    static int before;
    static float trend;                        // buffers per second
    if (secs > 0.5f) { before = left; trend = 0; }   // the camera was closed
    secs = fminf(secs, 0.1f);
    if (secs > 0) trend += ((left - before) / secs - trend) * fminf(1, secs / SMOOTH);
    before = left;
    float soon = left + fmaxf(-MOST, fminf(0, trend) * AHEAD);
    float want = fminf(1, fmaxf(0, (soon - NOTHING_AT) / (FULL_FROM - NOTHING_AT)));
    float slack = want > 0 && want < 1 ? 0.05f : 0;
    if (g_reach > want + slack) g_reach = fmaxf(want + slack, g_reach - secs * 3);
    else if (g_reach < want - slack) g_reach = fminf(want - slack, g_reach + secs * (1 / 40.f + fmaxf(0, want - slack - g_reach - 0.3f) / 10));   // faster when far off
    bool none = left < (g_noRoom ? LOAD_AGAIN : STOP_LOADING);
    if (none != g_noRoom) logf("graphics buffers: %d of %d free, the world is %s around the camera", left, BUFFERS, none ? "no longer loaded" : "loaded again");
    g_noRoom = none;
    static int lowest = BUFFERS;
    static int saidReach = 10;
    int r = (int)ceilf(g_reach * 10);
    if (left < lowest - 2048 || r != saidReach) {
        if (left < lowest) lowest = left;
        saidReach = r;
        logf("graphics buffers: %d of %d free, world detail around the camera at %.0f%% of its distances", left, BUFFERS, g_reach * 100);
    }
}

// ---- hook: world loading ----
static void add_observer(StreamFrame* s) {
    AcquireSRWLockShared(&g_lock);
    V3 p = C.pos;
    ReleaseSRWLockShared(&g_lock);
    static LARGE_INTEGER freq, last;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    watch_buffers(free_buffers(), (float)((double)(now.QuadPart - last.QuadPart) / freq.QuadPart));
    last = now;
    if (g_noRoom) return;
    int n = s->count;
    static bool said;
    if (!said) {
        said = true;
        logf("world loading: %d place(s) from the game, first %.1f %.1f %.1f; camera %.1f %.1f %.1f %s", n, s->obs[0].pos[0],
             s->obs[0].pos[1], s->obs[0].pos[2], p.x, p.y, p.z, n >= 1 && n < 5 ? "added" : "not added");
    }
    if (n < 1 || n >= 5) return;
    Observer o = {};
    float f[3] = {(float)p.x, (float)p.y, (float)p.z};
    memcpy(o.pos, f, sizeof f);
    memcpy(o.posAhead, f, sizeof f);
    for (int i = 0; i < 4; i++) { o.boxMin[i] = FLT_MAX; o.boxMax[i] = -FLT_MAX; }
    if (memcmp(&s->obs[n - 1], &o, sizeof o) == 0) return;   // the same frame's list again
    s->obs[n] = o;
    MemoryBarrier();
    s->count = n + 1;
}
static u64 stream_hook(void* self, void* a, StreamFrame** ctx, void* d) {
    static bool broken;
    if (!broken && flying() && ctx && *ctx && !guarded("world loading", add_observer, *ctx)) broken = true;
    return g_streamOrig(self, a, ctx, d);
}

// ---- hook: world detail ----
// Both checks set a bit in the mask for every object whose own distance (times scale) reaches the place. The first hands
// the work to the job system through ctx, the second does it on the spot; the game uses either, by the number of places.
typedef void (*NearOneFn)(void* objects, void* ctx, const float* pos, void* mask, float scale);
typedef void (*NearManyFn)(void* objects, const float* const* range, void* mask, float scale);   // range: begin, end
static void near_hook(void* objects, void* ctx, const float* pos, void* mask, float scale) {
    if (!flying()) { ((NearOneFn)sym(NEAR_ONE))(objects, ctx, pos, mask, scale); return; }
    AcquireSRWLockShared(&g_lock);
    V3 p = C.pos;
    ReleaseSRWLockShared(&g_lock);
    NearManyFn near_ = (NearManyFn)sym(NEAR_MANY);
    const float* player[2] = {pos, pos + 3};
    near_(objects, player, mask, scale);
    float reach = g_noRoom ? 0 : g_reach;
    if (reach <= 0) return;
    float at[3] = {(float)p.x, (float)p.y, (float)p.z};
    const float* camera[2] = {at, at + 3};
    static SRWLOCK own = SRWLOCK_INIT;
    static u64* bits;
    static size_t room;
    AcquireSRWLockExclusive(&own);
    size_t words = ((size_t)*(u32*)((u8*)objects + 0x0C) + 63) / 64;   // the number of objects
    if (words > room) {
        if (bits) HeapFree(GetProcessHeap(), 0, bits);
        bits = (u64*)HeapAlloc(GetProcessHeap(), 0, words * 2 * sizeof *bits);
        room = bits ? words * 2 : 0;
    }
    if (bits) {
        memset(bits, 0, words * sizeof *bits);
        near_(objects, camera, &bits, scale * reach);
        u64* to = *(u64**)mask;
        for (size_t i = 0; i < words; i++) to[i] |= bits[i];
        static bool said;
        if (!said) { said = true; logf("world detail: measured from the camera too, %d graphics buffers free", free_buffers()); }
    }
    ReleaseSRWLockExclusive(&own);
}
// The coarse stand-ins to drop: only those the camera is close to.
static void stand_in_hook(void* objects, void* ctx, const float* pos, void* mask, float scale) {
    if (!flying()) { ((NearOneFn)sym(NEAR_ONE))(objects, ctx, pos, mask, scale); return; }
    AcquireSRWLockShared(&g_lock);
    V3 p = C.pos;
    ReleaseSRWLockShared(&g_lock);
    float at[3] = {(float)p.x, (float)p.y, (float)p.z};
    const float* camera[2] = {at, at + 3};
    ((NearManyFn)sym(NEAR_MANY))(objects, camera, mask, scale * (g_noRoom ? 0 : g_reach));
}
// The two calls: the only ones to the check after V's place is asked for (call [rax+218h]).
static bool find_near_calls(u8** calls) {
    if (!g_sym[WORLD_PICK].rva || !g_sym[NEAR_ONE].rva || !g_sym[NEAR_MANY].rva) return false;
    static const u8 ask[] = {0xFF, 0x90, SLOT_CAM_POS & 0xFF, SLOT_CAM_POS >> 8, 0, 0};
    const int REACH = 0x100;
    u8* f = (u8*)sym(WORLD_PICK);
    u8* at = nullptr;
    for (int i = 0; i < 0x400 - (int)sizeof ask; i++) {
        if (memcmp(f + i, ask, sizeof ask) != 0) continue;
        if (at) return false;
        at = f + i;
    }
    if (!at) return false;
    int n = 0;
    for (u8* p = at + sizeof ask; p < at + REACH; p++) {
        if (*p != 0xE8 || p + 5 + *(int*)(p + 1) != sym(NEAR_ONE)) continue;
        if (n == 2) return false;
        calls[n++] = p;
    }
    static const u8 fine[] = {0x48, 0x8D, 0x8E, 0xB0, 0, 0, 0}, standIns[] = {0x48, 0x8D, 0x4E, 0x60};   // lea rcx, [rsi+list]
    auto before = [&](u8* call, const u8* what, size_t size) {
        for (u8* p = call - 0x40; p + size <= call; p++) if (!memcmp(p, what, size)) return true;
        return false;
    };
    return n == 2 && before(calls[0], fine, sizeof fine) && before(calls[1], standIns, sizeof standIns);
}
// Sends two calls to functions of ours. A call reaches 2 GB, so it goes through a jump placed near the exe.
static bool redirect_calls(u8* const (&calls)[2], void* hook0, void* hook1) {
    u8* jump = nullptr;
    u8* from = g_base + exe_headers()->OptionalHeader.SizeOfImage;
    for (u64 a = ((u64)from + 0xFFFF) & ~0xFFFFull; !jump && a < (u64)g_base + 0x70000000; a += 0x10000)
        jump = (u8*)VirtualAlloc((void*)a, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!jump) return false;
    void* hooks[2] = {hook0, hook1};
    for (int i = 0; i < 2; i++) {
        u8* j = jump + 16 * i;
        j[0] = 0x48; j[1] = 0xB8;   // mov rax, hook
        *(void**)(j + 2) = hooks[i];
        j[10] = 0xFF; j[11] = 0xE0;   // jmp rax
    }
    DWORD old;
    if (!VirtualProtect(jump, 0x1000, PAGE_EXECUTE_READ, &old)) return false;
    u8* start = calls[0];
    size_t size = calls[1] + 5 - start;
    if (!VirtualProtect(start, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    for (int i = 0; i < 2; i++) InterlockedExchange((volatile LONG*)(calls[i] + 1), (LONG)(jump + 16 * i - (calls[i] + 5)));
    VirtualProtect(start, size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), start, size);
    return true;
}
static bool hook_near_calls() {
    u8* calls[2];
    return find_near_calls(calls) && redirect_calls(calls, (void*)&near_hook, (void*)&stand_in_hook);
}

// ---- hook: wide field of view ----
typedef RenderView* (*MakeViewFn)(void* out, void* from, void* c);
static RenderView* view_hook(void* out, void* from, void* c) {
    RenderView* v = ((MakeViewFn)sym(MAKE_VIEW))(out, from, c);
    if (v && v->hideScale > 1 && flying()) v->hideScale = 1;
    return v;
}
static bool find_view_calls(u8** calls) {
    if (!g_sym[MAKE_VIEW].rva || !g_sym[FRAME_VIEWS].rva) return false;
    u8* f = (u8*)sym(FRAME_VIEWS);
    u8* end = g_base + exe_headers()->OptionalHeader.SizeOfImage - 5;
    int n = 0;
    for (u8* p = f; p < f + 0xE00 && p < end; p++) {
        if (*p != 0xE8 || p + 5 + *(int*)(p + 1) != sym(MAKE_VIEW)) continue;
        if (n == 2) return false;
        calls[n++] = p;
    }
    return n == 2;
}
static bool hook_view_calls() {
    u8* calls[2];
    return find_view_calls(calls) && redirect_calls(calls, (void*)&view_hook, (void*)&view_hook);
}

// ---- hooks: people and cars ----
// The start of the function the address is in (its parts are chained in the unwind data), as an offset in the exe.
static u32 function_of(void* at) {
    DWORD64 base;
    RUNTIME_FUNCTION* f = RtlLookupFunctionEntry((DWORD64)at, &base, nullptr);
    if (!f || base != (DWORD64)g_base) return 0;
    for (int i = 0; i < 32; i++) {
        const u8* u = g_base + f->UnwindData;
        if (!((u[0] >> 3) & UNW_FLAG_CHAININFO)) return f->BeginAddress;
        f = (RUNTIME_FUNCTION*)(u + 4 + 2 * ((u[2] + 1) & ~1));
    }
    return 0;
}
static void said_once(volatile LONG* said, const char* what) { if (!InterlockedExchange(said, 1)) logf("people and cars: %s", what); }

typedef float* (*CamPosFn)(u8* cs, float* out);
typedef u64 (*CamTransformFn)(u8* cs, float* a, float* b);   // two transforms (position, quaternion); true = b is the one to use
typedef void** (*PlayerFn)(void* self, void** out);          // out: a counted pointer (object, counter)
static CamPosFn g_camPosOrig;
static CamTransformFn g_camTransformOrig;
static PlayerFn g_playerOrig;
static float* cam_pos_hook(u8* cs, float* out) {
    float* r = g_camPosOrig(cs, out);
    if (!flying() || cs != C.cs) return r;
    u32 fn = function_of(_ReturnAddress());
    if (!fn) return r;
    static const struct { Sym fn; const char* what; } kinds[] = {
        {CROWD_FAR_1, "flat ones placed around the camera"}, {CROWD_FAR_2, "flat ones placed around the camera (2)"},
        {CROWD_FAR_3, "flat ones placed around the camera (3)"}, {CROWD_UPDATE, "models kept near the camera"},
        {CROWD_REUSE_1, "models moved to the camera (1)"}, {CROWD_REUSE_2, "models moved to the camera (2)"}};
    static volatile LONG said[sizeof kinds / sizeof *kinds];
    for (int i = 0; i < (int)(sizeof kinds / sizeof *kinds); i++) {
        if (fn != g_sym[kinds[i].fn].rva) continue;
        camera_transform(out, nullptr);
        said_once(&said[i], kinds[i].what);
        break;
    }
    return r;
}
static u64 cam_transform_hook(u8* cs, float* a, float* b) {
    u64 r = g_camTransformOrig(cs, a, b);
    if (!flying() || cs != C.cs) return r;
    u32 fn = function_of(_ReturnAddress());
    if (!fn || fn != g_sym[CROWD_AREA].rva) return r;
    camera_transform(a, a + 4);
    camera_transform(b, b + 4);
    static volatile LONG said;
    said_once(&said, "models placed around the camera");
    return 1;
}
static void** player_hook(void* self, void** out) {
    if (flying()) {
        u32 fn = function_of(_ReturnAddress());
        if (fn && fn == g_sym[CROWD_AREAS].rva) {
            out[0] = out[1] = nullptr;
            static volatile LONG said;
            said_once(&said, "their areas centred on the camera");
            return out;
        }
    }
    return g_playerOrig(self, out);
}

// ---- hooks: how detailed models are ----
// The game picks each model's version by its distance from the active camera, which stays with the player. Without an
// active camera it uses a place kept in the object that does this, so it gets that answer and our place.
typedef void** (*CamActiveFn)(u8* cs, void** out);           // out: a counted pointer (object, counter)
typedef u64 (*CamFrustumFn)(u8* cs, void* out);
typedef u64 (*DetailAttachFn)(u8* self, void* game);
typedef u64 (*FadeFn)(void* self, u8* frame);
static CamActiveFn g_camActiveOrig;
static CamTransformFn g_camBlendOrig;
static CamFrustumFn g_camFrustumOrig;
static DetailAttachFn g_detailAttachOrig;
static FadeFn g_fadeOrig;
static u8* volatile g_detail;   // the newest world's
static u64 detail_attach_hook(u8* self, void* game) {
    g_detail = self;
    return g_detailAttachOrig(self, game);
}
static void** cam_active_hook(u8* cs, void** out) {
    if (flying() && cs == C.cs) {
        u32 fn = function_of(_ReturnAddress());
        u8* d = g_detail;
        if (fn && fn == g_sym[DETAIL_VIEW].rva && d && *(u8**)(d + DT_CAMERA) == cs) {
            camera_transform((float*)(d + DT_POS), nullptr);
            *(float*)(d + DT_FOV) = C.fov;
            out[0] = out[1] = nullptr;
            static volatile LONG said;
            said_once(&said, "models as detailed as the camera's distance asks for");
            return out;
        }
    }
    return g_camActiveOrig(cs, out);
}
// Animation has its own idea of distance and of what is in view.
static bool animation_asks(u8* cs, void* ret) {
    if (!flying() || cs != C.cs) return false;
    u32 fn = function_of(ret);
    return fn && fn == g_sym[ANIM_VIEW].rva;
}
static u64 cam_blend_hook(u8* cs, float* a, float* b) {
    u64 r = g_camBlendOrig(cs, a, b);
    if (!animation_asks(cs, _ReturnAddress())) return r;
    camera_transform(a, a + 4);
    camera_transform(b, b + 4);
    static volatile LONG said;
    said_once(&said, "animated as seen from the camera");
    return r;
}
static u64 cam_frustum_hook(u8* cs, void* out) {
    u64 r = g_camFrustumOrig(cs, out);
    if (!animation_asks(cs, _ReturnAddress())) return r;
    alignas(16) float m[16];
    AcquireSRWLockShared(&g_lock);
    memcpy(m, C.viewProj, sizeof m);
    ReleaseSRWLockShared(&g_lock);
    ((FrustumFn)sym(FRUSTUM))(out, m);
    return r;
}
// A changed model fades in on the game's clock, but the old one is removed on the real one: while paused the new one would
// never appear. So the fade clock gets the real time then (the game's step adds next to nothing to it).
static void run_fades(u8* frame) {
    if (!(frame[0x30] & 2)) return;
    void** view = *(void***)frame;
    u8* scene = *(u8**)(((u8* (*)(void*))(*(void***)view)[4])(view) + 0xFB0);
    if (!scene) return;
    static struct { u8* scene; LONGLONG at; } seen[4];
    static int next;
    int i = 0;
    while (i < 4 && seen[i].scene != scene) i++;
    if (i == 4) { i = next++ & 3; seen[i] = {scene, 0}; }
    LARGE_INTEGER now, hz;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&hz);
    double dt = seen[i].at ? (double)(now.QuadPart - seen[i].at) / hz.QuadPart : 0;
    seen[i].at = now.QuadPart;
    if (!flying() || !(g_pauseSet || g_held)) return;
    u32& clock = *(u32*)(scene + SC_CLOCK);
    float& part = *(float*)(scene + SC_PART);
    if (clock >= 0xFFFFF000) return;   // the game stops it here too
    float step = part + (float)(dt < 0.1 ? dt : 0.1) * 255.0f / fmaxf(*(float*)(scene + SC_FADE), 0.001f);
    u32 whole = (u32)step, to = clock + whole;
    if ((clock ^ to) & 0xFFFFFF00) to &= 0xFFFFFF00;   // as the game: a new fade starts at its beginning
    clock = to;
    part = step - whole;
    static volatile LONG said;
    said_once(&said, "models fade in while paused");
}
static u64 fade_hook(void* self, u8* frame) {
    static bool broken;
    if (!broken && !guarded("model fades", run_fades, frame)) broken = true;
    return g_fadeOrig(self, frame);
}

// ---- hooks: input ----
static HWND g_hwnd;
static volatile bool g_keyHeld[256];   // pressed while the game wasn't to know: hidden until let go

// Whether the game may see this key press. Repeats of a hidden press stay hidden after the camera is closed.
static bool hide_key(UINT vk, bool up) {
    if (vk > 255) return false;
    if (up) { g_keyHeld[vk] = false; return false; }
    if (flying() || fc::sameKey(vk, fc::K.open) || (fc::sameKey(vk, fc::K.exit) && fc::exitKeyHidden())) g_keyHeld[vk] = true;
    return g_keyHeld[vk];
}

typedef UINT(WINAPI* GetRawInputDataFn)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
static GetRawInputDataFn g_rawOrig;
static UINT WINAPI raw_hook(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header) {
    UINT got = g_rawOrig(h, cmd, data, size, header);
    if (!g_ready || !data || cmd != RID_INPUT || got == (UINT)-1 || got < sizeof(RAWINPUTHEADER)) return got;
    RAWINPUT* ri = (RAWINPUT*)data;
    if (ri->header.dwType == RIM_TYPEKEYBOARD) {
        RAWKEYBOARD& k = ri->data.keyboard;
        if (hide_key(k.VKey, (k.Flags & RI_KEY_BREAK) != 0)) {   // a press becomes a release: also ends one from before
            k.Flags |= RI_KEY_BREAK;
            k.Message = k.Message == WM_SYSKEYDOWN ? WM_SYSKEYUP : WM_KEYUP;
        }
    } else if (ri->header.dwType == RIM_TYPEMOUSE && flying()) {
        RAWMOUSE& m = ri->data.mouse;
        if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            InterlockedAdd(&g_mx, m.lLastX);
            InterlockedAdd(&g_my, m.lLastY);
        }
        if (m.usButtonFlags & RI_MOUSE_WHEEL) InterlockedAdd(&g_wheel, (SHORT)m.usButtonData);
        m.usFlags = MOUSE_MOVE_RELATIVE;
        m.lLastX = m.lLastY = 0;
        m.usButtonFlags &= RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP | RI_MOUSE_BUTTON_4_UP |
                           RI_MOUSE_BUTTON_5_UP;
        m.usButtonData = 0;
    }
    return got;
}

static BOOL CALLBACK find_window(HWND h, LPARAM) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) || h == GetConsoleWindow()) return TRUE;
    RECT r;
    GetClientRect(h, &r);
    if (r.right - r.left < 320) return TRUE;
    g_hwnd = h;
    return FALSE;
}
static void window_thread_frame() {
    if (!g_hwnd || !IsWindow(g_hwnd)) {
        static DWORD next;
        DWORD now = GetTickCount();
        if (now - next >= 0x80000000u) return;
        next = now + 1000;
        g_hwnd = nullptr;
        EnumWindows(find_window, 0);
        if (!g_hwnd) return;
        logf("game window %p, thread %lu", g_hwnd, GetWindowThreadProcessId(g_hwnd, nullptr));
    }
    if (GetWindowThreadProcessId(g_hwnd, nullptr) != GetCurrentThreadId()) return;
    fc::panelUpdate(g_hwnd, flying());
}

typedef BOOL(WINAPI* PeekMessageFn)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageFn g_peekOrig;
static BOOL WINAPI peek_hook(LPMSG m, HWND h, UINT lo, UINT hi, UINT remove) {
    if (g_ready) {
        static __declspec(thread) bool inside;   // the panel's own window work may pump messages
        if (!inside) { inside = true; window_thread_frame(); inside = false; }
    }
    BOOL r = g_peekOrig(m, h, lo, hi, remove);
    if (!r || !m || !g_ready || !(remove & PM_REMOVE)) return r;
    switch (m->message) {
    // not WM_KEYDOWN and WM_SYSKEYDOWN: Steam's overlay reads its keys from them later on, and the game ignores them
    case WM_CHAR: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK: case WM_MOUSEWHEEL: case WM_MOUSEMOVE:
        if (flying()) m->message = WM_NULL;
        break;
    }
    return r;
}

static void hook_input() {
    fc::forEachImport((HMODULE)g_base, [](const char* dll, const char* fn, void** slot) {
        if ((ULONG_PTR)fn < 0x10000 || _stricmp(dll, "user32.dll") != 0) return;
        if (!strcmp(fn, "GetRawInputData")) { g_rawOrig = (GetRawInputDataFn)*slot; fc::replacePointer(slot, (void*)&raw_hook); }
        if (!strcmp(fn, "PeekMessageW")) { g_peekOrig = (PeekMessageFn)*slot; fc::replacePointer(slot, (void*)&peek_hook); }
    });
    logf("input: GetRawInputData %s, PeekMessageW %s", g_rawOrig ? "hooked" : "NOT FOUND", g_peekOrig ? "hooked" : "NOT FOUND");
}

// ---- settings panel (Tab) ----
enum { R_SPEED, R_LOOK, R_FOV, R_ROLL, R_FREE, R_PAUSE, R_PICTURE, ROWS = R_PICTURE + PICS };   // from R_PICTURE on: enum Pic
static const wchar_t* const kRowName[ROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", L"Roll", L"Free rotation", fc::PAUSE_ROW,
    L"Depth of field", L"Focal distance", fc::BLUR_ROW, L"Focus range", L"Exposure", L"Contrast", L"Saturation", L"Bloom", L"Vignette",
    L"Chromatic aberration", L"Grain"};
static const wchar_t* const kRowCat[ROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera", L"Camera",
    L"Depth of field", L"Depth of field", L"Depth of field", L"Depth of field", L"Picture", L"Picture", L"Picture",
    L"Effects", L"Effects", L"Effects", L"Effects"};
static void pic_change(int i, int dir, float k) {
    float v = pic(i);
    switch (i) {
    case P_DOF: v = !v; break;
    case P_FOCUS: v = fmaxf(0.01f, v * powf(1.1f, dir * k)); break;
    case P_BLUR: v = fmaxf(0.01f, fminf(BLUR_MOST, v * powf(fc::BLUR_STEP, dir * k))); break;
    case P_RANGE: v = fmaxf(0.01f, fminf(1e6f, v * powf(1.1f, dir * k))); break;   // only keeps the numbers finite
    case P_EXPOSURE: v += 0.1f * dir * k; break;
    case P_CONTRAST: case P_SATURATION: v = fmaxf(0, fminf(2, v + 0.05f * dir * k)); break;   // the renderer's limits
    default: v = fmaxf(0, v + 0.05f * dir * k);
    }
    g_pic[i].own = v;
    g_pic[i].set = true;
    if ((i == P_FOCUS || i == P_BLUR || i == P_RANGE) && !pic(P_DOF)) { g_pic[P_DOF].own = 1; g_pic[P_DOF].set = true; }
}
static void row_text(int r, wchar_t* v, int n) {
    if (r >= R_PICTURE) {
        int i = r - R_PICTURE;
        if (i == P_DOF) swprintf(v, n, L"%ls", pic(i) ? L"On" : L"Off");
        else if (i == P_RANGE) swprintf(v, n, pic(i) < 10 ? L"\u00B1%.2f%%" : L"\u00B1%.0f%%", pic(i));
        else swprintf(v, n, i == P_FOCUS ? L"%.1f m" : i == P_BLUR ? fc::blurFmt(pic(i)) : i == P_EXPOSURE ? L"%+.2f" : L"%.2f", pic(i));
        return;
    }
    switch (r) {
    case R_SPEED: swprintf(v, n, L"%.2f m/s", C.speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00B0", C.fov); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00B0", fc::shownRoll(C.roll)); break;
    case R_FREE: swprintf(v, n, L"%ls", fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void row_change(int r, int dir, float k) {   // k: steps (1, 5 or 0.2)
    if (r >= R_PICTURE) { pic_change(r - R_PICTURE, dir, k); return; }
    switch (r) {
    case R_SPEED: C.speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: C.fov = fmaxf(1, fminf(179, C.fov + dir * k)); break;
    case R_ROLL: if (C.fr) { C.F.look(0, 0, dir * k); level_from_frame(); } else C.roll = fc::capRoll(C.roll + dir * k); break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; break;
    }
}
static void row_reset(int r) {
    if (r >= R_PICTURE) { g_pic[r - R_PICTURE].set = false; return; }
    switch (r) {
    case R_SPEED: C.speed = S.speed; break;
    case R_FOV: C.fov = C.fovGame; break;
    case R_ROLL: C.roll = 0; C.fr = false; break;   // free: the frame is built again with no roll
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); break;
    }
}
static bool row_edited(int r) {
    if (r >= R_PICTURE) return g_pic[r - R_PICTURE].set && fc::differs(g_pic[r - R_PICTURE].own, g_pic[r - R_PICTURE].game);
    switch (r) {
    case R_SPEED: return fc::differs(C.speed, S.speed);
    case R_FOV: return fc::differs(C.fov, C.fovGame);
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
    d.game = L"Cyberpunk 2077";
    d.rows = ROWS;
    d.rowName = kRowName;
    d.rowCat = kRowCat;
    d.text = row_text;
    d.change = row_change;
    d.reset = row_reset;
    d.edited = row_edited;
    d.view = view_info;
    d.lookRow = R_LOOK;
    d.pauseRow = R_PAUSE;
    d.paused = [] { return C.wantPause || g_held; };
    d.togglePause = toggle_pause;
    d.off = [](int r) { return r == R_PAUSE && g_held; };
}

// ---- finding the addresses ----

// Fills in g_sym from the game's address file. Entries: "secondary hash": "<sha>",["symbol": "...",]"offset": "0001:00288390".
static bool scan_addresses(const char* p, size_t size, DWORD stamp) {
    const char* end = p + size;
    char want[64];
    sprintf_s(want, "\"Linker map timestamp\": \"%08x", stamp);
    if (size < 200 || memcmp(p + 1, want, strlen(want)) != 0) { logf("address file: made for another exe"); return false; }
    IMAGE_NT_HEADERS* nt = exe_headers();
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    u32 found[SYMS] = {};
    static const char key[] = "secondary hash\": \"", off[] = "\"offset\": \"";
    const size_t kl = sizeof key - 1, ol = sizeof off - 1;
    for (const char* q = p; (q = (const char*)memchr(q, 's', end - q)) && end - q > 400; q++) {
        if (memcmp(q, key, kl) != 0) continue;
        q += kl;
        for (int i = 0; i < SYMS; i++) {
            if (memcmp(q, g_sym[i].sha, 64) != 0) continue;
            const char* o = q + 64;
            while (end - o > 32 && *o != '}' && memcmp(o, off, ol) != 0) o++;
            unsigned s = 0, a = 0;
            char num[16] = {};
            if (*o != '}') memcpy(num, o + ol, 13);
            if (sscanf_s(num, "%4x:%8x", &s, &a) != 2 || s < 1 || s > nt->FileHeader.NumberOfSections) return false;
            u32 rva = sec[s - 1].VirtualAddress + a;
            if (found[i] && found[i] != rva) { logf("address file: %s listed twice", g_sym[i].name); return false; }
            found[i] = rva;
        }
        q += 64;
    }
    for (int i = 0; i < SYMS; i++) if (!found[i] && (i < FOCUS_VALUES || i > MAKE_BUFFER)) { logf("address file: %s not listed", g_sym[i].name); return false; }
    for (int i = 0; i < SYMS; i++) g_sym[i].rva = found[i];
    return true;
}
static bool read_addresses(DWORD stamp) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW((HMODULE)g_base, path, MAX_PATH);
    wchar_t* s = wcsrchr(path, L'\\');
    if (!s) return false;
    wcscpy_s(s + 1, MAX_PATH - (s + 1 - path), L"cyberpunk2077_addresses.json");
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) { logf("address file: can't open it (%lu)", GetLastError()); return false; }
    LARGE_INTEGER size = {};
    GetFileSizeEx(f, &size);
    HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
    const char* p = m ? (const char*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr;
    DWORD t = GetTickCount();
    bool ok = p && scan_addresses(p, (size_t)size.QuadPart, stamp);
    logf("address file: %s in %lu ms", ok ? "all addresses found" : "not usable", GetTickCount() - t);
    if (p) UnmapViewOfFile(p);
    if (m) CloseHandle(m);
    CloseHandle(f);
    return ok;
}
static bool find_addresses() {
    IMAGE_NT_HEADERS* nt = exe_headers();
    DWORD stamp = nt->FileHeader.TimeDateStamp;
    logf("exe time stamp %08lx%s", stamp, stamp == KNOWN_STAMP ? " (2.51: built-in addresses)" : ": not the version this was made with");
    if (stamp != KNOWN_STAMP && !read_addresses(stamp)) return false;
    for (Symbol& s : g_sym) if (s.rva + 0x400 > nt->OptionalHeader.SizeOfImage) { logf("%s: outside the exe", s.name); return false; }
    struct { Sym table; int slot; Sym fn; } const checks[] = {
        {CAMERA_VT, SLOT_HANDOFF, HANDOFF}, {TICK_TABLE, 0, TICK}, {SLOW_VT, SLOW_SLOT_SET, SLOW_SET},
        {SLOW_VT, SLOW_SLOT_UNSET, SLOW_UNSET}, {STREAM_VT, SLOT_STREAM, STREAM_UPDATE},
        {CAMERA_VT, SLOT_CAM_POS, CAM_POS}, {CAMERA_VT, SLOT_CAM_TRANSFORM, CAM_TRANSFORM}, {PLAYER_VT, SLOT_PLAYER, PLAYER_GET},
        {CAMERA_VT, SLOT_CAM_ACTIVE, CAM_ACTIVE}, {CAMERA_VT, SLOT_CAM_BLEND, CAM_BLEND}, {CAMERA_VT, SLOT_CAM_FRUSTUM, CAM_FRUSTUM},
        {DETAIL_VT, SLOT_DETAIL_ATTACH, DETAIL_ATTACH}, {FADE_VT, SLOT_FADE, FADE_STEP},
        {PICTURE_VT, SLOT_PICTURE, PICTURE}};
    bool ok = true;
    for (auto& c : checks) {
        void* is = *(void**)((u8*)sym(c.table) + c.slot);
        if (is == sym(c.fn)) continue;
        logf("%s +0x%x holds %s, not the %s", g_sym[c.table].name, c.slot, fc::Where(is).text, g_sym[c.fn].name);
        ok = false;
    }
    for (const Layer& l : g_layer) {   // every one of them answers 0: xor al, al or xor eax, eax, then ret
        const u8* f = *(u8**)((u8*)sym(l.vt) + LAYER_PLACE);
        if (f > g_base && f < g_base + nt->OptionalHeader.SizeOfImage && (f[0] == 0x33 || f[0] == 0x32) && f[1] == 0xC0 && f[2] == 0xC3) continue;
        logf("%s +0x%x holds %s, not a function that returns 0", g_sym[l.vt].name, LAYER_PLACE, fc::Where((void*)f).text);
        ok = false;
    }
    return ok;
}

static DWORD WINAPI worker(void*) {
    fc::loadSettings("Cyberpunk2077", "Cyberpunk 2077", kSettings, kSettingCount);
    fc::pad::start();
    panel_setup();
    if (!find_addresses()) { logf("not hooking: this version of the game is laid out differently"); return 0; }
    find_share();
    void** hand = (void**)((u8*)sym(CAMERA_VT) + SLOT_HANDOFF);
    void** tick = (void**)sym(TICK_TABLE);
    void** stream = (void**)((u8*)sym(STREAM_VT) + SLOT_STREAM);
    void** camPos = (void**)((u8*)sym(CAMERA_VT) + SLOT_CAM_POS);
    void** camTransform = (void**)((u8*)sym(CAMERA_VT) + SLOT_CAM_TRANSFORM);
    void** player = (void**)((u8*)sym(PLAYER_VT) + SLOT_PLAYER);
    void** camActive = (void**)((u8*)sym(CAMERA_VT) + SLOT_CAM_ACTIVE);
    void** camBlend = (void**)((u8*)sym(CAMERA_VT) + SLOT_CAM_BLEND);
    void** camFrustum = (void**)((u8*)sym(CAMERA_VT) + SLOT_CAM_FRUSTUM);
    void** detail = (void**)((u8*)sym(DETAIL_VT) + SLOT_DETAIL_ATTACH);
    void** fade = (void**)((u8*)sym(FADE_VT) + SLOT_FADE);
    void** picture = (void**)((u8*)sym(PICTURE_VT) + SLOT_PICTURE);
    g_pictureOrig = (PictureFn)*picture;
    g_camActiveOrig = (CamActiveFn)*camActive;
    g_camBlendOrig = (CamTransformFn)*camBlend;
    g_camFrustumOrig = (CamFrustumFn)*camFrustum;
    g_detailAttachOrig = (DetailAttachFn)*detail;
    g_fadeOrig = (FadeFn)*fade;
    g_camPosOrig = (CamPosFn)*camPos;
    g_camTransformOrig = (CamTransformFn)*camTransform;
    g_playerOrig = (PlayerFn)*player;
    g_handoffOrig = (HandoffFn)*hand;
    g_tickOrig = (TickFn)*tick;
    g_streamOrig = (StreamFn)*stream;
    bool ok = fc::replacePointer(hand, (void*)&handoff_hook) && fc::replacePointer(tick, (void*)&tick_hook) &&
              fc::replacePointer(stream, (void*)&stream_hook) && fc::replacePointer(camPos, (void*)&cam_pos_hook) &&
              fc::replacePointer(camTransform, (void*)&cam_transform_hook) && fc::replacePointer(player, (void*)&player_hook) &&
              fc::replacePointer(camActive, (void*)&cam_active_hook) && fc::replacePointer(camBlend, (void*)&cam_blend_hook) &&
              fc::replacePointer(camFrustum, (void*)&cam_frustum_hook) && fc::replacePointer(detail, (void*)&detail_attach_hook) &&
              fc::replacePointer(fade, (void*)&fade_hook) && fc::replacePointer(picture, (void*)&picture_hook) &&
              hook_layers(std::make_integer_sequence<int, LAYERS>());
    logf("camera hooks: %s", ok ? "ok" : "failed");
    if (ok) logf("world detail hook: %s", find_buffers() && hook_near_calls() ? "ok" : "not possible, detail stays with the player");
    if (ok) logf("wide field of view hook: %s", hook_view_calls() ? "ok" : "not possible, wide views leave out objects");
    void** listener = ok ? find_listener_slot() : nullptr;
    if (listener) {
        g_listenerOrig = (ListenerFn)*listener;
        if (!fc::replacePointer(listener, (void*)&listener_hook)) g_listenerOrig = nullptr;
    }
    logf("sound hook: %s", g_listenerOrig ? "ok" : "not possible, sound stays with the player");
    if (ok) InterlockedExchange(&g_ready, 1);
    return 0;
}

// ---- stand-in xinput9_1_0.dll: pass every call on to the original ----
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);
    fc::setDir(inst);
    fc::openLog("Cyberpunk2077");
    logf("---- viewpoint-freecam " FC_VERSION_TEXT ", Cyberpunk2077 xinput9_1_0.dll build %d loaded (common code v%d)", BUILD, FC_COMMON_VERSION);
    HMODULE h = fc::loadOriginal("xinput9_1_0");
    if (!h) return FALSE;
    fc::fillStubs(h, g_real, STUB_NAMES, STUB_COUNT);
    fc::pad::hookImports();
    g_base = (u8*)GetModuleHandleW(nullptr);
    hook_input();
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
