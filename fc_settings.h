// Shared free-camera code: settings files under %APPDATA%\viewpoint-freecam. Header-only; 32- and 64-bit.
//
//   settings.ini     shared by every game: key bindings ([Keys]) and settings that mean the same everywhere ([Camera])
//   <Game>.ini       one game's own settings; may also set any shared key in the same section, for that game only
//
// Every known setting is written into its file as a commented-out default with a description above it:
//
//   ; Key that switches the camera on / off.
//   ;Open=F5
//
// Removing the ';' makes the line active. A commented default is rewritten when a build's default changes, so the
// file always shows the current default; an active line is never touched. Missing settings / sections / files are
// added. Lookup: game file (active) > settings.ini (active, shared settings only) > built-in default.
// A named mutex guards the read-modify-write, so two games starting together can't clash; files are replaced whole
// (temp file + rename), so a crash can't leave half a file.
//
// Nothing is written to game folders: logs go to %LOCALAPPDATA%\viewpoint-freecam\logs (fc_log.h).
#pragma once
#include "fc_log.h"
#include <stdlib.h>
#include <ctype.h>
#include <wchar.h>

namespace fc {

// ------------------------------------------------------------------ key names
struct KeyName { const char* name; int vk; };
inline const KeyName kKeyNames[] = {
    {"Tab", VK_TAB}, {"Esc", VK_ESCAPE}, {"Escape", VK_ESCAPE}, {"Space", VK_SPACE}, {"Enter", VK_RETURN},
    {"Backspace", VK_BACK}, {"Shift", VK_SHIFT}, {"Ctrl", VK_CONTROL}, {"Control", VK_CONTROL}, {"Alt", VK_MENU},
    {"LShift", VK_LSHIFT}, {"RShift", VK_RSHIFT}, {"LCtrl", VK_LCONTROL}, {"RCtrl", VK_RCONTROL},
    {"LAlt", VK_LMENU}, {"RAlt", VK_RMENU}, {"Insert", VK_INSERT}, {"Delete", VK_DELETE}, {"Home", VK_HOME},
    {"End", VK_END}, {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT}, {"Up", VK_UP}, {"Down", VK_DOWN},
    {"Left", VK_LEFT}, {"Right", VK_RIGHT}, {"PrintScreen", VK_SNAPSHOT}, {"Pause", VK_PAUSE},
    {"ScrollLock", VK_SCROLL}, {"CapsLock", VK_CAPITAL}, {"NumLock", VK_NUMLOCK},
    {"NumpadAdd", VK_ADD}, {"NumpadSubtract", VK_SUBTRACT}, {"NumpadMultiply", VK_MULTIPLY},
    {"NumpadDivide", VK_DIVIDE}, {"NumpadDecimal", VK_DECIMAL},
    {"Minus", VK_OEM_MINUS}, {"Equals", VK_OEM_PLUS}, {"Comma", VK_OEM_COMMA}, {"Period", VK_OEM_PERIOD},
    {"LeftBracket", VK_OEM_4}, {"RightBracket", VK_OEM_6}, {"Semicolon", VK_OEM_1}, {"Slash", VK_OEM_2},
    {"Backquote", VK_OEM_3}, {"Backslash", VK_OEM_5}, {"Quote", VK_OEM_7},
    {"MiddleMouse", VK_MBUTTON}, {"Mouse4", VK_XBUTTON1}, {"Mouse5", VK_XBUTTON2},
};

// "F5", "Tab", "A", "7", "Numpad3", "none" (0: no key), or a number ("0x74" / "116"). Returns -1 if not understood.
inline int keyFromName(const char* s) {
    while (*s == ' ') s++;
    if (!*s) return -1;
    if (_stricmp(s, "none") == 0) return 0;
    if (isdigit((unsigned char)s[0]) && s[1]) {                  // number (a single digit is the digit key)
        char* e; long v = strtol(s, &e, 0);
        return (*e == 0 && v > 0 && v < 256) ? (int)v : -1;
    }
    if (!s[1] && (isalnum((unsigned char)s[0]))) return toupper((unsigned char)s[0]);   // A-Z, 0-9
    if ((s[0] == 'F' || s[0] == 'f') && isdigit((unsigned char)s[1])) {
        int n = atoi(s + 1);
        if (n >= 1 && n <= 24 && (s[2] == 0 || (isdigit((unsigned char)s[2]) && s[3] == 0))) return VK_F1 + n - 1;
    }
    if (_strnicmp(s, "Numpad", 6) == 0 && isdigit((unsigned char)s[6]) && !s[7]) return VK_NUMPAD0 + (s[6] - '0');
    for (const KeyName& k : kKeyNames) if (_stricmp(s, k.name) == 0) return k.vk;
    return -1;
}
inline void keyName(int vk, char* out, int n) {
    if (!vk) { snprintf(out, n, "none"); return; }
    if (vk >= VK_F1 && vk <= VK_F24) { snprintf(out, n, "F%d", vk - VK_F1 + 1); return; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { snprintf(out, n, "%c", vk); return; }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) { snprintf(out, n, "Numpad%d", vk - VK_NUMPAD0); return; }
    for (const KeyName& k : kKeyNames) if (k.vk == vk) { snprintf(out, n, "%s", k.name); return; }
    snprintf(out, n, "0x%02X", vk);
}

// ------------------------------------------------------------------ controller button names (fc_pad.h reads them)
// XInput's own bit values, then the triggers as buttons (pressed more than half way).
enum PadButton {
    PAD_UP = 0x1, PAD_DOWN = 0x2, PAD_LEFT = 0x4, PAD_RIGHT = 0x8, PAD_START = 0x10, PAD_BACK = 0x20, PAD_LS = 0x40,
    PAD_RS = 0x80, PAD_LB = 0x100, PAD_RB = 0x200, PAD_A = 0x1000, PAD_B = 0x2000, PAD_X = 0x4000, PAD_Y = 0x8000,
    PAD_XINPUT = 0xF3FF, PAD_LT = 0x10000, PAD_RT = 0x20000
};
struct PadName { const char* name; int bit; };
inline const PadName kPadNames[] = {   // the first name of each is the one written out; the others are also understood
    {"A", PAD_A}, {"B", PAD_B}, {"X", PAD_X}, {"Y", PAD_Y}, {"LB", PAD_LB}, {"RB", PAD_RB}, {"LT", PAD_LT}, {"RT", PAD_RT},
    {"LS", PAD_LS}, {"RS", PAD_RS}, {"Start", PAD_START}, {"Back", PAD_BACK}, {"Up", PAD_UP}, {"Down", PAD_DOWN},
    {"Left", PAD_LEFT}, {"Right", PAD_RIGHT},
    {"Cross", PAD_A}, {"Circle", PAD_B}, {"Square", PAD_X}, {"Triangle", PAD_Y}, {"L1", PAD_LB}, {"R1", PAD_RB},
    {"L2", PAD_LT}, {"R2", PAD_RT}, {"L3", PAD_LS}, {"R3", PAD_RS}, {"Options", PAD_START}, {"Share", PAD_BACK},
    {"Create", PAD_BACK}, {"Menu", PAD_START}, {"View", PAD_BACK},
};
// "B", "LS+RS", "None" (0). Returns -1 if not understood.
inline int padFromName(const char* s) {
    if (_stricmp(s, "None") == 0) return 0;
    int mask = 0;
    for (;;) {
        while (*s == ' ') s++;
        size_t k = strcspn(s, "+"), len = k;
        while (len && s[len - 1] == ' ') len--;
        int bit = 0;
        for (const PadName& p : kPadNames) if (strlen(p.name) == len && _strnicmp(s, p.name, len) == 0) bit = p.bit;
        if (!bit) return -1;
        mask |= bit;
        if (!s[k]) return mask;
        s += k + 1;
    }
}
inline void padName(int mask, char* out, int n) {
    if (!mask) { snprintf(out, n, "None"); return; }
    int at = 0;
    out[0] = 0;
    for (const PadName& p : kPadNames)
        if ((mask & p.bit) && at < n) { at += snprintf(out + at, n - at, "%s%s", at ? "+" : "", p.name); mask &= ~p.bit; }
}
// The same for the screen, as printed on the controller: Xbox (Menu and View as their icons, Start and Back on older
// ones), or with `sony` a PlayStation one.
inline void padLabel(int mask, bool sony, wchar_t* out, int n) {
    static const struct { int bit; const wchar_t *xbox, *sony; } kLabels[] = {
        {PAD_A, L"\u24B6", L"\u2715"}, {PAD_B, L"\u24B7", L"\u25CB"}, {PAD_X, L"\u24CD", L"\u25A1"}, {PAD_Y, L"\u24CE", L"\u25B3"},
        {PAD_LB, L"LB", L"L1"}, {PAD_RB, L"RB", L"R1"}, {PAD_LT, L"LT", L"L2"}, {PAD_RT, L"RT", L"R2"},
        {PAD_LS, L"LS", L"L3"}, {PAD_RS, L"RS", L"R3"}, {PAD_START, L"\u2630", L"Options"}, {PAD_BACK, L"\u29C9", L"Share"},
        {PAD_UP, L"D-pad \u2191", L"D-pad \u2191"}, {PAD_DOWN, L"D-pad \u2193", L"D-pad \u2193"},
        {PAD_LEFT, L"D-pad \u2190", L"D-pad \u2190"}, {PAD_RIGHT, L"D-pad \u2192", L"D-pad \u2192"}};
    out[0] = 0;
    for (const auto& l : kLabels) {
        if (!(mask & l.bit)) continue;
        if (*out) wcsncat_s(out, n, L"+", _TRUNCATE);
        wcsncat_s(out, n, sony ? l.sony : l.xbox, _TRUNCATE);
    }
}

// ------------------------------------------------------------------ paths
inline wchar_t g_settingsDir[MAX_PATH];   // %APPDATA%\viewpoint-freecam

// ------------------------------------------------------------------ ini file kept as lines
struct IniText {
    static const int kMax = 4096;
    char* line[kMax] = {};
    int n = 0;
    bool changed = false, existed = false;
    wchar_t path[MAX_PATH] = {};

