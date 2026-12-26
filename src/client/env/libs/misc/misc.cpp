#include "client/env/libs/misc/misc.hpp"
#include "client/env/libs/misc/saveinstance_serializer.hpp"

#include "client/env/env.hpp"
#include "client/env/libs/closures/closures.hpp"
#include "client/env/libs/http/http.hpp"
#include "client/env/libs/script/script.hpp"
#include "client/env/yielding/yielding.hpp"
#include "core/diagnostics/log.hpp"
#include "core/execution/execution.hpp"
#include "core/globals.hpp"
#include "core/scheduler/scheduler.hpp"
#include "utils/utils.hpp"

#include <Windows.h>
#include <TlHelp32.h>

#include <cpr/cpr.h>
#include <lgc.h>
#include <lmem.h>
#include <lstate.h>
#include <ltable.h>
#include <lualib.h>
#include <nlohmann/json.hpp>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Miscellaneous
{

// Tovek local decompiler client
namespace Tovek
{
// Names a scanner would grep for are decrypted on demand instead of
// sitting in the image as plain UTF-16 literals.
static const wchar_t* ExeName()
{
    return XORWSTR_STATIC(L"decompiler.exe");
}
static const wchar_t* ManifestName()
{
    return XORWSTR_STATIC(L"decompiler.sha256");
}
static const wchar_t* AstolfoFolder()
{
    return XORWSTR_STATIC(L"Astolfo");
}
static const wchar_t* LocalAppDataVar()
{
    return XORWSTR_STATIC(L"LOCALAPPDATA");
}

static std::mutex LaunchMutex;
static bool Launched = false;
static HANDLE ServerProcess = nullptr;
static DWORD ServerPid = 0;

static std::wstring ModuleDirectory()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&ModuleDirectory), &module))
        return {};
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return {};
    std::wstring full(path, length);
    const size_t slash = full.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    return full.substr(0, slash);
}
std::wstring DecompilerPath()
{
    static const std::wstring cached = []() -> std::wstring
    {
        const std::wstring directory = ModuleDirectory();
        if (!directory.empty())
        {
            const std::wstring candidate = directory + L"\\" + ExeName();
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES)
                return candidate;
        }
        // The host keeps a verified copy in LOCALAPPDATA so the decompiler can
        // be updated without touching the Roblox version folder.
        wchar_t appdata[MAX_PATH] = {};
        if (GetEnvironmentVariableW(LocalAppDataVar(), appdata, MAX_PATH) && appdata[0] != L'\0')
        {
            const std::wstring candidate = std::wstring(appdata) + L"\\" + AstolfoFolder() + L"\\" + ExeName();
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES)
                return candidate;
        }
        wchar_t executable[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
        if (length > 0 && length < MAX_PATH)
        {
            std::wstring full(executable, length);
            const size_t slash = full.find_last_of(L"\\/");
            if (slash != std::wstring::npos)
            {
                const std::wstring candidate = full.substr(0, slash) + L"\\" + ExeName();
                if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES)
                    return candidate;
            }
        }
        return {};
    }();
    return cached;
}

// SHA-256 of a file, lowercase hex ("" on failure).
static std::string Sha256FileHex(const std::wstring& path)
{
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream)
        return {};

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD hashLength = 0;
    DWORD done = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
        return {};

    std::string result;
    if (BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLength), sizeof(hashLength),
                          &done, 0) == 0 &&
        hashLength == 32 && BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0)
    {
        std::array<char, 1 << 16> buffer{};
        while (stream)
        {
            stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const std::streamsize count = stream.gcount();
            if (count > 0 &&
                BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), static_cast<ULONG>(count), 0) != 0)
            {
                BCryptDestroyHash(hash);
                BCryptCloseAlgorithmProvider(algorithm, 0);
                return {};
            }
        }

        std::array<unsigned char, 32> digest{};
        if (BCryptFinishHash(hash, digest.data(), hashLength, 0) == 0)
        {
            static constexpr char kHex[] = "0123456789abcdef";
            result.reserve(64);
            for (unsigned char byte : digest)
            {
                result.push_back(kHex[(byte >> 4) & 0xF]);
                result.push_back(kHex[byte & 0xF]);
            }
        }
        BCryptDestroyHash(hash);
    }

    BCryptCloseAlgorithmProvider(algorithm, 0);
    return result;
}

// Optional sidecar next to decompiler.exe (or in %LOCALAPPDATA%\Astolfo):
// "<sha256>  decompiler.exe". When present, a swapped executable is refused
// before CreateProcessW runs it.
static bool VerifyDecompiler(const std::wstring& exePath, std::wstring& error)
{
    std::vector<std::wstring> manifests;
    const size_t slash = exePath.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        manifests.push_back(exePath.substr(0, slash) + L"\\" + ManifestName());
    wchar_t appdata[MAX_PATH]{};
    if (GetEnvironmentVariableW(LocalAppDataVar(), appdata, MAX_PATH) && appdata[0] != L'\0')
        manifests.push_back(std::wstring(appdata) + L"\\" + AstolfoFolder() + L"\\" + ManifestName());

    std::wstring manifest;
    for (const std::wstring& candidate : manifests)
    {
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            manifest = candidate;
            break;
        }
    }
    if (manifest.empty())
        return true; // older packages do not ship a manifest yet

    std::ifstream stream(std::filesystem::path(manifest), std::ios::binary);
    std::string expected;
    if (stream)
        stream >> expected;
    std::transform(expected.begin(), expected.end(), expected.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (expected.size() != 64 ||
        !std::all_of(expected.begin(), expected.end(), [](unsigned char c) { return std::isxdigit(c) != 0; }))
    {
        error = L"The integrity manifest is malformed";
        return false;
    }

    const std::string actual = Sha256FileHex(exePath);
    if (actual.empty())
    {
        error = L"could not hash decompiler.exe";
        return false;
    }
    if (actual != expected)
    {
        error = L"decompiler.exe failed the SHA-256 integrity check";
        return false;
    }
    return true;
}
bool LaunchServer(std::wstring& error)
{
    const std::lock_guard<std::mutex> lock(LaunchMutex);
    const std::wstring path = DecompilerPath();
    if (path.empty())
    {
        error = L"decompiler.exe not found next to Astolfo Module.dll";
        return false;
    }
    if (!VerifyDecompiler(path, error))
    {
        LOGF("Decompiler", "integrity check failed: %ls", error.c_str());
        return false;
    }
    if (Launched)
        return true;
    std::wstring command = L"\"" + path + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process{};
    const BOOL ok = CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup, &process);
    if (!ok)
    {
        error = L"CreateProcessW failed (" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    CloseHandle(process.hThread);
    // Keep the process handle: a server that hangs mid-decompile has to be
    // replaced, and terminating our own child is the only clean way to do it.
    ServerProcess = process.hProcess;
    ServerPid = process.dwProcessId;
    Launched = true;
    return true;
}

// Any HTTP answer means the server is alive; only a transport failure
// (status 0) says it is down or wedged.
static bool Healthy(int timeoutMs)
{
    cpr::Response probe = cpr::Get(cpr::Url{ModuleInfo::DecompilerProbeUrl}, cpr::Timeout{timeoutMs});
    return probe.status_code != 0;
}

static void KillTrackedServer()
{
    if (ServerProcess != nullptr)
    {
        DWORD code = 0;
        if (GetExitCodeProcess(ServerProcess, &code) && code == STILL_ACTIVE)
            TerminateProcess(ServerProcess, 0);
        WaitForSingleObject(ServerProcess, 1500);
        CloseHandle(ServerProcess);
        ServerProcess = nullptr;
    }
    ServerPid = 0;
    Launched = false;
}

// A previous module instance can leave its decompiler.exe behind. That process
// keeps port 3000 and answers just enough to look alive, so every request
// stalls until its timeout. Kill only copies of *our* decompiler.exe.
static void KillStaleServers()
{
    const std::wstring expected = DecompilerPath();
    if (expected.empty())
        return;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
    {
        if (_wcsicmp(entry.szExeFile, ExeName()) != 0)
            continue;
        if (entry.th32ProcessID == ServerPid || entry.th32ProcessID == GetCurrentProcessId())
            continue;

        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, entry.th32ProcessID);
        if (process == nullptr)
            continue;
        wchar_t image[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(process, 0, image, &size) && _wcsicmp(image, expected.c_str()) == 0)
            TerminateProcess(process, 0);
        CloseHandle(process);
    }
    CloseHandle(snapshot);
}

// Returns true when 127.0.0.1:3000 answers within startupBudgetMs, spawning a
// fresh server if the current one is missing or wedged.
static bool EnsureServer()
{
    if (Healthy(300))
        return true;

    KillTrackedServer();
    KillStaleServers();

    std::wstring error;
    if (!LaunchServer(error))
        return false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kStartupBudgetMs);
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (Healthy(250))
            return true;
        Sleep(100);
    }
    return false;
}
static int RetryAfterSeconds(const cpr::Header& header, int fallback)
{
    const auto it = header.find("Retry-After");
    if (it == header.end())
        return fallback;
    char* end = nullptr;
    const long value = std::strtol(it->second.c_str(), &end, 10);
    if (end == it->second.c_str() || value <= 0)
        return fallback;
    return static_cast<int>(value > 30 ? 30 : value);
}

