#include "core/scheduler/scheduler.hpp"

#include "client/env/env.hpp"
#include "client/env/libs/actor/actor.hpp"
#include "client/env/libs/closures/closures.hpp"
#include "client/env/libs/drawing/drawing.hpp"
#include "client/env/libs/drawing/helpers/immediate.hpp"
#include "client/env/libs/misc/misc.hpp"
#include "client/env/libs/oth/oth.hpp"
#include "client/env/libs/raknet/raknet.hpp"
#include "client/env/libs/reflection/reflection.hpp"
#include "client/env/libs/signals/signals.hpp"
#include "client/env/libs/websocket/websocket.hpp"
#include "client/env/yielding/yielding.hpp"
#include "core/diagnostics/crash_handler.hpp"
#include "core/diagnostics/log.hpp"
#include "core/execution/execution.hpp"
#include "core/globals.hpp"
#include "core/roblox/security/cfg_trampoline.hpp"
#include "core/roblox/security/xorstr.hpp"
#include "core/threadpool.hpp"
#include "renderer/ui/ui.hpp"
#include "utils/utils.hpp"

#include <TlHelp32.h>
#include <Windows.h>

#include <TlHelp32.h>
#include <d3d11.h>
#include <imgui.h>
#include <imgui/addons/TextEditor.h>
#include <imgui/addons/imgui_notify.h>
#include <imgui/backends/imgui_impl_dx11.h>
#include <imgui/backends/imgui_impl_win32.h>
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// Direct NtProtectVirtualMemory syscall stub (syscall number 0x50 on this
// Windows build). Hyperion hooks ntdll!NtProtectVirtualMemory in-process and
// denies protection changes (STATUS_ACCESS_DENIED), so the module issues the
// syscall itself. The bytes live in a .text subsection, which ManualMapper
// maps executable like the rest of .text; Hyperion also blocks turning fresh
// private memory into executable code.
#pragma section(".text$zz", execute, read)
__declspec(allocate(".text$zz")) static unsigned char g_ntProtectVirtualMemoryStub[] = {
    0x4C, 0x8B, 0xD1,             // mov r10, rcx
    0xB8, 0x50, 0x00, 0x00, 0x00, // mov eax, 0x50 (NtProtectVirtualMemory)
    0x0F, 0x05,                   // syscall
    0xC3                          // ret
};

