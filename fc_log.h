// Shared free-camera code: log file. Header-only; 32- and 64-bit.
// Log: %LOCALAPPDATA%\viewpoint-freecam\logs\<Game>.log, started fresh each game session (the previous one is kept as
// <Game>.prev.log). Nothing is written to the game's folder.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#include <share.h>

namespace fc {

inline char g_dir[MAX_PATH];            // this DLL's folder, with a trailing backslash (setDir)
inline wchar_t g_logPath[MAX_PATH];     // empty until openLog: nothing is logged before that

inline void setDir(HMODULE self) {
    GetModuleFileNameA(self, g_dir, MAX_PATH);
    char* s = strrchr(g_dir, '\\');
    if (s) s[1] = 0; else g_dir[0] = 0;
}

// %<var>%\<sub> (sub may have several levels), created if missing. False if the variable isn't set.
inline bool envDir(const wchar_t* var, const wchar_t* sub, wchar_t* out, int n) {
    wchar_t base[MAX_PATH];
    DWORD k = GetEnvironmentVariableW(var, base, MAX_PATH);
    if (!k || k >= MAX_PATH) return false;
    swprintf(out, n, L"%s\\%s", base, sub);
    for (wchar_t* p = out + wcslen(base) + 1; *p; p++)
        if (*p == L'\\') { *p = 0; CreateDirectoryW(out, nullptr); *p = L'\\'; }
    CreateDirectoryW(out, nullptr);
    return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

// Call from DllMain (DLL_PROCESS_ATTACH) before anything logs. `game` names the log file (e.g. "TitanQuest").
inline void openLog(const char* game) {
    wchar_t dir[MAX_PATH], prev[MAX_PATH];
    if (!envDir(L"LOCALAPPDATA", L"viewpoint-freecam\\logs", dir, MAX_PATH)) return;
    swprintf(g_logPath, MAX_PATH, L"%s\\%S.log", dir, game);
    swprintf(prev, MAX_PATH, L"%s\\%S.prev.log", dir, game);
    MoveFileExW(g_logPath, prev, MOVEFILE_REPLACE_EXISTING);   // last session's log
}

// One line per call, "hh:mm:ss.mmm text". Any thread. Flushed after each line, so the log survives a crash.
inline SRWLOCK g_logLock = SRWLOCK_INIT;
inline FILE* g_logFile;
inline void logf(const char* fmt, ...) {
    if (!g_logPath[0]) return;
    AcquireSRWLockExclusive(&g_logLock);
    if (!g_logFile) g_logFile = _wfsopen(g_logPath, L"a", _SH_DENYWR);
    if (g_logFile) {
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(g_logFile, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        va_list a; va_start(a, fmt); vfprintf(g_logFile, fmt, a); va_end(a);
        fputc('\n', g_logFile);
        fflush(g_logFile);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

}  // namespace fc
