// Shared free-camera code: the on-screen settings panel (Tab). Header-only; 32- and 64-bit; needs gdi32.lib.
//
// Painted with GDI over the game window's top-left, either into the game's own frame or as a separate window
// (fc_overlay.h decides). Call panelUpdate from the game thread once a frame.
//
// The game supplies the rows through PanelDef callbacks:
//   rows / rowName / rowCat   row list; a heading is drawn wherever rowCat changes
//   text(row)                 value shown on the right
//   change(row, dir, steps)   ← / → pressed (dir -1 / +1; steps = 1, with Shift 5, with Alt 0.2: panelSteps()). text(row)
//                             should show enough decimals for 0.2 steps
//   reset(row)                R (Shift+R calls it for every row)
//   edited(row)               the value isn't the one reset(row) gives (differs()): drawn white, else grey. Not asked about
//                             pauseRow (always white) and lookRow
//   off(row)                  optional: row that can't do anything right now (e.g. a race-only effect outside a race):
//                             name and value both grey, skipped by the selection, never changed or reset. Also asked
//                             about pauseRow
//   shown(row)                optional: row left out (e.g. not available in this game / level)
//   view(ViewInfo&)           the camera's position and direction, for the Status block under the rows
//   pauseRow, paused(), togglePause()   the "Game" row (paused / running), if the camera can pause: the index of a row
//                             named PAUSE_ROW in the game's list; its text and keys are handled here, not by text() /
//                             change() / reset(). togglePause = what the Pause key does. Null = row left out
//   lookRow                   the look sensitivity row: the index of a row named LOOK_ROW. Shown and changed here: the
//                             mouse's, or the right stick's while a controller is used
//   status() / statusMax      optional: the game's own lines in the Status block, below the common ones (loading, memory...)
//   refresh()                 optional: called twice a second, to gather what status() and off() need
// The keys and buttons work the same while the panel is hidden, so a row can be changed with the panel out of the picture.
// Keys and controller: panelPoll() once a frame with fc::controls()'s result. A game whose window procedure gets the keys
// (KeysFromMessages) also calls panelKeyDown() from there.
#pragma once
#include "fc_controls.h"
#include "fc_settings.h"
#include "fc_overlay.h"
#include <math.h>
#include <wchar.h>