namespace
{
// Manual mapping does not give the module a loader-assigned TLS slot. Keep
// these scheduler diagnostics process-wide instead of relying on __declspec(thread).
std::string LastSchedulerError;
const char* InitializationPhase = "not started";

void ReportSchedulerError(const char* Message)
{
    if (LastSchedulerError == Message)
        return;

    LastSchedulerError = Message;
    LOGF("TaskScheduler", "%s", Message);
}

static std::atomic<int> g_skippedExecuteFaults{0};
static std::atomic<bool> g_crashShieldInstalled{false};

static bool SchedulerKnobFileExists(const char* EnvName)
{
    if (!EnvName || strncmp(EnvName, "ASTOLFO_", 8) != 0)
        return false;
    char Leaf[64]{};
    size_t Out = 0;
    for (const char* p = EnvName + 8; *p && Out + 1 < sizeof(Leaf); ++p)
    {
        const char c = *p;
        Leaf[Out++] = (c == '_') ? '-' : (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    wchar_t Path[MAX_PATH]{};
    if (swprintf_s(Path, L"%%LOCALAPPDATA%%\\Astolfo\\%hs", Leaf) < 0)
        return false;
    wchar_t Expanded[MAX_PATH]{};
    if (!ExpandEnvironmentStringsW(Path, Expanded, MAX_PATH))
        return false;
    return GetFileAttributesW(Expanded) != INVALID_FILE_ATTRIBUTES;
}

static bool SchedulerEnvFlag(const char* Name)
{
    char Value[8]{};
    if (GetEnvironmentVariableA(Name, Value, sizeof(Value)) != 0)
        return true;
    return SchedulerKnobFileExists(Name);
}

static bool IsExecutableAddress(uintptr_t Address)
{
    MEMORY_BASIC_INFORMATION Mbi{};
    if (!VirtualQuery(reinterpret_cast<void*>(Address), &Mbi, sizeof(Mbi)) || Mbi.State != MEM_COMMIT)
        return false;
    const DWORD Protect = Mbi.Protect;
    return (Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// Heavy hooking (e.g. spy tooling) can make the client's Luau JIT call a
// native target that has since been freed, which faults as an execute access
// violation. Instead of taking the whole game down, emulate a return from that
// stray call so execution continues at the caller.
static LONG CALLBACK SkipExecuteFault(PEXCEPTION_POINTERS Info)
{
    auto* Rec = Info ? Info->ExceptionRecord : nullptr;
    auto* Ctx = Info ? Info->ContextRecord : nullptr;
    if (!Rec || !Ctx || Rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (Rec->NumberParameters < 2 || Rec->ExceptionInformation[0] != 8) // 8 == execute fault
        return EXCEPTION_CONTINUE_SEARCH;
    if (g_skippedExecuteFaults.load(std::memory_order_relaxed) > 512)
        return EXCEPTION_CONTINUE_SEARCH;

    const uintptr_t Target = static_cast<uintptr_t>(Rec->ExceptionInformation[1]);
    if (Ctx->Rip != Target)
        return EXCEPTION_CONTINUE_SEARCH;

    uintptr_t ReturnAddress = 0;
    __try
    {
        ReturnAddress = *reinterpret_cast<uintptr_t*>(Ctx->Rsp);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (!IsExecutableAddress(ReturnAddress))
        return EXCEPTION_CONTINUE_SEARCH;

    const int Skipped = g_skippedExecuteFaults.fetch_add(1, std::memory_order_relaxed);
    if (Skipped < 8)
        LOGF("TaskScheduler", "SkipExecuteFault: emulated return to %p (count=%d)",
             reinterpret_cast<void*>(ReturnAddress), Skipped + 1);
    Ctx->Rip = ReturnAddress;
    Ctx->Rsp += sizeof(uintptr_t);
    Ctx->Rax = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}
} // namespace

void task_scheduler::SetProtoCapabilities(Proto* Root, uintptr_t* Capabilities)
{
    if (!Root)
        return;

    std::vector<Proto*> Pending{Root};
    while (!Pending.empty())
    {
        Proto* Current = Pending.back();
        Pending.pop_back();
        if (!Current)
            continue;

        Current->userdata = Capabilities;
        if (Current->sizep < 0 || Current->sizep > 100000 || (!Current->p && Current->sizep != 0))
            continue;

        for (int Index = 0; Index < Current->sizep; ++Index)
            if (Current->p[Index])
                Pending.push_back(Current->p[Index]);
    }
}

void task_scheduler::SetThreadCapabilities(lua_State* L, int Level, uintptr_t Capabilities)
{
    if (!L || !L->userdata)
        return;

    L->userdata->Identity = Level;
    L->userdata->Capabilities = Capabilities;
}

void task_scheduler::SetIdentity(lua_State* Thread, int Identity, bool IsInstance)
{
    if (!Thread)
    {
        return;
    }
    if (!Thread->userdata)
    {
        return;
    }

    RobloxExtraSpace* basedData = reinterpret_cast<RobloxExtraSpace*>(Thread->userdata);
    basedData->Identity = Identity;
    basedData->Capabilities = Roblox::GetCapabilities(&Identity);

    if (IsInstance)
    {
        try
        {
            uintptr_t IdentityPointer = *reinterpret_cast<uintptr_t*>(Offsets::RobloxThread::IdentityPtr);
            if (!IdentityPointer || IdentityPointer > 0xFFFFFFFFFFFF)
            {
                return;
            }
            uintptr_t IdentityStructure = Roblox::GetIdentityStruct(IdentityPointer);
            if (!IdentityStructure)
            {
                return;
            }
            Roblox::WriteIdentityStructState(IdentityStructure, Identity, Roblox::GetCapabilities(&Identity));
        }
        catch (...)
        {
        }
    }
}

uintptr_t task_scheduler::GetDataModel()
{
    __try
    {
        uintptr_t FakeDataModel = *reinterpret_cast<uintptr_t*>(Offsets::DataModel::FakeDataModelPointer);
        if (!FakeDataModel)
            return 0;
        return *reinterpret_cast<uintptr_t*>(FakeDataModel + Offsets::DataModel::FakeDataModelToDataModel);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

uintptr_t task_scheduler::GetScriptContext(uintptr_t DataModel)
{
    if (!DataModel)
        return 0;
    __try
    {
        const auto lookup = [DataModel]()
        { return task_scheduler::GetJobByTypeName("WaitingHybridScriptsJob", DataModel); };
        const uintptr_t Job = lookup();
        if (!Job)
        {
            ReportSchedulerError("ScriptContext lookup: waiting hybrid job is missing");
            return 0;
        }
        const uintptr_t Context = *reinterpret_cast<uintptr_t*>(Job + ClientOffsets::jobs_offsets::scriptContext);
        if (!Context)
        {
            ReportSchedulerError("ScriptContext lookup: job context is null");
            return 0;
        }
        const uintptr_t ContextDataModel =
            *reinterpret_cast<uintptr_t*>(Context + ClientOffsets::ScriptContext::DataModel);
        if (ContextDataModel != DataModel &&
            ContextDataModel + ClientOffsets::DataModel::InstanceSubobject != DataModel)
        {
            char Message[256]{};
            snprintf(Message, sizeof(Message),
                     "ScriptContext DataModel mismatch: job=%p context=%p contextDataModel=%p expected=%p",
                     reinterpret_cast<void*>(Job), reinterpret_cast<void*>(Context),
                     reinterpret_cast<void*>(ContextDataModel), reinterpret_cast<void*>(DataModel));
            ReportSchedulerError(Message);
            return 0;
        }
        return Context;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ReportSchedulerError("ScriptContext lookup raised a memory exception");
        return 0;
    }
}

inline bool CheckMemory(uintptr_t address)
{
    if (address < 0x10000 || address > 0x7FFFFFFFFFFF)
        return false;

    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi)) == 0)
        return false;

    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD) || mbi.State != MEM_COMMIT)
        return false;

    return true;
}

inline lua_State* GetLuaStateForInstance(uintptr_t sc)
{
    if (!sc)
        return nullptr;
    __try
    {
        uintptr_t identity = 2;
        uintptr_t script = 0;
        lua_State* state = Roblox::GetLuaStateForInstance(sc, &identity, &script);
        if (!state || !CheckMemory(reinterpret_cast<uintptr_t>(state)) || state->tt != LUA_TTHREAD || !state->global)
            return nullptr;
        return state;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

// Scoped ScriptContext require bypass. The client-wide byte that lets a
// sandboxed thread require a game module is flipped on only while one of our
// own threads (identity 8) is inside require(), then restored to whatever it
// was. Between calls the byte reads clear, so memory-sampling integrity checks
// never see a lifted flag. The wrapper is a C function-pointer swap on the
// shared `require` closure, so it survives yielding/deferred callbacks that a
// per-thread Lua wrapper never saw, and it stays a C closure to reflection.
static lua_CFunction g_OriginalRequireFunction = nullptr;
static uintptr_t g_RequireScriptContext = 0;

static int ScopedRequireDispatch(lua_State* L)
{
    const bool FromExecutor = L && L->userdata && L->userdata->Identity >= 8;
    BOOLEAN* Bypass = nullptr;
    BOOLEAN Previous = FALSE;
    if (FromExecutor && g_RequireScriptContext && CheckMemory(g_RequireScriptContext))
    {
        Bypass = reinterpret_cast<BOOLEAN*>(g_RequireScriptContext + Offsets::ExtraSpace::RequireBypass);
        Previous = *Bypass;
        *Bypass = TRUE;
    }

    const int Results = g_OriginalRequireFunction ? g_OriginalRequireFunction(L) : 0;

    if (Bypass)
        *Bypass = Previous;
    return Results;
}

static void InstallScopedRequire(lua_State* L)
{
    if (!L || !L->gt)
        return;

    g_RequireScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);

    const int Top = lua_gettop(L);
    lua_getglobal(L, "require");
    if (lua_isfunction(L, -1))
    {
        Closure* Require = clvalue(luaA_toobject(L, -1));
        if (Require && Require->isC && Require->c.f != astolfo::cfg::WrapFn(ScopedRequireDispatch))
        {
            g_OriginalRequireFunction = Require->c.f;
            Require->c.f = astolfo::cfg::WrapFn(ScopedRequireDispatch);
        }
    }
    lua_settop(L, Top);
}

lua_State* task_scheduler::GetLuaState(uintptr_t ScriptContext, uintptr_t Identity, uintptr_t Script)
{
    return Roblox::GetLuaStateForInstance(ScriptContext, &Identity, &Script);
}

static bool IsGameLoaded(uintptr_t Datamodel)
{
    if (!Datamodel)
        return false;
    __try
    {
        // Both reads are plain fields of the DataModel object. Unlike a
        // `game:IsLoaded()` probe this never touches the Lua state, so it is
        // safe while the client is still building the join.
        // The DataModel keeps a valid ScriptContext in the app home/menu too
        // (PlaceId stays 0 there while IsLoaded is already set), so the loaded
        // byte is the authoritative gate for initialization.
        return *reinterpret_cast<uint8_t*>(Datamodel + ClientOffsets::DataModel::IsLoaded) != 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// POD-only reader so SchedulerTick (which constructs strings) stays free of
// MSVC's C2712 restriction on __try in unwinding functions.
struct LoadGateSnapshot
{
    int64_t PlaceId;
    uint8_t LoadedByte;
    uint8_t NeighborByte;
};

static void ReadLoadGateSnapshot(uintptr_t Datamodel, LoadGateSnapshot* Out)
{
    *Out = LoadGateSnapshot{};
    __try
    {
        // 52ce: Datamodel is the Instance subobject ("real"); the full DataModel
        // base is Instance - 0x1F0, and the PlaceId getter reads [full + 0xC8].
        Out->PlaceId = *reinterpret_cast<int64_t*>(Datamodel - ClientOffsets::DataModel::InstanceSubobject +
                                                    ClientOffsets::DataModel::PlaceId);
        Out->LoadedByte = *reinterpret_cast<uint8_t*>(Datamodel + ClientOffsets::DataModel::IsLoaded);
        Out->NeighborByte = *reinterpret_cast<uint8_t*>(Datamodel + ClientOffsets::DataModel::IsLoaded - 8);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        Out->PlaceId = 0;
        Out->LoadedByte = 0;
    }
}

// One-shot diagnostics for locating DataModel::GameLoaded in a build whose
// layout we do not know yet. It only reads memory, never touches the VM, and
// runs only when %LOCALAPPDATA%\Astolfo\diag-isloaded exists.
static bool DiagRead(uintptr_t Address, void* Out, size_t Size)
{
    if (!Address)
        return false;
    SIZE_T Got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(Address), Out, Size, &Got) &&
           Got == Size;
}

static std::string DiagDirectory()
{
    wchar_t Wide[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", Wide, MAX_PATH))
        return std::string();
    char Narrow[MAX_PATH * 3]{};
    const int Written = WideCharToMultiByte(CP_UTF8, 0, Wide, -1, Narrow, sizeof(Narrow), nullptr, nullptr);
    if (Written <= 0)
        return std::string();
    return std::string(Narrow) + "\\Astolfo\\";
}

static bool DiagIsLoadedRequested()
{
    const std::string Dir = DiagDirectory();
    if (Dir.empty())
        return false;
    const std::string Path = Dir + "diag-isloaded";
    return GetFileAttributesA(Path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static void DiagModuleRange(uintptr_t* Base, size_t* Size)
{
    *Base = 0;
    *Size = 0;
    HMODULE Module = GetModuleHandleW(nullptr);
    if (!Module)
        return;
    *Base = reinterpret_cast<uintptr_t>(Module);
    auto* Dos = reinterpret_cast<IMAGE_DOS_HEADER*>(Module);
    if (Dos->e_magic != IMAGE_DOS_SIGNATURE)
        return;
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(*Base + Dos->e_lfanew);
    if (Nt->Signature == IMAGE_NT_SIGNATURE)
        *Size = Nt->OptionalHeader.SizeOfImage;
}

static bool DiagMemberName(uintptr_t Descriptor, char* Out, size_t Capacity)
{
    Out[0] = '\0';
    uintptr_t NamePtr = 0;
    if (DiagRead(Descriptor + 0x8, &NamePtr, sizeof(NamePtr)) && NamePtr > 0x10000 &&
        NamePtr < 0x7FFFFFFFFFFF)
    {
        if (DiagRead(NamePtr, Out, Capacity - 1))
        {
            Out[Capacity - 1] = '\0';
            if (Out[0] >= 0x20 && Out[0] <= 0x7E)
                return true;
        }
    }
    if (DiagRead(Descriptor + 0x8, Out, Capacity - 1))
    {
        Out[Capacity - 1] = '\0';
        if (Out[0] >= 0x20 && Out[0] <= 0x7E)
            return true;
    }
    return false;
}

static void DiagDumpIsLoaded(uintptr_t DataModel)
{
    const std::string Dir = DiagDirectory();
    if (Dir.empty())
        return;

    std::ofstream Out(Dir + "isloaded-desc.txt", std::ios::trunc);
    if (!Out)
    {
        LOGF("Diag", "cannot open isloaded-desc.txt");
        return;
    }

    uintptr_t Base = 0;
    size_t ImageSize = 0;
    DiagModuleRange(&Base, &ImageSize);
    Out << "datamodel=0x" << std::hex << DataModel << " base=0x" << Base << " size=0x" << ImageSize << std::dec
        << "\n";

    uintptr_t Class = 0;
    if (!DiagRead(DataModel + 0x18, &Class, sizeof(Class)) || !Class)
    {
        Out << "class descriptor unreadable\n";
        LOGF("Diag", "IsLoaded dump: class descriptor unreadable");
        return;
    }

    char ClassName[128]{};
    uintptr_t ClassNamePtr = 0;
    if (DiagRead(Class + 0x8, &ClassNamePtr, sizeof(ClassNamePtr)) && ClassNamePtr)
        DiagRead(ClassNamePtr, ClassName, sizeof(ClassName) - 1);
    Out << "class=0x" << std::hex << Class << std::dec << " name=" << ClassName << "\n";

    uintptr_t Table = 0;
    uint32_t Mask = 0;
    const bool HasMap = DiagRead(Class + 0x208, &Table, sizeof(Table)) &&
                        DiagRead(Class + 0x1F0, &Mask, sizeof(Mask)) && Table && Mask != 0xFFFFFFFFu &&
                        Mask < 0x4000;
    Out << "memberMap table=0x" << std::hex << Table << std::dec << " mask=" << Mask << "\n";
    if (!HasMap)
    {
        LOGF("Diag", "IsLoaded dump: member map unreadable");
        return;
    }

    int Logged = 0;
    bool Found = false;
    for (uint32_t i = 0; i <= Mask; ++i)
    {
        uintptr_t Descriptor = 0;
        if (!DiagRead(Table + static_cast<uintptr_t>(i) * 0x10, &Descriptor, sizeof(Descriptor)) || !Descriptor)
            continue;
        char Name[128]{};
        if (!DiagMemberName(Descriptor, Name, sizeof(Name)))
            continue;
        if (std::strcmp(Name, "IsLoaded") != 0)
        {
            if (Logged < 400)
            {
                Out << "member " << Name << " desc=0x" << std::hex << Descriptor << std::dec << "\n";
                ++Logged;
            }
            continue;
        }

        Found = true;
        Out << "MATCH IsLoaded desc=0x" << std::hex << Descriptor << std::dec << "\n";
        unsigned char Bytes[0x200]{};
        if (!DiagRead(Descriptor, Bytes, sizeof(Bytes)))
        {
            Out << "descriptor unreadable\n";
            break;
        }
        for (size_t Off = 0; Off + 8 <= sizeof(Bytes); Off += 8)
        {
            uintptr_t Value = 0;
            std::memcpy(&Value, Bytes + Off, sizeof(Value));
            Out << "  +0x" << std::hex << Off << " = 0x" << Value;
            if (Value >= Base && Value < Base + ImageSize)
                Out << "  rva=0x" << (Value - Base);
            Out << std::dec << "\n";
        }

        for (size_t Off = 0; Off + 8 <= sizeof(Bytes); Off += 8)
        {
            uintptr_t Value = 0;
            std::memcpy(&Value, Bytes + Off, sizeof(Value));
            if (Value < Base || Value >= Base + ImageSize)
                continue;
            char CodePath[600]{};
            std::snprintf(CodePath, sizeof(CodePath), "%sisloaded-fn-%llx.bin", Dir.c_str(),
                          static_cast<unsigned long long>(Value - Base));
            std::ofstream Code(CodePath, std::ios::binary | std::ios::trunc);
            unsigned char Chunk[0x200]{};
            if (Code && DiagRead(Value, Chunk, sizeof(Chunk)))
                Code.write(reinterpret_cast<const char*>(Chunk), sizeof(Chunk));
        }
        break;
    }

    LOGF("Diag", "IsLoaded dump: name=%s members=%d found=%d", ClassName, Logged, Found ? 1 : 0);
}


// Whole queue per tick: handing out one script per step made a batch of N
// scripts cost N frames before the last one even loaded.
static void DrainExecutionQueue(lua_State* L)
{
    // The bridge probes arrive within a second of injection, i.e. exactly while
    // the deferred environment init is still queued. Resuming a chunk on the
    // partially built state faulted inside the client (0xC0000005 right after
    // "environment initialization queued") on a reporter's machine, so the
    // queue waits until the environment really exists. Nothing is dropped: the
    // requests stay queued and run on the first drain after initialization.
    if (!Shared::IsInitializedOnGame.load(std::memory_order_acquire))
        return;

    std::vector<std::string> PendingSource;
    std::vector<std::string> PendingBytecode;
    {
        std::lock_guard<std::mutex> lock(Shared::ExecutionRequestsMutex);
        if (!L || (Shared::ExecutionRequests.empty() && Shared::CompiledExecutionRequests.empty()))
            return;

        PendingSource.swap(Shared::ExecutionRequests);
        PendingBytecode.swap(Shared::CompiledExecutionRequests);
    }

    LOGF("TaskScheduler", "Draining execution queue: source=%zu bytecode=%zu", PendingSource.size(),
         PendingBytecode.size());

    for (const std::string& Bytecode : PendingBytecode)
    {
        if (!Bytecode.empty())
            Execution::ExecuteBytecode(L, Bytecode);
    }
    for (std::string& Script : PendingSource)
    {
        if (!Script.empty())
            Execution::ExecuteScript(L, std::move(Script));
    }
}

static std::atomic<bool> g_ExecutionPumpArmed{false};

// Initialization is queued onto the engine's script thread (the thread that
// owns the DataModel lock) with task.defer. Doing it from the window tick
// raced the game's own scripts and produced 0xC0000005 / 0x80000003 on the
// first frame after a join. Reset() and the pump also have to agree on when
// the Lua state may be touched, hence the in-flight counter.
static std::atomic<bool> g_InitPending{false};
static std::atomic<uint64_t> g_InitPendingSinceMs{0};
static std::atomic<uint64_t> g_InitToken{0};
// When the environment became usable. The window tick uses it to stay out of
// the Lua state until the engine-side heartbeat pump has armed.
static std::atomic<uint64_t> g_InitializedAtMs{0};
static std::atomic<bool> g_ResetInProgress{false};
static std::atomic<int> g_PumpInFlight{0};

// The deferred init callback starts on the engine thread while Reset() may run
// on the window thread. Reset() invalidates the token, then waits for any
// callback that already passed the token check to leave the Lua state alone.
static std::mutex g_InitGateMutex;
static std::atomic<int> g_InitInFlight{0};

// Initialization has to run on the thread that owns the Lua state. The window
// procedure (Roblox's UI thread) used to do it, which meant pushing values into
// a live lua_State while the script scheduler was running on another thread.
// On affected clients the engine later dispatched a corrupted closure and died
// inside Hyperion before our deferred callback logged its first line. The job
// step is the safe re-entry point; this flag is only an escape hatch for
// machines where the job hook cannot be installed.
static bool AllowWindowThreadInit()
{
    char Env[8]{};
    if (GetEnvironmentVariableA("ASTOLFO_ALLOW_WINDOW_INIT", Env, sizeof(Env)) != 0)
        return true;

    wchar_t Path[MAX_PATH]{};
    if (swprintf_s(Path, L"%%LOCALAPPDATA%%\\Astolfo\\allow-window-init") < 0)
        return false;

    wchar_t Expanded[MAX_PATH]{};
    if (!ExpandEnvironmentStringsW(Path, Expanded, MAX_PATH))
        return false;

    return GetFileAttributesW(Expanded) != INVALID_FILE_ATTRIBUTES;
}

// Parking is intentionally split: the bridge thread flips the suspended flag
// at once (so no new Lua work starts), while the reset itself runs on the
// engine/window thread where every other teardown runs.
static std::atomic<bool> g_ExecutorSuspended{false};
static std::atomic<bool> g_PauseRequested{false};
static std::atomic<bool> g_ResumeRequested{false};

void task_scheduler::RequestSuspend()
{
    g_ExecutorSuspended.store(true, std::memory_order_release);
    g_PauseRequested.store(true, std::memory_order_release);
    g_ResumeRequested.store(false, std::memory_order_release);
}

void task_scheduler::RequestResume()
{
    g_ResumeRequested.store(true, std::memory_order_release);
    g_PauseRequested.store(false, std::memory_order_release);
}

bool task_scheduler::ExecutorSuspended()
{
    return g_ExecutorSuspended.load(std::memory_order_acquire);
}

void task_scheduler::ArmExecutionPump()
{
    g_ExecutionPumpArmed.store(true, std::memory_order_release);
}

bool task_scheduler::ExecutionPumpArmed()
{
    return g_ExecutionPumpArmed.load(std::memory_order_acquire);
}

void task_scheduler::PumpExecution()
{
    if (g_ExecutorSuspended.load(std::memory_order_acquire))
        return;
    if (!Shared::ExploitThread || !g_ExecutionPumpArmed.load(std::memory_order_acquire))
        return;
    if (g_ResetInProgress.load(std::memory_order_acquire))
        return;

    g_PumpInFlight.fetch_add(1, std::memory_order_acq_rel);
    if (g_ResetInProgress.load(std::memory_order_acquire))
    {
        g_PumpInFlight.fetch_sub(1, std::memory_order_acq_rel);
        return;
    }

    // Runs inside a RunService.Heartbeat callback, i.e. on the engine's script
    // thread while that thread owns the DataModel lock. Starting new chunks and
    // resuming yielded ones here is the only safe re-entry point available
    // without patching Hyperion-protected code.
    static std::atomic<int> PumpLogs{0};
    if (PumpLogs.fetch_add(1, std::memory_order_relaxed) < 24)
        Yielding::LogResumeLockState("PumpExecution enter");
    DrainExecutionQueue(Shared::ExploitThread);
    Yielding::RunYield();

    g_PumpInFlight.fetch_sub(1, std::memory_order_acq_rel);
}

int ScriptsHandler(lua_State* L)
{
    if (g_ExecutorSuspended.load(std::memory_order_acquire))
        return 0;
    lua_State* BoundExecutorThread = static_cast<lua_State*>(lua_touserdata(L, lua_upvalueindex(1)));
    if (!BoundExecutorThread || BoundExecutorThread != Shared::ExploitThread)
        return 0;

    DrainExecutionQueue(BoundExecutorThread);

    Raknet::ProcessCallbacks(BoundExecutorThread);

    Yielding::RunYield();

    return 0;
}

static void RestoreJobVtableSafely()
{
    __try
    {
        if (Shared::LastWaitingHybridScriptsJob && Shared::OriginalHybridJobVtable &&
            CheckMemory(Shared::LastWaitingHybridScriptsJob) &&
            *reinterpret_cast<uintptr_t**>(Shared::LastWaitingHybridScriptsJob) == Shared::HybridJobVtable)
        {
            *reinterpret_cast<uintptr_t**>(Shared::LastWaitingHybridScriptsJob) = Shared::OriginalHybridJobVtable;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static std::mutex g_StepHookMutex;
static std::mutex g_ExecuteGameMutex;
static int g_InitExceptionCount = 0;
constexpr int kMaxInitExceptions = 3;

static std::atomic<uint64_t> g_LastStepTickMs{0};
static std::atomic<DWORD> g_StepThreadId{0};
static std::atomic<const char*> g_StepPhase{"idle"};
static std::atomic<bool> g_InStepHook{false};
#ifdef _DEBUG
static std::atomic<bool> g_WatchdogStarted{false};

static void DescribeAddress(uintptr_t addr, char* out, size_t outSize)
{
    HMODULE mod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &mod) &&
        mod)
    {
        char path[MAX_PATH]{};
        GetModuleFileNameA(mod, path, MAX_PATH);
        const char* base = strrchr(path, '\\');
        base = base ? base + 1 : path;
        snprintf(out, outSize, "%s+0x%llX", base,
                 static_cast<unsigned long long>(addr - reinterpret_cast<uintptr_t>(mod)));
        return;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi)) && mbi.AllocationBase)
    {
        snprintf(out, outSize, "alloc(0x%p)+0x%llX", mbi.AllocationBase,
                 static_cast<unsigned long long>(addr - reinterpret_cast<uintptr_t>(mbi.AllocationBase)));
        return;
    }
    snprintf(out, outSize, "unknown");
}

static bool TryDumpLuaStateStack(uintptr_t cand, char* out, size_t outSize)
{
    if (!CheckMemory(cand) || !CheckMemory(cand + sizeof(lua_State)))
        return false;
    __try
    {
        auto* L = reinterpret_cast<lua_State*>(cand);
        if (L->tt != LUA_TTHREAD)
            return false;
        if (!L->global || !CheckMemory(reinterpret_cast<uintptr_t>(L->global)))
            return false;
        if (!L->base_ci || !L->ci || L->ci < L->base_ci || (L->ci - L->base_ci) > 512)
            return false;
        if (!CheckMemory(reinterpret_cast<uintptr_t>(L->ci)))
            return false;

        size_t pos = 0;
        pos += static_cast<size_t>(
            snprintf(out + pos, outSize - pos, "L=%p depth=%td [", L, L->ci - L->base_ci));
        int frames = 0;
        for (CallInfo* ci = L->ci; ci >= L->base_ci && frames < 12 && pos + 64 < outSize; --ci, ++frames)
        {
            if (!CheckMemory(reinterpret_cast<uintptr_t>(ci)) || !ci->func ||
                !CheckMemory(reinterpret_cast<uintptr_t>(ci->func)))
                break;
            if (!ttisfunction(ci->func))
                continue;
            Closure* cl = clvalue(ci->func);
            if (!cl || !CheckMemory(reinterpret_cast<uintptr_t>(cl)))
                continue;
            if (cl->isC)
            {
                TString* dnTs = static_cast<TString*>(cl->c.debugname);
                const char* dn = (dnTs && CheckMemory(reinterpret_cast<uintptr_t>(dnTs))) ? getstr(dnTs) : "?";
                char fdesc[64]{};
                DescribeAddress(reinterpret_cast<uintptr_t>(static_cast<lua_CFunction>(cl->c.f)), fdesc, sizeof(fdesc));
                pos += static_cast<size_t>(
                    snprintf(out + pos, outSize - pos, "C:%s(%s) <- ", dn, fdesc));
            }
            else
            {
                Proto* p = cl->l.p;
                if (p && CheckMemory(reinterpret_cast<uintptr_t>(p)))
                {
                    TString* srcTs = static_cast<TString*>(p->source);
                    const char* src = (srcTs && CheckMemory(reinterpret_cast<uintptr_t>(srcTs))) ? getstr(srcTs) : "?";
                    TString* dnTs = static_cast<TString*>(p->debugname);
                    const char* dn = (dnTs && CheckMemory(reinterpret_cast<uintptr_t>(dnTs))) ? getstr(dnTs) : "";
                    int pc = -1;
                    Instruction* code = static_cast<Instruction*>(p->code);
                    if (ci->savedpc && code && ci->savedpc >= code && (ci->savedpc - code) < p->sizecode)
                        pc = static_cast<int>(ci->savedpc - code);
                    pos += static_cast<size_t>(
                        snprintf(out + pos, outSize - pos, "L:%s:%d(%s)@pc=%d <- ", src, p->linedefined, dn, pc));
                }
            }
        }
        if (pos + 2 < outSize)
            snprintf(out + pos, outSize - pos, "]");
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static void DumpLuaStackFromContext(const CONTEXT& ctx, DWORD tid)
{
    const uintptr_t regs[] = {
        ctx.Rax, ctx.Rbx, ctx.Rcx, ctx.Rdx, ctx.Rsi, ctx.Rdi, ctx.Rbp, ctx.Rsp,
        ctx.R8,  ctx.R9,  ctx.R10, ctx.R11, ctx.R12, ctx.R13, ctx.R14, ctx.R15,
    };
    char buf[1024]{};
    for (uintptr_t r : regs)
    {
        if (TryDumpLuaStateStack(r, buf, sizeof(buf)))
        {
            LOGF("Watchdog", "  LuaStack(reg) tid=%lu %s", static_cast<unsigned long>(tid), buf);
            return;
        }
    }
    if (ctx.Rsp > 0x10000)
    {
        const uintptr_t* sp = reinterpret_cast<const uintptr_t*>(ctx.Rsp);
        for (int s = 0; s < 64; ++s)
        {
            uintptr_t val = 0;
            __try
            {
                val = sp[s];
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }
            if (TryDumpLuaStateStack(val, buf, sizeof(buf)))
            {
                LOGF("Watchdog", "  LuaStack(rsp+%d) tid=%lu %s", s * 8, static_cast<unsigned long>(tid), buf);
                return;
            }
        }
    }
}

static void StartHangWatchdogOnce()
{
    if (g_WatchdogStarted.exchange(true))
        return;

    std::thread(
        []()
        {
            bool reported = false;
            while (true)
            {
                Sleep(1000);
                if (!Shared::IsInitializedOnGame || Shared::JobStepLocked)
                {
                    reported = false;
                    continue;
                }
                const uint64_t last = g_LastStepTickMs.load(std::memory_order_acquire);
                const uint64_t now = GetTickCount64();
                if (last == 0 || now <= last)
                {
                    reported = false;
                    continue;
                }
                const uint64_t stalledMs = now - last;
                if (stalledMs < 3000)
                {
                    reported = false;
                    continue;
                }
                if (reported)
                    continue;
                reported = true;

                const DWORD tid = g_StepThreadId.load(std::memory_order_acquire);
                const char* phase = g_StepPhase.load(std::memory_order_acquire);
                const bool inHook = g_InStepHook.load(std::memory_order_acquire);

                uintptr_t rip = 0;
                uintptr_t rip2 = 0;
                uintptr_t rsp = 0;
                char ripDesc[128] = "unavailable";
                char rip2Desc[128] = "unavailable";
                if (tid != 0)
                {
                    HANDLE hThread =
                        OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
                    if (hThread)
                    {
                        auto sampleRip = [&](uintptr_t& outRip, uintptr_t& outRsp, char* desc, size_t descSz)
                        {
                            if (SuspendThread(hThread) != static_cast<DWORD>(-1))
                            {
                                CONTEXT ctx{};
                                ctx.ContextFlags = CONTEXT_CONTROL;
                                if (GetThreadContext(hThread, &ctx))
                                {
                                    outRip = static_cast<uintptr_t>(ctx.Rip);
                                    outRsp = static_cast<uintptr_t>(ctx.Rsp);
                                    DescribeAddress(outRip, desc, descSz);
                                }
                                ResumeThread(hThread);
                            }
                        };
                        sampleRip(rip, rsp, ripDesc, sizeof(ripDesc));
                        Sleep(200);
                        uintptr_t rsp2 = 0;
                        sampleRip(rip2, rsp2, rip2Desc, sizeof(rip2Desc));
                        CloseHandle(hThread);
                    }
                }

                LOGF("Watchdog",
                     "HANG DETECTED (%llums): phase=%s inStepHook=%d tid=%lu rip1=0x%llX (%s) rip2=0x%llX (%s) %s "
                     "rsp=0x%llX",
                     static_cast<unsigned long long>(stalledMs), phase ? phase : "null", inHook ? 1 : 0,
                     static_cast<unsigned long>(tid), static_cast<unsigned long long>(rip), ripDesc,
                     static_cast<unsigned long long>(rip2), rip2Desc,
                     (rip != 0 && rip == rip2) ? "[STUCK/BLOCKED]" : "[SPINNING]",
                     static_cast<unsigned long long>(rsp));

                // Dump any thread in this process that is spinning outside ntdll/win32u
                // OR has a return address inside Astolfo Module.dll on its stack.
                HMODULE selfMod = nullptr;
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(&DescribeAddress), &selfMod);
                uintptr_t selfStart = reinterpret_cast<uintptr_t>(selfMod);
                uintptr_t selfEnd = 0;
                if (selfMod)
                {
                    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(selfMod);
                    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(selfStart + dos->e_lfanew);
                    selfEnd = selfStart + nt->OptionalHeader.SizeOfImage;
                }

                const DWORD myPid = GetCurrentProcessId();
                const DWORD myTid = GetCurrentThreadId();
                HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
                if (snap != INVALID_HANDLE_VALUE)
                {
                    THREADENTRY32 te{};
                    te.dwSize = sizeof(te);
                    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
                    {
                        if (te.th32OwnerProcessID != myPid || te.th32ThreadID == myTid)
                            continue;
                        HANDLE hT = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                               FALSE, te.th32ThreadID);
                        if (!hT)
                            continue;
                        if (SuspendThread(hT) != static_cast<DWORD>(-1))
                        {
                            CONTEXT tctx{};
                            tctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                            if (GetThreadContext(hT, &tctx))
                            {
                                const uintptr_t tRip = static_cast<uintptr_t>(tctx.Rip);
                                char tDesc[128]{};
                                DescribeAddress(tRip, tDesc, sizeof(tDesc));

                                char modHits[256]{};
                                size_t hitPos = 0;
                                if (selfStart && selfEnd && tctx.Rsp > 0x10000)
                                {
                                    const uintptr_t* sp = reinterpret_cast<const uintptr_t*>(tctx.Rsp);
                                    for (int s = 0; s < 128 && hitPos + 24 < sizeof(modHits); ++s)
                                    {
                                        uintptr_t val = 0;
                                        __try
                                        {
                                            val = sp[s];
                                        }
                                        __except (EXCEPTION_EXECUTE_HANDLER)
                                        {
                                            break;
                                        }
                                        if (val >= selfStart && val < selfEnd)
                                        {
                                            hitPos += static_cast<size_t>(
                                                snprintf(modHits + hitPos, sizeof(modHits) - hitPos, "+0x%llX ",
                                                         static_cast<unsigned long long>(val - selfStart)));
                                        }
                                    }
                                }

                                const bool inSystemWait = strstr(tDesc, "ntdll.dll") != nullptr ||
                                                          strstr(tDesc, "win32u.dll") != nullptr ||
                                                          strstr(tDesc, "KERNELBASE.dll") != nullptr;
                                if (!inSystemWait || hitPos > 0)
                                {
                                    LOGF("Watchdog", "  Thread tid=%lu rip=%s moduleStack=[%s]",
                                         static_cast<unsigned long>(te.th32ThreadID), tDesc, modHits);
                                    if (!inSystemWait)
                                        DumpLuaStackFromContext(tctx, te.th32ThreadID);
                                }
                            }
                            ResumeThread(hT);
                        }
                        CloseHandle(hT);
                    }
                    CloseHandle(snap);
                }
            }
        })
        .detach();
}
#else
static void StartHangWatchdogOnce() {}
#endif

static std::mutex g_ArmedTpMutex;
static std::vector<std::string> g_ArmedTpScripts;

void Reset()
{
    // Stop the engine-side pump before touching any library state, then wait
    // for a frame that is already inside DrainExecutionQueue/RunYield to
    // return. Without this the window thread freed hooks and library state
    // while the heartbeat callback was using them, which corrupted the next
    // environment and crashed on the following join.
    g_ResetInProgress.store(true, std::memory_order_release);
    g_ExecutionPumpArmed.store(false, std::memory_order_release);
    {
        // Publish the invalidation under the same lock the deferred callback
        // takes before it enters the Lua state. A callback that already passed
        // that check is counted in g_InitInFlight and waited for below.
        std::lock_guard<std::mutex> gate(g_InitGateMutex);
        g_InitToken.fetch_add(1, std::memory_order_acq_rel);
        g_InitPending.store(false, std::memory_order_release);
    }
    for (int i = 0; i < 1000 && g_PumpInFlight.load(std::memory_order_acquire) != 0; ++i)
        Sleep(1);
    for (int i = 0; i < 15000 && g_InitInFlight.load(std::memory_order_acquire) != 0; ++i)
        Sleep(1);
    // The init callback may have armed the pump after the first clear above.
    g_ExecutionPumpArmed.store(false, std::memory_order_release);

    Shared::JobStepLocked = true;
    Shared::IsInitializedOnGame = false;
    g_InitExceptionCount = 0;
    Shared::StateGeneration.fetch_add(1);

    std::lock_guard<std::mutex> stepLock(g_StepHookMutex);

    RestoreJobVtableSafely();

    Websocket::teardown();
    Drawing::ResetLibraryState();
    Closures::ResetLibraryState();
    Signals::ResetLibraryState();
    Reflection::ResetLibraryState();
    Actor::ResetLibraryState();
    Miscellaneous::ResetLibraryState();
    Oth::ResetLibrary();

    Shared::ExploitThread = nullptr;
    Shared::RobloxState = nullptr;
    Shared::ScriptContext = 0;

    {
        std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
        std::queue<std::function<void()>> empty;
        Shared::YieldQueue.swap(empty);
    }
    {
        std::lock_guard<std::mutex> lock(Shared::ExecutionRequestsMutex);
        Shared::ExecutionRequests.clear();
        Shared::CompiledExecutionRequests.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_ArmedTpMutex);
        g_ArmedTpScripts.clear();
    }
    {
        std::unique_lock<std::shared_mutex> lock(Shared::ExecutorClosuresMutex);
        Shared::ExecutorClosures.clear();
    }
    Raknet::ResetHook(true);

    // ImGui belongs to the render thread; this runs on the game thread.
    module::core::graphics::ui::c_ui::queue_toast("TPHandler", "Cleanup done");
    g_ResetInProgress.store(false, std::memory_order_release);
}

static int RunArmedTeleportScripts(lua_State*)
{
    std::vector<std::string> scripts;
    {
        std::lock_guard<std::mutex> lock(g_ArmedTpMutex);
        scripts.swap(g_ArmedTpScripts);
    }
    for (std::string& script : scripts)
    {
        if (!script.empty())
            task_scheduler::RequestExecution(std::move(script));
    }
    return 0;
}

static void DispatchTeleportQueue()
{
    std::vector<std::string> pendingTeleportScripts;
    {
        std::lock_guard<std::mutex> lock(Shared::TeleportQueueMutex);
        pendingTeleportScripts.swap(Shared::TeleportQueue);
    }
    if (pendingTeleportScripts.empty())
        return;

    {
        std::lock_guard<std::mutex> lock(g_ArmedTpMutex);
        for (std::string& script : pendingTeleportScripts)
        {
            if (!script.empty())
                g_ArmedTpScripts.push_back(std::move(script));
        }
        if (g_ArmedTpScripts.empty())
            return;
    }

    if (Shared::ExploitThread)
    {
        std::string dispatchGlobal = XORSTR("__astolfo_dispatch_tp");
        lua_pushcclosure(Shared::ExploitThread, RunArmedTeleportScripts, dispatchGlobal.c_str(), 0);
        lua_setglobal(Shared::ExploitThread, dispatchGlobal.c_str());
    }

    LOGF("TaskScheduler", "Arming %zu queued teleport script(s) for post-load dispatch", pendingTeleportScripts.size());
    task_scheduler::RequestExecution(
        XORSTR("if not game:IsLoaded() then game.Loaded:Wait() end\n"
               "local p = game:GetService('Players')\n"
               "local t0 = os.clock()\n"
               "while not p.LocalPlayer and (os.clock() - t0) < 10 do task.wait() end\n"
               "task.wait(0.25)\n"
               "if __astolfo_dispatch_tp then __astolfo_dispatch_tp() end"));
}

// C2712: a function that uses __try may not also contain objects that need
// unwinding, so the gate check lives in its own helper.
static bool BeginDeferredEnvironmentInit(uint64_t Token)
{
    std::lock_guard<std::mutex> gate(g_InitGateMutex);
    if (Token != g_InitToken.load(std::memory_order_acquire) ||
        g_ResetInProgress.load(std::memory_order_acquire) || !Shared::ExploitThread ||
        Shared::IsInitializedOnGame)
    {
        g_InitPending.store(false, std::memory_order_release);
        return false;
    }
    // Reset() may run while this callback is inside the Lua state. Count
    // ourselves before releasing the gate so Reset() cannot drop the
    // environment under us.
    g_InitInFlight.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

// Runs from a task.defer callback created by ScheduleDeferredInit below. By
// the time the engine invokes it, the DataModel lock is held by the script
// thread, which is the only context where ClearInstanceFastPaths and the
// metatable hooks may safely mutate the shared Lua state.
static int DeferredEnvironmentInit(lua_State* L)
{
    // Keep this line before the first Lua API call: it is the only marker that
    // separates "the engine never dispatched the callback" from "the callback
    // ran and the environment crashed".
    LOGF("TaskScheduler", "deferred environment init: entered L=%p top=%d tid=%lu", reinterpret_cast<void*>(L),
         L ? lua_gettop(L) : -1, static_cast<unsigned long>(GetCurrentThreadId()));

    if (SchedulerEnvFlag("ASTOLFO_DEFER_NOOP"))
    {
        LOGF("TaskScheduler", "ASTOLFO_DEFER_NOOP: deferred environment init skipped");
        return 0;
    }

    const uint64_t Token = static_cast<uint64_t>(lua_tointeger(L, lua_upvalueindex(1)));
    if (!BeginDeferredEnvironmentInit(Token))
    {
        LOGF("TaskScheduler", "deferred environment init: abandoned by gate (token=%llu current=%llu)",
             static_cast<unsigned long long>(Token),
             static_cast<unsigned long long>(g_InitToken.load(std::memory_order_acquire)));
        return 0;
    }

    LOGF("TaskScheduler", "deferred environment init: begin tid=%lu",
         static_cast<unsigned long>(GetCurrentThreadId()));
    bool Initialized = false;
    __try
    {
        Environment->initalizeEnvironment(Shared::ExploitThread);
        InstallScopedRequire(Shared::ExploitThread);
        Initialized = true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        LOGF("TaskScheduler", "deferred environment init exception 0x%08lX", GetExceptionCode());
    }

    const bool Abandoned = Token != g_InitToken.load(std::memory_order_acquire) ||
                           g_ResetInProgress.load(std::memory_order_acquire);
    if (Initialized && !Abandoned)
    {
        Shared::IsInitializedOnGame = true;
        g_InitializedAtMs.store(GetTickCount64(), std::memory_order_release);
        g_InitExceptionCount = 0;
        LastSchedulerError.clear();
        LOGF("TaskScheduler", "Execution initialized (deferred): context=%p main=%p executor=%p",
             reinterpret_cast<void*>(Shared::ScriptContext), reinterpret_cast<void*>(Shared::RobloxState),
             reinterpret_cast<void*>(Shared::ExploitThread));
        DispatchTeleportQueue();
    }
    else if (!Abandoned)
    {
        ++g_InitExceptionCount;
        const bool GiveUp = g_InitExceptionCount >= kMaxInitExceptions;
        if (GiveUp)
            Shared::JobStepLocked = true;
        char Message[192]{};
        snprintf(Message, sizeof(Message), "Deferred initialization failed (%d/%d)%s", g_InitExceptionCount,
                 kMaxInitExceptions, GiveUp ? "; scheduler locked" : "");
        ReportSchedulerError(Message);
    }
    g_InitPending.store(false, std::memory_order_release);
    g_InitInFlight.fetch_sub(1, std::memory_order_acq_rel);
    return 0;
}

static bool ScheduleDeferredInit(lua_State* L, uint64_t Token)
{
    if (!L)
        return false;

    LOGF("TaskScheduler", "task.defer(init): pushing callback L=%p tid=%lu top=%d", reinterpret_cast<void*>(L),
         static_cast<unsigned long>(GetCurrentThreadId()), lua_gettop(L));

    const int Top = lua_gettop(L);
    lua_pushinteger(L, static_cast<lua_Integer>(Token));
    lua_pushcclosure(L, DeferredEnvironmentInit, XORSTR("__astolfo_init_env"), 1);
    lua_getglobal(L, "task");
    if (!lua_istable(L, -1))
    {
        lua_settop(L, Top);
        return false;
    }
    lua_getfield(L, -1, "defer");
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, Top);
        return false;
    }
    lua_remove(L, -2);
    lua_insert(L, -2);
    const int Status = lua_pcall(L, 1, 0, 0);
    if (Status != LUA_OK)
    {
        const char* Error = lua_tostring(L, -1);
        LOGF("TaskScheduler", "task.defer(init) failed: %s", Error ? Error : "non-string error");
        lua_settop(L, Top);
        return false;
    }
    LOGF("TaskScheduler", "task.defer(init): queued token=%llu", static_cast<unsigned long long>(Token));
    lua_settop(L, Top);
    return true;
}

static std::atomic<bool> g_InitRunning{false};

static int ReadSchedulerLimitKnob(const char* Name)
{
    if (Name && strncmp(Name, "ASTOLFO_", 8) == 0)
    {
        char Leaf[64]{};
        size_t Out = 0;
        for (const char* p = Name + 8; *p && Out + 1 < sizeof(Leaf); ++p)
        {
            const char c = *p;
            Leaf[Out++] = (c == '_') ? '-' : (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
        }
        wchar_t Path[MAX_PATH]{};
        if (swprintf_s(Path, L"%%LOCALAPPDATA%%\\Astolfo\\%hs", Leaf) > 0)
        {
            wchar_t Expanded[MAX_PATH]{};
            if (ExpandEnvironmentStringsW(Path, Expanded, MAX_PATH))
            {
                FILE* File = nullptr;
                if (_wfopen_s(&File, Expanded, L"rb") == 0 && File)
                {
                    char Buffer[32]{};
                    const size_t Got = fread(Buffer, 1, sizeof(Buffer) - 1, File);
                    fclose(File);
                    if (Got > 0)
                        return atoi(Buffer);
                }
            }
        }
    }
    char Value[16]{};
    if (GetEnvironmentVariableA(Name, Value, sizeof(Value)) == 0)
        return 0;
    return atoi(Value);
}

static bool InitializeGameImpl()
{
    if (Shared::IsInitializedOnGame)
        return true;

    if (!g_InStepHook.load(std::memory_order_acquire) && !AllowWindowThreadInit())
    {
        static std::atomic<int> Refused{0};
        if (Refused.fetch_add(1, std::memory_order_relaxed) == 0)
            LOGF("TaskScheduler", "init request on window thread refused; waiting for the engine job hook");
        return false;
    }

    if (g_InitPending.load(std::memory_order_acquire))
    {
        // The environment is already queued on the engine thread. Starting a
        // second one here would build two exploit threads against the same
        // Lua state.
        if (GetTickCount64() - g_InitPendingSinceMs.load(std::memory_order_acquire) < 5000)
            return false;
        g_InitPending.store(false, std::memory_order_release);
        LOGF("TaskScheduler", "deferred init timed out; retrying on the window thread");
    }

    const int LimitStage = ReadSchedulerLimitKnob("ASTOLFO_INIT_LIMIT");
    // Off by default: on 0.751 the VEH intercepts Hyperion's own AV trampoline
    // and destabilises the client. Kept as an explicit opt-in knob only.
    if (!g_crashShieldInstalled.exchange(true) && SchedulerEnvFlag("ASTOLFO_SKIP_VEH"))
        AddVectoredExceptionHandler(1, SkipExecuteFault);

    InitializationPhase = "ScriptContext lookup";
    uintptr_t ScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);

    if (!ScriptContext)
        return false;
    InitializationPhase = "native Lua state lookup";
    lua_State* MainThread = nullptr;
    __try
    {
        MainThread = GetLuaStateForInstance(ScriptContext);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }

    if (!MainThread)
    {
        ReportSchedulerError("Native Lua state lookup returned no valid thread");
        return false;
    }

    Shared::RobloxState = MainThread;

    Shared::RobloxState = reinterpret_cast<lua_State*>(MainThread);
    if (!Shared::RobloxState)
        return false;

    Shared::ScriptContext = ScriptContext;
    if (LimitStage == 1)
    {
        LOGF("TaskScheduler", "ASTOLFO_INIT_LIMIT=1: stopping after native Lua state lookup (main=%p)",
             reinterpret_cast<void*>(MainThread));
        return false;
    }

    InitializationPhase = "sync Luau flags";
    SyncClientLuauFlags();
    if (LimitStage == 2)
    {
        LOGF("TaskScheduler", "ASTOLFO_INIT_LIMIT=2: stopping after SyncClientLuauFlags");
        return false;
    }

    InitializationPhase = "lua_newthread";
    Shared::ExploitThread = lua_newthread(Shared::RobloxState);
    if (!Shared::ExploitThread)
    {
        ReportSchedulerError("lua_newthread returned null");
        return false;
    }

    InitializationPhase = "sandbox thread";
    luaL_sandboxthread(Shared::ExploitThread);
    task_scheduler::SetThreadCapabilities(Shared::ExploitThread, 8, MaxCapabilities);
    if (LimitStage == 3)
    {
        LOGF("TaskScheduler", "ASTOLFO_INIT_LIMIT=3: stopping after sandbox thread (executor=%p)",
             reinterpret_cast<void*>(Shared::ExploitThread));
        return false;
    }

    InitializationPhase = "deferred environment initialization";
    const uint64_t Token = g_InitToken.fetch_add(1, std::memory_order_acq_rel) + 1;
    g_InitPendingSinceMs.store(GetTickCount64(), std::memory_order_release);
    g_InitPending.store(true, std::memory_order_release);
    if (ScheduleDeferredInit(Shared::ExploitThread, Token))
    {
        LOGF("TaskScheduler", "environment initialization queued for the engine thread");
        if (LimitStage == 4)
            LOGF("TaskScheduler", "ASTOLFO_INIT_LIMIT=4: stopping after deferred init was queued");
        return true;
    }
    g_InitPending.store(false, std::memory_order_release);

    // Fallback for a state without task.defer: initialize in place. This is
    // the old window-thread path and only runs if the scheduler rejected the
    // defer call.
    InitializationPhase = "environment initialization";
    Environment->initalizeEnvironment(Shared::ExploitThread);

    InitializationPhase = "scoped require hook";
    InstallScopedRequire(Shared::ExploitThread);

    Shared::IsInitializedOnGame = true;
    g_InitializedAtMs.store(GetTickCount64(), std::memory_order_release);
    g_InitExceptionCount = 0;
    LastSchedulerError.clear();
    LOGF("TaskScheduler", "Execution initialized: context=%p main=%p executor=%p",
         reinterpret_cast<void*>(ScriptContext), MainThread, Shared::ExploitThread);

    DispatchTeleportQueue();

    return true;
}

static bool InitializeGame()
{
    // stepHook and the window tick can both ask for initialization on the same
    // frame. Only the first caller may build the executor thread; a second one
    // would create a second environment against the same Lua state.
    if (g_InitRunning.exchange(true, std::memory_order_acq_rel))
        return false;

    bool Result = false;
    __try
    {
        Result = InitializeGameImpl();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        Shared::IsInitializedOnGame = false;
        Shared::RobloxState = nullptr;
        Shared::ExploitThread = nullptr;
        ++g_InitExceptionCount;
        char Message[256]{};
        if (g_InitExceptionCount >= kMaxInitExceptions)
        {
            Shared::JobStepLocked = true;
            snprintf(Message, sizeof(Message),
                     "Initialization exception 0x%08lX during %s (%d/%d) вЂ” locking step hook to stop retries",
                     GetExceptionCode(), InitializationPhase, g_InitExceptionCount, kMaxInitExceptions);
        }
        else
        {
            snprintf(Message, sizeof(Message), "Initialization exception 0x%08lX during %s (%d/%d)", GetExceptionCode(),
                     InitializationPhase, g_InitExceptionCount, kMaxInitExceptions);
        }
        ReportSchedulerError(Message);
        Result = false;
    }

    g_InitRunning.store(false, std::memory_order_release);
    return Result;
}

static bool ExecuteGameImpl(bool fromStepHook)
{
    // Never touch the Lua state before the environment exists: the window tick
    // can run between "initialization queued for the engine thread" and the
    // deferred callback. Draining the queue or drawing there used a partially
    // built state and killed the client right after a reporter's injection.
    if (!Shared::IsInitializedOnGame.load(std::memory_order_acquire))
        return true;

    // Every Lua/DataModel touch must happen on the engine's job thread. The
    // window procedure also pumps this scheduler, but that is the UI thread:
    // resuming a Lua thread there while a job holds the DataModel lock makes
    // the engine raise RBXCRASH "DM Lock Violation" (int 3 / 0x80000003),
    // which killed Infinite Yield right after its first HTTP yield.
    //
    // The job hook is the primary path. The window tick only takes over when
    // the job hook has been quiet for two seconds, so a blocked/reverted
    // vtable hook still leaves the executor usable. A window tick that races an
    // active job step (or the heartbeat pump) must never enter ExecuteGame:
    // two threads mutating the same lua_State corrupted the Luau VM stack
    // (luaV_gettable access violation) and was responsible for the repeated
    // failure loop in the Raknet phase.
    const uint64_t LastStep = g_LastStepTickMs.load(std::memory_order_acquire);
    const uint64_t Now = GetTickCount64();
    const bool StepAlive = LastStep != 0 && Now - LastStep < 2000;
    if (!fromStepHook)
    {
        if (StepAlive)
            return true;

        // Right after initialization the engine-side heartbeat pump has not
        // armed yet. Dispatching from the window tick in that gap entered the
        // DataModel and lua_State from the UI thread (0xC0000005 with a queue
        // of pending probes), so the first two seconds belong to the engine
        // thread.
        const uint64_t InitAt = g_InitializedAtMs.load(std::memory_order_acquire);
        if (!task_scheduler::ExecutionPumpArmed() && InitAt != 0 && Now - InitAt < 2000)
            return true;
    }

    // Serialize the job-hook path against the window fallback. The job hook is
    // the owner and waits for an in-flight fallback tick to finish; the window
    // tick skips instead of blocking if anything else is already executing.
    std::unique_lock<std::mutex> execLock(g_ExecuteGameMutex, std::defer_lock);
    if (fromStepHook)
        execLock.lock();
    else if (!execLock.try_lock())
        return true;

    g_StepPhase.store("DrainExecutionQueue", std::memory_order_release);
    if (task_scheduler::ExecutionPumpArmed())
    {
        // The heartbeat pump owns dispatch and resumes now. Touching them here
        // would race the engine thread that holds the DataModel lock.
        g_StepPhase.store("ExecutionPumpOwnsQueue", std::memory_order_release);
    }
    else
    {
        DrainExecutionQueue(Shared::ExploitThread);
    }

    // UI callbacks are queued by the render thread and run here, on the thread
    // that owns the Lua state.
    g_StepPhase.store("RunPendingCallbacks", std::memory_order_release);
    module::core::graphics::ui::c_ui::run_pending_callbacks(Shared::ExploitThread);

    g_StepPhase.store("DrawingImmediate::Render", std::memory_order_release);
    DrawingImmediate::Render(Shared::ExploitThread);
    g_StepPhase.store("Raknet", std::memory_order_release);
    if (Raknet::HookRequested())
    {
        if (!Raknet::hooked)
        {
            if (uintptr_t peerJob = task_scheduler::GetJobByTypeName(ClientOffsets::RakNet::JobNameSend, 0))
                Raknet::InitializeHook(peerJob);
            else
            {
                static bool missingLogged = false;
                if (!missingLogged)
                {
                    missingLogged = true;
                    LOGF("Raknet", "job '%s' not found yet", ClientOffsets::RakNet::JobNameSend);
                }
            }
        }
        if (Raknet::NeedsDiagScan())
            Raknet::DiagScan(Shared::ExploitThread,
                             task_scheduler::GetJobByTypeName(ClientOffsets::RakNet::JobNameRecv, 0));
        Raknet::ProcessCallbacks(Shared::ExploitThread);
    }
    g_StepPhase.store("Yielding::RunYield", std::memory_order_release);
    if (!task_scheduler::ExecutionPumpArmed())
        Yielding::RunYield();
    g_StepPhase.store("ExecuteGameImpl_done", std::memory_order_release);
    return true;
}

static LONG ExecuteGameExceptionFilter(EXCEPTION_POINTERS* ep)
{
    LOGF("TaskScheduler", "ExecuteGame exception code=0x%08lX addr=%p phase=%s",
         ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0,
         ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr,
         g_StepPhase.load(std::memory_order_acquire));
    return EXCEPTION_EXECUTE_HANDLER;
}
static bool ExecuteGame(bool fromStepHook)
{
    __try
    {
        return ExecuteGameImpl(fromStepHook);
    }
    __except (ExecuteGameExceptionFilter(GetExceptionInformation()))
    {
        ReportSchedulerError("Script dispatch raised a memory exception");
        return false;
    }
}

// ---------------------------------------------------------------------------
// Window-mode scheduler.
//
// Hyperion rejects every attempt to take over the WaitingHybridScriptsJob
// vtable, so the executor gets onto the game thread through the window
// procedure instead. Subclassing the game window is a plain user32 operation:
// the engine's own message pump then calls our proc on the thread that owns
// the Lua state, which is exactly the re-entry point the job hook provided.
// A helper thread only posts WM_APP ticks, it never touches Lua itself.
// ---------------------------------------------------------------------------
namespace
{
constexpr UINT kSchedulerTickMessage = WM_APP + 0x51;
std::atomic<bool> g_WindowModeRunning{false};
WNDPROC g_OriginalWindowProc = nullptr;
const char* g_WindowModePhase = "idle";
// The subclassed window proc lives in module code, so user32's indirect
// dispatch needs the module's CFG bitmap bits. Once the job hook has handed
// dispatch to the Heartbeat pump those bits are cleared, so the subclass has to
// be released first; otherwise the next posted tick fails the CFG check.
std::atomic<bool> g_WindowProcRestoreRequested{false};
std::mutex g_WindowProcMutex;
HWND g_SubclassedWindow = nullptr;

struct WindowSearch
{
    DWORD ProcessId;
    HWND Result;
};

BOOL CALLBACK FindWindowCallback(HWND Window, LPARAM Param)
{
    auto* Search = reinterpret_cast<WindowSearch*>(Param);
    DWORD ProcessId = 0;
    GetWindowThreadProcessId(Window, &ProcessId);
    if (ProcessId != Search->ProcessId || !IsWindowVisible(Window))
        return TRUE;

    RECT Client{};
    if (!GetClientRect(Window, &Client))
        return TRUE;
    if (Client.right - Client.left < 320 || Client.bottom - Client.top < 240)
        return TRUE;

    Search->Result = Window;
    return FALSE;
}

HWND FindGameWindow()
{
    WindowSearch Search{GetCurrentProcessId(), nullptr};
    EnumWindows(&FindWindowCallback, reinterpret_cast<LPARAM>(&Search));
    return Search.Result;
}

// Deferring initialization past the loading screen keeps the environment from
// installing metatable hooks and clearing fastpaths while the client is still
// building the DataModel for the join.
//
// The gate reads DataModel::GameLoaded, a plain bool in the engine object. It
// must not probe the Lua VM: `game:IsLoaded()` from the window thread races the
// client's script threads and corrupted the state during the join, which broke
// every game script that started at that moment.
uintptr_t g_PendingDataModel = 0;
ULONGLONG g_PendingSinceMs = 0;
ULONGLONG g_LastGateLogMs = 0;
bool g_GameLoaded = false;
ULONGLONG g_LastContextCheckMs = 0;
ULONGLONG g_ResetLoadedSinceMs = 0;
ULONGLONG g_ContextChangedSinceMs = 0;
uint8_t g_LastLoadedByte = 0xFF;
int64_t g_LastPlaceId = -1;
bool g_DiagChecked = false;
bool g_DiagRequested = false;
bool g_DiagDone = false;

constexpr ULONGLONG kGateLogMs = 1500;
constexpr ULONGLONG kContextCheckMs = 500;
constexpr ULONGLONG kResetGraceMs = 1500;

// Recorded next to every crash the module sees, so a crash that happens before
// the log file catches up still says whether the environment was installed.
void WriteSchedulerSnapshot(char* Buffer, size_t Size)
{
    const uint64_t Now = GetTickCount64();
    const uint64_t InitAt = g_InitializedAtMs.load(std::memory_order_acquire);
    const uint64_t LastStep = g_LastStepTickMs.load(std::memory_order_acquire);
    snprintf(Buffer, Size,
             "initialized=%d initPending=%d initToken=%llu inStep=%d stepPhase=%s windowPhase=%s "
             "stepTid=%lu initAgeMs=%lld stepAgeMs=%lld gameLoaded=%d dataModel=%p hybridJob=%p",
             Shared::IsInitializedOnGame.load(std::memory_order_acquire) ? 1 : 0,
             g_InitPending.load(std::memory_order_acquire) ? 1 : 0,
             static_cast<unsigned long long>(g_InitToken.load(std::memory_order_acquire)),
             g_InStepHook.load(std::memory_order_acquire) ? 1 : 0, g_StepPhase.load(std::memory_order_acquire),
             g_WindowModePhase,
             static_cast<unsigned long>(g_StepThreadId.load(std::memory_order_acquire)),
             InitAt == 0 ? -1LL : static_cast<long long>(Now - InitAt),
             LastStep == 0 ? -1LL : static_cast<long long>(Now - LastStep), g_GameLoaded ? 1 : 0,
             reinterpret_cast<void*>(Shared::LastDataModel),
             reinterpret_cast<void*>(Shared::LastWaitingHybridScriptsJob));
}

void EnsureCrashSnapshot()
{
    static std::atomic<bool> Once{false};
    if (!Once.exchange(true, std::memory_order_acq_rel))
        CrashHandler::SetStateSnapshot(&WriteSchedulerSnapshot);
}

void SchedulerTick()
{
    // Closing the host parks the module. The flag is already visible to the
    // bridge and the execution pump; this is the safe thread to drop hooks.
    if (g_PauseRequested.exchange(false, std::memory_order_acq_rel))
    {
        g_WindowModePhase = "suspend";
        Reset();
        Shared::LastDataModel = 0;
        Shared::LastWaitingHybridScriptsJob = 0;
        g_PendingDataModel = 0;
        g_GameLoaded = false;
        g_LastContextCheckMs = 0;
        g_ResetLoadedSinceMs = 0;
        g_ContextChangedSinceMs = 0;
        LOGF("TaskScheduler", "Executor parked by host request");
    }

    if (g_ExecutorSuspended.load(std::memory_order_acquire))
    {
        if (g_ResumeRequested.exchange(false, std::memory_order_acq_rel))
        {
            g_ExecutorSuspended.store(false, std::memory_order_release);
            // Restore the engine vtable before clearing the job pointer.
            // TeleportHandler's Reset needs LastWaitingHybridScriptsJob to
            // point at the hooked job; otherwise it sees our copied vtable as
            // the "original" and makes stepHook call itself until the stack
            // overflows.
            RestoreJobVtableSafely();
            Shared::LastDataModel = 0;
            Shared::LastWaitingHybridScriptsJob = 0;
            g_PendingDataModel = 0;
            g_GameLoaded = false;
            g_LastContextCheckMs = 0;
            g_ResetLoadedSinceMs = 0;
            g_ContextChangedSinceMs = 0;
            g_LastGateLogMs = 0;
            g_LastLoadedByte = 0xFF;
            g_LastPlaceId = -1;
            LOGF("TaskScheduler", "Executor re-armed by host request");
        }
        else
        {
            g_WindowModePhase = "suspended";
            return;
        }
    }

    if (!Shared::IsInitializedOnGame)
    {
        g_WindowModePhase = "datamodel";
        const uintptr_t DataModel = task_scheduler::GetDataModel();
        if (!DataModel)
        {
            g_PendingDataModel = 0;
            g_GameLoaded = false;
            return;
        }

        // The user can leave the place before the queued environment init has
        // run. Invalidate that callback, let it unwind, and tear down its
        // partial state before the new DataModel is initialized.
        if (g_InitPending.load(std::memory_order_acquire) && Shared::LastDataModel != 0 &&
            Shared::LastDataModel != DataModel)
        {
            g_InitToken.fetch_add(1, std::memory_order_acq_rel);
            for (int i = 0; i < 5000 && g_InitPending.load(std::memory_order_acquire); ++i)
                Sleep(1);
            g_InitPending.store(false, std::memory_order_release);
            Reset();
            Shared::LastDataModel = 0;
            g_PendingDataModel = 0;
            g_GameLoaded = false;
            return;
        }

        if (!g_DiagDone)
        {
            if (!g_DiagChecked)
            {
                g_DiagChecked = true;
                g_DiagRequested = DiagIsLoadedRequested();
                if (g_DiagRequested)
                    LOGF("Diag", "IsLoaded descriptor dump armed");
            }
            if (g_DiagRequested)
            {
                g_DiagDone = true;
                DiagDumpIsLoaded(DataModel);
            }
        }

        LoadGateSnapshot Gate{};
        ReadLoadGateSnapshot(DataModel, &Gate);
        const bool Loaded = Gate.LoadedByte != 0;
        const ULONGLONG Now = GetTickCount64();

        if (DataModel != g_PendingDataModel)
        {
            g_PendingDataModel = DataModel;
            g_PendingSinceMs = Now;
            g_GameLoaded = false;
            g_LastGateLogMs = 0;
            g_LastLoadedByte = 0xFF;
            g_LastPlaceId = -1;
            LOGF("TaskScheduler", "gate: datamodel=%p place=%lld loadedByte=%u neighbor=%u",
                 reinterpret_cast<void*>(DataModel), static_cast<long long>(Gate.PlaceId), Gate.LoadedByte,
                 Gate.NeighborByte);
        }

        const bool GateChanged = Gate.LoadedByte != g_LastLoadedByte || Gate.PlaceId != g_LastPlaceId;
        if (GateChanged || Now - g_LastGateLogMs >= kGateLogMs)
        {
            g_LastGateLogMs = Now;
            g_LastLoadedByte = Gate.LoadedByte;
            g_LastPlaceId = Gate.PlaceId;
            LOGF("TaskScheduler", "gate: dm=%p place=%lld loadedByte=%u neighbor=%u",
                 reinterpret_cast<void*>(DataModel), static_cast<long long>(Gate.PlaceId), Gate.LoadedByte,
                 Gate.NeighborByte);
        }

        if (!Loaded)
        {
            g_GameLoaded = false;
            return;
        }

        if (!g_GameLoaded)
        {
            g_GameLoaded = true;
            g_PendingSinceMs = Now;
            LOGF("TaskScheduler", "gate: game loaded place=%lld loadedByte=%u",
                 static_cast<long long>(Gate.PlaceId), Gate.LoadedByte);
        }

        if (Shared::InitDelayMs > 0 &&
            Now - g_PendingSinceMs < static_cast<ULONGLONG>(Shared::InitDelayMs))
            return;

        Shared::LastDataModel = DataModel;
        Shared::LastWaitingHybridScriptsJob =
            task_scheduler::GetJobByTypeName("WaitingHybridScriptsJob", DataModel);

        g_WindowModePhase = "initialize";
        {
            const uint64_t LastStep = g_LastStepTickMs.load(std::memory_order_acquire);
            if (LastStep != 0 && GetTickCount64() - LastStep < 2000 &&
                !g_InStepHook.load(std::memory_order_acquire))
            {
                // The engine job hook is alive and owns initialization (and all
                // Lua work). This tick only publishes the DataModel pointers.
                return;
            }
        }
        InitializeGame();
        return;
    }

    const uintptr_t Current = task_scheduler::GetDataModel();
    if (Current != Shared::LastDataModel || !IsGameLoaded(Current))
    {
        // A join replaces the DataModel while the previous place's scripts are
        // still winding down. Tearing the environment down on the same frame
        // ran library teardown against those scripts and corrupted the next
        // state (0xC0000005 in initalizeEnvironment, then 0x80000003 from
        // lua_newthread). Stop dispatch immediately, wait for the new
        // DataModel to report loaded, then give its startup scripts a short
        // grace period before resetting.
        g_WindowModePhase = "reset-pending";
        g_ExecutionPumpArmed.store(false, std::memory_order_release);

        const ULONGLONG Now = GetTickCount64();
        if (Current == 0 || !IsGameLoaded(Current))
        {
            g_ResetLoadedSinceMs = 0;
            return;
        }
        if (g_ResetLoadedSinceMs == 0)
            g_ResetLoadedSinceMs = Now;
        if (Now - g_ResetLoadedSinceMs < kResetGraceMs)
            return;

        g_WindowModePhase = "reset";
        Reset();
        Shared::LastDataModel = 0;
        Shared::LastWaitingHybridScriptsJob = 0;
        g_PendingDataModel = 0;
        g_LastContextCheckMs = 0;
        g_ResetLoadedSinceMs = 0;
        g_GameLoaded = false;
        return;
    }
    g_ResetLoadedSinceMs = 0;

    // Roblox rebuilds the ScriptContext when it leaves a place; the hooks and
    // the executor thread would then point into a state that no longer belongs
    // to the DataModel we are running on.
    const ULONGLONG ContextMs = GetTickCount64();
    if (ContextMs - g_LastContextCheckMs >= kContextCheckMs)
    {
        g_LastContextCheckMs = ContextMs;
        const uintptr_t Context = task_scheduler::GetScriptContext(Current);
        if (Context && Shared::ScriptContext && Context != Shared::ScriptContext)
        {
            if (g_ContextChangedSinceMs == 0)
            {
                g_ContextChangedSinceMs = ContextMs;
                g_ExecutionPumpArmed.store(false, std::memory_order_release);
                LOGF("TaskScheduler", "ScriptContext changed (%p -> %p); waiting for scripts to settle",
                     reinterpret_cast<void*>(Shared::ScriptContext), reinterpret_cast<void*>(Context));
                return;
            }
            if (ContextMs - g_ContextChangedSinceMs < kResetGraceMs)
                return;

            LOGF("TaskScheduler", "ScriptContext changed (%p -> %p); resetting",
                 reinterpret_cast<void*>(Shared::ScriptContext), reinterpret_cast<void*>(Context));
            g_ContextChangedSinceMs = 0;
            Reset();
            Shared::LastDataModel = 0;
            Shared::LastWaitingHybridScriptsJob = 0;
            g_PendingDataModel = 0;
            g_LastContextCheckMs = 0;
            return;
        }
        g_ContextChangedSinceMs = 0;
    }

    g_WindowModePhase = "execute";
    ExecuteGame(false);
}

LRESULT CALLBACK SchedulerWindowProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
{
    if (Message == kSchedulerTickMessage)
    {
        SchedulerTick();
        return 0;
    }

    if (!g_OriginalWindowProc)
        return DefWindowProcW(Window, Message, WPARAM(WParam), LParam);

    return CallWindowProcW(g_OriginalWindowProc, Window, Message, WParam, LParam);
}

// user32 dispatches the subclassed window procedure from CFG-guarded code, so
// the WNDPROC value handed to SetWindowLongPtrW must be a CFG-valid address.
LONG_PTR SchedulerWindowProcCfgTarget()
{
    static std::atomic<LONG_PTR> Cached{0};
    LONG_PTR Address = Cached.load(std::memory_order_acquire);
    if (!Address)
    {
        Address = static_cast<LONG_PTR>(astolfo::cfg::Wrap(reinterpret_cast<uintptr_t>(&SchedulerWindowProc)));
        Cached.store(Address, std::memory_order_release);
    }
    return Address;
}

void RestoreSchedulerWindowProc()
{
    g_WindowProcRestoreRequested.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(g_WindowProcMutex);
    if (g_SubclassedWindow && IsWindow(g_SubclassedWindow) && g_OriginalWindowProc &&
        GetWindowLongPtrW(g_SubclassedWindow, GWLP_WNDPROC) ==
            SchedulerWindowProcCfgTarget())
    {
        const LONG_PTR Restored = SetWindowLongPtrW(
            g_SubclassedWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_OriginalWindowProc));
        LOGF("TaskScheduler", "Window-mode: released window proc hwnd=%p original=%p restored=%p",
             reinterpret_cast<void*>(g_SubclassedWindow), reinterpret_cast<void*>(g_OriginalWindowProc),
             reinterpret_cast<void*>(Restored));
    }
}
} // namespace

void task_scheduler::RunWindowMode()
{
    if (g_WindowModeRunning.exchange(true))
        return;

    LOGF("TaskScheduler", "Window-mode scheduler starting");
    EnsureCrashSnapshot();
    while (true)
    {
        HWND Window = FindGameWindow();
        if (!Window)
        {
            Sleep(400);
            continue;
        }

        {
            std::lock_guard<std::mutex> lock(g_WindowProcMutex);
            if (g_WindowProcRestoreRequested.load(std::memory_order_acquire))
            {
                Sleep(200);
                continue;
            }
            g_OriginalWindowProc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(Window, GWLP_WNDPROC, SchedulerWindowProcCfgTarget()));
            if (!g_OriginalWindowProc)
            {
                LOGF("TaskScheduler", "Window-mode: subclass failed (%lu)", GetLastError());
                Sleep(1000);
                continue;
            }
            g_SubclassedWindow = Window;
        }

        LOGF("TaskScheduler", "Window-mode: subclassed hwnd=%p original=%p",
             reinterpret_cast<void*>(Window), reinterpret_cast<void*>(g_OriginalWindowProc));

        unsigned long long ticks = 0;
        while (IsWindow(Window))
        {
            if (g_WindowProcRestoreRequested.load(std::memory_order_acquire))
            {
                Sleep(200);
                continue;
            }

            // Roblox swaps the window procedure back when the client changes
            // stage (lua-app -> game surface, and back). A subclass installed
            // on the menu window therefore stops receiving our tick after the
            // join, which used to leave the executor silent until the next
            // restart. Put ourselves back every second.
            if ((ticks++ & 63ull) == 0)
            {
                std::lock_guard<std::mutex> lock(g_WindowProcMutex);
                if (g_WindowProcRestoreRequested.load(std::memory_order_acquire))
                    continue;
                // The menu window survives the join as a hidden window while a
                // new visible WINDOWSCLIENT becomes the game surface. Posting
                // ticks to the hidden one keeps this loop alive forever and the
                // new window is never subclassed, so the executor never sees a
                // DataModel. Leave the loop and let the outer scan pick the
                // visible window up.
                if (!IsWindowVisible(Window))
                {
                    LOGF("TaskScheduler", "Window-mode: window %p became hidden, rescanning",
                         reinterpret_cast<void*>(Window));
                    // Hand the hidden window back to its own procedure before
                    // the outer loop drops g_OriginalWindowProc; otherwise it
                    // keeps our proc while the saved original is gone.
                    if (g_OriginalWindowProc)
                        SetWindowLongPtrW(Window, GWLP_WNDPROC,
                                          reinterpret_cast<LONG_PTR>(g_OriginalWindowProc));
                    break;
                }

                const LONG_PTR Current = GetWindowLongPtrW(Window, GWLP_WNDPROC);
                if (Current != 0 && Current != SchedulerWindowProcCfgTarget())
                {
                    const LONG_PTR Restored = SetWindowLongPtrW(
                        Window, GWLP_WNDPROC, SchedulerWindowProcCfgTarget());
                    if (Restored)
                        g_OriginalWindowProc = reinterpret_cast<WNDPROC>(Restored);
                    LOGF("TaskScheduler", "Window-mode: reinstalled wndproc=%p original=%p (was %p)",
                         reinterpret_cast<void*>(Window), reinterpret_cast<void*>(g_OriginalWindowProc),
                         reinterpret_cast<void*>(Current));
                }
            }

            PostMessageW(Window, kSchedulerTickMessage, 0, 0);
            Sleep(16);
        }

        LOGF("TaskScheduler", "Window-mode: game window closed, waiting for a new one");
        {
            std::lock_guard<std::mutex> lock(g_WindowProcMutex);
            if (g_SubclassedWindow == Window)
                g_SubclassedWindow = nullptr;
            g_OriginalWindowProc = nullptr;
        }
        Sleep(400);
    }
}

const char* task_scheduler::WindowModePhase()
{
    return g_WindowModePhase;
}

static uintptr_t stepHook(uintptr_t Job, uintptr_t Stats)
{
    static std::atomic<int> StepEnterLogs{0};
    if (StepEnterLogs.fetch_add(1, std::memory_order_relaxed) < 8)
        LOGF("TaskScheduler", "stepHook enter job=%p stats=%p", reinterpret_cast<void*>(Job),
             reinterpret_cast<void*>(Stats));
    if (!Shared::OriginalStepFunction)
        return 0;

    g_StepThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    g_LastStepTickMs.store(GetTickCount64(), std::memory_order_release);
    g_InStepHook.store(true, std::memory_order_release);

    static const int LimitStage = ReadSchedulerLimitKnob("ASTOLFO_INIT_LIMIT");
    static std::atomic<bool> g_LimitedInitConsumed{false};
    const bool SkipInit = SchedulerEnvFlag("ASTOLFO_SKIP_INIT") ||
                          (LimitStage > 0 && g_LimitedInitConsumed.exchange(true, std::memory_order_acq_rel));
    static std::atomic<int> SkipInitLogs{0};
    if (SkipInit && SkipInitLogs.fetch_add(1, std::memory_order_relaxed) < 4)
        LOGF("TaskScheduler", "ASTOLFO_SKIP_INIT/INIT_LIMIT: stepHook bypasses InitializeGame/ExecuteGame (n=%d)",
             SkipInitLogs.load(std::memory_order_relaxed));

    if (!Shared::JobStepLocked && !SkipInit)
    {
        g_StepPhase.store("wait_StepHookMutex", std::memory_order_release);
        std::lock_guard<std::mutex> stepLock(g_StepHookMutex);
        if (!Shared::JobStepLocked)
        {
            if (!Shared::IsInitializedOnGame)
            {
                g_StepPhase.store("InitializeGame", std::memory_order_release);
                InitializeGame();
            }
            else
            {
                ExecuteGame(true);
            }
        }
    }

    g_StepPhase.store("OriginalStepFunction", std::memory_order_release);
    g_InStepHook.store(false, std::memory_order_release);
    const int EnterCount = StepEnterLogs.load(std::memory_order_relaxed);
    if (EnterCount <= 8)
        LOGF("TaskScheduler", "stepHook calling original=%p", reinterpret_cast<void*>(Shared::OriginalStepFunction));
    const uintptr_t res = Shared::OriginalStepFunction(Job, Stats);
    if (EnterCount <= 8)
        LOGF("TaskScheduler", "stepHook original returned %p", reinterpret_cast<void*>(res));
    g_LastStepTickMs.store(GetTickCount64(), std::memory_order_release);
    g_StepPhase.store("between_steps", std::memory_order_release);
    return res;
}

struct AstolfoCfgTargetInfo
{
    ULONG_PTR Offset;
    ULONG_PTR Flags;
};
using SetProcessValidCallTargetsFn = BOOL(WINAPI*)(HANDLE, PVOID, SIZE_T, ULONG, AstolfoCfgTargetInfo*);

// 52ce's GuardCFDispatchFunctionPointer (exe + 0x693CBD0) no longer points at
// ntdll: Hyperion replaced it with its own CFG checker at
// RobloxPlayerBeta.dll + 0x191DA0 which reads the process CFG bitmap through
// the pointer stored at RobloxPlayerBeta.dll + 0x3AD50. A guarded virtual call
// (the TaskScheduler -> WaitingHybridScriptsJob::Step call is one) to a page
// without a set bitmap bit jumps to Hyperion's failure handler instead of the
// target, which kills the client with STATUS_INVALID_ADDRESS (0xC0000141)
// before our hook ever runs. Marking the manually mapped module's executable
// pages valid lets the dispatch reach stepHook.
static std::mutex g_CfgBitmapMutex;
static std::vector<uintptr_t> g_CfgModulePages;
static uintptr_t g_CfgBitmapBase = 0;
static bool g_CfgBitsActive = false;
static uintptr_t g_CfgDispatchStub = 0;

// 52ce: the exe's GuardCFDispatchFunctionPointer slot (exe + 0x693CBD0) is
// rewritten by Hyperion at startup to point at its own CFG checker
// (RobloxPlayerBeta.dll + 0x191DA0), which tests the target's bit in a private
// bitmap at RobloxPlayerBeta.dll + 0x3AD50. Setting bits for the manually
// mapped module works for a few seconds, but Hyperion's periodic tamper check
// kills the client once the bitmap stays modified (and any CFG miss on a
// module target also terminates the process). Replacing the exe's dispatch
// slot with a pass-through (`jmp rax`) keeps every exe-side guarded indirect
// call working without touching Hyperion's bitmap at all.
static bool TryInstallCfgDispatchHook()
{
    HMODULE Exe = GetModuleHandleW(nullptr);
    if (!Exe)
        return false;

    const uintptr_t ExeBase = reinterpret_cast<uintptr_t>(Exe);
    const uintptr_t DispatchSlotAddr = ExeBase + 0x693CBD0;
    const uintptr_t CheckSlotAddr = ExeBase + 0x693CBC0;
    auto* DispatchSlot = reinterpret_cast<volatile uintptr_t*>(DispatchSlotAddr);
    auto* CheckSlot = reinterpret_cast<volatile uintptr_t*>(CheckSlotAddr);

    if (g_CfgDispatchStub == 0)
    {
        // Hyperion blocks creating executable private memory (VirtualAlloc
        // with execute rights fails with error 1655), so reuse a `jmp rax`
        // (FF E0) tail-call sequence that already exists in module .text.
        MEMORY_BASIC_INFORMATION Self{};
        if (VirtualQuery(reinterpret_cast<void*>(&TryInstallCfgDispatchHook), &Self, sizeof(Self)) == 0 || !Self.AllocationBase)
        {
            LOGF("TaskScheduler", "CFG dispatch hook: cannot locate module allocation");
            return false;
        }
        const uintptr_t Base = reinterpret_cast<uintptr_t>(Self.AllocationBase);
        uintptr_t Cursor = Base;
        for (int Guard = 0; Guard < 256 && g_CfgDispatchStub == 0; ++Guard)
        {
            MEMORY_BASIC_INFORMATION Mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(Cursor), &Mbi, sizeof(Mbi)) == 0)
                break;
            if (reinterpret_cast<uintptr_t>(Mbi.AllocationBase) != Base)
                break;
            const uintptr_t RegionBase = reinterpret_cast<uintptr_t>(Mbi.BaseAddress);
            const uintptr_t Next = RegionBase + Mbi.RegionSize;
            const DWORD P = Mbi.Protect;
            const bool Exec = Mbi.State == MEM_COMMIT && !(P & PAGE_GUARD) &&
                              (P & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
            if (Exec)
            {
                const auto* Bytes = reinterpret_cast<const unsigned char*>(RegionBase);
                for (uintptr_t Off = 0; Off + 2 <= Mbi.RegionSize; ++Off)
                {
                    if (Bytes[Off] == 0xFF && Bytes[Off + 1] == 0xE0)
                    {
                        g_CfgDispatchStub = RegionBase + Off;
                        break;
                    }
                }
            }
            if (Next <= Cursor)
                break;
            Cursor = Next;
        }
        if (g_CfgDispatchStub == 0)
        {
            LOGF("TaskScheduler", "CFG dispatch hook: no jmp rax sequence found in module");
            return false;
        }
        LOGF("TaskScheduler", "CFG dispatch hook: using module jmp rax stub at %p", reinterpret_cast<void*>(g_CfgDispatchStub));
    }

    const uintptr_t CurrentDispatch = *DispatchSlot;
    if (CurrentDispatch == g_CfgDispatchStub)
    {
        LOGF("TaskScheduler", "CFG dispatch hook already active: slot=%p -> %p", reinterpret_cast<void*>(DispatchSlotAddr),
             reinterpret_cast<void*>(g_CfgDispatchStub));
        return true;
    }

    const uintptr_t OriginalCheck = *CheckSlot;
    MEMORY_BASIC_INFORMATION SlotInfo{};
    VirtualQuery(reinterpret_cast<void*>(DispatchSlotAddr), &SlotInfo, sizeof(SlotInfo));
    LOGF("TaskScheduler", "CFG slots: check slot=%p -> %p, dispatch slot=%p -> %p protect=0x%lX", reinterpret_cast<void*>(CheckSlotAddr),
         reinterpret_cast<void*>(OriginalCheck), reinterpret_cast<void*>(DispatchSlotAddr), reinterpret_cast<void*>(CurrentDispatch),
         static_cast<unsigned long>(SlotInfo.Protect));

    // Hyperion blocks user-mode VirtualProtect/NtProtectVirtualMemory on the
    // dispatch slot page, so issue the NtProtectVirtualMemory syscall from a
    // module-local stub that bypasses the ntdll hook.
    using NtProtectVirtualMemoryFn = LONG(NTAPI*)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);
    void* StubAddress = &g_ntProtectVirtualMemoryStub[0];
    auto NtProtect = reinterpret_cast<NtProtectVirtualMemoryFn>(StubAddress);
    PVOID ProtectBase = reinterpret_cast<PVOID>(DispatchSlotAddr);
    SIZE_T ProtectSize = sizeof(uintptr_t);
    ULONG OriginalProtect = 0;
    LONG Status = NtProtect(GetCurrentProcess(), &ProtectBase, &ProtectSize, PAGE_READWRITE, &OriginalProtect);
    LOGF("TaskScheduler", "CFG dispatch hook: NtProtectVirtualMemory status=0x%08X old=0x%lX base=%p size=0x%llX", static_cast<unsigned>(Status),
         static_cast<unsigned long>(OriginalProtect), ProtectBase, static_cast<unsigned long long>(ProtectSize));
    if (Status != 0)
        return false;

    *DispatchSlot = g_CfgDispatchStub;
    ULONG RestoreProtect = 0;
    LONG RestoreStatus = NtProtect(GetCurrentProcess(), &ProtectBase, &ProtectSize, OriginalProtect, &RestoreProtect);
    LOGF("TaskScheduler", "CFG dispatch hook: restored protection status=0x%08X", static_cast<unsigned>(RestoreStatus));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(DispatchSlotAddr), sizeof(uintptr_t));

