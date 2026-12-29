// Shared free-camera code: controllers. Reads them, and holds them back from the game while the camera is on.
// Header-only; 32- and 64-bit. What the buttons do is in fc_controls.h.
//
// Holding back: hookImports points the XInput imports of the game (its exe and the DLLs in its folder) at functions
// here, and does the same for games that look XInput up while running (GetProcAddress). While the camera is on the game
// sees a connected controller with nothing pressed; afterwards whatever is still held stays hidden until it is let go,
// so the button that closed the camera does nothing in the game.
//   - It is done at the game's end because other programs sit further along: Steam's overlay patches the start of
//     XInputGetState in the loaded DLL and answers without going on, so a filter inside a stand-in DLL isn't reached.
//   - Others replace the import itself (Epic's overlay does). So it is looked at again every second and whenever the
//     camera goes on: ours goes back in front, and calls what it found there.
// Games that read controllers through Steam Input's own interface are held back in fc_pad_steam.h, Unreal games inside
// the engine (fc_pad_unreal.h), whatever they read them through. Other ways (Sony's library) aren't covered.
//
// Reading, whatever the game itself supports:
//   - XInput, all four slots, through the function the game would have called: Xbox controllers, most others in their
//     "X" mode, and any controller Steam Input turns into an Xbox one.
//   - Only while XInput has none: Xbox controllers asked for at Windows' driver. In games that use Steam Input themselves
//     (No Man's Sky) Steam's overlay answers XInput with "nothing connected".
//   - Only while neither has one: DualShock 4 / DualSense read directly (HID, USB or Bluetooth).
//     With more than one of these, the same controller would count twice.
//
// Use: hookImports from DllMain, start once the settings are loaded; fc::controls does the rest.
#pragma once
#include "fc_settings.h"
#include "fc_import.h"
#include "fc_pad_steam.h"
#include <math.h>
#include <hidsdi.h>
#include <cfgmgr32.h>
#include <psapi.h>
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "cfgmgr32.lib")

