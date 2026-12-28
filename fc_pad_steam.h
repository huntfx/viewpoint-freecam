// Shared free-camera code: holds the controller back from games that read it through Steam Input (ISteamInput, or the
// older ISteamController) instead of XInput. Included by fc_pad.h; 64-bit games only.
//
// The game asks Steam for "actions" (buttons as on / off, sticks and triggers as x / y), not for a controller's state.
// Every interface version is one class in Steam's client DLL, so replacing two functions in its vtable catches every
// caller. Where the two sit differs per version; the game's own steam_api64.dll knows: its plain C exports of the same
// name do nothing but call them, so the place is read out of those.
#pragma once
#ifdef _WIN64
#include <windows.h>
#include <stdio.h>
#include "fc_log.h"

namespace fc { namespace pad {
inline bool holding();   // fc_pad.h

namespace steam {

struct Digital { bool on, active; };
#pragma pack(push, 1)
struct Analog { int mode; float x, y; bool active; };
#pragma pack(pop)
// Member functions returning a struct: the result's address comes second.
typedef Digital* (*DigitalFn)(void* self, Digital* out, ULONGLONG controller, ULONGLONG action);
typedef Analog* (*AnalogFn)(void* self, Analog* out, ULONGLONG controller, ULONGLONG action);

struct Interface { const char* name; bool done; void** vt; DigitalFn digital; AnalogFn analog; };
inline Interface g_if[2] = {{"Input"}, {"Controller"}};
inline volatile LONG g_gameReads;   // the game has asked for an action since the functions were replaced

// What is still held from while the camera was on stays hidden until it is let go: an action is given to the game again
// once it was seen at rest after the last time the camera was on.
struct Action { ULONGLONG controller, id; bool analog; LONG restedAfter; };
inline Action g_actions[256];
inline int g_count;
inline LONG g_times;                // how often the camera has gone on
inline SRWLOCK g_lock = SRWLOCK_INIT;

inline bool hidden(ULONGLONG controller, ULONGLONG id, bool analog, bool atRest) {
    if (!InterlockedExchange(&g_gameReads, 1)) logf("controller: the game reads it through Steam Input: held back from it while flying");
    if (holding()) return true;
    AcquireSRWLockExclusive(&g_lock);
    Action* a = nullptr;
    for (int i = 0; i < g_count && !a; i++)
        if (g_actions[i].id == id && g_actions[i].controller == controller && g_actions[i].analog == analog) a = &g_actions[i];
    if (!a && g_count < 256) { a = &g_actions[g_count++]; *a = {controller, id, analog, 0}; }
    if (a && atRest) a->restedAfter = g_times;
    bool hide = a && a->restedAfter != g_times;
    ReleaseSRWLockExclusive(&g_lock);
    return hide;
}
template <int I> Digital* hookDigital(void* self, Digital* out, ULONGLONG controller, ULONGLONG action) {
    Digital* r = g_if[I].digital(self, out, controller, action);
    if (hidden(controller, action, false, !r->on)) r->on = false;
    return r;
}
template <int I> Analog* hookAnalog(void* self, Analog* out, ULONGLONG controller, ULONGLONG action) {
    Analog* r = g_if[I].analog(self, out, controller, action);
    if (hidden(controller, action, true, r->x * r->x + r->y * r->y < 0.06f)) r->x = r->y = 0;
    return r;
}

// The vtable slot a plain C export calls: its first "call [register + n]". -1 if it looks different.
inline int slotOf(const BYTE* p) {
    for (int i = 0; p && i < 40; i++) {
        if (p[i] != 0xFF) continue;
        int n = p[i + 1] == 0x50 ? p[i + 2] : p[i + 1] == 0x90 ? *(const int*)(p + i + 2) : -1;
        return n > 0 && n < 0x400 && n % 8 == 0 ? n / 8 : -1;
    }
    return -1;
}
inline bool replace(void** at, void* fn) {
    DWORD old;
    if (!VirtualProtect(at, sizeof *at, PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(at, fn);
    VirtualProtect(at, sizeof *at, old, &old);
    return true;
}

template <int I> void hookOne(HMODULE api) {
    Interface& f = g_if[I];
    if (f.done) return;
    char name[80];
    typedef void* (*GetFn)();
    GetFn get = nullptr;
    int version = 0;
    while (!get && ++version < 30) { sprintf_s(name, "SteamAPI_Steam%s_v%03d", f.name, version); get = (GetFn)GetProcAddress(api, name); }
    if (!get) { f.done = true; return; }   // an SDK too old for this (or without it)
    sprintf_s(name, "SteamAPI_ISteam%s_GetDigitalActionData", f.name);
    int d = slotOf((const BYTE*)GetProcAddress(api, name));
    sprintf_s(name, "SteamAPI_ISteam%s_GetAnalogActionData", f.name);
    int a = slotOf((const BYTE*)GetProcAddress(api, name));
    void* obj = d > 0 && a > 0 ? get() : nullptr;
    if (!obj) { logf("controller: Steam %s v%03d not hooked (slots %d, %d)", f.name, version, d, a); f.done = d <= 0 || a <= 0; return; }
    f.done = true;
    f.vt = *(void***)obj;
    if (I == 1 && f.vt == g_if[0].vt) return;
    f.digital = (DigitalFn)f.vt[d];
    f.analog = (AnalogFn)f.vt[a];
    bool ok = replace(&f.vt[d], (void*)&hookDigital<I>) && replace(&f.vt[a], (void*)&hookAnalog<I>);
    logf("controller: Steam %s v%03d (functions %d and %d) %s", f.name, version, d, a, ok ? "hooked" : "NOT hooked");
}

// The camera goes on (game thread: Steam's interface functions are the game's to call there).
inline void cameraOn() {
    AcquireSRWLockExclusive(&g_lock);
    g_times++;
    ReleaseSRWLockExclusive(&g_lock);
    HMODULE api = GetModuleHandleA("steam_api64.dll");
    typedef int (*UserFn)();
    UserFn user = api ? (UserFn)GetProcAddress(api, "SteamAPI_GetHSteamUser") : nullptr;
    __try {
        if (!user || !user()) return;   // not running through Steam (yet)
        hookOne<0>(api);
        hookOne<1>(api);
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("controller: exception 0x%08lx while hooking Steam Input", GetExceptionCode()); }
}

}}}  // namespace fc::pad::steam
#endif
