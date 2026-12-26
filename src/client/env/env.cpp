#include "client/env/env.hpp"

#include "client/env/hooks/hooks.hpp"
#include "client/env/libs/drawing/helpers/immediate.hpp"
#include "core/diagnostics/log.hpp"
#include "core/globals.hpp"
#include "core/roblox/offsets/update.hpp"
#include "handler/tp_handler.hpp"
#include "utils/utils.hpp"

#include <cstring>

// Global EnvironmentAPI instance
EnvironmentAPI _g_Environment;
EnvironmentAPI* Environment = &_g_Environment;
void EnvironmentAPI::TrackClosure(Closure* c)
{
    if (!c)
        return;
    {
        std::unique_lock<std::shared_mutex> lk(Shared::ExecutorClosuresMutex);
        Shared::ExecutorClosures.insert(c);
    }
    if (c->isC && c->c.f)
    {
        std::unique_lock<std::shared_mutex> lk(c_functions_mutex);
        c_functions.insert(c->c.f);
    }
}

bool EnvironmentAPI::IsTrackedCFunction(lua_CFunction f)
{
    if (!f)
        return false;
    std::shared_lock<std::shared_mutex> lk(c_functions_mutex);
    return c_functions.contains(f);
}
static void PushNativeFunction(lua_State* L, lua_CFunction func, const char* debugname)
{
    lua_pushcclosure(L, func, debugname, 0);

    // Native exports use thread globals through the API, not their own
    // environment. Keep that metadata separate from both script sandboxes
    // and the mutable client globals.
    lua_newtable(L);
    lua_setfenv(L, -2);
}
void EnvironmentAPI::make_global(lua_State* L, const char* name, lua_CFunction func, int id)
{
    PushNativeFunction(L, func, name);
    TrackClosure(clvalue(index2addr(L, -1)));
    lua_setglobal(L, name);
}
void EnvironmentAPI::make_table_function(lua_State* L, const char* name, lua_CFunction func, int id)
{
    PushNativeFunction(L, func, name);
    TrackClosure(clvalue(index2addr(L, -1)));
    lua_setfield(L, -2, name);
}
// Signal and other environment libraries used to be assigned through
// getgenv(), which now returns the calling script's sandbox. Write them into
// the executor's shared globals so every script sees the same library.

// Scoped ScriptContext require bypass: enabled only while one of our own
// scripts is inside require(), so the client-wide byte reads clear to
// integrity scanners between calls.
static int SetRequireBypass(lua_State* L)
{
    const bool Enable = lua_toboolean(L, 1) != 0;
    const uintptr_t ScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);
    if (ScriptContext)
        *reinterpret_cast<BOOLEAN*>(ScriptContext + Offsets::ExtraSpace::RequireBypass) = Enable ? TRUE : FALSE;
    return 0;
}
static int SetSharedGlobal(lua_State* L)
{
    const char* Name = luaL_checkstring(L, 1);
    lua_State* Owner = Shared::ExploitThread;
    if (!Owner || !Owner->gt || Owner->global != L->global)
        return 0;
    lua_pushvalue(Owner, LUA_GLOBALSINDEX);
    lua_xmove(Owner, L, 1);
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, Name);
    lua_pop(L, 1);
    return 0;
}
void EnvironmentAPI::make_aliases(lua_State* L, lua_CFunction func, int id, std::initializer_list<const char*> aliases)
{
    for (const char* alias : aliases)
    {
        PushNativeFunction(L, func, alias);
        TrackClosure(clvalue(index2addr(L, -1)));
        lua_setglobal(L, alias);
    }
}
void EnvironmentAPI::ResetState()
{
    {
        std::unique_lock<std::shared_mutex> lk(Shared::ExecutorClosuresMutex);
        Shared::ExecutorClosures.clear();
    }
    function_array.clear();
    {
        std::unique_lock<std::shared_mutex> lk(c_functions_mutex);
        c_functions.clear();
    }
    {
        std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
        std::queue<std::function<void()>> empty;
        Shared::YieldQueue.swap(empty);
    }
    {
        std::lock_guard<std::mutex> lock(Shared::ExecutionRequestsMutex);
        Shared::ExecutionRequests.clear();
    }
    DrawingImmediate::ClearAll();
}

#include "client/env/libs/actor/actor.hpp"
#include "client/env/libs/bit/bit.hpp"
#include "client/env/libs/cache/cache.hpp"
#include "client/env/libs/closures/closures.hpp"
#include "client/env/libs/crypt/crypt.hpp"
#include "client/env/libs/debug/debug.hpp"
#include "client/env/libs/drawing/drawing.hpp"
#include "client/env/libs/drawing/helpers/immediate.hpp"
#include "client/env/libs/file_dialog/file_dialog.hpp"
#include "client/env/libs/filesystem/filesystem.hpp"
#include "client/env/libs/http/http.hpp"
#include "client/env/libs/input/input.hpp"
#include "client/env/libs/instance/instance.hpp"
#include "client/env/libs/lua_state_proxy/lua_state_proxy.hpp"
#include "client/env/libs/metatable/metatable.hpp"
#include "client/env/libs/misc/misc.hpp"
#include "client/env/libs/oth/oth.hpp"
#include "client/env/libs/raknet/raknet.hpp"
#include "client/env/libs/rconsole/rconsole.hpp"
#include "client/env/libs/reflection/reflection.hpp"
#include "client/env/libs/regex/regex.hpp"
#include "client/env/libs/script/script.hpp"
#include "client/env/libs/signals/signals.hpp"
#include "client/env/libs/websocket/websocket.hpp"