    ~IniText() { for (int i = 0; i < n; i++) free(line[i]); }
    void load(const wchar_t* p) {
        wcscpy_s(path, p);
        FILE* f = _wfopen(p, L"rb");
        if (!f) return;
        existed = true;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        char* buf = (char*)malloc(sz + 1);
        size_t got = fread(buf, 1, sz, f);
        buf[got] = 0;
        fclose(f);
        char* s = buf;
        if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;  // BOM
        while (*s && n < kMax) {
            char* e = strchr(s, '\n');
            size_t len = e ? (size_t)(e - s) : strlen(s);
            if (len && s[len - 1] == '\r') len--;
            char* l = (char*)malloc(len + 1);
            memcpy(l, s, len); l[len] = 0;
            line[n++] = l;
            if (!e) break;
            s = e + 1;
        }
        free(buf);
    }
    void insert(int at, const char* text) {
        if (n >= kMax) return;
        memmove(&line[at + 1], &line[at], (n - at) * sizeof *line);
        line[at] = _strdup(text);
        n++;
        changed = true;
    }
    void replace(int at, const char* text) { free(line[at]); line[at] = _strdup(text); changed = true; }
    static const char* skipWs(const char* s) { while (*s == ' ' || *s == '\t') s++; return s; }
    bool isSection(int i, const char* name) const {
        const char* s = skipWs(line[i]);
        if (*s != '[') return false;
        size_t k = strlen(name);
        return _strnicmp(s + 1, name, k) == 0 && s[1 + k] == ']';
    }
    static bool isHeader(const char* l) { return *skipWs(l) == '['; }
    int sectionStart(const char* name) const {        // line after the header, or -1
        for (int i = 0; i < n; i++) if (isSection(i, name)) return i + 1;
        return -1;
    }
    int sectionEnd(int start) const { int i = start; while (i < n && !isHeader(line[i])) i++; return i; }
    // `key = value` (commented: `;key=value`, ';' directly before the key). Returns the value, or null.
    static const char* matchKey(const char* l, const char* key, bool commented) {
        const char* s = commented ? l : skipWs(l);
        if (commented) { if (*s != ';') return nullptr; s++; }
        size_t k = strlen(key);
        if (_strnicmp(s, key, k) != 0) return nullptr;
        s = skipWs(s + k);
        if (*s != '=') return nullptr;
        return skipWs(s + 1);
    }
    // Finds key in section: returns line index (or -1) and whether it is commented.
    int find(const char* sec, const char* key, bool commented) const {
        int a = sectionStart(sec);
        if (a < 0) return -1;
        int b = sectionEnd(a);
        for (int i = a; i < b; i++) if (matchKey(line[i], key, commented)) return i;
        return -1;
    }
    // Active value (trailing spaces cut) into out; false if the key isn't set.
    bool get(const char* sec, const char* key, char* out, int sz) const {
        int i = find(sec, key, false);
        if (i < 0) return false;
        snprintf(out, sz, "%s", matchKey(line[i], key, false));
        for (int k = (int)strlen(out) - 1; k >= 0 && (out[k] == ' ' || out[k] == '\t'); k--) out[k] = 0;
        return true;
    }
    // Makes sure the file shows `;key=def` (with its description) unless the key is set (active).
    void ensureDefault(const char* sec, const char* key, const char* def, const char* help) {
        if (find(sec, key, false) >= 0) return;
        char want[600];
        snprintf(want, sizeof want, ";%s=%s", key, def);
        int c = find(sec, key, true);
        if (c >= 0) {
            if (strcmp(line[c], want) != 0) replace(c, want);    // newer default: rewrite the comment
            return;
        }
        int a = sectionStart(sec);
        if (a < 0) {                                              // new section at the end
            if (n && *line[n - 1]) insert(n, "");
            char h[80]; snprintf(h, sizeof h, "[%s]", sec);
            insert(n, h);
            a = n;
        }
        int at = sectionEnd(a);
        while (at > a && !*skipWs(line[at - 1])) at--;          // before the blank lines that end the section
        if (at > a) insert(at++, "");
        // description: one "; " line per '\n'-separated part
        const char* h = help;
        while (h && *h) {
            const char* e = strchr(h, '\n');
            size_t len = e ? (size_t)(e - h) : strlen(h);
            char l[400];
            snprintf(l, sizeof l, "; %.*s", (int)len, h);
            insert(at++, l);
            h = e ? e + 1 : nullptr;
        }
        insert(at++, want);
        if (at < n && isHeader(line[at])) insert(at, "");        // blank line before the next section
    }
    bool save() {
        if (!changed) return true;
        wchar_t tmp[MAX_PATH + 8];
        swprintf(tmp, MAX_PATH + 8, L"%s.tmp", path);
        FILE* f = _wfopen(tmp, L"wb");
        if (!f) return false;
        for (int i = 0; i < n; i++) { fputs(line[i], f); fputs("\r\n", f); }
        bool ok = fclose(f) == 0;
        if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!ok) DeleteFileW(tmp);
        return ok;
    }
};