    const uintptr_t ReadBack = *DispatchSlot;
    LOGF("TaskScheduler", "CFG dispatch hook installed: slot=%p original=%p stub=%p readback=%p", reinterpret_cast<void*>(DispatchSlotAddr),
         reinterpret_cast<void*>(CurrentDispatch), reinterpret_cast<void*>(g_CfgDispatchStub), reinterpret_cast<void*>(ReadBack));
    return ReadBack == g_CfgDispatchStub;
}

static void DisableModuleCodeCfgBits()
{
    std::lock_guard<std::mutex> Lock(g_CfgBitmapMutex);
    if (!g_CfgBitsActive || g_CfgBitmapBase == 0 || g_CfgModulePages.empty())
    {
        LOGF("TaskScheduler", "CFG bitmap bits clear skipped (active=%d)", g_CfgBitsActive ? 1 : 0);
        return;
    }
    size_t Cleared = 0;
    for (uintptr_t Page : g_CfgModulePages)
    {
        auto* Byte = reinterpret_cast<volatile unsigned char*>(g_CfgBitmapBase + (Page >> 15));
        const unsigned char Mask = static_cast<unsigned char>(1u << ((Page >> 12) & 7));
        const unsigned char Cur = *Byte;
        if (Cur & Mask)
        {
            *Byte = static_cast<unsigned char>(Cur & ~Mask);
            ++Cleared;
        }
    }
    g_CfgBitsActive = false;
    LOGF("TaskScheduler", "CFG bitmap bits cleared: %zu over %zu pages", Cleared, g_CfgModulePages.size());
}

