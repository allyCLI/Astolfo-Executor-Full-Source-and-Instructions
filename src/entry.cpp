#include "client/env/libs/raknet/raknet.hpp"
#include "core/communication/communication.hpp"
#include "core/diagnostics/boot_trace.hpp"
#include "core/diagnostics/crash_handler.hpp"
#include "core/diagnostics/log.hpp"
#include "core/emulator/emu_api.hpp"
#include "core/globals.hpp"
#include "core/license/license.hpp"
#include "core/module_info.hpp"
#include "core/scheduler/scheduler.hpp"
#include "core/updater/updater.hpp"
#include "handler/tp_handler.hpp"
#include "renderer/graphics.hpp"
#include "utils/utils.hpp"

#include <atomic>
#include <windows.h>

#include <filesystem>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <process.h>
#include <string.h>
#include <thread>

namespace
{
// Set by the puhh-based Hyperion Emulator right after LoadLibraryW. The
// pointer targets a static Api table owned by the emulator and stays valid for
// the rest of the process lifetime.
std::atomic<const orion::emu_api::Api*> g_emuApi{nullptr};

// Records whether the CRT ran the module's static initializers before DllMain.
// Manual mapping bypasses the loader, so this is the first thing to verify.
struct CrtInitializationProbe
{
    CrtInitializationProbe()
    {
        BootTrace::Write("crt: static ctor ran");
    }
};

CrtInitializationProbe g_crtInitializationProbe;

// A second manual-map injection into the same process re-initializes the
// global environment and leaves the first scheduler unable to run scripts, so
// the duplicate is refused before any state is touched.
bool IsDuplicateInjection()
{
    char name[64]{};
    snprintf(name, sizeof(name), "Astolfo.Module.%lu", GetCurrentProcessId());

    HANDLE mutex = CreateMutexA(nullptr, FALSE, name);
    if (mutex == nullptr)
        return false;

    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(mutex);
        return true;
    }

    // The handle is intentionally leaked: it must live for the whole process
    // so the name stays owned and later injections keep seeing the duplicate.
    return false;
}

// Feature flags live next to the bridge token so they can be toggled without
// relaunching Roblox or rebuilding the module.
bool HasAstolfoFlag(const wchar_t* leaf)
{
    wchar_t path[MAX_PATH]{};
    if (swprintf_s(path, L"%%LOCALAPPDATA%%\\Astolfo\\%s", leaf) < 0)
        return false;

    wchar_t expanded[MAX_PATH]{};
    if (!ExpandEnvironmentStringsW(path, expanded, MAX_PATH))
        return false;

    return GetFileAttributesW(expanded) != INVALID_FILE_ATTRIBUTES;
}

// Environment gates used by the injection matrix. They let the same binary run
// as a bare mapping (no worker at all), a bridge-only build, or the full
// executor without rebuilding between runs.
bool HasEnvFlag(const char* name)
{
    char value[8]{};
    return GetEnvironmentVariableA(name, value, sizeof(value)) != 0;
}

// Integer knobs are read from a file next to the bridge token first and from an
// environment variable second. Files are the only practical channel into the
// Roblox process, since it is started long before the host injects.
int ReadIntKnob(const wchar_t* leaf, const char* envName, int fallback)
{
    wchar_t path[MAX_PATH]{};
    if (swprintf_s(path, L"%%LOCALAPPDATA%%\\Astolfo\\%s", leaf) > 0)
    {
        wchar_t expanded[MAX_PATH]{};
        if (ExpandEnvironmentStringsW(path, expanded, MAX_PATH))
        {
            FILE* file = nullptr;
            if (_wfopen_s(&file, expanded, L"rb") == 0 && file)
            {
                char buffer[32]{};
                const size_t got = fread(buffer, 1, sizeof(buffer) - 1, file);
                fclose(file);
                if (got > 0)
                {
                    char* end = nullptr;
                    const long value = strtol(buffer, &end, 10);
                    if (end != buffer)
                        return static_cast<int>(value);
                }
            }
        }
    }

    char value[32]{};
    if (GetEnvironmentVariableA(envName, value, sizeof(value)) != 0)
    {
        char* end = nullptr;
        const long parsed = strtol(value, &end, 10);
        if (end != value)
            return static_cast<int>(parsed);
    }

    return fallback;
}
} // namespace

