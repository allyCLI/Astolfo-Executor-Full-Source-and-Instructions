#include "core/communication/communication.hpp"

#include "core/diagnostics/log.hpp"
#include "core/globals.hpp"
#include "core/module_info.hpp"
#include "core/roblox/security/xorstr.hpp"
#include "core/scheduler/scheduler.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
// 32 hex characters, written next to the crash logs so only this user's tools
// can find it. The GUID header is compared against the same value, mirroring
// the loopback API shape used by the desktop host.
constexpr size_t kTokenBytes = 32;
constexpr size_t kMaxHeaderBytes = 16 * 1024;
// JSON escaping can expand a script, so the HTTP body cap is wider than the
// 8 MiB raw script limit that /execute_script enforces after decoding.
constexpr size_t kMaxBodyBytes = 32 * 1024 * 1024;
constexpr size_t kMaxScriptBytes = 8 * 1024 * 1024;

std::string g_token;
std::atomic_bool g_multiClient{false};
unsigned short g_boundPort = 0;

std::string GenerateToken()
{
    static const char* const hex = "0123456789abcdef";
    std::random_device device;
    std::string token;
    token.reserve(kTokenBytes);
    for (size_t index = 0; index < kTokenBytes; ++index)
        token += hex[device() & 0xF];
    return token;
}

void WriteTokenFile(const std::string& token)
{
    char appdata[MAX_PATH]{};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", appdata, MAX_PATH) || appdata[0] == '\0')
        return;

    const std::string folder = std::string(appdata) + XORSTR("\\Astolfo");
    CreateDirectoryA(folder.c_str(), nullptr);

    const std::string path = folder + XORSTR("\\port.token");
    HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        LOGF("Communication", "Could not write token file: %d", GetLastError());
        return;
    }

    DWORD written = 0;
    WriteFile(file, token.data(), static_cast<DWORD>(token.size()), &written, nullptr);
    CloseHandle(file);
}

bool TokenMatches(std::string_view Received)
{
    if (g_token.size() != kTokenBytes || Received.size() != kTokenBytes)
        return false;

    unsigned char Difference = 0;
    for (size_t Index = 0; Index < kTokenBytes; ++Index)
        Difference |= static_cast<unsigned char>(Received[Index]) ^ static_cast<unsigned char>(g_token[Index]);
    return Difference == 0;
}

// Every injected client advertises itself as
// %LOCALAPPDATA%\Astolfo\instances\<pid>.token -> "<port> <token>". The host
// reads the directory to list clients and to reach the right port.
std::string InstancesFolder()
{
    char appdata[MAX_PATH]{};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", appdata, MAX_PATH) || appdata[0] == '\0')
        return {};
    const std::string base = std::string(appdata) + XORSTR("\\Astolfo");
    CreateDirectoryA(base.c_str(), nullptr);
    std::string folder = base + XORSTR("\\instances");
    CreateDirectoryA(folder.c_str(), nullptr);
    return folder;
}

void WriteInstanceFile(unsigned short port, const std::string& token)
{
    const std::string folder = InstancesFolder();
    if (folder.empty())
        return;

    char leaf[64]{};
    std::snprintf(leaf, sizeof(leaf), "\\%lu.token", static_cast<unsigned long>(GetCurrentProcessId()));
    const std::string path = folder + leaf;
    const std::string payload = std::to_string(port) + " " + token;

    HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        LOGF("Communication", "Could not write instance file: %d", GetLastError());
        return;
    }

    DWORD written = 0;
    WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
    CloseHandle(file);
}

std::string ToLowerAscii(std::string_view Text)
{
    std::string Result(Text);
    for (char& Character : Result)
        Character = static_cast<char>(std::tolower(static_cast<unsigned char>(Character)));
    return Result;
}

std::string_view TrimAscii(std::string_view Text)
{
    auto IsSpace = [](char Character)
    {
        return Character == ' ' || Character == '\t' || Character == '\r' || Character == '\n';
    };
    while (!Text.empty() && IsSpace(Text.front()))
        Text.remove_prefix(1);
    while (!Text.empty() && IsSpace(Text.back()))
        Text.remove_suffix(1);
    return Text;
}