namespace fc { namespace pad {

// ------------------------------------------------------------------ XInput (own declarations: no xinput.h needed)
struct XGamepad { WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
struct XState { DWORD packet; XGamepad pad; };
typedef DWORD(WINAPI* XGetStateFn)(DWORD slot, XState* s);
typedef DWORD(WINAPI* XGetKeystrokeFn)(DWORD slot, DWORD reserved, void* key);
constexpr DWORD kXSlots = 4, kXEmpty = 4306;   // ERROR_EMPTY: no keystroke waiting

typedef FARPROC(WINAPI* GetProcFn)(HMODULE mod, LPCSTR name);

// A function that is replaced: XInput's own, and what the game would have called (another program's, if one is in front).
template <class Fn> struct Call { Fn real, next; };
inline Call<XGetStateFn> g_xGet, g_xGetEx;
inline Call<XGetKeystrokeFn> g_xKey;
inline Call<GetProcFn> g_getProc;
inline volatile LONG g_gameReads;        // the game has asked for a controller's state through us
inline volatile LONG g_holding;          // the camera is on...
inline volatile LONG g_heldAt;           // ...as of this GetTickCount

// Lapses by itself: a camera whose frames stop coming (level change, a menu it doesn't run in) gives the controller back.
inline bool holding() { return g_holding && GetTickCount() - (DWORD)g_heldAt < 250; }

// Just closed: true until every button was seen let go, so the press that closed the camera can still be kept from a
// game that hears of it a moment later. Lapses like holding().
inline volatile LONG g_rested = 1;
inline volatile LONG g_frameAt;          // the last frame, camera on or off
inline bool settling() {
    DWORD now = GetTickCount();
    if (g_holding || !g_heldAt || now - (DWORD)g_frameAt >= 250) return false;
    return !g_rested || now - (DWORD)g_heldAt < 100;
}

// Set by a file that holds the controller back inside the game's engine (fc_pad_unreal.h): called when the camera goes
// on, instead of looking for Steam Input.
inline void (*g_engineCameraOn)();

// What the game was given for each slot, and what is still hidden after the camera went off. Bits: the buttons, then
// one for each trigger and stick.
constexpr DWORD kHideLT = 0x10000, kHideRT = 0x20000, kHideL = 0x40000, kHideR = 0x80000;
struct Held { DWORD hidden; XGamepad last; DWORD packet; };
inline Held g_held[kXSlots];
inline SRWLOCK g_heldLock = SRWLOCK_INIT;

inline DWORD inUse(const XGamepad& g) {
    auto far_ = [](SHORT a, SHORT b) { return (double)a * a + (double)b * b > 8000.0 * 8000.0; };
    return g.buttons | (g.lt > 30 ? kHideLT : 0) | (g.rt > 30 ? kHideRT : 0) | (far_(g.lx, g.ly) ? kHideL : 0) |
           (far_(g.rx, g.ry) ? kHideR : 0);
}

// Changes a state on its way to the game. The packet number is ours: it has to change when what we hand out changes,
// or a game that only looks at new packets would miss the release.
inline void filter(DWORD slot, XState* s) {
    if (slot >= kXSlots) return;
    AcquireSRWLockExclusive(&g_heldLock);
    Held& h = g_held[slot];
    if (holding()) {
        h.hidden = ~0u;
        s->pad = XGamepad{};
    } else if (h.hidden) {
        h.hidden &= inUse(s->pad);
        s->pad.buttons &= (WORD)~h.hidden;
        if (h.hidden & kHideLT) s->pad.lt = 0;
        if (h.hidden & kHideRT) s->pad.rt = 0;
        if (h.hidden & kHideL) s->pad.lx = s->pad.ly = 0;
        if (h.hidden & kHideR) s->pad.rx = s->pad.ry = 0;
    }
    if (memcmp(&h.last, &s->pad, sizeof h.last) != 0) { h.last = s->pad; h.packet++; }
    s->packet = h.packet;
    ReleaseSRWLockExclusive(&g_heldLock);
}
inline void sawRead() {
    if (!InterlockedExchange(&g_gameReads, 1)) logf("controller: the game reads it through XInput: held back from it while flying");
}

// On its way out. What `next` calls may lead back here, if that program had kept our function as the original: then the
// real one answers, unfiltered.
inline __declspec(thread) bool g_inside;
template <class Fn, class... A> auto pass(const Call<Fn>& f, A... a) {
    bool nested = g_inside;
    g_inside = true;
    auto r = (nested ? f.real : f.next)(a...);
    g_inside = nested;
    return r;
}
inline DWORD WINAPI hookGetState(DWORD slot, XState* s) {
    DWORD r = pass(g_xGet, slot, s);
    if (r == 0 && s && !g_inside) { sawRead(); filter(slot, s); }
    return r;
}
inline DWORD WINAPI hookGetStateEx(DWORD slot, XState* s) {   // ordinal 100: the same with the Guide button
    DWORD r = pass(g_xGetEx, slot, s);
    if (r == 0 && s && !g_inside) { sawRead(); filter(slot, s); }
    return r;
}
inline DWORD WINAPI hookGetKeystroke(DWORD slot, DWORD reserved, void* key) {
    DWORD r = pass(g_xKey, slot, reserved, key);   // asked even while holding, so presses don't pile up for later
    return r == 0 && !g_inside && holding() ? kXEmpty : r;
}

template <class Fn> void* note(Call<Fn>* f, void* real, void* found, Fn ours) {
    if (!f->real) f->real = (Fn)real;
    if (!f->next || found != real) f->next = (Fn)found;
    return (void*)ours;
}
// Ours for one of XInput's functions, or null if it isn't one we filter. real: XInput's own; found: what the game would
// have called. Told apart by address: imports by number mean different functions in different XInput versions.
inline void* oursFor(HMODULE xinput, void* real, void* found) {
    if (!real) return nullptr;
    if (real == (void*)GetProcAddress(xinput, "XInputGetState")) return note(&g_xGet, real, found, &hookGetState);
    if (real == (void*)GetProcAddress(xinput, (const char*)100)) return note(&g_xGetEx, real, found, &hookGetStateEx);
    if (real == (void*)GetProcAddress(xinput, "XInputGetKeystroke")) return note(&g_xKey, real, found, &hookGetKeystroke);
    return nullptr;
}
inline bool isOurs(void* fn) { return fn == (void*)&hookGetState || fn == (void*)&hookGetStateEx || fn == (void*)&hookGetKeystroke; }
inline bool isXInput(HMODULE mod) { return mod && GetProcAddress(mod, "XInputGetState"); }

// The game looks a function up while running.
inline FARPROC WINAPI hookGetProc(HMODULE mod, LPCSTR name) {
    FARPROC found = pass(g_getProc, mod, name);
    bool byNumber = (ULONG_PTR)name < 0x10000;
    if (!found || g_inside || (byNumber ? (ULONG_PTR)name > 100 : strncmp(name, "XInput", 6) != 0) || isOurs((void*)found) || !isXInput(mod)) return found;
    void* ours = oursFor(mod, (void*)GetProcAddress(mod, name), (void*)found);
    if (!ours) return found;
    static LONG said;
    if (!InterlockedExchange(&said, 1)) logf("controller: the game looks XInput up while running: hooked");
    return (FARPROC)ours;
}

inline void hookModule(HMODULE mod, const char* modName) {
    int n = 0;
    forEachImport(mod, [&](const char* dll, const char* fn, void** slot) {
        if ((ULONG_PTR)fn >= 0x10000 && strcmp(fn, "GetProcAddress") == 0) {
            if (*slot == (void*)&hookGetProc) return;
            note(&g_getProc, (void*)&GetProcAddress, *slot, &hookGetProc);
            replacePointer(slot, (void*)&hookGetProc);
            return;
        }
        if (_strnicmp(dll, "xinput", 6) != 0 || isOurs(*slot)) return;
        HMODULE xinput = moduleAt(*slot);
        bool taken = !isXInput(xinput);   // it leads to another program
        if (taken) xinput = GetModuleHandleA(dll);
        void* found = *slot;
        void* ours = oursFor(xinput, taken ? (void*)GetProcAddress(xinput, fn) : found, found);
        if (!ours || !replacePointer(slot, ours)) return;
        n++;
        static void* last;
        if (taken && last != found) logf("controller: %s's XInput import led to %s: the filter is in front of it", modName, Where(last = found).text);
    });
    static int times;
    if (n && times++ < 20) logf("controller: %d XInput import(s) of %s hooked", n, modName);
}
// Every module from the game's folder (fc::setDir first), except this DLL and other XInput stand-ins: those are what the
// calls go on to. Again and again: DLLs are loaded later, and other programs replace imports too.
inline void hookImports() {
    HMODULE mods[1024], self = moduleAt((void*)&hookGetState);
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &bytes)) return;
    if (bytes > sizeof mods) bytes = sizeof mods;
    for (DWORD i = 0; i < bytes / sizeof *mods; i++) {
        char path[MAX_PATH];
        if (mods[i] == self || !GetModuleFileNameA(mods[i], path, MAX_PATH) || _strnicmp(path, g_dir, strlen(g_dir)) != 0) continue;
        const char* name = strrchr(path, '\\') + 1;
        if (_strnicmp(name, "xinput", 6) == 0) continue;
        HMODULE keep;   // not unloaded while it is looked at
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)mods[i], &keep)) continue;
        hookModule(keep, name);
        FreeLibrary(keep);
    }
}