// ------------------------------------------------------------------ settings
enum SType { ST_INT, ST_FLOAT, ST_KEY, ST_STR, ST_PAD };
struct Setting {
    const char* section;
    const char* key;
    SType type;
    void* ptr;          // int* / float* / int* (virtual-key code) / char[size] / int* (PAD_* bits)
    int size;           // ST_STR buffer size
    const char* help;   // description written above the default ('\n' = new comment line)
    char def[200];      // built-in default as text (taken from *ptr the first time settings are loaded)
};

inline void settingText(const Setting& s, char* out, int n) {
    switch (s.type) {
    case ST_INT: snprintf(out, n, "%d", *(int*)s.ptr); break;
    case ST_FLOAT: snprintf(out, n, "%g", *(float*)s.ptr); break;
    case ST_KEY: keyName(*(int*)s.ptr, out, n); break;
    case ST_PAD: padName(*(int*)s.ptr, out, n); break;
    case ST_STR: snprintf(out, n, "%s", (char*)s.ptr); break;
    }
}
inline bool settingParse(const Setting& s, const char* v) {
    char* e;
    switch (s.type) {
    case ST_INT: { long x = strtol(v, &e, 0); if (e == v || *e) return false; *(int*)s.ptr = (int)x; return true; }
    case ST_FLOAT: { double x = strtod(v, &e); if (e == v || *e) return false; *(float*)s.ptr = (float)x; return true; }
    case ST_KEY: { int k = keyFromName(v); if (k < 0) return false; *(int*)s.ptr = k; return true; }
    case ST_PAD: { int k = padFromName(v); if (k < 0) return false; *(int*)s.ptr = k; return true; }
    case ST_STR: snprintf((char*)s.ptr, s.size, "%s", v); return true;
    }
    return false;
}