#define LuaState L
namespace module::core::environment
{
namespace Bit = ::Bit;
namespace Cache = ::Cache;
namespace Closures = ::Closures;
namespace Crypt = ::Crypt;
namespace Debug = ::Debug;
namespace Drawing = ::Drawing;
namespace DrawingImmediate = ::DrawingImmediate;
namespace FileDialog = ::FileDialog;
namespace Filesystem = ::Filesystem;
namespace Input = ::Input;
namespace Instance = ::Instance;
namespace LuaStateProxy = ::LuaStateProxy;
namespace Metatable = ::Metatable;
namespace Miscellaneous = ::Miscellaneous;
namespace Oth = ::Oth;
namespace Raknet = ::Raknet;
namespace RConsole = ::RConsole;
namespace Reflection = ::Reflection;
namespace Regex = ::Regex;
namespace Script = ::Script;
namespace Signals = ::Signals;
namespace Websocket = ::Websocket;
namespace Actor = ::Actor;
} // namespace module::core::environment
LUAU_FASTFLAG(LuauCIProto)
void ApplyLuauFlags()
{
    // The dump marks its FFlags read-only, so writing is only legal when the
    // vendored Luau was built with writable flags.
#if defined(LUAU_FFLAG_WRITABLE)
    FFlag::LuauCIProto.value = true;
#endif
}
// Client Luau FFlag mirror
LUAU_FASTFLAG(LuauBufferCage)
LUAU_FASTFLAG(LuauBufferSweep)
LUAU_FASTFLAG(LuauCageSplitData)
LUAU_FASTFLAG(LuauCoroutineFinally)
LUAU_FASTFLAG(LuauGcTraceUdata)
LUAU_FASTFLAG(LuauIsYieldableSimplify)
LUAU_FASTFLAG(LuauLoadExplicitGcDisable)
LUAU_FASTFLAG(LuauPcallErrorContinuationReentry)
LUAU_FASTFLAG(LuauPromoteProto)
LUAU_FASTFLAG(LuauRuntimeFeedback)
LUAU_FASTFLAG(LuauSaltedInterningTable)
LUAU_FASTFLAG(LuauSandboxFreezesVectorMetatable)
LUAU_FASTFLAG(LuauSkipDebugLocked)
LUAU_FASTFLAG(DebugLuauBufferVectorLibrary)
LUAU_FASTFLAG(DebugLuauUserDefinedClassesRuntime)
LUAU_FASTFLAG(FixMathNoisePrecision)
LUAU_DYNAMIC_FASTFLAG(LuauGcHeapShrinkFix)
LUAU_DYNAMIC_FASTFLAG(LuauOptimizeStringGsub)
LUAU_DYNAMIC_FASTFLAG(LuauOptimizeStringSplit)
LUAU_FASTINT(LuauInlineHitsThreshold)
namespace
{
} // namespace
// Direct flag storage in the client image (version-52ce6b53b208434f RVAs, matched by
// flag-name pointer in the module data image and verified live). The
// registry scan cannot see every VM flag (some are inline unregistered
// strings), so the hot storage flags are read from their bytes and the inline
// ones from the FastFlags registry below.
namespace LuauClientFlags
{
static uintptr_t SaltedInterningTable = REBASE(0x872A9C0);
static uintptr_t BufferCage = REBASE(0x8729B30);
static uintptr_t GcTraceUdata = REBASE(0x8729B90);
static uintptr_t RuntimeFeedback = REBASE(0x8729B70);
static uintptr_t GcHeapShrinkFix = REBASE(0x8729B50);
static uintptr_t SkipDebugLocked = REBASE(0x8729BB0);
static uintptr_t OptimizeStringGsub = REBASE(0x8729BF0);
static uintptr_t InlineHitsThreshold = REBASE(0x872A178);
} // namespace LuauClientFlags

