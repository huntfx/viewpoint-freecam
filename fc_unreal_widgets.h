// Shared free-camera code for Unreal Engine games: hiding the on-screen (UMG) widgets, menus and HUD, and showing them again.
// Included by fc_unreal_417.h and fc_unreal_426.h; see fc_unreal.h.
//
// Before it: OFF_GVC_OVERLAY / _OVERLAYREF / _LAYERMGR / _LAYERMGRREF, SLATE_SETVISIBILITY, and VisValue, the type the engine
// version keeps an EVisibility in (u32 in 4.17, u8 later).
#pragma once
#include "fc_unreal.h"

// Written per engine version: whether a widget's reference controller still holds it, and the widget to hide (with its
// controller and what it is, for the log), null if none is recognised.
static bool ref_alive(void* ref);
static void* widgets_root(void* vp, void** refOut, const char** what);

const VisValue VIS_VISIBLE = 0x19, VIS_HIDDEN = 0x04;
static struct {
    void* vp;        // viewport client the widget belongs to
    void* ref;       // its reference controller (checked again before touching the widget)
    void* widget;    // the SWidget that was hidden
    VisValue restore;   // its visibility before
    bool hidden;
} W;

// Visible, Collapsed, Hidden, HitTestInvisible, SelfHitTestInvisible
static bool valid_vis(u32 v) { return v == 0x19 || v == 2 || v == 4 || v == 1 || v == 0x11; }

// SWidget::SetVisibility takes a TAttribute<EVisibility> by address: {value, bool bIsSet, empty getter delegate}.
static void slate_set_vis(void* widget, VisValue v) {
    alignas(16) u8 attr[0x80] = {};
    *(VisValue*)attr = v;
    attr[sizeof v] = 1;
    ((void (*)(void*, void*))(*(void***)widget)[SLATE_SETVISIBILITY / 8])(widget, attr);
}

// The widget's own visibility is found by comparing its memory before and after hiding it.
static void widgets_hide(void* vp) {
    if (W.hidden || !vp) return;
    __try {
        void* ref = nullptr;
        const char* what = "";
        u8* w = (u8*)widgets_root(vp, &ref, &what);
        if (!w) return;
        const int N = 0x300, S = sizeof(VisValue);
        static u8 before[N];
        memcpy(before, w, N);
        slate_set_vis(w, VIS_HIDDEN);
        int found = -1;
        for (int i = 0x18; i + S < N && found < 0; i += S) {   // behind the vtable and the pointer to itself
            VisValue was = *(VisValue*)(before + i);
            if (*(VisValue*)(w + i) == VIS_HIDDEN && was != VIS_HIDDEN && valid_vis(was) && w[i + S] == 1) found = i;
        }
        W.vp = vp; W.ref = ref; W.widget = w; W.hidden = true;
        W.restore = found >= 0 ? *(VisValue*)(before + found) : VIS_VISIBLE;
        if (found >= 0) logf("widgets hidden (%s; visibility field +0x%x was 0x%02x)", what, found, W.restore);
        else logf("widgets hidden (%s; previous visibility not found, will set Visible at switch-off)", what);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx hiding the widgets", GetExceptionCode());
    }
}

static void widgets_show() {
    if (!W.hidden) return;
    W.hidden = false;
    __try {
        void* engine = *g_gengine;
        void* vp = engine ? rd(engine, OFF_ENGINE_GAMEVIEWPORT) : nullptr;
        if (vp != W.vp || (rd(vp, OFF_GVC_LAYERMGRREF) != W.ref && rd(vp, OFF_GVC_OVERLAYREF) != W.ref) || !ref_alive(W.ref)) {
            logf("widgets: viewport or widget changed, nothing to show again");
            return;
        }
        slate_set_vis(W.widget, W.restore);
        logf("widgets shown (visibility 0x%02x)", W.restore);
    } __except (ex_filter(GetExceptionCode())) {
        logf("exception 0x%08lx showing the widgets", GetExceptionCode());
    }
}