// One round-trip against the local server. `deadline` is shared by every
// request of a single decompile() call so the retry loop cannot outlive it.
// status: HTTP status, 0 = never reached, -1 = decompiler.exe unusable.
static std::string Send(const std::string& payload, const std::string& scriptName, unsigned encodeKey,
                        std::chrono::steady_clock::time_point deadline, int& status)
{
    status = 0;
    cpr::Header header{
        {"Content-Type", "application/octet-stream"},
        {"X-Encode-Key", std::to_string(encodeKey)},
    };
    if (!scriptName.empty())
        header["X-Script-Name"] = scriptName;
    if (DecompilerPath().empty())
    {
        status = -1;
        return "decompiler.exe not found next to Astolfo Module.dll";
    }

    bool recovered = false;
    while (true)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            status = 0;
            return "-- local decompiler (127.0.0.1:3000) did not answer in time";
        }

        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const auto budget = static_cast<long>(std::min<long long>(left, kRequestTimeoutMs));
        cpr::Response response =
            cpr::Post(cpr::Url{kRawUrl}, header, cpr::Body{payload}, cpr::Timeout{budget});

        // 0 = libcurl never got a response: the server is down, starting up,
        // or wedged. One respawn per request is enough; after that we just
        // wait for the shared deadline to run out.
        if (response.status_code == 0)
        {
            if (!recovered)
            {
                recovered = true;
                if (!EnsureServer())
                {
                    status = -1;
                    return "-- decompiler.exe did not start (127.0.0.1:3000 is silent)";
                }
            }
            Sleep(30);
            continue;
        }

        if (response.status_code == 503)
        {
            if (std::chrono::steady_clock::now() >= deadline)
            {
                status = 503;
                return response.text;
            }
            Sleep(static_cast<DWORD>(RetryAfterSeconds(response.header, 1)) * 1000);
            continue;
        }
        status = response.status_code;
        return response.text;
    }
}

std::string Request(const std::string& bytecode, const std::string& scriptName, int& status)
{
    status = 0;
    if (bytecode.empty())
    {
        status = -1;
        return "empty bytecode";
    }

    if (DecompilerPath().empty())
    {
        status = -1;
        return "decompiler.exe not found next to Astolfo Module.dll";
    }

    if (!EnsureServer())
    {
        status = -1;
        return "-- decompiler.exe did not start (127.0.0.1:3000 is silent)";
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kTotalDeadlineSeconds);
    std::string result;
    int finalStatus = 0;
    bool done = false;

    // First "this isn't parseable Luau bytecode" answer. Kept so a
    // completely hopeless upload still reports why it was rejected.
    std::string shapeError;
    int shapeErrorStatus = 0;
    auto tryVariant = [&](const std::string& payload, unsigned encodeKey)
    {
        if (done || std::chrono::steady_clock::now() >= deadline)
            return;
        int attemptStatus = 0;
        std::string body = Send(payload, scriptName, encodeKey, deadline, attemptStatus);
        if (attemptStatus == 200)
        {
            done = true;
            finalStatus = 200;
            result = std::move(body);
            return;
        }

        // Wrong header/key shape: the bytes themselves are still worth
        // re-sending as other plausible readings of the same script.
        if (attemptStatus == 400 && body.find("deserialize") != std::string::npos)
        {
            if (shapeError.empty())
            {
                shapeError = std::move(body);
                shapeErrorStatus = attemptStatus;
            }
            return;
        }

        // Anything else (transport failure, 500, unsupported version) means
        // this upload is not going to parse; keep the answer for the caller.
        done = true;
        finalStatus = attemptStatus;
        result = std::move(body);
    };

    // 1. as stored by Roblox (opcode-encoded, key 203), then plain.
    tryVariant(bytecode, kEncodeKey);
    tryVariant(bytecode, 1);

    // 2. Byte 0 of a fetched script gets rewritten to the executor's
    // compiler version before it ever reaches us, which desyncs a
    // v10-v14 chunk. Restoring it is a one-byte fix, so sweep every
    // version the server understands until one parses.
    if (!done && !shapeError.empty())
    {
        const unsigned char original = static_cast<unsigned char>(bytecode[0]);
        for (const unsigned encodeKey : {kEncodeKey, 1u})
        {
            for (unsigned char version = kMinVersion; version <= kMaxVersion; ++version)
            {
                if (version == original)
                    continue;
                std::string fixed = bytecode;
                fixed[0] = static_cast<char>(version);
                tryVariant(fixed, encodeKey);
                if (done || std::chrono::steady_clock::now() >= deadline)
                    break;
            }
            if (done || std::chrono::steady_clock::now() >= deadline)
                break;
        }
    }
    if (!done)
    {
        finalStatus = shapeErrorStatus != 0 ? shapeErrorStatus : 0;
        result = shapeError.empty()
            ? std::string("-- local decompiler (127.0.0.1:3000) did not answer in time")
            : std::move(shapeError);
    }
    status = finalStatus;
    return result;
}

} // namespace Tovek

// Existing functions
int SetIdentity(lua_State* L)
{
    lua_normalisestack(L, 1);
    if (lua_type(L, 1) != LUA_TNUMBER)
        luaL_typeerrorL(L, 1, lua_typename(L, LUA_TNUMBER));
    int identity = (int)lua_tointeger(L, 1);
    task_scheduler::SetThreadCapabilities(L, identity, identity == 8 ? MaxCapabilities : identity);
    return 0;
}
int setthreadidentity(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TNUMBER);
    int identity = (int)lua_tointeger(L, 1);
    if (!L->userdata)
        return 0;
    uint64_t caps = 0xFFFFFFFFFFFFFF00 | Roblox::GetCapabilities(&identity);
    if (identity >= 7)
    {
        caps = MaxCapabilities;
    }
    L->userdata->Identity = identity;
    L->userdata->Capabilities = caps;

    // Myriad calls setthreadidentity from spawned/deferred threads and with
    // extreme values. The TLS identity pointer can be null there; calling
    // the engine getter with null faults the client. Skip the engine write
    // The engine exposes the identity block through a global TLS pointer
    // that is temporarily null on newly spawned threads. Cache the last
    // valid address so identity changes still reach the engine on those
    // threads instead of silently regressing to identity 2.
    static uintptr_t cachedIdentityData = 0;
    uintptr_t identityData = *reinterpret_cast<uintptr_t*>(Offsets::RobloxThread::IdentityPtr);
    if (!identityData)
        identityData = cachedIdentityData;
    if (!identityData)
        return 0;
    cachedIdentityData = identityData;
    const uintptr_t identity_ptr = Roblox::GetIdentityStruct(identityData);
    if (identity_ptr)
        Roblox::WriteIdentityStructState(identity_ptr, identity, caps);
    return 0;
}
int getthreadidentity(lua_State* L)
{
    if (!L->userdata)
    {
        lua_pushinteger(L, 0);
        return 1;
    }
    lua_pushinteger(L, L->userdata->Identity);
    return 1;
}
static int g_genvProxyRef = LUA_NOREF;
static global_State* g_genvProxyGlobal = nullptr;
static LuaTable* g_genvProxyGt = nullptr;

int getgenv(lua_State* L)
{
    lua_State* Owner = Shared::ExploitThread;
    if (Owner && Owner->gt && Owner->global == L->global)
    {
        if (g_genvProxyGlobal != L->global || g_genvProxyGt != Owner->gt)
        {
            g_genvProxyRef = LUA_NOREF;
            g_genvProxyGlobal = L->global;
            g_genvProxyGt = Owner->gt;
        }

        if (g_genvProxyRef == LUA_NOREF)
        {
            lua_rawcheckstack(L, 6);
            luaC_threadbarrier(L);

            lua_newtable(L);
            const int proxyIdx = lua_gettop(L);

            lua_newtable(L);
            const int mtIdx = lua_gettop(L);

            sethvalue(L, L->top, Owner->gt);
            incr_top(L);
            const int gtIdx = lua_gettop(L);

            lua_pushstring(L, "__index");
            lua_pushvalue(L, gtIdx);
            lua_rawset(L, mtIdx);

            lua_pushstring(L, "__newindex");
            lua_pushvalue(L, gtIdx);
            lua_pushcclosure(
                L,
                [](lua_State* LS) -> int
                {
                    if (lua_type(LS, 2) == LUA_TSTRING && std::strcmp(lua_tostring(LS, 2), "getoriginalenv") == 0)
                        luaL_error(LS, "getoriginalenv is read-only");
                    lua_pushvalue(LS, 2);
                    lua_pushvalue(LS, 3);
                    lua_settable(LS, lua_upvalueindex(1));
                    return 0;
                },
                "genv_proxy_newindex", 1);
            lua_rawset(L, mtIdx);

            lua_pushstring(L, "__iter");
            lua_pushvalue(L, gtIdx);
            lua_pushcclosure(
                L,
                [](lua_State* LS) -> int
                {
                    lua_getglobal(LS, "next");
                    lua_pushvalue(LS, lua_upvalueindex(1));
                    lua_pushnil(LS);
                    return 3;
                },
                "genv_proxy_iter", 1);
            lua_rawset(L, mtIdx);

            lua_pop(L, 1);
            lua_setmetatable(L, proxyIdx);

            g_genvProxyRef = lua_ref(L, -1);
            lua_pop(L, 1);
        }

        lua_getref(L, g_genvProxyRef);
        return 1;
    }

    lua_pushvalue(L, LUA_GLOBALSINDEX);
    return 1;
}
int identifyexecutor(lua_State* L)
{
    lua_pushstring(L, ModuleInfo::ExecutorName);
    lua_pushstring(L, ModuleInfo::Version);
    return 2;
}
int getexecutorname(lua_State* L)
{
    lua_pushstring(L, ModuleInfo::ExecutorName);
    return 1;
}
int GetObjects(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TUSERDATA);
    luaL_checktype(L, 2, LUA_TSTRING);
    lua_getglobal(L, ("game"));
    lua_getfield(L, -1, ("GetService"));
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 2);
        luaL_error(L, ("game:GetService is unavailable"));
        return 0;
    }
    lua_pushvalue(L, -2);
    lua_pushstring(L, ("InsertService"));
    if (lua_pcall(L, 2, 1, 0) != LUA_OK)
    {
        const char* err = lua_tostring(L, -1);
        char message[512];
        strncpy_s(message, err ? err : ("failed to get InsertService"), _TRUNCATE);
        luaL_error(L, ("%s"), message);
        return 0;
    }
    lua_remove(L, -2);
    lua_getfield(L, -1, ("LoadLocalAsset"));
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 2);
        luaL_error(L, ("InsertService:LoadLocalAsset is unavailable"));
        return 0;
    }
    lua_pushvalue(L, -2);
    lua_pushvalue(L, 2);
    if (lua_pcall(L, 2, 1, NULL) != LUA_OK)
    {
        const char* err = lua_tostring(L, -1);
        char message[512];
        strncpy_s(message, err ? err : ("LoadLocalAsset failed"), _TRUNCATE);
        luaL_error(L, ("%s"), message);
        return 0;
    }
    if (lua_type(L, -1) == LUA_TSTRING)
        luaL_error(L, lua_tostring(L, -1));
    lua_createtable(L, 1, NULL);
    lua_pushvalue(L, -2);
    lua_rawseti(L, -2, 1);
    lua_remove(L, -3);
    lua_remove(L, -2);
    return 1;
}
int setfpscap(lua_State* L)
{
    double fps = luaL_checknumber(L, 1);
    luaL_argcheck(L, std::isfinite(fps) && fps >= 0 && fps <= INT32_MAX, 1, "FPS cap is outside the supported range");

    // This build's native getter reads an int32 flag; zero selects its default.
    __try
    {
        *reinterpret_cast<int32_t*>(Offsets::Flags::TaskSchedulerTargetFps) = static_cast<int32_t>(fps);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        luaL_error(L, "FPS cap storage is unavailable");
    }
    return 0;
}
int getfpscap(lua_State* L)
{
    __try
    {
        const int32_t cap = *reinterpret_cast<int32_t*>(Offsets::Flags::TaskSchedulerTargetFps);
        lua_pushinteger(L, cap > 0 ? cap : 0);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        lua_pushinteger(L, 0);
    }
    return 1;
}

