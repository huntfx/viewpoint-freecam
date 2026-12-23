// Shared free-camera code: the stand-in DLL side. Header-only; 32- and 64-bit.
//
// A camera is a DLL named like a Windows DLL the game imports (xinput1_3.dll, dinput8.dll, ...), put next to the
// game's exe. Windows looks in the exe's folder first, so ours is loaded and passes every call on to the original:
// Windows' own copy, or <name>.orig.dll in the same folder if one is there (another mod's DLL of the same name,
// renamed by the player so both run). Nothing of the game's is renamed or replaced.
#pragma once
#include "fc_log.h"

#define FC_ORIG_SUFFIX ".orig.dll"   // install-common.ps1 names it too

namespace fc {

// Load the original of <name>.dll (no extension in name). Call after setDir.
inline HMODULE loadOriginal(const char* name) {
    char p[MAX_PATH];
    sprintf_s(p, "%s%s" FC_ORIG_SUFFIX, g_dir, name);
    if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES) {
        GetSystemDirectoryA(p, MAX_PATH);   // SysWOW64 for a 32-bit process
        strcat_s(p, "\\");
        strcat_s(p, name);
        strcat_s(p, ".dll");
    }
    HMODULE h = LoadLibraryA(p);
    if (h) logf("original %s.dll: %s", name, p);
    else logf("could not load the original %s.dll (%s, error %lu)", name, p, GetLastError());
    return h;
}

// Fill a gen_stubs.py jump table from the original. names[i] is an export name, or an ordinal (below 0x10000) for
// exports without one. Returns how many the original lacks (calling one of those would crash).
inline int fillStubs(HMODULE h, void** table, const char* const* names, int n) {
    int missing = 0;
    for (int i = 0; i < n; i++)
        if (!(table[i] = (void*)GetProcAddress(h, names[i]))) missing++;
    logf("%d of %d exports passed on (%d missing)", n - missing, n, missing);
    return missing;
}

}  // namespace fc
