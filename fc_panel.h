// Shared free-camera code: the on-screen settings panel (Tab). Header-only; 32- and 64-bit; needs gdi32.lib.
//
// An owned popup window over the game window's top-left: layered (220/255 opaque), click-through, never takes focus,
// painted with GDI into a memory bitmap. Create / move it from the game thread (panelUpdate each frame); the game's
// own message pump then dispatches its paint messages. A separate window, so it shows in windowed / borderless mode
// only, not in exclusive fullscreen.
//
// The game supplies the rows through PanelDef callbacks:
//   rows / rowName / rowCat   row list; a heading is drawn wherever rowCat changes
//   text(row)                 value shown on the right
//   change(row, dir, big)     ← / → pressed (dir -1 / +1; big = Shift held: the usual 5 steps)
//   reset(row)                R (Shift+R calls it for every row)
//   dim(row)                  optional: drawn grey (e.g. showing the game's own value)
//   shown(row)                optional: row left out (e.g. not available in this game / level)
//   statusTitle / status()    optional read-only block under the rows (loading, memory, frame time...)
//   refresh()                 optional: called twice a second while shown, to gather status data
// Keys: either poll with panelPoll() once a frame (games whose keyboard input is already held back from the game),
// or pass WM_KEYDOWN presses to panelPress() (games where the DLL filters window messages).
#pragma once
#include "fc_input.h"
#include "fc_settings.h"
#include <wchar.h>

namespace fc {

struct PanelLine { const wchar_t* name; wchar_t value[80]; COLORREF color; };

namespace col {
constexpr COLORREF text = RGB(235, 235, 240), dim = RGB(130, 130, 140), status = RGB(190, 190, 200),
                   amber = RGB(240, 200, 80), red = RGB(240, 90, 80), heading = RGB(240, 170, 60),
                   title = RGB(255, 255, 255), help = RGB(150, 150, 160), back = RGB(16, 18, 24),
                   select = RGB(60, 70, 100);
}

struct PanelDef {
    const wchar_t* title = L"Free camera";
    int rows = 0;
    const wchar_t* const* rowName = nullptr;
    const wchar_t* const* rowCat = nullptr;
    void (*text)(int row, wchar_t* v, int n) = nullptr;
    void (*change)(int row, int dir, bool big) = nullptr;
    void (*reset)(int row) = nullptr;
    bool (*dim)(int row) = nullptr;
    bool (*shown)(int row) = nullptr;
    const wchar_t* statusTitle = nullptr;
    int statusMax = 0;                                   // most lines status() fills (sets the panel height)
    int (*status)(PanelLine* out, int max) = nullptr;
    void (*refresh)() = nullptr;
    const wchar_t* const* help = nullptr;                // null = the standard two help lines
    int helpLines = 0;
    int widthEm = 21;                                    // width in font heights
};

struct PanelState {
    PanelDef def;
    bool visible = false;
    int sel = 0;
    float frameMs = 0;           // smoothed frame time (panelPoll / panelFrame)
    HWND wnd = nullptr, owner = nullptr;
    HFONT font = nullptr, bold = nullptr;
    int fontH = 0;
    RECT at = {};
    DWORD lastRefresh = 0;
};
inline PanelState P;

inline bool panelRowShown(int i) { return !P.def.shown || P.def.shown(i); }
inline void panelRedraw() { if (P.wnd && IsWindowVisible(P.wnd)) InvalidateRect(P.wnd, nullptr, FALSE); }

inline void panelKeyName(wchar_t* out, int n) {
    char k[32];
    keyName(K.panel, k, sizeof k);
    swprintf(out, n, L"%S", k);
}

inline void panelPaint(HWND h) {
    const PanelDef& d = P.def;
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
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
    heading(d.title, col::title);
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
        if (d.text) d.text(i, v, 64);
        if (i == P.sel) { swprintf(w, 80, L"\u25C2 %s \u25B8", v); wcscpy_s(v, w); }
        line(d.rowName[i], v, d.dim && d.dim(i) ? col::dim : col::text);
    }
    if (d.status && d.statusMax > 0) {
        PanelLine lines[32];
        int n = d.status(lines, d.statusMax < 32 ? d.statusMax : 32);
        y += lh / 4;
        if (d.statusTitle) heading(d.statusTitle, col::heading);
        for (int i = 0; i < n; i++) line(lines[i].name, lines[i].value, lines[i].color);
    }
    y += lh / 3;
    SetTextColor(mem, col::help);
    wchar_t kn[32], last[96];
    panelKeyName(kn, 32);
    swprintf(last, 96, L"R reset row   Shift+R reset all   %s hide", kn);
    const wchar_t* stdHelp[] = {L"\u2191\u2193 select   \u2190\u2192 change   Shift: \u00d75", last};
    const wchar_t* const* help = d.help ? d.help : stdHelp;
    int nh = d.help ? d.helpLines : 2;
    for (int i = 0; i < nh; i++) {
        t = {pad, y, rc.right - pad, y + lh};
        DrawTextW(mem, help[i], -1, &t, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        y += lh;
    }
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
}

inline LRESULT CALLBACK panelProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: panelPaint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return HTTRANSPARENT;
    }
    return DefWindowProcW(h, msg, wp, lp);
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
    int status = 0, gaps = cats;
    if (d.status && d.statusMax > 0) { status = d.statusMax + (d.statusTitle ? 1 : 0); gaps++; }
    int help = d.help ? d.helpLines : 2;
    return P.fontH + lh * (1 + rows + cats + status + help) + gaps * lh / 4 + lh / 3;
}

