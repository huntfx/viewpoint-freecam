// From Dust: F5 free camera, as a pass-through dinput8.dll (32-bit).
//
// How it works:
//   * From_Dust.exe imports DirectInput8Create from dinput8.dll, so this DLL sits next to the exe and forwards that
//     call to Windows' dinput8.dll (or to dinput8.orig.dll: another mod's, renamed by the player). The keyboard and
//     mouse devices the game makes get filtered (slots patched in place in dinput8's shared device vtable, as in the
//     Titan Quest camera): while flying, key presses and mouse movement / clicks don't reach the game, and the
//     mouse's movement and wheel are kept for the camera instead.
//   * The camera itself is worked out by the AI DLL (AInative\bin\dll\dustai.win32.f.dll, loaded at start-up),
//     class DustAi::CameraManager. Its per-frame update ends with one call to a hand-over function (RVA 0x118BD0)
//     that passes the result to the engine: the camera object at manager +0xC gets its position (slot +0x20, from
//     manager +0x1E0) and look direction + up (slot +0x28, from manager +0x1EC plus two offsets), becomes view 0's
//     camera, and gets its focal (engine call CAM_ViewFocalSet, from manager +0x218). A background thread waits for
//     the DLL, finds that call by byte pattern and points it at our function. While flying, that function makes the
//     same calls as the hand-over with our own position, direction, up (roll) and focal instead; otherwise it calls
//     the game's hand-over. Writing after the game's hand-over is not enough: CAM_ViewMatrixSet takes the camera
//     object's view at the moment it is called. Everything runs on the game's thread, once per camera update.
//   * The game's own camera keeps running underneath (it never sees our position), so switching off simply stops
//     overriding it.
//   * Only while the game is in play (game mode 2 at [DustManager+0x18]+0x94) are our keys read and the game's input
//     held back; in the pause menu (which the game opens itself when minimised) the view stays and the input is the
//     game's. The HUD is hidden by setting the profile's own display flags (Display InGame Hud / Timeline / Decals /
//     Power Radius, in the developer-option block [DustManager+0x2BC]) to 0, and put back outside play.
//   * Pause (F6): the engine's world pause (WOR_PauseApply type 0, in the exe), which freezes the AI, plus the engine
//     time factor 0 (TIME_SetFactor), which stops the engine clock and with it the water / sand / lava and plant /
//     fire steps. Through the pause menu the camera stays on and our pause is re-applied on the way back to play.
//     The world pause freezes the camera manager too, so whenever the manager stops handing over (paused, or a
//     cutscene's camera in charge), the game's per-frame DirectInput read runs the camera instead.
//   * Message boxes ("press Space", level state [[DustManager+0x74]+4] not 7 while still in game mode 2) freeze every
//     world object, the camera manager included; the input poll runs the camera (and reads F5) then too. Tips (LCtrl
//     / Space to close) put the game in mode 5 with level state 7, message boxes in mode 5 with state 8; both count
//     as play. The pause menu is mode 5 with another level state.
//   * With the HUD hidden, the engine's Flash-style "FIR" UI (HUD, tips, message boxes, a challenge's intro text) is
//     not drawn: it comes after the colour-grading pass in each frame, and those blended draws are skipped (Direct3D 9
//     device hook). The game's UI state is left alone.
//   * While F6 is on, the water's UV-scroll pass (the pixel shader with g_SamplerPreviousUV, which moves the water /
//     lava texture along the flow by a fixed step every drawn frame) gets its two speed constants (c36.x WaterTime,
//     c38.y UVScrollParams) set to 0 for its draw, so the texture stops stretching (Direct3D 9 device hook).
//   * Cutscenes: dustai's CAM_ViewMatrixSet / CAM_ViewFocalSet table entries are wrapped so their view-0 requests are
//     held back while flying and passed on when the camera goes off (build 4's run: cutscenes still showed their own
//     view, so they set it some other way; not pursued).
// Addresses are for the Steam build's dustai.win32.f.dll (linked 2011-09-05); with any other build the hook isn't
// installed and the log says so.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <float.h>

#include "freecam_common.h"
using fc::logf;
using fc::down;

#define BUILD 43

#include <d3d9.h>

// ---------------------------------------------------------------- settings
static struct {
    float speed = 40.0f;          // starting speed, world units a second (a map is about 768 across)
    float fov = 0;               // degrees; 0 = the game's own
    int blockKeys = 1;
    int blockMouse = 1;
} S;
#define SET(sec, key, type, field, help) {sec, key, type, &S.field, 0, help}
static fc::Setting kSettings[] = {
    SET("Camera", "Speed", fc::ST_FLOAT, speed, "Flying speed at the start, in world units a second (a map is about 768 units across). The mouse\nwheel changes it."),
    SET("Camera", "FieldOfView", fc::ST_FLOAT, fov, "Field of view in degrees while flying. 0 = the game's own. Z / X zoom in / out."),
    SET("Camera", "BlockGameKeys", fc::ST_INT, blockKeys, "1 = while flying, key presses don't reach the game."),
    SET("Camera", "BlockGameMouse", fc::ST_INT, blockMouse, "1 = while flying, mouse movement and clicks don't reach the game (the cursor stays where it was)."),
};
#undef SET
static decltype(S) g_iniS;   // as read from the files (R in the panel resets to these)


// ---------------------------------------------------------------- game side
struct Vec3 { float x, y, z; };

static const char kDustAi[] = "dustai.win32.f.dll";
static const DWORD RVA_HANDOVER = 0x118BD0;     // CameraManager hand-over (thiscall, float, ret 4)
static const DWORD RVA_ENGINE_TABLE = 0x199EC0; // global: pointer to the engine function table
// AIFunctionsMapping.txt indices of the engine calls the hand-over makes (all cdecl)
static const int CAM_VIEWFLAGSSET = 202, CAM_VIEWFOCALSET = 204, CAM_VIEWMATRIXSET = 208, CAM_VIEWRECTSET = 210;
static const int MGR_CAMOBJ = 0xC, MGR_POS = 0x1E0, MGR_SIGHT = 0x1EC, MGR_SHAKE = 0x204, MGR_SIGHTOFS = 0x64C,
                 MGR_FOCAL = 0x218;
static const int SLOT_GETPOS = 0x10 / 4, SLOT_SETPOS = 0x20 / 4, SLOT_SETSIGHT = 0x28 / 4;

typedef void(__fastcall* HandOverFn)(BYTE* mgr, void* edx, float dt);
typedef void(__fastcall* SetPosFn)(void* obj, void* edx, const Vec3* pos);
typedef void(__fastcall* SetSightFn)(void* obj, void* edx, const Vec3* sight, const Vec3* up);
typedef void(__cdecl* FocalSetFn)(int view, float focal);
typedef void(__cdecl* RectSetFn)(int view, float x0, float y0, float x1, float y1);
typedef void(__cdecl* FlagsSetFn)(int view, int set, int clear);
typedef void(__cdecl* MatrixSetFn)(int view, void* obj);
typedef const Vec3*(__fastcall* GetPosFn)(void* obj, void* edx);

static HandOverFn g_origHandOver;
static BYTE* g_dustai;
static BYTE *g_exeLo, *g_exeHi;

// Call site of the hand-over at the end of CameraManager's update (RVA 0x11B219): the call's rel32 is the wildcard.
static const short kCallSite[] = {
    0xD9,0x44,0x24,0x34, 0x51, 0x8B,0xCE, 0xD9,0x1C,0x24, 0xE8,0x100,0x100,0x100,0x100,
    0xD9,0x44,0x24,0x34, 0x51, 0x8B,0xCE, 0xD9,0x1C,0x24, 0xE8,0x09,0xE7,0xFF,0xFF, 0x5E, 0x83,0xC4,0x2C};
static const BYTE kHandOverStart[] = {0x83,0xEC,0x0C, 0x56, 0x8B,0xF1, 0x8B,0x4E,0x0C, 0x8B,0x01, 0x8B,0x40,0x20,
    0x8D,0x96,0xE0,0x01,0x00,0x00};

