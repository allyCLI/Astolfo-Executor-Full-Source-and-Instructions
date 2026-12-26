#include "client/env/yielding/yielding.hpp"

#include "core/diagnostics/log.hpp"
#include "core/globals.hpp"
#include "core/scheduler/scheduler.hpp"
#include "core/threadpool.hpp"

#include <lualib.h>

#include <windows.h>

// Exception filter for the ScriptContext resume path. Failures here are
// reported by the engine's own crash handler (for example an RBXCRASH
// HardAssert such as "Script execution is not allowed in this context" when
// the thread's TLS flags/capabilities are invalid). The filter runs on the
// faulting thread while its stack is still intact, so this is the place that
// can log which call failed and what the relevant state looked like.
static void LogResumeException(EXCEPTION_POINTERS* Info)
{
    const EXCEPTION_RECORD* Record = Info->ExceptionRecord;
    const CONTEXT* Context = Info->ContextRecord;
    const uintptr_t Base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const uintptr_t Address = reinterpret_cast<uintptr_t>(Record->ExceptionAddress);
    const uintptr_t Rva = Address >= Base ? Address - Base : 0;

    uintptr_t LockOwner = 0;
    if (Shared::LastDataModel)
    {
        __try
        {
            LockOwner = *reinterpret_cast<const uintptr_t*>(Shared::LastDataModel + 0x730);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            LockOwner = 0;
        }
    }

    LOGF("Yielding", "resume exception 0x%08lX at %p rva=0x%llX tid=%lu dm=%p lock730=%p ctx=%p",
         Record->ExceptionCode, Record->ExceptionAddress, static_cast<unsigned long long>(Rva),
         GetCurrentThreadId(), reinterpret_cast<void*>(Shared::LastDataModel),
         reinterpret_cast<void*>(LockOwner), reinterpret_cast<void*>(Shared::ScriptContext));
    LOGF("Yielding",
         "  regs: rip=%p rsp=%p rbp=%p rax=%p rbx=%p rcx=%p rdx=%p rsi=%p rdi=%p r8=%p r9=%p r10=%p r11=%p r12=%p r13=%p r14=%p r15=%p",
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rip)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rsp)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rbp)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rax)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rbx)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rcx)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rdx)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rsi)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rdi)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R8)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R9)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R10)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R11)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R12)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R13)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R14)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R15)));

    void* Frames[64]{};
    const USHORT Count = RtlCaptureStackBackTrace(0, 64, Frames, nullptr);
    for (USHORT i = 0; i < Count; ++i)
    {
        const uintptr_t Frame = reinterpret_cast<uintptr_t>(Frames[i]);
        LOGF("Yielding", "  bt[%02u] %p rva=0x%llX", static_cast<unsigned>(i), Frames[i],
             static_cast<unsigned long long>(Frame >= Base ? Frame - Base : 0));
    }

    // The unwinder is not reliable across the engine's crash path; the raw
    // stack still holds the return addresses that matter.
    const uintptr_t Rsp = static_cast<uintptr_t>(Context->Rsp);
    for (int i = 24; i < 44; ++i)
    {
        uintptr_t Raw = 0;
        __try
        {
            Raw = *reinterpret_cast<const uintptr_t*>(Rsp + static_cast<uintptr_t>(i) * sizeof(uintptr_t));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            break;
        }
        LOGF("Yielding", "  raw[%02d] %p", i, reinterpret_cast<void*>(Raw));
    }
    for (int i = 0; i < 96; ++i)
    {
        uintptr_t Value = 0;
        __try
        {
            Value = *reinterpret_cast<const uintptr_t*>(Rsp + static_cast<uintptr_t>(i) * sizeof(uintptr_t));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            break;
        }
        if (Value >= Base && Value < Base + 0xA080000)
        {
            LOGF("Yielding", "  stack[%02d] %p rva=0x%llX", i, reinterpret_cast<void*>(Value),
                 static_cast<unsigned long long>(Value - Base));
        }
    }
}

static LONG ResumeExceptionFilter(EXCEPTION_POINTERS* Info)
{
    LogResumeException(Info);
    return EXCEPTION_EXECUTE_HANDLER;
}

static LONG LogResumeBodyException(EXCEPTION_POINTERS* Info)
{
    const EXCEPTION_RECORD* Record = Info->ExceptionRecord;
    const CONTEXT* Context = Info->ContextRecord;
    HMODULE Module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&Yielding::YieldExecution), &Module);
    const uintptr_t ModuleBase = reinterpret_cast<uintptr_t>(Module);
    const uintptr_t Address = reinterpret_cast<uintptr_t>(Record->ExceptionAddress);
    const unsigned long long ModuleRva = Address >= ModuleBase ? Address - ModuleBase : 0;
    LOGF("Yielding", "Resume body exception 0x%08lX at %p moduleBase=%p rva=0x%llX tid=%lu",
         Record->ExceptionCode, Record->ExceptionAddress, reinterpret_cast<void*>(ModuleBase), ModuleRva,
         GetCurrentThreadId());
    LOGF("Yielding",
         "  body regs: rip=%p rsp=%p rax=%p rbx=%p rcx=%p rdx=%p rsi=%p rdi=%p rbp=%p r8=%p r9=%p r10=%p r11=%p r12=%p r13=%p r14=%p r15=%p",
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rip)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rsp)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rax)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rbx)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rcx)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rdx)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rsi)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rdi)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->Rbp)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R8)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R9)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R10)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R11)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R12)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R13)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R14)),
         reinterpret_cast<void*>(static_cast<uintptr_t>(Context->R15)));
    return EXCEPTION_EXECUTE_HANDLER;
}

