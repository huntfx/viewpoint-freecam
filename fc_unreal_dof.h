// Shared free-camera code: Unreal's depth of field. Header-only; include it after freecam_common.h.
//
// The lens for an Intensity (fc_panel.h, BLUR_ROW), by the engine's own formula: focal length F = sensor width / (2 tan(fov / 2)),
// blur diameter far behind the focus = F^2 / (f-number (focal distance - F)).
//   fc::blurOf(..), fc::blurFstop(..)
//
// The limits on the blur's size (4.21 to 4.27):
// However strong the lens, the renderer stops at r.DOF.Kernel.MaxForegroundRadius / MaxBackgroundRadius (default 0.025: 2.5%
// of the screen's width). They're raised straight in memory instead of through the console, which would stop the game's own
// graphics settings from changing them afterwards.
// Small blurs: with r.DOF.Recombine.Quality 0 (post-processing quality below Epic) a pixel is either sharp or fully blurred, so a
// radius under 2 to 3 pixels isn't drawn at all. 1 is Epic's.
// Bright spots (neon): blurred as sprites of their own from a radius of r.DOF.Scatter.MinCocRadius pixels (3), which shows as a
// hard edge along a glowing line. Lowered to 1, where the blur is too small for the switch to show.
// The settings are found from the code registering them: after `lea rdx, <name>` it calls AsVariableFloat / AsVariableInt
// (`call [rdx+..]`) and stores the result with `mov [rip+..], rax`. That points to two numbers: the game thread's
// value and the render thread's.
//   fc::blurLimitFind()        once, at startup
//   fc::blurLimitRaise(on)     every frame while the camera is on; false when it goes off (puts the game's values back)
#pragma once
#include <windows.h>
#include <string.h>
#include <math.h>
#include "fc_log.h"

namespace fc {

constexpr float BLUR_FSTOP = 4, BLUR_SENSOR = 24.576f;   // the engine's default lens (sensor width in mm)
// f-number <-> intensity, the same formula both ways. dist: focal distance in cm; fov: horizontal, in degrees.
inline float lensSwap(float v, float dist, float fov, float sensor) {
    double F = sensor / (2 * tan(fov * 3.14159265358979 / 360));
    double gap = dist * 10.0 - F;                        // a focus closer than the focal length has no picture
    return (float)(100 * F * F / (2.0 * sensor * v * (gap > 1 ? gap : 1)));
}
inline float blurOf(float fstop, float dist, float fov, float sensor = BLUR_SENSOR) { return fstop > 0 ? lensSwap(fstop, dist, fov, sensor) : BLUR_START; }
inline float blurFstop(float blur, float dist, float fov) { return lensSwap(blur, dist, fov, BLUR_SENSOR); }

const float BLUR_RADIUS_MAX = 0.1f;   // of the screen's width; the bigger the blur, the grainier and the slower to draw

// Values as raw bits: floats from 0 up sort the same way as their bits, so whole numbers and floats share the code below.
struct BlurLimit { const wchar_t* name; bool whole; int want, most; int** ref; int game[2]; bool raised; bool lower; };   // most: a larger value isn't the setting
inline int blurBits(float v) { int i; memcpy(&i, &v, 4); return i; }
inline BlurLimit g_blurLimit[4] = {{L"r.DOF.Kernel.MaxForegroundRadius", false, blurBits(BLUR_RADIUS_MAX), blurBits(1)},
                                   {L"r.DOF.Kernel.MaxBackgroundRadius", false, blurBits(BLUR_RADIUS_MAX), blurBits(1)},
                                   {L"r.DOF.Recombine.Quality", true, 1, 10},
                                   {L"r.DOF.Scatter.MinCocRadius", false, blurBits(1), blurBits(100), nullptr, {}, false, true}};
inline double blurShown(const BlurLimit& b, int v) { float f; memcpy(&f, &v, 4); return b.whole ? v : f; }

inline void blurLimitFind(BYTE* base = (BYTE*)GetModuleHandleW(nullptr)) {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    BYTE* end = base + nt->OptionalHeader.SizeOfImage;
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (memcmp(s->Name, ".text", 5) != 0 || s->Misc.VirtualSize < 0x200) continue;
        BYTE* lo = base + s->VirtualAddress;
        BYTE* hi = lo + s->Misc.VirtualSize - 0x100;
        for (BYTE* p = lo; p < hi; p++) {
            if (p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x15) continue;
            BYTE* str = p + 7 + *(int*)(p + 3);
            if (str < base || str + 80 > end || *(DWORD*)str != 0x002E0072) continue;   // L"r."
            __try {
                for (auto& b : g_blurLimit) {
                    if (b.ref || wcscmp((wchar_t*)str, b.name) != 0) continue;
                    BYTE* q = p + 7;
                    while (q < p + 0x60 && !(q[0] == 0xFF && q[1] == 0x52)) q++;
                    while (q < p + 0x80 && !(q[0] == 0x48 && q[1] == 0x89 && q[2] == 0x05)) q++;
                    BYTE* ref = q + 7 + *(int*)(q + 3);
                    if (q < p + 0x80 && ref >= base && ref + 8 <= end) b.ref = (int**)ref;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    for (auto& b : g_blurLimit)
        if (b.ref) logf("%ls at exe+0x%llx", b.name, (unsigned long long)((BYTE*)b.ref - base));
        else logf("%ls not found: left as the game has it", b.name);
}

inline void blurLimitRaise(bool on) {
    for (auto& b : g_blurLimit) {
        if (!b.ref || on == b.raised) continue;
        __try {
            int* v = *b.ref;
            if (!v) continue;
            if (on) {
                if (v[0] < 0 || v[0] > b.most || v[1] < 0 || v[1] > b.most) {
                    logf("%ls reads %g / %g, not a usual value: left alone", b.name, blurShown(b, v[0]), blurShown(b, v[1]));
                    b.ref = nullptr;
                    continue;
                }
                for (int k = 0; k < 2; k++) { b.game[k] = v[k]; if (b.lower ? v[k] > b.want : v[k] < b.want) v[k] = b.want; }
            } else for (int k = 0; k < 2; k++) v[k] = b.game[k];
            b.raised = on;
            logf("%ls: %g%s", b.name, blurShown(b, v[0]), on ? "" : " (the game's)");
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            logf("exception 0x%08lx changing %ls", GetExceptionCode(), b.name);
            b.ref = nullptr;
        }
    }
}

}  // namespace fc
