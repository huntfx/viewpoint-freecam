// Shared free-camera code: holds the controller back from Unreal Engine games. 64-bit only; include after
// fc_controls.h, in Unreal games only.
//
// However an Unreal game reads controllers (XInput, Steam Input, a plugin), every press, release and stick movement
// goes to one object, the engine's message handler. Replacing its three controller functions covers all of them.
//
// The way there: the window class's procedure loads the engine's application object from a global, and the application
// holds the message handler. Only the functions' places in the vtable differ between engine versions.
//
// Use, once the game window is known:  fc::pad::unreal::start(window, 17);   // place of OnControllerAnalog
#pragma once
#include "fc_pad.h"
#include <intrin.h>

namespace fc { namespace pad { namespace unreal {

// The key is an FName, 8 bytes, passed on as it is.
typedef bool (*AnalogFn)(void* self, ULONGLONG key, int user, float value);
typedef bool (*ButtonFn)(void* self, ULONGLONG key, int user, bool repeat);   // press and release

inline HWND g_window;
inline int g_place;           // of OnControllerAnalog; OnControllerButtonPressed and ...Released follow it
inline void** g_vt;
inline AnalogFn g_analog;
inline ButtonFn g_pressed, g_released;

// Buttons whose press the game wasn't given, and sticks pushed while they were held back: hidden until let go. All of
// this runs on the game thread.
struct Hidden { ULONGLONG key; int user; bool on; };
inline Hidden g_hidden[128];
inline int g_count;
inline bool* hiddenFlag(ULONGLONG key, int user) {
    static bool spare;
    for (int i = 0; i < g_count; i++) if (g_hidden[i].key == key && g_hidden[i].user == user) return &g_hidden[i].on;
    if (g_count == 128) { spare = false; return &spare; }
    g_hidden[g_count] = {key, user, false};
    return &g_hidden[g_count++].on;
}

// Once: where the game's controller input comes from.
inline void sawInput(void* from) {
    static bool said;
    if (said) return;
    said = true;
    HMODULE mod = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)from, &mod)) GetModuleFileNameA(mod, path, MAX_PATH);
    const char* name = strrchr(path, '\\');
    logf("controller: the engine's controller input comes from %s+0x%llx", name ? name + 1 : path, (ULONGLONG)((BYTE*)from - (BYTE*)mod));
}

inline bool hookAnalog(void* self, ULONGLONG key, int user, float value) {
    sawInput(_ReturnAddress());
    bool* hidden = hiddenFlag(key, user);
    bool pushed = value > 0.25f || value < -0.25f;
    if (holding() || settling()) *hidden = pushed;
    else if (!pushed) *hidden = false;
    return g_analog(self, key, user, holding() || *hidden ? 0.0f : value);   // 0, so nothing stays pushed in the game
}
inline bool hookPressed(void* self, ULONGLONG key, int user, bool repeat) {
    sawInput(_ReturnAddress());
    bool* hidden = hiddenFlag(key, user);
    if (holding() || settling()) {
        if (!repeat) {
            static bool said;
            if (!said) logf("controller: button press held back from the game");
            said = *hidden = true;
        }
        return false;
    }
    return *hidden ? false : g_pressed(self, key, user, repeat);
}
inline bool hookReleased(void* self, ULONGLONG key, int user, bool repeat) {
    bool* hidden = hiddenFlag(key, user);
    if (*hidden) return *hidden = false;
    return g_released(self, key, user, repeat);   // also while flying: the game had been given the press
}

inline void** findHandler() {   // the message handler's vtable
    HMODULE exe = GetModuleHandleW(nullptr);
    BYTE* lo = (BYTE*)exe;
    BYTE* hi = lo + ((IMAGE_NT_HEADERS*)(lo + ((IMAGE_DOS_HEADER*)lo)->e_lfanew))->OptionalHeader.SizeOfImage;
    BYTE* proc = (BYTE*)GetClassLongPtrW(g_window, GCLP_WNDPROC);
    if (proc < lo || proc >= hi) { logf("controller: window class procedure %p isn't the game's", proc); return nullptr; }
    for (int i = 0; i < 0x80; i++) {   // mov rcx, [application]
        if (proc[i] != 0x48 || proc[i + 1] != 0x8B || proc[i + 2] != 0x0D) continue;
        BYTE* app = *(BYTE**)(proc + i + 7 + *(int*)(proc + i + 3));
        void** handler = app ? *(void***)(app + 0x18) : nullptr;   // GenericApplication: vtable, cursor (16 bytes), handler
        void** vt = handler ? (void**)*handler : nullptr;
        bool ok = (BYTE*)vt >= lo && (BYTE*)vt < hi;
        for (int k = 0; ok && k < 3; k++) ok = (BYTE*)vt[g_place + k] >= lo && (BYTE*)vt[g_place + k] < hi;
        if (!ok) logf("controller: the engine's message handler not found (application %p, handler %p, vtable %p)", app, handler, vt);
        return ok ? vt : nullptr;
    }
    logf("controller: the window class procedure looks different; message handler not found");
    return nullptr;
}

inline void cameraOn() {   // game thread
    if (g_vt || !g_window) return;
    __try {
        void** vt = findHandler();
        if (!vt) return;
        g_analog = (AnalogFn)vt[g_place];
        g_pressed = (ButtonFn)vt[g_place + 1];
        g_released = (ButtonFn)vt[g_place + 2];
        bool ok = steam::replace(&vt[g_place], (void*)&hookAnalog) && steam::replace(&vt[g_place + 1], (void*)&hookPressed) &&
                  steam::replace(&vt[g_place + 2], (void*)&hookReleased);
        g_vt = vt;
        logf("controller: the engine's message handler %s (vtable exe+0x%llx)", ok ? "hooked" : "NOT hooked", (ULONGLONG)((BYTE*)vt - (BYTE*)GetModuleHandleW(nullptr)));
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("controller: exception 0x%08lx while looking for the engine's message handler", GetExceptionCode()); }
}

inline void start(HWND window, int analogPlace) {
    g_place = analogPlace;
    g_window = window;
    g_engineCameraOn = &cameraOn;
}

}}}  // namespace fc::pad::unreal
