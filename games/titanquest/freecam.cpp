// Titan Quest Anniversary Edition: F5 free camera, as a pass-through dinput8.dll (32-bit).
//
// How it works:
//   * Engine.dll imports only DirectInput8Create from dinput8.dll, so this DLL sits in the game folder and forwards
//     that call to the system dinput8.dll (or to dinput8.orig.dll: another mod's, renamed by the player). The returned IDirectInput8A and its keyboard device get a copied vtable,
//     so key presses can be held back from the game while the free camera is on (releases always pass).
//   * A background thread finds the game camera (Game.dll exports gGameEngine and GameEngine::GetCamera) and gives
//     the camera object a copied vtable whose slot 0 (GameCamera::Update) is ours. Everything that touches the
//     camera runs there, on the game thread, once per frame.
//   * F5 calls the game's own GameCamera::FreeFlyMode() toggle. That freezes the camera's target point (it no longer
//     follows the player) and skips the game's zoom / pitch / yaw input. We put the target where the camera eye
//     was and shrink the orbit distance to almost 0, so the target is the eye; then mouse = yaw / pitch and
//     WASD / Space / Ctrl move the target (wheel = speed) with WorldVec3::Translate (which crosses region portals).
//   * F5 again calls FreeFlyMode() again: the game resets distance / pitch to its defaults and follows the player.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <intrin.h>
#include <ctype.h>
#include <stdlib.h>
#include <float.h>

// ---------------------------------------------------------------- shared code (common/viewpoint-freecam: log, ini, keys, panel)
#include "freecam_common.h"
using fc::logf;

// ---------------------------------------------------------------- settings (freecam.ini next to the DLL)
static struct {
    float speed = 32.0f;         // starting speed, units (about metres) per second
    float fast = 5.0f;           // Shift multiplier
    int blockKeys = 1;           // hold back key presses from the game while the free camera is on
    float eyeDistance = 0.05f;   // orbit distance while flying (game needs eye != target)
    int backgroundLoad = 1;      // while flying, areas coming into view load in the background instead of freezing
    int hideMarkers = 1;         // while flying, don't draw editor markers (spawn points, triggers, sound objects...)
    int minFreeMB = 300;         // memory guard: below this largest free address block, back off (0 = off)
    int maxCommittedMB = 2600;   // memory guard: above this much committed memory, areas out of view unload fast (0 = off)
    int stopCommittedMB = 2900;  // memory guard: above this much committed memory, no new area loads (0 = off)
    int lowMemUnloadFrames = 300;// memory guard: areas out of view unload after this many frames (game: ~1000)
    int unloadFrames = 600;      // while flying: areas out of view unload after this many frames (0 = game's ~1000)
    int drawPortals = 1;         // while flying: draw the view through doors / cave entrances (portals); 0 = off
    float caveLight = 0.1f;      // while flying in a cave: minimum ambient light (0..1 per colour; 0 = game's)
    int maxQueuedLoads = 8;      // while flying: at most this many areas waiting in the game's background loader (0 = no limit)
    int loadCostMB = 100;        // memory guard: memory one area load is assumed to add; loads in flight are limited to the
                                 // room left below StopCommittedMB / the free-block trigger divided by this (0 = no limit)
    int evictFrames = 120;       // memory guard: textures / meshes unused this many frames are freed at once (0 = game's pace)
    float nearPlane = 0;         // while flying: near plane (0 = game's, 1); the settings panel changes it
    float farPlane = 12000;      // while flying: far plane (0 = keep free-fly's 750); the settings panel changes it
    float shadowDistance = 200;  // while flying: the sun's shadow map covers the view only this far (0 = whole view)
    float fov = 0;               // while flying: field of view in degrees (0 = game's)
    int outsideDoorViews = 0;    // camera outside: 1 = also draw the overworld seen back out through cave doors
    int freezeSeeThrough = 1;    // while flying, don't update the camera's see-through (cave fade) frustum
    int seeThrough = 0;          // while flying, the game's see-through effect (0 = switched off)
    int hideStray = 1;           // while flying outside: hide areas drawn at a cave's storage spot, keep the camera out
                                 // of caves except through their doors
    float strayDistance = 300;   // HideStrayAreas: caves drawn farther than this from the view's origin count as stray
    int doorFade = 0;            // while flying: let the game blend a door's view over the screen near it (the oval)
    int hideCaves = 0;           // while the camera is outside, caves aren't drawn or loaded
    int shadowsWhileFlying = 1;  // 0 = shadows off while flying
    int enterCaves = 1;          // camera moves through portals into caves (0 = stays in the overworld)
    char hideRegions[256] = "";  // while flying, areas whose file path starts with one of these
                                                      // folders aren't drawn (';'-separated, case ignored; empty = none)
} S;
// Settings: %APPDATA%\viewpoint-freecam\TitanQuest.ini (this game's), plus the shared settings.ini (keys Open / Exit /
// Panel / Pause, PanelOnStart, PauseOnOpen, WheelSpeedStep, InvertY: fc::K). Defaults are the values above; see common/viewpoint-freecam/fc_settings.h.
#define SET(sec, key, type, field, help) {sec, key, type, &S.field, 0, help}
static fc::Setting kSettings[] = {
    SET("Camera", "Speed", fc::ST_FLOAT, speed, "Flying speed at the start, in game units (about metres) per second. The mouse wheel changes it."),
    SET("Camera", "FastMultiplier", fc::ST_FLOAT, fast, "Hold Shift to fly this many times faster."),
    SET("Camera", "FieldOfView", fc::ST_FLOAT, fov, "Field of view in degrees while flying. 0 = the game's own. Z / X zoom in / out."),
    SET("Camera", "BlockGameKeys", fc::ST_INT, blockKeys, "1 = while flying, key presses don't reach the game (no walking, no hotkeys). Mouse clicks still do."),
    SET("Camera", "EyeDistance", fc::ST_FLOAT, eyeDistance, "Orbit distance kept while flying (the game needs the eye and its target point apart)."),
    SET("View", "NearPlane", fc::ST_FLOAT, nearPlane, "Things closer than this are cut off. 0 = the game's own (1)."),
    SET("View", "FarPlane", fc::ST_FLOAT, farPlane, "How far the view reaches. Areas flash invisible past about 12000. Under the memory guard it moves in\nwhile areas in view wait to load, and grows back afterwards. 0 = free-fly's 750."),
    SET("View", "ShadowDistance", fc::ST_FLOAT, shadowDistance, "The sun's shadow map covers the view only this far (the game fits it to the whole view, so with a\nlong far plane shadows go faint). 0 = whole view, like the game."),
    SET("View", "ShadowsWhileFlying", fc::ST_INT, shadowsWhileFlying, "1 = shadows drawn while flying, 0 = off."),
    SET("View", "CaveLight", fc::ST_FLOAT, caveLight, "In a cave: minimum ambient light, 0..1 per colour (caves are lit mostly by the hero's own light, so\nfar from the hero they are black). 0 = the game's own."),
    SET("Loading", "BackgroundLoad", fc::ST_INT, backgroundLoad, "1 = areas coming into view load in the background (they pop in a moment later) instead of freezing\nthe game until they are loaded. 0 = the game's own behaviour."),
    SET("Loading", "MaxQueuedLoads", fc::ST_INT, maxQueuedLoads, "Areas load nearest first; at most this many wait in the game's background loader. 0 = no limit."),
    SET("Loading", "UnloadFrames", fc::ST_INT, unloadFrames, "Areas out of view unload after this many frames (the game's own rule is about 1000). 0 = game's rule."),
    SET("Loading", "HideMarkers", fc::ST_INT, hideMarkers, "1 = editor markers (spawn points, triggers, sound objects, patrol / quest points) aren't drawn."),
    {"Loading", "HideRegions", fc::ST_STR, S.hideRegions, sizeof S.hideRegions, "Areas whose file path starts with one of these folders aren't drawn (';'-separated, e.g.\nXPack2;XPack3). Empty = draw everything."},
    SET("Memory", "MaxCommittedMB", fc::ST_INT, maxCommittedMB, "Memory guard (the 32-bit game crashes when it runs out): above this much committed memory (MB),\nareas out of view unload quickly (LowMemUnloadFrames). 0 = off."),
    SET("Memory", "StopCommittedMB", fc::ST_INT, stopCommittedMB, "Above this much committed memory (MB), new areas stop loading. 0 = off."),
    SET("Memory", "MinFreeMB", fc::ST_INT, minFreeMB, "When the largest free block of address space falls below this (MB), areas out of view unload\nquickly; below half of it, new areas stop loading. 0 = off."),
    SET("Memory", "LowMemUnloadFrames", fc::ST_INT, lowMemUnloadFrames, "Under the memory guard, areas not drawn for this many frames unload."),
    SET("Memory", "EvictFrames", fc::ST_INT, evictFrames, "Under the memory guard, textures / meshes unused this many frames are freed once a second (the game\nfrees them only after 800 frames, a bit at a time). 0 = game's pace."),
    SET("Memory", "LoadCostMB", fc::ST_INT, loadCostMB, "Memory one area load is assumed to add (MB): areas loading at once are limited to the room left\nbelow the guard divided by this. 0 = no limit (only MaxQueuedLoads)."),
    SET("Caves and doors", "DrawPortals", fc::ST_INT, drawPortals, "1 = draw the view through doors and cave entrances; 0 = off (doors show black / smeared)."),
    SET("Caves and doors", "EnterCaves", fc::ST_INT, enterCaves, "1 = the camera moves through cave entrances into caves; 0 = it stays in the overworld."),
    SET("Caves and doors", "HideCaves", fc::ST_INT, hideCaves, "1 = while the camera is outside, caves aren't drawn or loaded."),
    SET("Caves and doors", "HideStrayAreas", fc::ST_INT, hideStray, "1 = hide areas drawn at the wrong place: caves at their far-away storage spot (a second copy of a room\nfloating in the dark), and from inside a cave the areas its doors only lead to. Also only lets the camera into\na cave through its door."),
    SET("Caves and doors", "StrayDistance", fc::ST_FLOAT, strayDistance, "Caves drawn farther than this from the view's centre count as stray."),
    SET("Caves and doors", "DoorFade", fc::ST_INT, doorFade, "1 = draw doors the way the game does. While flying that shows as an oval, or as the wrong room in a\ndoorway, when several doors are in view."),
    SET("Caves and doors", "OutsideDoorViews", fc::ST_INT, outsideDoorViews, "1 = with the camera outside, also draw the overworld seen back out through a cave's exit door\n(shows whole copies of areas)."),
    SET("Caves and doors", "SeeThrough", fc::ST_INT, seeThrough, "1 = keep the game's see-through effect (walls fade between camera and hero) while flying."),
    SET("Caves and doors", "FreezeSeeThrough", fc::ST_INT, freezeSeeThrough, "1 = keep the see-through area around the hero instead of the camera."),
};
#undef SET
static void loadSettings() {
    fc::loadSettings("TitanQuest", "Titan Quest Anniversary Edition", kSettings, sizeof kSettings / sizeof *kSettings);
}

static volatile LONG g_flying;   // free camera on (read by the DirectInput filter)

// ---------------------------------------------------------------- game functions (all thiscall; called as fastcall
// with a dummy EDX, which matches thiscall for callee-cleaned stack arguments)
struct Vec3 { float x, y, z; };
struct WorldVec3 { void* region; Vec3 pos; };

typedef void*(__fastcall* GetCameraFn)(void* engine, void*);
typedef void(__fastcall* VoidFn)(void* self, void*);
typedef bool(__fastcall* BoolFn)(void* self, void*);
typedef float(__fastcall* GetFloatFn)(void* self, void*);
typedef void(__fastcall* SetFloatFn)(void* self, void*, float);
typedef void(__fastcall* TranslateFn)(WorldVec3* self, void*, const Vec3* delta, bool noTrace);

static void** g_ppEngine;              // &gGameEngine
static GetCameraFn GetCamera;
static VoidFn FreeFlyMode;
static BoolFn GetFreeFly;
static GetFloatFn GetDist, GetYaw, GetPitch;
static SetFloatFn SetDist, SetYaw, SetPitch;
static TranslateFn Translate;
static GetFloatFn GetFar, GetNear, GetFov;
static SetFloatFn SetFar, SetNear, SetFov;
static BoolFn LevelIsUnderground;      // Level::IsUnderground (Region::IsUnderground would force-load the level)
// see-through effect: GraphicsEngine +0xD7, read into every material's shader key (Engine.dll 0x17F4E0)
typedef void*(__fastcall* GetPtrFn)(void* self, void*);
typedef void(__fastcall* SetBoolFn)(void* self, void*, bool);
static void** g_ppCoreEngine;          // &GAME::gEngine (Engine.dll)
static GetPtrFn GetGraphicsEngine;
static BoolFn IsTransparencyEnabled;
static SetBoolFn EnableTransparency;
// Pause (F6): the game's own Space pause (single player), TQ.exe 0x458E20: PauseGameTime / UnpauseGameTime (Engine.dll
// 0x2418D0 / 0x2419C0, cdecl; set / clear the game-time flag Engine.dll+0x3700E0, which stops GetGameTime and the
// forced-entity updates) plus SoundManager::Pause / UnPause on gEngine+0x38. The camera update (TQ.exe 0x44B590 ->
// GameCamera::Update, every frame) has no pause check, so flying works while paused.
typedef void(__cdecl* CdeclFn)();
typedef bool(__cdecl* CdeclBoolFn)();
static CdeclFn PauseGameTime, UnpauseGameTime;
static CdeclBoolFn IsGameTimePaused;
static VoidFn SoundPause, SoundUnPause;
static BoolFn IsNetworkEnabled;        // Engine::IsNetworkEnabled: the game's Space pause is single player only

static const int TARGET_OFS = 0x10C;   // GameCamera: WorldVec3 target (SetTarget / UpdateTarget / GetTarget)

// Editor-marker classes (each registers with EditorFilter in its InitialUpdate and hides itself outside the editor)
static const char* kMarkerClasses[] = {"BoundingVolume", "BandariTeleportPoint", "NpcWanderPoint", "PatrolPoint",
                                       "Proxy", "QuestLocation", "SkillLocation", "SoundObject", "SoundObjectX4"};
static const int kMarkers = sizeof kMarkerClasses / sizeof *kMarkerClasses;
static void* g_markerCI[kMarkers];     // RTTI_ClassInfo* from Game.dll exports

static bool resolve() {
    HMODULE game = GetModuleHandleA("Game.dll"), eng = GetModuleHandleA("Engine.dll");
    if (!game || !eng) return false;
#define G(var, mod, name) *(FARPROC*)&var = GetProcAddress(mod, name); if (!var) { logf("missing export %s", name); return false; }
    G(g_ppEngine, game, "?gGameEngine@GAME@@3PAVGameEngine@1@A");
    G(GetCamera, game, "?GetCamera@GameEngine@GAME@@QAEPAVGameCamera@2@XZ");
    G(FreeFlyMode, game, "?FreeFlyMode@GameCamera@GAME@@QAEXXZ");
    G(GetFreeFly, game, "?GetFreeFly@GameCamera@GAME@@QAE_NXZ");
    G(GetDist, eng, "?GetCameraDistance@WorldCamera@GAME@@QBEMXZ");
    G(GetYaw, eng, "?GetCameraYaw@WorldCamera@GAME@@QBEMXZ");
    G(GetPitch, eng, "?GetCameraPitch@WorldCamera@GAME@@QBEMXZ");
    G(SetDist, eng, "?SetCameraDistance@WorldCamera@GAME@@QAEXM@Z");
    G(SetYaw, eng, "?SetCameraYaw@WorldCamera@GAME@@QAEXM@Z");
    G(SetPitch, eng, "?SetCameraPitch@WorldCamera@GAME@@QAEXM@Z");
    G(Translate, eng, "?Translate@WorldVec3@GAME@@QAEXABVVec3@2@_N@Z");
    G(LevelIsUnderground, eng, "?IsUnderground@Level@GAME@@QBE_NXZ");
    G(GetFar, eng, "?GetCameraFarPlane@WorldCamera@GAME@@QBEMXZ");
    G(SetFar, eng, "?SetCameraFarPlane@WorldCamera@GAME@@QAEXM@Z");
    G(GetNear, eng, "?GetCameraNearPlane@WorldCamera@GAME@@QBEMXZ");
    G(SetNear, eng, "?SetCameraNearPlane@WorldCamera@GAME@@QAEXM@Z");
    // field of view: WorldCamera +0x18, radians (GameEngine::SetCameraFOV, Game.dll 0x1912D0, converts from degrees)
    G(GetFov, eng, "?GetCameraFOV@WorldCamera@GAME@@QBEMXZ");
    G(SetFov, eng, "?SetCameraFOV@WorldCamera@GAME@@QAEXM@Z");
    G(g_ppCoreEngine, eng, "?gEngine@GAME@@3PAVEngine@1@A");
    G(GetGraphicsEngine, eng, "?GetGraphicsEngine@Engine@GAME@@QBEPAVGraphicsEngine@2@XZ");
    G(IsTransparencyEnabled, eng, "?IsTransparencyEnabled@GraphicsEngine@GAME@@QBE_NXZ");
    G(EnableTransparency, eng, "?EnableTransparency@GraphicsEngine@GAME@@QAEX_N@Z");
    G(PauseGameTime, eng, "?PauseGameTime@GAME@@YAXXZ");
    G(UnpauseGameTime, eng, "?UnpauseGameTime@GAME@@YAXXZ");
    G(IsGameTimePaused, eng, "?IsGameTimePaused@GAME@@YA_NXZ");
    G(SoundPause, eng, "?Pause@SoundManager@GAME@@QAEXXZ");
    G(SoundUnPause, eng, "?UnPause@SoundManager@GAME@@QAEXXZ");
    G(IsNetworkEnabled, eng, "?IsNetworkEnabled@Engine@GAME@@QAE_NXZ");
#undef G
    for (int i = 0; i < kMarkers; i++) {
        char n[128];
        snprintf(n, sizeof n, "?classInfo@%s@GAME@@1VRTTI_ClassInfo@2@B", kMarkerClasses[i]);
        g_markerCI[i] = (void*)GetProcAddress(game, n);
        if (!g_markerCI[i]) logf("missing export %s (that marker type stays visible)", n);
    }
    return true;
}