inline bool steamReads() {
#ifdef _WIN64
    return steam::g_gameReads != 0;
#else
    return false;
#endif
}

// The camera is on / off, once a frame.
inline void holdBack(bool cameraOn) {
    LONG want = cameraOn && K.padOn;
    InterlockedExchange(&g_frameAt, (LONG)GetTickCount());
    if (want) {
        InterlockedExchange(&g_heldAt, (LONG)GetTickCount());
        InterlockedExchange(&g_rested, 0);
        if (!g_holding) {   // hidden from now on, also if the game doesn't ask before the camera goes off again
            AcquireSRWLockExclusive(&g_heldLock);
            for (Held& h : g_held) h.hidden = ~0u;
            ReleaseSRWLockExclusive(&g_heldLock);
            hookImports();
            if (g_engineCameraOn) g_engineCameraOn();
#ifdef _WIN64
            else steam::cameraOn();
#endif
        }
    } else if (g_holding && !g_engineCameraOn && !g_gameReads && !steamReads()) {
        static bool said;
        if (!said) logf("controller: the game read none through XInput or Steam Input so far; if it reacts to one while flying, it reads it another way");
        said = true;
    }
    InterlockedExchange(&g_holding, want);
}

// ------------------------------------------------------------------ one controller's state, whatever its make
struct State {
    float lx = 0, ly = 0, rx = 0, ry = 0;   // -1..1, + = right / up, as reported (no dead zone)
    float lt = 0, rt = 0;                   // 0..1
    int buttons = 0;                        // PAD_* bits
};