static void EnableModuleCodeCfgBits()
{
    std::lock_guard<std::mutex> Lock(g_CfgBitmapMutex);
    if (g_CfgBitsActive)
    {
        LOGF("TaskScheduler", "CFG bitmap bits already active (%zu pages)", g_CfgModulePages.size());
        return;
    }

    if (!SchedulerEnvFlag("ASTOLFO_USE_CFG_BITMAP"))
    {
        if (TryInstallCfgDispatchHook())
        {
            LOGF("TaskScheduler", "CFG handled by exe dispatch hook; Hyperion bitmap untouched");
            return;
        }
        LOGF("TaskScheduler", "CFG dispatch hook failed; falling back to CFG bitmap");
    }

    if (g_CfgModulePages.empty())
    {
        MEMORY_BASIC_INFORMATION Self{};
        if (VirtualQuery(reinterpret_cast<void*>(&stepHook), &Self, sizeof(Self)) == 0 || !Self.AllocationBase)
        {
            LOGF("TaskScheduler", "CFG: cannot locate module allocation");
            return;
        }

        // The module is manually mapped, so it is not in the PEB loader list:
        // GetModuleHandleExA(FROM_ADDRESS) would fail. Walk the contiguous
        // allocation instead.
        const uintptr_t Base = reinterpret_cast<uintptr_t>(Self.AllocationBase);
        uintptr_t Cursor = Base;
        for (int Guard = 0; Guard < 256; ++Guard)
        {
            MEMORY_BASIC_INFORMATION Mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(Cursor), &Mbi, sizeof(Mbi)) == 0)
                break;
            if (reinterpret_cast<uintptr_t>(Mbi.AllocationBase) != Base)
                break;
            const uintptr_t RegionBase = reinterpret_cast<uintptr_t>(Mbi.BaseAddress);
            const uintptr_t Next = RegionBase + Mbi.RegionSize;
            const DWORD P = Mbi.Protect;
            const bool Exec = Mbi.State == MEM_COMMIT && !(P & PAGE_GUARD) &&
                              (P & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
            if (Exec)
            {
                for (uintptr_t A = RegionBase; A < Next; A += 0x1000)
                    g_CfgModulePages.push_back(A);
            }
            if (Next <= Cursor)
                break;
            Cursor = Next;
        }
        if (g_CfgModulePages.empty())
        {
            LOGF("TaskScheduler", "CFG: no executable pages in module");
            return;
        }

        // First try the documented path once: SetProcessValidCallTargets with
        // small batches (the whole-region call was rejected with
        // ERROR_INVALID_PARAMETER).
        HMODULE KernelBase = GetModuleHandleW(L"kernelbase.dll");
        auto SetValid = KernelBase ? reinterpret_cast<SetProcessValidCallTargetsFn>(
                                         GetProcAddress(KernelBase, "SetProcessValidCallTargets"))
                                   : nullptr;
        size_t PagesValidated = 0;
        if (SetValid)
        {
            for (size_t p = 0; p < g_CfgModulePages.size(); ++p)
            {
                std::vector<AstolfoCfgTargetInfo> Targets;
                Targets.reserve(256);
                for (uintptr_t Off = 0; Off < 0x1000; Off += 16)
                    Targets.push_back({Off, 0x1 /* CFG_CALL_TARGET_VALID */});
                if (SetValid(GetCurrentProcess(), reinterpret_cast<PVOID>(g_CfgModulePages[p]), 0x1000,
                             static_cast<ULONG>(Targets.size()), Targets.data()))
                {
                    ++PagesValidated;
                }
                else
                {
                    LOGF("TaskScheduler", "SetProcessValidCallTargets failed at %p err=%lu",
                         reinterpret_cast<void*>(g_CfgModulePages[p]), GetLastError());
                    break;
                }
            }
        }
        LOGF("TaskScheduler", "SetProcessValidCallTargets validated %zu/%zu pages (base=%p)", PagesValidated,
             g_CfgModulePages.size(), reinterpret_cast<void*>(Base));
        if (PagesValidated == g_CfgModulePages.size())
            return;
    }

    if (SchedulerEnvFlag("ASTOLFO_NO_CFG_BITMAP"))
    {
        LOGF("TaskScheduler", "ASTOLFO_NO_CFG_BITMAP: skipping direct bitmap fallback");
        return;
    }

    // Fallback: set the bitmap bits directly. The bitmap is 1 bit per 4KB page:
    // byte at bitmap + (addr >> 15), bit (addr >> 12) & 7.
    HMODULE Hyperion = GetModuleHandleW(L"RobloxPlayerBeta.dll");
    if (!Hyperion)
    {
        LOGF("TaskScheduler", "CFG: RobloxPlayerBeta.dll not found in module list");
        return;
    }
    const uintptr_t Bitmap = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(Hyperion) + 0x3AD50);
    LOGF("TaskScheduler", "CFG bitmap=%p", reinterpret_cast<void*>(Bitmap));
    if (!Bitmap)
        return;

    const bool DryRun = SchedulerEnvFlag("ASTOLFO_CFG_BITMAP_DRYRUN");
    size_t Bits = 0;
    size_t Committed = 0;
    for (uintptr_t Page : g_CfgModulePages)
    {
        const uintptr_t ByteAddr = Bitmap + (Page >> 15);
        auto* Byte = reinterpret_cast<volatile unsigned char*>(ByteAddr);
        const auto PageBase = reinterpret_cast<void*>(ByteAddr & ~static_cast<uintptr_t>(0xFFF));
        MEMORY_BASIC_INFORMATION Mbi{};
        if (VirtualQuery(PageBase, &Mbi, sizeof(Mbi)) == 0)
            continue;
        if (Mbi.State != MEM_COMMIT)
        {
            if (!VirtualAlloc(PageBase, 0x1000, MEM_COMMIT, PAGE_READWRITE))
            {
                LOGF("TaskScheduler", "CFG bitmap commit failed at %p err=%lu", PageBase, GetLastError());
                continue;
            }
            ++Committed;
        }
        if (DryRun)
            continue;
        const unsigned char Mask = static_cast<unsigned char>(1u << ((Page >> 12) & 7));
        const unsigned char Cur = *Byte;
        if ((Cur & Mask) == 0)
        {
            *Byte = static_cast<unsigned char>(Cur | Mask);
            ++Bits;
        }
    }
    LOGF("TaskScheduler", "CFG bitmap bits set: %zu over %zu pages (committed=%zu dry=%d)", Bits,
         g_CfgModulePages.size(), Committed, DryRun ? 1 : 0);
    if (DryRun)
        return;
    g_CfgBitmapBase = Bitmap;
    g_CfgBitsActive = true;

    const int ClearMs = ReadSchedulerLimitKnob("ASTOLFO_CFG_CLEAR_MS");
    if (ClearMs > 0)
    {
        std::thread(
            [ClearMs]()
            {
                Sleep(static_cast<DWORD>(ClearMs));
                LOGF("TaskScheduler", "CFG bitmap bits legacy clear timer fired after %d ms", ClearMs);
                DisableModuleCodeCfgBits();
            })
            .detach();
    }
}