// ---- settings every camera shares (settings.ini). One table, so every game writes the same defaults.
struct SharedSettings {
    int open = VK_F5, exit = VK_ESCAPE, panel = VK_TAB, pause = 0;   // 0 = no key ("none")
    int forward = 'W', back = 'S', left = 'A', right = 'D', up = VK_SPACE, down = VK_CONTROL, zoomIn = 'Z', zoomOut = 'X',
        rollLeft = 'Q', rollRight = 'E', fast = VK_SHIFT, slow = VK_MENU, reset = 'R';
    int panelOnStart = 1, panelInFrame = 1;
    float wheelStep = 1.25f;
    char mouseLook[16] = "always";
    float mouseSens = 0.1f;    // degrees per mouse count
    int invertY = 0;
    float rollSpeed = 45.0f;   // degrees a second
    int freeRotation = 0;      // 1 = turns about the camera's own axes (no fixed up)
    int keepOnLevelChange = 1, pauseOnOpen = 1, keepLook = 1;
    int padOn = 1;             // controller (fc_pad.h)
    int padOpen = 0, padExit = PAD_B, padPanel = PAD_BACK, padPause = PAD_START, padUp = PAD_RT, padDown = PAD_LT,
        padZoomIn = PAD_A, padZoomOut = PAD_X, padRollLeft = PAD_LB, padRollRight = PAD_RB, padFast = PAD_LS,
        padSlow = PAD_RS, padReset = PAD_Y;
    float padLookSpeed = 120.0f, padDeadZone = 0.15f;
    int padInvertY = 0;
};
inline SharedSettings K;
inline SharedSettings g_fileK;   // the shared settings as the files have them, for what the player changed since (panel)
inline Setting kShared[] = {
    {"Keys", "Open", ST_KEY, &K.open, 0, "Camera on / off."},
    {"Keys", "Exit", ST_KEY, &K.exit, 0, "Return to the game."},
    {"Keys", "Panel", ST_KEY, &K.panel, 0, "Settings panel on / off while the camera is on."},
    {"Keys", "Pause", ST_KEY, &K.pause, 0, "Pause / unpause the game, e.g. F6. none = no key (use the settings panel instead)."},
    {"Keys", "Forward", ST_KEY, &K.forward, 0, "Hold to fly forward."},
    {"Keys", "Back", ST_KEY, &K.back, 0, "Hold to fly back."},
    {"Keys", "Left", ST_KEY, &K.left, 0, "Hold to fly left."},
    {"Keys", "Right", ST_KEY, &K.right, 0, "Hold to fly right."},
    {"Keys", "Up", ST_KEY, &K.up, 0, "Hold to move up."},
    {"Keys", "Down", ST_KEY, &K.down, 0, "Hold to move down."},
    {"Keys", "ZoomIn", ST_KEY, &K.zoomIn, 0, "Hold to zoom in."},
    {"Keys", "ZoomOut", ST_KEY, &K.zoomOut, 0, "Hold to zoom out."},
    {"Keys", "RollLeft", ST_KEY, &K.rollLeft, 0, "Hold to roll left."},
    {"Keys", "RollRight", ST_KEY, &K.rollRight, 0, "Hold to roll right."},
    {"Keys", "Fast", ST_KEY, &K.fast, 0, "Hold to fly faster, or to take bigger steps in the settings panel."},
    {"Keys", "Slow", ST_KEY, &K.slow, 0, "Hold to fly slower, or to take smaller steps in the settings panel."},
    {"Keys", "Reset", ST_KEY, &K.reset, 0, "Reset the selected row of the settings panel, shown or hidden."},
    {"Camera", "PanelOnStart", ST_INT, &K.panelOnStart, 0, "1 = show the settings panel when the camera is opened."},
    {"Camera", "PanelInFrame", ST_INT, &K.panelInFrame, 0, "1 = draw the settings panel as part of the game's picture, so it also shows in exclusive fullscreen.\n0 = draw it as a window on top of the game (windowed / borderless only)."},
    {"Camera", "WheelSpeedStep", ST_FLOAT, &K.wheelStep, 0, "How much each notch of the mouse wheel changes the flying speed (1.25 = 25% faster)."},
    {"Camera", "MouseLook", ST_STR, K.mouseLook, sizeof K.mouseLook, "always = the mouse looks around without holding a button.\nhold = only while the right button is held, in games that support it."},
    {"Camera", "MouseSensitivity", ST_FLOAT, &K.mouseSens, 0, "Mouse look speed."},
    {"Camera", "InvertY", ST_INT, &K.invertY, 0, "1 = invert mouse up / down."},
    {"Camera", "RollSpeed", ST_FLOAT, &K.rollSpeed, 0, "Roll speed, in degrees per second."},
    {"Camera", "FreeRotation", ST_INT, &K.freeRotation, 0, "0 = the horizon stays level when you look around.\n1 = turn freely in any direction, like a spaceship."},
    {"Camera", "KeepOnLevelChange", ST_INT, &K.keepOnLevelChange, 0, "1 = reopen the camera after a level change, in games that support it."},
    {"Camera", "PauseOnOpen", ST_INT, &K.pauseOnOpen, 0, "1 = pause the game while the camera is open."},
    {"Camera", "KeepLook", ST_INT, &K.keepLook, 0, "1 = keep the game's current picture effects (depth of field, colour, ...) when the camera is opened.\n0 = start without them."},
    {"Pad", "Enabled", ST_INT, &K.padOn, 0, "1 = fly with a controller. The game ignores it while the camera is open.\nLeft stick: fly, right stick: look, D-pad: select and change a row of the settings panel, shown or hidden."},
    {"Pad", "Open", ST_PAD, &K.padOpen, 0, "Camera on / off. Join buttons with + to need them held together, e.g. LS+RS. The game also sees these\nbuttons, so pick some it doesn't use.\nButtons: A, B, X, Y, LB, RB, LT, RT, LS, RS, Start, Back, Up, Down, Left, Right, None, or PlayStation\nnames (Cross, L1, L3, Options, ...)."},
    {"Pad", "Exit", ST_PAD, &K.padExit, 0, "Return to the game."},
    {"Pad", "Panel", ST_PAD, &K.padPanel, 0, "Settings panel on / off."},
    {"Pad", "Pause", ST_PAD, &K.padPause, 0, "Pause / unpause the game."},
    {"Pad", "Up", ST_PAD, &K.padUp, 0, "Hold to move up."},
    {"Pad", "Down", ST_PAD, &K.padDown, 0, "Hold to move down."},
    {"Pad", "ZoomIn", ST_PAD, &K.padZoomIn, 0, "Hold to zoom in."},
    {"Pad", "ZoomOut", ST_PAD, &K.padZoomOut, 0, "Hold to zoom out."},
    {"Pad", "RollLeft", ST_PAD, &K.padRollLeft, 0, "Hold to roll left."},
    {"Pad", "RollRight", ST_PAD, &K.padRollRight, 0, "Hold to roll right."},
    {"Pad", "Fast", ST_PAD, &K.padFast, 0, "Hold to fly faster, or to take bigger steps in the settings panel."},
    {"Pad", "Slow", ST_PAD, &K.padSlow, 0, "Hold to fly slower, or to take smaller steps in the settings panel."},
    {"Pad", "Reset", ST_PAD, &K.padReset, 0, "Reset the selected row of the settings panel, shown or hidden."},
    {"Pad", "LookSpeed", ST_FLOAT, &K.padLookSpeed, 0, "Right stick look speed, in degrees per second."},
    {"Pad", "DeadZone", ST_FLOAT, &K.padDeadZone, 0, "How far a stick has to move before it does anything (0.15 = 15%)."},
    {"Pad", "InvertY", ST_INT, &K.padInvertY, 0, "1 = invert right stick up / down."},
};
constexpr int kSharedCount = sizeof kShared / sizeof *kShared;