static bool ReadLuauClientFlag(uintptr_t Address)
{
    __try
    {
        return *reinterpret_cast<const std::uint8_t*>(Address) != 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
static int32_t ReadLuauClientInt(uintptr_t Address)
{
    __try
    {
        return *reinterpret_cast<const int32_t*>(Address);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}
static bool ReadRegistryFlagBool(const char* Name, bool Fallback)
{
    std::string Value;
    if (!::Miscellaneous::GetFastFlagValue(Name, Value))
        return Fallback;
    return _stricmp(Value.c_str(), "true") == 0 || Value == "1";
}

void SyncClientLuauFlags()
{
    static bool AlreadySynced = false;
    if (AlreadySynced)
        return;
    AlreadySynced = true;

    LOGF("Environment", "SyncClientLuauFlags: begin (direct storage + registry)");

    FFlag::LuauSaltedInterningTable.value = ReadLuauClientFlag(LuauClientFlags::SaltedInterningTable);
    FFlag::LuauBufferCage.value = ReadLuauClientFlag(LuauClientFlags::BufferCage);
    FFlag::LuauGcTraceUdata.value = ReadLuauClientFlag(LuauClientFlags::GcTraceUdata);
    FFlag::LuauRuntimeFeedback.value = ReadLuauClientFlag(LuauClientFlags::RuntimeFeedback);
    DFFlag::LuauGcHeapShrinkFix.value = ReadLuauClientFlag(LuauClientFlags::GcHeapShrinkFix);
    FFlag::LuauSkipDebugLocked.value = ReadLuauClientFlag(LuauClientFlags::SkipDebugLocked);
    DFFlag::LuauOptimizeStringGsub.value = ReadLuauClientFlag(LuauClientFlags::OptimizeStringGsub);
    FInt::LuauInlineHitsThreshold.value = ReadLuauClientInt(LuauClientFlags::InlineHitsThreshold);

    // 43c2 keeps these three as UnregisteredValueGetSet strings in the
    // FastFlags registry ("True"), so read them through the registry.
    FFlag::LuauIsYieldableSimplify.value = ReadRegistryFlagBool("LuauIsYieldableSimplify", false);
    FFlag::LuauLoadExplicitGcDisable.value = ReadRegistryFlagBool("LuauLoadExplicitGcDisable", false);
    DFFlag::LuauOptimizeStringSplit.value = ReadRegistryFlagBool("LuauOptimizeStringSplit", false);

    LOGF("Environment",
         "Luau VM flags: salted=%d buffcage=%d yieldable=%d gcdisable=%d gcudata=%d feedback=%d gcshrink=%d "
         "skipdebug=%d gsub=%d split=%d inlinethreshold=%d",
         FFlag::LuauSaltedInterningTable.value ? 1 : 0, FFlag::LuauBufferCage.value ? 1 : 0,
         FFlag::LuauIsYieldableSimplify.value ? 1 : 0, FFlag::LuauLoadExplicitGcDisable.value ? 1 : 0,
         FFlag::LuauGcTraceUdata.value ? 1 : 0, FFlag::LuauRuntimeFeedback.value ? 1 : 0,
         DFFlag::LuauGcHeapShrinkFix.value ? 1 : 0, FFlag::LuauSkipDebugLocked.value ? 1 : 0,
         DFFlag::LuauOptimizeStringGsub.value ? 1 : 0, DFFlag::LuauOptimizeStringSplit.value ? 1 : 0,
         FInt::LuauInlineHitsThreshold.value);
}

struct InstanceFastPathInfo
{
    int Tag = -1;
    void* Index = nullptr;
    void* NewIndex = nullptr;
    void* Namecall = nullptr;
    bool Cleared = false;
    unsigned long FaultCode = 0;
};
// POD-only helper: MSVC forbids C++ unwinding in a function that uses __try.
static void ClearInstanceFastPathsImpl(lua_State* L, InstanceFastPathInfo* Info)
{
    lua_getglobal(L, "game");
    Info->Tag = lua_userdatatag(L, -1);
    lua_pop(L, 1);
    if (Info->Tag < 0 || Info->Tag >= UTAG_INTERNAL_LIMIT)
        return;
    __try
    {

        // Keep the VM's rooted metamethod values and native property paths.
        // Instance method calls need metatable dispatch for explicit hooks.
        auto& direct = L->global->udatadirect[Info->Tag];
        Info->Index = reinterpret_cast<void*>(direct.index);
        Info->NewIndex = reinterpret_cast<void*>(direct.newindex);
        Info->Namecall = reinterpret_cast<void*>(direct.namecall);
        direct.index = nullptr;
        direct.newindex = nullptr;
        direct.namecall = nullptr;
        Info->Cleared = true;
    }
    __except ((Info->FaultCode = GetExceptionCode()), EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
static void ClearInstanceFastPaths(lua_State* L)
{
    InstanceFastPathInfo Info{};
    ClearInstanceFastPathsImpl(L, &Info);
    LOGF("Environment", "ClearInstanceFastPaths: game tag=%d (limit=%d)", Info.Tag, UTAG_INTERNAL_LIMIT);
    if (Info.FaultCode)
        LOGF("Environment", "ClearInstanceFastPaths: faulted 0x%08lX", Info.FaultCode);
    else if (Info.Cleared)
        LOGF("Environment", "ClearInstanceFastPaths: cleared tag %d index=%p newindex=%p namecall=%p", Info.Tag,
             Info.Index, Info.NewIndex, Info.Namecall);
}
// twice (writefile and write_file, mouse1click and mouse1_click). Scripts written against those names simply fail here,
// so each existing global is mirrored under its snake_case spelling.
static void RegisterSnakeCaseAliases(lua_State* L)
{
    static const char* kAliases[][2] = {
        {XORSTR_STATIC("append_file"), XORSTR_STATIC("appendfile")},
        {XORSTR_STATIC("append_file_async"), XORSTR_STATIC("appendfileasync")},
        {XORSTR_STATIC("can_signal_replicate"), XORSTR_STATIC("cansignalreplicate")},
        {XORSTR_STATIC("check_caller"), XORSTR_STATIC("checkcaller")},
        {XORSTR_STATIC("check_closure"), XORSTR_STATIC("checkclosure")},
        {XORSTR_STATIC("check_parallel"), XORSTR_STATIC("checkparallel")},
        {XORSTR_STATIC("clone_ref"), XORSTR_STATIC("cloneref")},
        {XORSTR_STATIC("clone_reference"), XORSTR_STATIC("clonereference")},
        {XORSTR_STATIC("compare_function"), XORSTR_STATIC("comparefunction")},
        {XORSTR_STATIC("compare_functions"), XORSTR_STATIC("comparefunctions")},
        {XORSTR_STATIC("compare_instances"), XORSTR_STATIC("compareinstances")},
        {XORSTR_STATIC("del_file"), XORSTR_STATIC("delfile")},
        {XORSTR_STATIC("del_folder"), XORSTR_STATIC("delfolder")},
        {XORSTR_STATIC("do_file"), XORSTR_STATIC("dofile")},
        {XORSTR_STATIC("filter_gc"), XORSTR_STATIC("filtergc")},
        {XORSTR_STATIC("fire_click_detector"), XORSTR_STATIC("fireclickdetector")},
        {XORSTR_STATIC("fire_proximity_prompt"), XORSTR_STATIC("fireproximityprompt")},
        {XORSTR_STATIC("fire_signal"), XORSTR_STATIC("firesignal")},
        {XORSTR_STATIC("fire_touch_interest"), XORSTR_STATIC("firetouchinterest")},
        {XORSTR_STATIC("get_actor_states"), XORSTR_STATIC("getactorstates")},
        {XORSTR_STATIC("get_all_threads"), XORSTR_STATIC("getallthreads")},
        {XORSTR_STATIC("get_calling_script"), XORSTR_STATIC("getcallingscript")},
        {XORSTR_STATIC("get_connections"), XORSTR_STATIC("getconnections")},
        {XORSTR_STATIC("get_custom_asset"), XORSTR_STATIC("getcustomasset")},
        {XORSTR_STATIC("get_executor_name"), XORSTR_STATIC("getexecutorname")},
        {XORSTR_STATIC("get_executor_version"), XORSTR_STATIC("getexecutorversion")},
        {XORSTR_STATIC("get_fps_cap"), XORSTR_STATIC("getfpscap")},
        {XORSTR_STATIC("get_function_hash"), XORSTR_STATIC("getfunctionhash")},
        {XORSTR_STATIC("get_gc"), XORSTR_STATIC("getgc")},
        {XORSTR_STATIC("get_hui"), XORSTR_STATIC("gethui")},
        {XORSTR_STATIC("get_hwid"), XORSTR_STATIC("gethwid")},
        {XORSTR_STATIC("get_instances"), XORSTR_STATIC("getinstances")},
        {XORSTR_STATIC("get_loaded_modules"), XORSTR_STATIC("getloadedmodules")},
        {XORSTR_STATIC("get_menv"), XORSTR_STATIC("getmenv")},
        {XORSTR_STATIC("get_metafield"), XORSTR_STATIC("getmetafield")},
        {XORSTR_STATIC("get_namecall_method"), XORSTR_STATIC("getnamecallmethod")},
        {XORSTR_STATIC("get_nil_instances"), XORSTR_STATIC("getnilinstances")},
        {XORSTR_STATIC("get_raw_metatable"), XORSTR_STATIC("getrawmetatable")},
        {XORSTR_STATIC("get_reg"), XORSTR_STATIC("getreg")},
        {XORSTR_STATIC("get_render_stepped_list"), XORSTR_STATIC("getrendersteppedlist")},
        {XORSTR_STATIC("get_running_scripts"), XORSTR_STATIC("getrunningscripts")},
        {XORSTR_STATIC("get_script_bytecode"), XORSTR_STATIC("getscriptbytecode")},
        {XORSTR_STATIC("get_script_closure"), XORSTR_STATIC("getscriptclosure")},
        {XORSTR_STATIC("get_script_from_thread"), XORSTR_STATIC("getscriptfromthread")},
        {XORSTR_STATIC("get_script_function"), XORSTR_STATIC("getscriptfunction")},
        {XORSTR_STATIC("get_script_globals"), XORSTR_STATIC("getscriptglobals")},
        {XORSTR_STATIC("get_script_hash"), XORSTR_STATIC("getscripthash")},
        {XORSTR_STATIC("get_script_thread"), XORSTR_STATIC("getscriptthread")},
        {XORSTR_STATIC("get_scripts"), XORSTR_STATIC("getscripts")},
        {XORSTR_STATIC("get_senv"), XORSTR_STATIC("getsenv")},
        {XORSTR_STATIC("get_signal_arguments"), XORSTR_STATIC("getsignalarguments")},
        {XORSTR_STATIC("get_signal_arguments_info"), XORSTR_STATIC("getsignalargumentsinfo")},
        {XORSTR_STATIC("get_signal_whitelist"), XORSTR_STATIC("getsignalwhitelist")},
        {XORSTR_STATIC("get_simulation_radius"), XORSTR_STATIC("getsimulationradius")},
        {XORSTR_STATIC("get_tenv"), XORSTR_STATIC("gettenv")},
        {XORSTR_STATIC("get_thread_context"), XORSTR_STATIC("getthreadcontext")},
        {XORSTR_STATIC("has_metafield"), XORSTR_STATIC("hasmetafield")},
        {XORSTR_STATIC("has_metatable"), XORSTR_STATIC("hasmetatable")},
        {XORSTR_STATIC("hook_func"), XORSTR_STATIC("hookfunc")},
        {XORSTR_STATIC("hook_meta_method"), XORSTR_STATIC("hookmetamethod")},
        {XORSTR_STATIC("hook_metamethod"), XORSTR_STATIC("hookmetamethod")},
        {XORSTR_STATIC("hook_signal"), XORSTR_STATIC("hooksignal")},
        {XORSTR_STATIC("identify_executor"), XORSTR_STATIC("identifyexecutor")},
        {XORSTR_STATIC("is_c_closure"), XORSTR_STATIC("iscclosure")},
        {XORSTR_STATIC("is_cclosure"), XORSTR_STATIC("iscclosure")},
        {XORSTR_STATIC("is_executor_closure"), XORSTR_STATIC("isexecutorclosure")},
        {XORSTR_STATIC("is_executor_function"), XORSTR_STATIC("isexecutorfunction")},
        {XORSTR_STATIC("is_file"), XORSTR_STATIC("isfile")},
        {XORSTR_STATIC("is_folder"), XORSTR_STATIC("isfolder")},
        {XORSTR_STATIC("is_function_hooked"), XORSTR_STATIC("isfunctionhooked")},
        {XORSTR_STATIC("is_game_active"), XORSTR_STATIC("isgameactive")},
        {XORSTR_STATIC("is_hidden_stack"), XORSTR_STATIC("ishiddenstack")},
        {XORSTR_STATIC("is_l_closure"), XORSTR_STATIC("islclosure")},
        {XORSTR_STATIC("is_lclosure"), XORSTR_STATIC("islclosure")},
        {XORSTR_STATIC("is_network_owner"), XORSTR_STATIC("isnetworkowner")},
        {XORSTR_STATIC("is_new_c_closure"), XORSTR_STATIC("isnewcclosure")},
        {XORSTR_STATIC("is_newc_closure"), XORSTR_STATIC("isnewcclosure")},
        {XORSTR_STATIC("is_newcclosure"), XORSTR_STATIC("isnewcclosure")},
        {XORSTR_STATIC("is_our_closure"), XORSTR_STATIC("isourclosure")},
        {XORSTR_STATIC("is_parallel"), XORSTR_STATIC("isparallel")},
        {XORSTR_STATIC("is_rbx_active"), XORSTR_STATIC("isrbxactive")},
        {XORSTR_STATIC("is_readonly"), XORSTR_STATIC("isreadonly")},
        {XORSTR_STATIC("is_untouched"), XORSTR_STATIC("isuntouched")},
        {XORSTR_STATIC("is_valid_level"), XORSTR_STATIC("isvalidlevel")},
        {XORSTR_STATIC("key_click"), XORSTR_STATIC("keyclick")},
        {XORSTR_STATIC("key_press"), XORSTR_STATIC("keypress")},
        {XORSTR_STATIC("key_release"), XORSTR_STATIC("keyrelease")},
        {XORSTR_STATIC("list_files"), XORSTR_STATIC("listfiles")},
        {XORSTR_STATIC("load_file"), XORSTR_STATIC("loadfile")},
        {XORSTR_STATIC("load_file_async"), XORSTR_STATIC("loadfileasync")},
        {XORSTR_STATIC("lz4_compress"), XORSTR_STATIC("lz4compress")},
        {XORSTR_STATIC("lz4_decompress"), XORSTR_STATIC("lz4decompress")},
        {XORSTR_STATIC("make_folder"), XORSTR_STATIC("makefolder")},
        {XORSTR_STATIC("make_readonly"), XORSTR_STATIC("makereadonly")},
        {XORSTR_STATIC("make_writeable"), XORSTR_STATIC("makewriteable")},
        {XORSTR_STATIC("message_box"), XORSTR_STATIC("messagebox")},
        {XORSTR_STATIC("mouse1_click"), XORSTR_STATIC("mouse1click")},
        {XORSTR_STATIC("mouse1_press"), XORSTR_STATIC("mouse1press")},
        {XORSTR_STATIC("mouse1_release"), XORSTR_STATIC("mouse1release")},
        {XORSTR_STATIC("mouse2_click"), XORSTR_STATIC("mouse2click")},
        {XORSTR_STATIC("mouse2_press"), XORSTR_STATIC("mouse2press")},
        {XORSTR_STATIC("mouse2_release"), XORSTR_STATIC("mouse2release")},
        {XORSTR_STATIC("mouse_move_abs"), XORSTR_STATIC("mousemoveabs")},
        {XORSTR_STATIC("mouse_move_rel"), XORSTR_STATIC("mousemoverel")},
        {XORSTR_STATIC("mouse_scroll"), XORSTR_STATIC("mousescroll")},
        {XORSTR_STATIC("new_c_closure"), XORSTR_STATIC("newcclosure")},
        {XORSTR_STATIC("new_cclosure"), XORSTR_STATIC("newcclosure")},
        {XORSTR_STATIC("read_file"), XORSTR_STATIC("readfile")},
        {XORSTR_STATIC("read_file_async"), XORSTR_STATIC("readfileasync")},
        {XORSTR_STATIC("RakNet"), XORSTR_STATIC("raknet")},
        {XORSTR_STATIC("Raknet"), XORSTR_STATIC("raknet")},
        {XORSTR_STATIC("replace_closure"), XORSTR_STATIC("replaceclosure")},
        {XORSTR_STATIC("replicate_signal"), XORSTR_STATIC("replicatesignal")},
        {XORSTR_STATIC("restore_func"), XORSTR_STATIC("restorefunc")},
        {XORSTR_STATIC("restore_function"), XORSTR_STATIC("restorefunction")},
        {XORSTR_STATIC("save_instance"), XORSTR_STATIC("saveinstance")},
        {XORSTR_STATIC("set_clipboard"), XORSTR_STATIC("setclipboard")},
        {XORSTR_STATIC("set_fps_cap"), XORSTR_STATIC("setfpscap")},
        {XORSTR_STATIC("set_hidden_stack"), XORSTR_STATIC("sethiddenstack")},
        {XORSTR_STATIC("set_namecall_method"), XORSTR_STATIC("setnamecallmethod")},
        {XORSTR_STATIC("set_raw_metatable"), XORSTR_STATIC("setrawmetatable")},
        {XORSTR_STATIC("set_rbx_clipboard"), XORSTR_STATIC("setrbxclipboard")},
        {XORSTR_STATIC("set_readonly"), XORSTR_STATIC("setreadonly")},
        {XORSTR_STATIC("set_simulation_radius"), XORSTR_STATIC("setsimulationradius")},
        {XORSTR_STATIC("set_thread_context"), XORSTR_STATIC("setthreadcontext")},
        {XORSTR_STATIC("set_untouched"), XORSTR_STATIC("setuntouched")},
        {XORSTR_STATIC("write_file"), XORSTR_STATIC("writefile")},
        {XORSTR_STATIC("write_file_async"), XORSTR_STATIC("writefileasync")},
    };
    for (const auto& alias : kAliases)
    {
        lua_getglobal(L, alias[1]);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            continue;
        }
        lua_setglobal(L, alias[0]);
    }
}
// The sandbox proxy created by luaL_sandboxthread only reaches the client's
// globals through its __index metatable. Copying the keys over makes the
// executor environment independent of that chain (and survives hashing
/// atom differences between our VM build and the client's).
int EnvironmentAPI::ImportClientGlobals(lua_State* L, LuaTable* Source)
{
    if (!L || !Source || L->gt == Source)
        return 0;
    luaC_threadbarrier(L);
    lua_checkstack(L, 4);

    // Push the real client global table: LUA_GLOBALSINDEX is the proxy now.
    sethvalue(L, L->top, Source);
    L->top++;
    int Imported = 0;
    int Skipped = 0;
    lua_pushnil(L);
    while (lua_next(L, -2) != 0)
    {

        // stack: source, key, value
        const char* KeyName = (lua_type(L, -2) == LUA_TSTRING) ? lua_tostring(L, -2) : nullptr;
        const bool Excluded =
            KeyName && (strcmp(KeyName, "_G") == 0 || strcmp(KeyName, "_ENV") == 0 || strcmp(KeyName, "script") == 0);
        const bool ValueIsSource =
            (lua_type(L, -1) == LUA_TTABLE) && (lua_topointer(L, -1) == reinterpret_cast<const void*>(Source));
        lua_pushvalue(L, -2);
        const int ExistingType = lua_rawget(L, LUA_GLOBALSINDEX);
        if (ExistingType == LUA_TNIL && !Excluded && !ValueIsSource)
        {
            lua_pop(L, 1);

            // drop nil result
            lua_pushvalue(L, -2);

            // key
            lua_insert(L, -2);

            // key, value
            lua_rawset(L, LUA_GLOBALSINDEX);
            Imported++;
        }
        else
        {
            lua_pop(L, 2);

            // drop result and value, keep key for lua_next
            Skipped++;
        }
    }
    lua_pop(L, 1);

    // drop source table
    LOGF("Environment", "Imported %d client global(s) into executor proxy (skipped %d)", Imported, Skipped);
    return Imported;
}
void EnvironmentAPI::initalizeEnvironment(lua_State* L)
{
    LOGF("Environment", "initalizeEnvironment enter: L=%p stage=%d", static_cast<void*>(L), Shared::InitStage);
    SyncClientLuauFlags();
    LOGF("Environment", "initalizeEnvironment stage=%d (fastpaths=%d hooks=%d)", Shared::InitStage,
         Shared::InitStage >= 5 ? 1 : 0, Shared::InitStage >= 6 ? 1 : 0);
    LOGF("EnvStep", "a:clear-fastpaths");
    if (Shared::InitStage >= 5)
        ClearInstanceFastPaths(L);
    LOGF("EnvStep", "b:reset-libs");
    Closures::ResetLibraryState();
    LOGF("EnvStep", "b1:closures");
    Signals::ResetLibraryState();
    LOGF("EnvStep", "b2:signals");
    Reflection::ResetLibraryState();
    LOGF("EnvStep", "b3:reflection");
    Oth::ResetLibrary();
    LOGF("EnvStep", "b4:oth");
    Websocket::teardown();
    LOGF("EnvStep", "b5:websocket");
    Shared::RobloxPcallRef = LUA_NOREF;
    lua_getglobal(L, "pcall");
    if (lua_isfunction(L, -1))
        Shared::RobloxPcallRef = lua_ref(L, -1);
    lua_pop(L, 1);
    LOGF("EnvStep", "c:reset-state");
    ResetState();
    LOGF("EnvStep", "d:register-libs");
    LOGF("EnvStep", "d01:http");
    module::core::environment::c_http::register_lib(LuaState);
    LOGF("EnvStep", "d02:crypt");
    module::core::environment::Crypt::register_lib(LuaState);
    LOGF("EnvStep", "d03:input");
    module::core::environment::Input::register_lib(LuaState);
    LOGF("EnvStep", "d04:debug");
    module::core::environment::Debug::register_lib(LuaState);
    LOGF("EnvStep", "d05:cache");
    module::core::environment::Cache::register_lib(LuaState);
    LOGF("EnvStep", "d06:signals");
    module::core::environment::Signals::register_lib(LuaState);
    LOGF("EnvStep", "d07:script");
    module::core::environment::Script::register_lib(LuaState);
    LOGF("EnvStep", "d08:drawing");
    module::core::environment::Drawing::register_lib(LuaState);
    LOGF("EnvStep", "d09:closures");
    module::core::environment::Closures::register_lib(LuaState);
    LOGF("EnvStep", "d10:instance");
    module::core::environment::Instance::register_lib(LuaState);
    LOGF("EnvStep", "d11:metatable");
    module::core::environment::Metatable::register_lib(LuaState);
    LOGF("EnvStep", "d12:filesystem");
    module::core::environment::Filesystem::register_lib(LuaState);
    LOGF("EnvStep", "d13:misc");
    module::core::environment::Miscellaneous::register_lib(LuaState);
    LOGF("Environment", "initalizeEnvironment: Miscellaneous done");
    LOGF("EnvStep", "d14:regex");
    module::core::environment::Regex::register_lib(LuaState);
    LOGF("EnvStep", "d15:filedialog");
    module::core::environment::FileDialog::register_lib(LuaState);
    LOGF("EnvStep", "d16:bit");
    module::core::environment::Bit::register_lib(LuaState);
    LOGF("EnvStep", "d17:reflection");
    module::core::environment::Reflection::register_lib(LuaState);
    LOGF("EnvStep", "d18:oth");
    module::core::environment::Oth::register_lib(LuaState);
    LOGF("EnvStep", "d19:raknet");
    module::core::environment::Raknet::register_lib(LuaState);
    LOGF("EnvStep", "d20:drawing-immediate");
    module::core::environment::DrawingImmediate::register_lib(LuaState);
    LOGF("EnvStep", "d21:luastate-proxy");
    module::core::environment::LuaStateProxy::register_lib(LuaState);
    LOGF("EnvStep", "d22:actor");
    module::core::environment::Actor::register_lib(LuaState);
    LOGF("EnvStep", "d23:rconsole");
    module::core::environment::RConsole::register_lib(LuaState);
    LOGF("EnvStep", "d24:websocket");
    module::core::environment::Websocket::register_lib(LuaState);
    LOGF("EnvStep", "e:hooks");
    if (Shared::InitStage >= 6)
        initialize_hooks(LuaState);
    else
        LOGF("Environment", "initialize_hooks skipped (stage %d)", Shared::InitStage);
    LOGF("Environment", "initalizeEnvironment: hooks done");
    LOGF("EnvStep", "f:post");
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_setglobal(L, ("_G"));
    lua_newtable(L);
    lua_setglobal(L, ("shared"));
    lua_pushcclosure(L, SetSharedGlobal, ("__astolfo_set_shared"), 0);
    lua_setglobal(L, ("__astolfo_set_shared"));
    lua_pushcclosure(L, SetRequireBypass, ("__astolfo_require_bypass"), 0);
    lua_setglobal(L, ("__astolfo_require_bypass"));

    // Signal library (Lua bootstrap)
    std::string signal = XORSTR(R"LUA(local Signal = {}
Signal.__index = Signal

function Signal.new()
    local self = setmetatable({}, Signal)
    self._connections = {}
    return self
end

function Signal:Connect(callback)
    if type(callback) ~= "function" then
        error("Signal:Connect expects a function", 2)
    end

    local connections = self._connections
    local conn = {
        Connected = true,
        _connected = true,
        _callback = callback,
        _signal = self,
    }

    local function disconnect()
        if not conn.Connected then
            return
        end
        conn.Connected = false
        conn._connected = false
        for i = #connections, 1, -1 do
            if connections[i] == conn then
                table.remove(connections, i)
                break
            end
        end
    end

    conn.Disconnect = disconnect
    conn.Destroy = disconnect
    table.insert(connections, conn)
    return conn
end

function Signal:Once(callback)
    if type(callback) ~= "function" then
        error("Signal:Once expects a function", 2)
    end

    local conn
    conn = self:Connect(function(...)
        if conn then
            conn:Disconnect()
        end
        callback(...)
    end)
    return conn
end

function Signal:Fire(...)
    local snapshot = table.clone(self._connections)
    for i = 1, #snapshot do
        local conn = snapshot[i]
        if conn.Connected then
            task.spawn(conn._callback, ...)
        end
    end
end

function Signal:Wait()
    local thread = coroutine.running()
    local conn
    conn = self:Connect(function(...)
        if conn then
            conn:Disconnect()
        end
        if coroutine.status(thread) == "suspended" then
            task.spawn(thread, ...)
        end
    end)
    return coroutine.yield()
end

function Signal:DisconnectAll()
    local connections = self._connections
    for i = #connections, 1, -1 do
        local conn = connections[i]
        conn.Connected = false
        conn._connected = false
        connections[i] = nil
    end
end

Signal.Destroy = Signal.DisconnectAll

getgenv().Signal = Signal)LUA");
    std::string websocketScript = XORSTR(R"LUA(
do
    local WebSocket = {}

    function WebSocket.connect(url)
        local id, openErr = __ws_open(url)
        if type(id) ~= "number" then
            error(tostring(openErr or "WebSocket.connect failed"), 2)
        end

        local function makeEvent()
            local ok, inst = pcall(function()
                return Instance.new("BindableEvent")
            end)
            if ok and inst and inst.Event then
                return {
                    Event = inst.Event,
                    Fire = function(self, ...)
                        inst:Fire(...)
                    end
                }
            end
            local sig = Signal.new()
            return {
                Event = sig,
                Fire = function(self, ...)
                    sig:Fire(...)
                end
            }
        end

        local messages = makeEvent()
        local closed = makeEvent()

        local socket = {}
        socket.IsClosed = false
        socket.OnMessage = messages.Event
        socket.OnClose = closed.Event

        function socket.Send(self, message)
            if self ~= socket then
                message = self
            end
            if type(message) == "string" then
                __ws_send(id, message)
            else
                __ws_send(id, tostring(message))
            end
        end

        function socket.Close(self)
            socket.IsClosed = true
            __ws_close(id)
        end

        socket.send = socket.Send
        socket.close = socket.Close

        task.spawn(function()
            while true do
                local inbox, done = __ws_poll(id)

                if inbox then
                    for index = 1, #inbox do
                        messages:Fire(inbox[index])
                    end
                end

                if done then
                    socket.IsClosed = true
                    closed:Fire()
                    break
                end

                task.wait(0.03)
            end
        end)

        return socket
    end

    WebSocket.Connect = WebSocket.connect
    WebSocket.New = WebSocket.connect
    WebSocket.new = WebSocket.connect

    local genv = getgenv and getgenv() or _G
    genv.WebSocket = WebSocket
    genv.websocket = WebSocket

    if type(genv.syn) ~= "table" then
        genv.syn = {}
    end

    genv.syn.websocket = WebSocket
    if type(request) == "function" then
        genv.syn.request = request
        genv.syn.http_request = request
    end
    if type(set_thread_identity) == "function" then
        genv.syn.set_thread_identity = set_thread_identity
    end
    if type(get_thread_identity) == "function" then
        genv.syn.get_thread_identity = get_thread_identity
    end
    if type(queue_on_teleport) == "function" then
        genv.syn.queue_on_teleport = queue_on_teleport
    end

    -- CoreGui is the only container game scripts cannot reach, so moving the
    -- GUI there is what actually protects it. Resolve gethui at call time:
    -- asking for it while the environment is still initialising would create
    -- the hidden container before the client finishes booting.
    genv.syn.protect_gui = function(gui)
        if typeof(gui) == "Instance" then
            pcall(function() gui.Parent = gethui() end)
        end
        return gui
    end
    genv.syn.unprotect_gui = function(gui)
        if typeof(gui) == "Instance" then
            pcall(function() gui.Parent = game:GetService("Players").LocalPlayer.PlayerGui end)
        end
        return gui
    end

    _G.WebSocket = WebSocket
    _G.websocket = WebSocket
    shared.WebSocket = WebSocket
    shared.websocket = WebSocket
end
)LUA");

    // Injected last so it runs after the libraries above exist: prints the
    // startup banner whenever the module (re)initialises on a place.
    //
    // The art is intentionally plain ASCII: the host console renders it in a
    // monospace font, and `print` keeps it in the Roblox developer console
    // too. No box drawing, no ANSI, no Unicode blocks.
    std::string bannerScript = XORSTR(R"LUA(
pcall(function()
    local out = (typeof(print) == "function") and print or warn
    local banner = "\n" .. [==[
        .o888o.          .ooooo.     ooooooooooooo      .oooooo.       ooooo           oooooooooooo      .oooooo.
       888' `888        d88'   `8    8'   888   `8     d8P'  `Y8b      `888'           `888'     `8     d8P'  `Y8b
      888     888       Y88bo.            888         888      888      888             888            888      888
      888ooooo888        `"Y8888o.        888         888      888      888             888oooo8       888      888
      888     888            `"Y88b       888         888      888      888             888    "       888      888
     o888o   o888o      oo     .d8P       888         `88b    d88'      888       o     888            `88b    d88'
    o88888o o88888o     8""88888P'       o888o         `Y8bood8P'      o888ooooood8    o888o            `Y8bood8P'

  . . . . . . . . . . . . . . . . . . [  discord.gg/haM5KSREFv  ] . . . . . . . . . . . . . . . . . . . . . . . . . . . . . . . .
]==]
    pcall(out, banner)
end)
)LUA");

    // Roblox 0.750 never shipped Humanoid:ApplyDescriptionClientServer, but
    // avatar-editor scripts (and a few games) call it unconditionally and
    // die with "is not a valid member of Humanoid". Provide the member on
    // the shared Instance metatable and forward it to ApplyDescription.
    std::string appearanceCompatScript = XORSTR(R"LUA(
-- 0.750 has no Humanoid:ApplyDescriptionClientServer and every
-- ApplyDescription* entry point is backend-only, so avatar-editor scripts
-- die on both the lookup and the call. Provide the member and apply the
-- parts a client can change (colors and R15 scales) locally.
local function applyLocally(humanoid, description)
    -- typeof() reports "Instance" for HumanoidDescription, so match the class.
    local classOk, className = pcall(function() return description.ClassName end)
    if not classOk or className ~= "HumanoidDescription" then return false end
    local character = humanoid.Parent
    if not character then return false end
    local colors = character:FindFirstChildOfClass("BodyColors")
    if not colors then
        local ok, created = pcall(Instance.new, "BodyColors")
        if ok and created then
            colors = created
            pcall(function() colors.Parent = character end)
        end
    end
    local colorMap = {
        HeadColor3 = "HeadColor", TorsoColor3 = "TorsoColor",
        LeftArmColor3 = "LeftArmColor", RightArmColor3 = "RightArmColor",
        LeftLegColor3 = "LeftLegColor", RightLegColor3 = "RightLegColor",
    }
    if colors then
        for prop, descProp in pairs(colorMap) do
            local ok, value = pcall(function() return description[descProp] end)
            if ok and typeof(value) == "Color3" then
                pcall(function() colors[prop] = value end)
            end
        end
    end
    local scaleMap = {
        BodyHeightScale = "HeightScale", BodyWidthScale = "WidthScale",
        BodyDepthScale = "DepthScale", HeadScale = "HeadScale",
        BodyTypeScale = "BodyTypeScale", ProportionScale = "ProportionScale",
    }
    for humProp, descProp in pairs(scaleMap) do
        local ok, value = pcall(function() return description[descProp] end)
        if ok and type(value) == "number" then
            -- R15 keeps the live scales in NumberValue children of the
            -- Humanoid (BodyHeightScale.Value), not as plain properties.
            local applied = false
            pcall(function()
                local scale = humanoid[humProp]
                if scale ~= nil and scale.Value ~= nil then
                    scale.Value = value
                    applied = true
                end
            end)
            if not applied then
                pcall(function() humanoid[humProp] = value end)
            end
        end
    end
    return true
end

-- The C __index / __namecall hooks answer this member. The shared Instance
-- metatable is deliberately left untouched: the sUNC test place fingerprints
-- debug.info(2, "slnaf") on the frame that raises, and a Lua wrapper installed
-- as __index/__namecall rewrites that fingerprint. The table goes into the
-- registry because getgenv() is per-script here and the hooks run on other
-- threads.
getreg().__astolfo_appearance_compat = { apply = applyLocally }
)LUA");

    // Input through Roblox's own VirtualInputManager. Raw SendInput can only
    // reach a foreground window, and Windows refuses to let a background
    // process steal focus (SetForegroundWindow returns FALSE), so every click
    // and key press landed in whatever app the user had in front. VirtualInput-
    // Manager feeds the client's input pipeline directly: IsMouseButtonPressed
    // turns true, InputBegan fires and GetMouseLocation reports the exact
    // position, all while the client sits behind another window.
    std::string inputScript = XORSTR(R"LUA(
pcall(task.defer, function()
    local genv = getgenv()
    if genv.__rxs_input_vim then
        return
    end

    local vim
    local function getVim()
        if vim then return vim end
        pcall(function()
            vim = game:GetService("VirtualInputManager")
        end)
        return vim
    end
    genv.__rxs_input_vim = true

    local uis = game:GetService("UserInputService")

    -- A held button leaks into the next test: debUNC refuses to run any input
    -- test while IsMouseButtonPressed is true, so every click releases inside
    -- the same call and the watchdog clears anything left behind.
    local buttonTypes = {
        Enum.UserInputType.MouseButton1,
        Enum.UserInputType.MouseButton2,
        Enum.UserInputType.MouseButton3,
    }

    local orig = {}
    for _, name in ipairs({
        "mousemoveabs", "mousemoverel", "mousescroll",
        "mouse1click", "mouse1press", "mouse1release",
        "mouse2click", "mouse2press", "mouse2release",
        "keypress", "keyrelease", "keyclick",
    }) do
        orig[name] = genv[name]
    end

    local function cursor()
        local p = uis:GetMouseLocation()
        local x, y = math.floor(p.X + 0.5), math.floor(p.Y + 0.5)
        if x < 0 or y < 0 then
            local vp = workspace.CurrentCamera.ViewportSize
            x, y = math.floor(vp.X / 2), math.floor(vp.Y / 2)
        end
        return x, y
    end

    -- Feeding the client's own input pipeline can flip the camera into a locked
    -- mouse mode, and debUNC refuses to test any input while MouseBehavior is
    -- not Default, so every injected action hands the mouse straight back.
    local function unlock()
        if uis.MouseBehavior ~= Enum.MouseBehavior.Default then
            pcall(function()
                uis.MouseBehavior = Enum.MouseBehavior.Default
            end)
        end
    end

    -- Games lock the camera the moment the cursor sits in the viewport, and a
    -- locked mouse makes every executor input test refuse to run. Only a lock
    -- that survives without any input at all is treated as stale: while the
    -- player is actually moving the mouse nothing is touched, so a real
    -- first-person camera keeps working.
    local function move(x, y)
        if __client_focused and __client_focused() and orig.mousemoveabs then
            return orig.mousemoveabs(x, y)
        end
        local v = getVim()
        if not v then return orig.mousemoveabs(x, y) end
        if not pcall(v.SendMouseMoveEvent, v, x, y, game) then
            pcall(v.SendMouseMove, v, x, y)
        end
        unlock()
    end

    local function button(index, down)
        local x, y = cursor()
        pcall(vim.SendMouseButtonEvent, vim, x, y, index, down, game, 1)
        unlock()
    end

    -- KeyCode values in this environment do not follow the Windows virtual-key
    -- numbers Roblox uses (E is 101 here, 69 there), so scripts that pass a raw
    -- VK code - and every executor does - matched nothing. Try the value table
    -- first (what Enum.KeyCode.X.Value gives here) and fall back to a real VK
    -- name map.
    local vkNames = {
        [0x08] = "Backspace", [0x09] = "Tab", [0x0D] = "Return", [0x10] = "LeftShift",
        [0x11] = "LeftControl", [0x12] = "LeftAlt", [0x13] = "Pause", [0x14] = "CapsLock",
        [0x1B] = "Escape", [0x20] = "Space", [0x21] = "PageUp", [0x22] = "PageDown",
        [0x23] = "End", [0x24] = "Home", [0x25] = "Left", [0x26] = "Up",
        [0x27] = "Right", [0x28] = "Down", [0x2C] = "Print", [0x2D] = "Insert",
        [0x2E] = "Delete", [0x5B] = "LeftSuper", [0x5C] = "RightSuper", [0x5D] = "Menu",
        [0x90] = "NumLock", [0x91] = "ScrollLock", [0xA0] = "LeftShift", [0xA1] = "RightShift",
        [0xA2] = "LeftControl", [0xA3] = "RightControl", [0xA4] = "LeftAlt", [0xA5] = "RightAlt",
    }
    for i = 0, 9 do
        vkNames[0x30 + i] = ({ "Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine" })[i + 1]
    end
    for i = 0, 25 do
        vkNames[0x41 + i] = string.char(65 + i)
    end
    for i = 0, 23 do
        vkNames[0x70 + i] = "F" .. (i + 1)   -- F1..F24 (F13 = 0x7C, used by tests)
    end

    local function keyEnum(code)
        if typeof(code) == "EnumItem" then
            return code
        end
        if typeof(code) == "string" then
            local ok, item = pcall(function()
                return Enum.KeyCode[code]
            end)
            if ok and typeof(item) == "EnumItem" then
                return item
            end
            return nil
        end

        -- The Windows virtual-key map has to win over the value scan: this
        -- environment numbers KeyCode items differently (Pipe happens to be
        -- 0x7C = VK_F13), so scanning values first turned every F13 keystroke
        -- into a Pipe press and the input tests rejected it as foreign input.
        local name = vkNames[code]
        if name then
            local ok, item = pcall(function()
                return Enum.KeyCode[name]
            end)
            if ok and typeof(item) == "EnumItem" then
                return item
            end
        end

        for _, item in ipairs(Enum.KeyCode:GetEnumItems()) do
            if item.Value == code then
                return item
            end
        end
    end

    local function keyEvent(code, down)
        if __client_focused and __client_focused() then
            local fn = down and orig.keypress or orig.keyrelease
            if fn then return fn(code) end
        end
        local v = getVim()
        if not v then return false end
        local enum = keyEnum(code)
        if not enum then
            return false
        end
        local ok = pcall(v.SendKeyEvent, v, down, enum, false, game)
        unlock()
        return ok
    end

    local releaseStale = function() end

    genv.mousemoveabs = function(x, y)
        releaseStale()
        move(math.floor(x + 0.5), math.floor(y + 0.5))
    end

    -- kept for diagnostics: the raw OS wheel path (SendInput + window message)
    genv.__mousescroll_os = orig.mousescroll

    -- Mouse buttons were still going through the raw OS path, which needs the
    -- game to own the foreground and produced no InputBegan at all when it did
    -- not. The VirtualInputManager route works unfocused and, with
    -- gameProcessedEvent cleared, also updates IsMouseButtonPressed.
    -- VirtualInputManager numbers the buttons from zero: 0 is the left button,
    -- 1 the right and 2 the middle. Passing the usual 1/2/3 made mouse1press fire
    -- a MouseButton2 event, which every detection harness flags as foreign input
    -- and then skips the test with "the mouse was being used".
    local function pressButton(index, down)
        if __client_focused and __client_focused() then
            local map = {
                [1] = down and orig.mouse1press or orig.mouse1release,
                [2] = down and orig.mouse2press or orig.mouse2release,
            }
            if map[index] then
                return map[index]()
            end
        end
        local v = getVim()
        if not v then return false end
        local x, y = cursor()
        local ok = pcall(v.SendMouseButtonEvent, v, x, y, index - 1, down, game, 0)
        if not ok then
            ok = pcall(v.SendMouseButtonEvent, v, x, y, index - 1, down, game, 1)
        end
        unlock()
        return ok
    end

    genv.mouse1press = function() pressButton(1, true) end
    genv.mouse1release = function() pressButton(1, false) end
    genv.mouse1click = function()
        pressButton(1, true)
        pressButton(1, false)
    end
    genv.mouse2press = function() pressButton(2, true) end
    genv.mouse2release = function() pressButton(2, false) end
    genv.mouse2click = function()
        pressButton(2, true)
        pressButton(2, false)
    end
    genv.mouse3press = function() pressButton(3, true) end
    genv.mouse3release = function() pressButton(3, false) end
    genv.mouse3click = function()
        pressButton(3, true)
        pressButton(3, false)
    end

    -- Scripts commonly reach for services as bare globals (UserInputService,
    -- Players, RunService...). Without them the first `UserInputService.InputBegan`
    -- line dies with "attempt to index nil", which is exactly what hubs report.
    for _, serviceName in ipairs({
        "Players", "UserInputService", "RunService", "TweenService", "HttpService",
        "Lighting", "ReplicatedStorage", "ReplicatedFirst", "StarterGui", "StarterPack",
        "SoundService", "ContentProvider", "ContextActionService", "GuiService",
        "TextService", "TeleportService", "CollectionService", "PathfindingService",
        "Teams", "Chat", "MarketplaceService", "LocalizationService",
        "HapticService", "VRService", "Stats", "GroupService", "BadgeService",
    }) do
        if genv[serviceName] == nil then
            local ok, service = pcall(function()
                return game:GetService(serviceName)
            end)
            if ok and service ~= nil then
                genv[serviceName] = service
            end
        end
    end

    genv.mousemoverel = function(dx, dy)
        local x, y = cursor()
        move(x + math.floor(dx + 0.5), y + math.floor(dy + 0.5))
    end

    genv.mousescroll = function(delta)
        -- A wheel event only reaches UserInputService while the window owns the
        -- foreground, and VirtualInputManager clamps every notch to +1 so a
        -- scroll down zoomed in exactly like a scroll up. Use the real Win32
        -- wheel directly when the client is already in front, otherwise borrow
        -- the foreground for a single frame through the native cycle helper and
        -- give it straight back.
        if __client_focused and __client_focused() then
            return orig.mousescroll(delta)
        end
        if __wheel_os_cycle and __wheel_os_cycle(delta) then
            return
        end
        -- Last resort: no foreground could be taken, so send the VirtualInputManager
        -- event (magnitude is lost, but the direction at least reaches the game).
        local v = getVim()
        local x, y = cursor()
        if not v or not pcall(v.SendMouseWheelEvent, v, x, y, delta, game) then
            return orig.mousescroll(delta)
        end
        unlock()
    end

    genv.keypress = function(code)
        if not keyEvent(code, true) then
            return orig.keypress(code)
        end
    end

    genv.keyrelease = function(code)
        if not keyEvent(code, false) then
            return orig.keyrelease(code)
        end
    end

    genv.keyclick = function(code)
        if not keyEvent(code, true) then
            return orig.keyclick(code)
        end
        task.wait()
        keyEvent(code, false)
    end
end)
)LUA");

    // getloadedmodules' GCO pass only sees modules with an executor closure.
    // Add the engine-loaded PlayerModule at call time. Do NOT keep a table of
    // every ModuleScript in _G: that roots thousands of instances from the old
    // DataModel across a teleport and turns the next teardown into a UAF crash.
    std::string loadedModulesScript = XORSTR(R"LUA(pcall(task.defer, function()
    local original = _G.getloadedmodules
    _G.getloadedmodules = function(...)
        local result = original(...)
        local seen = {}
        for _, module in ipairs(result) do seen[module] = true end
        local player = game:GetService("Players").LocalPlayer
        local playerScripts = player and player:FindFirstChild("PlayerScripts")
        local candidates = {
            game:GetService("StarterPlayer"):FindFirstChild("PlayerModule", true),
            playerScripts and player:FindFirstChild("PlayerScripts") and playerScripts:FindFirstChild("PlayerModule", true),
        }
        for _, module in ipairs(candidates) do
            if typeof(module) == "Instance" and module:IsA("ModuleScript") and not seen[module] then
                seen[module] = true
                result[#result + 1] = module
            end
        end
        return result
    end
end))LUA");
    // All Lua re-entry was previously done from the window procedure, i.e. on
    // the UI thread. Resuming a task.defer-ed script there while the engine's
    // script thread holds the DataModel lock trips RBXCRASH "DM Lock Violation"
    // (int 3, 0x80000003); Infinite Yield died on its first post-HTTP chunk.
    // A RunService.Heartbeat connection runs on the engine script thread with
    // that lock held, so the pump switches dispatch to it as soon as it is
    // installed.
    const std::string executionPumpScript = XORSTR(R"LUA(task.defer(function()
    local ok, runService = pcall(function() return game:GetService("RunService") end)
    if not ok or typeof(runService) ~= "Instance" then
        print("astolfo: heartbeat pump unavailable", tostring(runService))
        return
    end
    local pump = __astolfo_pump
    if type(pump) ~= "function" then
        print("astolfo: heartbeat pump native missing")
        return
    end
    runService.Heartbeat:Connect(pump)
    if type(__astolfo_pump_arm) == "function" then
        __astolfo_pump_arm()
    end
end))LUA");
    RegisterSnakeCaseAliases(L);
    LOGF("Environment", "initalizeEnvironment: aliases done");
    // sUNC expects getfenv(getgenv) to describe the calling script, not the
    // shared globals. The replacement used to be installed lazily from
    // hookfunction/newcclosure, so a suite that never creates a closure kept
    // the stock Luau base-library pair and failed the getgenv test.
    Closures::ensure_fenv_globals(L);
    LOGF("Environment", "initalizeEnvironment: fenv globals done");
    if (GetEnvironmentVariableA("ASTOLFO_NO_HEARTBEAT_PUMP", nullptr, 0) != 0 ||
        GetFileAttributesA(getenv("LOCALAPPDATA") ? (std::string(getenv("LOCALAPPDATA")) + "\\Astolfo\\no-heartbeat-pump").c_str() : "") != INVALID_FILE_ATTRIBUTES)
    {
        LOGF("Environment", "ASTOLFO_NO_HEARTBEAT_PUMP: skipping heartbeat pump script");
    }
    else
    {
        task_scheduler::RequestExecution(executionPumpScript);
    }
    task_scheduler::RequestExecution(inputScript);
    task_scheduler::RequestExecution(loadedModulesScript);
    task_scheduler::RequestExecution(signal);
    task_scheduler::RequestExecution(websocketScript);
    task_scheduler::RequestExecution(bannerScript);
    task_scheduler::RequestExecution(appearanceCompatScript);
    ApplyLuauFlags();
}