static void MarkModuleCodeCfgValid()
{
    EnableModuleCodeCfgBits();
}

// ---------------------------------------------------------------------------
// CFG-valid trampoline path.
//
// Setting CFG bits for the manually mapped module's private pages is detected
// by Hyperion within ~8-10 seconds (even a single private page bit), and the
// exe's dispatch slot cannot be patched from user mode. Instead, borrow a
// code cave inside an already loaded image whose CFG bitmap bit is set (system
// DLLs get their valid call targets marked by the loader) and place a 12-byte
// `mov rax, target; jmp rax` trampoline there. The engine's guarded indirect
// call then targets that DLL address (bit already set, bitmap untouched) and
// reaches module code directly.
// ---------------------------------------------------------------------------
static std::atomic<uintptr_t> g_CfgStepTrampoline{0};

static bool CfgBitmapPageBitSet(uintptr_t Bitmap, uintptr_t Va)
{
    if (!Bitmap)
        return false;
    const uintptr_t ByteAddr = Bitmap + (Va >> 15);
    MEMORY_BASIC_INFORMATION Mbi{};
    if (VirtualQuery(reinterpret_cast<void*>(ByteAddr), &Mbi, sizeof(Mbi)) == 0 || Mbi.State != MEM_COMMIT ||
        (Mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const unsigned char Byte = *reinterpret_cast<volatile const unsigned char*>(ByteAddr);
    return (Byte & (1u << ((Va >> 12) & 7))) != 0;
}

struct CfgCaveRun
{
    uintptr_t Address;
    size_t Length;
};

struct CfgTrampolinePool
{
    std::mutex Mutex;
    bool Initialized = false;
    uintptr_t Bitmap = 0;
    std::vector<CfgCaveRun> Runs;
    size_t RunIndex = 0;
    size_t RunOffset = 0;
    size_t StubCount = 0;
    bool ExhaustedLogged = false;
    std::unordered_map<uintptr_t, uintptr_t> Targets;
};

CfgTrampolinePool g_CfgPool;

// Collects runs of 0xCC padding inside executable ".text" sections of system
// DLLs, split on page boundaries and kept only where the CFG bitmap page bit
// is already set. Small/rarely inspected modules are scanned first so the
// stubs stay out of hot or integrity-checked code.
void CollectCfgCaveRuns(uintptr_t Bitmap, std::vector<CfgCaveRun>& Out)
{
    static const wchar_t* const Candidates[] = {
        L"atlthunk.dll",  L"hid.dll",      L"devenum.dll", L"xinput1_4.dll", L"cfgmgr32.dll", L"dinput8.dll",
        L"bcrypt.dll",    L"d3d9.dll",     L"dxgi.dll",    L"d3d11.dll",     L"user32.dll",   L"kernelbase.dll",
        L"kernel32.dll",  L"ntdll.dll",
    };
    for (const wchar_t* Name : Candidates)
    {
        const HMODULE Mod = GetModuleHandleW(Name);
        if (!Mod)
            continue;
        const uintptr_t Base = reinterpret_cast<uintptr_t>(Mod);
        __try
        {
            const auto* Dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(Base);
            if (Dos->e_magic != IMAGE_DOS_SIGNATURE)
                continue;
            const auto* Nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(Base + Dos->e_lfanew);
            if (Nt->Signature != IMAGE_NT_SIGNATURE)
                continue;
            const IMAGE_SECTION_HEADER* Sections = IMAGE_FIRST_SECTION(Nt);
            for (WORD s = 0; s < Nt->FileHeader.NumberOfSections; ++s)
            {
                const IMAGE_SECTION_HEADER& Sec = Sections[s];
                if (strncmp(reinterpret_cast<const char*>(Sec.Name), ".text", 5) != 0)
                    continue;
                if ((Sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 || Sec.Misc.VirtualSize < 12)
                    continue;
                const uintptr_t Start = Base + Sec.VirtualAddress;
                const uintptr_t End = Start + Sec.Misc.VirtualSize;
                uintptr_t Cursor = Start;
                while (Cursor < End)
                {
                    if (*reinterpret_cast<const unsigned char*>(Cursor) != 0xCC)
                    {
                        ++Cursor;
                        continue;
                    }
                    uintptr_t Stop = Cursor + 1;
                    while (Stop < End && *reinterpret_cast<const unsigned char*>(Stop) == 0xCC)
                        ++Stop;
                    uintptr_t SegStart = Cursor;
                    while (SegStart < Stop)
                    {
                        const uintptr_t PageEnd = (SegStart & ~static_cast<uintptr_t>(0xFFF)) + 0x1000;
                        const uintptr_t SegEnd = Stop < PageEnd ? Stop : PageEnd;
                        if (SegEnd - SegStart >= 12 && CfgBitmapPageBitSet(Bitmap, SegStart))
                            Out.push_back({SegStart, static_cast<size_t>(SegEnd - SegStart)});
                        SegStart = SegEnd;
                    }
                    Cursor = Stop;
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            continue;
        }
    }
}

uintptr_t WriteCfgTrampoline(uintptr_t Cave, uintptr_t Target)
{
    using NtProtectVirtualMemoryFn = LONG(NTAPI*)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);
    auto NtProtect = reinterpret_cast<NtProtectVirtualMemoryFn>(&g_ntProtectVirtualMemoryStub[0]);
    PVOID ProtectBase = reinterpret_cast<PVOID>(Cave & ~static_cast<uintptr_t>(0xFFF));
    SIZE_T ProtectSize = 0x1000;
    ULONG OldProtect = 0;
    const LONG Status = NtProtect(GetCurrentProcess(), &ProtectBase, &ProtectSize, PAGE_EXECUTE_READWRITE, &OldProtect);
    if (Status != 0)
    {
        LOGF("TaskScheduler", "CFG trampoline: NtProtectVirtualMemory(%p) status=0x%08X", reinterpret_cast<void*>(Cave),
             static_cast<unsigned>(Status));
        return 0;
    }
    unsigned char Code[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0}; // mov rax, imm64; jmp rax
    memcpy(Code + 2, &Target, sizeof(Target));
    memcpy(reinterpret_cast<void*>(Cave), Code, sizeof(Code));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(Cave), sizeof(Code));
    ULONG Ignored = 0;
    PVOID RestoreBase = ProtectBase;
    SIZE_T RestoreSize = ProtectSize;
    const LONG RestoreStatus = NtProtect(GetCurrentProcess(), &RestoreBase, &RestoreSize, OldProtect, &Ignored);
    if (RestoreStatus != 0)
    {
        LOGF("TaskScheduler", "CFG trampoline: restore protect failed cave=%p status=0x%08X old=0x%lX",
             reinterpret_cast<void*>(Cave), static_cast<unsigned>(RestoreStatus), static_cast<unsigned long>(OldProtect));
        return 0;
    }
    return Cave;
}

static uintptr_t EnsureStepHookCfgTarget()
{
    if (SchedulerEnvFlag("ASTOLFO_LEGACY_CFG_BITMAP"))
    {
        MarkModuleCodeCfgValid();
        return reinterpret_cast<uintptr_t>(&stepHook);
    }
    const uintptr_t Target = reinterpret_cast<uintptr_t>(&stepHook);
    const uintptr_t Tramp = astolfo::cfg::Wrap(Target);
    if (Tramp == Target)
    {
        LOGF("TaskScheduler", "CFG trampoline unavailable; falling back to legacy bitmap path");
        MarkModuleCodeCfgValid();
        return Target;
    }
    g_CfgStepTrampoline.store(Tramp, std::memory_order_release);
    return Tramp;
}

uintptr_t astolfo::cfg::Wrap(uintptr_t Target)
{
    if (!Target)
        return 0;

    std::lock_guard<std::mutex> Lock(g_CfgPool.Mutex);
    if (!g_CfgPool.Initialized)
    {
        g_CfgPool.Initialized = true;
        const HMODULE Hyperion = GetModuleHandleW(L"RobloxPlayerBeta.dll");
        if (Hyperion)
            g_CfgPool.Bitmap =
                *reinterpret_cast<volatile uintptr_t*>(reinterpret_cast<uintptr_t>(Hyperion) + 0x3AD50);
        if (g_CfgPool.Bitmap)
        {
            CollectCfgCaveRuns(g_CfgPool.Bitmap, g_CfgPool.Runs);
            size_t TotalBytes = 0;
            for (const CfgCaveRun& Run : g_CfgPool.Runs)
                TotalBytes += Run.Length;
            LOGF("TaskScheduler", "CFG trampoline pool: bitmap=%p runs=%zu bytes=%zu", reinterpret_cast<void*>(g_CfgPool.Bitmap),
                 g_CfgPool.Runs.size(), TotalBytes);
        }
        else
        {
            LOGF("TaskScheduler", "CFG trampoline pool: RobloxPlayerBeta.dll/bitmap unavailable");
        }
    }
    if (!g_CfgPool.Bitmap)
        return Target;

    // Engine code and system DLL pages that already carry a CFG bit can be
    // called directly; only module targets need a stub.
    if (CfgBitmapPageBitSet(g_CfgPool.Bitmap, Target))
        return Target;

    const auto Found = g_CfgPool.Targets.find(Target);
    if (Found != g_CfgPool.Targets.end())
        return Found->second;

    while (g_CfgPool.RunIndex < g_CfgPool.Runs.size())
    {
        const CfgCaveRun& Run = g_CfgPool.Runs[g_CfgPool.RunIndex];
        if (g_CfgPool.RunOffset + 12 > Run.Length)
        {
            ++g_CfgPool.RunIndex;
            g_CfgPool.RunOffset = 0;
            continue;
        }
        const uintptr_t Cave = Run.Address + g_CfgPool.RunOffset;
        g_CfgPool.RunOffset += 12;
        if (WriteCfgTrampoline(Cave, Target))
        {
            g_CfgPool.Targets.emplace(Target, Cave);
            ++g_CfgPool.StubCount;
            if (g_CfgPool.StubCount <= 8 || (g_CfgPool.StubCount % 250) == 0)
                LOGF("TaskScheduler", "CFG trampoline #%zu: cave=%p target=%p", g_CfgPool.StubCount, reinterpret_cast<void*>(Cave),
                     reinterpret_cast<void*>(Target));
            return Cave;
        }
    }
    if (!g_CfgPool.ExhaustedLogged)
    {
        g_CfgPool.ExhaustedLogged = true;
        LOGF("TaskScheduler", "CFG trampoline pool exhausted after %zu stubs; target=%p left unwrapped", g_CfgPool.StubCount,
             reinterpret_cast<void*>(Target));
    }
    return Target;
}

// Once the heartbeat pump owns dispatch the job vtable hook is no longer
// needed. Hyperion's periodic timer check reacts to the module's CFG bitmap
// bits staying set (the client dies roughly 8-10 s after they are written),
// so detach the vtable and clear the bits again as soon as the environment
// runs on the engine's own Heartbeat callback.
static std::atomic<uint64_t> g_JobHookGeneration{0};
static std::atomic<bool> g_AutoRestoreThreadStarted{false};

static int ReadAutoRestoreKnob(const char* Name, int Default)
{
    const int Value = ReadSchedulerLimitKnob(Name);
    return Value > 0 ? Value : Default;
}

static void AutoRestoreMonitorMain()
{
    uint64_t HandledGeneration = 0;
    while (true)
    {
        Sleep(20);
        const uint64_t Gen = g_JobHookGeneration.load(std::memory_order_acquire);
        if (Gen == 0 || Gen == HandledGeneration)
            continue;

        const bool PumpDisabled = SchedulerEnvFlag("ASTOLFO_NO_HEARTBEAT_PUMP");
        const uint64_t WaitStart = GetTickCount64();
        bool Armed = false;
        while (GetTickCount64() - WaitStart < 15000)
        {
            if (g_JobHookGeneration.load(std::memory_order_acquire) != Gen)
                break;
            if (Shared::IsInitializedOnGame.load(std::memory_order_acquire) &&
                (task_scheduler::ExecutionPumpArmed() || PumpDisabled))
            {
                Armed = true;
                break;
            }
            Sleep(20);
        }
        if (g_JobHookGeneration.load(std::memory_order_acquire) != Gen)
            continue;
        if (!Armed)
        {
            LOGF("TaskScheduler", "auto-restore: timed out waiting for heartbeat pump (gen=%llu); keeping hook",
                 static_cast<unsigned long long>(Gen));
            HandledGeneration = Gen;
            continue;
        }

        const int RestoreDelayMs = ReadAutoRestoreKnob("ASTOLFO_RESTORE_DELAY_MS", 300);
        Sleep(static_cast<DWORD>(RestoreDelayMs));
        if (g_JobHookGeneration.load(std::memory_order_acquire) != Gen)
            continue;

        RestoreJobVtableSafely();
        bool Restored = false;
        if (Shared::LastWaitingHybridScriptsJob && Shared::OriginalHybridJobVtable &&
            CheckMemory(Shared::LastWaitingHybridScriptsJob))
        {
            Restored = *reinterpret_cast<uintptr_t**>(Shared::LastWaitingHybridScriptsJob) ==
                       Shared::OriginalHybridJobVtable;
        }
        LOGF("TaskScheduler", "auto-restore: step hook detached after pump arm (gen=%llu restored=%d delay=%d ms)",
             static_cast<unsigned long long>(Gen), Restored ? 1 : 0, RestoreDelayMs);

        // The scheduler window subclass also lives in module code. Restore the
        // engine's own window proc before the CFG bits are removed so user32
        // never dispatches a posted tick into an unvalidated module page.
        RestoreSchedulerWindowProc();

        const int ClearDelayMs = ReadAutoRestoreKnob("ASTOLFO_RESTORE_CLEAR_MS", 500);
        Sleep(static_cast<DWORD>(ClearDelayMs));
        if (g_JobHookGeneration.load(std::memory_order_acquire) != Gen)
            continue;
        DisableModuleCodeCfgBits();
        LOGF("TaskScheduler", "auto-restore: CFG bitmap cleared %d ms after detach (gen=%llu)", ClearDelayMs,
             static_cast<unsigned long long>(Gen));
        HandledGeneration = Gen;
    }
}

static void StartAutoRestoreMonitorOnce()
{
    if (g_AutoRestoreThreadStarted.exchange(true, std::memory_order_acq_rel))
        return;
    std::thread(AutoRestoreMonitorMain).detach();
}

void task_scheduler::TeleportHandler()
{
    StartHangWatchdogOnce();
    EnsureCrashSnapshot();
    // 52ce's primary WaitingHybridScriptsJob vtable has 10 slots (slot 8 is
    // Step; slots 10+ are secondary-base vtable/RTTI data). The old 9-slot
    // copy left slot 9 zeroed and the engine called it right after install,
    // killing the client. Keep the full primary table.
    constexpr size_t kJobVtableSlots = 10;
    constexpr size_t kJobStepSlot = 8;

    while (true)
    {
        LOGF("TaskScheduler", "Waiting for a loaded DataModel");
        Shared::IsInitializedOnGame = false;

        uintptr_t DataModel = task_scheduler::GetDataModel();
        while (!IsGameLoaded(DataModel))
        {
            Sleep(100);
            DataModel = task_scheduler::GetDataModel();
        }

        Shared::LastDataModel = DataModel;

        uintptr_t GameWHSJ = 0;
        LOGF("TaskScheduler", "Loaded DataModel=%p; waiting for hybrid script job",
             reinterpret_cast<void*>(Shared::LastDataModel));
        while (!(GameWHSJ = task_scheduler::GetJobByTypeName("WaitingHybridScriptsJob", Shared::LastDataModel)))
        {
            if (task_scheduler::GetDataModel() != Shared::LastDataModel || !IsGameLoaded(Shared::LastDataModel))
                break;
            Sleep(50);
        }

        if (!GameWHSJ)
        {
            Reset();
            Shared::LastDataModel = 0;
            continue;
        }

        Shared::LastWaitingHybridScriptsJob = GameWHSJ;
        LOGF("TaskScheduler", "Hybrid script job=%p", reinterpret_cast<void*>(GameWHSJ));

        const auto jobVFtable = *reinterpret_cast<uintptr_t**>(Shared::LastWaitingHybridScriptsJob);
        // Never copy our own hook table as the original engine vtable. If a
        // re-arm cleared the job pointer before Reset could restore the engine
        // vtable, jobVFtable is Shared::HybridJobVtable and jobVFtable[8] is
        // stepHook itself; capturing it would recurse until stack overflow.
        const bool JobUsesOurHook = Shared::HybridJobVtable != nullptr && jobVFtable == Shared::HybridJobVtable;
        if (!JobUsesOurHook &&
            (Shared::HybridJobVtable == nullptr || Shared::OriginalHybridJobVtable != jobVFtable))
        {
            if (!jobVFtable ||
                !CheckMemory(reinterpret_cast<uintptr_t>(jobVFtable + kJobVtableSlots - 1)))
            {
                LOGF("TaskScheduler", "job vtable unreadable; not hooking");
                Sleep(50);
                continue;
            }
            auto* newVFtable = new uintptr_t[kJobVtableSlots]{};
            for (size_t i = 0; i < kJobVtableSlots; ++i)
                newVFtable[i] = jobVFtable[i];

            Shared::OriginalHybridJobVtable = jobVFtable;
            Shared::OriginalStepFunction =
                reinterpret_cast<Shared::JobStep_t>(jobVFtable[kJobStepSlot]);
            const bool UntouchedVtable = SchedulerEnvFlag("ASTOLFO_VTABLE_UNTOUCHED");
            if (!UntouchedVtable)
            {
                newVFtable[kJobStepSlot] = EnsureStepHookCfgTarget();
                LOGF("TaskScheduler", "step slot target=%p (trampoline=%d)",
                     reinterpret_cast<void*>(newVFtable[kJobStepSlot]),
                     g_CfgStepTrampoline.load(std::memory_order_acquire) ? 1 : 0);
            }
            else
                LOGF("TaskScheduler", "ASTOLFO_VTABLE_UNTOUCHED: swapping to an identical copy");
            if (SchedulerEnvFlag("ASTOLFO_SLOT8_ENGINE_RET"))
            {
                newVFtable[kJobStepSlot] =
                    reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + 0x7532000;
                LOGF("TaskScheduler", "ASTOLFO_SLOT8_ENGINE_RET: slot8 -> %p",
                     reinterpret_cast<void*>(newVFtable[kJobStepSlot]));
            }

            delete[] Shared::HybridJobVtable;
            Shared::HybridJobVtable = newVFtable;
            LOGF("TaskScheduler", "Copied job vtable: slots=%zu stepSlot=%zu", kJobVtableSlots, kJobStepSlot);
        }
        else if (JobUsesOurHook && Shared::OriginalHybridJobVtable != nullptr)
        {
            Shared::OriginalStepFunction =
                reinterpret_cast<Shared::JobStep_t>(Shared::OriginalHybridJobVtable[kJobStepSlot]);
        }

        if (!Shared::HybridJobVtable)
        {
            Sleep(50);
            continue;
        }

        if (SchedulerEnvFlag("ASTOLFO_NO_JOB_HOOK"))
        {
            static std::atomic<bool> SkipLogged{false};
            if (!SkipLogged.exchange(true))
                LOGF("TaskScheduler", "job step hook skipped via ASTOLFO_NO_JOB_HOOK (job=%p)",
                     reinterpret_cast<void*>(Shared::LastWaitingHybridScriptsJob));
        }
        else
        {
            Shared::JobStepLocked = false;

            // CFG handling happened when the copied vtable was built: the step
            // slot points either at the CFG-valid DLL trampoline (bitmap
            // untouched) or, with ASTOLFO_LEGACY_CFG_BITMAP, at stepHook with
            // the legacy bitmap bits enabled.
            if (SchedulerEnvFlag("ASTOLFO_SKIP_VTABLE_SWAP"))
            {
                LOGF("TaskScheduler", "ASTOLFO_SKIP_VTABLE_SWAP: leaving original job vptr in place");
            }
            else
            {
                *reinterpret_cast<uintptr_t**>(Shared::LastWaitingHybridScriptsJob) =
                    static_cast<uintptr_t*>(Shared::HybridJobVtable);
                LOGF("TaskScheduler", "Installed job step callback; original=%p",
                     reinterpret_cast<void*>(Shared::OriginalStepFunction));
                if (SchedulerEnvFlag("ASTOLFO_NO_AUTO_RESTORE"))
                {
                    LOGF("TaskScheduler", "ASTOLFO_NO_AUTO_RESTORE: keeping job vtable hook installed");
                }
                else
                {
                    const uint64_t Gen = g_JobHookGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
                    LOGF("TaskScheduler", "auto-restore: armed for generation %llu",
                         static_cast<unsigned long long>(Gen));
                    StartAutoRestoreMonitorOnce();
                }
            }
        }

        while (true)
        {
            uintptr_t currentDatamodel = task_scheduler::GetDataModel();

            if (currentDatamodel != Shared::LastDataModel || !IsGameLoaded(currentDatamodel))
            {
                LOGF("TaskScheduler", "DataModel changed/left (old=%p new=%p); resetting",
                     reinterpret_cast<void*>(Shared::LastDataModel), reinterpret_cast<void*>(currentDatamodel));
                Reset();
                Shared::LastDataModel = 0;
                Shared::LastWaitingHybridScriptsJob = 0;
                break;
            }

            Sleep(10);
        }
    }
}

void task_scheduler::RequestExecution(std::string Script)
{
    if (Script.empty())
        return;

    LOGF("TaskScheduler", "Execution requested: source=%zu", Script.size());

    // Compile off the game thread so large scripts never stall a render/step frame.
    // Pooled rather than a detached thread per request: a batch of scripts used
    // to spawn one thread each and could exhaust the process thread budget.
    util::WorkerPool::Instance().Submit(
        [src = std::move(Script)]() mutable
        {
            std::string bytecode = Execution::CompileScript(std::move(src));
            LOGF("TaskScheduler", "Execution compiled: bytecode=%zu first=0x%02X", bytecode.size(),
                 bytecode.empty() ? 0 : static_cast<unsigned>(static_cast<unsigned char>(bytecode.front())));
            std::lock_guard<std::mutex> lock(Shared::ExecutionRequestsMutex);
            Shared::CompiledExecutionRequests.push_back(std::move(bytecode));
        });
}

uintptr_t task_scheduler::GetJobByTypeName(const std::string& TypeName, uintptr_t DataModel)
{
    __try
    {
        uintptr_t task_scheduler = *reinterpret_cast<uintptr_t*>(Offsets::Scheduler::TaskScheduler);

        if (!task_scheduler)
            return 0;

        uintptr_t JobsStart = *reinterpret_cast<uintptr_t*>(task_scheduler + Offsets::Scheduler::JobStart);

        uintptr_t JobsEnd = *reinterpret_cast<uintptr_t*>(task_scheduler + Offsets::Scheduler::JobEnd);

        if (!JobsStart || !JobsEnd || JobsStart >= JobsEnd || (JobsEnd - JobsStart) % 0x10 != 0 ||
            (JobsEnd - JobsStart) / 0x10 > 65536)
            return 0;

        const size_t nameLen = TypeName.size();
        if (nameLen == 0 || nameLen >= 0x100)
            return 0;

        for (uintptr_t Current = JobsStart; Current < JobsEnd; Current += 0x10)
        {
            uintptr_t Job = *reinterpret_cast<uintptr_t*>(Current);

            if (!Job)
                continue;

            const uintptr_t nameAddress = Job + Offsets::Scheduler::JobTypeName;
            if (!CheckMemory(nameAddress + 0x18))
                continue;
            const size_t size = *reinterpret_cast<const size_t*>(nameAddress + 0x10);
            const size_t capacity = *reinterpret_cast<const size_t*>(nameAddress + 0x18);
            if (size != nameLen || capacity < size)
                continue;
            const char* candidate = capacity < 16 ? reinterpret_cast<const char*>(nameAddress)
                                                  : *reinterpret_cast<const char* const*>(nameAddress);
            if (candidate && CheckMemory(reinterpret_cast<uintptr_t>(candidate)) &&
                CheckMemory(reinterpret_cast<uintptr_t>(candidate) + nameLen))
            {
                if (memcmp(candidate, TypeName.c_str(), nameLen) != 0)
                    continue;
                if (DataModel)
                {
                    const uintptr_t Context =
                        *reinterpret_cast<uintptr_t*>(Job + ClientOffsets::jobs_offsets::scriptContext);
                    if (!Context || !CheckMemory(Context + ClientOffsets::ScriptContext::DataModel))
                        continue;
                    const uintptr_t Owner =
                        *reinterpret_cast<uintptr_t*>(Context + ClientOffsets::ScriptContext::DataModel);
                    if (Owner != DataModel && Owner + ClientOffsets::DataModel::InstanceSubobject != DataModel)
                        continue;
                }
                return Job;
            }
        }

        return 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}