inline const char kSharedHeader[] =
    "; Viewpoint Freecam settings for every game.\r\n"
    "; To change a setting, remove the ';' in front of it and edit the value.\r\n"
    "; The values will be applied when the camera next opens.\r\n"
    "; To change it for one game only, put it in that game's file instead, under the same [section].\r\n"
    ";\r\n"
    "; Keys: F1-F24, A-Z, 0-9, Tab, Esc, Space, Enter, Shift, Ctrl, Alt, Insert, Delete, Home, End, PageUp,\r\n"
    "; PageDown, Up, Down, Left, Right, Numpad0-Numpad9, MiddleMouse, Mouse4, Mouse5, none.";

inline char g_game[48];   // this game's settings / log name, e.g. "TitanQuest"
inline char g_title[80];  // its name as players know it, e.g. "Titan Quest Anniversary Edition" (top of its settings file)

// A game's own default for a shared setting (e.g. No Man's Sky's FreeRotation=1): call before loadSettings. Its
// commented default goes into the game's file; lookup: game file > settings.ini > this > the built-in default.
struct GameDefault { const void* var; char text[40]; };
inline GameDefault g_gameDefaults[8];
inline int g_gameDefaultN;
inline void gameDefault(const void* var, const char* text) {
    if (g_gameDefaultN >= 8) return;
    g_gameDefaults[g_gameDefaultN].var = var;
    snprintf(g_gameDefaults[g_gameDefaultN].text, sizeof g_gameDefaults[0].text, "%s", text);
    g_gameDefaultN++;
}
inline const char* gameDefaultFor(const void* var) {
    for (int i = 0; i < g_gameDefaultN; i++) if (g_gameDefaults[i].var == var) return g_gameDefaults[i].text;
    return nullptr;
}