struct HttpRequest
{
    std::string Method;
    std::string Path;
    std::string Body;
    std::vector<std::pair<std::string, std::string>> Headers;

    const std::string* FindHeader(std::string_view LowercaseName) const
    {
        for (const auto& [Name, Value] : Headers)
        {
            if (Name == LowercaseName)
                return &Value;
        }
        return nullptr;
    }
};

enum class ReadStatus
{
    Ok,
    Closed,
    TooLarge,
    BadRequest,
};

bool SendAll(SOCKET Socket, const char* Data, size_t Size)
{
    size_t Total = 0;
    while (Total < Size)
    {
        int Sent = send(Socket, Data + Total, static_cast<int>(Size - Total), 0);
        if (Sent <= 0)
            return false;
        Total += static_cast<size_t>(Sent);
    }
    return true;
}

// Reads and validates the request line and headers. Body bytes that arrived in
// the same recv() as the header block are saved in BodyPrefix and consumed by
// ReadHttpBody only after the bridge token has been checked, so an
// unauthenticated local process cannot make the module buffer a large body.
ReadStatus ReadHttpHead(SOCKET Socket, HttpRequest& Request, size_t& BodyLength, std::string& BodyPrefix)
{
    std::string Buffer;
    Buffer.reserve(4096);

    size_t HeaderEnd = std::string::npos;
    while (true)
    {
        HeaderEnd = Buffer.find("\r\n\r\n");
        if (HeaderEnd != std::string::npos)
            break;
        if (Buffer.size() > kMaxHeaderBytes)
            return ReadStatus::TooLarge;

        char Chunk[4096];
        int Received = recv(Socket, Chunk, sizeof(Chunk), 0);
        if (Received <= 0)
            return ReadStatus::Closed;
        Buffer.append(Chunk, static_cast<size_t>(Received));
    }

    if (HeaderEnd > kMaxHeaderBytes)
        return ReadStatus::TooLarge;

    const std::string_view Head(Buffer.data(), HeaderEnd);
    const size_t LineEnd = Head.find("\r\n");
    const std::string_view RequestLine = LineEnd == std::string_view::npos ? Head : Head.substr(0, LineEnd);

    const size_t FirstSpace = RequestLine.find(' ');
    const size_t SecondSpace = FirstSpace == std::string_view::npos ? std::string_view::npos : RequestLine.find(' ', FirstSpace + 1);
    if (FirstSpace == std::string_view::npos || SecondSpace == std::string_view::npos)
        return ReadStatus::BadRequest;

    Request.Method = std::string(RequestLine.substr(0, FirstSpace));
    const std::string_view Target = RequestLine.substr(FirstSpace + 1, SecondSpace - FirstSpace - 1);
    const size_t Query = Target.find('?');
    Request.Path = std::string(Target.substr(0, Query));
    if (Request.Path.empty() || Request.Path.front() != '/')
        return ReadStatus::BadRequest;

    if (LineEnd != std::string_view::npos)
    {
        size_t Cursor = LineEnd + 2;
        while (Cursor < Head.size())
        {
            size_t End = Head.find("\r\n", Cursor);
            if (End == std::string_view::npos)
                End = Head.size();
            const std::string_view Line = Head.substr(Cursor, End - Cursor);
            Cursor = End + 2;
            if (Line.empty())
                continue;

            const size_t Colon = Line.find(':');
            if (Colon == std::string_view::npos)
                return ReadStatus::BadRequest;

            std::string Name = ToLowerAscii(TrimAscii(Line.substr(0, Colon)));
            std::string Value(TrimAscii(Line.substr(Colon + 1)));
            if (Name == "content-length" && Request.FindHeader("content-length") != nullptr)
                return ReadStatus::BadRequest;
            Request.Headers.emplace_back(std::move(Name), std::move(Value));
        }
    }

    if (const std::string* TransferEncoding = Request.FindHeader("transfer-encoding"))
    {
        if (ToLowerAscii(*TransferEncoding) != "identity")
            return ReadStatus::BadRequest;
    }

    BodyLength = 0;
    if (const std::string* ContentLength = Request.FindHeader("content-length"))
    {
        if (ContentLength->empty())
            return ReadStatus::BadRequest;

        uint64_t Value = 0;
        for (char Character : *ContentLength)
        {
            if (Character < '0' || Character > '9')
                return ReadStatus::BadRequest;
            const uint64_t Digit = static_cast<uint64_t>(Character - '0');
            if (Value > (kMaxBodyBytes - Digit) / 10)
                return ReadStatus::TooLarge;
            Value = Value * 10 + Digit;
        }
        BodyLength = static_cast<size_t>(Value);
    }

    BodyPrefix = Buffer.substr(HeaderEnd + 4);
    if (BodyPrefix.size() > BodyLength)
        BodyPrefix.resize(BodyLength);
    return ReadStatus::Ok;
}

