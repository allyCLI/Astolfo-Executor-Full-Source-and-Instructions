#include "core/diagnostics/crash_handler.hpp"

#include "core/globals.hpp"
#include "core/module_info.hpp"

#include <Windows.h>
#include <dbghelp.h>

#include <intrin.h>

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <exception>

namespace CrashHandler
{
namespace
{
volatile LONG g_handlingCrash = 0;
StateSnapshotFn g_stateSnapshot = nullptr;

bool SafeRead(uintptr_t address, uintptr_t& result)
{
    result = 0;

    __try
    {
        result = *reinterpret_cast<const uintptr_t*>(address);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void GetModuleName(uintptr_t address, char* out, size_t size)
{
    if (!out || !size)
        return;

    out[0] = '\0';

    HMODULE module = nullptr;

    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(address), &module))
    {
        sprintf_s(out, size, "0x%llX", static_cast<unsigned long long>(address));
        return;
    }

    char path[MAX_PATH]{};

    if (!GetModuleFileNameA(module, path, MAX_PATH))
    {
        sprintf_s(out, size, "0x%llX", static_cast<unsigned long long>(address));
        return;
    }

    const char* name = strrchr(path, '\\');
    name = name ? name + 1 : path;

    const uintptr_t base = reinterpret_cast<uintptr_t>(module);

    sprintf_s(out, size, "%s+0x%llX", name, static_cast<unsigned long long>(address - base));
}

void WriteRegisters(FILE* file, const CONTEXT* ctx)
{
    if (!file || !ctx)
        return;

#ifdef _M_X64
    fprintf(file,
            "\nregisters:\n"
            "RAX = %016llX\n"
            "RBX = %016llX\n"
            "RCX = %016llX\n"
            "RDX = %016llX\n"
            "RSI = %016llX\n"
            "RDI = %016llX\n"
            "RBP = %016llX\n"
            "RSP = %016llX\n"
            "RIP = %016llX\n"
            "R8  = %016llX\n"
            "R9  = %016llX\n"
            "R10 = %016llX\n"
            "R11 = %016llX\n"
            "R12 = %016llX\n"
            "R13 = %016llX\n"
            "R14 = %016llX\n"
            "R15 = %016llX\n"
            "EFLAGS = %08lX\n",
            ctx->Rax, ctx->Rbx, ctx->Rcx, ctx->Rdx, ctx->Rsi, ctx->Rdi, ctx->Rbp, ctx->Rsp, ctx->Rip, ctx->R8, ctx->R9,
            ctx->R10, ctx->R11, ctx->R12, ctx->R13, ctx->R14, ctx->R15, ctx->EFlags);
#endif
}

void WriteStack(FILE* file, const CONTEXT* ctx)
{
    if (!file || !ctx)
        return;

#ifdef _M_X64
    fprintf(file, "\nstack:\n");

    uintptr_t stack = ctx->Rsp;

    for (int i = 0; i < 64; ++i)
    {
        uintptr_t value = 0;

        if (!SafeRead(stack + (i * sizeof(uintptr_t)), value))
            break;

        if (!value)
            continue;

        char symbol[512]{};
        GetModuleName(value, symbol, sizeof(symbol));

        fprintf(file, "  [%02d] %016llX  %s\n", i, static_cast<unsigned long long>(value), symbol);
    }
#endif
}

void WriteException(FILE* file, EXCEPTION_POINTERS* ep)
{
    if (!file || !ep || !ep->ExceptionRecord)
        return;

    const EXCEPTION_RECORD* record = ep->ExceptionRecord;
    const CONTEXT* context = ep->ContextRecord;

    char address[512]{};

    GetModuleName(reinterpret_cast<uintptr_t>(record->ExceptionAddress), address, sizeof(address));

    fprintf(file,
            "exception:\n"
            "  code      = 0x%08lX\n"
            "  flags     = 0x%08lX\n"
            "  address   = %s\n"
            "  parameters = %lu\n",
            record->ExceptionCode, record->ExceptionFlags, address, record->NumberParameters);

    for (DWORD i = 0; i < record->NumberParameters && i < EXCEPTION_MAXIMUM_PARAMETERS; ++i)
    {
        fprintf(file, "  param[%lu] = 0x%llX\n", i, static_cast<unsigned long long>(record->ExceptionInformation[i]));
    }

    if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
    {
        const char* type = record->ExceptionInformation[0] == 0   ? "read"
                           : record->ExceptionInformation[0] == 1 ? "write"
                                                                  : "execute";

        fprintf(file,
                "  access    = %s\n"
                "  address   = 0x%llX\n",
                type, static_cast<unsigned long long>(record->ExceptionInformation[1]));
    }

    WriteRegisters(file, context);
    WriteStack(file, context);
}

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

void WriteMiniDump(EXCEPTION_POINTERS* ep)
{
    wchar_t folder[MAX_PATH]{};
    if (!ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo\\Crashlogs", folder, MAX_PATH))
        return;
    CreateDirectoryW(folder, nullptr);

    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\Dump_%lu.dmp", folder, GetCurrentProcessId());

    HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
    if (!dbghelp)
        return;

    auto writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    if (!writeDump)
        return;

    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;

    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = ep;
    info.ClientPointers = FALSE;

    writeDump(GetCurrentProcess(), GetCurrentProcessId(), file,
              static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory |
                                         MiniDumpWithUnloadedModules),
              &info, nullptr, nullptr);
    CloseHandle(file);
}

LONG WINAPI Handler(EXCEPTION_POINTERS* ep)
{
    if (InterlockedCompareExchange(&g_handlingCrash, 1, 0) != 0)
        return EXCEPTION_CONTINUE_SEARCH;

    WriteMiniDump(ep);

    wchar_t folder[MAX_PATH]{};
    wchar_t path[MAX_PATH]{};

    if (!ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo\\Crashlogs", folder, MAX_PATH))
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    wchar_t base[MAX_PATH]{};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo", base, MAX_PATH))
    {
        CreateDirectoryW(base, nullptr);
    }
    CreateDirectoryW(folder, nullptr);

    swprintf_s(path, L"%s\\Crashlog_%lu.txt", folder, GetCurrentProcessId());

    FILE* file = nullptr;

    if (_wfopen_s(&file, path, L"w") != 0 || !file)
        return EXCEPTION_CONTINUE_SEARCH;

    SYSTEMTIME time{};
    GetLocalTime(&time);

    fprintf(file,
            "========================================\n"
            "Astolfo Crash Log\n"
            "========================================\n\n"
            "time: %04u-%02u-%02u %02u:%02u:%02u\n"
            "pid:  %lu\n"
            "tid:  %lu\n\n",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, GetCurrentProcessId(),
            GetCurrentThreadId());

    __try
    {
        WriteException(file, ep);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        fprintf(file, "\n[exception while generating crash information]\n");
    }

    fprintf(file, "\n========================================\n");

    fclose(file);

    __try
    {
        char dialog[MAX_PATH]{};
        const DWORD dialogLength = GetEnvironmentVariableA("ASTOLFO_CRASH_DIALOG", dialog, MAX_PATH);
        if (dialogLength > 0 && dialog[0] == '1')
        {
            wchar_t message[1024]{};

            swprintf_s(message, L"A crash occurred.\n\nCrash log:\n%s", path);

            MessageBoxW(nullptr, message, ModuleInfo::ExecutorNameW, MB_OK | MB_ICONERROR | MB_TOPMOST);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    TerminateProcess(GetCurrentProcess(), 0);

    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI ContinueHandler(EXCEPTION_POINTERS* ep)
{
    if (!ep || !ep->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != 0xC0000409)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const uintptr_t excAddr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    if (excAddr >= 0xFFFFFFFFFFFF0000ULL)
        return EXCEPTION_CONTINUE_SEARCH;

    wchar_t folder[MAX_PATH]{};
    wchar_t path[MAX_PATH]{};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo\\Crashlogs", folder, MAX_PATH))
    {
        wchar_t base[MAX_PATH]{};
        if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo", base, MAX_PATH))
            CreateDirectoryW(base, nullptr);
        CreateDirectoryW(folder, nullptr);
        swprintf_s(path, L"%s\\Continue_%lu.txt", folder, GetCurrentProcessId());
        FILE* file = nullptr;
        if (_wfopen_s(&file, path, L"w") == 0 && file)
        {
            SYSTEMTIME time{};
            GetLocalTime(&time);
            fprintf(file,
                    "========================================\n"
                    "Astolfo Crash Log (VCH)\n"
                    "========================================\n\n"
                    "time: %04u-%02u-%02u %02u:%02u:%02u\n"
                    "pid:  %lu\n"
                    "tid:  %lu\n\n",
                    time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, GetCurrentProcessId(),
                    GetCurrentThreadId());
            __try
            {
                WriteException(file, ep);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                fprintf(file, "\n[exception while generating crash information]\n");
            }
            fprintf(file, "\n========================================\n");
            fclose(file);
        }
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

// The snapshot tells us where the module was when the client died: a crash
// before the environment was installed looks identical in the register dump to
// one inside it, and the log file may not be flushed by the dying process.
void WriteStateSnapshot(FILE* file)
{
    const StateSnapshotFn fn = g_stateSnapshot;
    if (!fn)
        return;

    char state[512]{};
    __try
    {
        fn(state, sizeof(state));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        snprintf(state, sizeof(state), "<snapshot faulted 0x%08lX>", GetExceptionCode());
    }
    fprintf(file, "  state     = %s\n", state);
}

LONG WINAPI VehLogger(EXCEPTION_POINTERS* ep)
{
    if (!ep || !ep->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != 0xC0000409)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const uintptr_t excAddr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    if (excAddr >= 0xFFFFFFFFFFFF0000ULL)
        return EXCEPTION_CONTINUE_SEARCH;

    static volatile LONG count = 0;
    if (InterlockedIncrement(&count) > 25)
        return EXCEPTION_CONTINUE_SEARCH;

    static CRITICAL_SECTION vehLock;
    static volatile LONG vehLockInit = 0;
    if (InterlockedCompareExchange(&vehLockInit, 1, 0) == 0)
        InitializeCriticalSection(&vehLock);

    EnterCriticalSection(&vehLock);
    static wchar_t folder[MAX_PATH]{};
    static wchar_t path[MAX_PATH]{};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo\\Crashlogs", folder, MAX_PATH))
    {
        static wchar_t base[MAX_PATH]{};
        if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo", base, MAX_PATH))
            CreateDirectoryW(base, nullptr);
        CreateDirectoryW(folder, nullptr);
        swprintf_s(path, L"%s\\Veh_%lu.log", folder, GetCurrentProcessId());
        FILE* file = nullptr;
        if (_wfopen_s(&file, path, L"a") == 0 && file)
        {
            static char addr[512]{};
            GetModuleName(excAddr, addr, sizeof(addr));
            fprintf(file, "\n==== exception tid=%lu code=0x%08lX flags=0x%08lX addr=%s ====\n", GetCurrentThreadId(),
                    code, ep->ExceptionRecord->ExceptionFlags, addr);
            if (code != EXCEPTION_STACK_OVERFLOW)
                WriteException(file, ep);
            WriteStateSnapshot(file);
            fclose(file);
        }
    }
    LeaveCriticalSection(&vehLock);

    return EXCEPTION_CONTINUE_SEARCH;
}

void WriteCrashNote(const char* reason)
{
    wchar_t folder[MAX_PATH]{};
    wchar_t path[MAX_PATH]{};
    if (!ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo\\Crashlogs", folder, MAX_PATH))
        return;
    wchar_t base[MAX_PATH]{};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Astolfo", base, MAX_PATH))
        CreateDirectoryW(base, nullptr);
    CreateDirectoryW(folder, nullptr);
    swprintf_s(path, L"%s\\Veh_%lu.log", folder, GetCurrentProcessId());
    FILE* file = nullptr;
    if (_wfopen_s(&file, path, L"a") == 0 && file)
    {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        fprintf(file, "\n==== %s at %02u:%02u:%02u.%03u tid=%lu ====\n", reason ? reason : "abort/terminate", t.wHour,
                t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentThreadId());
        fclose(file);
    }
}

void TerminateHandler()
{
    WriteCrashNote("std::terminate");
    std::abort();
}

void AbortHandler(int)
{
    WriteCrashNote("SIGABRT");
}
} // namespace

void Initialize()
{
    std::set_terminate(TerminateHandler);
    std::signal(SIGABRT, AbortHandler);
    // The VEH/VCH/UEF handlers are code inside the module image. ImageMaintenance
    // swaps the whole image back to the pristine host bytes during the client's
    // integrity windows, so a registered handler would point into hidden code and
    // crash the client on the first exception (Hyperion raises periodic AV probes).
    // Registration is therefore opt-in for debugging sessions.
    char flag[8]{};
    if (GetEnvironmentVariableA("ASTOLFO_CRASH_HANDLER", flag, sizeof(flag)) == 0)
        return;
    if (GetEnvironmentVariableA("ASTOLFO_NO_VEH", flag, sizeof(flag)) == 0)
        AddVectoredExceptionHandler(1, VehLogger);
    if (GetEnvironmentVariableA("ASTOLFO_NO_VCH", flag, sizeof(flag)) == 0)
        AddVectoredContinueHandler(1, ContinueHandler);
    if (GetEnvironmentVariableA("ASTOLFO_NO_UEF", flag, sizeof(flag)) == 0)
        SetUnhandledExceptionFilter(Handler);
}

void SetStateSnapshot(StateSnapshotFn Fn)
{
    g_stateSnapshot = Fn;
}
} // namespace CrashHandler