static BYTE* findPattern(BYTE* base, DWORD size, const short* pat, int n) {
    BYTE* hit = nullptr;
    __try {
        for (DWORD i = 0; i + n <= size; i++) {
            int k = 0;
            while (k < n && (pat[k] == 0x100 || base[i + k] == (BYTE)pat[k])) k++;
            if (k == n) {
                if (hit) return (BYTE*)-1;   // ambiguous
                hit = base + i;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    return hit;
}

static bool inExe(void* p) { return (BYTE*)p >= g_exeLo && (BYTE*)p < g_exeHi; }

// An engine call from the game's table (null unless it points into the exe).
static void* engineFn(int index) {
    void** table = *(void***)(g_dustai + RVA_ENGINE_TABLE);
    if (!table) return nullptr;
    void* fn = table[index];
    return inExe(fn) ? fn : nullptr;
}

// ---------------------------------------------------------------- view 0 while flying (cutscenes)
// Cutscenes (dustai's cinematic classes) switch view 0 to their own camera objects with CAM_ViewMatrixSet and set its
// focal with CAM_ViewFocalSet, through the same engine table. Those two entries are wrapped: while flying, view-0
// requests are noted but held back, so our camera stays; on switching off, the last one is passed on.
static MatrixSetFn g_realMatrixSet;
static FocalSetFn g_realFocalSet;
static void* g_lastReqObj;              // the last camera object the game asked view 0 to use
static float g_lastReqFocal;
static bool g_haveReqFocal;
static volatile LONG g_flying;          // camera on (read by the input filters)
static BYTE* g_mgrForWrap;              // camera manager whose object is ours
static void __cdecl wrapMatrixSet(int view, void* obj) {
    if (view == 0) {
        g_lastReqObj = obj;
        if (g_flying) {
            static void* logged;
            BYTE* m = g_mgrForWrap;
            if (m && obj != *(void**)(m + MGR_CAMOBJ) && obj != logged) {
                logged = obj;
                logf("view 0 asked to use camera object %p (a cutscene?): held back while flying", obj);
            }
            return;
        }
    }
    g_realMatrixSet(view, obj);
}
static void __cdecl wrapFocalSet(int view, float focal) {
    if (view == 0) {
        g_lastReqFocal = focal; g_haveReqFocal = true;
        if (g_flying) return;
    }
    g_realFocalSet(view, focal);
}
static bool patchPtr(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}
// Wraps the two table entries once the table is filled (called from the hand-over hook until it has worked).
static void wrapViewCalls() {
    if (g_realMatrixSet) return;
    void** table = *(void***)(g_dustai + RVA_ENGINE_TABLE);
    if (!table) return;
    void *m = table[CAM_VIEWMATRIXSET], *f = table[CAM_VIEWFOCALSET];
    if (!inExe(m) || !inExe(f)) {
        static bool logged;
        if (!logged) { logged = true; logf("CAM_ViewMatrixSet / FocalSet not in the exe (%p, %p): cutscenes not held back", m, f); }
        return;
    }
    g_realMatrixSet = (MatrixSetFn)m;
    g_realFocalSet = (FocalSetFn)f;
    bool ok = patchPtr(&table[CAM_VIEWMATRIXSET], (void*)&wrapMatrixSet) && patchPtr(&table[CAM_VIEWFOCALSET], (void*)&wrapFocalSet);
    logf("engine table %p: CAM_ViewMatrixSet %p / CAM_ViewFocalSet %p wrapped: %s", table, m, f, ok ? "ok" : "failed");
}
static MatrixSetFn matrixSetFn() { return g_realMatrixSet ? g_realMatrixSet : (MatrixSetFn)engineFn(CAM_VIEWMATRIXSET); }
static FocalSetFn focalSetFn() { return g_realFocalSet ? g_realFocalSet : (FocalSetFn)engineFn(CAM_VIEWFOCALSET); }

// ---------------------------------------------------------------- pause (F6)
// The engine's own world pause, as the game's scripts use it: WOR_PauseApply(type, now) / WOR_UnPauseApply in the
// exe (no ASLR, so fixed addresses, checked by their first bytes). With now = 0 they leave a request at world +0x79B4 /
// +0x79B8 that the world update applies (0x5C1CA2): every world object gets flag +0x20 bit 0x100000 (type 0) unless it
// has +0x1C bit 0x4000. The camera manager is one of them, so while paused the camera is run from the input poll.
// That freezes the AI only: the water / sand / lava and plant / fire steps are kicked by the exe's terrain display
// (0x455CC0), at most 35 steps per 2 s of engine time (0x929748). So the pause also sets the engine's time factor
// (TIME_SetFactor, native 0x6242E0, value at 0x90C824; frame time = real time x factor, engine time += frame time,
// 0x5106F0) to 0: the engine clock stands still and the step limiter lets no more steps through.
// In the pause menu (game mode 5) the time factor is put back (so the menu runs) and the game's own pause takes over;
// back in play both are applied again.
typedef void(__cdecl* PauseFn)(int type, int now);
typedef void(__cdecl* FactorFn)(float factor);
static PauseFn g_pauseApply, g_unpauseApply;
static FactorFn g_setFactor;
static float* const kTimeFactor = (float*)0x90C824;
static bool g_paused;                   // our pause is on (F6)
static bool g_timeFrozen;               // our time factor 0 is in place
static float g_savedFactor = 1.0f;
static const BYTE kPauseStart[] = {0x83,0x7C,0x24,0x08,0x00,0x74,0x11,0x8B,0x44,0x24,0x04,0x8B,0x0D,0xD4,0xC0,0x91,0x00};
static const BYTE kUnpauseStart[] = {0x83,0x7C,0x24,0x08,0x00,0x8B,0x0D,0xD4,0xC0,0x91,0x00,0x74,0x0B};
static const BYTE kSetFactorStart[] = {0xF3,0x0F,0x10,0x44,0x24,0x04,0x0F,0x2E,0x05,0x24,0xC8,0x90,0x00};
static void findPause() {
    BYTE *p = (BYTE*)0x6030D0, *u = (BYTE*)0x603180, *f = (BYTE*)0x6242E0;
    if (inExe(p) && inExe(u) && !memcmp(p, kPauseStart, sizeof kPauseStart) && !memcmp(u, kUnpauseStart, sizeof kUnpauseStart)) {
        g_pauseApply = (PauseFn)p; g_unpauseApply = (PauseFn)u;
    } else logf("WOR_PauseApply / WOR_UnPauseApply not found at 6030D0 / 603180 (different exe?): no Pause key");
    if (inExe(f) && !memcmp(f, kSetFactorStart, sizeof kSetFactorStart)) g_setFactor = (FactorFn)f;
    else logf("TIME_SetFactor not found at 6242E0 (different exe?): the Pause key won't stop water / plants");
}
static void freezeTime(bool on) {
    if (on == g_timeFrozen || !g_setFactor) return;
    if (on) {
        g_savedFactor = *kTimeFactor;
        if (!(g_savedFactor > 0)) g_savedFactor = 1.0f;
        g_setFactor(0.0f);
    } else g_setFactor(g_savedFactor);
    g_timeFrozen = on;
    logf("engine clock %s (time factor %.2f)", on ? "stopped" : "running", *kTimeFactor);
}
// worldToo = false: leave the world pause alone (the game's own pause menu has it).
static bool holdWater() { return g_paused && g_timeFrozen; }
static void setPause(bool on, const char* why, bool worldToo = true) {
    if (on == g_paused || !g_pauseApply) return;
    if (worldToo) (on ? g_pauseApply : g_unpauseApply)(0, 0);
    freezeTime(on);
    g_paused = on;
    logf("world %s (%s)", on ? "paused" : "running", why);
}

// ---------------------------------------------------------------- UI screens
// The engine's UI is Flash-style "FIR" movies (HUD, tips, message boxes, a challenge's intro text), drawn onto the
// finished frame after the colour-grading pass (the grading pass's inputs don't contain the HUD). While flying with
// the HUD hidden, the blended draws after that pass and before Present are skipped (Direct3D 9 section below), so
// none of it shows and the game's UI state is left alone. Tried before and dropped: switching the two FIR players off
// with the game's ActivatePlayer (text stayed on screen) and skipping the render callback in slot 4 of vtable
// 0x8A0814 (it always had 0 items: not the UI's draw).
static volatile LONG g_uiHide;

// ---------------------------------------------------------------- Direct3D 9: water under F6, UI hiding
// The UV-scroll pass (fxcache 107, 980 bytes) moves the water / lava UV layers along the flow every drawn frame by
// lerp(0.5 x c38.y, c36.x, per-cell factor), whatever the engine clock does; velocity under 0.01 = no movement.
// While F6 is on both are set to 0 for that draw and put back after it. The device is caught through CreateDevice in
// d3d9's shared IDirect3D9 vtable (patched from a thread at load, before the game makes its device).
// UI: the colour-grading pass is the pixel shader with samp_ColoremapR (fxcache 137 / 151 / 184 / 248 / 252 / 255);
// draws after it until Present that have alpha blending on are the UI, and are skipped while g_uiHide is set.
typedef HRESULT(WINAPI* D3DCreateDeviceFn)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef HRESULT(WINAPI* SetPSFn)(IDirect3DDevice9*, IDirect3DPixelShader9*);
typedef HRESULT(WINAPI* SetPSConstFn)(IDirect3DDevice9*, UINT, const float*, UINT);
typedef HRESULT(WINAPI* DrawPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(WINAPI* DrawIPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT(WINAPI* DrawPUPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(WINAPI* DrawIPUPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
typedef HRESULT(WINAPI* PresentFn)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
static D3DCreateDeviceFn g_d3dCreateDevice;
static SetPSFn g_setPS;
static SetPSConstFn g_setPSConst;
static DrawPFn g_drawP;
static DrawIPFn g_drawIP;
static DrawPUPFn g_drawPUP;
static DrawIPUPFn g_drawIPUP;
static PresentFn g_present;
enum { PS_OTHER, PS_SCROLL, PS_GRADE };
static int g_psNow;                     // kind of the pixel shader set now
static bool g_afterGrade;               // the colour-grading pass has drawn this frame
static float g_c36[4], g_c38[4];        // the game's last values of c36 / c38
static struct { IDirect3DPixelShader9* ps; int kind; } g_psKind[1024];
static int g_nPsKind;
static bool holdWater();                // F6 is on (defined with the pause)

static bool hasText(const BYTE* b, UINT n, const char* t) {
    size_t m = strlen(t);
    for (UINT i = 0; i + m <= n; i++) if (!memcmp(b + i, t, m)) return true;
    return false;
}
static int psKind(IDirect3DPixelShader9* ps) {
    if (!ps) return PS_OTHER;
    for (int i = 0; i < g_nPsKind; i++) if (g_psKind[i].ps == ps) return g_psKind[i].kind;
    int kind = PS_OTHER;
    UINT n = 0;
    __try {
        if (SUCCEEDED(ps->GetFunction(nullptr, &n)) && n > 0 && n < (1 << 20)) {
            BYTE* b = (BYTE*)malloc(n);
            if (b && SUCCEEDED(ps->GetFunction(b, &n))) {
                if (hasText(b, n, "g_SamplerPreviousUV")) kind = PS_SCROLL;
                else if (hasText(b, n, "samp_ColoremapR")) kind = PS_GRADE;
            }
            free(b);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (kind == PS_SCROLL) logf("water UV-scroll pass: pixel shader %p (%u bytes)", ps, n);
    if (kind == PS_GRADE) logf("colour-grading pass: pixel shader %p (%u bytes)", ps, n);
    if (g_nPsKind < 1024) { g_psKind[g_nPsKind].ps = ps; g_psKind[g_nPsKind].kind = kind; g_nPsKind++; }
    return kind;
}
static HRESULT WINAPI hkSetPS(IDirect3DDevice9* d, IDirect3DPixelShader9* ps) {
    g_psNow = psKind(ps);
    return g_setPS(d, ps);
}
static HRESULT WINAPI hkSetPSConst(IDirect3DDevice9* d, UINT start, const float* v, UINT count) {
    if (v) {
        if (start <= 36 && start + count > 36) memcpy(g_c36, v + (36 - start) * 4, 16);
        if (start <= 38 && start + count > 38) memcpy(g_c38, v + (38 - start) * 4, 16);
    }
    return g_setPSConst(d, start, v, count);
}
static bool holdBegin(IDirect3DDevice9* d) {
    if (g_psNow != PS_SCROLL || !holdWater()) return false;
    float a[4] = {0, g_c36[1], g_c36[2], g_c36[3]}, b[4] = {g_c38[0], 0, g_c38[2], g_c38[3]};
    g_setPSConst(d, 36, a, 1);
    g_setPSConst(d, 38, b, 1);
    static bool logged;
    if (!logged) { logged = true; logf("water UV-scroll pass held still (F6): c36.x %.5f and c38.y %.5f set to 0 for its draws", g_c36[0], g_c38[1]); }
    return true;
}
static void holdEnd(IDirect3DDevice9* d) {
    g_setPSConst(d, 36, g_c36, 1);
    g_setPSConst(d, 38, g_c38, 1);
}
// A draw after the grading pass: skipped (true) if blended while the UI is hidden. With a tip up these are its panel,
// text and icons (pixel shader 304 bytes, DXT5 sheets); the one unblended draw after them copies the frame out.
static bool skipUi(IDirect3DDevice9* d) {
    if (g_psNow == PS_GRADE) { g_afterGrade = true; return false; }
    if (!g_afterGrade || !g_uiHide) return false;
    DWORD blend = TRUE;
    if (FAILED(d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend))) blend = TRUE;
    if (!blend) return false;
    static bool logged;
    if (!logged) { logged = true; logf("UI hidden: blended draws after the colour-grading pass skipped"); }
    return true;
}
static HRESULT WINAPI hkDrawP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, UINT b) {
    if (skipUi(d)) return D3D_OK;
    bool h = holdBegin(d); HRESULT hr = g_drawP(d, t, a, b); if (h) holdEnd(d); return hr;
}
static HRESULT WINAPI hkDrawIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT a, UINT b, UINT c, UINT e, UINT f) {
    if (skipUi(d)) return D3D_OK;
    bool h = holdBegin(d); HRESULT hr = g_drawIP(d, t, a, b, c, e, f); if (h) holdEnd(d); return hr;
}
static HRESULT WINAPI hkDrawPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, const void* p, UINT s) {
    if (skipUi(d)) return D3D_OK;
    bool h = holdBegin(d); HRESULT hr = g_drawPUP(d, t, a, p, s); if (h) holdEnd(d); return hr;
}
static HRESULT WINAPI hkDrawIPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, UINT b, UINT c, const void* i, D3DFORMAT f, const void* v, UINT s) {
    if (skipUi(d)) return D3D_OK;
    bool h = holdBegin(d); HRESULT hr = g_drawIPUP(d, t, a, b, c, i, f, v, s); if (h) holdEnd(d); return hr;
}
// End of a frame: the next draws come before that frame's grading pass again.
static HRESULT WINAPI hkPresent(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) {
    g_afterGrade = false;
    return g_present(d, a, b, w, r);
}
static void patchVt(void** vt, int slot, void* hook, void** orig) {
    DWORD old;
    if (vt[slot] == hook || !VirtualProtect(&vt[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return;
    *orig = vt[slot];
    vt[slot] = hook;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
}
static IDirect3DDevice9* volatile g_dev;   // the device whose vtable is patched (once each: another overlay may chain to us)
static void patchDevice(IDirect3DDevice9* dev, const char* how) {
    void** vt = *(void***)dev;
    g_dev = dev;
    patchVt(vt, 107, (void*)&hkSetPS, (void**)&g_setPS);
    patchVt(vt, 109, (void*)&hkSetPSConst, (void**)&g_setPSConst);
    patchVt(vt, 81, (void*)&hkDrawP, (void**)&g_drawP);
    patchVt(vt, 82, (void*)&hkDrawIP, (void**)&g_drawIP);
    patchVt(vt, 83, (void*)&hkDrawPUP, (void**)&g_drawPUP);
    patchVt(vt, 84, (void*)&hkDrawIPUP, (void**)&g_drawIPUP);
    patchVt(vt, 17, (void*)&hkPresent, (void**)&g_present);
    logf("Direct3D 9 device %p: vtable %p patched (pixel shader, constants, draws, Present; %s)", dev, vt, how);
}
static HRESULT WINAPI hkCreateDevice(IDirect3D9* self, UINT ad, D3DDEVTYPE type, HWND w, DWORD flags,
                                     D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    HRESULT hr = g_d3dCreateDevice(self, ad, type, w, flags, pp, out);
    if (SUCCEEDED(hr) && out && *out) {
        patchDevice(*out, "at CreateDevice");
    } else logf("Direct3D 9 CreateDevice -> 0x%08lX", hr);
    return hr;
}
// The CreateDevice hook can be lost (seen once: something else had put the shared vtable's slot back before the game made
// its device), so the game's own pointers are checked too: renderer [0x92B4C0], +0x2714 IDirect3D9, +0x2710 device (its
// CreateDevice call is at 0x53E8FE). Called from the game's input read and the camera update.
static void checkDevice() {
    static int known = -1;
    static const BYTE kCall[] = {0x8B,0x83,0x14,0x27,0x00,0x00,0x8B,0x10,0x8B,0x52,0x40,0x8D,0xB3,0x10,0x27,0x00,0x00};
    static const BYTE kStore[] = {0xA3,0xC0,0xB4,0x92,0x00};
    __try {
        if (known < 0) {
            BYTE *c = (BYTE*)0x53E8FE, *st = (BYTE*)0x53ADC6;
            known = inExe(c) && inExe(st) && !memcmp(c, kCall, sizeof kCall) && !memcmp(st, kStore, sizeof kStore);
            if (!known) logf("the game's Direct3D 9 pointers not found (different exe?): device only caught through CreateDevice");
        }
        BYTE* ren = known ? *(BYTE**)0x92B4C0 : nullptr;
        IDirect3DDevice9* dev = ren ? *(IDirect3DDevice9**)(ren + 0x2710) : nullptr;
        if (!dev || dev == g_dev) return;
        void** d3d = *(void***)(ren + 0x2714);
        void* slot = d3d ? (*(void***)d3d)[16] : nullptr;
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        if (slot && GetModuleHandleExA(6 /* from address, no reference */, (LPCSTR)slot, &m)) GetModuleFileNameA(m, name, MAX_PATH);
        logf("the CreateDevice hook missed the game's device (IDirect3D9 vtable %p, slot 16 now in %s)", d3d ? *(void**)d3d : nullptr, name);
        patchDevice(dev, "from the game's pointer");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static DWORD WINAPI d3dHookThread(void*) {
    HMODULE m = LoadLibraryA("d3d9.dll");
    typedef IDirect3D9*(WINAPI* Create9Fn)(UINT);
    Create9Fn create = m ? (Create9Fn)GetProcAddress(m, "Direct3DCreate9") : nullptr;
    IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    if (!d3d) { logf("Direct3D 9 not available: F6 won't hold the water texture, UI not hidden"); return 0; }
    patchVt(*(void***)d3d, 16, (void*)&hkCreateDevice, (void**)&g_d3dCreateDevice);
    logf("IDirect3D9 vtable %p: CreateDevice hooked", *(void***)d3d);
    d3d->Release();
    return 0;
}

// ---------------------------------------------------------------- camera state
static Vec3 g_pos;
static float g_yaw, g_pitch, g_roll;    // radians; yaw from +x towards +y, pitch up from the horizontal
static float cappedRoll(float rad) { return (float)(fc::capRoll(rad * 180.0 / 3.14159265358979) * 3.14159265358979 / 180.0); }
static bool g_fr;                       // FreeRotation: the view is g_frame (yaw / pitch / roll are filled in from it)
static fc::Frame g_frame;
static float g_speed;
static float g_gameFocal;               // the game's focal this frame (radians, inferred)
static BYTE* g_mgr;                     // camera manager seen last
static LARGE_INTEGER g_freq, g_last;
static HWND g_hwnd;
static WNDPROC g_origWndProc;
static volatile LONG g_wheel;           // wheel delta since the last frame (WHEEL_DELTA = one notch)
static volatile LONG g_mdx, g_mdy;      // mouse counts from the game's DirectInput mouse since the last frame
static volatile LONG g_diMouse;         // the game made a DirectInput mouse (else the cursor is used for looking)
static POINT g_anchor;
static volatile LONG g_inPlay;          // game mode was "in play" at the last camera update
static volatile DWORD g_lastFrame;      // GetTickCount of the last camera update

// Camera on and the game in play right now: only then are the game's keys / mouse held back. In the pause menu (the
// game pauses itself when minimised) or anywhere the camera update stops, everything goes to the game.
static bool holding() { return g_flying && g_inPlay && GetTickCount() - g_lastFrame < 500; }

// The DustManager (global at RVA 0x17989C) and what hangs off it.
static const DWORD RVA_DUSTMANAGER = 0x17989C;
static const int DM_LEVELPARAMS = 0x18, LP_GAMEMODE = 0x94, DM_OPTIONS = 0x2BC;
static const int MODE_MENU = 0, MODE_INGAME = 2;   // 0 menu, 1 / 3 / 4 editor, 2 in play, 5 pause menu
static BYTE* dustManager() { return *(BYTE**)(g_dustai + RVA_DUSTMANAGER); }
static int rawGameMode() {
    __try {
        BYTE* lp = *(BYTE**)(dustManager() + DM_LEVELPARAMS);
        return lp ? *(int*)(lp + LP_GAMEMODE) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
// Level state [[DustManager+0x74]+4]: 7 = in play, 8 = a message box waiting for a key; the pause menu changes it
// to something else (build 4's run; 3 in the offline test).
static int levelState() {
    __try {
        BYTE* lv = *(BYTE**)(dustManager() + 0x74);
        return lv ? *(int*)(lv + 4) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
// Game mode as the camera sees it: game mode 5 is both the pause menu and a tip / message box waiting for its key
// (LCtrl / Space). The tips keep level state 7 (build 11's run), message boxes have 8, the pause menu neither; so mode
// 5 with level state 7 or 8 counts as play, and F5, the HUD hiding and the UI skip work with a tip up.
static int gameMode() {
    int m = rawGameMode();
    if (m != 5) return m;
    int st = levelState();
    return st == 7 || st == 8 ? MODE_INGAME : m;
}
// The game has stopped itself: a tip (game mode 5) or a message box (level state 8) is waiting for its key. Ending our
// pause can't make it run then, so the Game row says paused and can't be switched.
static bool gameHeld() { return rawGameMode() != MODE_INGAME || levelState() != 7; }

// HUD: the profile's own display flags (DUSTCONF.XML), which live in the developer-option block [DustManager+0x2BC]
// (one int per option) and are read every frame. Hidden = all four 0; the player's values are put back whenever
// the camera is off or the game leaves play (the pause menu can save the profile, which must keep the real values).
static const int kHudOpt[] = {0x2E /*Display InGame Hud*/, 0x2F /*Timeline*/, 0x30 /*Decals*/, 0x01 /*Power Radius*/};
static const int NHUD = sizeof kHudOpt / sizeof *kHudOpt;
static int g_hudSaved[NHUD];
static bool g_hudOff;                   // the flags are 0 now (our doing)
static int* hudFlags() {
    __try {
        return *(int**)(dustManager() + DM_OPTIONS);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static CRITICAL_SECTION g_hudLock;     // the game thread and the HUD guard thread both switch the flags
static void hudApplyLocked(bool off) {
    if (off == g_hudOff) return;
    int* o = hudFlags();
    if (!o) return;
    __try {
        for (int i = 0; i < NHUD; i++) {
            if (off) { g_hudSaved[i] = o[kHudOpt[i]]; o[kHudOpt[i]] = 0; }
            else o[kHudOpt[i]] = g_hudSaved[i];
        }
        g_hudOff = off;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void hudApply(bool off) {
    EnterCriticalSection(&g_hudLock);
    hudApplyLocked(off);
    LeaveCriticalSection(&g_hudLock);
}

static Vec3 gameSight(BYTE* m) {
    Vec3 a = *(Vec3*)(m + MGR_SIGHT), b = *(Vec3*)(m + MGR_SHAKE), c = *(Vec3*)(m + MGR_SIGHTOFS);
    return {a.x + b.x + c.x, a.y + b.y + c.y, a.z + b.z + c.z};
}

static void forward(Vec3& f) {
    float cp = cosf(g_pitch);
    f = {cp * cosf(g_yaw), cp * sinf(g_yaw), sinf(g_pitch)};
}

// The level view (yaw / pitch / roll) as a frame: z up, roll turns up towards the level right (E = +).
static fc::Frame levelFrame() {
    double cp = cos(g_pitch), sp = sin(g_pitch), cy = cos(g_yaw), sy = sin(g_yaw), cr = cos(g_roll), sr = sin(g_roll);
    fc::D3 f = {cp * cy, cp * sy, sp}, rt = {sy, -cy, 0}, up0 = {-sp * cy, -sp * sy, cp};   // up0 = right x forward
    return {f, rt * cr - up0 * sr, up0 * cr + rt * sr};
}
// yaw / pitch / roll from the frame, except within 1 degree of straight up / down (they keep their last values).
static void levelFromFrame() {
    fc::D3 f = g_frame.f;
    double yaw = atan2(f.y, f.x), roll;
    if (!fc::levelRoll(g_frame, {0, 0, 1}, {sin(yaw), -cos(yaw), 0}, 1.0, &roll)) return;
    g_yaw = (float)yaw;
    g_pitch = (float)atan2(f.z, sqrt(f.x * f.x + f.y * f.y));
    g_roll = (float)(roll * 3.14159265358979 / 180.0);
}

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

// Window messages: while flying, key presses (in case the game also reads them from messages), mouse clicks and the
// wheel are held back; the wheel changes the speed (only if the game has no DirectInput mouse, which reports it too).
static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (holding()) {
        switch (msg) {
        case WM_MOUSEWHEEL:
            if (!g_diMouse) InterlockedExchangeAdd(&g_wheel, (short)HIWORD(wp));
            return 0;
        case WM_KEYDOWN: case WM_CHAR: case WM_SYSCHAR:
            if (S.blockKeys) return 0;
            break;
        case WM_SYSKEYDOWN:
            if (S.blockKeys && wp != VK_F4) return 0;   // Alt (slow key) would open the window menu; Alt+F4 still works
            break;
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK:
            if (S.blockMouse) return 0;
            break;
        }
    }
    if (msg == WM_KEYDOWN && (int)wp == fc::K.exit && S.blockKeys && fc::exitKeyHidden()) return 0;
    return CallWindowProcA(g_origWndProc, h, msg, wp, lp);
}
static void wrapWindow(HWND w) {
    if (!w || (w == g_hwnd && (WNDPROC)GetWindowLongA(w, GWL_WNDPROC) == wndProc)) return;
    WNDPROC old = (WNDPROC)SetWindowLongA(w, GWL_WNDPROC, (LONG)(LONG_PTR)wndProc);
    if (!old) return;
    g_hwnd = w;
    g_origWndProc = old;
    logf("game window %p message handler wrapped (was %p)", w, old);
}

// The live values from the settings: at start-up and each time the camera is opened.
static void applySettings() {
    g_iniS = S;
    g_speed = S.speed;
}
static void enterFly(BYTE* m) {
    fc::reloadSettings();
    applySettings();
    g_pos = *(Vec3*)(m + MGR_POS);
    Vec3 s = gameSight(m);
    g_yaw = atan2f(s.y, s.x);
    g_pitch = atan2f(s.z, sqrtf(s.x * s.x + s.y * s.y));
    g_roll = 0;
    g_fr = false;
    InterlockedExchange(&g_mdx, 0); InterlockedExchange(&g_mdy, 0); InterlockedExchange(&g_wheel, 0);
    fc::P.visible = fc::K.panelOnStart != 0;
    logf("camera on: position (%.1f %.1f %.1f), sight (%.3f %.3f %.3f) = yaw %.1f pitch %.1f, game focal %.3f",
         g_pos.x, g_pos.y, g_pos.z, s.x, s.y, s.z, g_yaw * 57.29578f, g_pitch * 57.29578f, g_gameFocal);
    InterlockedExchange(&g_flying, 1);
    // Called only in play (the Open key is read only there), as the Pause key is, so F6's pause can go on here too.
    if (fc::K.pauseOnOpen) setPause(true, "camera on, PauseOnOpen=1");
}
static DWORD g_lastHandOver;            // GetTickCount of the camera manager's last hand-over
static void leaveFly(const char* why, bool levelGone = false) {
    InterlockedExchange(&g_flying, 0);
    InterlockedExchange(&g_uiHide, 0);
    hudApply(false);
    if (levelGone) { freezeTime(false); g_paused = false; }
    else {
        setPause(false, "camera off", gameMode() == MODE_INGAME);
        // A cutscene camera asked for view 0 while we held it: give it back (with the manager in charge, its own
        // hand-over does that next frame).
        if (GetTickCount() - g_lastHandOver > 100 && g_lastReqObj && g_realMatrixSet) {
            g_realMatrixSet(0, g_lastReqObj);
            if (g_haveReqFocal) g_realFocalSet(0, g_lastReqFocal);
            logf("view 0 handed back to camera object %p", g_lastReqObj);
        }
    }
    logf("camera off (%s) at (%.1f %.1f %.1f)", why, g_pos.x, g_pos.y, g_pos.z);
}

// Game mode changes, seen by either driver (the camera update or the input poll). The camera stays on through the
// pause menu (the view stays where it is). With our pause on: entering the pause menu puts the time factor back (the
// menu has to run; the game pauses the world itself), and back in play the world pause and time factor 0 are applied
// again (the game's resume ends every world pause, ours included). Back in the main menu the camera goes off.
static int trackMode() {
    int mode = gameMode();
    static int lastMode = -100, lastState = -100;
    int st = levelState();
    if (st != lastState) {   // 7 = in play; message boxes and the like are other values (logged to learn them)
        logf("level state %d -> %d (game mode %d, camera %s)", lastState, st, rawGameMode(), g_flying ? "on" : "off");
        lastState = st;
    }
    static int lastHeld = -1;
    int held = mode == MODE_INGAME && gameHeld();
    if (held != lastHeld) {
        if (held || lastHeld == 1) logf("game %s (game mode %d, level state %d)", held ? "stopped by its own tip / message box: Game row off" : "no longer stopped by a tip / message box", rawGameMode(), st);
        lastHeld = held;
    }
    if (mode == lastMode) return mode;
    if (g_flying) logf("game mode %d -> %d", lastMode, mode);
    int was = lastMode;
    lastMode = mode;
    if (g_paused) {
        if (mode == MODE_INGAME) {
            g_pauseApply(0, 0);
            freezeTime(true);
            logf("world paused again (back in play)");
        } else if (was == MODE_INGAME) freezeTime(false);
    }
    if (g_flying && mode == MODE_MENU) leaveFly("main menu", true);
    return mode;
}

static void flyFrame(float dt, const RECT& rc, const fc::Controls& in) {
    const float rad = 3.14159265f / 180.0f;
    // look: mouse (DirectInput counts, or the cursor's offset from the window centre)
    float dx, dy;
    if (g_diMouse) {
        dx = (float)InterlockedExchange(&g_mdx, 0);
        dy = (float)InterlockedExchange(&g_mdy, 0);
    } else {
        g_anchor = {(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
        POINT c; GetCursorPos(&c);
        dx = (float)(c.x - g_anchor.x); dy = (float)(c.y - g_anchor.y);
        SetCursorPos(g_anchor.x, g_anchor.y);
    }
    static bool lookSeen;
    if (!lookSeen && (dx != 0 || dy != 0)) { lookSeen = true; logf("first mouse look input (%.0f, %.0f)", dx, dy); }
    bool hold = _stricmp(fc::K.mouseLook, "hold") == 0;
    if (hold && !down(VK_RBUTTON)) dx = dy = 0;
    fc::Look mouse = fc::mouseLook(dx, dy);
    float right = mouse.right + in.lookRight * dt, up = mouse.up + in.lookUp * dt, roll = in.roll * dt;   // degrees
    if (!fc::K.freeRotation) {   // level mode: roll within 90 degrees, also just after free rotation
        g_roll = cappedRoll(g_roll);
        g_fr = false;
    }
    else if (!g_fr) { g_frame = levelFrame(); g_fr = true; }
    if (g_fr) {   // FreeRotation: about the camera's own axes (degrees: right, up, up towards right)
        g_frame.look(right, up, roll);
        levelFromFrame();
        right = up = roll = 0;
    }
    g_yaw -= right * rad;
    g_pitch += up * rad;
    const float lim = 89.5f * rad;
    if (!g_fr) {
        if (g_pitch > lim) g_pitch = lim;
        if (g_pitch < -lim) g_pitch = -lim;
        g_roll = cappedRoll(g_roll + roll * rad);
    }
    g_yaw = fmodf(g_yaw, 2 * 3.14159265f);
    if (in.zoom) S.fov = fc::zoom(S.fov > 0 ? S.fov : g_gameFocal / rad, in.zoom * dt);
    // speed: wheel
    LONG w = InterlockedExchange(&g_wheel, 0);
    if (w) {
        g_speed = fc::wheelSpeed(g_speed, (float)w / WHEEL_DELTA, fc::K.wheelStep);
        fc::panelRedraw();
    }
    // move
    float f = in.fwd, r = in.right, u = in.up;
    if (f == 0 && r == 0 && u == 0) return;
    static bool moveSeen;
    if (!moveSeen) { moveSeen = true; logf("first move key (forward %.0f, right %.0f, up %.0f)", f, r, u); }
    float v = g_speed * in.speed * dt;
    if (g_fr) {   // up along the screen's up
        fc::D3 d = g_frame.f * f + g_frame.r * r + g_frame.u * u;
        g_pos.x += (float)d.x * v; g_pos.y += (float)d.y * v; g_pos.z += (float)d.z * v;
        return;
    }
    Vec3 fw; forward(fw);
    Vec3 rt = {sinf(g_yaw), -cosf(g_yaw), 0};                     // forward x up (z up)
    g_pos.x += (fw.x * f + rt.x * r) * v;
    g_pos.y += (fw.y * f + rt.y * r) * v;
    g_pos.z += (fw.z * f + u) * v;
}

// The game's hand-over, with our view: the same calls in the same order (dustai 0x10118BD0). It has to replace the
// game's rather than follow it, because CAM_ViewMatrixSet takes the view from the camera object at that moment
// (build 1 wrote after it, and nothing moved). Returns false (game's hand-over runs instead) if anything is missing.
static bool ownHandOver(BYTE* m) {
    void* obj = *(void**)(m + MGR_CAMOBJ);
    if (!obj) return false;
    void** vt = *(void***)obj;
    RectSetFn rectSet = (RectSetFn)engineFn(CAM_VIEWRECTSET);
    FlagsSetFn flagsSet = (FlagsSetFn)engineFn(CAM_VIEWFLAGSSET);
    MatrixSetFn matrixSet = matrixSetFn();
    FocalSetFn focalSet = focalSetFn();
    if (!inExe(vt[SLOT_SETPOS]) || !inExe(vt[SLOT_SETSIGHT]) || !rectSet || !flagsSet || !matrixSet || !focalSet) {
        static bool logged;
        if (!logged) {
            logged = true;
            logf("camera object %p: slots %p %p, engine calls %p %p %p %p; something outside the exe, game's view kept",
                 obj, vt[SLOT_SETPOS], vt[SLOT_SETSIGHT], rectSet, flagsSet, matrixSet, focalSet);
        }
        return false;
    }
    fc::Frame v = g_fr ? g_frame : levelFrame();
    Vec3 fw = {(float)v.f.x, (float)v.f.y, (float)v.f.z}, up = {(float)v.u.x, (float)v.u.y, (float)v.u.z};
    ((SetPosFn)vt[SLOT_SETPOS])(obj, nullptr, &g_pos);
    ((SetSightFn)vt[SLOT_SETSIGHT])(obj, nullptr, &fw, &up);
    rectSet(0, 0.0f, 0.0f, 1.0f, 1.0f);
    flagsSet(0, 0, 0x80);
    matrixSet(0, obj);
    focalSet(0, S.fov > 0 ? S.fov * 3.14159265f / 180.0f : *(float*)(m + MGR_FOCAL));
    flagsSet(1, 0x80, 0);
    static bool once;
    if (!once) {
        once = true;
        const Vec3* p = inExe(vt[SLOT_GETPOS]) ? ((GetPosFn)vt[SLOT_GETPOS])(obj, nullptr) : nullptr;
        if (p) logf("own hand-over: camera object %p reports position (%.1f %.1f %.1f), we set (%.1f %.1f %.1f)", obj,
                    p->x, p->y, p->z, g_pos.x, g_pos.y, g_pos.z);
        else logf("own hand-over: camera object %p (position slot outside the exe, not read back)", obj);
    }
    return true;
}

// ---------------------------------------------------------------- settings panel
enum { R_SPEED, R_LOOK, R_FOV, R_ROLL, R_FREE, R_PAUSE, NROWS };
static const wchar_t* kRowName[NROWS] = {L"Speed", fc::LOOK_ROW, L"Field of view", L"Roll", L"Free rotation", fc::PAUSE_ROW};
static const wchar_t* kRowCat[NROWS] = {L"Camera", L"Camera", L"Camera", L"Camera", L"Camera", L"Camera"};
static bool rowEdited(int i) {   // the value isn't the starting one (what R gives); fov 0 in the file = the game's own
    float gameFov = g_gameFocal * 57.29578f;
    switch (i) {
    case R_SPEED: return fc::differs(g_speed, g_iniS.speed);
    case R_FOV: return fc::differs(S.fov > 0 ? S.fov : gameFov, g_iniS.fov > 0 ? g_iniS.fov : gameFov);
    case R_ROLL: return fc::rolled(remainderf(g_roll * 57.29578f, 360));
    case R_FREE: return fc::freeEdited();
    }
    return false;
}
static void rowText(int i, wchar_t* v, int n) {
    switch (i) {
    case R_SPEED: swprintf(v, n, L"%.2f", g_speed); break;
    case R_FOV: swprintf(v, n, L"%.1f\u00b0", S.fov > 0 ? S.fov : g_gameFocal * 57.29578f); break;
    case R_ROLL: swprintf(v, n, L"%.1f\u00b0", fc::shownRoll(remainderf(g_roll * 57.29578f, 360))); break;
    case R_FREE: swprintf(v, n, L"%ls", fc::K.freeRotation ? L"On" : L"Off"); break;
    }
}
static void rowChange(int i, int dir, float k) {   // k: steps (1, 5 or 0.2)
    switch (i) {
    case R_SPEED: g_speed *= powf(fc::K.wheelStep, dir * k); break;
    case R_FOV: {
        float f = (S.fov > 0 ? S.fov : g_gameFocal * 57.29578f) + dir * k;
        S.fov = f < 1 ? 1 : f > 179 ? 179 : f;   // a projection needs 0 < fov < 180
        break;
    }
    case R_ROLL:
        if (g_fr) { g_frame.look(0, 0, dir * k); levelFromFrame(); }
        else g_roll = cappedRoll(g_roll + dir * k / 57.29578f);
        break;
    case R_FREE: fc::K.freeRotation = !fc::K.freeRotation; break;
    }
}
static void rowReset(int i) {
    switch (i) {
    case R_SPEED: g_speed = g_iniS.speed; break;
    case R_FOV: S.fov = g_iniS.fov; break;
    case R_ROLL: g_roll = 0; g_fr = false; break;   // free: the frame is built again with no roll
    case R_FREE: fc::readSharedNow(&fc::K.freeRotation); break;
    }
}
static void viewInfo(fc::ViewInfo& v) {
    v.x = g_pos.x; v.y = g_pos.y; v.z = g_pos.z;
    v.heading = -g_yaw * 57.29578f;   // g_yaw grows to the left
    v.pitch = g_pitch * 57.29578f;
}
static bool isPaused() { return g_paused || gameHeld(); }
static void togglePause() { if (!gameHeld()) setPause(!g_paused, "panel"); }
static bool rowOff(int i) { return i == R_PAUSE && gameHeld(); }
static void panelInit() {
    fc::PanelDef& d = fc::P.def;
    d.game = L"From Dust";
    d.rows = NROWS; d.rowName = kRowName; d.rowCat = kRowCat;
    d.text = rowText; d.change = rowChange; d.reset = rowReset; d.edited = rowEdited;
    d.view = viewInfo; d.paused = isPaused; d.pauseRow = R_PAUSE; d.lookRow = R_LOOK;
    d.off = rowOff;
    if (g_pauseApply) d.togglePause = togglePause;
}

// ---------------------------------------------------------------- the hook
static void cameraFrame(BYTE* m) {
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    float dt = g_last.QuadPart ? (float)(now.QuadPart - g_last.QuadPart) / (float)g_freq.QuadPart : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    g_last = now;
    g_gameFocal = *(float*)(m + MGR_FOCAL);

    if (m != g_mgr) {
        if (g_mgr) logf("camera manager %p -> %p (level change?)", g_mgr, m);
        else logf("camera manager %p: first update seen", m);
        g_mgr = m;
        if (g_flying) leaveFly("new camera manager");
    }
    // Game mode: our keys, movement, panel and input blocking only in play (mode 2). In the pause menu the view
    // stays where it is and everything goes to the game.
    int mode = trackMode();
    bool inPlay = mode == MODE_INGAME;
    if (inPlay && !g_inPlay) { InterlockedExchange(&g_mdx, 0); InterlockedExchange(&g_mdy, 0); InterlockedExchange(&g_wheel, 0); }
    InterlockedExchange(&g_inPlay, inPlay ? 1 : 0);
    g_lastFrame = GetTickCount();

    RECT rc;
    bool focused = gameFocused(&rc);
    if (focused) wrapWindow(GetForegroundWindow());
    bool keys = focused && inPlay;
    fc::Controls in = fc::controls(g_flying && inPlay, keys);   // in the pause menu the controller is the game's
    if (in.open) { if (g_flying) leaveFly("Open key"); else enterFly(m); }
    if (in.exit && g_flying) leaveFly("Exit key");
    if (in.pause && g_flying && !gameHeld()) setPause(!g_paused, "Pause key");
    if (g_flying && keys) {
        flyFrame(dt, rc, in);
        fc::panelPoll(in);
    }
    hudApply(g_flying && inPlay);
    InterlockedExchange(&g_uiHide, g_flying && inPlay ? 1 : 0);
    fc::panelUpdate(g_hwnd, g_flying && inPlay);
}

// Replaces the call to the game's hand-over: our keys first, then our hand-over while flying, else the game's.
static DWORD g_gameThread;
static void* g_mgrVt;                   // the camera manager's vtable, to check g_mgr is still one
static void __fastcall hookHandOver(BYTE* m, void* edx, float dt) {
    bool own = false;
    g_gameThread = GetCurrentThreadId();
    g_mgrVt = *(void**)m;
    g_lastHandOver = GetTickCount();
    checkDevice();
    __try {
        wrapViewCalls();
        cameraFrame(m);
        g_mgrForWrap = g_mgr;
        own = g_flying && ownHandOver(m);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n;
        if (n++ < 10) logf("exception 0x%08X in the camera hook", GetExceptionCode());
        own = false;
    }
    if (!own) g_origHandOver(m, edx, dt);
}

// Second driver: whenever the camera manager has stopped handing over in play (our pause froze it, a message box
// froze the level, or a cutscene's camera is in charge), the game's per-frame keyboard / mouse read runs the camera
// instead (same thread only), and reads F5 there, so the camera can be switched on then too.
static void inputFrame() {
    checkDevice();
    if (!g_mgr || GetCurrentThreadId() != g_gameThread) return;
    DWORD now = GetTickCount();
    if (now - g_lastHandOver < 100) return;
    static LARGE_INTEGER last;
    LARGE_INTEGER q; QueryPerformanceCounter(&q);
    if (last.QuadPart && q.QuadPart - last.QuadPart < g_freq.QuadPart / 500) return;   // once per poll round (2 ms)
    last = q;
    // Pause menu (or anything else that isn't play): the camera stays on and the view stays put; nothing to drive.
    int mode = trackMode();
    if (mode != MODE_INGAME) return;
    __try {
        if (*(void**)g_mgr != g_mgrVt) return;   // the manager is gone (level unloading)
        static bool logged;
        if (g_flying && !logged) { logged = true; logf("camera manager not handing over (paused / message box / cutscene): camera run from the input poll"); }
        cameraFrame(g_mgr);
        if (g_flying) ownHandOver(g_mgr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n;
        if (n++ < 10) logf("exception 0x%08X in the camera's input-poll frame", GetExceptionCode());
    }
}
static bool installHook(HMODULE mod) {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((BYTE*)mod + ((IMAGE_DOS_HEADER*)mod)->e_lfanew);
    BYTE* base = (BYTE*)mod;
    BYTE* site = findPattern(base, nt->OptionalHeader.SizeOfImage, kCallSite, sizeof kCallSite / sizeof *kCallSite);
    if (!site || site == (BYTE*)-1) {
        logf("%s at %p: camera hand-over call %s; camera not available (different game version?)", kDustAi, base,
             site ? "found more than once" : "not found");
        return false;
    }
    BYTE* call = site + 10;
    BYTE* target = call + 5 + *(LONG*)(call + 1);
    if (target - base != (LONG)RVA_HANDOVER || memcmp(target, kHandOverStart, sizeof kHandOverStart) != 0) {
        logf("%s at %p: hand-over call at RVA %X goes to RVA %X, not %X as expected; camera not available", kDustAi,
             base, (unsigned)(call - base), (unsigned)(target - base), RVA_HANDOVER);
        return false;
    }
    g_dustai = base;
    g_origHandOver = (HandOverFn)target;
    LONG rel = (LONG)((BYTE*)&hookHandOver - (call + 5));
    DWORD old;
    if (!VirtualProtect(call + 1, 4, PAGE_EXECUTE_READWRITE, &old)) { logf("VirtualProtect failed (%lu)", GetLastError()); return false; }
    InterlockedExchange((LONG*)(call + 1), rel);
    VirtualProtect(call + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, 5);
    logf("%s at %p: camera hand-over call at RVA %X now goes to the camera hook (game's hand-over %p)", kDustAi, base,
         (unsigned)(call - base), target);
    return true;
}

static DWORD WINAPI watcher(void*) {
    for (int i = 0;; i++) {
        HMODULE m = GetModuleHandleA(kDustAi);
        if (m) {
            if (!installHook(m)) return 0;
            // HUD guard: if the camera update stops (screens where the game doesn't run it) or the game leaves
            // play, put the player's HUD flags back even though the game thread no longer comes by.
            for (;;) {
                Sleep(100);
                if (g_hudOff && (GetTickCount() - g_lastFrame > 250 || gameMode() != MODE_INGAME)) {
                    hudApply(false);
                    logf("HUD flags put back (camera update stopped or game not in play)");
                }
            }
        }
        if (HMODULE o = GetModuleHandleA("dustai.win32o.f.dll")) {
            logf("the game loaded dustai.win32o.f.dll (%p), not %s: camera not available", o, kDustAi);
            return 0;
        }
        if (i == 240) logf("still waiting for %s after a minute", kDustAi);
        Sleep(250);
    }
}

// ---------------------------------------------------------------- DirectInput pass-through + keyboard / mouse filter
static const GUID kSysKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
static const GUID kSysMouse = {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
struct DIOBJDATA { DWORD dwOfs, dwData, dwTimeStamp, dwSequence; UINT_PTR uAppData; };
typedef HRESULT(WINAPI* DI8CreateFn)(HINSTANCE, DWORD, REFIID, LPVOID*, void*);
typedef HRESULT(WINAPI* CreateDeviceFn)(void*, REFGUID, void**, void*);
typedef HRESULT(WINAPI* GetStateFn)(void*, DWORD, void*);
typedef HRESULT(WINAPI* GetDataFn)(void*, DWORD, DIOBJDATA*, DWORD*, DWORD);

// DirectInput checks its objects' vtable pointers, so the slots are patched in place in dinput8's own (shared)
// vtables and the filters act only on the devices made for the game.
static CreateDeviceFn g_realCreateDevice;
static GetStateFn g_realGetState;
static GetDataFn g_realGetData;
static void* volatile g_kbDev[4];
static void* volatile g_mouseDev[4];

static bool patchSlot(void** slot, void* fn) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}
static bool isIn(void* const volatile* list, void* dev) {
    for (int i = 0; i < 4; i++) if (list[i] && list[i] == dev) return true;
    return false;
}
static DWORD openScan() { return MapVirtualKeyA(fc::K.open, 0 /*MAPVK_VK_TO_VSC*/); }
static DWORD exitScan() { return MapVirtualKeyA(fc::K.exit, 0); }

static HRESULT WINAPI devGetState(void* self, DWORD cb, void* data) {
    HRESULT hr = g_realGetState(self, cb, data);
    if (isIn(g_kbDev, self) || isIn(g_mouseDev, self)) inputFrame();
    if (FAILED(hr) || !data) return hr;
    if (isIn(g_kbDev, self)) {
        if (holding() && S.blockKeys) memset(data, 0, cb);
        else if (cb >= 256) {
            DWORD s = openScan(), e = exitScan();
            if (s < cb) ((BYTE*)data)[s] = 0;
            if (S.blockKeys && e < cb && fc::exitKeyHidden()) ((BYTE*)data)[e] = 0;
        }
    } else if (isIn(g_mouseDev, self) && cb >= 12) {
        static bool logged;
        if (!logged) { logged = true; logf("game reads its mouse with GetDeviceState (%lu bytes)", cb); }
        if (holding()) {
            LONG* l = (LONG*)data;   // DIMOUSESTATE: relative x, y, wheel
            InterlockedExchangeAdd(&g_mdx, l[0]);
            InterlockedExchangeAdd(&g_mdy, l[1]);
            InterlockedExchangeAdd(&g_wheel, l[2]);
            if (S.blockMouse) memset(data, 0, cb);
        }
    }
    return hr;
}

static HRESULT WINAPI devGetData(void* self, DWORD cb, DIOBJDATA* rg, DWORD* inOut, DWORD flags) {
    HRESULT hr = g_realGetData(self, cb, rg, inOut, flags);
    if (isIn(g_kbDev, self) || isIn(g_mouseDev, self)) inputFrame();
    if (FAILED(hr) || !rg || !inOut || cb < 8) return hr;
    bool kb = isIn(g_kbDev, self), mouse = !kb && isIn(g_mouseDev, self);
    if (!kb && !mouse) return hr;
    if (mouse) {
        static bool logged;
        if (!logged) { logged = true; logf("game reads its mouse with GetDeviceData"); }
    }
    DWORD ts = openScan(), es = exitScan(), n = *inOut, kept = 0;
    bool hideExit = kb && S.blockKeys && fc::exitKeyHidden();
    for (DWORD i = 0; i < n; i++) {
        DIOBJDATA* e = (DIOBJDATA*)((char*)rg + i * cb);
        bool drop = false;
        if (kb) {
            bool press = (e->dwData & 0x80) != 0;
            drop = e->dwOfs == ts || (holding() && S.blockKeys && press) || (hideExit && press && e->dwOfs == es);   // releases pass so nothing sticks
        } else if (holding()) {
            if (e->dwOfs == 0) InterlockedExchangeAdd(&g_mdx, (LONG)e->dwData);
            else if (e->dwOfs == 4) InterlockedExchangeAdd(&g_mdy, (LONG)e->dwData);
            else if (e->dwOfs == 8) InterlockedExchangeAdd(&g_wheel, (LONG)e->dwData);
            bool release = e->dwOfs >= 12 && !(e->dwData & 0x80);
            drop = S.blockMouse && !release;
        }
        if (drop) continue;
        if (kept != i) memmove((char*)rg + kept * cb, e, cb);
        kept++;
    }
    *inOut = kept;
    return hr;
}

static HRESULT WINAPI diCreateDevice(void* self, REFGUID guid, void** dev, void* outer) {
    HRESULT hr = g_realCreateDevice(self, guid, dev, outer);
    bool kb = IsEqualGUID(guid, kSysKeyboard), mouse = IsEqualGUID(guid, kSysMouse);
    if (SUCCEEDED(hr) && dev && *dev && (kb || mouse)) {
        void* volatile* list = kb ? g_kbDev : g_mouseDev;
        for (int i = 0; i < 4; i++) if (!list[i]) { list[i] = *dev; break; }
        if (mouse) InterlockedExchange(&g_diMouse, 1);
        void** vt = *(void***)*dev;
        if (vt[9] != (void*)&devGetState) {
            g_realGetState = (GetStateFn)vt[9];
            g_realGetData = (GetDataFn)vt[10];
            bool ok = patchSlot(&vt[9], (void*)&devGetState) && patchSlot(&vt[10], (void*)&devGetData);
            logf("device vtable %p patched in place: %s", vt, ok ? "ok" : "FAILED");
        }
        logf("DirectInput %s device %p created (filter on)", kb ? "keyboard" : "mouse", *dev);
    } else {
        logf("DirectInput CreateDevice {%08lX-...}: hr=0x%08lX", guid.Data1, hr);
    }
    return hr;
}

static HMODULE g_real;
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, void* outer) {
    if (!g_real) g_real = fc::loadOriginal("dinput8");   // Windows' copy, or dinput8.orig.dll (another mod's)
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
        fc::openLog("FromDust");
        QueryPerformanceFrequency(&g_freq);
        InitializeCriticalSection(&g_hudLock);
        logf("---- viewpoint-freecam " FC_VERSION_TEXT ", FromDust dinput8.dll build %d loaded (common code v%d)", BUILD, FC_COMMON_VERSION);
        HMODULE exe = GetModuleHandleA(nullptr);
        IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((BYTE*)exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew);
        g_exeLo = (BYTE*)exe; g_exeHi = (BYTE*)exe + nt->OptionalHeader.SizeOfImage;
        findPause();
        fc::loadSettings("FromDust", "From Dust", kSettings, sizeof kSettings / sizeof *kSettings);
        applySettings();
        fc::pad::hookImports();
        fc::pad::start();
        panelInit();
        CreateThread(nullptr, 0, watcher, nullptr, 0, nullptr);
        CreateThread(nullptr, 0, d3dHookThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
