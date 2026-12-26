#pragma once
#include <Windows.h>

using fLdr = HMODULE(__stdcall*)(LPCSTR);
using fLdrEx = HMODULE(__stdcall*)(LPCSTR, HANDLE, DWORD);
using fProc = FARPROC(__stdcall*)(HMODULE, LPCSTR);
using fTab = BOOLEAN(__cdecl*)(PRUNTIME_FUNCTION, DWORD, DWORD64);
using fProt = BOOL(__stdcall*)(LPVOID, SIZE_T, DWORD, PDWORD);
using fSleep = VOID(__stdcall*)(DWORD);
using fGLE = DWORD(__stdcall*)();

#define SH(f, v) Write<decltype(Shared::f)>(g_Shared + offsetof(Shared, f), v)

enum class State { Load, Wait, Inject, Done, Failed };

struct Shared {
    fLdr Ldr;
    fLdrEx LdrEx;
    fProc Proc;
    fTab AddTab;
    fProt Prot;
    uintptr_t dllSt, dllEd, dllEp, ExcVA, ExcSz, ImpVA, ImpSz, TlsVA, TlsSz;
    State Status;
    // Filled by the injector before the map: the module's own folder, so a
    // dependency shipped beside the module wins over whatever the target's
    // search order happens to find.
    char ModuleDir[MAX_PATH];
    // Folder of the injector itself. The portable payload keeps the VC++
    // runtime next to ManualMapper.exe, so a machine without the redist still
    // resolves every import even when the module is staged in the data folder.
    char RuntimeDir[MAX_PATH];
    // Reasons a map cannot finish. Without this the old code skipped the whole
    // import table of a missing DLL and the module later jumped through a null
    // slot, which looks like a random crash in the client.
    char Detail[320];
    DWORD DetailLen;
    // Set when the image was mapped through a SEC_IMAGE section instead of
    // copied into private memory. The header page is already backed by the
    // mapped file, so Hook must not wipe it.
    DWORD ImageBacked;
    DWORD ImagePad;
    // Debug-only progress markers used while validating new mapping paths.
    fSleep SleepFn;
    volatile DWORD Stage;
    volatile DWORD ProtFail;
    volatile DWORD ProtCount;
    fGLE GetLastErr;
    volatile DWORD LastProtError;
};