namespace fc {

struct PanelLine { const wchar_t* name; wchar_t value[80]; COLORREF color; };
// Position in the unit the panel shows speed in; heading in degrees growing to the right, pitch in degrees with up = +.
struct ViewInfo { double x = 0, y = 0, z = 0, heading = 0, pitch = 0; };

namespace col {
constexpr COLORREF text = RGB(235, 235, 240), dim = RGB(130, 130, 140), status = RGB(190, 190, 200),
                   amber = RGB(240, 200, 80), red = RGB(240, 90, 80), heading = RGB(240, 170, 60),
                   title = RGB(255, 255, 255), help = RGB(150, 150, 160), back = RGB(16, 18, 24),
                   select = RGB(60, 70, 100);
}

// ---- the parts every panel shows the same way ----
constexpr int STATUS_COMMON = 2, HELP_LINES = 3;
constexpr const wchar_t* PAUSE_ROW = L"Game";            // last row under Camera (or the first heading)
// How strong the depth of field is: the radius of the blur far behind the focus, in % of the picture's width. Moving the focus or
// zooming doesn't change it (a real lens' blur would). Changed by x BLUR_STEP a press.
constexpr const wchar_t* BLUR_ROW = L"Intensity";        // under Depth of field
constexpr float BLUR_STEP = 1.1f, BLUR_START = 0.25f;    // BLUR_START: where the game has no depth of field of its own
constexpr float BLUR_MAX = 1e9f;   // only keeps the numbers finite
inline const wchar_t* blurFmt(float blur) { return blur < 100 ? L"%.2f%%" : L"%.0f%%"; }
inline const wchar_t* pauseText(bool paused) { return paused ? L"paused" : L"running"; }
// Position, Heading / pitch. Returns the number of lines.
inline int commonStatus(PanelLine* o, const ViewInfo& v) {
    for (int i = 0; i < STATUS_COMMON; i++) o[i].color = col::status;
    o[0].name = L"Position";
    bool wide = fabs(v.x) >= 1e5 || fabs(v.y) >= 1e5 || fabs(v.z) >= 1e5;   // decimals wouldn't fit
    swprintf(o[0].value, 80, wide ? L"%.0f  %.0f  %.0f" : L"%.1f  %.1f  %.1f", v.x, v.y, v.z);
    o[1].name = L"Heading / pitch";
    int h = (int)lround(fmod(v.heading, 360.0));
    swprintf(o[1].value, 80, L"%d\u00b0  %ld\u00b0", (h + 360) % 360, lround(v.pitch));
    return STATUS_COMMON;
}
// The look sensitivity row: the setting of the device being used.
constexpr const wchar_t* LOOK_ROW = L"Look sensitivity";     // in a game's list; shown as lookName()
inline const wchar_t* lookName() { return g_padInUse ? L"Controller sensitivity" : L"Mouse sensitivity"; }
inline void lookText(wchar_t* v, int n) {
    if (g_padInUse) swprintf(v, n, L"%.3g\u00b0/s", K.padLookSpeed);
    else swprintf(v, n, L"%.3g\u00b0", K.mouseSens);
}
inline void lookChange(int dir, float steps) { (g_padInUse ? K.padLookSpeed : K.mouseSens) *= powf(1.1f, dir * steps); }
// Whether a row's value `a` is another than its starting value `b` (rounding aside).
inline bool differs(double a, double b) { return fabs(a - b) > fabs(b) * 1e-3 + 1e-4; }
inline bool rolled(double degrees) { return fabs(degrees) >= 0.05; }   // the rows show 0.1 degrees
inline double shownRoll(double degrees) { return rolled(degrees) ? degrees : 0; }   // no "-0.0" from rounding
inline bool lookEdited() {
    return g_padInUse ? differs(K.padLookSpeed, g_fileK.padLookSpeed) : differs(K.mouseSens, g_fileK.mouseSens);
}
inline bool freeEdited() { return !K.freeRotation != !g_fileK.freeRotation; }
// The one shown goes back to the files' value.
inline void lookReset() { readSharedNow(g_padInUse ? &K.padLookSpeed : &K.mouseSens); }
// Once a frame while the panel shows: repaints it when the player picks up the other device.
inline void panelDevice() {
    static bool shownPad, shownSony;
    if (shownPad == g_padInUse && shownSony == pad::g_sonyRead) return;
    shownPad = g_padInUse; shownSony = pad::g_sonyRead;
    surfaceRedraw();
}

// The help lines at the bottom: only what works the panel and closes the camera, with the keys (or the controller's
// buttons while one is used) as they are set. An action without one is left out.
inline void helpText(wchar_t out[HELP_LINES][96]) {
    enum { Reset, Panel, Exit, Open, N };
    const int keys[N] = {K.reset, K.panel, K.exit, K.open}, buttons[N] = {K.padReset, K.padPanel, K.padExit, K.padOpen};
    const int* set = g_padInUse ? buttons : keys;
    wchar_t name[N][48];
    for (int i = 0; i < N; i++) {
        if (g_padInUse) { padLabel(set[i], pad::g_sonyRead, name[i], 48); continue; }
        char k[32];
        keyName(set[i], k, sizeof k);
        swprintf(name[i], 48, L"%S", k);
    }
    for (int i = 0; i < HELP_LINES; i++) out[i][0] = 0;
    auto add = [&](int line, const wchar_t* fmt, const wchar_t* a = L"", const wchar_t* b = L"") {
        wchar_t w[96];
        _snwprintf_s(w, 96, _TRUNCATE, fmt, a, b);
        if (out[line][0]) wcsncat_s(out[line], 96, L"   ", _TRUNCATE);
        wcsncat_s(out[line], 96, w, _TRUNCATE);
    };
    add(0, g_padInUse ? L"D-pad: \u2191\u2193 select   \u2190\u2192 change" : L"\u2191\u2193 select   \u2190\u2192 change");
    if (set[Reset]) add(1, L"%s reset row", name[Reset]);
    if (set[Panel]) add(1, L"%s hide", name[Panel]);
    if (set[Exit] && set[Open]) add(2, L"%s / %s return to game", name[Exit], name[Open]);
    else if (set[Exit] || set[Open]) add(2, L"%s return to game", name[set[Exit] ? Exit : Open]);
}

// ---- selection: only rows that can be used now (usable(row)) ----
// The next usable row up (-1) or down (+1), going round at the ends; `sel` if there is no other.
template <class F> int stepRow(int sel, int rows, int dir, F usable) {
    for (int k = 1; k < rows; k++) {
        int i = (sel + dir * k % rows + rows) % rows;
        if (usable(i)) return i;
    }
    return sel;
}
// `sel` if it's usable, else the first usable row below it, else the nearest above.
template <class F> int nearRow(int sel, int rows, F usable) {
    for (int i = sel; i < rows; i++) if (usable(i)) return i;
    for (int i = sel - 1; i >= 0; i--) if (usable(i)) return i;
    return sel;
}

// The panel's first line, the same in every camera.
inline void panelTitle(wchar_t (&out)[64], const wchar_t* game) {
    swprintf(out, 64, L"Viewpoint Freecam - %s", game);
}

struct PanelDef {
    const wchar_t* game = L"";                           // the game's name, for the title (panelTitle)
    int rows = 0;
    const wchar_t* const* rowName = nullptr;
    const wchar_t* const* rowCat = nullptr;
    void (*text)(int row, wchar_t* v, int n) = nullptr;
    void (*change)(int row, int dir, float steps) = nullptr;
    void (*reset)(int row) = nullptr;
    bool (*edited)(int row) = nullptr;
    bool (*shown)(int row) = nullptr;
    bool (*off)(int row) = nullptr;
    void (*view)(ViewInfo& v) = nullptr;
    bool (*paused)() = nullptr;
    void (*togglePause)() = nullptr;
    int pauseRow = -1;
    int lookRow = -1;
    int statusMax = 0;                                   // lines status() fills (sets the panel height)
    int (*status)(PanelLine* out, int max) = nullptr;
    void (*refresh)() = nullptr;
    int widthEm = 21;                                    // width in font heights
};

struct PanelState {
    PanelDef def;
    bool visible = false;
    int sel = 0;
    bool wasPaused = false;      // paused() last frame (a change repaints at once)
    HFONT font = nullptr, bold = nullptr;
    int fontH = 0;
    DWORD lastRefresh = 0;
};
inline PanelState P;

inline bool panelCanPause() { return P.def.paused && P.def.togglePause; }
inline bool panelRowShown(int i) {
    if (i == P.def.pauseRow && !panelCanPause()) return false;
    return !P.def.shown || P.def.shown(i);
}
inline bool panelRowUsable(int i) { return panelRowShown(i) && !(P.def.off && P.def.off(i)); }
inline bool panelRowEdited(int i) {
    return i == P.def.pauseRow || (i == P.def.lookRow ? lookEdited() : P.def.edited && P.def.edited(i));
}
inline void panelRowText(int i, wchar_t* v, int n) {
    if (i == P.def.pauseRow) wcscpy_s(v, n, pauseText(P.def.paused()));
    else if (i == P.def.lookRow) lookText(v, n);
    else if (P.def.text) P.def.text(i, v, n);
}
inline const wchar_t* panelRowName(int i) { return i == P.def.lookRow ? lookName() : P.def.rowName[i]; }
inline void panelRedraw() { surfaceRedraw(); }

// Lines in the Status block, heading not counted (0 = no block).
inline int panelStatusLines() {
    const PanelDef& d = P.def;
    return (d.view ? STATUS_COMMON : 0) + (d.status ? d.statusMax : 0);
}

inline void panelPaint(HDC mem, int w, int h) {
    const PanelDef& d = P.def;
    RECT rc = {0, 0, w, h};
    HBRUSH bg = CreateSolidBrush(col::back);
    FillRect(mem, &rc, bg);
    DeleteObject(bg);
    SetBkMode(mem, TRANSPARENT);
    int lh = P.fontH + P.fontH / 3, pad = P.fontH / 2, y = pad;
    RECT t;
    auto heading = [&](const wchar_t* s, COLORREF c) {
        SelectObject(mem, P.bold);
        SetTextColor(mem, c);
        t = {pad, y, rc.right - pad, y + lh};
        DrawTextW(mem, s, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SelectObject(mem, P.font);
        y += lh;
    };
    auto line = [&](const wchar_t* name, const wchar_t* val, COLORREF c, COLORREF cv) {
        SetTextColor(mem, c);
        t = {pad * 2, y, rc.right - pad, y + lh};
        DrawTextW(mem, name, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        SetTextColor(mem, cv);
        if (val) DrawTextW(mem, val, -1, &t, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    };
    wchar_t title[64];
    panelTitle(title, d.game);
    heading(title, col::title);
    const wchar_t* cat = nullptr;
    for (int i = 0; i < d.rows; i++) {
        if (!panelRowShown(i)) continue;
        if (!cat || wcscmp(cat, d.rowCat[i]) != 0) {
            cat = d.rowCat[i];
            y += lh / 4;
            heading(cat, col::heading);
        }
        bool off = !panelRowUsable(i), sel = i == P.sel && !off;
        if (sel) {
            RECT sr = {pad / 2, y, rc.right - pad / 2, y + lh};
            HBRUSH sb = CreateSolidBrush(col::select);
            FillRect(mem, &sr, sb);
            DeleteObject(sb);
        }
        wchar_t v[64] = L"", w[80];
        panelRowText(i, v, 64);
        if (sel) { swprintf(w, 80, L"\u25C2 %s \u25B8", v); wcscpy_s(v, w); }
        line(panelRowName(i), v, off ? col::dim : col::text, off || !panelRowEdited(i) ? col::dim : col::text);
    }
    if (panelStatusLines() > 0) {
        PanelLine lines[32];
        int n = 0;
        if (d.view) {
            ViewInfo v;
            d.view(v);
            n = commonStatus(lines, v);
        }
        if (d.status) n += d.status(lines + n, d.statusMax < 32 - n ? d.statusMax : 32 - n);
        y += lh / 4;
        heading(L"Status", col::heading);
        for (int i = 0; i < n; i++) line(lines[i].name, lines[i].value, lines[i].color, lines[i].color);
    }
    y += lh / 3;
    SetTextColor(mem, col::help);
    wchar_t help[HELP_LINES][96];
    helpText(help);
    for (int i = 0; i < HELP_LINES; i++) {
        t = {pad, y, rc.right - pad, y + lh};
        DrawTextW(mem, help[i], -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
}

inline int panelHeight() {
    const PanelDef& d = P.def;
    int lh = P.fontH + P.fontH / 3, cats = 0, rows = 0;
    const wchar_t* cat = nullptr;
    for (int i = 0; i < d.rows; i++) {
        if (!panelRowShown(i)) continue;
        rows++;
        if (!cat || wcscmp(cat, d.rowCat[i]) != 0) { cat = d.rowCat[i]; cats++; }
    }
    int status = panelStatusLines(), gaps = cats;
    if (status > 0) { status++; gaps++; }                // + its heading
    return P.fontH + lh * (1 + rows + cats + status + HELP_LINES) + gaps * lh / 4 + lh / 3;
}

// Shows / hides / moves the panel to `game`'s client top-left. Game thread, once per frame. `want` = the camera is on
// (the panel also needs P.visible).
inline void panelUpdate(HWND game, bool want) {
    want = want && P.visible && game;
    if (want) {
        RECT cr;
        GetClientRect(game, &cr);
        int fh = cr.bottom / 48;
        if (fh < 13) fh = 13;
        if (fh > 32) fh = 32;
        int oldFh = P.fontH;                             // a long panel is made to fit the window
        for (P.fontH = fh; fh > 8 && panelHeight() + 2 * fh > cr.bottom; P.fontH = fh) fh--;
        P.fontH = oldFh;
        if (!P.font || fh != P.fontH) {
            if (P.font) DeleteObject(P.font);
            if (P.bold) DeleteObject(P.bold);
            P.fontH = fh;
            P.font = CreateFontW(-fh, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            P.bold = CreateFontW(-fh, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            surfaceRedraw();
        }
    }
    int m = P.fontH;
    surfaceUpdate(game, want, m, m, P.fontH * P.def.widthEm, want ? panelHeight() : 0, panelPaint);
}

inline void panelToggle() {
    P.visible = !P.visible;
    logf("settings panel %s", P.visible ? "shown" : "hidden");
}

// Moves the selection off a row that can't be used any more.
inline void panelSettle() {
    int i = P.def.rows > 0 ? nearRow(P.sel, P.def.rows, panelRowUsable) : P.sel;
    if (i != P.sel) { P.sel = i; panelRedraw(); }
}

constexpr int PANEL_RESET = 'R';   // for panelPress, whatever the Reset key is set to

// One press for the panel: Up / Down select, Left / Right change, PANEL_RESET. Returns true if the panel used it.
// repeat: the key is being held down (the pause row only takes the press itself, and a reset leaves it alone).
inline bool panelPress(int vk, float steps, bool repeat = false) {
    const PanelDef& d = P.def;
    if (d.rows <= 0) return false;
    if (!panelRowUsable(P.sel) && (vk == VK_LEFT || vk == VK_RIGHT || vk == PANEL_RESET)) {
        panelSettle();                                 // the press was meant for the row that just went, not the new one
        return true;
    }
    switch (vk) {
    case VK_UP: P.sel = stepRow(P.sel, d.rows, -1, panelRowUsable); break;
    case VK_DOWN: P.sel = stepRow(P.sel, d.rows, 1, panelRowUsable); break;
    case VK_LEFT: case VK_RIGHT:                       // on / off rows: either key flips
        if (P.sel == d.pauseRow ? !repeat : P.sel == d.lookRow || d.change != nullptr) {
            if (P.sel == d.pauseRow) d.togglePause();
            else if (P.sel == d.lookRow) lookChange(vk == VK_RIGHT ? 1 : -1, steps);
            else d.change(P.sel, vk == VK_RIGHT ? 1 : -1, steps);
            wchar_t v[64] = L"";
            panelRowText(P.sel, v, 64);
            logf("panel: %ls = %ls", panelRowName(P.sel), v);
        }
        break;
    case PANEL_RESET:
        if (!d.reset) break;
        if (P.sel != d.pauseRow) {
            if (P.sel == d.lookRow) lookReset();
            else d.reset(P.sel);
            logf("panel: %ls reset", panelRowName(P.sel));
        }
        break;
    default: return false;
    }
    panelRedraw();
    return true;
}

// The twice-a-second refresh, and at once when the game is paused / resumed (panelPoll calls it).
inline void panelFrame() {
    DWORD now = GetTickCount();
    panelDevice();
    panelSettle();
    if (P.def.paused) {
        bool p = P.def.paused();
        if (p != P.wasPaused) { P.wasPaused = p; panelRedraw(); }
    }
    if (now - P.lastRefresh >= 500) {
        P.lastRefresh = now;
        if (P.def.refresh) P.def.refresh();
        panelRedraw();
    }
}

// A key press from the game's window procedure while the camera is on (the Panel key is the caller's: panelToggle).
inline void panelKeyDown(int vk, bool repeat) {
    if (sameKey(vk, K.reset)) { if (!repeat) panelPress(PANEL_RESET, 1); }
    else if (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT) panelPress(vk, panelSteps(), repeat);
}

// Once a frame while the camera is on and the game has focus: show / hide, then the panel's keys and buttons.
inline void panelPoll(const Controls& in) {
    if (in.panel) panelToggle();
    if (in.panelKey) panelPress(in.panelKey, in.steps, in.panelRepeat);
    if (in.reset) panelPress(PANEL_RESET, 1);
    panelFrame();
}

}  // namespace fc