// ---------------------------------------------------------------- engine render hooks (inline, Engine.dll)
// Each hooked function starts with whole, position-independent instructions of the given length; they are copied
// into a trampoline that then jumps back. The bytes are checked first, so a different game build is left alone.
static void* hookInline(HMODULE mod, const char* name, const BYTE* expect, int n, void* dst, void** tramp) {
    BYTE* fn = (BYTE*)GetProcAddress(mod, name);
    if (!fn) { logf("hook: missing export %s", name); return nullptr; }
    if (memcmp(fn, expect, n) != 0) {
        logf("hook: %s at %p has unexpected bytes %02X %02X %02X %02X; not hooked", name, fn, fn[0], fn[1], fn[2],
             fn[3]);
        return nullptr;
    }
    BYTE* tr = (BYTE*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return nullptr;
    memcpy(tr, fn, n);
    tr[n] = 0xE9;
    *(LONG*)(tr + n + 1) = (LONG)((fn + n) - (tr + n + 5));
    *tramp = tr;                                    // set before the jump exists
    DWORD old;
    if (!VirtualProtect(fn, n, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    fn[0] = 0xE9;
    *(LONG*)(fn + 1) = (LONG)((BYTE*)dst - (fn + 5));
    for (int i = 5; i < n; i++) fn[i] = 0x90;
    VirtualProtect(fn, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, n);
    logf("hook: %s at %p (RVA 0x%X)", name, fn, (unsigned)(fn - (BYTE*)mod));
    return tr;
}

// Region fields (Engine.dll 2.10.21415, read from Region::LoadLevel / BackgroundLoadLevel / AddToScene)
static const int REGION_LEVEL = 0x50, REGION_SEEN = 0x6C, LEVEL_RENDERDATA = 0x6A3D;

typedef void(__fastcall* RegionAddFn)(void* r, void*, void* renderer, const void* coords, const void* frustum,
                                      const void* worldFrustum);
typedef void(__fastcall* BgLoadFn)(void* r, void*, bool renderData, bool b);
typedef bool(__fastcall* LoadLevelFn)(void* r, void*, bool renderData);
typedef void(__fastcall* EntAddFn)(void* e, void*, void* renderer, const void* frustum);

typedef void*(__fastcall* GetLevelFn)(void* r, void*, bool renderData);
static GetLevelFn g_trGetLevel;
static RegionAddFn g_trRegionAdd;
static BgLoadFn BackgroundLoadLevel;
static LoadLevelFn g_trLoadLevel;
static EntAddFn g_trActorAdd, g_trEntityAdd;
static HMODULE g_eng;
static volatile LONG g_deferred, g_hidden, g_forced;   // counters for the log (per flight)
static volatile LONG g_memLow;          // memory guard tripped: out-of-view areas unload fast
static volatile LONG g_farCut;          // largest free block below half the guard (no longer moves the far plane)
static volatile LONG g_memCritical;     // below half the guard: no new area loads, far plane down to 750
static volatile LONG g_fastUnloads;

static bool regionReady(void* r) {
    BYTE* lvl = *(BYTE**)((char*)r + REGION_LEVEL);
    return lvl && lvl[LEVEL_RENDERDATA];
}

// Background loader (read 2026-12-23): Region::BackgroundLoadLevel (0x20BE60) returns at once when +0x74 (level) or
// +0x75 (render data) is already set; otherwise it sets one and hands {region, renderData} to the loader object
// (global at Engine.dll 0x41A634, made by 0x51FC0). 0x51660 appends the pair to the loader's vector at +0x38 / +0x3C
// (8 bytes each, skipped if the region is already in it) and sets region +0x78. The worker (0x516F0) takes the first
// pair, loads it (0x20A6B0) and clears region +0x78. A region with +0x74 / +0x75 set but +0x78 clear has a request the
// loader no longer holds: BackgroundLoadLevel will never queue it again (seen 2026-12-23 15:56: the Helos shrine's
// DLC edge area stayed "deferred (loading)" for a whole flight).
static const DWORD LOADER_RVA = 0x41A634;
static int loaderQueue(void** head) {
    *head = nullptr;
    __try {
        BYTE* ld = *(BYTE**)((BYTE*)g_eng + LOADER_RVA);
        if (!ld) return -1;
        void** b = *(void***)(ld + 0x38), **e = *(void***)(ld + 0x3C);
        if (!b || e < b) return -1;
        if (e > b) *head = b[0];
        return (int)((e - b) / 2);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
struct Waiting { void* r; DWORD since; bool logged; };
static Waiting g_waiting[64];
// Called for a region whose draw is deferred: logs a region waiting over 10 s once, with its flags and the loader's
// queue. (Build 33 also re-asked requests lost for 3 s; that never fired and was removed in build 49.)
static const char* regionName(void* r);
static void checkWaiting(void* r) {
    DWORD now = GetTickCount();
    int free = -1, i = 0;
    for (; i < 64; i++) {
        if (g_waiting[i].r == r) break;
        if (free < 0 && (!g_waiting[i].r || now - g_waiting[i].since > 60000)) free = i;
    }
    if (i == 64) {
        if (free >= 0) g_waiting[free] = { r, now, false };
        return;
    }
    Waiting& w = g_waiting[i];
    BYTE* rb = (BYTE*)r;
    if (now - w.since > 10000 && !w.logged) {
        w.logged = true;
        void* head; int q = loaderQueue(&head);
        logf("area waiting %u s to load: %s (queued flags %d/%d, in loader %d); loader queue %d, first %s",
             (unsigned)((now - w.since) / 1000), regionName(r), rb[0x74], rb[0x75], rb[0x78], q,
             head ? regionName(head) : "-");
    }
}
// MaxQueuedLoads (2026-12-23 16:04, build 33): with FarPlane=2000 the loader queue reached 65 areas and areas in
// view waited 20..40 s. When the guard stopped new requests at 2,921 MB committed, the ~24 already queued still
// loaded: committed went to 3,371 MB and the game died. Keeping the queue short bounds what can load after a stop.
static bool loaderFull() {
    if (S.maxQueuedLoads <= 0) return false;
    void* head; int q = loaderQueue(&head);
    return q >= S.maxQueuedLoads;
}
// Nearest first (2026-12-23): instead of requesting each deferred area as it is drawn (the loader works first in,
// first out, so near and far areas loaded in a mix), deferred areas are collected during the frame with their
// distance from the camera, and the next frame requests the nearest ones while the loader queue has room.
// Distance: Region +0x54 is its box (centre, half size; layout read from WorldABBox::GetMax, Engine.dll 0x27BC40), in
// the area's own space; the draw's coords place it in the view root's space. Only the main view (rooted in the
// camera's region) gets a real distance; areas from other views (doors) and caves behind doors come after.
static void* volatile g_camRegion;      // the free camera's region (flyFrame)
// Auto near plane (2026-12-23): at far plane 12,000 the depth buffer can't separate distant surfaces (flicker). The
// near plane is pushed out to NearFactor x the distance from the camera to the nearest area box drawn in the main
// view (areas' boxes hold their terrain and objects; taken from the box layout, not checked), never below the game's.
static volatile float g_minBox = 1e30f;          // this frame's nearest drawn area box (main view)
struct Cand { void* r; float d; bool rd; };
static Cand g_cand[1024];
static int g_candN;
static volatile LONG g_candLock;
static float g_viewYaw, g_viewPitch;    // the view's angles as the game has them, radians (set each flying frame)
static Vec3 g_camPos;                   // camera target position in its region's space (set each flying frame)
static void addCandidate(void* r, float d, bool rd) {
    while (InterlockedExchange(&g_candLock, 1)) Sleep(0);
    int i = 0;
    for (; i < g_candN; i++) if (g_cand[i].r == r) { if (d < g_cand[i].d) g_cand[i].d = d; g_cand[i].rd |= rd; break; }
    if (i == g_candN && g_candN < 1024) g_cand[g_candN++] = { r, d, rd };
    InterlockedExchange(&g_candLock, 0);
}
static void* viewRoot(const void* renderer);
static float regionDistance(void* r, void* renderer, const void* coords) {
    __try {
        if (viewRoot(renderer) != g_camRegion) return 1e7f;
        const float* f = (const float*)coords;
        const float* bx = (const float*)((char*)r + 0x54);
        float c[3], d2 = 0, p[3] = { g_camPos.x, g_camPos.y, g_camPos.z };
        for (int k = 0; k < 3; k++) c[k] = bx[0] * f[k] + bx[1] * f[3 + k] + bx[2] * f[6 + k] + f[9 + k];
        for (int k = 0; k < 3; k++) {
            float o = fabsf(p[k] - c[k]) - fabsf(bx[3 + k]);
            if (o > 0) d2 += o * o;
        }
        return sqrtf(d2);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 1e8f; }
}
static void* g_world;
static SIZE_T g_largestFree, g_totalFree, g_committed;
static volatile LONG g_requested;

static int g_loadsAllowed = -1, g_inFlight;       // last loads-in-flight limit from LoadCostMB (-1 = none)
static float g_waitNearest = 1e30f;    // nearest area in the main view waiting to load (last frame)
static void issueLoads() {               // once per flying frame: request the nearest collected areas
    while (InterlockedExchange(&g_candLock, 1)) Sleep(0);
    int n = g_candN;
    static Cand c[1024];
    memcpy(c, g_cand, n * sizeof(Cand));
    g_candN = 0;
    InterlockedExchange(&g_candLock, 0);
    float w = 1e30f;
    for (int i = 0; i < n; i++) if (c[i].d < w) w = c[i].d;
    g_waitNearest = w;
    // 2026-12-23 17:00: the guard stopped loads at 2,909 MB committed, but the 8 loads already queued took it to
    // 3,459 MB; the address space used at that peak (3.8 GB) never came back (freed memory stays reserved), and the
    // game later crashed out of free blocks. So loads in flight (queued + the one loading) are limited to the room
    // left divided by LoadCostMB.
    if (S.loadCostMB > 0) {
        int inFlight = 0;
        __try {
            if (g_world) {
                void** b = *(void***)((char*)g_world + 0x50), **e = *(void***)((char*)g_world + 0x54);
                for (void** it = b; b && it < e; it++) if (*it && ((BYTE*)*it)[0x78]) inFlight++;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        long left = 1L << 30;
        if (S.stopCommittedMB > 0) left = (long)S.stopCommittedMB - (long)(g_committed >> 20);
        if (S.minFreeMB > 0) {
            long blk = (long)(g_largestFree >> 20) - S.minFreeMB / 2;
            if (blk < left) left = blk;
        }
        int allowed = left <= 0 ? 0 : (int)(left / S.loadCostMB);
        g_inFlight = inFlight;
        g_loadsAllowed = allowed;
    }
    if (g_memCritical || !n) return;
    qsort(c, n, sizeof(Cand), [](const void* a, const void* b) {
        float x = ((const Cand*)a)->d, y = ((const Cand*)b)->d; return x < y ? -1 : x > y ? 1 : 0; });
    void* head; int q = loaderQueue(&head);
    int room = S.maxQueuedLoads > 0 ? S.maxQueuedLoads - (q < 0 ? 0 : q) : n;
    if (S.loadCostMB > 0 && g_loadsAllowed - g_inFlight < room) room = g_loadsAllowed - g_inFlight;
    for (int i = 0; i < n && room > 0; i++) {
        __try {
            BYTE* rb = (BYTE*)c[i].r;
            if (rb[0x74] || rb[0x75] || rb[0x78]) continue;
            BackgroundLoadLevel(c[i].r, 0, c[i].rd, false);
            InterlockedIncrement(&g_requested);
            room--;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}
static void clearWaiting(void* r) {
    for (auto& w : g_waiting) if (w.r == r) w.r = nullptr;
}

// Region::AddToScene calls the blocking Region::LoadLevel(true) for a region in view that isn't loaded.
// While flying: queue it for the background loader instead and skip drawing it this frame.
static const char* regionName(void* r);
static volatile LONG g_regionsHidden;
// HideRegions: the first folder of the region's file path (e.g. "XPack2" in "XPack2\Levels\Corinthia\Corinthia_B.lvl")
// against the ';'-separated list. Cached per region pointer (the world's region list is fixed after the map loads).
static bool hiddenRegion(void* r) {
    if (!S.hideRegions[0]) return false;
    static void* cacheR[1024]; static signed char cacheV[1024];
    unsigned h = ((UINT_PTR)r >> 4) & 1023;
    for (int i = 0; i < 1024; i++) {
        unsigned k = (h + i) & 1023;
        if (cacheR[k] == r) return cacheV[k] > 0;
        if (!cacheR[k]) {
            bool hide = false;
            __try {
                const char* n = regionName(r);
                size_t len = strcspn(n, "/\\");
                for (const char* p = S.hideRegions; *p && !hide;) {
                    size_t l = strcspn(p, ";");
                    if (l == len && _strnicmp(p, n, l) == 0) hide = true;
                    p += l; if (*p == ';') p++;
                }
                if (hide) logf("area not drawn while flying (HideRegions): %s", n);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            cacheV[k] = hide ? 1 : -1;
            cacheR[k] = r;
            return hide;
        }
    }
    return false;
}

// HideCaves: while the camera is in an overworld region, underground regions (caves, which sit in their own spot in
// world space) aren't drawn or loaded. Known from Level::IsUnderground once a region's level has been loaded (cached);
// before that, guessed from the file path so caves aren't loaded just to find out.
static volatile LONG g_camUnderground, g_cavesHidden;
// Portal-renderer pass tracking: GraphicsPortalRenderer::Render builds one scene per pass (Region::AddToScene calls)
// and then calls the full Render for it; pass 0 is the main view from the camera's region, later passes are views
// through doors, each with the door's far-side region at the origin (2026-12-23 F8 dumps).
static volatile LONG g_renderDataOnSpot;
static volatile LONG g_inPortal, g_pass, g_strayHidden, g_strayMovesBlocked;
// caves reached through a door view recently (hookBackToFront), so the camera may move into them
static void* g_doorCave[16]; static DWORD g_doorCaveTick[16]; static int g_doorCaveN;
static bool caveByName(const char* n) {
    static const char* words[] = {"underground", "cave", "dungeon", "cata", "crypt", "tomb", "_floor", "cavern", "interior",
                                 };
    char low[260]; size_t i = 0;
    for (; n[i] && i < sizeof low - 1; i++) low[i] = (char)tolower((unsigned char)n[i]);
    low[i] = 0;
    for (const char* w : words) if (strstr(low, w)) return true;
    return false;
}
static bool caveRegion(void* r) {
    static void* cacheR[2048]; static signed char cacheV[2048];
    unsigned h = ((UINT_PTR)r >> 4) & 2047;
    BYTE* lvl = *(BYTE**)((char*)r + REGION_LEVEL);
    for (int i = 0; i < 2048; i++) {
        unsigned k = (h + i) & 2047;
        if (cacheR[k] == r) return cacheV[k] > 0;
        if (!cacheR[k]) {
            if (!lvl) {                                 // unknown and not loaded: guess, don't cache
                bool c = false;
                __try { c = caveByName(regionName(r)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                return c;
            }
            bool c = LevelIsUnderground(lvl, 0);
            cacheV[k] = c ? 1 : -1;
            cacheR[k] = r;
            return c;
        }
    }
    return false;
}
// Caves are stored far from their doors in world space (e.g. Greece_HelosShrineInterior01 about 700 units from the
// start town). With a long far plane, views reach those spots:
// - a view rooted in the overworld drew caves floating in the dark (a second, unlit copy of a shrine room);
// - a view through a door into a cave (rooted in the cave) drew the overworld around the cave's storage spot, about
//   570..700 units out (2026-12-23 14:59 F8 dump; the oval kept showing with no door blend).
// With the camera outside: a cave-rooted view skips overworld areas, an overworld-rooted view skips caves more than
// StrayDistance from its origin. The view's root is renderer +0x74, written by GraphicsSceneRenderer::SetViewer
// (Engine.dll+0x187950, called by the portal renderer's per-view driver Engine.dll+0x17E2C0 for the main view and for
// each door view); Region::AddToScene gets that renderer as its first argument (through the renderer's virtual
// add-area slot, Engine.dll+0x167A90). Build 24 took the root from GraphicsDeferredRendererX::BuildScene instead,
// which the game never calls (no "view rooted in" lines in the 15:06 F8 dump), so the rule never applied.
// (Build 19 told views apart by their order instead; door views can come before the main view, so that hid the world.)
static void setDoorOverlaySkip(bool skip);
static void* viewRoot(const void* renderer) {
    __try { return renderer ? *(void**)((char*)renderer + 0x74) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static bool setApart(void* root, void* r);
static bool strayDraw(void* r, const void* renderer, const void* coords) {
    if (!S.hideStray) return false;
    const float* f = (const float*)coords;
    __try {
        if (f[9] == 0 && f[10] == 0 && f[11] == 0) return false;     // the view's own root
        void* root = viewRoot(renderer);
        if (g_camUnderground && root && caveRegion(root)) return setApart(root, r);
        bool cave = caveRegion(r);
        if (root && caveRegion(root)) return !cave;
        float d2 = f[9] * f[9] + f[10] * f[10] + f[11] * f[11];
        return cave && d2 > S.strayDistance * S.strayDistance;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool hideCave(void* r) {
    if (!S.hideCaves || g_camUnderground) return false;
    bool c = false;
    __try { c = caveRegion(r); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return c;
}

static void __fastcall hookRegionAdd(void* r, void* edx, void* a, const void* b, const void* c, const void* d) {
    if (g_flying && hiddenRegion(r)) { InterlockedIncrement(&g_regionsHidden); return; }
    if (g_flying && hideCave(r)) { InterlockedIncrement(&g_cavesHidden); return; }
    if (g_flying && strayDraw(r, a, b)) { InterlockedIncrement(&g_strayHidden); return; }
    if (g_flying && S.backgroundLoad && !regionReady(r)) {
        // Loaded without render data (e.g. by the game's own load of the camera's region, LoadLevel(false) from
        // Engine.dll+0x20E8B0) and not queued: the background request didn't take, the area stayed undrawn and
        // loading looked stalled (2026-12-23 14:52, build 21: camera's own region deferred, 27 areas loaded). Let the
        // game's own AddToScene load its render data on the spot.
        BYTE* lvl = *(BYTE**)((char*)r + REGION_LEVEL);
        // only the camera's own region (build 23 did this for every such region: caves behind doors, half-loaded by
        // the portal path's background request, were then loaded in full on the spot, bypassing the memory guard;
        // committed memory reached 3437 MB and the game died, 2026-12-23 15:00)
        if (lvl && r == g_camRegion && !((BYTE*)r)[0x74] && !((BYTE*)r)[0x75]) {
            if (InterlockedIncrement(&g_renderDataOnSpot) <= 20) logf("render data loaded on the spot: %s", regionName(r));
            g_trRegionAdd(r, edx, a, b, c, d);
            return;
        }
        if (!g_memCritical) { __try { checkWaiting(r); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
        addCandidate(r, regionDistance(r, a, b), true);   // also while loads are stopped: the far plane rule needs it
        *(DWORD*)((char*)r + REGION_SEEN) = 0;          // as the original does after loading
        InterlockedIncrement(&g_deferred);
        return;
    }
    if (g_flying) {
        clearWaiting(r);
        float dist = regionDistance(r, a, b);
        // regionDistance gives 1e7 / 1e8 for draws outside the main view (door views): never use those (build 39
        // did, and the near plane jumped to millions on some frames: whole-screen flicker, then a crash)
        if (dist < 1e6f && dist < g_minBox) g_minBox = dist;
    }
    g_trRegionAdd(r, edx, a, b, c, d);
}

// Portal::GetConnectedPortal / GetFrontToBackCoords / GetBackToFrontCoords call Region::GuaranteedGetLevel(false) on
// the region behind a portal (e.g. a cave behind its entrance) only to make sure it is loaded, ignore the result, then
// look the portal up in a list the region always has (Region::GetPortal, null if not found; the callers handle null).
// While flying: queue that region for background loading instead of loading it on the spot.
static bool g_probingDoors;      // joinedAreas asks where doors lead: no loads for that
static const unsigned kPortalCallers[] = {0x206F5D, 0x2068E0, 0x2067E0};   // return addresses (Engine.dll RVAs)
static void* __fastcall hookGetLevel(void* r, void* edx, bool renderData) {
    if (g_flying && S.backgroundLoad && r && !*(void**)((char*)r + REGION_LEVEL)) {
        unsigned ret = (unsigned)((BYTE*)_ReturnAddress() - (BYTE*)g_eng);
        for (unsigned c : kPortalCallers)
            if (ret == c) {
                if (g_probingDoors) return nullptr;
                if (!g_memCritical && !hideCave(r)) addCandidate(r, 2e7f, renderData);
                InterlockedIncrement(&g_deferred);
                return nullptr;
            }
    }
    return g_trGetLevel(r, edx, renderData);
}

// Log the blocking loads that still happen while flying (callers other than Region::AddToScene).
static bool __fastcall hookLoadLevel(void* r, void* edx, bool renderData) {
    if (g_flying) {
        BYTE* lvl = *(BYTE**)((char*)r + REGION_LEVEL);
        if (!lvl || (renderData && !lvl[LEVEL_RENDERDATA])) {
            LONG n = InterlockedIncrement(&g_forced);
            if (n <= 50) {
                const char* name = (const char*)r + 0x38;    // std::string: inline buffer when capacity < 16
                if (*(DWORD*)((char*)r + 0x38 + 0x14) >= 16) name = *(const char**)name;
                logf("forced load while flying: %s (renderData %d) from Engine.dll+0x%X", name, renderData,
                     (unsigned)((BYTE*)_ReturnAddress() - (BYTE*)g_eng));
            }
        }
    }
    return g_trLoadLevel(r, edx, renderData);
}

// Editor markers: skip drawing objects of the marker classes while flying. Cached per class.
struct CICache { void* ci; bool marker; };
static CICache g_ciCache[512];
static bool isMarkerClass(void* ci) {
    unsigned h = ((UINT_PTR)ci >> 3) & 511;
    for (int i = 0; i < 512; i++) {
        CICache& e = g_ciCache[(h + i) & 511];
        if (e.ci == ci) return e.marker;
        if (!e.ci) {
            bool m = false;
            void* c = ci;
            for (int depth = 0; c && depth < 32 && !m; depth++) {
                const char* cn = *(const char**)((char*)c + 4);
                for (int k = 0; k < kMarkers && !m; k++) {
                    void* t = g_markerCI[k];
                    if (!t) continue;
                    m = c == t || (cn && strcmp(cn, *(const char**)((char*)t + 4)) == 0);
                }
                c = *(void**)((char*)c + 8);
            }
            e.marker = m;
            e.ci = ci;
            if (m) logf("marker class hidden while flying: %s", *(const char**)((char*)ci + 4));
            return m;
        }
    }
    return false;
}
static bool hideEntity(void* e) {
    if (!g_flying || !S.hideMarkers) return false;
    __try {
        typedef void*(__fastcall * GetCIFn)(void*, void*);
        void* ci = ((GetCIFn)(*(void***)e)[0])(e, 0);  // vtable slot 0 = GetRTTIClassInfo
        if (ci && isMarkerClass(ci)) { InterlockedIncrement(&g_hidden); return true; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
static void __fastcall hookActorAdd(void* e, void* edx, void* r, const void* f) {
    if (hideEntity(e)) return;
    g_trActorAdd(e, edx, r, f);
}
static void __fastcall hookEntityAdd(void* e, void* edx, void* r, const void* f) {
    if (hideEntity(e)) return;
    g_trEntityAdd(e, edx, r, f);
}

// GameCamera::UpdateTransparencyFrustum(const Viewport&) builds the see-through / cave-fade frustum from the camera
// towards its target; TQ.exe then gives the camera target to GraphicsTransparencyManager::SetTargetPosition. In free
// flight the target is the eye itself, so while flying the frustum is left as it was (around the player).
typedef void(__fastcall* ViewportFn)(void* cam, void*, const void* viewport);
static ViewportFn g_trSeeThrough;
static void __fastcall hookSeeThrough(void* cam, void* edx, const void* vp) {
    if (g_flying && S.freezeSeeThrough) return;
    g_trSeeThrough(cam, edx, vp);
}

// InterpenetrationManager::FixupCharacterCollisions(const GameCamera&) (Game.dll 0x1B2110, every frame, paused or not)
// lists the characters in the camera's view and pushes overlapping ones apart, comparing every entry with every other.
// The list gets a character again for each route through the area's doors that reaches it: in the free camera's view
// 79 characters became 19,983 entries, which froze the game for minutes. Not needed while flying.
typedef void(__fastcall* FixupFn)(void* mgr, void*, const void* cam);
static FixupFn g_trFixup;
static void __fastcall hookFixup(void* mgr, void* edx, const void* cam) {
    if (g_flying) return;
    g_trFixup(mgr, edx, cam);
}

// World::UpdateRegionUsage (Engine.dll 0x27AAF0, per frame): for each region in World+0x50..+0x54 whose level is loaded
// (+0x50, not queued +0x74, Level +0x6A48), counts frames since it was last drawn (+0x6C, reset by AddToScene) and
// unloads it past 1000 + (index*7 % 23) frames (the exported Region::UpdateUsage has the same code but is never called).
// Under the memory guard, loaded regions out of view longer than LowMemUnloadFrames are pushed past that limit.
typedef void(__fastcall* WorldVoidFn)(void* w, void*);
static WorldVoidFn g_trRegionUsage;
static void __fastcall hookRegionUsage(void* w, void* edx) {
    g_world = w;
    int limit = g_memLow && S.lowMemUnloadFrames > 0 ? S.lowMemUnloadFrames : S.unloadFrames;
    if (g_flying && limit > 0 && limit < 1000) {
        void** b = *(void***)((char*)w + 0x50), **e = *(void***)((char*)w + 0x54);
        for (void** it = b; b && it < e; it++) {
            BYTE* r = (BYTE*)*it;
            if (!r) continue;
            DWORD* seen = (DWORD*)(r + REGION_SEEN);
            BYTE* lvl = *(BYTE**)(r + REGION_LEVEL);
            // only fully loaded, idle regions: Level::PostLoad sets +0x6A48 part-way and +0x6A3D at its end
            if (*seen > (DWORD)limit && *seen < 1000 && lvl && lvl[LEVEL_RENDERDATA] && !r[0x74] &&
                !r[0x75]) {
                *seen = 1100;
                InterlockedIncrement(&g_fastUnloads);
            }
        }
    }
    g_trRegionUsage(w, edx);
}

// GraphicsDeferredRendererX::Render(Canvas&, bool, bool) (Engine.dll 0x1665F0, called by TQ.exe for the main view):
// the renderer's byte +0x960 (EnableShadows) gates the shadow pass (read at 0x1641B4). While flying with shadows
// switched off (ShadowsWhileFlying=0 or F6), it is cleared for the call and put back afterwards.
typedef void*(__fastcall* RenderFn)(void* self, void*, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
static RenderFn g_trRender;
// door views (see hookPortalRender)
static bool swapOverlayBlend(bool swap);
static void* g_childRoot, *g_childDoor;     // the door view being drawn: its area, and that area's side of the door
static bool g_childActive, g_childFirst;    // between the door's look-up and its view being drawn / first one this frame
static void* g_onlyDoor;                    // during a further door view's overlay: the doorway it shows in
// Shadow distance (2026-12-23): GraphicsShadowMapDx11/Dx9::RenderDirectional(Canvas&, const Camera&, const Frustum&,
// Algorithm, RenderSurface*, Mat4&) (Engine.dll 0x18DB80 / 0x192D40, ret 18h) fits the sun's shadow map around the
// corners of the camera's whole view, from its projection (0x123590 reads Camera +0x44, the far plane). With the far
// plane at 2000 one map is stretched over ten times the usual distance and shadows go faint. While flying, the
// camera's far plane is set to ShadowDistance for that call only. (Build 52 also grew it with the camera's height,
// ShadowHeightFactor; removed in build 53: shadows went blurry and it needed too much tuning.)
typedef bool(__fastcall* ShadowDirFn)(void* self, void*, void* canvas, void* cam, void* fr, int alg, void* surf, void* m);
static ShadowDirFn g_trShadow11, g_trShadow9;
static bool shadowCall(ShadowDirFn fn, void* self, void* edx, void* canvas, void* cam, void* fr, int alg, void* surf, void* m) {
    float* far_ = cam ? (float*)((char*)cam + 0x44) : nullptr;
    float old = 0;
    float sd = S.shadowDistance;
    bool set = g_flying && sd > 0 && far_ && *far_ > sd;
    if (set) { old = *far_; *far_ = sd; }
    bool r = fn(self, edx, canvas, cam, fr, alg, surf, m);
    if (set) *far_ = old;
    return r;
}
static bool __fastcall hookShadow11(void* self, void* edx, void* canvas, void* cam, void* fr, int alg, void* surf, void* m) {
    return shadowCall(g_trShadow11, self, edx, canvas, cam, fr, alg, surf, m);
}
static bool __fastcall hookShadow9(void* self, void* edx, void* canvas, void* cam, void* fr, int alg, void* surf, void* m) {
    return shadowCall(g_trShadow9, self, edx, canvas, cam, fr, alg, surf, m);
}
static volatile LONG g_shadowsOff;      // ShadowsWhileFlying=0, while flying
// Renderer bytes (setters
// GraphicsDeferredRendererX::Enable*, 0x167AB0..0x167B10, 0x1625E0/F0): +0x960 shadows, +0x961 lighting,
// +0x962 wireframe, +0x963 rendering, +0x964 fog, +0x965 show lights, +0x967 see-through, +0x968 bloom,
// +0x969 depth-map binding. GraphicsEngine: +0xCF fog (EnableFog 0x155EB0), +0x150 SSAO (ToggleSSAO 0x156010).
static volatile LONG g_renderCalls;
static volatile LONG g_caveLightOn;     // CaveLight in effect (the panel row toggles it)
// Hooked: the full Render (Engine.dll 0x166130, 7 stack args), called by Render(Canvas&,bool,bool) and directly by the
// portal renderer (0x17FC9B), which draws the main view as several passes with a renderer object of its own each.
static void* __fastcall hookRender(void* self, void* edx, DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6,
                                   DWORD a7) {
    if (g_inPortal) g_pass++;        // the scene for this pass was built before the call; later adds are the next pass
    if (!g_flying) return g_trRender(self, edx, a1, a2, a3, a4, a5, a6, a7);
    BYTE* rb = (BYTE*)self;
    BYTE* ge = nullptr;
    __try { ge = *g_ppCoreEngine ? (BYTE*)GetGraphicsEngine(*g_ppCoreEngine, 0) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (InterlockedIncrement(&g_renderCalls) == 1)
        logf("renderer %p (called from Engine.dll+0x%X): shadows %d lighting %d wireframe %d rendering %d fog %d lights %d see-through %d bloom %d "
             "depth-map %d; graphics engine fog %d, SSAO %d", rb, (unsigned)((BYTE*)_ReturnAddress() - (BYTE*)g_eng), rb[0x960], rb[0x961], rb[0x962], rb[0x963],
             rb[0x964], rb[0x965], rb[0x967], rb[0x968], rb[0x969], ge ? ge[0xCF] : -1, ge ? *(int*)(ge + 0x150) : -1);
    BYTE s[10]; memcpy(s, rb + 0x960, 10);
    if (g_shadowsOff) rb[0x960] = 0;
    // caves are lit mostly by the hero's own light, so far from the hero the free camera sees black: raise the
    // renderer's sky (+0x96C) / ground (+0x97C) ambient colours (set by TQ.exe through SetSky/GroundAmbientColor,
    // read at 0x163436 / 0x163474) to at least CaveLight for the call
    float amb[8]; memcpy(amb, rb + 0x96C, 32);
    float floorL = S.caveLight > 0 ? S.caveLight : 0.35f;
    bool ambSet = g_camUnderground && g_caveLightOn;
    if (ambSet) {
        float* a = (float*)(rb + 0x96C);
        for (int i = 0; i < 8; i++) if ((i & 3) != 3 && a[i] < floorL) a[i] = floorL;
    }
    bool child = false;
    __try { child = g_childActive && viewRoot(self) == g_childRoot; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_childActive = false;
    bool overlay = child && !g_childFirst && g_childDoor;
    if (overlay) { swapOverlayBlend(true); g_onlyDoor = g_childDoor; }
    void* r = g_trRender(self, edx, a1, a2, a3, a4, a5, a6, a7);
    if (overlay) { swapOverlayBlend(false); g_onlyDoor = nullptr; }
    memcpy(rb + 0x960, s, 10);
    if (ambSet) memcpy(rb + 0x96C, amb, 32);
    return r;
}

// Level post-load step (Engine.dll 0x1B3C20, not exported; thiscall(Level*, int* stage), ret 4): Level::PostLoad(true)
// runs stages 0..4 (jump table at 0x1B3D58), then stage++ and returns the post-load-done flag (+0x6A48). Stage 2 reads
// Level+8 (freed and zeroed by Level::Unload) without a null check; twice (2026-12-23 12:07, 12:34) it was null there
// and the game crashed. If so, that stage is skipped.
typedef bool(__fastcall* PostStepFn)(void* lvl, void*, int* stage);
static PostStepFn g_trPostStep;
static bool __fastcall hookPostStep(void* lvl, void* edx, int* stage) {
    if (stage && *stage == 2 && !*(void**)((char*)lvl + 8)) {
        logf("level post-load: stage 2 skipped, level data already freed (Level %p)", lvl);
        (*stage)++;
        return *((BYTE*)lvl + 0x6A48) != 0;
    }
    return g_trPostStep(lvl, edx, stage);
}
static void hookRva(HMODULE mod, unsigned rva, const char* what, const BYTE* expect, const BYTE* mask, int n,
                    int copy, void* dst, void** tramp) {
    BYTE* fn = (BYTE*)mod + rva;
    for (int i = 0; i < n; i++)
        if (mask[i] && fn[i] != expect[i]) { logf("hook: %s at %p has unexpected bytes; not hooked", what, fn); return; }
    BYTE* tr = (BYTE*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tr) return;
    memcpy(tr, fn, copy);                           // absolute operands (relocated already) stay valid in the copy
    tr[copy] = 0xE9;
    *(LONG*)(tr + copy + 1) = (LONG)((fn + copy) - (tr + copy + 5));
    *tramp = tr;
    DWORD old;
    if (!VirtualProtect(fn, copy, PAGE_EXECUTE_READWRITE, &old)) return;
    fn[0] = 0xE9;
    *(LONG*)(fn + 1) = (LONG)((BYTE*)dst - (fn + 5));
    for (int i = 5; i < copy; i++) fn[i] = 0x90;
    VirtualProtect(fn, copy, old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, copy);
    logf("hook: %s at %p (RVA 0x%X)", what, fn, rva);
}

// GraphicsPortalRenderer::Render (Engine.dll 0x182230, imported by TQ.exe): draws the camera's region set, then
// recursively (up to 2 levels, 0x180F15) the view through each portal (door / cave entrance) with a renderer pass of
// its own, placed at the portal. Byte +0x478 (EnableDrawPortals 0x17E290, constructor sets 1) gates that recursion;
// +0x46C / +0x470 are the fade distances (8 / 11). With the free camera, passes through the doors of hidden or far-away
// areas drew whole copies of the overworld in the wrong place (2026-12-23 F8 dump), so portals are off while flying.
static volatile LONG g_portalsOff;
static VoidFn g_trPortalRender;

// How the game draws a view with doors in it (Engine.dll 0x17E2C0 / 0x180EE0 / 0x166130, read 2026-12-29):
// 1. each door in view gets a view of the area behind it, drawn over the whole screen, cut off at the door's plane;
// 2. the main view is laid over that, leaving holes where its doors are (Portal::Render, called at 0x1656F9).
// It is made for one door on screen. A second door's view is laid over the first through InvTransparencyMask.tex, a
// screen-sized oval (0x162200 makes that mask), so a doorway shows the wrong area with an oval around it; the main view
// goes through the same oval while its area's blend amount is below 1 (350 ms after the camera changes area). So while
// flying (DoorFade=0):
// - the oval mask isn't made;
// - the first door's view fills the screen as before; each further one is laid over it only inside its own doorway:
//   its side of the door is marked in the picture the way holes are, and the overlay's two blend factors are swapped
//   (0x165A58), so the marked part is what shows;
// - doors between areas that are stored where the door places them count as closed: the main view draws the area behind
//   them in the right place anyway. "Closed" is Portal +0xFC (Portal::GetIsOpen), set back after the frame is drawn.
static const int PORTAL_OPEN = 0xFC;
static void* g_closed[1024]; static int g_closedN;
static void closeDoor(void* door) {
    BYTE* open = (BYTE*)door + PORTAL_OPEN;
    if (!*open || g_closedN == 1024) return;
    *open = 0;
    g_closed[g_closedN++] = door;
}
struct DoorView { float shift[3]; bool turned; };
static void* g_childFrom;                   // the door it is seen through
static int g_childStep;                     // door searches still to come for it (hookFadeDoor)
static int g_children, g_childrenMax;       // door views this frame / most in one frame (per flight)
static void beginDoors(void* self) {
    g_childStep = 0;
    g_childActive = false;
    g_children = 0;
    __try {
        BYTE* mgr = *(BYTE**)self;                          // GraphicsTransparencyManager
        BYTE* root = *(BYTE**)((char*)self + 0x18);
        if (!mgr || !root) return;
        float* a = *(float**)(mgr + 0x10), *e = *(float**)(mgr + 0x14);     // blend amount per area
        unsigned i = *(unsigned*)(root + 0x28);
        if (a && i < (unsigned)(e - a)) a[i] = 1.0f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void endDoors() {
    for (int i = 0; i < g_closedN; i++) {
        __try { *((BYTE*)g_closed[i] + PORTAL_OPEN) = 1; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    g_closedN = 0;
    if (g_children > g_childrenMax) g_childrenMax = g_children;
}
typedef void*(__fastcall* OvalMaskFn)(void* renderer, void*, void* canvas);
static OvalMaskFn g_trOvalMask;
static void* __fastcall hookOvalMask(void* renderer, void* edx, void* canvas) {
    return g_flying && !S.doorFade ? nullptr : g_trOvalMask(renderer, edx, canvas);
}
// The view overlay's blend factors: `push 6; push 8` = the marked part lets what is below through; swapped = only the
// marked part shows.
static bool swapOverlayBlend(bool swap) {
    static int state;                       // 0 = not checked, 1 = usable, 2 = other bytes
    BYTE* p = (BYTE*)g_eng + 0x165A58;
    if (!state) {
        DWORD old;
        state = p[0] == 0x6A && p[1] == 6 && p[2] == 0x6A && p[3] == 8 && VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old) ? 1 : 2;
        if (state == 2) logf("door views: unexpected bytes at Engine.dll+0x165A58, only one door view at a time");
    }
    if (state == 2) return false;
    p[1] = swap ? 8 : 6;
    p[3] = swap ? 6 : 8;
    FlushInstructionCache(GetCurrentProcess(), p, 4);
    return true;
}
typedef void(__fastcall* PortalDrawFn)(void* portal, void*, void* drawer, const void* coords);
static PortalDrawFn g_trPortalDraw;
static void __fastcall hookPortalDraw(void* portal, void* edx, void* drawer, const void* coords) {
    if (g_onlyDoor) {
        if (portal != g_onlyDoor) return;
        // seen from behind: drawn with both windings, so it shows whichever side the game culls
        g_trPortalDraw(portal, edx, drawer, coords);
        struct Tri { Vec3 v[3]; };
        Tri* t = *(Tri**)((char*)portal + 0x68), *e = *(Tri**)((char*)portal + 0x6C);
        for (Tri* i = t; i < e; i++) { Vec3 q = i->v[1]; i->v[1] = i->v[2]; i->v[2] = q; }
        g_trPortalDraw(portal, edx, drawer, coords);
        for (Tri* i = t; i < e; i++) { Vec3 q = i->v[1]; i->v[1] = i->v[2]; i->v[2] = q; }
        return;
    }
    for (int i = 0; i < g_closedN; i++) if (g_closed[i] == portal) return;      // no hole for a closed door
    g_trPortalDraw(portal, edx, drawer, coords);
}

static void __fastcall hookPortalRender(void* self, void* edx) {
    g_pass = 0;
    g_inPortal = 1;
    if (!(g_flying && g_portalsOff)) {
        bool doors = g_flying && !S.doorFade;
        if (doors) beginDoors(self);
        g_trPortalRender(self, edx);
        if (doors) endDoors();
        g_inPortal = 0;
        return;
    }
    BYTE* p = (BYTE*)self + 0x478;
    BYTE saved = *p;
    *p = 0;
    g_trPortalRender(self, edx);
    *p = saved;
    g_inPortal = 0;
}

// Portal::GetBackToFrontCoords(Coords&, Region*&) (Engine.dll 0x2067B0): the portal renderer (0x181705) asks it for the
// region behind a door and its placement, and skips the door when it returns false (as for a door with no connected
// region). While flying, doors in or into hidden areas (HideRegions) answer false: their views drew whole copies of
// the overworld in the wrong place.
typedef bool(__fastcall* BackToFrontFn)(void* portal, void*, void* coords, void** region);
typedef void*(__fastcall* PortalRegionFn)(void* portal, void*);
static BackToFrontFn g_trBackToFront;
static PortalRegionFn PortalGetRegion, PortalGetConnected, PortalGetMate;
typedef void*(__fastcall* PortalOutFn)(void* portal, void*, void* out);
static PortalOutFn PortalGetPlane, PortalGetChoke;
static volatile LONG g_portalsHidden;
static bool caveRegion(void* r);
static volatile LONG g_outsideViewsSkipped;
// How far a door's placement of the area behind it is from where that area is stored.
static void doorShift(void* a, void* b, const float* c, DoorView* v) {
    const int* oa = (const int*)((char*)a + 0x2C), *ob = (const int*)((char*)b + 0x2C);
    v->turned = !(fabsf(c[0] - 1) < 0.02f && fabsf(c[4] - 1) < 0.02f && fabsf(c[8] - 1) < 0.02f);
    for (int k = 0; k < 3; k++) v->shift[k] = c[9 + k] - (float)(ob[k] - oa[k]);
}
static volatile LONG g_doorsInPlace;
// The portal renderer is about to draw the view through this door (see hookPortalRender).
static bool startDoorView(void* door, const float* c, void* to) {
    if (g_children && !swapOverlayBlend(false)) { closeDoor(door); return false; }
    g_childRoot = to;
    g_childFrom = door;
    g_childDoor = PortalGetMate(door, 0);
    g_childStep = 2;
    g_childActive = true;
    g_childFirst = g_children++ == 0;
    static void* logged[64]; static int n;
    bool seen = n == 64;
    for (int i = 0; i < n && !seen; i++) seen = logged[i] == door;
    if (!seen) {
        logged[n++] = door;
        void* from = PortalGetRegion(door, 0);
        DoorView v;
        doorShift(from, to, c, &v);
        logf("door view %d: %s -> %s, placed (%.0f %.0f %.0f) from where it is stored%s%s", g_children, regionName(from), regionName(to),
             v.shift[0], v.shift[1], v.shift[2], v.turned ? ", turned" : "", g_childDoor ? "" : ", other side not found");
    }
    return true;
}
static bool backToFront(void* portal, void* edx, void* coords, void** region);
static bool __fastcall hookBackToFront(void* portal, void* edx, void* coords, void** region) {
    unsigned ret = (unsigned)((BYTE*)_ReturnAddress() - (BYTE*)g_eng);
    bool ok = backToFront(portal, edx, coords, region);
    if (ret != 0x18170A || !g_flying || S.doorFade || !g_inPortal || g_portalsOff || !PortalGetMate || !PortalGetRegion || !g_trPortalDraw || !g_trOvalMask) return ok;
    g_childActive = false;
    __try {
        if (ok && region && *region) return startDoorView(portal, (const float*)coords, *region);
        closeDoor(portal);              // no view for this door: no hole for it either (it would show old frames)
        return ok;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return ok; }
}
static bool backToFront(void* portal, void* edx, void* coords, void** region) {
    if (g_flying && S.hideRegions[0] && PortalGetRegion && PortalGetConnected) {
        bool hide = false;
        __try {
            void* a = PortalGetRegion(portal, 0);
            void* b = PortalGetConnected(portal, 0);
            hide = (a && hiddenRegion(a)) || (b && hiddenRegion(b));
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (hide) { InterlockedIncrement(&g_portalsHidden); return false; }
    }
    bool ok = g_trBackToFront(portal, edx, coords, region);
    // The portal renderer follows doors two deep: overworld -> cave door -> cave -> the cave's exit door -> overworld
    // again, placed from the cave's own spot in world space (caves are stored far from where their entrance is). The
    // free camera sees those exit doors from outside, which drew whole copies of the overworld (2026-12-23 F8 dump:
    // start town drawn again through the Helos shrine interior's door). With the camera outside, door views that lead
    // to an overworld region are skipped; views into caves stay.
    if (ok && g_flying && !S.outsideDoorViews && !g_camUnderground && region && *region) {
        bool cave = true;
        __try { cave = caveRegion(*region); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (!cave) { InterlockedIncrement(&g_outsideViewsSkipped); return false; }
    }
    if (ok && g_flying && !g_camUnderground && region && *region) {
        bool cave = false;
        __try { cave = caveRegion(*region); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (cave) {
            int i = 0;
            while (i < g_doorCaveN && g_doorCave[i] != *region) i++;
            if (i == g_doorCaveN) i = g_doorCaveN < 16 ? g_doorCaveN++ : (int)(GetTickCount() & 15);
            g_doorCave[i] = *region;
            g_doorCaveTick[i] = GetTickCount();
        }
    }
    return ok;
}

// Views from inside a cave (2026-12-29). World::GetRegionsInFrustum (Engine.dll 0x27B170) lists every area whose box is
// in view, at its storage place; for a view rooted in a cave the portal renderer (0x17E491) only asks for areas
// connected to it within 8 steps (World::AreRegionsConnected), which counts doors that lead somewhere else entirely.
// The game's view is short; the free camera's reaches the world around the cave's storage place (lit as a cave, over
// the view out of the door) and other floors stored across this one. So a cave's view keeps only the areas joined to
// it: reached over the areas' connection lists (Region +0xB0, std::list<Region*>), leaving out steps whose doors all
// place the far side away from where it is stored, and steps to the open air. Those are seen through their doors.
struct Joined { void* root; DWORD tick; int n; bool full; void* r[256]; };
static bool doorsLeadAway(void* a, void* b) {      // a has doors to b, and none places b where it is stored
    void** it = *(void***)((char*)a + 0x8C), **pe = *(void***)((char*)a + 0x90);
    const int* oa = (const int*)((char*)a + 0x2C), *ob = (const int*)((char*)b + 0x2C);   // origins in the world
    bool away = false;
    for (int n = 0; it && it < pe && n < 256; it++, n++) {
        if (!*it || PortalGetConnected(*it, 0) != b) continue;
        float c[12] = {}; void* to = nullptr;
        if (!g_trBackToFront(*it, 0, c, &to)) continue;                 // unknown: doesn't count either way
        bool same = fabsf(c[0] - 1) < 0.02f && fabsf(c[4] - 1) < 0.02f && fabsf(c[8] - 1) < 0.02f;
        for (int k = 0; k < 3; k++) if (fabsf(c[9 + k] - (float)(ob[k] - oa[k])) > 2) same = false;
        if (same) return false;
        away = true;
    }
    return away;
}
static const Joined* joinedAreas(void* root) {
    static Joined cache[16];
    static void* logged[64]; static int loggedN;
    DWORD now = GetTickCount();
    Joined* j = &cache[0];
    for (auto& c : cache) {
        if (c.root == root) { j = &c; break; }
        if (c.tick < j->tick) j = &c;
    }
    if (j->root == root && now - j->tick < 1000) return j;      // areas load meanwhile: looked up again each second
    j->root = root; j->tick = now; j->full = false; j->n = 1; j->r[0] = root;
    bool log = loggedN < 64;
    for (int i = 0; i < loggedN; i++) if (logged[i] == root) log = false;
    if (log) logged[loggedN++] = root;
    int lines = 0;
    g_probingDoors = true;
    __try {
        for (int i = 0; i < j->n && !j->full; i++) {
            void** head = *(void***)((char*)j->r[i] + 0xB0);
            int steps = 0;
            for (void** nd = head ? (void**)*head : nullptr; nd && nd != head && steps < 256; nd = (void**)*nd, steps++) {
                void* b = nd[2];
                bool have = !b;
                for (int k = 0; k < j->n && !have; k++) have = j->r[k] == b;
                if (have) continue;
                bool away = doorsLeadAway(j->r[i], b);
                bool open = !away && *(void**)((char*)b + REGION_LEVEL) && !caveRegion(b);
                if (away || open) {
                    if (log && lines++ < 12)
                        logf("  set apart: %s -> %s (%s)", regionName(j->r[i]), regionName(b), away ? "door leads elsewhere" : "open air");
                    continue;
                }
                if (j->n == 256) { j->full = true; break; }
                j->r[j->n++] = b;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        j->full = true;                                         // hide nothing
        static int n; if (n++ < 5) logf("exception 0x%08X in joinedAreas", GetExceptionCode());
    }
    g_probingDoors = false;
    if (log) logf("cave view from %s: %d joined areas%s", regionName(root), j->n, j->full ? " (or more: nothing hidden)" : "");
    return j;
}
static bool setApart(void* root, void* r) {
    if (!PortalGetConnected || !g_trBackToFront || r == root) return false;
    const Joined* j = joinedAreas(root);
    if (j->full) return false;
    for (int i = 0; i < j->n; i++) if (j->r[i] == r) return false;
    return true;
}
// Doors of the areas in a view whose far side is stored where the door places it, cave to cave or open air to open air:
// closed for this frame (see hookPortalRender). Remembered per door once both areas are loaded.
static struct { void* door; bool inPlace; } g_doorKinds[4096];
static void closeDoorsInPlace(void** it, void** end) {
    g_probingDoors = true;
    __try {
        for (; it < end; it++) {
            void* a = *it;
            void** d = *(void***)((char*)a + 0x8C), **de = *(void***)((char*)a + 0x90);
            for (int n = 0; d && d < de && n < 256; d++, n++) {
                if (!*d || !*((BYTE*)*d + PORTAL_OPEN)) continue;
                auto& k = g_doorKinds[((UINT_PTR)*d >> 3) & 4095];
                if (k.door != *d) {
                    void* b = PortalGetConnected(*d, 0);
                    float c[12] = {}; void* to = nullptr;
                    if (!b || !g_trBackToFront(*d, 0, c, &to)) continue;
                    DoorView v = {};
                    doorShift(a, b, c, &v);
                    bool inPlace = !v.turned && fabsf(v.shift[0]) <= 2 && fabsf(v.shift[1]) <= 2 && fabsf(v.shift[2]) <= 2 &&
                                   caveRegion(a) == caveRegion(b);
                    if (*(void**)((char*)a + REGION_LEVEL) && *(void**)((char*)b + REGION_LEVEL)) {
                        k.door = *d; k.inPlace = inPlace;
                        static int lines;
                        if (lines < 100) { lines++; logf("door %s: %s -> %s", inPlace ? "in place" : "leads elsewhere", regionName(a), regionName(b)); }
                    }
                    if (!inPlace) continue;
                } else if (!k.inPlace) continue;
                closeDoor(*d);
                InterlockedIncrement(&g_doorsInPlace);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n; if (n++ < 5) logf("exception 0x%08X in closeDoorsInPlace", GetExceptionCode());
    }
    g_probingDoors = false;
}
// The portal renderer's own list for a view: areas left out here aren't drawn, and their doors aren't looked through.
typedef void(__fastcall* RegionsInFrustumFn)(void* w, void*, void*** list, void* root, const void* frustum, DWORD connected);
static RegionsInFrustumFn g_trRegionsInFrustum;
static void __fastcall hookRegionsInFrustum(void* w, void* edx, void*** list, void* root, const void* frustum, DWORD connected) {
    unsigned ret = (unsigned)((BYTE*)_ReturnAddress() - (BYTE*)g_eng);
    g_trRegionsInFrustum(w, edx, list, root, frustum, connected);
    if (ret != 0x17E496 || !g_flying) return;
    if (!S.doorFade && !g_portalsOff && g_inPortal && PortalGetConnected && g_trBackToFront && g_trPortalDraw)
        closeDoorsInPlace(list[0], list[1]);
    if (!S.hideStray || !g_camUnderground || !root) return;
    __try {
        if (!caveRegion(root)) return;
        void** out = list[0];
        for (void** it = list[0]; it < list[1]; it++) {
            if (setApart(root, *it)) InterlockedIncrement(&g_strayHidden);
            else *out++ = *it;
        }
        list[1] = out;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Fade-door search (Engine.dll 0x1819E0, not exported; thiscall on the portal renderer, 5 args, ret 14h): called by
// the renderer's per-frame driver (0x17E4B8 / 0x17E4E4, once per door side) with the root region, the camera's
// Coords, the regions from World::GetRegionsInFrustum and a side flag; for each region's doors (Region +0x8C..+0x90)
// it weighs the camera against the door (0x181830: 1 within 8 units of the door's plane and centre, 0 beyond 11) and
// returns the door to blend through (weight in *outWeight), or null. A door found there is drawn over the whole
// screen with that weight (0x17EAD0): the oval seen while flying, also far from any door (2026-12-23). While flying
// the door is logged and, unless DoorFade=1, dropped.
typedef void*(__fastcall* FadeDoorFn)(void* self, void*, void* root, void* camCoords, void* regions, DWORD side,
                                       float* outWeight);
static FadeDoorFn g_trFadeDoor;
static volatile LONG g_fadeDoorsDropped;
static void* __fastcall hookFadeDoor(void* self, void* edx, void* root, void* camCoords, void* regions, DWORD side,
                                     float* outWeight) {
    void* door = g_trFadeDoor(self, edx, root, camCoords, regions, side, outWeight);
    // The view through a door (called for side 0, then 1): the side-0 door is the one it is cut off at. The game takes
    // the first door behind the camera that it finds; this is the door actually looked through. (Up to build 91 a near
    // door was dropped here too, so the view wasn't cut off at all.) A side-1 door makes the view an overlay (see
    // hookPortalRender), wanted for every door view but the first; no doors are looked through from there.
    if (g_flying && !S.doorFade && g_childStep > 0 && root == g_childRoot) {
        g_childStep--;
        if (outWeight) *outWeight = 0;
        if (side & 0xFF) return g_childFirst ? nullptr : g_childFrom;
        bool found = false;                                 // its area must be part of the view
        __try {
            for (void** it = ((void***)regions)[0], **e = ((void***)regions)[1]; it < e; it++) if (*it == root) found = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (g_childDoor && found) return g_childDoor;
        if (!g_childFirst) closeDoor(g_childFrom);          // nothing of it would show: no hole for it
        return door;
    }
    // a door with weight 0 is one the camera merely sees; the driver drops those itself (0x17E504) unless it asked
    // for doors in view (then it recurses into them, 0x17E53C), so only a door with weight > 0 is the blend
    if (!g_flying || !door || !outWeight || !(*outWeight > 0)) return door;
    static void* lastDoor; static DWORD lastLog; static int logged;
    DWORD now = GetTickCount();
    if ((door != lastDoor || now - lastLog > 2000) && logged < 30) {
        lastDoor = door; lastLog = now; logged++;
        __try {
            void* a = PortalGetRegion ? PortalGetRegion(door, 0) : nullptr;
            void* b = PortalGetConnected ? PortalGetConnected(door, 0) : nullptr;
            const float* c = (const float*)camCoords;
            logf("door fade%s: door %p in %s -> %s, weight %.2f, side %u, view root %s, camera origin (%.1f %.1f %.1f)",
                 S.doorFade ? "" : " dropped", door, a ? regionName(a) : "?", b ? regionName(b) : "?",
                 outWeight ? *outWeight : -1.0f, (unsigned)(side & 0xFF), root ? regionName(root) : "?", c[9], c[10], c[11]);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (S.doorFade) return door;
    InterlockedIncrement(&g_fadeDoorsDropped);
    // Side 0 (Engine.dll 0x17E4B8): a door found there is blended over the screen if its weight is > 0
    // (0x17E504 -> 0x17E54E) and, whatever its weight, its other side is drawn as the transition picture (0x17E5C8 ->
    // 0x180EE0: cave in the middle, outside at the edges = the oval). So a near door is dropped there.
    // Side 1 (0x17E4E4): a door found there is drawn through its doorway (0x17E51A -> 0x180EE0), so a near door is kept
    // with weight 0. (Builds 21..26 dropped it on both sides: the doorway then showed old frames, "hall of mirrors".
    // Build 27 kept it on both sides: the oval came back near a cave door, 2026-12-23 15:26.)
    *outWeight = 0;
    return (side & 0xFF) ? door : nullptr;
}

// Things in view (World::GetEntitiesInFrustum, 0x27AC90): the last flag also searches through doors, area after area,
// each time only leaving out the area just come from. Where rooms join up in a loop (Hades' Palace) it goes round again
// and again, so the free camera got the same chest some 30 times, each with a name label. The labels are placed where a
// thing is stored, not where the door shows it, so while flying the screen elements (TQ.exe) don't search through doors.
typedef void(__fastcall* EntitiesInFrustumFn)(void* w, void*, void* list, const void* frustum, DWORD a3, DWORD type,
                                              DWORD connected, DWORD throughDoors);
static EntitiesInFrustumFn g_trEntitiesInFrustum;
static void __fastcall hookEntitiesInFrustum(void* w, void* edx, void* list, const void* frustum, DWORD a3, DWORD type,
                                             DWORD connected, DWORD throughDoors) {
    if (!g_flying) { g_trEntitiesInFrustum(w, edx, list, frustum, a3, type, connected, throughDoors); return; }
    void* ret = _ReturnAddress();
    HMODULE from = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &from);
    if (from && from == GetModuleHandleA(nullptr)) throughDoors = 0;
    DWORD t = GetTickCount();
    g_trEntitiesInFrustum(w, edx, list, frustum, a3, type, connected, throughDoors);
    t = GetTickCount() - t;
    static int lines;
    if (t >= 50 && lines < 40) {
        lines++;
        char name[MAX_PATH] = "?";
        if (from) GetModuleFileNameA(from, name, MAX_PATH);
        const char* base = strrchr(name, '\\');
        logf("slow search for things in view: %u ms, %u found, called from %s+0x%X, through doors %u", t,
             (unsigned)(((void***)list)[1] - ((void***)list)[0]), base ? base + 1 : name,
             (unsigned)((BYTE*)ret - (BYTE*)from), throughDoors & 0xFF);
    }
}

static void installRenderHooks() {     // once, on the game thread (first DirectInput8Create, before any drawing)
    static bool done;
    if (done) return;
    done = true;
    g_eng = GetModuleHandleA("Engine.dll");
    if (!g_eng) { logf("hook: Engine.dll not loaded yet"); return; }
    *(FARPROC*)&BackgroundLoadLevel = GetProcAddress(g_eng, "?BackgroundLoadLevel@Region@GAME@@QAEX_N0@Z");
    static const BYTE regionAdd[] = {0x56, 0x8B, 0xF1, 0x80, 0x7E, 0x74, 0x00};   // push esi; mov esi,ecx; cmp [esi+74h],0
    static const BYTE frame6[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8};          // push ebp; mov ebp,esp; and esp,-8
    static const BYTE entityAdd[] = {0x83, 0xEC, 0x08, 0x53, 0x55, 0x8B, 0xE9};  // sub esp,8; push ebx; push ebp; mov ebp,ecx
    if (BackgroundLoadLevel)
        hookInline(g_eng,
            "?AddToScene@Region@GAME@@QAEXAAVGraphicsSceneRenderer@2@ABVCoords@2@ABVFrustum@2@PBVWorldFrustum@2@@Z",
            regionAdd, 7, (void*)&hookRegionAdd, (void**)&g_trRegionAdd);
    static const BYTE getLevel[] = {0x56, 0x8B, 0xF1, 0x57, 0x85, 0xF6};   // push esi; mov esi,ecx; push edi; test esi,esi
    if (BackgroundLoadLevel)
        hookInline(g_eng, "?GuaranteedGetLevel@Region@GAME@@QBEPAVLevel@2@_N@Z", getLevel, 6, (void*)&hookGetLevel,
                   (void**)&g_trGetLevel);
    hookInline(g_eng, "?LoadLevel@Region@GAME@@QAE_N_N@Z", frame6, 6, (void*)&hookLoadLevel,
               (void**)&g_trLoadLevel);
    hookInline(g_eng, "?AddToScene@Actor@GAME@@UAEXAAVGraphicsSceneRenderer@2@PBVFrustum@2@@Z", frame6, 6,
               (void*)&hookActorAdd, (void**)&g_trActorAdd);
    hookInline(g_eng, "?AddToScene@Entity@GAME@@UAEXAAVGraphicsSceneRenderer@2@PBVFrustum@2@@Z", entityAdd, 7,
               (void*)&hookEntityAdd, (void**)&g_trEntityAdd);
    hookInline(g_eng, "?Render@GraphicsDeferredRendererX@GAME@@QAEPAVRenderTexture@2@AAVGraphicsCanvas@2@MPAV32@_N2PAVRenderSurface@2@2@Z",
               frame6, 6, (void*)&hookRender, (void**)&g_trRender);
    hookInline(g_eng, "?RenderDirectional@GraphicsShadowMapDx11@GAME@@QAE_NAAVGraphicsCanvas@2@ABVCamera@2@ABVFrustum@2@W4Algorithm@12@PAVRenderSurface@2@AAVMat4@2@@Z",
               frame6, 6, (void*)&hookShadow11, (void**)&g_trShadow11);
    hookInline(g_eng, "?RenderDirectional@GraphicsShadowMapDx9@GAME@@QAE_NAAVGraphicsCanvas@2@ABVCamera@2@ABVFrustum@2@W4Algorithm@12@PAVRenderSurface@2@AAVMat4@2@@Z",
               frame6, 6, (void*)&hookShadow9, (void**)&g_trShadow9);
    // push -1; push imm32 (SEH handler, relocated); mov eax,fs:[0]; push eax
    static const BYTE postStep[] = {0x6A, 0xFF, 0x68, 0, 0, 0, 0, 0x64, 0xA1, 0, 0, 0, 0, 0x50};
    static const BYTE postMask[] = {1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1};
    *(FARPROC*)&PortalGetRegion = GetProcAddress(g_eng, "?GetRegion@Portal@GAME@@QBEPAVRegion@2@XZ");
    *(FARPROC*)&PortalGetConnected = GetProcAddress(g_eng, "?GetConnectedRegion@Portal@GAME@@QBEPAVRegion@2@XZ");
    *(FARPROC*)&PortalGetMate = GetProcAddress(g_eng, "?GetConnectedPortal@Portal@GAME@@QBEPAV12@XZ");
    *(FARPROC*)&PortalGetPlane = GetProcAddress(g_eng, "?GetPlane@Portal@GAME@@QBE?AVPlane@2@XZ");
    *(FARPROC*)&PortalGetChoke = GetProcAddress(g_eng, "?GetChokePoint@Portal@GAME@@QBE?AVWorldCoords@2@XZ");
    hookInline(g_eng, "?GetBackToFrontCoords@Portal@GAME@@QBE_NAAVCoords@2@AAPAVRegion@2@@Z", frame6, 6,
               (void*)&hookBackToFront, (void**)&g_trBackToFront);
    hookInline(g_eng, "?Render@Portal@GAME@@QBEXAAVGraphicsPrimitiveDrawer@2@ABVCoords@2@@Z", frame6, 6,
               (void*)&hookPortalDraw, (void**)&g_trPortalDraw);
    hookInline(g_eng, "?GetRegionsInFrustum@World@GAME@@QBEXAAV?$vector@PAVRegion@GAME@@V?$allocator@PAVRegion@GAME@@@std@@@std@@PAVRegion@2@ABVFrustum@2@_N@Z",
               frame6, 6, (void*)&hookRegionsInFrustum, (void**)&g_trRegionsInFrustum);
    hookInline(g_eng, "?GetEntitiesInFrustum@World@GAME@@QBEXAAV?$vector@PAVEntity@GAME@@V?$allocator@PAVEntity@GAME@@@std@@@std@@ABVWorldFrustum@2@_NW4EntityListType@2@22@Z",
               frame6, 6, (void*)&hookEntitiesInFrustum, (void**)&g_trEntitiesInFrustum);
    hookInline(g_eng, "?Render@GraphicsPortalRenderer@GAME@@QAEXXZ", frame6, 6, (void*)&hookPortalRender,
               (void**)&g_trPortalRender);
    static const BYTE ovalMask[] = {0xA1, 0, 0, 0, 0, 0x83, 0xEC, 0x40};       // mov eax,[..] (relocated); sub esp,40h
    static const BYTE ovalBytes[] = {1, 0, 0, 0, 0, 1, 1, 1};
    hookRva(g_eng, 0x162200, "oval mask", ovalMask, ovalBytes, 8, 8, (void*)&hookOvalMask, (void**)&g_trOvalMask);
    static const BYTE fadeDoor[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x81, 0xEC, 0x00, 0x05, 0x00, 0x00};
    static const BYTE fadeMask[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    hookRva(g_eng, 0x1819E0, "fade-door search", fadeDoor, fadeMask, 12, 6, (void*)&hookFadeDoor, (void**)&g_trFadeDoor);
    hookRva(g_eng, 0x1B3C20, "Level post-load step", postStep, postMask, 14, 7, (void*)&hookPostStep,
            (void**)&g_trPostStep);
    static const BYTE regionUsage[] = {0x51, 0x53, 0x8B, 0xD9, 0x55};  // push ecx; push ebx; mov ebx,ecx; push ebp
    hookInline(g_eng, "?UpdateRegionUsage@World@GAME@@QAEXXZ", regionUsage, 5, (void*)&hookRegionUsage,
               (void**)&g_trRegionUsage);
    HMODULE game = GetModuleHandleA("Game.dll");
    if (game) {
        hookInline(game, "?UpdateTransparencyFrustum@GameCamera@GAME@@QAEXABVViewport@2@@Z", frame6, 6,
                   (void*)&hookSeeThrough, (void**)&g_trSeeThrough);
        hookInline(game, "?FixupCharacterCollisions@InterpenetrationManager@GAME@@QAEXABVGameCamera@2@@Z", frame6, 6,
                   (void*)&hookFixup, (void**)&g_trFixup);
    } else
        logf("hook: Game.dll not loaded yet; see-through freeze and character push-apart skip off");
}

// ---------------------------------------------------------------- per-frame camera hook
static VoidFn g_origUpdate;
static void* g_vtCopy[1 + 128];         // [0] = RTTI locator, then the slots
static void* g_camera;

static bool gameFocused(RECT* client) {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w || (GetWindowThreadProcessId(w, &pid), pid != GetCurrentProcessId())) return false;
    if (client) {
        GetClientRect(w, client);
        POINT a = {client->left, client->top}, b = {client->right, client->bottom};
        ClientToScreen(w, &a); ClientToScreen(w, &b);
        *client = {a.x, a.y, b.x, b.y};
    }
    return true;
}

static LARGE_INTEGER g_freq, g_last;
static POINT g_anchor;
static float g_speed;                   // current flying speed (wheel changes it; starts at S.speed)

// Mouse wheel: the engine gets the mouse from window messages, so the game window's message handler is wrapped.
// While flying, wheel turns change the speed and don't reach the game.
static HWND g_hwnd;
static WNDPROC g_origWndProc;
static volatile LONG g_wheel;          // wheel delta collected since the last frame (WHEEL_DELTA = one notch)
static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEWHEEL && g_flying) {
        InterlockedExchangeAdd(&g_wheel, (short)HIWORD(wp));
        return 0;
    }
    return CallWindowProcA(g_origWndProc, h, msg, wp, lp);
}
static void wrapWindow(HWND w) {        // game thread; (re)wraps if the game made a new window or reset its handler
    if (w == g_hwnd && (WNDPROC)GetWindowLongA(w, GWL_WNDPROC) == wndProc) return;
    WNDPROC old = (WNDPROC)SetWindowLongA(w, GWL_WNDPROC, (LONG)(LONG_PTR)wndProc);
    if (!old) return;
    g_hwnd = w;
    g_origWndProc = old;
    logf("game window %p message handler wrapped (was %p)", w, old);
}

static int g_savedSeeThrough = -1;      // game's value while the effect is switched off by us
static void setSeeThrough(bool flying) {
    if (S.seeThrough) return;
    void* ge = *g_ppCoreEngine ? GetGraphicsEngine(*g_ppCoreEngine, 0) : nullptr;
    if (!ge) return;
    if (flying) {
        g_savedSeeThrough = IsTransparencyEnabled(ge, 0);
        EnableTransparency(ge, 0, false);
        logf("see-through effect off while flying (was %d)", g_savedSeeThrough);
    } else if (g_savedSeeThrough >= 0) {
        EnableTransparency(ge, 0, g_savedSeeThrough != 0);
        g_savedSeeThrough = -1;
    }
}

static float g_gameNear, g_curNear = 1, g_gameFov;
static float g_flyFar;                  // free-fly's own far plane (750), used while FarPlane is 0
// Resource eviction (read 2026-12-23): unloading an area frees little at once (16:35: 66 areas loaded at 3.2 GB
// committed, 209 at about the same earlier); its textures / meshes stay in the resource managers. Engine::Update
// (call at Engine.dll 0x1446FE) runs Engine::EvictOldResources (0x1418A0) each frame, which calls
// BaseResourceManager::EvictOldResources(a, b, c, d) (0x11F830, ret 10h; a resource goes when frames since its +0x3C exceed a, or since its vfunc 0x1C value exceed b; c > 0 = only if larger than c (vfunc 0x2C); one still fenced by the loader thread gets a delayed unload, now + d) on: Engine +0x38
// (+0x518), the graphics engine (Engine +0x160) +0x24 / +0x2C (800, 1600, 0, 200) and +0x28 / +0x1C, and Engine +0x158
// (others 800, -1, 0, 0). Ages count Engine frames (+0x3F0, inc at 0x144410). Each call checks only one slice of the
// manager's list (slice index +0x7C, slice count +0x80), so a resource unused 800 frames goes some time later. While
// the guard is tripped the mod runs a full sweep (all slices) with maxAge = EvictFrames, once a second.
typedef void(__fastcall* EvictFn)(void* mgr, void*, unsigned a, unsigned b, unsigned c, unsigned d);
static void evictNow(unsigned age) {
    EvictFn ev = (EvictFn)((BYTE*)g_eng + 0x11F830);
    __try {
        BYTE* eng = *(BYTE**)g_ppCoreEngine;
        if (!eng) return;
        struct { BYTE* m; unsigned b, d; } list[6] = {};   // b, d as Engine::EvictOldResources passes them
        int n = 0;
        if (*(BYTE**)(eng + 0x38)) list[n++] = { *(BYTE**)(eng + 0x38) + 0x518, 0xFFFFFFFF, 0 };
        BYTE* ge = *(BYTE**)(eng + 0x160);
        if (ge) {
            list[n++] = { *(BYTE**)(ge + 0x24), 0x640, 0xC8 };
            list[n++] = { *(BYTE**)(ge + 0x2C), 0x640, 0xC8 };
            list[n++] = { *(BYTE**)(ge + 0x28), 0xFFFFFFFF, 0 };
            list[n++] = { *(BYTE**)(ge + 0x1C), 0xFFFFFFFF, 0 };
        }
        if (*(BYTE**)(eng + 0x158)) list[n++] = { *(BYTE**)(eng + 0x158), 0xFFFFFFFF, 0 };
        for (int i = 0; i < n; i++) {
            if (!list[i].m) continue;
            unsigned slices = *(unsigned*)(list[i].m + 0x80);
            if (!slices || slices > 1000) slices = 1;
            for (unsigned k = 0; k < slices; k++) ev(list[i].m, 0, age, list[i].b, 0, list[i].d);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("resource eviction failed"); }
}
// Pause as the game's Space key does it (without its "paused" text). The game also unpauses by itself (level loads,
// TQ.exe 0x44E2E4; closing some windows, 0x44B726), so the flag is read each time instead of being remembered.
static bool g_pausedByUs;               // the camera paused the game (camera off resumes it)
static bool gamePaused() { return IsGameTimePaused && IsGameTimePaused(); }
static void setPause(bool on, const char* why) {
    BYTE* eng = g_ppCoreEngine ? (BYTE*)*g_ppCoreEngine : nullptr;
    if (!eng || !PauseGameTime) return;
    __try {
        if (on == gamePaused()) { g_pausedByUs = on && g_pausedByUs; return; }
        if (on && IsNetworkEnabled(eng, 0)) { logf("pause refused (%s): multiplayer game", why); return; }
        void* snd = *(void**)(eng + 0x38);
        if (on) { PauseGameTime(); if (snd) SoundPause(snd, 0); }
        else { UnpauseGameTime(); if (snd) SoundUnPause(snd, 0); }
        g_pausedByUs = on;
        logf("game %s (%s)", on ? "paused" : "resumed", why);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("pause failed (%s)", why); }
}

static decltype(S) g_iniS;       // settings as read from the ini (R resets to these)
// The live values from the settings: at start-up and each time the camera is opened.
static void applySettings() {
    g_iniS = S;
    g_speed = S.speed;
}
static void enterFly(void* cam) {
    fc::reloadSettings();
    applySettings();
    WorldVec3* target = (WorldVec3*)((char*)cam + TARGET_OFS);
    WorldVec3 saved = *target;
    float d = GetDist(cam, 0), y = GetYaw(cam, 0), p = GetPitch(cam, 0), far0 = GetFar(cam, 0);
    FreeFlyMode(cam, 0);                            // flag on; freezes target, far plane 750
    float far1 = GetFar(cam, 0);
    g_flyFar = far1;
    g_gameNear = GetNear(cam, 0);
    g_curNear = g_gameNear;
    g_gameFov = GetFov(cam, 0);
    g_deferred = g_hidden = g_forced = g_fastUnloads = g_regionsHidden = g_cavesHidden = g_portalsHidden = g_outsideViewsSkipped = g_strayHidden = g_strayMovesBlocked = g_fadeDoorsDropped = g_renderDataOnSpot = g_doorsInPlace = 0;
    g_childrenMax = 0;
    memset(g_doorKinds, 0, sizeof g_doorKinds);
    g_shadowsOff = !S.shadowsWhileFlying;
    g_portalsOff = !S.drawPortals;
    g_caveLightOn = S.caveLight > 0;
    g_renderCalls = 0;
    setSeeThrough(true);
    *target = saved;
    // eye = target + d * (cos p sin y, sin p, cos p cos y)   (WorldCamera::CalculateViewPosition)
    Vec3 off = {d * cosf(p) * sinf(y), d * sinf(p), d * cosf(p) * cosf(y)};
    if (target->region) Translate(target, 0, &off, !S.enterCaves);
    SetDist(cam, 0, S.eyeDistance);
    g_pausedByUs = false;
    if (fc::K.pauseOnOpen && !gamePaused()) setPause(true, "camera on, PauseOnOpen=1");
    logf("free camera on (distance was %.2f, yaw %.1f, pitch %.1f deg; far plane %g, free-fly set %g, now %g; near plane %g)", d,
         y * 57.2958f, p * 57.2958f, far0, far1, GetFar(cam, 0), g_gameNear);
}

static void leaveFly(void* cam) {
    if (g_pausedByUs) setPause(false, "camera off");
    g_pausedByUs = false;
    setSeeThrough(false);
    setDoorOverlaySkip(false);
    if (g_gameNear > 0) SetNear(cam, 0, g_gameNear);
    if (g_gameFov > 0 && GetFov(cam, 0) != g_gameFov) SetFov(cam, 0, g_gameFov);
    FreeFlyMode(cam, 0);                            // flag off; game resets distance / pitch and follows the player
    logf("free camera off (far plane now %g; while flying: %ld area draws deferred to background loading, "
         "%ld forced loads, %ld marker draws skipped, %ld fast unloads, %ld hidden-area draws skipped, %ld cave draws skipped, "
         "%ld door views of hidden areas skipped, %ld door views back to the overworld skipped, %ld draws at cave storage "
         "spots skipped, %ld moves into a cave without its door blocked, %ld door fades dropped, %ld render data loads on the spot, "
         "%ld doors in place, up to %d door views in a frame)",
         GetFar(cam, 0), g_deferred, g_forced, g_hidden, g_fastUnloads, g_regionsHidden, g_cavesHidden, g_portalsHidden,
         g_outsideViewsSkipped, g_strayHidden, g_strayMovesBlocked, g_fadeDoorsDropped, g_renderDataOnSpot, g_doorsInPlace,
         g_childrenMax);
}

static const char* regionName(void* r) {   // Region +0x38: std::string (inline buffer while capacity < 16)
    const char* n = (const char*)r + 0x38;
    return *(DWORD*)((char*)r + 0x38 + 0x14) >= 16 ? *(const char**)n : n;
}
// Frame times while flying (for the lag reports): filled by flyFrame, printed and reset with the memory line.
static double g_frameSum, g_frameMax; static int g_frames, g_framesSlow;
static double g_evictMs, g_evictMax; static int g_evicts;   // eviction sweeps since the last memory line
static float g_logFar;
static float g_lastMinBox = 1e30f;                           // nearest main-view area box distance, last frame                                       // far plane, for the memory line
static void logMemory(bool print = true) {
    MEMORY_BASIC_INFORMATION mi;
    SIZE_T used = 0, freeTotal = 0, largest = 0, committed = 0;
    // reserved-only memory grouped by allocation (consecutive regions share an AllocationBase): who holds it
    struct Res { void* base; SIZE_T size, reserved; } top[4] = {}, cur = {};
    int resAllocs = 0;
    auto flush = [&]() {
        if (!cur.reserved) return;
        resAllocs++;
        for (int i = 0; i < 4; i++) if (cur.reserved > top[i].reserved) {
            for (int j = 3; j > i; j--) top[j] = top[j - 1];
            top[i] = cur; break;
        }
    };
    for (BYTE* a = nullptr; VirtualQuery(a, &mi, sizeof mi) == sizeof mi; a = (BYTE*)mi.BaseAddress + mi.RegionSize) {
        if (mi.State == MEM_FREE) { freeTotal += mi.RegionSize; if (mi.RegionSize > largest) largest = mi.RegionSize; }
        else { used += mi.RegionSize; if (mi.State == MEM_COMMIT) committed += mi.RegionSize; }
        if (print && mi.State != MEM_FREE) {
            if (mi.AllocationBase != cur.base) { flush(); cur.base = mi.AllocationBase; cur.size = 0; cur.reserved = 0; }
            cur.size += mi.RegionSize;
            if (mi.State == MEM_RESERVE) cur.reserved += mi.RegionSize;
        }
        if ((BYTE*)mi.BaseAddress + mi.RegionSize < (BYTE*)mi.BaseAddress) break;
    }
    if (print) flush();
    g_largestFree = largest;
    g_totalFree = freeTotal;
    g_committed = committed;
    if (!print) return;
    void* lqHead; int lq = loaderQueue(&lqHead);
    int regions = 0, loaded = 0, caves = 0, queued = 0, inLoader = 0;
    __try {
        if (g_world) {
            void** b = *(void***)((char*)g_world + 0x50), **e = *(void***)((char*)g_world + 0x54);
            for (void** it = b; b && it < e; it++) {
                if (!*it) continue;
                regions++;
                BYTE* rb = (BYTE*)*it;
                if (rb[0x74] || rb[0x75]) queued++;
                if (rb[0x78]) inLoader++;
                BYTE* lvl = *(BYTE**)((char*)*it + REGION_LEVEL);
                if (lvl) { loaded++; if (LevelIsUnderground(lvl, 0)) caves++; }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    logf("memory: %u MB address space in use (%u MB committed, %u MB only reserved), %u MB free, largest free block "
         "%u MB; areas loaded %d of %d (%d underground); load flags set %d, in loader %d, loader queue %d (first %s)",
         (unsigned)(used >> 20), (unsigned)(committed >> 20),
         (unsigned)((used - committed) >> 20), (unsigned)(freeTotal >> 20), (unsigned)(largest >> 20), loaded, regions,
         caves, queued, inLoader, lq, lqHead ? regionName(lqHead) : "-");
    HANDLE heaps[64]; DWORD nh = GetProcessHeaps(64, heaps);
    char buf[512]; int o = 0;
    for (int i = 0; i < 4 && top[i].reserved; i++) {
        const char* kind = "";
        for (DWORD h = 0; h < nh && h < 64; h++) if (heaps[h] == top[i].base) kind = h == 0 ? " = process heap" : " = a heap";
        o += _snprintf_s(buf + o, sizeof buf - o, _TRUNCATE, "%s%p: %u of %u MB%s", i ? ", " : "", top[i].base,
                         (unsigned)(top[i].reserved >> 20), (unsigned)(top[i].size >> 20), kind);
        if (o < 0) break;
    }
    logf("  only-reserved memory in %d allocations; largest: %s; %lu heaps; loads in flight allowed %d", resAllocs,
         o > 0 ? buf : "-", nh, g_loadsAllowed);
    if (g_frames) {
        logf("  frames while flying: %d, average %.1f ms, worst %.0f ms, %d over 100 ms", g_frames,
             g_frameSum / g_frames, g_frameMax, g_framesSlow);
        g_frameSum = g_frameMax = 0; g_frames = g_framesSlow = 0;
        logf("  far plane %g, near plane %g; eviction sweeps: %d, average %.1f ms, worst %.1f ms", g_logFar, g_curNear,
             g_evicts, g_evicts ? g_evictMs / g_evicts : 0.0, g_evictMax);
        g_evictMs = g_evictMax = 0; g_evicts = 0;
    }
}

// Moves the camera target. A move that lands in a hidden area (HideRegions, e.g. DLC versions of areas that overlap
// the base ones) is tried again without portal tracing, and dropped if it still lands there: from inside such an area
// the whole world is drawn from that area's own position (the "cloned" world seen 2026-12-23).
static void moveCamera(WorldVec3* target, Vec3 m) {
    if (!target->region) return;
    WorldVec3 old = *target;
    Translate(target, 0, &m, !S.enterCaves);
    if (S.hideStray && target->region && target->region != old.region && old.region) {
        // into a cave from outside: only through a door seen in the last second (else the camera flew into a cave's
        // storage spot, where the world around it is missing)
        bool into = false;
        __try { into = !caveRegion(old.region) && caveRegion(target->region); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (into) {
            bool viaDoor = false;
            // a door of the old region that leads to the cave (Region +0x8C..+0x90: vector of Portal*, read by the
            // fade-door search 0x1819E0)
            __try {
                void** pb = *(void***)((char*)old.region + 0x8C), **pe = *(void***)((char*)old.region + 0x90);
                for (void** it = pb; PortalGetConnected && pb && it < pe && it < pb + 256; it++)
                    if (*it && PortalGetConnected(*it, 0) == target->region) viaDoor = true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            for (int i = 0; i < g_doorCaveN; i++)
                if (g_doorCave[i] == target->region && GetTickCount() - g_doorCaveTick[i] < 1000) viaDoor = true;
            if (!viaDoor) {
                void* c = target->region;
                *target = old;
                Translate(target, 0, &m, true);
                bool still = false;
                __try { still = target->region && caveRegion(target->region); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                if (still) *target = old;
                if (InterlockedIncrement(&g_strayMovesBlocked) <= 20)
                    logf("camera move into a cave without its door blocked: %s", regionName(c));
                return;
            }
        }
    }
    if (!target->region || !hiddenRegion(target->region) || hiddenRegion(old.region)) return;
    *target = old;
    Translate(target, 0, &m, true);
    if (target->region && hiddenRegion(target->region)) {
        void* h = target->region;
        *target = old;
        static int n;
        if (n++ < 20) logf("camera move into hidden area blocked: %s", regionName(h));
    }
}

// Door overlay: in the per-view driver 0x17E2C0, the first fade-door search (side 0, call at 0x17E4B8) sets a flag
// ([esp+18h]) whenever it finds a door, whatever its blend weight. After the main view is drawn, `cmp byte [esp+18h],0;
// je` at 0x17E5C8 / 0x17E5CD sends that door into 0x180EE0 (side argument 0, call at 0x17E5EE), which draws the door's
// view on top. 2026-12-23 15:40 F8 (oval on screen): that pass came third, after the doorway view (side 1, drawn first)
// and the main view, rooted in Greece_HelosShrineInterior01 with all its areas hidden as overworld at the cave's
// storage spot. So the `je` (74) becomes a `jmp` (EB) while flying. (Builds 31..88 did so only with the camera outside:
// the oval then came when flying through a door from the inside, 2026-12-29.) Side 0 = the camera is behind the door's
// plane (0x182046); a doorway seen from the front is side 1, drawn before the main view, so nothing visible is lost.
static int g_overlayPatch = -1;                    // -1 = not checked, 0 = game's code, 1 = skipped, 2 = bytes differ
static void setDoorOverlaySkip(bool skip) {
    if (g_overlayPatch == 2 || g_overlayPatch == (int)skip || !g_eng) return;
    BYTE* p = (BYTE*)g_eng + 0x17E5CD;
    if (!((p[0] == 0x74 || p[0] == 0xEB) && p[1] == 0x28 && p[-5] == 0x80 && p[-4] == 0x7C)) {
        logf("door overlay: unexpected bytes at Engine.dll+0x17E5CD, left alone");
        g_overlayPatch = 2; return;
    }
    DWORD old;
    if (VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old)) {
        *p = skip ? 0xEB : 0x74;
        VirtualProtect(p, 1, old, &old);
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    }
    if (g_overlayPatch != -1 || skip) logf("door view over the main view %s", skip ? "skipped" : "drawn (game's own)");
    g_overlayPatch = skip;
}

// Distance from the camera to the nearest door into or out of a cave, or 1e9. Doors of the camera's own region only
// (Region +0x8C..+0x90); their plane and centre are in that region's space, like the camera's position.
static float caveDoorDistance(void* reg, const Vec3& p) {
    float best = 1e9f;
    if (!reg || !PortalGetPlane || !PortalGetChoke || !PortalGetConnected) return best;
    __try {
        void** it = *(void***)((char*)reg + 0x8C), **pe = *(void***)((char*)reg + 0x90);
        for (int n = 0; it && it < pe && n < 256; it++, n++) {
            void* to = *it ? PortalGetConnected(*it, 0) : nullptr;
            if (!to || (!g_camUnderground && !caveRegion(to))) continue;
            float pl[8] = {}, ch[32] = {};                  // Plane (normal, d); WorldCoords, read as 0x181830 does
            PortalGetPlane(*it, 0, pl);
            PortalGetChoke(*it, 0, ch);
            float d = fabsf(pl[0] * p.x + pl[1] * p.y + pl[2] * p.z + pl[3]);
            float x = p.x - ch[1], y = p.y - ch[2], z = p.z - ch[3];
            if (d < best && x * x + y * y + z * z < 20.0f * 20.0f) best = d;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return best;
}

// After the camera has moved, before the frame is drawn: whether it is in a cave now (up to build 88 this was read
// before the move, so the frame of a crossing was drawn with the old side's rules), and the near plane at a cave door.
// The view through a door is drawn on the door's surface; closer than the near plane (1) that surface is cut away and
// the terrain behind it shows (inferred from a flash of terrain when flying in, 2026-12-29). The game hides that with
// its door blend, which is off while flying.
static void afterMove(void* cam) {
    const WorldVec3* t = (const WorldVec3*)((char*)cam + TARGET_OFS);
    if (!t->region) return;
    __try {
        BYTE* l = *(BYTE**)((char*)t->region + REGION_LEVEL);
        g_camUnderground = l ? LevelIsUnderground(l, 0) : caveByName(regionName(t->region));
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    float n = caveDoorDistance(t->region, t->pos) * 0.4f;    // the view's corners reach further out than its centre
    if (n < 0.05f) n = 0.05f;
    if (!(n < g_curNear)) return;
    SetNear(cam, 0, n);
    static DWORD lastLog; static int logged;
    DWORD now = GetTickCount();
    if (now - lastLog > 2000 && logged < 50) { logged++; logf("at a cave door: near plane %.2f", n); }
    lastLog = now;
}

static void flyFrame(void* cam, float dt, const RECT& rc, const fc::Controls& in) {
    static void* lastRegion;
    void* reg = ((WorldVec3*)((char*)cam + TARGET_OFS))->region;
    g_camRegion = reg;
    g_camPos = ((WorldVec3*)((char*)cam + TARGET_OFS))->pos;
    {
        static LARGE_INTEGER f, last; LARGE_INTEGER t;
        if (!f.QuadPart) QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t);
        if (last.QuadPart) {
            double ms = (t.QuadPart - last.QuadPart) * 1000.0 / f.QuadPart;
            if (ms < 5000) {   // longer gaps: the camera was off in between
                g_frameSum += ms; g_frames++;
                if (ms > g_frameMax) g_frameMax = ms;
                if (ms > 100) g_framesSlow++;
            }
        }
        last = t;
    }
    issueLoads();
    {
        // The camera update runs more than once per drawn frame; an update with no area drawn since the last one
        // keeps the last distance (build 52 and earlier read that as "nothing near" and dropped the near plane to the
        // game's 1 every frame, so the far plane stayed at about NearFarRatio x 1, wobbling by 5 %).
        float mb = g_minBox < 1e29f ? g_minBox : g_lastMinBox;
        g_lastMinBox = mb;
        g_minBox = 1e30f;
        // NearPlane (build 55; builds 37..54 pushed it out to NearFactor x that distance, which clipped nearby ground
        // once it worked, and the view's limit turned out to be ~12,000 units whatever the near plane)
        float n = S.nearPlane > 0 ? S.nearPlane : g_gameNear;
        if (!(n > 0) || !_finite(n)) n = g_gameNear;
        if (g_gameNear > 0 && GetNear(cam, 0) != n) SetNear(cam, 0, n);
        g_curNear = n;
        if (in.zoom && g_gameFov > 0) S.fov = fc::zoom(S.fov > 0 ? S.fov : g_gameFov * 57.29578f, in.zoom * dt);
        float fv = S.fov > 0 ? S.fov / 57.29578f : g_gameFov;   // FieldOfView held each frame (0 = game's)
        if (fv > 0 && GetFov(cam, 0) != fv) SetFov(cam, 0, fv);
    }
    setDoorOverlaySkip(true);
    if (reg && reg != lastRegion) {
        lastRegion = reg;
        __try {
            void* lvl = *(void**)((char*)reg + REGION_LEVEL);
            logf("camera in %s%s", regionName(reg), !lvl ? " (not loaded)" : LevelIsUnderground(lvl, 0) ? " (underground)" : "");
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    static DWORD lastMem, lastLog;
    DWORD now = GetTickCount();
    if (now - lastMem > 500) {                     // memory guard check twice a second, log every 10 s
        lastMem = now;
        bool print = now - lastLog > 10000;
        if (print) lastLog = now;
        logMemory(print);
        SIZE_T mb = g_largestFree >> 20, cm = g_committed >> 20;
        SIZE_T lo = (SIZE_T)S.minFreeMB, crit = lo / 2;
        // largest-free-block trigger (drops the far plane at half the threshold)
        static bool blockLow, blockCrit, commitLow, commitCrit;
        // Freed memory mostly stays reserved by the game's allocators (it is reused by them, but the free blocks don't
        // grow back): 2026-12-23 16:24 the largest block stayed at 144 MB with committed down from 2,908 to 2,040 MB,
        // and loads never resumed. So a block trigger is also released once committed memory is 400 MB below where
        // it tripped, and then only trips again when committed climbs back to that level.
        static SIZE_T lowAt, critAt;
        if (blockLow && lowAt && cm + 400 < lowAt) {
            blockLow = false;
            logf("memory guard: committed down to %u MB (%u MB at the free-block trigger); fast unload by free block off",
                 (unsigned)cm, (unsigned)lowAt);
        }
        if (blockCrit && critAt && cm + 400 < critAt) {
            blockCrit = false;
            logf("memory guard: committed down to %u MB (%u MB at the free-block trigger); area loads restored",
                 (unsigned)cm, (unsigned)critAt);
        }
        if (S.minFreeMB > 0 && !blockLow && mb < lo && (!lowAt || cm >= lowAt)) {
            blockLow = true;
            lowAt = cm;
            logf("memory guard: largest free block %u MB < %u MB: areas out of view unload after "
                 "%d frames", (unsigned)mb, (unsigned)lo, S.lowMemUnloadFrames);
            logMemory();
        } else if (blockLow && (mb > lo + 100 || ((g_totalFree >> 20) > 2 * lo + 100 && mb > crit))) {
            // the largest block often stays small once the space is fragmented, so plenty in total also counts
            blockLow = false;
            lowAt = 0;
            logf("memory guard: largest free block %u MB, %u MB free in total; fast unload by free block off",
                 (unsigned)mb, (unsigned)(g_totalFree >> 20));
        }
        if (S.minFreeMB > 0 && !blockCrit && mb < crit && (!critAt || cm >= critAt)) {
            blockCrit = true;
            critAt = cm;
            logf("memory guard: largest free block %u MB < %u MB: no new area loads", (unsigned)mb,
                 (unsigned)crit);
        } else if (blockCrit && mb > crit + 100) {
            blockCrit = false;
            critAt = 0;
            logf("memory guard: largest free block back to %u MB; area loads restored", (unsigned)mb);
        }
        // committed-memory trigger (2026-12-23: committed rose ~350 MB per 10 s at far plane 2000 while the largest
        // block stayed at 1040 MB, then the block collapsed within 5 s and the game crashed; committed warns earlier)
        if (S.maxCommittedMB > 0 && !commitLow && cm > (SIZE_T)S.maxCommittedMB) {
            commitLow = true;
            logf("memory guard: %u MB committed > %d MB: areas out of view unload after %d frames", (unsigned)cm,
                 S.maxCommittedMB, S.lowMemUnloadFrames);
        } else if (commitLow && cm + 200 < (SIZE_T)S.maxCommittedMB) {
            commitLow = false;
            logf("memory guard: committed down to %u MB: fast unload by committed memory off", (unsigned)cm);
        }
        if (S.stopCommittedMB > 0 && !commitCrit && cm > (SIZE_T)S.stopCommittedMB) {
            commitCrit = true;
            logf("memory guard: %u MB committed > %d MB: no new area loads", (unsigned)cm, S.stopCommittedMB);
        } else if (commitCrit && cm + 200 < (SIZE_T)S.stopCommittedMB) {
            commitCrit = false;
            logf("memory guard: committed down to %u MB: area loads restored", (unsigned)cm);
        }
        if ((blockLow || commitLow) && S.evictFrames > 0) {
            static DWORD lastEvict; static bool logged;
            if (now - lastEvict >= 1000) {
                lastEvict = now;
                LARGE_INTEGER f0, t0, t1; QueryPerformanceFrequency(&f0); QueryPerformanceCounter(&t0);
                evictNow((unsigned)S.evictFrames);
                QueryPerformanceCounter(&t1);
                double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f0.QuadPart;
                g_evictMs += ms; g_evicts++; if (ms > g_evictMax) g_evictMax = ms;
                if (!logged) { logged = true; logf("memory guard: freeing textures / meshes unused for %d frames once a second", S.evictFrames); }
            }
        }
        g_memLow = blockLow || commitLow;
        g_memCritical = blockCrit || commitCrit;
        g_farCut = blockCrit;
    }
    // Far plane under memory pressure (2026-12-23; was a jump to 750 when the largest free block fell below half
    // MinFreeMB). While new loads are stopped: if an area in the main view is waiting to load, the far plane moves
    // in by 10 % a second (distant areas drop out of view and unload), never nearer than 1.5 x the nearest waiting
    // area; with nothing waiting it stays. Once loads are allowed again it grows back by 10 % a second.
    // FarPlane is set in the panel (build 55; builds 40..54 used near plane x NearFarRatio, with [ / ] keys). Areas
    // flash invisible past ~12,000 units whatever the near plane (2026-12-23), hence the default.
    {
        float baseFar = S.farPlane > 0 ? S.farPlane : g_flyFar;
        static float cutFar;                        // 0 = no cut
        static DWORD lastStep;
        DWORD t = GetTickCount();
        float cur = GetFar(cam, 0);
        if (t - lastStep >= 1000) {
            lastStep = t;
            float w = g_waitNearest;
            // floor just past the nearest waiting area (was 1.5 x: 2026-12-23 17:26 the nearest waited at 2,351, the far
            // plane stopped at ~3,500 and the 66 areas inside it held 3 GB, so nothing unloaded and loads never resumed)
            // 2026-12-23 17:36: committed sat at 2,846 MB, under StopCommittedMB, but LoadCostMB left room for 0 loads;
            // the cut only ran when the guard had stopped loads, so nothing moved. Blocked = no room for one load;
            // grow back only with room for 3 (no flip-flop).
            bool blocked = g_memCritical || g_loadsAllowed == 0;
            // 17:48: the largest free block stayed at 369 MB once fragmented, so LoadCostMB allowed at most 2 and the
            // far plane never grew back (stuck at 437 with 1.7 GB committed). Also grow when nothing in view waits.
            bool roomy = !blocked && (g_loadsAllowed < 0 || g_loadsAllowed >= 3 || w >= 1e29f);
            if (blocked && w < 1e29f && w * 1.1f < cur) {
                float nf = (cutFar > 0 ? cutFar : cur) * 0.9f;
                if (nf < w * 1.1f) nf = w * 1.1f;
                // never closer than 750 or twice the nearest drawn area (17:48: far plane 437 cut off the ground
                // below a high camera)
                float lo = 750.0f;
                if (g_lastMinBox < 1e6f && g_lastMinBox * 2 > lo) lo = g_lastMinBox * 2;
                if (nf < lo) nf = lo;
                if (!cutFar) logf("memory guard: areas waiting to load (nearest %.0f): far plane moving in from %g", w, cur);
                cutFar = nf;
            } else if (roomy && cutFar > 0) {
                cutFar *= 1.1f;
                if (baseFar <= 0 || cutFar >= baseFar) { cutFar = 0; logf("far plane back to normal (%g)", baseFar); }
            }
        }
        float wantFar = baseFar > 0 ? baseFar : cur;
        if (cutFar > 0 && cutFar < wantFar) wantFar = cutFar;
        float f = cur + (wantFar - cur) * (1.0f - expf(-dt / 0.5f));   // smooth between the steps
        if (fabsf(f - wantFar) < 1.0f) f = wantFar;
        if (cur != f) SetFar(cam, 0, f);
        g_logFar = f;
    }
    // mouse look: read the offset from the window centre, then put the cursor back there
    POINT c; GetCursorPos(&c);
    float dx = (float)(c.x - g_anchor.x), dy = (float)(c.y - g_anchor.y);
    SetCursorPos(g_anchor.x, g_anchor.y);
    const float rad = 3.14159265f / 180.0f;
    fc::Look mouse = fc::mouseLook(dx, dy);
    float yaw = GetYaw(cam, 0) - (mouse.right + in.lookRight * dt) * rad;  // mouse right = yaw down (same sign as the game's own)
    float pitch = GetPitch(cam, 0) + (-mouse.up - in.lookUp * dt) * rad;  // the game's pitch grows downwards
    const float lim = 89.5f * rad;
    if (pitch > lim) pitch = lim;
    if (pitch < -lim) pitch = -lim;
    yaw = fmodf(yaw, 2 * 3.14159265f);
    SetYaw(cam, 0, yaw);
    SetPitch(cam, 0, pitch);
    g_viewYaw = yaw; g_viewPitch = pitch;

    // movement: forward = from eye towards target = -(cos p sin y, sin p, cos p cos y); right = (cos y, 0, -sin y)
    float f = in.fwd, r = in.right, u = in.up;
    if (f == 0 && r == 0 && u == 0) return;
    float v = g_speed * (in.fast ? S.fast : in.speed) * dt;   // this game has its own Fast factor
    float cp = cosf(pitch), sp = sinf(pitch), cy = cosf(yaw), sy = sinf(yaw);
    Vec3 m = {(-f * cp * sy + r * cy) * v, (-f * sp + u) * v, (-f * cp * cy - r * sy) * v};
    WorldVec3* target = (WorldVec3*)((char*)cam + TARGET_OFS);
    moveCamera(target, m);
}

// ---------------------------------------------------------------- settings panel (Tab while flying)
// Settings panel (Tab while flying): the shared panel (common/viewpoint-freecam/fc_panel.h, ported from Redout's camera) with
// this game's rows and a loading / memory status block. Keys are polled (the game's DirectInput keyboard is already
// held back while flying): Up / Down select, Left / Right change (Shift: 5 steps, Alt: a fifth), R resets the row
// to its ini value.
// Rows kept to what's worth changing while flying (build 52); the other settings stay in the ini.
enum { R_SPEED, R_LOOK, R_FOV, R_PAUSE, R_NEAR, R_FAR, R_CAVEL, NROWS };
static const wchar_t* kRowName[NROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", fc::PAUSE_ROW, L"Near plane", L"Far plane",
    L"Ambient cave light"};
static const wchar_t* kRowCat[NROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"View", L"View", L"Lighting"};
// The value isn't the starting one (what R gives); 0 in the file = the game's own.
static bool rowEdited(int i) {
    float gameFov = g_gameFov * 57.29578f;
    switch (i) {
    case R_SPEED: return fc::differs(g_speed, g_iniS.speed);
    case R_FOV: return fc::differs(S.fov > 0 ? S.fov : gameFov, g_iniS.fov > 0 ? g_iniS.fov : gameFov);
    case R_NEAR: return fc::differs(S.nearPlane > 0 ? S.nearPlane : g_gameNear, g_iniS.nearPlane > 0 ? g_iniS.nearPlane : g_gameNear);
    case R_FAR: return fc::differs(S.farPlane, g_iniS.farPlane);
    case R_CAVEL: return !g_caveLightOn != !(g_iniS.caveLight > 0);
    }
    return false;
}
static bool g_noPause;   // a multiplayer game: setPause refuses (twice a second)
// Can't be used right now: pausing in multiplayer.
static bool rowOff(int i) { return i == R_PAUSE && g_noPause && !gamePaused(); }
static struct { int loaded, total, waiting; } A;   // area counts (twice a second)

static void rowText(int i, wchar_t* v, int n) {
    switch (i) {
    case R_SPEED: swprintf(v, n, L"%.2f", g_speed); break;
    case R_FOV: {
        float f = S.fov > 0 ? S.fov : g_gameFov * 57.29578f;
        swprintf(v, n, L"%.1f\u00b0", f);
        break;
    }
    case R_NEAR: swprintf(v, n, L"%.3g", g_curNear); break;
    case R_FAR:
        if (S.farPlane <= 0) swprintf(v, n, L"%.0f (free-fly's)", g_logFar);
        else if (fabsf(g_logFar - S.farPlane) > S.farPlane * 0.01f) swprintf(v, n, L"%.0f  (now %.0f)", S.farPlane, g_logFar);
        else swprintf(v, n, L"%.0f", S.farPlane);
        break;
    case R_CAVEL: wcscpy_s(v, n, g_caveLightOn ? L"On" : L"Off"); break;
    }
}
static void rowChange(int i, int dir, float k) {   // k: steps (1, 5 or 0.2)
    switch (i) {
    case R_SPEED: g_speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: {
        float f = (S.fov > 0 ? S.fov : g_gameFov * 57.29578f) + dir * k;
        if (f < 1) f = 1;             // a projection needs 0 < fov < 180
        if (f > 179) f = 179;
        S.fov = f;
        break;
    }
    case R_NEAR: {
        float v = (S.nearPlane > 0 ? S.nearPlane : g_gameNear) * powf(1.25f, dir * k);
        S.nearPlane = v > 1e-4f ? v : 1e-4f;   // a projection needs near > 0
        break;
    }
    case R_FAR: {
        float v = (S.farPlane > 0 ? S.farPlane : g_logFar) * powf(1.25f, dir * k);
        S.farPlane = v > 1 ? v : 1;
        break;
    }
    case R_CAVEL: g_caveLightOn = !g_caveLightOn; break;
    }
}
static void resetView() { S.fov = g_iniS.fov; }   // no roll in this game
static void rowReset(int i) {
    const auto& d = g_iniS;
    switch (i) {
    case R_SPEED: g_speed = d.speed; break;
    case R_FOV: S.fov = d.fov; break;
    case R_NEAR: S.nearPlane = d.nearPlane; break;
    case R_FAR: S.farPlane = d.farPlane; break;
    case R_CAVEL: g_caveLightOn = d.caveLight > 0; break;
    }
}
// Position: the camera target's place in its area plus the area's own offset in the world (Region::GetOffsetFromWorld),
// so it doesn't jump at area borders; without that export, the place in the area.
static void viewInfo(fc::ViewInfo& v) {
    typedef const int*(__fastcall* OffsetFn)(void* region, void*);
    static OffsetFn offset;
    if (!offset) offset = (OffsetFn)GetProcAddress(g_eng, "?GetOffsetFromWorld@Region@GAME@@QBEABVIntVec3@2@XZ");
    v.x = g_camPos.x; v.y = g_camPos.y; v.z = g_camPos.z;
    __try {
        const int* o = offset && g_camRegion ? offset(g_camRegion, 0) : nullptr;
        if (o) { v.x += o[0]; v.y += o[1]; v.z += o[2]; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    v.heading = -g_viewYaw * 57.29578f;    // the game's yaw grows to the left, its pitch downwards
    v.pitch = -g_viewPitch * 57.29578f;
}
static void countAreas() {
    int total = 0, loaded = 0, waiting = 0;
    __try {
        BYTE* eng = g_ppCoreEngine ? (BYTE*)*g_ppCoreEngine : nullptr;
        g_noPause = eng && IsNetworkEnabled && IsNetworkEnabled(eng, 0);
        if (g_world) {
            void** b = *(void***)((char*)g_world + 0x50), **e = *(void***)((char*)g_world + 0x54);
            for (void** it = b; b && it < e; it++) {
                if (!*it) continue;
                total++;
                BYTE* rb = (BYTE*)*it;
                if (*(void**)(rb + REGION_LEVEL)) loaded++;
                else if (rb[0x74] || rb[0x75]) waiting++;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    A.total = total; A.loaded = loaded; A.waiting = waiting;
}
// This game's own Status lines: areas, memory against the guard, guard state.
// Guard states (flyFrame): normal; freeing = over MaxCommittedMB or the free-block trigger: areas out of view unload
// after LowMemUnloadFrames and unused textures / meshes are freed each second; full = over StopCommittedMB or half the
// free-block trigger: no new area loads, far plane moves in while areas in view wait.
static int panelStatus(fc::PanelLine* o, int max) {
    if (max < 4) return 0;
    o[0].name = L"Areas loaded"; o[0].color = fc::col::status;
    swprintf(o[0].value, 80, L"%d of %d", A.loaded, A.total);
    o[1].name = L"Areas waiting"; o[1].color = fc::col::status;
    swprintf(o[1].value, 80, L"%d", A.waiting);
    unsigned cm = (unsigned)(g_committed >> 20);
    COLORREF mc = g_memCritical ? fc::col::red : g_memLow ? fc::col::amber : fc::col::status;
    o[2].name = L"Memory"; o[2].color = mc;
    if (S.stopCommittedMB > 0) swprintf(o[2].value, 80, L"%u of %d MB", cm, S.stopCommittedMB);
    else swprintf(o[2].value, 80, L"%u MB", cm);
    o[3].name = L"Memory state"; o[3].color = mc;
    wcscpy_s(o[3].value, g_memCritical ? L"full: new loads paused" : g_memLow ? L"freeing unused areas" : L"normal");
    return 4;
}
static void togglePause() { setPause(!gamePaused(), "panel"); }
static void panelInit() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"Titan Quest";
    d.rows = NROWS; d.rowName = kRowName; d.rowCat = kRowCat;
    d.text = rowText; d.change = rowChange; d.reset = rowReset; d.resetView = resetView; d.edited = rowEdited; d.off = rowOff;
    d.view = viewInfo; d.paused = gamePaused; d.togglePause = togglePause; d.pauseRow = R_PAUSE; d.lookRow = R_LOOK;
    d.statusMax = 4; d.status = panelStatus; d.refresh = countAreas;
}

static void __fastcall hookUpdate(void* cam, void* edx) {
    __try {
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        float dt = g_last.QuadPart ? (float)(now.QuadPart - g_last.QuadPart) / (float)g_freq.QuadPart : 0.0f;
        if (dt > 0.1f) dt = 0.1f;
        g_last = now;

        RECT rc;
        bool focused = gameFocused(&rc);
        fc::Controls in = fc::controls(g_flying != 0, focused, fc::P.visible);
        if (in.open) {
            if (g_flying) { leaveFly(cam); InterlockedExchange(&g_flying, 0); }
            else {
                enterFly(cam);
                fc::P.visible = fc::K.panelOnStart != 0;
                g_anchor = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
                SetCursorPos(g_anchor.x, g_anchor.y);
                InterlockedExchange(&g_flying, 1);
            }
        }
        if (in.exit && g_flying) {   // the game never sees the press (keys are held back while flying)
            leaveFly(cam); InterlockedExchange(&g_flying, 0);
            logf("free camera off (Exit key)");
        }
        if (in.pause && g_flying) setPause(!gamePaused(), "Pause key");
        if (g_flying && !GetFreeFly(cam, 0)) {   // something else (level change, menu) switched it off
            InterlockedExchange(&g_flying, 0);
            // left paused: the game switches free-fly off on a level load (which unpauses by itself) or for a menu
            g_pausedByUs = false;
            logf("free-fly flag cleared by the game; free camera off (game %s)", gamePaused() ? "paused" : "running");
        }
        if (g_flying && focused) {
            wrapWindow(GetForegroundWindow());
            LONG w = InterlockedExchange(&g_wheel, 0);
            if (w || in.notches) {
                g_speed = fc::wheelSpeed(g_speed, (float)w / WHEEL_DELTA + in.notches, fc::K.wheelStep);
                logf("speed %.3g", g_speed);
            }
            g_anchor = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
            flyFrame(cam, dt, rc, in);
            afterMove(cam);
            fc::panelPoll(in);
        }
        fc::panelUpdate(g_hwnd, g_flying != 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n;
        if (n++ < 10) logf("exception 0x%08X in camera hook", GetExceptionCode());
    }
    g_origUpdate(cam, edx);
}

static void installCameraHook(void* cam) {
    void** vt = *(void***)cam;
    if (vt == g_vtCopy + 1) return;
    if (!g_origUpdate) {
        memcpy(g_vtCopy, vt - 1, sizeof g_vtCopy);   // slot count unknown: copy generously (all .rdata)
        g_origUpdate = (VoidFn)vt[0];
        g_vtCopy[1] = (void*)&hookUpdate;
    }
    *(void***)cam = g_vtCopy + 1;
    logf("camera %p: vtable %p -> copy (Update %p hooked)", cam, vt, g_origUpdate);
}

static DWORD WINAPI watcher(void*) {
    bool resolved = false;
    for (;;) {
        Sleep(250);
        if (!resolved) {
            if (!resolve()) continue;
            resolved = true;
            logf("game functions resolved (Game.dll %p, Engine.dll %p)", GetModuleHandleA("Game.dll"),
                 GetModuleHandleA("Engine.dll"));
        }
        void* engine = *g_ppEngine;
        if (!engine) continue;
        void* cam = GetCamera(engine, 0);
        if (!cam) continue;
        if (cam != g_camera) { g_camera = cam; logf("engine %p camera %p", engine, cam); }
        installCameraHook(cam);
    }
}

// ---------------------------------------------------------------- DirectInput pass-through + key filter
static const GUID kSysKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
struct DIOBJDATA { DWORD dwOfs, dwData, dwTimeStamp, dwSequence; UINT_PTR uAppData; };

typedef HRESULT(WINAPI* DI8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID*, void*);
typedef HRESULT(WINAPI* CreateDeviceFn)(void*, REFGUID, void**, void*);
typedef HRESULT(WINAPI* GetStateFn)(void*, DWORD, void*);
typedef HRESULT(WINAPI* GetDataFn)(void*, DWORD, DIOBJDATA*, DWORD*, DWORD);

// DirectInput checks its objects' vtable pointers internally (build 1 gave the objects copied vtables: keyboard
// creation then failed and the game crashed). So the slots are patched in place in dinput8's own (shared) vtables,
// and the filter only acts on the keyboard devices created for the game.
static CreateDeviceFn g_realCreateDevice;
static GetStateFn g_realGetState;
static GetDataFn g_realGetData;
static void* volatile g_kbDev[4];       // keyboard devices seen (the game makes one; room for a few)

static bool patchSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}
static bool isKeyboard(void* dev) {
    for (void* k : g_kbDev) if (k && k == dev) return true;
    return false;
}

static DWORD toggleScan() { return MapVirtualKeyA(fc::K.open, 0 /*MAPVK_VK_TO_VSC*/); }

static HRESULT WINAPI kbGetState(void* self, DWORD cb, void* data) {
    HRESULT hr = g_realGetState(self, cb, data);
    if (SUCCEEDED(hr) && data && isKeyboard(self)) {
        if (g_flying && S.blockKeys) memset(data, 0, cb);
        else if (cb >= 256) { DWORD s = toggleScan(); if (s < cb) ((BYTE*)data)[s] = 0; }
    }
    return hr;
}

static HRESULT WINAPI kbGetData(void* self, DWORD cb, DIOBJDATA* rg, DWORD* inOut, DWORD flags) {
    HRESULT hr = g_realGetData(self, cb, rg, inOut, flags);
    if (FAILED(hr) || !rg || !inOut || cb < 8 || !isKeyboard(self)) return hr;
    DWORD ts = toggleScan(), n = *inOut, kept = 0;
    bool block = g_flying && S.blockKeys;
    for (DWORD i = 0; i < n; i++) {
        DIOBJDATA* e = (DIOBJDATA*)((char*)rg + i * cb);
        bool press = (e->dwData & 0x80) != 0;
        if (e->dwOfs == ts) continue;                 // the toggle key never reaches the game
        if (block && press) continue;                 // presses held back; releases pass so nothing sticks
        if (kept != i) memmove((char*)rg + kept * cb, e, cb);
        kept++;
    }
    *inOut = kept;
    return hr;
}

static HRESULT WINAPI diCreateDevice(void* self, REFGUID guid, void** dev, void* outer) {
    HRESULT hr = g_realCreateDevice(self, guid, dev, outer);
    if (SUCCEEDED(hr) && dev && *dev && IsEqualGUID(guid, kSysKeyboard)) {
        for (auto& k : g_kbDev) if (!k) { k = *dev; break; }
        void** vt = *(void***)*dev;
        if (vt[9] != (void*)&kbGetState) {
            g_realGetState = (GetStateFn)vt[9];
            g_realGetData = (GetDataFn)vt[10];
            bool ok = patchSlot(&vt[9], (void*)&kbGetState) && patchSlot(&vt[10], (void*)&kbGetData);
            logf("keyboard device vtable %p patched in place: %s", vt, ok ? "ok" : "FAILED");
        }
        logf("DirectInput keyboard device %p created (filter on)", *dev);
    } else {
        logf("DirectInput CreateDevice {%08lX-...}: hr=0x%08lX", guid.Data1, hr);
    }
    return hr;
}

static HMODULE g_real;
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, void* outer) {
    if (!g_real) g_real = fc::loadOriginal("dinput8");   // Windows' copy, or dinput8.orig.dll (another mod's)
    installRenderHooks();
    DI8CreateFn real = g_real ? (DI8CreateFn)GetProcAddress(g_real, "DirectInput8Create") : nullptr;
    if (!real) return E_FAIL;
    HRESULT hr = real(inst, ver, riid, out, outer);
    if (SUCCEEDED(hr) && out && *out) {
        void** vt = *(void***)*out;
        if (vt[3] != (void*)&diCreateDevice) {
            g_realCreateDevice = (CreateDeviceFn)vt[3];
            bool ok = patchSlot(&vt[3], (void*)&diCreateDevice);
            logf("IDirectInput8 vtable %p patched in place: %s", vt, ok ? "ok" : "FAILED");
        }
    }
    return hr;
}

// ---------------------------------------------------------------- entry
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        fc::setDir(h);
        fc::openLog("TitanQuest");
        QueryPerformanceFrequency(&g_freq);
        logf("---- viewpoint-freecam " FC_VERSION_TEXT ", TitanQuest dinput8.dll build 93 loaded (common code v%d)", FC_COMMON_VERSION);
        loadSettings();
        applySettings();
        fc::g_controlOptions.slowKey = 0;   // Alt shows item labels in the game
        fc::pad::hookImports();
        fc::pad::start();
        panelInit();
        CreateThread(nullptr, 0, watcher, nullptr, 0, nullptr);
    }
    return TRUE;
}