static void SehInvoke(const std::function<void()>& fn)
{
    __try
    {
        fn();
    }
    __except (ResumeExceptionFilter(GetExceptionInformation()))
    {
        LOGF("Yielding", "Resume callback raised exception 0x%08lX", GetExceptionCode());
    }
}

static void LogDataModelLock(const char* Where)
{
    uintptr_t Owner = 0;
    if (Shared::LastDataModel)
    {
        __try
        {
            Owner = *reinterpret_cast<const uintptr_t*>(Shared::LastDataModel + 0x730);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Owner = 0;
        }
    }
    LOGF("Yielding", "%s tid=%lu dm=%p lock730=%p", Where, GetCurrentThreadId(),
         reinterpret_cast<void*>(Shared::LastDataModel), reinterpret_cast<void*>(Owner));
}

void Yielding::LogResumeLockState(const char* Where)
{
    LogDataModelLock(Where);
}

void Yielding::RunYield()
{
    // ScriptsHandler (game thread) and the window-mode scheduler can both
    // drain the queue. Only one thread may call ScriptContextResume at a
    // time; concurrent resumes crashed the engine with 0xC0000005 under
    // sUNC's burst of HTTP loads.
    static std::mutex runMutex;
    const std::lock_guard<std::mutex> runLock(runMutex);

    std::queue<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
        if (Shared::YieldQueue.empty())
            return;
        batch.swap(Shared::YieldQueue);
    }

    LOGF("Yielding", "RunYield batch=%zu tid=%lu", batch.size(), GetCurrentThreadId());
    LogDataModelLock("RunYield lock");
    while (!batch.empty())
    {
        SehInvoke(batch.front());
        batch.pop();
    }
}

int Yielding::YieldExecution(lua_State* L, const std::function<Yielded()>& YieldingClosure)
{
    const uint64_t Generation = Shared::StateGeneration.load();
    // shared->scriptContext is the context base; Resume expects the face
    // pointer at +0xA78 (0xA60 is 0x18 short and faults in getDataModel).
    const uintptr_t ScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);
    if (!ScriptContext)
        luaL_error(L, "cannot yield without the active ScriptContext");
    lua_pushthread(L);
    int YieldedThreadRef = lua_ref(L, -1);
    lua_pop(L, 1);

    // One worker-pool task per yield instead of a fresh std::thread. A suite
    // that yields in a loop (sUNC's HTTP/file tests) used to accumulate detached
    // threads until the client could no longer create threads for its own
    // callbacks ("Not enough resources to create a thread for callback
    // execution").
    util::WorkerPool::Instance().Submit(
        [=]
        {
            Yielded ResumeFunction = YieldingClosure();
            if (Generation != Shared::StateGeneration.load())
                return;

            {
                std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
                Shared::YieldQueue.emplace(
                    [=]() -> void
                    {
                        if (Generation != Shared::StateGeneration.load())
                            return;
                        RBX::LiveThreadRef YieldingLuaThreadObject{};
                        YieldingLuaThreadObject.thread = L;
                        YieldingLuaThreadObject.thread_ref = YieldedThreadRef;
                        RBX::LiveThreadRef* YieldingLuaThread = &YieldingLuaThreadObject;

                        RBX::debugger_result_t YieldState{};

                        // The resume callback must never escape: ScriptContextResume has to be
                        // reached or the yielding thread stays suspended forever and whatever
                        // it was running never finishes (this stranded whole UNC runs). A
                        // throwing resume is converted into a normal Lua error value so the
                        // thread still unwinds and its caller sees a failure instead of a hang.
                        int Results = 0;
                        __try
                        {
                            Results = ResumeFunction(L);
                        }
                        __except (LogResumeBodyException(GetExceptionInformation()))
                        {
                            LOGF("Yielding", "Resume body raised 0x%08lX; resuming with error", GetExceptionCode());
                            lua_pushstring(L, "yielding: resume callback raised a native exception");
                            Results = 1;
                        }

                        // A native fault raised while executing the resumed script
                        // (inside engine PushInstance/NewUserdataTagged, for example)
                        // used to unwind straight through ScriptContextResume, leaving
                        // the engine's script state half-updated; the next scheduler
                        // tick then crashed the client with a secondary exception.
                        // Catch it here and leave the thread/ref untouched instead of
                        // calling lua_unref on a possibly corrupted VM state.
                        LogDataModelLock("before ScriptContextResume");
                        __try
                        {
                            Roblox::ScriptContextResume(ScriptContext + Offsets::ExtraSpace::ScriptContextToResume,
                                                        &YieldState, &YieldingLuaThread, Results, false, nullptr);
                            LogDataModelLock("after ScriptContextResume");

                            lua_unref(L, YieldedThreadRef);
                        }
                        __except (ResumeExceptionFilter(GetExceptionInformation()))
                        {
                            LOGF("Yielding", "ScriptContextResume raised 0x%08lX; thread left suspended",
                                 GetExceptionCode());
                        }
                    });
            }
        });

    return lua_yield(L, NULL);
}