inline State fromXInput(const XGamepad& g) {
    auto axis = [](SHORT v) { return v < -32767 ? -1.0f : v / 32767.0f; };
    State s;
    s.lx = axis(g.lx); s.ly = axis(g.ly); s.rx = axis(g.rx); s.ry = axis(g.ry);
    s.lt = g.lt / 255.0f; s.rt = g.rt / 255.0f;
    s.buttons = g.buttons & PAD_XINPUT;
    return s;
}

// DualShock 4 / DualSense input reports. Three layouts, all with the sticks first:
//   DS4 (USB 0x01, Bluetooth 0x11) and both makes' short Bluetooth 0x01: sticks, 3 button bytes, triggers
//   DualSense (USB 0x01, Bluetooth 0x31): sticks, triggers, a counter, 3 button bytes
enum SonyKind { DS4, DUALSENSE };
inline bool fromSony(SonyKind kind, bool bluetooth, const BYTE* b, DWORD n, State* out) {
    const BYTE* p;       // the first stick byte
    bool newLayout = false;
    if (n >= 10 && b[0] == 0x01) { p = b + 1; newLayout = kind == DUALSENSE && !bluetooth; }
    else if (n >= 12 && b[0] == 0x11 && kind == DS4) p = b + 3;
    else if (n >= 12 && b[0] == 0x31 && kind == DUALSENSE) { p = b + 2; newLayout = true; }
    else return false;
    if (newLayout && p + 10 > b + n) return false;
    const BYTE* k = newLayout ? p + 7 : p + 4;    // button bytes
    const BYTE* t = newLayout ? p + 4 : p + 7;    // triggers
    auto axis = [](BYTE v) { float f = (v - 128) / 127.0f; return f < -1 ? -1.0f : f; };
    State s;
    s.lx = axis(p[0]); s.ly = -axis(p[1]); s.rx = axis(p[2]); s.ry = -axis(p[3]);
    s.lt = t[0] / 255.0f; s.rt = t[1] / 255.0f;
    static const int hat[8] = {PAD_UP, PAD_UP | PAD_RIGHT, PAD_RIGHT, PAD_DOWN | PAD_RIGHT, PAD_DOWN, PAD_DOWN | PAD_LEFT, PAD_LEFT, PAD_UP | PAD_LEFT};
    if ((k[0] & 15) < 8) s.buttons |= hat[k[0] & 15];
    if (k[0] & 0x10) s.buttons |= PAD_X;    // square
    if (k[0] & 0x20) s.buttons |= PAD_A;    // cross
    if (k[0] & 0x40) s.buttons |= PAD_B;    // circle
    if (k[0] & 0x80) s.buttons |= PAD_Y;    // triangle
    if (k[1] & 0x01) s.buttons |= PAD_LB;
    if (k[1] & 0x02) s.buttons |= PAD_RB;
    if (k[1] & 0x10) s.buttons |= PAD_BACK;   // Share / Create
    if (k[1] & 0x20) s.buttons |= PAD_START;  // Options
    if (k[1] & 0x40) s.buttons |= PAD_LS;
    if (k[1] & 0x80) s.buttons |= PAD_RS;
    *out = s;
    return true;
}

// ------------------------------------------------------------------ background thread: looks for controllers
// Asking an empty XInput slot can take a millisecond or more, so only this thread does it; read() asks the slots it
// found. The Sony reader also lives here.
inline volatile LONG g_slotOn[kXSlots];
inline SRWLOCK g_sonyLock = SRWLOCK_INIT;
inline State g_sony;
inline bool g_sonyOn;