bool patch(void* address, const void* bytes, size_t length) {
    DWORD old = 0;

    if (!VirtualProtect(address, length, PAGE_WRITECOPY, &old))
        return false;

    memcpy(address, bytes, length);

    VirtualProtect(address, length, old, &old);
    FlushInstructionCache(GetCurrentProcess(), address, length);

    return true;
}

void LuauLoadDtc() {
    HMODULE rbx = GetModuleHandleA(XORSTR("RobloxPlayerBeta.exe"));
    const uint8_t hi[] = { 0xeb }; // jmp
    patch((unsigned char*)rbx + 0x24683f0, hi, sizeof(hi));
}

void raknetwatcher()
{
    while (true)
    {
        uintptr_t RakNet = 0;
        while (!(RakNet = task_scheduler::GetJobByTypeName("Net Peer Send")))
        {
            Sleep(250);
        }

        Raknet::InitializeHook(RakNet);

        while (task_scheduler::GetJobByTypeName("Net Peer Send") != 0)
        {
        }

        Raknet::ResetHook();
    }
}

namespace
{
struct ThreadProbeCtx
{
    const char* Name;
};

void ThreadProbeBody(const char* name)
{
    char line[128]{};
    snprintf(line, sizeof(line), "%s: alive tid=%lu", name, static_cast<unsigned long>(GetCurrentThreadId()));
    BootTrace::Write(line);
    for (int i = 0; i < 200; ++i)
    {
        Sleep(500);
        if ((i % 4) == 3)
        {
            snprintf(line, sizeof(line), "%s: tick %d", name, i);
            BootTrace::Write(line);
        }
    }
    snprintf(line, sizeof(line), "%s: done", name);
    BootTrace::Write(line);
}

DWORD WINAPI ThreadProbeCreate(LPVOID p)
{
    ThreadProbeBody(static_cast<ThreadProbeCtx*>(p)->Name);
    return 0;
}

unsigned __stdcall ThreadProbeBegin(void* p)
{
    ThreadProbeBody(static_cast<ThreadProbeCtx*>(p)->Name);
    return 0;
}
} // namespace

