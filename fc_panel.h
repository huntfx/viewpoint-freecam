// Shared free-camera code: the on-screen settings panel (Tab). Header-only; 32- and 64-bit; needs gdi32.lib.
//
// Painted with GDI over the game window's top-left, either into the game's own frame or as a separate window
// (fc_overlay.h decides). Call panelUpdate from the game thread once a frame.
//
// The game supplies the rows through PanelDef callbacks:
//   rows / rowName / rowCat   row list; a heading is drawn wherever rowCat changes
//   text(row)                 value shown on the right
//   change(row, dir, big)     ← / → pressed (dir -1 / +1; big = Shift held: the usual 5 steps)
//   reset(row)                R (Shift+R calls it for every row)
//   dim(row)                  optional: drawn grey (e.g. showing the game's own value)
//   resetView()               R while the panel is hidden: roll and zoom back to normal
//   shown(row)                optional: row left out (e.g. not available in this game / level)
//   view(ViewInfo&)           the camera's position and direction, for the Status block under the rows
//   pauseRow, paused(), togglePause()   the "Game" row (paused / running), if the camera can pause: the index of a row
//                             named PAUSE_ROW in the game's list; its text and keys are handled here, not by text() /
//                             change() / reset(). togglePause = what the Pause key does. Null = row left out
//   lookRow                   the look sensitivity row: the index of a row named LOOK_ROW. Shown and changed here: the
//                             mouse's, or the right stick's while a controller is used
//   status() / statusMax      optional: the game's own lines in the Status block, below the common ones (loading, memory...)
//   refresh()                 optional: called twice a second while shown, to gather status data
// Keys and controller: panelPoll() once a frame with fc::controls()'s result.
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

// ---- the parts every panel shows the same way (also used by panels that paint themselves: Redout, Gravel) ----
constexpr int STATUS_COMMON = 2, HELP_LINES = 3;
constexpr const wchar_t* PAUSE_ROW = L"Game";            // last row under Camera (or the first heading)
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
inline const wchar_t* lookName() { return g_padInUse ? L"Stick sensitivity" : L"Mouse sensitivity"; }
inline void lookText(wchar_t* v, int n) {
    if (g_padInUse) swprintf(v, n, L"%.3g\u00b0/s", K.padLookSpeed);
    else swprintf(v, n, L"%.3g\u00b0", K.mouseSens);
}
inline void lookChange(int dir, bool big) { (g_padInUse ? K.padLookSpeed : K.mouseSens) *= powf(1.1f, (float)(dir * (big ? 5 : 1))); }
// Back to the files' value; all = the one not shown too.
inline void lookReset(bool all) {
    if (all || g_padInUse) readSharedNow(&K.padLookSpeed);
    if (all || !g_padInUse) readSharedNow(&K.mouseSens);
}
// Once a frame while the panel shows: repaints it when the player picks up the other device.
inline void panelDevice() {
    static bool shownPad, shownSony;
    if (shownPad == g_padInUse && shownSony == pad::g_sonyRead) return;
    shownPad = g_padInUse; shownSony = pad::g_sonyRead;
    surfaceRedraw();
}