ReadStatus ReadHttpBody(SOCKET Socket, size_t BodyLength, std::string Body, std::string& BodyOut)
{
    while (Body.size() < BodyLength)
    {
        char Chunk[8192];
        const size_t Need = BodyLength - Body.size();
        const size_t ChunkSize = Need < sizeof(Chunk) ? Need : sizeof(Chunk);
        const int Received = recv(Socket, Chunk, static_cast<int>(ChunkSize), 0);
        if (Received <= 0)
            return ReadStatus::Closed;
        Body.append(Chunk, static_cast<size_t>(Received));
    }

    BodyOut = std::move(Body);
    return ReadStatus::Ok;
}

const char* StatusReason(int Status)
{
    switch (Status)
    {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    default: return "Error";
    }
}

void SendJson(SOCKET Socket, int Status, const nlohmann::json& Payload)
{
    const std::string Body = Payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    char Header[256]{};
    const int HeaderLength = std::snprintf(
        Header, sizeof(Header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: application/json; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n",
        Status, StatusReason(Status), Body.size());
    if (HeaderLength <= 0)
        return;

    if (SendAll(Socket, Header, static_cast<size_t>(HeaderLength)))
        SendAll(Socket, Body.data(), Body.size());
}

bool ParseJsonObject(const std::string& Text, nlohmann::json& Out)
{
    nlohmann::json Parsed = nlohmann::json::parse(Text, nullptr, false);
    if (Parsed.is_discarded() || !Parsed.is_object())
        return false;
    Out = std::move(Parsed);
    return true;
}

std::string GetString(const nlohmann::json& Object, const char* Key)
{
    const auto It = Object.find(Key);
    if (It == Object.end() || !It->is_string())
        return {};
    return It->get<std::string>();
}

bool GetBool(const nlohmann::json& Object, const char* Key)
{
    const auto It = Object.find(Key);
    return It != Object.end() && It->is_boolean() && It->get<bool>();
}

nlohmann::json BuildState()
{
    const bool Initialized = Shared::IsInitializedOnGame.load(std::memory_order_acquire);
    const bool Suspended = task_scheduler::ExecutorSuspended();

    nlohmann::json State = {
        {"ok", true},
        {"state", Suspended ? "parked" : (Initialized ? "ready" : "loading")},
        {"initialized", Initialized},
        {"suspended", Suspended},
        {"pid", static_cast<unsigned long>(GetCurrentProcessId())},
        {"port", static_cast<unsigned>(g_boundPort)},
        {"version", ModuleInfo::Version},
        {"multi_client", g_multiClient.load(std::memory_order_acquire)},
    };
    return State;
}

void HandleState(SOCKET Socket)
{
    SendJson(Socket, 200, BuildState());
}

void HandleRequestRoute(SOCKET Socket, const HttpRequest& Request)
{
    nlohmann::json Body;
    if (!ParseJsonObject(Request.Body, Body))
    {
        SendJson(Socket, 400, {{"ok", false}, {"error", "invalid JSON body"}});
        return;
    }

    const std::string Action = GetString(Body, "request");
    if (Action.empty())
    {
        SendJson(Socket, 400, {{"ok", false}, {"error", "missing request"}});
        return;
    }

    const bool WasSuspended = task_scheduler::ExecutorSuspended();
    if (Action == "pause")
    {
        task_scheduler::RequestSuspend();
        LOGF("Communication", "Executor pause requested via /request");
        nlohmann::json Response = BuildState();
        Response["request"] = Action;
        Response["was_suspended"] = WasSuspended;
        SendJson(Socket, 200, Response);
        return;
    }

    if (Action == "resume" || Action == "Attach")
    {
        // RequestResume only flips the request flag; the engine/window thread
        // clears ExecutorSuspended on its next tick, so the immediate state may
        // still read "parked". was_suspended tells the caller whether this
        // request actually re-armed a parked mapping.
        task_scheduler::RequestResume();
        LOGF("Communication", "Executor %s requested via /request (was %s)", Action.c_str(),
             WasSuspended ? "parked" : "live");
        nlohmann::json Response = BuildState();
        Response["request"] = Action;
        Response["was_suspended"] = WasSuspended;
        Response["attached"] = true;
        SendJson(Socket, 200, Response);
        return;
    }

    SendJson(Socket, 400, {{"ok", false}, {"error", "unknown request"}});
}

void HandleClientManagerRoute(SOCKET Socket, const HttpRequest& Request)
{
    nlohmann::json Body;
    if (!ParseJsonObject(Request.Body, Body))
    {
        SendJson(Socket, 400, {{"ok", false}, {"error", "invalid JSON body"}});
        return;
    }

    const std::string Action = GetString(Body, "request");
    if (Action == "scan_clients")
    {
        const bool Initialized = Shared::IsInitializedOnGame.load(std::memory_order_acquire);
        const bool Suspended = task_scheduler::ExecutorSuspended();
        const unsigned long Pid = static_cast<unsigned long>(GetCurrentProcessId());

        // Solara's client_manager returns a dictionary keyed by client id with
        // username/thumb/status (2 = ready/running, 1 = injected, 0 = error).
        // Each Astolfo module only knows its own client, so the map has one
        // entry and the host stitches the instances together. A module that can
        // answer /state is by definition injected, hence 1 until it is ready.
        const bool Ready = Initialized && !Suspended;
        nlohmann::json Client = {
            {"username", ""},
            {"thumb", ""},
            {"status", Ready ? 2 : 1},
            {"pid", Pid},
            {"initialized", Initialized},
            {"suspended", Suspended},
            {"ready", Ready},
        };
        nlohmann::json Response = nlohmann::json::object();
        Response[std::to_string(Pid)] = std::move(Client);
        SendJson(Socket, 200, Response);
        return;
    }

    if (Action == "enable_mc")
    {
        const bool Enabled = GetBool(Body, "value");
        g_multiClient.store(Enabled, std::memory_order_release);
        LOGF("Communication", "Client manager enable_mc=%s", Enabled ? "true" : "false");
        SendJson(Socket, 200, {{"ok", true}, {"enabled", Enabled}});
        return;
    }

    SendJson(Socket, 400, {{"ok", false}, {"error", "unknown client_manager request"}});
}

void HandleExecuteScriptRoute(SOCKET Socket, const HttpRequest& Request)
{
    nlohmann::json Body;
    if (!ParseJsonObject(Request.Body, Body))
    {
        SendJson(Socket, 400, {{"ok", false}, {"error", "invalid JSON body"}});
        return;
    }

    const auto ScriptIt = Body.find("script");
    if (ScriptIt == Body.end() || !ScriptIt->is_string())
    {
        SendJson(Socket, 400, {{"ok", false}, {"error", "missing script"}});
        return;
    }

    std::string Script = ScriptIt->get<std::string>();
    if (Script.empty())
    {
        SendJson(Socket, 400, {{"ok", false}, {"error", "empty script"}});
        return;
    }
    if (Script.size() > kMaxScriptBytes)
    {
        SendJson(Socket, 413, {{"ok", false}, {"error", "script exceeds the 8 MiB limit"}});
        return;
    }

    // Parking runs Reset(), so a parked module also reports initialized=false.
    // Report the parked reason first: callers use suspended=true to decide that
    // a resume request can re-arm the module instead of waiting for a load.
    if (task_scheduler::ExecutorSuspended())
    {
        LOGF("Communication", "Executor is parked; script discarded");
        SendJson(Socket, 200, {{"ok", false}, {"queued", false}, {"suspended", true}, {"initialized", false},
                               {"error", "Module is parked; click inject to re-arm it."}});
        return;
    }

    if (!Shared::IsInitializedOnGame.load(std::memory_order_acquire))
    {
        LOGF("Communication", "Roblox is not ready; script rejected");
        SendJson(Socket, 200, {{"ok", false}, {"queued", false}, {"initialized", false},
                               {"error", "Roblox is not ready"}});
        return;
    }

    const size_t ScriptBytes = Script.size();
    const unsigned long Pid = static_cast<unsigned long>(GetCurrentProcessId());
    LOGF("Communication", "Accepted script bytes=%u (pid %lu)", static_cast<unsigned>(ScriptBytes), Pid);
    task_scheduler::RequestExecution(std::move(Script));

    SendJson(Socket, 200, {{"ok", true}, {"queued", true}, {"bytes", ScriptBytes}, {"pid", Pid}});
}

void HandleClient(SOCKET Socket)
{
    const DWORD Timeout = 5000;
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&Timeout), sizeof(Timeout));
    setsockopt(Socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&Timeout), sizeof(Timeout));

    HttpRequest Request;
    size_t BodyLength = 0;
    std::string BodyPrefix;
    ReadStatus Status = ReadHttpHead(Socket, Request, BodyLength, BodyPrefix);
    if (Status == ReadStatus::TooLarge)
    {
        SendJson(Socket, 413, {{"ok", false}, {"error", "request too large"}});
        closesocket(Socket);
        return;
    }
    if (Status != ReadStatus::Ok)
    {
        if (Status == ReadStatus::BadRequest)
            SendJson(Socket, 400, {{"ok", false}, {"error", "bad request"}});
        closesocket(Socket);
        return;
    }

    // The host authenticates the same way the Solara UI does: a fixed
    // User-Agent plus the per-client GUID (Astolfo's 32-hex bridge token).
    // Authenticate before reading the body so an unauthenticated local process
    // cannot make the module allocate or wait for a large payload.
    const std::string* Guid = Request.FindHeader("guid");
    if (Guid == nullptr)
        Guid = Request.FindHeader("x-astolfo-token");
    if (Guid == nullptr || !TokenMatches(*Guid))
    {
        LOGF("Communication", "Rejected HTTP request with a bad token");
        SendJson(Socket, 401, {{"ok", false}, {"error", "unauthorized"}});
        closesocket(Socket);
        return;
    }

    Status = ReadHttpBody(Socket, BodyLength, std::move(BodyPrefix), Request.Body);
    if (Status != ReadStatus::Ok)
    {
        if (Status == ReadStatus::BadRequest)
            SendJson(Socket, 400, {{"ok", false}, {"error", "bad request"}});
        closesocket(Socket);
        return;
    }

    if (Request.Path == "/state")
    {
        if (Request.Method == "GET" || Request.Method == "POST")
            HandleState(Socket);
        else
            SendJson(Socket, 405, {{"ok", false}, {"error", "method not allowed"}});
    }
    else if (Request.Path == "/request")
    {
        if (Request.Method == "POST")
            HandleRequestRoute(Socket, Request);
        else
            SendJson(Socket, 405, {{"ok", false}, {"error", "method not allowed"}});
    }
    else if (Request.Path == "/client_manager")
    {
        if (Request.Method == "POST")
            HandleClientManagerRoute(Socket, Request);
        else
            SendJson(Socket, 405, {{"ok", false}, {"error", "method not allowed"}});
    }
    else if (Request.Path == "/execute_script")
    {
        if (Request.Method == "POST")
            HandleExecuteScriptRoute(Socket, Request);
        else
            SendJson(Socket, 405, {{"ok", false}, {"error", "method not allowed"}});
    }
    else
    {
        SendJson(Socket, 404, {{"ok", false}, {"error", "not found"}});
    }

    closesocket(Socket);
}