inline void settingsPaths(wchar_t* shared, wchar_t* game) {
    swprintf(shared, MAX_PATH, L"%s\\settings.ini", g_settingsDir);
    swprintf(game, MAX_PATH, L"%s\\%S.ini", g_settingsDir, g_game);
}
inline Setting* g_own;    // the list given to loadSettings, for reloadSettings
inline int g_ownN;
// Reads (and fills in) settings.ini and <game>.ini. Can be called again to re-read: every value first goes back to its
// built-in default (the value in its variable at the first call). `own` = this game's settings (its own file).
// Logs every value that differs from its default.
inline void readSettingsFiles(const char* game, Setting* own, int nOwn) {
    static bool first = true;   // first call: the variables hold the built-in defaults; later calls go back to them
    snprintf(g_game, sizeof g_game, "%s", game);
    g_own = own;
    g_ownN = nOwn;
    if (first) {
        for (int i = 0; i < kSharedCount; i++) settingText(kShared[i], kShared[i].def, sizeof kShared[i].def);
        for (int i = 0; i < nOwn; i++) settingText(own[i], own[i].def, sizeof own[i].def);
        first = false;
    }
    auto toDefaults = [&] {
        for (int i = 0; i < kSharedCount; i++) settingParse(kShared[i], kShared[i].def);
        for (int i = 0; i < nOwn; i++) settingParse(own[i], own[i].def);
    };
    if (!g_settingsDir[0] && !envDir(L"APPDATA", L"viewpoint-freecam", g_settingsDir, MAX_PATH)) {
        g_settingsDir[0] = 0;
        toDefaults();
        logf("settings: no %%APPDATA%% folder; built-in defaults used");
        return;
    }
    HANDLE mx = CreateMutexW(nullptr, FALSE, L"Local\\viewpoint-freecam-settings");
    if (mx) WaitForSingleObject(mx, 5000);
    wchar_t ps[MAX_PATH], pg[MAX_PATH];
    settingsPaths(ps, pg);
    IniText sh, gm;
    sh.load(ps);
    gm.load(pg);
    toDefaults();   // only now, with the files read: other threads may look at a setting meanwhile
    if (!sh.existed) sh.insert(0, kSharedHeader);
    if (!gm.existed) {
        char h[600];
        snprintf(h, sizeof h, "; Viewpoint Freecam settings for %s.\r\n"
                 "; To change a setting, remove the ';' in front of it and edit the value.\r\n"
                 "; The values will be applied when the camera next opens.\r\n"
                 "; Anything from settings.ini can also be put here, to change it for this game only.", g_title);
        gm.insert(0, h);
    }
    char v[600];
    for (int i = 0; i < kSharedCount; i++) {
        Setting& s = kShared[i];
        sh.ensureDefault(s.section, s.key, s.def, s.help);
        const char* gd = gameDefaultFor(s.ptr);
        if (gd) gm.ensureDefault(s.section, s.key, gd, "This game's default for the setting in settings.ini.");
        const char* from = nullptr;
        if (gm.get(s.section, s.key, v, sizeof v)) from = "game file";
        else if (sh.get(s.section, s.key, v, sizeof v)) from = "settings.ini";
        else if (gd) { snprintf(v, sizeof v, "%s", gd); from = "this game's default"; }
        if (!from) continue;
        if (!settingParse(s, v)) { logf("settings: [%s] %s=%s (%s) not understood; default %s kept", s.section, s.key, v, from, s.def); continue; }
        logf("settings: [%s] %s=%s (%s; default %s)", s.section, s.key, v, from, s.def);
    }
    for (int i = 0; i < nOwn; i++) {
        Setting& s = own[i];
        gm.ensureDefault(s.section, s.key, s.def, s.help);
        if (!gm.get(s.section, s.key, v, sizeof v)) continue;
        if (!settingParse(s, v)) { logf("settings: [%s] %s=%s not understood; default %s kept", s.section, s.key, v, s.def); continue; }
        logf("settings: [%s] %s=%s (default %s)", s.section, s.key, v, s.def);
    }
    bool ok1 = sh.save(), ok2 = gm.save();
    DWORD err = GetLastError();
    if (mx) { ReleaseMutex(mx); CloseHandle(mx); }
    if (!sh.existed || sh.changed || !gm.existed || gm.changed)
        logf("settings: %ls\\settings.ini %s, %s.ini %s", g_settingsDir, !sh.existed ? "created" : sh.changed ? "updated" : "read",
             game, !gm.existed ? "created" : gm.changed ? "updated" : "read");
    if (!ok1 || !ok2) logf("settings: writing a settings file failed (%lu)", err);
}
// game: file name without .ini; title: the game's name as players know it.
inline void loadSettings(const char* game, const char* title, Setting* own, int nOwn) {
    snprintf(g_title, sizeof g_title, "%s", title);
    readSettingsFiles(game, own, nOwn);
    g_fileK = K;
}