// The help lines for a controller, with the buttons as they are set; what has no button is left out.
inline void helpTextPad(wchar_t out[HELP_LINES][96], bool canPause) {
    struct Name { wchar_t t[48]; Name(int b) { padLabel(b, pad::g_sonyRead, t, 48); } };
    Name fast(K.padFast), reset(K.padReset), panel(K.padPanel), pause(K.padPause), exit(K.padExit), open(K.padOpen);
    for (int i = 0; i < HELP_LINES; i++) out[i][0] = 0;
    auto add = [&](int line, const wchar_t* fmt, const wchar_t* a = L"", const wchar_t* b = L"") {
        wchar_t w[96];
        _snwprintf_s(w, 96, _TRUNCATE, fmt, a, b);
        if (out[line][0]) wcsncat_s(out[line], 96, L"   ", _TRUNCATE);
        wcsncat_s(out[line], 96, w, _TRUNCATE);
    };
    add(0, L"D-pad: \u2191\u2193 select   \u2190\u2192 change");
    if (K.padFast) add(0, L"%s: \u00d75", fast.t);
    if (K.padReset) add(1, L"%s reset row", reset.t);
    if (K.padReset && K.padFast) add(1, L"%s+%s reset all", fast.t, reset.t);
    if (K.padPanel) add(1, L"%s hide", panel.t);
    if (canPause && K.padPause) add(2, L"%s pause/resume", pause.t);
    if (K.padExit && K.padOpen) add(2, L"%s / %s camera off", exit.t, open.t);
    else if (K.padExit || K.padOpen) add(2, L"%s camera off", K.padExit ? exit.t : open.t);
}
// The help lines at the bottom, with the keys (or the controller's buttons while one is used) as they are set.
inline void helpText(wchar_t out[HELP_LINES][96], bool canPause) {
    if (g_padInUse) { helpTextPad(out, canPause); return; }
    char panel[32], pause[32], open[32], exit[32];
    keyName(K.panel, panel, sizeof panel); keyName(K.pause, pause, sizeof pause);
    keyName(K.open, open, sizeof open); keyName(K.exit, exit, sizeof exit);
    wcscpy_s(out[0], L"\u2191\u2193 select   \u2190\u2192 change   Shift: \u00d75");
    swprintf(out[1], 96, L"R reset row   Shift+R reset all   %S hide", panel);
    if (canPause && K.pause) swprintf(out[2], 96, L"%S pause/resume   %S / %S camera off", pause, exit, open);
    else swprintf(out[2], 96, L"%S / %S camera off", exit, open);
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
    void (*change)(int row, int dir, bool big) = nullptr;
    void (*reset)(int row) = nullptr;
    void (*resetView)() = nullptr;
    bool (*dim)(int row) = nullptr;
    bool (*shown)(int row) = nullptr;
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
    auto line = [&](const wchar_t* name, const wchar_t* val, COLORREF c) {
        SetTextColor(mem, c);
        t = {pad * 2, y, rc.right - pad, y + lh};
        DrawTextW(mem, name, -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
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
        if (i == P.sel) {
            RECT sr = {pad / 2, y, rc.right - pad / 2, y + lh};
            HBRUSH sb = CreateSolidBrush(col::select);
            FillRect(mem, &sr, sb);
            DeleteObject(sb);
        }
        wchar_t v[64] = L"", w[80];
        panelRowText(i, v, 64);
        if (i == P.sel) { swprintf(w, 80, L"\u25C2 %s \u25B8", v); wcscpy_s(v, w); }
        line(panelRowName(i), v, i != d.pauseRow && i != d.lookRow && d.dim && d.dim(i) ? col::dim : col::text);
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
        for (int i = 0; i < n; i++) line(lines[i].name, lines[i].value, lines[i].color);
    }
    y += lh / 3;
    SetTextColor(mem, col::help);
    wchar_t help[HELP_LINES][96];
    helpText(help, panelCanPause());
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

// One key press for the panel: Up / Down select, Left / Right change, R reset. Returns true if the panel used it.
// repeat: the key is being held down (the pause row only takes the press itself, and R leaves it alone).
inline bool panelPress(int vk, bool big, bool repeat = false) {
    const PanelDef& d = P.def;
    if (!P.visible || d.rows <= 0) return false;
    if (!panelRowShown(P.sel)) {                       // selection on a row that went away
        for (int i = 0; i < d.rows; i++) if (panelRowShown(i)) { P.sel = i; break; }
    }
    switch (vk) {
    case VK_UP: { int n = d.rows; do P.sel = (P.sel + d.rows - 1) % d.rows; while (!panelRowShown(P.sel) && --n); break; }
    case VK_DOWN: { int n = d.rows; do P.sel = (P.sel + 1) % d.rows; while (!panelRowShown(P.sel) && --n); break; }
    case VK_LEFT: case VK_RIGHT:                       // on / off rows: either key flips
        if (P.sel == d.pauseRow ? !repeat : P.sel == d.lookRow || d.change != nullptr) {
            if (P.sel == d.pauseRow) d.togglePause();
            else if (P.sel == d.lookRow) lookChange(vk == VK_RIGHT ? 1 : -1, big);
            else d.change(P.sel, vk == VK_RIGHT ? 1 : -1, big);
            wchar_t v[64] = L"";
            panelRowText(P.sel, v, 64);
            logf("panel: %ls = %ls", panelRowName(P.sel), v);
        }
        break;
    case 'R':
        if (!d.reset) break;
        if (big) { for (int i = 0; i < d.rows; i++) if (i != d.pauseRow && i != d.lookRow) d.reset(i); lookReset(true); logf("panel: all rows reset"); }
        else if (P.sel != d.pauseRow) {
            if (P.sel == d.lookRow) lookReset(false);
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
    if (P.visible) panelDevice();
    if (P.visible && P.def.paused) {
        bool p = P.def.paused();
        if (p != P.wasPaused) { P.wasPaused = p; panelRedraw(); }
    }
    if (P.visible && now - P.lastRefresh >= 500) {
        P.lastRefresh = now;
        if (P.def.refresh) P.def.refresh();
        panelRedraw();
    }
}

// Once a frame while the camera is on and the game has focus: show / hide, then the panel's keys and buttons.
inline void panelPoll(const Controls& in) {
    if (in.panel) panelToggle();
    if (in.panelKey) panelPress(in.panelKey, in.fast, in.panelRepeat);
    if (in.reset && P.visible) panelPress('R', in.fast);
    else if (in.reset && P.def.resetView) { P.def.resetView(); logf("roll and zoom reset"); }
    panelFrame();
}

}  // namespace fc
