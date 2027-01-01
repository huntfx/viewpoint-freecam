// Shared free-camera code: the stand-in DLL side. Header-only; 32- and 64-bit.
//
// A camera is a DLL named like a Windows DLL the game imports (xinput1_3.dll, dinput8.dll, ...), put next to the
// game's exe. Windows looks in the exe's folder first, so ours is loaded and passes every call on to the original:
// Windows' own copy, or <name>.orig.dll in the same folder if one is there (another mod's DLL of the same name,
// renamed by the player so both run). Any other <name>.<anything>.dll there is loaded too, without passing calls to it:
// most mods only use the name to get loaded, so any number of them can run. Nothing of the game's is renamed or replaced.
#pragma once
#include "fc_log.h"

#define FC_ORIG_SUFFIX ".orig.dll"   // install-common.ps1 names it too

namespace fc {

// Whether a file is one of these cameras (install-common.ps1 recognises them by the same text).
inline bool isCamera(const char* path) {
    static const char kText[] = "viewpoint-freecam";
    const size_t len = sizeof kText - 1;
    bool found = false;
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    HANDLE m = GetFileSizeEx(f, &size) && size.QuadPart ? CreateFileMappingA(f, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    const char* p = m ? (const char*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (p) {
        const char* end = p + (size_t)size.QuadPart;
        for (const char* s = p; (size_t)(end - s) >= len && (s = (const char*)memchr(s, kText[0], end - s - len + 1)) != nullptr; s++)
            if (!memcmp(s, kText, len)) { found = true; break; }
        UnmapViewOfFile(p);
    }
    if (m) CloseHandle(m);
    CloseHandle(f);
    return found;
}

// Load every <name>.<anything>.dll next to ours. Returns <name>.orig.dll if it is one of them: calls go on to that one.
inline HMODULE loadOthers(const char* name) {
    // Only for the DLL the game itself loaded: one that was loaded this way mustn't do it again.
    char p[MAX_PATH] = "", own[MAX_PATH];
    HMODULE self = nullptr, orig = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&g_dir, &self);
    GetModuleFileNameA(self, p, MAX_PATH);
    sprintf_s(own, "%s%s.dll", g_dir, name);
    if (_stricmp(p, own)) return nullptr;

    WIN32_FIND_DATAA fd;
    sprintf_s(p, "%s%s.*.dll", g_dir, name);
    HANDLE find = FindFirstFileA(p, &fd);
    if (find == INVALID_HANDLE_VALUE) return nullptr;
    DWORD mode;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, &mode);   // no message box for a damaged file
    const size_t n = strlen(name), ext = strlen(".dll");
    do {
        // Windows also matches short (8.3) names and longer extensions, so check the real name.
        const char* f = fd.cFileName;
        const size_t len = strlen(f);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || len < n + 2 + ext || _strnicmp(f, name, n) || f[n] != '.' ||
            _stricmp(f + len - ext, ".dll")) continue;
        sprintf_s(p, "%s%s", g_dir, f);
        if (isCamera(p)) { logf("%s: not loaded, another copy of this camera", f); continue; }
        HMODULE h = LoadLibraryA(p);
        if (h) logf("%s: loaded", f);
        else logf("%s: could not load it (error %lu)", f, GetLastError());
        if (!_stricmp(f + n, FC_ORIG_SUFFIX)) orig = h;
    } while (FindNextFileA(find, &fd));
    FindClose(find);
    SetThreadErrorMode(mode, nullptr);
    return orig;
}

// Load the original of <name>.dll (no extension in name) and the other DLLs of that name. Call after setDir.
inline HMODULE loadOriginal(const char* name) {
    char p[MAX_PATH];
    HMODULE h = loadOthers(name);
    if (h) {
        logf("calls go on to %s" FC_ORIG_SUFFIX, name);
        return h;
    }
    GetSystemDirectoryA(p, MAX_PATH);   // SysWOW64 for a 32-bit process
    strcat_s(p, "\\");
    strcat_s(p, name);
    strcat_s(p, ".dll");
    h = LoadLibraryA(p);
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