inline bool findSlots() {
    bool any = false;
    for (DWORD i = 0; i < kXSlots && g_xGet.next; i++) {
        if (!g_slotOn[i]) {
            XState s = {};
            if (pass(g_xGet, i, &s) == 0) { InterlockedExchange(&g_slotOn[i], 1); logf("controller: XInput controller in slot %lu", i); }
        }
        any |= g_slotOn[i] != 0;
    }
    return any;
}

// ---- Xbox controllers at Windows' driver, which is what XInput itself asks (requests and layout checked against
// xinput1_4.dll's own)
constexpr GUID kXboxDriver = {0xEC87F1E3, 0xC13B, 0x4100, {0xB5, 0xF7, 0x8B, 0x84, 0xD5, 0x42, 0x60, 0xCB}};
constexpr DWORD kXboxGetState = 0x8000E00C;
struct XboxPad { HANDLE h; BYTE index; };
inline SRWLOCK g_xboxLock = SRWLOCK_INIT;
inline XboxPad g_xbox[kXSlots];
inline volatile LONG g_xboxCount;

inline bool askXbox(const XboxPad& d, XGamepad* out) {
    BYTE in[3] = {0x01, 0x01, d.index}, b[29] = {};   // version 1.1, which controller of the device (a receiver has four)
    DWORD n = 0;
    if (!DeviceIoControl(d.h, kXboxGetState, in, sizeof in, b, sizeof b, &n, nullptr) || n < 23 || !b[2]) return false;
    memcpy(out, b + 11, sizeof *out);
    return true;
}
inline void closeXbox() {
    AcquireSRWLockExclusive(&g_xboxLock);
    bool any = g_xboxCount > 0;
    for (LONG i = 0; i < g_xboxCount; i++) CloseHandle(g_xbox[i].h);
    g_xboxCount = 0;
    ReleaseSRWLockExclusive(&g_xboxLock);
    if (any) logf("controller: Xbox controller no longer read at the driver");
}
inline bool findXbox() {
    if (g_xboxCount) return true;
    ULONG len = 0;
    GUID guid = kXboxDriver;
    if (CM_Get_Device_Interface_List_SizeW(&len, &guid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len < 2) return false;
    wchar_t* list = (wchar_t*)calloc(len, sizeof(wchar_t));
    XboxPad found[kXSlots];
    LONG n = 0;
    if (list && CM_Get_Device_Interface_ListW(&guid, nullptr, list, len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
        for (wchar_t* p = list; *p; p += wcslen(p) + 1)
            for (BYTE i = 0; i < kXSlots && n < (LONG)kXSlots; i++) {
                HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (h == INVALID_HANDLE_VALUE) break;
                XGamepad g;
                XboxPad d = {h, i};
                if (askXbox(d, &g)) found[n++] = d;
                else CloseHandle(h);
            }
    free(list);
    if (!n) return false;
    AcquireSRWLockExclusive(&g_xboxLock);
    memcpy(g_xbox, found, sizeof found);
    g_xboxCount = n;
    ReleaseSRWLockExclusive(&g_xboxLock);
    logf("controller: XInput has none, %ld Xbox controller(s) read at Windows' driver", n);
    return true;
}
// Any controller that comes before Sony's.
inline bool findXInputOrXbox() {
    if (findSlots()) { closeXbox(); return true; }
    return findXbox();
}

struct SonyPad { HANDLE h; SonyKind kind; bool bluetooth, adapter; DWORD reportSize; };
inline bool openSony(SonyPad* out) {
    GUID guid;
    HidD_GetHidGuid(&guid);
    ULONG len = 0;
    if (CM_Get_Device_Interface_List_SizeW(&len, &guid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len < 2) return false;
    wchar_t* list = (wchar_t*)calloc(len, sizeof(wchar_t));
    bool found = false;
    if (list && CM_Get_Device_Interface_ListW(&guid, nullptr, list, len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
        for (wchar_t* p = list; *p && !found; p += wcslen(p) + 1) {
            HANDLE q = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);   // identity only
            if (q == INVALID_HANDLE_VALUE) continue;
            HIDD_ATTRIBUTES a = {sizeof a};
            bool sony = HidD_GetAttributes(q, &a) && a.VendorID == 0x054C;
            bool ds4 = sony && (a.ProductID == 0x05C4 || a.ProductID == 0x09CC || a.ProductID == 0x0BA0);
            bool ds5 = sony && (a.ProductID == 0x0CE6 || a.ProductID == 0x0DF2);
            PHIDP_PREPARSED_DATA pd = nullptr;
            HIDP_CAPS caps = {};
            if ((ds4 || ds5) && HidD_GetPreparsedData(q, &pd)) { HidP_GetCaps(pd, &caps); HidD_FreePreparsedData(pd); }
            CloseHandle(q);
            if (caps.UsagePage != 1 || caps.Usage != 5 || caps.InputReportByteLength < 10) continue;   // 1 / 5 = game pad
            HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;   // another program has it to itself
            *out = {h, ds5 ? DUALSENSE : DS4, caps.InputReportByteLength != 64, a.ProductID == 0x0BA0, caps.InputReportByteLength};
            found = true;
        }
    free(list);
    return found;
}

// Reads one Sony controller until it goes away or another kind turns up.
inline void runSony(const SonyPad& d) {
    logf("controller: %s read directly (%s)", d.kind == DS4 ? "DualShock 4" : "DualSense", d.adapter ? "wireless adapter" : d.bluetooth ? "Bluetooth" : "USB");
    BYTE* buf = (BYTE*)malloc(d.reportSize);
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ULONGLONG next = GetTickCount64() + 1000;
    bool odd = false;
    while (buf && ov.hEvent && K.padOn) {
        DWORD n = 0;
        ResetEvent(ov.hEvent);
        bool ok = ReadFile(d.h, buf, d.reportSize, nullptr, &ov) || GetLastError() == ERROR_IO_PENDING;
        if (!ok) break;
        while (WaitForSingleObject(ov.hEvent, 1000) == WAIT_TIMEOUT && K.padOn && !findXInputOrXbox()) {}
        if (!HasOverlappedIoCompleted(&ov)) { CancelIoEx(d.h, &ov); GetOverlappedResult(d.h, &ov, &n, TRUE); break; }
        if (!GetOverlappedResult(d.h, &ov, &n, FALSE)) break;   // unplugged / switched off
        State s;
        bool absent = d.adapter && n > 31 && (buf[31] & 0x04);   // the adapter without its controller
        bool good = !absent && fromSony(d.kind, d.bluetooth, buf, n, &s);
        if (!good && !absent && !odd) { odd = true; logf("controller: unknown report 0x%02X (%lu bytes) ignored", buf[0], n); }
        if (good || absent) {
            AcquireSRWLockExclusive(&g_sonyLock);
            g_sony = good ? s : State();
            g_sonyOn = good;
            ReleaseSRWLockExclusive(&g_sonyLock);
        }
        if (GetTickCount64() >= next) { next = GetTickCount64() + 1000; if (findXInputOrXbox()) break; }
    }
    AcquireSRWLockExclusive(&g_sonyLock);
    g_sony = State();
    g_sonyOn = false;
    ReleaseSRWLockExclusive(&g_sonyLock);
    if (ov.hEvent) CloseHandle(ov.hEvent);
    free(buf);
    logf("controller: Sony controller let go");
}

inline DWORD WINAPI scanThread(void*) {
    for (;; Sleep(1000)) {
        hookImports();
        if (!g_xGet.next)     // the game doesn't import XInput: read it ourselves
            if (HMODULE x = LoadLibraryA("xinput1_4.dll")) g_xGet.real = g_xGet.next = (XGetStateFn)GetProcAddress(x, "XInputGetState");
        if (!K.padOn || findXInputOrXbox()) continue;
        SonyPad d;
        if (openSony(&d)) { runSony(d); CloseHandle(d.h); }
    }
}
inline void start() {
    static LONG once;
    if (!InterlockedExchange(&once, 1)) CloseHandle(CreateThread(nullptr, 0, scanThread, nullptr, 0, nullptr));
}

// All connected controllers as one: for each stick / trigger the one pushed furthest, and every button.
inline void merge(State* a, const State& b) {
    if (b.lx * b.lx + b.ly * b.ly > a->lx * a->lx + a->ly * a->ly) { a->lx = b.lx; a->ly = b.ly; }
    if (b.rx * b.rx + b.ry * b.ry > a->rx * a->rx + a->ry * a->ry) { a->rx = b.rx; a->ry = b.ry; }
    if (b.lt > a->lt) a->lt = b.lt;
    if (b.rt > a->rt) a->rt = b.rt;
    a->buttons |= b.buttons;
}
inline bool g_sonyRead;    // the last read() came from a Sony controller read directly (for the button names on screen)
inline State read() {
    State all;
    bool xinput = false;
    for (DWORD i = 0; i < kXSlots; i++) {
        if (!g_slotOn[i]) continue;
        XState s = {};
        if (pass(g_xGet, i, &s) != 0) { InterlockedExchange(&g_slotOn[i], 0); logf("controller: slot %lu disconnected", i); continue; }
        merge(&all, fromXInput(s.pad));
        xinput = true;
    }
    g_sonyRead = false;
    if (!xinput && g_xboxCount) {
        bool gone = false;
        AcquireSRWLockShared(&g_xboxLock);
        for (LONG i = 0; i < g_xboxCount; i++) {
            XGamepad g;
            if (askXbox(g_xbox[i], &g)) { merge(&all, fromXInput(g)); xinput = true; }
            else gone = true;
        }
        ReleaseSRWLockShared(&g_xboxLock);
        if (gone) closeXbox();   // the background thread looks again
    }
    if (!xinput) {
        AcquireSRWLockShared(&g_sonyLock);
        if (g_sonyOn) { all = g_sony; g_sonyRead = true; }
        ReleaseSRWLockShared(&g_sonyLock);
    }
    if (all.lt > 0.5f) all.buttons |= PAD_LT;
    if (all.rt > 0.5f) all.buttons |= PAD_RT;
    return all;
}

// ------------------------------------------------------------------ for fc::controls
constexpr float kTriggerDead = 0.12f;

// The controllers now. What was held when the camera went on counts as not held until it is let go (the buttons that
// opened it, a trigger held for driving).
inline State state(bool cameraOn) {
    static bool wasOn;
    static int ignore;
    if (!K.padOn) { wasOn = cameraOn; ignore = 0; InterlockedExchange(&g_rested, 1); return State(); }
    State s = read();
    int inHand = s.buttons | (s.lt > kTriggerDead ? PAD_LT : 0) | (s.rt > kTriggerDead ? PAD_RT : 0);
    if (cameraOn && !wasOn) ignore = inHand;
    if (!cameraOn && !inHand) InterlockedExchange(&g_rested, 1);
    wasOn = cameraOn;
    ignore &= inHand;
    s.buttons &= ~ignore;
    if (ignore & PAD_LT) s.lt = 0;
    if (ignore & PAD_RT) s.rt = 0;
    return s;
}

// Every button of a binding is down.
inline bool held(const State& s, int binding) { return binding && (s.buttons & binding) == binding; }
// How far a binding is pressed, 0..1: a trigger by its travel, anything else all or nothing.
inline float amount(const State& s, int binding) {
    if (binding != PAD_LT && binding != PAD_RT) return held(s, binding) ? 1.0f : 0.0f;
    float v = binding == PAD_LT ? s.lt : s.rt;
    return v < kTriggerDead ? 0 : (v - kTriggerDead) / (1 - kTriggerDead);
}
// Dead zone (round), the rest stretched back to 0..1 and squared: fine control near the middle, full speed at the edge.
inline void stick(float x, float y, float* ox, float* oy) {
    float dz = K.padDeadZone < 0 ? 0 : K.padDeadZone > 0.99f ? 0.99f : K.padDeadZone;
    float m = sqrtf(x * x + y * y);
    if (m <= dz || m == 0) { *ox = *oy = 0; return; }
    float t = ((m > 1 ? 1 : m) - dz) / (1 - dz);
    *ox = x / m * t * t; *oy = y / m * t * t;
}

}}  // namespace fc::pad