void MainThread(HMODULE hModule)
{
    BootTrace::Write("worker: entered");

    // Route every error raised by our copied Luau VM through the client's
    // luaD_throw. The client's protected call only catches its own
    // lua_exception object/ThrowInfo; the module's copy is not recognised and
    // terminates the process instead of reaching pcall.
    extern void (*g_LuauThrowForward)(lua_State*, int);
    g_LuauThrowForward = Roblox::LuaD_Throw;
    BootTrace::Write("worker: log init begin");
    LogFile::Init();
    BootTrace::Write("worker: log init done");
    BootTrace::Write("worker: first log begin");
    LOGF("Module", "Execution diagnostics build started; pid=%lu", GetCurrentProcessId());
    BootTrace::Write("worker: first log done");

    Shared::InitStage = ReadIntKnob(L"init-stage", "ASTOLFO_INIT_STAGE", Shared::InitStage);
    if (Shared::InitStage < 1)
        Shared::InitStage = 1;
    else if (Shared::InitStage > 6)
        Shared::InitStage = 6;
    Shared::InitDelayMs = ReadIntKnob(L"init-delay-ms", "ASTOLFO_INIT_DELAY_MS", Shared::InitDelayMs);
    if (Shared::InitDelayMs < 0)
        Shared::InitDelayMs = 0;
    else if (Shared::InitDelayMs > 600000)
        Shared::InitDelayMs = 600000;
    Shared::HookMask = ReadIntKnob(L"hook-mask", "ASTOLFO_HOOK_MASK", Shared::HookMask);
    if (Shared::HookMask < 0)
        Shared::HookMask = 0;
    else if (Shared::HookMask > 7)
        Shared::HookMask = 7;
    LOGF("Module", "init knobs: stage=%d delay=%d ms masks=0x%x", Shared::InitStage, Shared::InitDelayMs,
         Shared::HookMask);

    if (HasEnvFlag("ASTOLFO_WORKER_LOG_ONLY"))
    {
        BootTrace::Write("worker: log-only mode");
        return;
    }

    // The key is issued on the website and bound to this machine's device id.
    // Without a valid answer the module stays inert: no bridge, no scheduler,
    // no menu. The skip flag is available only in an explicitly compiled dev
    // build; a Release process cannot bypass this gate through its environment.
#if defined(ASTOLFO_DEV)
    if (HasEnvFlag("ASTOLFO_SKIP_LICENSE"))
    {
        BootTrace::Write("worker: license skipped (ASTOLFO_SKIP_LICENSE)");
    }
    else
#endif
    {
        std::string licenseReason;
        if (!License::Check(licenseReason))
        {
            LOGF("Module", "license rejected: %s", licenseReason.c_str());
            BootTrace::Write("worker: license rejected");
            return;
        }
        LOGF("Module", "license accepted: %s", licenseReason.c_str());
        BootTrace::Write("worker: license accepted");
    }

    // The duplicate guard runs after the license gate on purpose: a client that
    // was mapped while the key was missing stays re-injectable after the user
    // activates a key, without restarting Roblox.
    if (IsDuplicateInjection())
    {
        LOGF("Module", "duplicate injection refused; this client already runs the module");
        BootTrace::Write("worker: duplicate injection refused");
        return;
    }
    BootTrace::Write("worker: first instance in this process");

    // Start the local bridge before optional background work. This makes the
    // host-visible readiness state independent of the updater or renderer.
    char bridge_flag[8]{};
    if (GetEnvironmentVariableA("ASTOLFO_SKIP_BRIDGE", bridge_flag, sizeof(bridge_flag)) != 0)
    {
        BootTrace::Write("worker: bridge skipped (ASTOLFO_SKIP_BRIDGE)");
    }
    else
    {
        BootTrace::Write("worker: communication begin");
        Communication::Initialize();
        BootTrace::Write("worker: communication initialized");
    }

    if (HasEnvFlag("ASTOLFO_THREAD_PROBE"))
    {
        static ThreadProbeCtx CtxB{"probeBeginThread"};
        static ThreadProbeCtx CtxC{"probeStdThread"};
        // Image-only thread: start address is kernelbase!Sleep and the whole
        // stack stays inside system images, no frame in our mapped module.
        HANDLE ThreadS = CreateThread(nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(&Sleep),
                                      reinterpret_cast<LPVOID>(static_cast<DWORD_PTR>(0x7FFFFFFF)), 0, nullptr);
        if (ThreadS)
        {
            char sline[128]{};
            snprintf(sline, sizeof(sline), "probeSleepOnly: tid=%lu", static_cast<unsigned long>(GetThreadId(ThreadS)));
            BootTrace::Write(sline);
        }
        HANDLE ThreadB = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, ThreadProbeBegin, &CtxB, 0, nullptr));
        HANDLE ThreadStd = nullptr;
        {
            std::thread StdProbe([]() { ThreadProbeBody(CtxC.Name); });
            if (StdProbe.joinable())
            {
                DuplicateHandle(GetCurrentProcess(), StdProbe.native_handle(), GetCurrentProcess(), &ThreadStd,
                                THREAD_ALL_ACCESS, FALSE, 0);
                StdProbe.detach();
            }
        }
        PTP_WORK PoolWork = CreateThreadpoolWork(
            [](PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
            {
                ThreadProbeBody("probeThreadPool");
            },
            nullptr, nullptr);
        if (PoolWork)
            SubmitThreadpoolWork(PoolWork);
        BootTrace::Write("worker: thread probes started");
        {
            HANDLE WaitHandles[3] = {ThreadS, ThreadB, ThreadStd};
            const char* WaitNames[3] = {"probeSleepOnly", "probeBeginThread", "probeStdThread"};
            bool Reported[3] = {false, false, false};
            const ULONGLONG startMs = GetTickCount64();
            char mline[160]{};
            for (int sec = 0; sec < 160; ++sec)
            {
                DWORD wait = WaitForMultipleObjects(3, WaitHandles, FALSE, 1000);
                const ULONGLONG elapsed = GetTickCount64() - startMs;
                if (wait == WAIT_TIMEOUT)
                {
                    snprintf(mline, sizeof(mline), "probeMonitor: tick +%llums", elapsed);
                    BootTrace::Write(mline);
                    continue;
                }
                if (wait >= WAIT_OBJECT_0 && wait < WAIT_OBJECT_0 + 3)
                {
                    const int idx = static_cast<int>(wait - WAIT_OBJECT_0);
                    DWORD code = 0xFFFFFFFF;
                    GetExitCodeThread(WaitHandles[idx], &code);
                    snprintf(mline, sizeof(mline), "probeMonitor: %s exited code=0x%lx at +%llums",
                             WaitNames[idx], static_cast<unsigned long>(code), elapsed);
                    BootTrace::Write(mline);
                    Reported[idx] = true;
                    // Replace signaled handle with a never-signaling dummy so the loop keeps polling the rest.
                    WaitHandles[idx] = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                }
                else if (wait == WAIT_FAILED)
                {
                    snprintf(mline, sizeof(mline), "probeMonitor: wait failed err=%lu at +%llums",
                             static_cast<unsigned long>(GetLastError()), elapsed);
                    BootTrace::Write(mline);
                    break;
                }
            }
            snprintf(mline, sizeof(mline), "probeMonitor: loop done");
            BootTrace::Write(mline);
        }
    }

    // Updates are delivered by the host from the license site (key-gated and
    // SHA-256 verified), so the module never replaces itself from GitHub: the
    // public release line is a different build and would undo local changes.
    BootTrace::Write("worker: updater disabled (host-managed updates)");
    char appdata[MAX_PATH] = {};
    if (GetEnvironmentVariableA(("APPDATA"), appdata, MAX_PATH) && appdata[0] != '\0')
    {
        const std::filesystem::path storage = std::filesystem::path(appdata) / ModuleInfo::StorageName;
        Shared::workspace_folder = storage / ModuleInfo::WorkspaceSubdir;

        // The portable launcher keeps its Workspace next to the launcher exe
        // and records the absolute path here so scripts and saveinstance write
        // into the folder the user can see. Fall back to the app-data folder
        // when the recorded path is relative or cannot be created.
        std::ifstream overrideFile(storage / "workspace-path.txt", std::ios::binary);
        if (overrideFile)
        {
            std::string line;
            std::getline(overrideFile, line);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
                line.erase(0, 3);
            if (!line.empty())
            {
                const std::u8string utf8(reinterpret_cast<const char8_t*>(line.data()), line.size());
                std::filesystem::path configured(utf8);
                std::error_code ec;
                if (configured.is_absolute() &&
                    (std::filesystem::is_directory(configured, ec) ||
                     std::filesystem::create_directories(configured, ec)))
                    Shared::workspace_folder = configured;
            }
        }
    }
    else
        Shared::workspace_folder = std::filesystem::path(ModuleInfo::WorkspaceSubdir);

    {
        std::error_code ec;
        if (!std::filesystem::exists(Shared::workspace_folder, ec))
            std::filesystem::create_directories(Shared::workspace_folder, ec);
    }
    Shared::autoexecute_folder = Shared::workspace_folder.parent_path() / "Auto-Execute";
    BootTrace::Write("worker: workspace ready");

    // Initialization must run on the thread that owns the Lua state. The
    // window procedure is Roblox's UI thread, and scheduling task.defer from it
    // writes into a live lua_State from a foreign thread: some clients then
    // dispatched a corrupted closure and died before the callback ever ran.
    // The hybrid-scripts job step is the only safe pre-environment re-entry
    // point, so it is now the default. The window pump still runs as the
    // UI/queue fallback, but it no longer initializes the environment.
    //
    // ASTOLFO_SAFE_MODE keeps the bridge alive with no executor at all.
    // disable_scheduler skips the job hook; allow-window-init re-enables the
    // old racy window-thread initialization.
    if (HasEnvFlag("ASTOLFO_SAFE_MODE"))
    {
        BootTrace::Write("worker: scheduler disabled (ASTOLFO_SAFE_MODE)");
    }
    else
    {
        if (HasAstolfoFlag(L"disable_scheduler"))
        {
            BootTrace::Write("worker: job-hook scheduler disabled by flag");
        }
        else
        {
            TpHandler::Initialize();
            BootTrace::Write("worker: job-hook scheduler started");
        }

        std::thread(task_scheduler::RunWindowMode).detach();
        BootTrace::Write("worker: window-mode scheduler started");
    }

    // The renderer hook is only meaningful inside the Roblox player. Skipping
    // it elsewhere keeps the module usable as a manual-map self-test target.
    if (GetModuleHandleA(XORSTR("RobloxPlayerBeta.exe")))
    {
        // Hyperion validates both the swapchain vtable pointer and the code
        // in dxgi!Present, so the render hook is opt-in until a hook path that
        // survives it is implemented. The bridge does not depend on graphics.
        char overlay_flag[8]{};
        const bool overlayEnabled = GetEnvironmentVariableA("ASTOLFO_ENABLE_OVERLAY", overlay_flag, sizeof(overlay_flag)) != 0;
        if (overlayEnabled)
        {
            BootTrace::Write("worker: graphics initialize begin");
            module::core::graphics::graphics->initialize();
            BootTrace::Write("worker: graphics initialize done");
        }
        else
        {
            BootTrace::Write("worker: graphics skipped (overlay disabled)");
        }
    }
    else
    {
        BootTrace::Write("worker: graphics skipped (not Roblox)");
    }

    // Disabled at startup to test whether RakPeer vtable hook / busy-wait triggers Error 268.
    // std::thread(raknetwatcher).detach();
}

