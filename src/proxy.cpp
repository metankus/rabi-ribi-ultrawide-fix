// winmm.dll proxy: forwards every export to the real system winmm.dll (stubs: tools\genproxy.js).
#include <windows.h>

#define STUB(i, fn, name, ord) + 1
static const int kCount = 0
#include "proxy_stubs.inc"
;
#undef STUB

#define STUB(i, fn, name, ord) { name, ord },
static const struct { const char* name; int ord; } kExports[kCount] = {
#include "proxy_stubs.inc"
};
#undef STUB

extern "C" FARPROC g_procs[kCount] = {};

void LoadRealDll() {
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n > MAX_PATH - 20) return;
    lstrcatW(path, L"\\winmm.dll");
    HMODULE real = LoadLibraryW(path), self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&g_procs, &self);
    if (real && real == self) {     // Windows' developer setting DevOverrideEnable: the DLL of the game folder is taken even for a full path
        BYTE* params = *(BYTE**)((BYTE*)__readfsdword(0x30) + 0x10);        // PEB -> ProcessParameters -> Flags
        DWORD& flags = *(DWORD*)(params + 8);
        const DWORD old = flags;
        flags &= ~0x1000u;          // RTL_USER_PROC_DLL_REDIRECTION_LOCAL
        real = LoadLibraryW(path);
        flags = old;
        if (real == self) return;   // no sound timer functions rather than an endless loop
    }
    if (!real) return;
    for (int i = 0; i < kCount; i++) g_procs[i] = GetProcAddress(real, kExports[i].name ? kExports[i].name : (LPCSTR)(uintptr_t)kExports[i].ord);
}

#define STUB(i, fn, name, ord) extern "C" __declspec(naked) void fn() { __asm { jmp dword ptr [g_procs + (i) * 4] } }
#include "proxy_stubs.inc"