void HttpServer()
{
    WSADATA Wsa;
    if (WSAStartup(MAKEWORD(2, 2), &Wsa) != 0)
        return;

    SOCKET ListenSocket = INVALID_SOCKET;

    addrinfo Hints{};
    Hints.ai_family = AF_INET;
    Hints.ai_socktype = SOCK_STREAM;
    Hints.ai_protocol = IPPROTO_TCP;
    Hints.ai_flags = AI_PASSIVE;

    // No SO_REUSEADDR: it would let another local process take the port first
    // and speak for the module. The first client keeps 6969 for compatibility;
    // any extra client falls back to an ephemeral port and publishes it in the
    // per-PID instance file instead of stealing the token from the live one.
    unsigned short BoundPort = 0;
    const char* PortCandidates[] = { ModuleInfo::CommPort, "0" };
    for (const char* Candidate : PortCandidates)
    {
        addrinfo* Result = nullptr;
        if (getaddrinfo(ModuleInfo::CommHost, Candidate, &Hints, &Result) != 0)
            continue;

        SOCKET Attempt = socket(Result->ai_family, Result->ai_socktype, Result->ai_protocol);
        if (Attempt != INVALID_SOCKET)
        {
            if (bind(Attempt, Result->ai_addr, static_cast<int>(Result->ai_addrlen)) == 0)
            {
                sockaddr_in Local{};
                int LocalLength = sizeof(Local);
                if (getsockname(Attempt, reinterpret_cast<sockaddr*>(&Local), &LocalLength) == 0)
                {
                    ListenSocket = Attempt;
                    BoundPort = ntohs(Local.sin_port);
                }
                else
                {
                    closesocket(Attempt);
                }
            }
            else
            {
                LOGF("Communication", "TCP bind failed on port %s: %d", Candidate, WSAGetLastError());
                closesocket(Attempt);
            }
        }

        freeaddrinfo(Result);
        if (ListenSocket != INVALID_SOCKET)
            break;
    }

    if (ListenSocket == INVALID_SOCKET)
    {
        LOGF("Communication", "HTTP bridge could not bind any loopback port");
        WSACleanup();
        return;
    }

    if (listen(ListenSocket, SOMAXCONN) == SOCKET_ERROR)
    {
        LOGF("Communication", "HTTP bridge listen failed: %d", WSAGetLastError());
        closesocket(ListenSocket);
        WSACleanup();
        return;
    }

    g_boundPort = BoundPort;
    g_token = GenerateToken();
    if (BoundPort == static_cast<unsigned short>(std::atoi(ModuleInfo::CommPort)))
        WriteTokenFile(g_token);
    WriteInstanceFile(BoundPort, g_token);

    LOGF("Communication", "HTTP bridge listening on %s:%u (pid %lu)", ModuleInfo::CommHost,
         static_cast<unsigned>(BoundPort), static_cast<unsigned long>(GetCurrentProcessId()));

    while (true)
    {
        SOCKET ClientSocket = accept(ListenSocket, nullptr, nullptr);
        if (ClientSocket == INVALID_SOCKET)
        {
            Sleep(100);
            continue;
        }

        std::thread(HandleClient, ClientSocket).detach();
    }

    closesocket(ListenSocket);
    WSACleanup();
}
} // namespace

void Communication::Initialize()
{
    std::thread(HttpServer).detach();
}