// Shows / hides / moves the panel to `game`'s client top-left. Game thread, once per frame. `want` = the camera is on
// (the panel also needs P.visible).
inline void panelUpdate(HWND game, bool want) {
    want = want && P.visible && game && !IsIconic(game);
    if (!want) {
        if (P.wnd && IsWindowVisible(P.wnd)) ShowWindow(P.wnd, SW_HIDE);
        return;
    }
    RECT cr;
    GetClientRect(game, &cr);
    int fh = cr.bottom / 48;
    if (fh < 13) fh = 13;
    if (fh > 32) fh = 32;
    if (!P.wnd || fh != P.fontH) {
        if (P.font) DeleteObject(P.font);
        if (P.bold) DeleteObject(P.bold);
        P.fontH = fh;
        P.font = CreateFontW(-fh, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        P.bold = CreateFontW(-fh, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    }
    if (P.wnd && P.owner != game) { DestroyWindow(P.wnd); P.wnd = nullptr; }   // game made a new window
    if (!P.wnd) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = panelProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FreecamPanel";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        P.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                L"FreecamPanel", P.def.title, WS_POPUP, 0, 0, 10, 10, game, nullptr, wc.hInstance,
                                nullptr);
        if (!P.wnd) { logf("settings panel: CreateWindowEx failed (%lu)", GetLastError()); P.visible = false; return; }
        P.owner = game;
        P.at = {};
        SetLayeredWindowAttributes(P.wnd, 0, 220, LWA_ALPHA);
        logf("settings panel window %p created", P.wnd);
    }
    POINT o = {0, 0};
    ClientToScreen(game, &o);
    int m = P.fontH;
    RECT at = {o.x + m, o.y + m, o.x + m + P.fontH * P.def.widthEm, o.y + m + panelHeight()};
    if (memcmp(&at, &P.at, sizeof at) != 0 || !IsWindowVisible(P.wnd)) {
        P.at = at;
        SetWindowPos(P.wnd, HWND_TOP, at.left, at.top, at.right - at.left, at.bottom - at.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(P.wnd, nullptr, FALSE);
    }
}

inline void panelToggle() {
    P.visible = !P.visible;
    logf("settings panel %s", P.visible ? "shown" : "hidden");
}

// One key press for the panel: Up / Down select, Left / Right change, R reset. Returns true if the panel used it.
inline bool panelPress(int vk, bool big) {
    const PanelDef& d = P.def;
    if (!P.visible || d.rows <= 0) return false;
    if (!panelRowShown(P.sel)) {                       // selection on a row that went away
        for (int i = 0; i < d.rows; i++) if (panelRowShown(i)) { P.sel = i; break; }
    }
    switch (vk) {
    case VK_UP: { int n = d.rows; do P.sel = (P.sel + d.rows - 1) % d.rows; while (!panelRowShown(P.sel) && --n); break; }
    case VK_DOWN: { int n = d.rows; do P.sel = (P.sel + 1) % d.rows; while (!panelRowShown(P.sel) && --n); break; }
    case VK_LEFT: case VK_RIGHT:                       // on / off rows: either key flips
        if (d.change) {
            d.change(P.sel, vk == VK_RIGHT ? 1 : -1, big);
            wchar_t v[64] = L"";
            if (d.text) d.text(P.sel, v, 64);
            logf("panel: %ls = %ls", d.rowName[P.sel], v);
        }
        break;
    case 'R':
        if (!d.reset) break;
        if (big) { for (int i = 0; i < d.rows; i++) d.reset(i); logf("panel: all rows reset"); }
        else { d.reset(P.sel); logf("panel: %ls reset", d.rowName[P.sel]); }
        break;
    default: return false;
    }
    panelRedraw();
    return true;
}

// Frame time and the twice-a-second refresh; call once a frame while the camera is on (panelPoll does it too).
inline void panelFrame(float dt) {
    if (dt > 0) P.frameMs = P.frameMs > 0 ? P.frameMs * 0.9f + dt * 1000 * 0.1f : dt * 1000;
    DWORD now = GetTickCount();
    if (P.visible && now - P.lastRefresh >= 500) {
        P.lastRefresh = now;
        if (P.def.refresh) P.def.refresh();
        panelRedraw();
    }
}

// Polled keys, once a frame while the camera is on and the game has focus: show / hide key (K.panel), then the panel keys
// with held-key repeat (not for R).
inline void panelPoll(float dt) {
    static Press toggle;
    if (toggle(K.panel)) panelToggle();
    static const int vks[5] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, 'R'};
    static Repeat rep[5];
    bool big = down(VK_SHIFT);
    for (int k = 0; k < 5; k++) {
        bool fire = rep[k](vks[k], k < 4);
        if (fire && P.visible) panelPress(vks[k], big);
    }
    panelFrame(dt);
}

}  // namespace fc