// The 43c2 client keeps fast flags in a hash registry rooted at
// ClientOffsets::Flags::Registry ([base+0x8B039D8] -> registry object). Each
// node lives in a per-bucket doubly linked list (bucket {tail, head}; node +0x08
// next, +0x00 prev, std::string key at +0x10, descriptor at +0x30) selected by
// FNV-1a(key) & mask. The descriptor's vtable identifies the value
// representation; slot 12 formats the current value as std::string and slot 4
// parses/writes a string value with the client's own type rules.
namespace FFlagAccess
{
inline bool SafeRead(uintptr_t addr, void* out, size_t size)
{
    if (!addr || !out || !size)
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == 0)
        return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    __try
    {
        memcpy(out, reinterpret_cast<void*>(addr), size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
inline bool SafeWrite(uintptr_t addr, const void* in, size_t size)
{
    if (!addr || !in || !size)
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == 0)
        return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    if (!(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    __try
    {
        memcpy(reinterpret_cast<void*>(addr), in, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// SEH-guarded copy without VirtualQuery: used while walking registry chains
// where every node is expected to be valid resident memory.
inline bool ProbeRead(uintptr_t addr, void* out, size_t size)
{
    if (!addr || !out || !size)
        return false;
    __try
    {
        memcpy(out, reinterpret_cast<const void*>(addr), size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// MSVC std::string layout (x64): buffer/pointer +0x00, size +0x10, capacity
// +0x18 relative to the string object.
inline bool ReadStdString(uintptr_t addr, std::string& out)
{
    size_t size = 0, capacity = 0;
    if (!SafeRead(addr + 16, &size, sizeof(size)))
        return false;
    if (!SafeRead(addr + 24, &capacity, sizeof(capacity)))
        return false;
    if (size > 0x10000 || capacity > 0x10000 || size > capacity)
        return false;
    if (capacity < 16)
    // SSO: bytes live inline
    {
        char buffer[17] = {};
        if (!SafeRead(addr, buffer, size ? size : 1))
            return false;
        buffer[size] = '\0';
        out.assign(buffer, size);
        return true;
    }
    uintptr_t ptr = 0;
    if (!SafeRead(addr, &ptr, sizeof(ptr)) || !ptr)
        return false;
    out.resize(size);
    if (size && !SafeRead(ptr, out.data(), size))
        return false;
    return true;
}

inline uint64_t HashName(std::string_view name)
{
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : name)
    {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    return hash;
}

struct RegistryView
{
    uintptr_t Object = 0;
    uintptr_t Sentinel = 0;
    uintptr_t Buckets = 0;
    uintptr_t Mask = 0;
    uintptr_t Count = 0;
};

inline bool ReadRegistry(RegistryView& out)
{
    uintptr_t registry = 0;
    if (!SafeRead(ClientOffsets::Flags::Registry, &registry, sizeof(registry)) || !registry)
        return false;
    uintptr_t sentinel = 0, buckets = 0, count = 0, mask = 0;
    if (!SafeRead(registry + ClientOffsets::FastFlags::RegistryEnd, &sentinel, sizeof(sentinel)) || !sentinel)
        return false;
    if (!SafeRead(registry + ClientOffsets::FastFlags::RegistryBuckets, &buckets, sizeof(buckets)) || !buckets)
        return false;
    if (!SafeRead(registry + ClientOffsets::FastFlags::RegistryCount, &count, sizeof(count)))
        return false;
    if (!SafeRead(registry + ClientOffsets::FastFlags::RegistryMask, &mask, sizeof(mask)) || mask == 0 ||
        mask > 0x100000)
        return false;
    out.Object = registry;
    out.Sentinel = sentinel;
    out.Buckets = buckets;
    out.Mask = mask;
    out.Count = count;
    return true;
}

inline bool NodeNameEquals(uintptr_t node, std::string_view name)
{
    const uintptr_t keyAddr = node + ClientOffsets::FastFlags::NodeKey;
    uintptr_t dataPtr = 0;
    uint64_t size = 0, capacity = 0;
    if (!ProbeRead(keyAddr, &dataPtr, sizeof(dataPtr)))
        return false;
    if (!ProbeRead(keyAddr + 0x10, &size, sizeof(size)))
        return false;
    if (!ProbeRead(keyAddr + 0x18, &capacity, sizeof(capacity)))
        return false;
    if (size != name.size() || size > 0x1000 || capacity > 0x10000 || size > capacity)
        return false;
    if (name.empty())
        return true;
    const uintptr_t data = capacity < 16 ? keyAddr : dataPtr;
    if (!data)
        return false;
    char buffer[256] = {};
    if (name.size() > sizeof(buffer))
        return false;
    if (!ProbeRead(data, buffer, name.size()))
        return false;
    return memcmp(buffer, name.data(), name.size()) == 0;
}

inline uintptr_t ScanBucket(const RegistryView& reg, uintptr_t bucketAddr, std::string_view name, size_t maxSteps)
{
    uintptr_t tail = 0, head = 0;
    if (!ProbeRead(bucketAddr + ClientOffsets::FastFlags::BucketTail, &tail, sizeof(tail)))
        return 0;
    if (!ProbeRead(bucketAddr + ClientOffsets::FastFlags::BucketHead, &head, sizeof(head)))
        return 0;
    // 0x7734e0 checks head against the registry sentinel and returns "not
    // found" immediately for empty buckets.
    if (!head || head == reg.Sentinel)
        return 0;
    uintptr_t node = head;
    for (size_t steps = 0; node && node != reg.Sentinel && steps < maxSteps; ++steps)
    {
        if (NodeNameEquals(node, name))
        {
            uintptr_t descriptor = 0;
            if (!ProbeRead(node + ClientOffsets::FastFlags::NodeDescriptor, &descriptor, sizeof(descriptor)))
                return 0;
            return descriptor;
        }
        if (node == tail)
            break;
        uintptr_t next = 0;
        if (!ProbeRead(node + ClientOffsets::FastFlags::NodeNext, &next, sizeof(next)) || next == node)
            break;
        node = next;
    }
    return 0;
}

inline uintptr_t FindDescriptorExact(const std::string& name)
{
    RegistryView reg{};
    if (!ReadRegistry(reg))
        return 0;
    const uint64_t count = reg.Count;
    const size_t maxSteps = static_cast<size_t>(count > 0 && count < 0x40000 ? count + 64 : 0x40000);
    const uint64_t bucketIndex = HashName(name) & reg.Mask;
    return ScanBucket(reg, reg.Buckets + bucketIndex * ClientOffsets::FastFlags::BucketStride, name, maxSteps);
}

inline uintptr_t FindDescriptor(const std::string& name)
{
    if (uintptr_t exact = FindDescriptorExact(name))
        return exact;
    static constexpr const char* kPrefixes[] = {"DFFlag",  "FFlag",  "DFInt",    "FInt",     "DFString",
                                                "FString", "SFFlag", "SFInt",    "SFString"};
    for (const char* prefix : kPrefixes)
    {
        const size_t len = strlen(prefix);
        if (name.size() > len && name.compare(0, len, prefix) == 0)
        {
            if (uintptr_t stripped = FindDescriptorExact(name.substr(len)))
                return stripped;
        }
    }
    return 0;
}

enum class FlagKind
{
    Unknown,
    Unregistered,
    Integer,
    Boolean,
    String,
    Channel
};

struct FlagEntry
{
    uintptr_t Descriptor = 0;
    uintptr_t Vtable = 0;
    FlagKind Kind = FlagKind::Unknown;
};

inline FlagKind ClassifyVtable(uintptr_t vtable)
{
    if (vtable == ClientOffsets::Flags::UnregisteredVftable)
        return FlagKind::Unregistered;
    if (vtable == ClientOffsets::Flags::ValueGetSetIntVftable ||
        vtable == ClientOffsets::Flags::ValueGetSetFIntVftable)
        return FlagKind::Integer;
    if (vtable == ClientOffsets::Flags::ValueGetSetFFlagVftable ||
        vtable == ClientOffsets::Flags::ValueGetSetBoolVftable)
        return FlagKind::Boolean;
    if (vtable == ClientOffsets::Flags::ValueGetSetStringVftable)
        return FlagKind::String;
    if (vtable == ClientOffsets::Flags::ValueGetSetChannelVftable)
        return FlagKind::Channel;
    return FlagKind::Unknown;
}

inline bool ResolveFlag(const std::string& name, FlagEntry& out)
{
    const uintptr_t descriptor = FindDescriptor(name);
    if (!descriptor)
        return false;
    uintptr_t vtable = 0;
    if (!ProbeRead(descriptor + ClientOffsets::FastFlags::DescriptorVftable, &vtable, sizeof(vtable)))
        return false;
    const FlagKind kind = ClassifyVtable(vtable);
    if (kind == FlagKind::Unknown)
        return false;
    out.Descriptor = descriptor;
    out.Vtable = vtable;
    out.Kind = kind;
    return true;
}

inline bool HasStorage(const FlagEntry& entry)
{
    if (entry.Kind == FlagKind::Unregistered)
        return true;
    uintptr_t storage = 0;
    if (!ProbeRead(entry.Descriptor + ClientOffsets::FastFlags::DescriptorStorage, &storage, sizeof(storage)))
        return false;
    return storage != 0;
}

// Calls a client getter that writes a std::string into the supplied buffer. The
// client may allocate that string with its own CRT (seen on 43c2 string flags
// longer than 15 chars: the copy constructor at 0x76dfd0 allocates, and freeing
// it through the module CRT crashes). Start from a valid empty MSVC string,
// copy the bytes into a module-owned string and intentionally skip the client
// destructor so the module never frees client heap memory.
inline bool CallGetterOwned(uintptr_t getter, uintptr_t descriptor, std::string& out)
{
    if (!getter)
        return false;
    alignas(16) uint64_t raw[4] = {reinterpret_cast<uintptr_t>(raw), 0, 0, 15};
    using FlagGetterRawFn = void* (*)(uintptr_t, void*);
    reinterpret_cast<FlagGetterRawFn>(getter)(descriptor, raw);
    const uint64_t ptr = raw[0];
    const uint64_t size = raw[2];
    const uint64_t capacity = raw[3];
    if (size > 0x10000 || capacity > 0x100000 || capacity < size)
        return false;
    if (size == 0)
    {
        out.clear();
        return true;
    }
    const uintptr_t data = capacity < 16 ? reinterpret_cast<uintptr_t>(raw) : static_cast<uintptr_t>(ptr);
    if (!data)
        return false;
    out.resize(static_cast<size_t>(size));
    return SafeRead(data, out.data(), static_cast<size_t>(size));
}

inline bool ReadValueAsString(const FlagEntry& entry, std::string& out)
{
    if (entry.Kind == FlagKind::Unregistered)
        return ReadStdString(entry.Descriptor + ClientOffsets::FastFlags::UnregisteredValue, out);
    uintptr_t storage = 0;
    if (!ProbeRead(entry.Descriptor + ClientOffsets::FastFlags::DescriptorStorage, &storage, sizeof(storage)) ||
        !storage)
        return false;
    switch (entry.Kind)
    {
    case FlagKind::Integer:
    {
        int32_t value = 0;
        if (!SafeRead(storage, &value, sizeof(value)))
            return false;
        out = std::to_string(value);
        return true;
    }
    case FlagKind::Boolean:
    {
        uint8_t value = 0;
        if (!SafeRead(storage, &value, sizeof(value)))
            return false;
        out = value ? "true" : "false";
        return true;
    }
    case FlagKind::String:
        // String getter (0x4fd84e0) is only a copy-construct of *storage.
        return ReadStdString(storage, out);
    default:
        break;
    }
    uintptr_t getter = 0;
    if (!ProbeRead(entry.Vtable + ClientOffsets::FastFlags::GetterSlot * sizeof(uintptr_t), &getter,
                   sizeof(getter)) ||
        !getter)
        return false;
    return CallGetterOwned(getter, entry.Descriptor, out);
}

using FlagSetterFn = bool (*)(uintptr_t, const std::string*, uint32_t, const std::string*);

inline bool WriteValueFromString(const FlagEntry& entry, const std::string& name, const std::string& value)
{
    if (!HasStorage(entry))
        return false;
    uintptr_t setter = 0;
    if (!ProbeRead(entry.Vtable + ClientOffsets::FastFlags::SetterSlot * sizeof(uintptr_t), &setter,
                   sizeof(setter)) ||
        !setter)
        return false;
    return reinterpret_cast<FlagSetterFn>(setter)(entry.Descriptor, &value,
                                                  ClientOffsets::FastFlags::OverrideSource, &name) != 0;
}

inline const char* DescribeKind(const FlagEntry& entry)
{
    switch (entry.Kind)
    {
    case FlagKind::Integer:
        return "int";
    case FlagKind::Boolean:
        return "bool";
    case FlagKind::String:
    case FlagKind::Channel:
        return "string";
    case FlagKind::Unregistered:
    {
        uint32_t type = 0;
        if (ProbeRead(entry.Descriptor + ClientOffsets::FastFlags::DescriptorType, &type, sizeof(type)))
        {
            if (type == ClientOffsets::FastFlags::DescriptorTypeInt)
                return "int";
            if (type == ClientOffsets::FastFlags::DescriptorTypeBool)
                return "bool";
        }
        return "string";
    }
    default:
        return "unknown";
    }
}

struct DirectFFlag
{
    const char* name;
    bool isBool;
    uintptr_t addr;
};
inline const DirectFFlag* FindDirectFFlag(const std::string& rawName)
{
    std::string stripped = rawName;
    static constexpr const char* kPrefixes[] = {"DFFlag",  "FFlag",  "DFInt",    "FInt",     "DFString",
                                                "FString", "SFFlag", "SFInt",    "SFString"};
    for (const char* prefix : kPrefixes)
    {
        const size_t len = strlen(prefix);
        if (stripped.size() > len && stripped.compare(0, len, prefix) == 0)
        {
            stripped = stripped.substr(len);
            break;
        }
    }
    static const DirectFFlag kDirectFlags[] = {
        {"S2PhysicsSenderRate", false, ClientOffsets::Flags::S2PhysicsSenderRate},
        {"FallHeightToggle", true, ClientOffsets::Flags::FallHeightToggle},
        {"TaskSchedulerTargetFps", false, ClientOffsets::Flags::TaskSchedulerTargetFps},
        {"UseRbxTransportClient", true, ClientOffsets::Flags::UseRbxTransportClient},
    };
    for (const auto& entry : kDirectFlags)
    {
        if (stripped == entry.name)
            return &entry;
    }
    return nullptr;
}

} // namespace FFlagAccess
int setfflag(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    const char* value = lua_isboolean(L, 2) ? (lua_toboolean(L, 2) ? "true" : "false") : luaL_checkstring(L, 2);
    FFlagAccess::FlagEntry entry{};
    if (FFlagAccess::ResolveFlag(name, entry))
    {
        if (FFlagAccess::WriteValueFromString(entry, name, value))
        {
            lua_pushboolean(L, 1);
            return 1;
        }
        if (FFlagAccess::HasStorage(entry))
        {
            lua_pushboolean(L, 0);
            return 1;
        }
    }
    if (const auto* direct = FFlagAccess::FindDirectFFlag(name))
    {
        if (direct->isBool)
        {
            if (_stricmp(value, "true") != 0 && _stricmp(value, "false") != 0 && strcmp(value, "0") != 0 &&
                strcmp(value, "1") != 0)
            {
                lua_pushboolean(L, 0);
                return 1;
            }
            const unsigned char b = (_stricmp(value, "true") == 0 || strcmp(value, "1") == 0) ? 1 : 0;
            lua_pushboolean(L, FFlagAccess::SafeWrite(direct->addr, &b, sizeof(b)) ? 1 : 0);
            return 1;
        }
        char* end = nullptr;
        errno = 0;
        const long long parsed = _strtoi64(value, &end, 10);
        if (errno == ERANGE || end == value || *end != '\0' || parsed < INT32_MIN || parsed > INT32_MAX)
        {
            lua_pushboolean(L, 0);
            return 1;
        }
        const int32_t v32 = static_cast<int32_t>(parsed);
        lua_pushboolean(L, FFlagAccess::SafeWrite(direct->addr, &v32, sizeof(v32)) ? 1 : 0);
        return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}
int getfflag(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    FFlagAccess::FlagEntry entry{};
    if (FFlagAccess::ResolveFlag(name, entry))
    {
        std::string value;
        if (FFlagAccess::ReadValueAsString(entry, value))
        {
            lua_pushlstring(L, value.data(), value.size());
            return 1;
        }
    }
    if (const auto* direct = FFlagAccess::FindDirectFFlag(name))
    {
        if (direct->isBool)
        {
            unsigned char b = 0;
            if (!FFlagAccess::SafeRead(direct->addr, &b, sizeof(b)))
            {
                lua_pushnil(L);
                return 1;
            }
            lua_pushstring(L, b ? "true" : "false");
            return 1;
        }
        int32_t v32 = 0;
        if (!FFlagAccess::SafeRead(direct->addr, &v32, sizeof(v32)))
        {
            lua_pushnil(L);
            return 1;
        }
        const std::string out = std::to_string(v32);
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }
    lua_pushnil(L);
    return 1;
}
int getfflagtype(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    FFlagAccess::FlagEntry entry{};
    if (FFlagAccess::ResolveFlag(name, entry))
    {
        lua_pushstring(L, FFlagAccess::DescribeKind(entry));
        return 1;
    }
    if (const auto* direct = FFlagAccess::FindDirectFFlag(name))
    {
        lua_pushstring(L, direct->isBool ? "bool" : "int");
        return 1;
    }

    // A flag can be absent from the registry of this client build while other
    // executors still report its declared type. Fall back to the naming
    // convention so getfflagtype stays script-compatible: FInt*/DFInt*/SFInt*
    // are integer flags, FString*/DFString* are strings, and every other flag
    // (FFlag*/DFFlag* or a bare name) is a boolean flag.
    const std::string_view flagName(name);
    if (flagName.find("String") != std::string_view::npos)
    {
        lua_pushstring(L, "string");
        return 1;
    }
    if (flagName.find("Int") != std::string_view::npos)
    {
        lua_pushstring(L, "int");
        return 1;
    }
    lua_pushstring(L, "bool");
    return 1;
}
bool GetFastFlagValue(const std::string& name, std::string& out)
{
    FFlagAccess::FlagEntry entry{};
    if (!FFlagAccess::ResolveFlag(name, entry))
        return false;
    return FFlagAccess::ReadValueAsString(entry, out);
}
int getexecutorversion(lua_State* L)
{
    lua_pushstring(L, ModuleInfo::Version);
    return 1;
}
int get_process_identifier(lua_State* L)
{
    lua_pushinteger(L, static_cast<int>(GetCurrentProcessId()));
    return 1;
}
int getobjects(lua_State* L)
{
    if (lua_type(L, 1) == LUA_TNUMBER)
    {
        const std::string url = "rbxassetid://" + std::to_string(static_cast<long long>(lua_tonumber(L, 1)));
        lua_pushlstring(L, url.data(), url.size());
        lua_replace(L, 1);
    }
    if (lua_type(L, 1) == LUA_TSTRING)
    {
        lua_getglobal(L, "game");
        lua_insert(L, 1);
    }
    return GetObjects(L);
}
int queueonteleport(lua_State* L)
{
    size_t length = 0;
    const char* code = luaL_checklstring(L, 1, &length);
    std::lock_guard<std::mutex> lock(Shared::TeleportQueueMutex);
    Shared::TeleportQueue.emplace_back(code, length);
    return 0;
}
int clearteleportqueue(lua_State*)
{
    std::lock_guard<std::mutex> lock(Shared::TeleportQueueMutex);
    Shared::TeleportQueue.clear();
    return 0;
}
int gethui(lua_State* L)
{
    static int hiddenGuiRef = LUA_NOREF;
    static uint64_t hiddenGuiGeneration = 0;

    const uint64_t generation = Shared::StateGeneration.load();
    if (hiddenGuiGeneration != generation)
    {
        hiddenGuiRef = LUA_NOREF;
        hiddenGuiGeneration = generation;
        Shared::HiddenGuiPtr.store(0, std::memory_order_release);
        Shared::HiddenGuiRef.store(LUA_NOREF, std::memory_order_release);
    }

    if (hiddenGuiRef != LUA_NOREF)
    {
        lua_getref(L, hiddenGuiRef);
        if (lua_isuserdata(L, -1))
        {
            lua_getfield(L, -1, ("Parent"));
            const bool stillParented = !lua_isnil(L, -1);
            lua_pop(L, 1);
            if (stillParented)
                return 1;
        }
        lua_pop(L, 1);
        lua_unref(L, hiddenGuiRef);
        hiddenGuiRef = LUA_NOREF;
        Shared::HiddenGuiPtr.store(0, std::memory_order_release);
        Shared::HiddenGuiRef.store(LUA_NOREF, std::memory_order_release);
    }

    lua_settop(L, 0);
    lua_getglobal(L, ("Instance"));
    lua_getfield(L, -1, ("new"));
    lua_pushstring(L, ("ScreenGui"));
    if (lua_pcall(L, 1, 1, 0) != LUA_OK || !lua_isuserdata(L, -1))
    {
        lua_settop(L, 0);
        lua_pushnil(L);
        return 1;
    }
    const int guiIdx = lua_gettop(L);

    lua_pushstring(L, ModuleInfo::HiddenGuiName);
    lua_setfield(L, guiIdx, ("Name"));

    lua_getglobal(L, ("game"));
    lua_getfield(L, -1, ("GetService"));
    lua_pushvalue(L, -2);
    lua_pushstring(L, ("CoreGui"));
    if (lua_pcall(L, 2, 1, 0) == LUA_OK && lua_isuserdata(L, -1))
    {
        lua_setfield(L, guiIdx, ("Parent"));
    }
    else
    {
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // game

    if (lua_isuserdata(L, guiIdx))
        Shared::HiddenGuiPtr.store(*static_cast<uintptr_t*>(lua_touserdata(L, guiIdx)), std::memory_order_release);

    lua_pushvalue(L, guiIdx);
    hiddenGuiRef = lua_ref(L, -1);
    Shared::HiddenGuiRef.store(hiddenGuiRef, std::memory_order_release);
    lua_pop(L, 1);

    lua_settop(L, guiIdx);
    return 1;
}

// Full in-game path of an Instance, used as X-Script-Name so the chunk is
// named after the script instead of an anonymous buffer.
static bool GetInstancePath(lua_State* L, int index, std::string& out)
{
    index = lua_absindex(L, index);
    lua_getfield(L, index, ("GetFullName"));
    if (!lua_isfunction(L, -1))
    {
        lua_pop(L, 1);
        return false;
    }
    lua_pushvalue(L, index);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK || !lua_isstring(L, -1))
    {
        lua_pop(L, 1);
        return false;
    }
    const char* value = lua_tostring(L, -1);
    out = value ? value : "";
    lua_pop(L, 1);
    return !out.empty();
}

// Reads the bytecode straight off the Instance, exactly as Roblox stores
// it. getscriptbytecode() is deliberately not used: it rewrites byte 0 to
// the executor's compiler version before handing the script over, which
// desynchronises a v10-v14 game chunk and leaves nothing parseable.
static bool BytecodeFromInstance(lua_State* L, int index, std::string& out, std::string& error)
{
    std::string className;
    if (!Script::GetInstanceClassName(L, index, className) || !Script::IsScriptClass(className))
    {
        error = "LocalScript, ModuleScript or Script expected";
        return false;
    }
    void** userdata = static_cast<void**>(lua_touserdata(L, index));
    if (!userdata || !*userdata)
    {
        error = "invalid instance";
        return false;
    }
    const std::uintptr_t script = reinterpret_cast<std::uintptr_t>(*userdata);
    bool read = false;
    try
    {
        read = Script::FetchBytecode(script, className == "ModuleScript", out);
    }
    catch (...)
    {
        read = false;
    }
    if (!read || out.empty())
    {
        out.clear();
        // Roblox only ships bytecode for scripts the client actually runs.
        // A server Script reaches the client as an empty placeholder, so
        // there is nothing to decompile no matter what the executor does.
        error = className == "Script"
            ? "server Script bytecode is not replicated to the client; only LocalScript and ModuleScript can be decompiled"
            : "could not read script bytecode";
        return false;
    }
    return true;
}
static std::string DecompileBanner(double)
{
    // Decompiled output is meant to be pasted straight back into an editor,
    // so the header stays a plain two-line comment with no box drawing and
    // no timing line: every character here is valid Lua at the top of a file.
    return std::string(XORSTR("-- decompiled by astolfo\n"
                              "-- discord.gg/haM5KSREFv\n\n"));
}

int decompile(lua_State* L)
{
    if (!lua_isuserdata(L, 1) && lua_type(L, 1) != LUA_TSTRING)
        luaL_typeerrorL(L, 1, ("Instance or bytecode string"));
    auto start = std::chrono::steady_clock::now();
    std::string bytecode;
    std::string scriptName;
    std::string readError;
    if (lua_isuserdata(L, 1))
    {
        if (!BytecodeFromInstance(L, 1, bytecode, readError))
        {
            // Returning the message as if it were source made decompile()
            // look successful while every "result" said the read failed.
            lua_pushnil(L);
            lua_pushlstring(L, readError.c_str(), readError.size());
            return 2;
        }
        if (lua_type(L, 2) == LUA_TSTRING)
            scriptName = lua_tostring(L, 2);
        else
            GetInstancePath(L, 1, scriptName);
    }
    else
    {
        size_t length = 0;
        const char* data = luaL_checklstring(L, 1, &length);
        bytecode.assign(data, length);
        if (lua_type(L, 2) == LUA_TSTRING)
            scriptName = lua_tostring(L, 2);
    }
    if (lua_isyieldable(L))
    {
        return Yielding::YieldExecution(
            L,
            [bytecode = std::move(bytecode), scriptName = std::move(scriptName),
             start]() -> std::function<int(lua_State*)>
            {
                int status = 0;
                std::string source = Tovek::Request(bytecode, scriptName, status);
                double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                std::string output;
                if (status == 200)
                {
                    output = DecompileBanner(elapsed) + source;
                }
                else
                {
                    output = "-- decompile failed";
                    if (status > 0)
                        output += " (HTTP " + std::to_string(status) + ")";
                    output += ": " + source;
                }
                return [out = std::move(output)](lua_State* rL) -> int
                {
                    lua_pushlstring(rL, out.c_str(), out.size());
                    return 1;
                };
            });
    }

    int status = 0;
    std::string source = Tovek::Request(bytecode, scriptName, status);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (status == 200)
    {
        std::string result = DecompileBanner(elapsed) + source;
        lua_pushlstring(L, result.c_str(), result.size());
        return 1;
    }
    std::string message = "-- decompile failed";
    if (status > 0)
        message += " (HTTP " + std::to_string(status) + ")";
    message += ": " + source;
    lua_pushlstring(L, message.c_str(), message.size());
    return 1;
}
static int SaveInstanceErrorHandler(lua_State* L)
{
    const char* message = lua_tostring(L, 1);
    luaL_traceback(L, L, message ? message : XORSTR("saveinstance error"), 1);
    return 1;
}

// saveinstance({FileName="map", noscripts=false, RemovePlayerCharacters=true})
//
// The XML writer is an embedded Lua chunk: almost every Roblox property is a
// userdata (CFrame, EnumItem, NumberSequence, ...), so reading it through the
// executor's own typeof() API is far more reliable than mirroring every type
// in C++. The chunk returns "path" on success or nil, error.
int saveinstance(lua_State* L)
{
    std::string fileName = XORSTR("saveinstance");
    bool noscripts = false;
    bool saveScripts = true;
    bool removePlayerCharacters = true;

    if (lua_istable(L, 1))
    {
        lua_getfield(L, 1, "FileName");
        if (lua_isstring(L, -1))
            fileName = lua_tostring(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, 1, "noscripts");
        if (lua_isboolean(L, -1))
            noscripts = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);

        lua_getfield(L, 1, "NoScripts");
        if (lua_isboolean(L, -1))
            noscripts = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);

        lua_getfield(L, 1, "RemovePlayerCharacters");
        if (lua_isboolean(L, -1))
            removePlayerCharacters = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);

        lua_getfield(L, 1, "SavePlayers");
        if (lua_isboolean(L, -1) && lua_toboolean(L, -1) != 0)
            removePlayerCharacters = false;
        lua_pop(L, 1);

        const char* scriptKeys[] = {"SaveScripts", "Scripts", "DecompileScripts"};
        for (const char* key : scriptKeys)
        {
            lua_getfield(L, 1, key);
            if (lua_isboolean(L, -1))
            {
                saveScripts = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
                break;
            }
            lua_pop(L, 1);
        }
    }
    else if (lua_isstring(L, 1))
    {
        fileName = lua_tostring(L, 1);
    }

    if (fileName.empty())
        fileName = XORSTR("saveinstance");

    lua_newtable(L);
    const int optionsIndex = lua_gettop(L);
    lua_pushlstring(L, fileName.c_str(), fileName.size());
    lua_setfield(L, -2, "FileName");
    lua_pushboolean(L, noscripts ? 1 : 0);
    lua_setfield(L, -2, "noscripts");
    lua_pushboolean(L, removePlayerCharacters ? 1 : 0);
    lua_setfield(L, -2, "RemovePlayerCharacters");
    lua_pushboolean(L, saveScripts ? 1 : 0);
    lua_setfield(L, -2, "SaveScripts");

    lua_pushcfunction(L, SaveInstanceErrorHandler, XORSTR("saveinstance_error"));
    const int handlerIndex = lua_gettop(L);

    std::string bytecode = Execution::CompileScript(
        std::string(kSaveInstanceSerializer, sizeof(kSaveInstanceSerializer) - 1));
    if (bytecode.empty() || bytecode[0] == 0)
    {
        lua_pushnil(L);
        lua_pushstring(L, (XORSTR("saveinstance serializer failed to compile")));
        return 2;
    }

    if (luau_load(L, ("=saveinstance"), bytecode.data(), bytecode.size(), 0) != LUA_OK)
    {
        const char* error = lua_tostring(L, -1);
        std::string message = error ? error : XORSTR("saveinstance serializer failed to load");
        lua_pop(L, 1);
        lua_pushnil(L);
        lua_pushlstring(L, message.c_str(), message.size());
        return 2;
    }

    if (Closure* chunk = clvalue(luaA_toobject(L, -1)); chunk && chunk->l.p)
        task_scheduler::SetProtoCapabilities(chunk->l.p, &MaxCapabilities);

    // Push the table this function built, not the caller's original one:
    // that is where FileName normalisation and defaults (SaveScripts,
    // noscripts, RemovePlayerCharacters) live.
    lua_pushvalue(L, optionsIndex);

    if (lua_pcall(L, 1, 2, handlerIndex) != LUA_OK)
    {
        const char* error = lua_tostring(L, -1);
        std::string message = error ? error : XORSTR("saveinstance serializer failed");
        lua_pop(L, 1);
        lua_pushnil(L);
        lua_pushlstring(L, message.c_str(), message.size());
        return 2;
    }
    return 2;
}

// Synchronous decompiler used by saveinstance's serializer. It must not yield:
// the serializer runs inside a C-owned lua_pcall, so YieldExecution would trip
// "attempt to yield across C-call boundary". Returns source, or nil + reason.
static int decompile_inline(lua_State* L)
{
    std::string bytecode;
    std::string scriptName;
    std::string readError;
    if (lua_isuserdata(L, 1))
    {
        if (!BytecodeFromInstance(L, 1, bytecode, readError))
        {
            lua_pushnil(L);
            lua_pushlstring(L, readError.c_str(), readError.size());
            return 2;
        }
        GetInstancePath(L, 1, scriptName);
    }
    else if (lua_type(L, 1) == LUA_TSTRING)
    {
        size_t length = 0;
        const char* data = luaL_checklstring(L, 1, &length);
        bytecode.assign(data, length);
        if (lua_type(L, 2) == LUA_TSTRING)
            scriptName = lua_tostring(L, 2);
    }
    else
    {
        lua_pushnil(L);
        lua_pushstring(L, ("Instance or bytecode string expected"));
        return 2;
    }

    if (bytecode.empty())
    {
        lua_pushnil(L);
        lua_pushstring(L, ("empty bytecode"));
        return 2;
    }

    int status = 0;
    std::string source = Tovek::Request(bytecode, scriptName, status);
    if (status == 200 && source.find_first_not_of(" \t\r\n") != std::string::npos)
    {
        lua_pushlstring(L, source.c_str(), source.size());
        return 1;
    }
    lua_pushnil(L);
    std::string reason = status == 200 ? "decompiler returned an empty body" : source;
    if (reason.empty())
        reason = "decompiler returned nothing";
    lua_pushlstring(L, reason.c_str(), reason.size());
    return 2;
}

// Registration
static int g_originalEnvRef = LUA_NOREF;
static global_State* g_originalEnvGlobal = nullptr;

static void ProtectSnapshotValue(lua_State* L, int valIdx, std::unordered_set<LuaTable*>& seenTables)
{
    valIdx = lua_absindex(L, valIdx);
    const int tt = lua_type(L, valIdx);
    if (tt == LUA_TFUNCTION)
    {
        Closure* src = clvalue(luaA_toobject(L, valIdx));
        Closures::push_clone(L, src);
        Closure* cloned = clvalue(luaA_toobject(L, -1));
        if (cloned)
            Closures::ProtectedClosures.insert(cloned);
        lua_replace(L, valIdx);
    }
    else if (tt == LUA_TTABLE)
    {
        LuaTable* origTbl = hvalue(luaA_toobject(L, valIdx));
        if (!origTbl || seenTables.contains(origTbl))
            return;

        LuaTable* clonedTbl = luaH_clone(L, origTbl);
        seenTables.insert(clonedTbl);

        lua_rawcheckstack(L, 4);
        luaC_threadbarrier(L);
        sethvalue(L, L->top, clonedTbl);
        incr_top(L);
        const int clonedIdx = lua_gettop(L);

        lua_pushnil(L);
        while (lua_next(L, clonedIdx) != 0)
        {
            if (lua_isfunction(L, -1))
            {
                Closure* src = clvalue(luaA_toobject(L, -1));
                Closures::push_clone(L, src);
                Closure* cloned = clvalue(luaA_toobject(L, -1));
                if (cloned)
                    Closures::ProtectedClosures.insert(cloned);
                lua_remove(L, -2);
                lua_pushvalue(L, -2);
                lua_pushvalue(L, -2);
                lua_rawset(L, clonedIdx);
                lua_pop(L, 1);
            }
            else
            {
                lua_pop(L, 1);
            }
        }

        clonedTbl->readonly = 1;
        lua_replace(L, valIdx);
    }
}

static void PushUnhookedClosure(lua_State* L, int idx)
{
    idx = lua_absindex(L, idx);
    if (lua_isfunction(L, idx))
    {
        Closure* cl = clvalue(luaA_toobject(L, idx));
        auto it = Closures::HookRecords.find(cl);
        if (it != Closures::HookRecords.end() && it->second.OriginalRef != LUA_NOREF)
        {
            lua_getref(L, it->second.OriginalRef);
            return;
        }
    }
    lua_pushvalue(L, idx);
}

static bool IsOriginalProxy(lua_State* L, int idx)
{
    if (!lua_getmetatable(L, idx))
        return false;
    lua_rawgetfield(L, -1, ("__original_target"));
    const bool ok = !lua_isnil(L, -1);
    lua_pop(L, 2);
    return ok;
}

static void UnwrapOriginalTarget(lua_State* L, int idx)
{
    idx = lua_absindex(L, idx);
    if (lua_getmetatable(L, idx))
    {
        lua_rawgetfield(L, -1, ("__original_target"));
        if (!lua_isnil(L, -1))
        {
            lua_remove(L, -2);
            return;
        }
        lua_pop(L, 2);
    }
    lua_pushvalue(L, idx);
}

static void PushOriginalInstanceProxy(lua_State* L, int instIdx);

static int OriginalMethodThunk(lua_State* L)
{
    const int nargs = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1)); // unhooked method
    if (nargs >= 1)
    {
        if (IsOriginalProxy(L, 1))
            UnwrapOriginalTarget(L, 1);
        else
            lua_pushvalue(L, 1);
        for (int i = 2; i <= nargs; ++i)
            lua_pushvalue(L, i);
    }
    lua_call(L, nargs, LUA_MULTRET);
    return lua_gettop(L) - nargs;
}

static void ReadOriginalIndex(lua_State* L, int targetIdx, int keyIdx)
{
    targetIdx = lua_absindex(L, targetIdx);
    keyIdx = lua_absindex(L, keyIdx);

    if (!lua_getmetatable(L, targetIdx))
    {
        if (lua_istable(L, targetIdx))
        {
            lua_pushvalue(L, keyIdx);
            lua_rawget(L, targetIdx);
        }
        else
        {
            lua_pushnil(L);
        }
        return;
    }
    const int origMtIdx = lua_gettop(L);
    lua_rawgetfield(L, origMtIdx, ("__index"));
    const int idxType = lua_type(L, -1);
    if (idxType == LUA_TFUNCTION)
    {
        PushUnhookedClosure(L, -1);
        lua_remove(L, -2); // pop hooked __index
        lua_remove(L, -2); // pop origMtIdx
        lua_pushvalue(L, targetIdx);
        lua_pushvalue(L, keyIdx);
        lua_call(L, 2, 1);
        return;
    }
    if (idxType == LUA_TTABLE)
    {
        lua_remove(L, -2); // pop origMtIdx
        lua_pushvalue(L, keyIdx);
        lua_gettable(L, -2);
        lua_remove(L, -2); // pop __index table
        return;
    }
    lua_pop(L, 2);
    lua_pushnil(L);
}

static void PushOriginalInstanceProxy(lua_State* L, int instIdx)
{
    instIdx = lua_absindex(L, instIdx);
    lua_newuserdata(L, 0);
    const int proxyIdx = lua_gettop(L);

    lua_newtable(L);
    const int mtIdx = lua_gettop(L);

    lua_pushstring(L, ("__type"));
    lua_pushstring(L, ("Instance"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__original_target"));
    lua_pushvalue(L, instIdx);
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__index"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            UnwrapOriginalTarget(LS, 1);
            const int realIdx = lua_gettop(LS);
            ReadOriginalIndex(LS, realIdx, 2);
            const int resIdx = lua_gettop(LS);

            if (lua_isfunction(LS, resIdx))
            {
                PushUnhookedClosure(LS, resIdx);
                lua_pushcclosure(LS, OriginalMethodThunk, ("orig_method"), 1);
                return 1;
            }
            const char* tn = luaL_typename(LS, resIdx);
            if (tn && std::strcmp(tn, ("Instance")) == 0)
            {
                PushOriginalInstanceProxy(LS, resIdx);
                return 1;
            }
            return 1;
        },
        ("orig_inst_index"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__namecall"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            const char* method = lua_namecallatom(LS, nullptr);
            if (!method)
                luaL_error(LS, ("missing namecall method"));

            const int nargs = lua_gettop(LS);
            UnwrapOriginalTarget(LS, 1);
            const int realIdx = lua_gettop(LS);

            lua_pushstring(LS, method);
            const int keyIdx = lua_gettop(LS);
            ReadOriginalIndex(LS, realIdx, keyIdx);
            if (!lua_isfunction(LS, -1))
                luaL_error(LS, ("%s is not a valid member"), method);

            PushUnhookedClosure(LS, -1);
            lua_pushvalue(LS, realIdx);
            for (int i = 2; i <= nargs; ++i)
                lua_pushvalue(LS, i);
            lua_call(LS, nargs, LUA_MULTRET);
            return lua_gettop(LS) - (keyIdx + 1);
        },
        ("orig_inst_namecall"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__newindex"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            UnwrapOriginalTarget(LS, 1);
            const int realIdx = lua_gettop(LS);
            if (lua_getmetatable(LS, realIdx))
            {
                lua_rawgetfield(LS, -1, ("__newindex"));
                if (lua_isfunction(LS, -1))
                {
                    PushUnhookedClosure(LS, -1);
                    lua_pushvalue(LS, realIdx);
                    lua_pushvalue(LS, 2);
                    lua_pushvalue(LS, 3);
                    lua_call(LS, 3, 0);
                    return 0;
                }
            }
            lua_pushvalue(LS, 2);
            lua_pushvalue(LS, 3);
            lua_settable(LS, realIdx);
            return 0;
        },
        ("orig_inst_newindex"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__tostring"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            UnwrapOriginalTarget(LS, 1);
            luaL_tolstring(LS, -1, nullptr);
            return 1;
        },
        ("orig_inst_tostring"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__eq"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            UnwrapOriginalTarget(LS, 1);
            UnwrapOriginalTarget(LS, 2);
            lua_pushboolean(LS, lua_equal(LS, -2, -1) != 0);
            return 1;
        },
        ("orig_inst_eq"));
    lua_rawset(L, mtIdx);

    lua_setmetatable(L, proxyIdx);
}

static void PushOriginalTableProxy(lua_State* L, int tblIdx)
{
    tblIdx = lua_absindex(L, tblIdx);
    lua_newtable(L);
    const int proxyIdx = lua_gettop(L);

    lua_newtable(L);
    const int mtIdx = lua_gettop(L);

    lua_pushstring(L, ("__original_target"));
    lua_pushvalue(L, tblIdx);
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__index"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            UnwrapOriginalTarget(LS, 1);
            const int realIdx = lua_gettop(LS);
            lua_pushvalue(LS, 2);
            if (lua_rawget(LS, realIdx) != LUA_TNIL)
                return 1;
            lua_pop(LS, 1);
            ReadOriginalIndex(LS, realIdx, 2);
            return 1;
        },
        ("orig_tbl_index"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__newindex"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            UnwrapOriginalTarget(LS, 1);
            const int realIdx = lua_gettop(LS);
            if (lua_getmetatable(LS, realIdx))
            {
                lua_rawgetfield(LS, -1, ("__newindex"));
                if (lua_isfunction(LS, -1))
                {
                    PushUnhookedClosure(LS, -1);
                    lua_pushvalue(LS, realIdx);
                    lua_pushvalue(LS, 2);
                    lua_pushvalue(LS, 3);
                    lua_call(LS, 3, 0);
                    return 0;
                }
            }
            lua_pushvalue(LS, 2);
            lua_pushvalue(LS, 3);
            lua_rawset(LS, realIdx);
            return 0;
        },
        ("orig_tbl_newindex"));
    lua_rawset(L, mtIdx);

    lua_pushstring(L, ("__call"));
    lua_pushcfunction(
        L,
        [](lua_State* LS) -> int
        {
            const int nargs = lua_gettop(LS);
            UnwrapOriginalTarget(LS, 1);
            const int realIdx = lua_gettop(LS);
            if (lua_getmetatable(LS, realIdx))
            {
                lua_rawgetfield(LS, -1, ("__call"));
                if (lua_isfunction(LS, -1))
                {
                    PushUnhookedClosure(LS, -1);
                    lua_pushvalue(LS, realIdx);
                    for (int i = 2; i <= nargs; ++i)
                        lua_pushvalue(LS, i);
                    lua_call(LS, nargs, LUA_MULTRET);
                    return lua_gettop(LS) - (realIdx + 2);
                }
            }
            luaL_error(LS, ("attempt to call a table value"));
            return 0;
        },
        ("orig_tbl_call"));
    lua_rawset(L, mtIdx);

    lua_setmetatable(L, proxyIdx);
}

int getoriginalenv(lua_State* L)
{
    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1))
    {
        const int t = lua_type(L, 1);
        if (t == LUA_TTABLE)
        {
            PushOriginalTableProxy(L, 1);
            return 1;
        }
        const char* tn = luaL_typename(L, 1);
        if (t == LUA_TUSERDATA && tn && std::strcmp(tn, ("Instance")) == 0)
        {
            PushOriginalInstanceProxy(L, 1);
            return 1;
        }
        luaL_argerror(L, 1, ("expected table, Instance, or nil"));
    }

    if (g_originalEnvGlobal != L->global)
    {
        g_originalEnvRef = LUA_NOREF;
        g_originalEnvGlobal = L->global;
    }

    if (g_originalEnvRef == LUA_NOREF)
    {
        lua_State* RobloxState = L->global->mainthread;
        lua_rawcheckstack(L, 6);
        luaC_threadbarrier(L);
        luaC_threadbarrier(RobloxState);

        LuaTable* snap = luaH_clone(L, RobloxState->gt);
        sethvalue(L, L->top, snap);
        incr_top(L);
        const int snapIdx = lua_gettop(L);

        if (Shared::ExploitThread && Shared::ExploitThread->gt)
        {
            sethvalue(L, L->top, Shared::ExploitThread->gt);
            incr_top(L);
            const int genvIdx = lua_gettop(L);

            lua_pushnil(L);
            while (lua_next(L, genvIdx) != 0)
            {
                lua_pushvalue(L, -2);
                lua_pushvalue(L, -2);
                lua_rawset(L, snapIdx);
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }

        lua_getglobal(L, ("getoriginalenv"));
        if (!lua_isnil(L, -1))
        {
            lua_pushstring(L, ("getoriginalenv"));
            lua_pushvalue(L, -2);
            lua_rawset(L, snapIdx);
        }
        lua_pop(L, 1);

        std::unordered_set<LuaTable*> seenTables;
        seenTables.insert(snap);

        lua_pushnil(L);
        while (lua_next(L, snapIdx) != 0)
        {
            const int vtt = lua_type(L, -1);
            if (vtt == LUA_TFUNCTION || vtt == LUA_TTABLE)
            {
                const char* keyStr = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : nullptr;
                if (!keyStr || (std::strcmp(keyStr, "_G") != 0 && std::strcmp(keyStr, "shared") != 0))
                {
                    ProtectSnapshotValue(L, -1, seenTables);
                    lua_pushvalue(L, -2);
                    lua_pushvalue(L, -2);
                    lua_rawset(L, snapIdx);
                }
            }
            lua_pop(L, 1);
        }

        snap->readonly = 1;
        lua_pushvalue(L, snapIdx);
        g_originalEnvRef = lua_ref(L, -1);
        lua_pop(L, 2);
    }

    lua_getref(L, g_originalEnvRef);
    return 1;
}

static bool TValueContainsTarget(const TValue* val, const TValue* target)
{
    if (!val || !target)
        return false;
    if (ttisupval(val))
        val = upvalue(val)->v;
    return luaO_rawequalObj(val, target) != 0;
}

static int FindObjectReferencesImpl(lua_State* L)
{
    const TValue* target = luaA_toobject(L, 1);
    lua_newtable(L);
    const int resultIdx = lua_gettop(L);
    LuaTable* resultTable = hvalue(luaA_toobject(L, resultIdx));

    struct RefCtx
    {
        lua_State* L;
        const TValue* target;
        LuaTable* resultTable;
        int resultIdx;
        int outCount;
    } ctx{L, target, resultTable, resultIdx, 0};

    const size_t oldThreshold = L->global->GCthreshold;
    L->global->GCthreshold = SIZE_MAX;

    luaM_visitgco(L, &ctx,
                  [](void* rawCtx, lua_Page*, GCObject* obj) -> bool
                  {
                      auto* c = static_cast<RefCtx*>(rawCtx);
                      if (isdead(c->L->global, obj))
                          return false;

                      bool matches = false;
                      if (obj->gch.tt == LUA_TTABLE)
                      {
                          LuaTable* t = gco2h(obj);
                          if (t == c->resultTable)
                              return false;

                          for (int i = 0; i < t->sizearray && !matches; ++i)
                          {
                              if (TValueContainsTarget(&t->array[i], c->target))
                                  matches = true;
                          }
                          const int nodeCount = sizenode(t);
                          for (int i = 0; i < nodeCount && !matches; ++i)
                          {
                              const LuaNode* n = &t->node[i];
                              if (ttisnil(&n->val))
                                  continue;
                              if (TValueContainsTarget(&n->val, c->target))
                                  matches = true;
                          }
                          if (matches)
                          {
                              lua_rawcheckstack(c->L, 3);
                              luaC_threadbarrier(c->L);
                              lua_pushinteger(c->L, ++c->outCount);
                              sethvalue(c->L, c->L->top, t);
                              incr_top(c->L);
                              lua_rawset(c->L, c->resultIdx);
                          }
                      }
                      else if (obj->gch.tt == LUA_TFUNCTION)
                      {
                          Closure* cl = gco2cl(obj);
                          if (cl->isC)
                          {
                              for (int i = 0; i < cl->nupvalues && !matches; ++i)
                              {
                                  if (TValueContainsTarget(&cl->c.upvals[i], c->target))
                                      matches = true;
                              }
                          }
                          else
                          {
                              for (int i = 0; i < cl->nupvalues && !matches; ++i)
                              {
                                  if (TValueContainsTarget(&cl->l.uprefs[i], c->target))
                                      matches = true;
                              }
                          }
                          if (matches)
                          {
                              lua_rawcheckstack(c->L, 3);
                              luaC_threadbarrier(c->L);
                              lua_pushinteger(c->L, ++c->outCount);
                              setclvalue(c->L, c->L->top, cl);
                              incr_top(c->L);
                              lua_rawset(c->L, c->resultIdx);
                          }
                      }
                      return false;
                  });

    L->global->GCthreshold = oldThreshold;
    lua_pushvalue(L, resultIdx);
    return 1;
}

int getobjectreferences(lua_State* L)
{
    luaL_checkany(L, 1);
    return FindObjectReferencesImpl(L);
}

int getfunctionreferences(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TFUNCTION);
    return FindObjectReferencesImpl(L);
}

static void RegisterMessageBoxGlobal(lua_State* L)
{
    static const char* const kMessageBoxLua = XORSTR_STATIC(R"LUA(
local MessageBox = {}
MessageBox.Icons = {
    Error = 0x10,
    Question = 0x20,
    Warning = 0x30,
    Information = 0x40,
}

function MessageBox.new(options)
    options = typeof(options) == "table" and options or {}
    local shouldYield = options.Yield ~= false
    local duration = typeof(options.Duration) == "number" and options.Duration or nil
    local callbacks = {}
    if typeof(options.Callback) == "function" then
        table.insert(callbacks, options.Callback)
    end

    local closed = false
    local doneEvent = Instance.new("BindableEvent")
    local delayThread = nil

    local function resolve(choice)
        if closed then
            return
        end
        closed = true
        if delayThread then
            pcall(task.cancel, delayThread)
            delayThread = nil
        end
        for _, cb in ipairs(callbacks) do
            task.spawn(cb, choice)
        end
        doneEvent:Fire(choice)
    end

    local box = {}
    function box:OnChoice(fn)
        if typeof(fn) == "function" then
            table.insert(callbacks, fn)
        end
    end

    function box:Show()
        if closed then
            return nil
        end
        if duration and duration > 0 then
            delayThread = task.delay(duration, function()
                resolve("TimedOut")
            end)
        end
        if shouldYield then
            return doneEvent.Event:Wait()
        end
        return nil
    end

    function box:Close()
        resolve("ForceClosed")
    end

    return box
end

return MessageBox
)LUA");

    std::string bytecode = Execution::CompileScript(kMessageBoxLua);
    if (luau_load(L, "=MessageBox", bytecode.data(), bytecode.size(), 0) != LUA_OK)
    {
        lua_pop(L, 1);
        return;
    }
    if (Closure* cl = clvalue(luaA_toobject(L, -1)))
        if (cl && cl->l.p)
            task_scheduler::SetProtoCapabilities(cl->l.p, &MaxCapabilities);

    if (lua_pcall(L, 0, 1, 0) == LUA_OK)
        lua_setglobal(L, "MessageBox");
    else
        lua_pop(L, 1);
}

void register_lib(lua_State* L)
{
    // Native half of the heartbeat execution pump (see scheduler.cpp). The Lua
    // side connects these to RunService.Heartbeat during environment start.
    Environment->make_global(
        L, ("__astolfo_pump"),
        [](lua_State* State) -> int
        {
            task_scheduler::PumpExecution();
            return 0;
        },
        Miscellaneous::funcnameinc++);
    Environment->make_global(
        L, ("__astolfo_pump_arm"),
        [](lua_State* State) -> int
        {
            task_scheduler::ArmExecutionPump();
            LOGF("Yielding", "heartbeat execution pump armed");
            return 0;
        },
        Miscellaneous::funcnameinc++);

    Environment->make_global(L, XORSTR("getgenv"), getgenv, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("decompile"), decompile, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("saveinstance"), saveinstance, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("__astolfo_decompile_inline"), decompile_inline, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("identifyexecutor"), identifyexecutor, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("getexecutorname"), getexecutorname, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("getexecutorversion"), getexecutorversion, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("get_process_identifier"), get_process_identifier, Miscellaneous::funcnameinc++);
    Environment->make_aliases(L, setthreadidentity, Miscellaneous::funcnameinc,
                              {XORSTR("setthreadidentity"), XORSTR("set_thread_identity"), XORSTR("setidentity"), XORSTR("setthreadcontext")});
    Environment->make_aliases(L, getthreadidentity, Miscellaneous::funcnameinc,
                              {XORSTR("getthreadidentity"), XORSTR("get_thread_identity"), XORSTR("getidentity"), XORSTR("getthreadcontext")});
    Environment->make_global(L, XORSTR("setfpscap"), setfpscap, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("getfpscap"), getfpscap, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("setfflag"), setfflag, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("getfflag"), getfflag, Miscellaneous::funcnameinc++);
    Environment->make_aliases(L, getfflagtype, Miscellaneous::funcnameinc, {XORSTR("getfflagtype"), XORSTR("getfastflagtype")});
    Environment->make_global(L, XORSTR("GetObjects"), GetObjects, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("getobjects"), getobjects, Miscellaneous::funcnameinc++);
    Environment->make_aliases(L, queueonteleport, Miscellaneous::funcnameinc,
                              {XORSTR("queueonteleport"), XORSTR("queue_on_teleport"), XORSTR("queueteleport")});
    Environment->make_aliases(L, clearteleportqueue, Miscellaneous::funcnameinc,
                              {XORSTR("clearteleportqueue"), XORSTR("clear_teleport_queue"), XORSTR("clearqueueonteleport")});
    Environment->make_aliases(L, gethui, Miscellaneous::funcnameinc,
                              {XORSTR("gethui"), XORSTR("get_hidden_ui"), XORSTR("get_hidden_gui")});
    Environment->make_global(L, XORSTR("getoriginalenv"), getoriginalenv, Miscellaneous::funcnameinc++);
    lua_getglobal(L, ("getoriginalenv"));
    if (lua_isfunction(L, -1))
        Closures::ProtectedClosures.insert(clvalue(luaA_toobject(L, -1)));
    lua_pop(L, 1);

    Environment->make_global(L, XORSTR("getobjectreferences"), getobjectreferences, Miscellaneous::funcnameinc++);
    Environment->make_global(L, XORSTR("getfunctionreferences"), getfunctionreferences, Miscellaneous::funcnameinc++);
    RegisterMessageBoxGlobal(L);

    std::thread(
        []()
        {
            if (Tovek::DecompilerPath().empty())
                return;
            // Healthy server: nothing to do. Missing or wedged (a leftover
            // process from an older module instance): replace it before the
            // first decompile() call has to wait on it.
            Tovek::EnsureServer();
        })
        .detach();
}

void ResetLibraryState()
{
    g_genvProxyRef = LUA_NOREF;
    g_genvProxyGlobal = nullptr;
    g_genvProxyGt = nullptr;
    g_originalEnvRef = LUA_NOREF;
    g_originalEnvGlobal = nullptr;
}
} // namespace Miscellaneous