// Every camera calls this when the player opens it, then sets its live values (speed, field of view, ...) from the
// settings: opening always starts from the files, so nothing changed while flying survives closing the camera. Not
// called when the camera comes back by itself after a level change (KeepOnLevelChange). Before loadSettings: nothing.
inline void reloadSettings() {
    if (!g_game[0]) return;
    char game[sizeof g_game];
    snprintf(game, sizeof game, "%s", g_game);
    readSettingsFiles(game, g_own, g_ownN);
    g_fileK = K;
}

// Re-reads one of this game's settings from its file now (e.g. a console-command key, so the file can be edited while
// the game runs). Falls back to the default. Call loadSettings first.
inline void readSettingNow(Setting& s) {
    settingParse(s, s.def);
    if (!g_settingsDir[0]) return;
    wchar_t ps[MAX_PATH], pg[MAX_PATH];
    settingsPaths(ps, pg);
    IniText gm;
    gm.load(pg);
    char v[600];
    if (gm.get(s.section, s.key, v, sizeof v) && !settingParse(s, v))
        logf("settings: [%s] %s=%s not understood; default %s used", s.section, s.key, v, s.def);
}

// Re-reads one shared setting (given by its variable, e.g. &K.freeRotation) now: the game's file wins over settings.ini,
// as at start-up; falls back to the default. Call loadSettings first.
inline void readSharedVar(const void* var) {
    for (int i = 0; i < kSharedCount; i++) {
        Setting& s = kShared[i];
        if (s.ptr != var) continue;
        settingParse(s, s.def);
        if (!g_settingsDir[0]) return;
        wchar_t ps[MAX_PATH], pg[MAX_PATH];
        settingsPaths(ps, pg);
        IniText sh, gm;
        sh.load(ps);
        gm.load(pg);
        char v[600];
        const char* gd = gameDefaultFor(var);
        bool got = gm.get(s.section, s.key, v, sizeof v) || sh.get(s.section, s.key, v, sizeof v);
        if (!got && gd) { snprintf(v, sizeof v, "%s", gd); got = true; }
        if (got && !settingParse(s, v))
            logf("settings: [%s] %s=%s not understood; default %s used", s.section, s.key, v, s.def);
        return;
    }
}
inline void readSharedNow(int* var) { readSharedVar(var); *(int*)((char*)&g_fileK + ((char*)var - (char*)&K)) = *var; }
inline void readSharedNow(float* var) { readSharedVar(var); *(float*)((char*)&g_fileK + ((char*)var - (char*)&K)) = *var; }

}  // namespace fc
