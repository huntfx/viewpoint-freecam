// Shared free-camera code for Unreal Engine games: the window hook, the once-a-frame hook, the panel's set-up and start-up.
// Include it last, after fc_unreal_fly.h. The game has before it:
//   RVA_IAT_PEEKMESSAGE     PeekMessageW's import slot; 0 = found by name in the exe's import table
//   PRINT_SCREEN            what Print Screen does; null = the key is the game's
//   peek_hook, freecam_input, toggle_pause, and the rows' functions
#pragma once
#include "fc_unreal_camera.h"

// The panel's rows and how to read and change them; the game adds what only it has.
static fc::PanelDef& panel_setup(const wchar_t* game) {
    static const wchar_t *names[NROWS], *cats[NROWS];
    for (int i = 0; i < NROWS; i++) { names[i] = ROWS[i].name; cats[i] = ROWS[i].cat; }
    fc::PanelDef& d = fc::P.def;
    d.game = game;
    d.rows = NROWS; d.rowName = names; d.rowCat = cats;
    d.text = row_text; d.change = row_change; d.reset = row_reset; d.edited = row_edited;
    d.view = panel_view; d.status = panel_status;
    d.paused = [] { return g_paused; }; d.togglePause = toggle_pause;
    d.pauseRow = R_PAUSE; d.lookRow = R_LOOK;
    return d;
}

// The exe's import slot of a user32 function, by name; null if it imports none.
static void** user32_import(const char* name) {
    u8* base = g_imageLo;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((char*)(base + d->Name), "user32.dll") != 0) continue;
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk);
        IMAGE_THUNK_DATA* slots = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            if (strcmp((char*)((IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name, name) == 0) return (void**)&slots->u1.Function;
        }
    }
    return nullptr;
}

// Unreal empties its message queue on the game thread at the start of every frame; peek_hook flies the camera then.
static bool hook_peek() {
    void** slot = RVA_IAT_PEEKMESSAGE ? (void**)(g_imageLo + RVA_IAT_PEEKMESSAGE) : user32_import("PeekMessageW");
    if (!slot) { logf("PeekMessageW import not found: camera not started"); return false; }
    // A fixed address could be the wrong place. By name it can't be, and what's there may be another program's hook, in no module.
    if (RVA_IAT_PEEKMESSAGE && (!*slot || !fc::moduleAt(*slot))) {
        logf("PeekMessageW's import slot holds %p, not a function: camera not started", *slot);
        return false;
    }
    g_realPeek = (PeekMessageWFn)*slot;
    bool ok = fc::replacePointer(slot, (void*)peek_hook);
    logf("PeekMessageW import (%s) %s", fc::Where((void*)g_realPeek).text, ok ? "hooked" : "NOT hooked");
    return ok;
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    fc::KeyEvent k = fc::keyEvent(msg, wp, lp);
    if (k.vk && !k.withAlt && is_action_key(k.vk)) {
        if (k.first) {
            if (fc::sameKey(k.vk, fc::K.open)) open_pressed("F5");
            else toggle_pause();
        }
        return 0;  // the game does not see the camera's keys (Open, Pause)
    }
    // Print Screen: Windows normally sends only the key-up (the key-down goes to the system), so act on that.
    if (PRINT_SCREEN && wp == VK_SNAPSHOT && (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)) {
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP) PRINT_SCREEN();
        return 0;
    }
    LRESULT res;
    if (freecam_input(h, msg, wp, lp, &res)) return res;
    return CallWindowProcW(g_orig, h, msg, wp, lp);
}

// Never returns: takes the game's window when it appears, and again if the game makes a new one.
// windowFound: called once, when the first one is there. padPlace, padHandler: fc::pad::unreal::start.
static void watch_window(const char* id, int padPlace, int padHandler, void (*windowFound)() = nullptr) {
    for (;;) {
        HWND h = nullptr;
        EnumWindows(find_window, (LPARAM)&h);
        if (h && h != g_hwnd) {
            WNDPROC prev = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)wndproc);
            if (prev) {
                g_orig = prev;
                g_hwnd = h;
                g_gameThread = GetWindowThreadProcessId(h, nullptr);
                if (windowFound) { windowFound(); windowFound = nullptr; }
                fc::pad::unreal::start(h, padPlace, padHandler);
                logf("hooked game window %p; keys from %ls\\settings.ini / %s.ini", h, fc::g_settingsDir, id);
            }
        }
        Sleep(1000);
    }
}
