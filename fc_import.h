// Shared free-camera code: a module's import table, and pointers that belong to other code. Header-only; 32- and 64-bit.
#pragma once
#include <windows.h>
#include <stdio.h>
#include <string.h>

namespace fc {

// Swaps a pointer in memory that may be read-only (an import, a vtable entry).
inline bool replacePointer(void** at, void* fn) {
    DWORD old;
    if (!VirtualProtect(at, sizeof *at, PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(at, fn);
    VirtualProtect(at, sizeof *at, old, &old);
    return true;
}

// Calls each(dll, function, slot) for every import of a module. function: a name, or a number below 0x10000 (what
// GetProcAddress takes too); null if the module kept no names.
template <class Each> void forEachImport(HMODULE mod, Each each) {
    BYTE* b = (BYTE*)mod;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(b + dir.VirtualAddress); d->Name; d++) {
        IMAGE_THUNK_DATA* names = d->OriginalFirstThunk ? (IMAGE_THUNK_DATA*)(b + d->OriginalFirstThunk) : nullptr;
        for (void** slot = (void**)(b + d->FirstThunk); *slot; slot++) {
            const char* fn = nullptr;
            if (names) {
                ULONG_PTR v = names[slot - (void**)(b + d->FirstThunk)].u1.Ordinal;
                fn = IMAGE_SNAP_BY_ORDINAL(v) ? (const char*)(ULONG_PTR)IMAGE_ORDINAL(v) : (const char*)((IMAGE_IMPORT_BY_NAME*)(b + v))->Name;
            }
            each((const char*)(b + d->Name), fn, slot);
        }
    }
}

// The module an address belongs to; null for memory that is no module's (code made while running).
inline HMODULE moduleAt(const void* p) {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)p, &m);
    return m;
}

// "name.dll+0x1234", for the log.
struct Where {
    char text[MAX_PATH + 24];
    explicit Where(const void* p) {
        char path[MAX_PATH] = "";
        HMODULE m = moduleAt(p);
        if (m) GetModuleFileNameA(m, path, MAX_PATH);
        const char* s = strrchr(path, '\\');
        if (m) sprintf_s(text, "%s+0x%llx", s ? s + 1 : path, (ULONGLONG)((BYTE*)p - (BYTE*)m));
        else sprintf_s(text, "code outside any DLL (%p)", p);
    }
};

}  // namespace fc