DWORD WINAPI MainThreadEntry(LPVOID parameter)
{
    BootTrace::Write("worker: thread entry");
    MainThread(static_cast<HMODULE>(parameter));
    BootTrace::Write("worker: thread exit");
    return 0;
}

unsigned __stdcall WorkerThunk(void* parameter)
{
    MainThreadEntry(parameter);
    return 0;
}

const orion::emu_api::Api* GetEmulatorApi()
{
    return g_emuApi.load(std::memory_order_acquire);
}

// Called by the puhh emulator from its loader thread immediately after
// LoadLibraryW. Keep it non-blocking and allocation-free.
extern "C" __declspec(dllexport) void __stdcall orion_emu_attach(const orion::emu_api::Api* api)
{
    if (api == nullptr || api->version != orion::emu_api::VERSION)
    {
        BootTrace::Write("emu: attach rejected (abi mismatch)");
        return;
    }
    g_emuApi.store(api, std::memory_order_release);
    BootTrace::Write("emu: attach accepted");
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    switch (reason)
    {
        case DLL_PROCESS_ATTACH:
            BootTrace::Write("dllmain: attach");
            if (HasEnvFlag("ASTOLFO_NO_CRASH_HANDLER"))
            {
                BootTrace::Write("dllmain: crash handler skipped (ASTOLFO_NO_CRASH_HANDLER)");
            }
            else
            {
                CrashHandler::Initialize();
                BootTrace::Write("dllmain: crash handler ready");
            }
            DisableThreadLibraryCalls(hModule);
            // The CRT's thread stub lives in ucrtbase.dll, so the kernel sees an
            // image-backed start address instead of our manual mapping. Hyperion
            // terminates threads whose start address is inside the mapped image,
            // so the worker must be created through _beginthreadex.
            if (HasEnvFlag("ASTOLFO_NO_WORKER"))
            {
                BootTrace::Write("dllmain: worker skipped (ASTOLFO_NO_WORKER)");
                break;
            }
            {
                const uintptr_t worker = _beginthreadex(nullptr, 0, WorkerThunk, hModule, 0, nullptr);
                char line[96]{};
                snprintf(line, sizeof(line), "dllmain: worker handle=0x%llX",
                         static_cast<unsigned long long>(worker));
                BootTrace::Write(line);
                if (worker)
                    CloseHandle(reinterpret_cast<HANDLE>(worker));
            }
        break;
        
        case DLL_PROCESS_DETACH:
   
        break;
    }
    return TRUE;
}
