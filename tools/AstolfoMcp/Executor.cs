using System.Diagnostics;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;

internal sealed record McpBridgeInstance(int Pid, int Port, string Token, string TokenPath);

internal readonly record struct McpProbeResult(bool Ok, bool Running, bool Parked, string Message, bool Loading = false)
{
    public string State => !Ok ? "unreachable" : Parked ? "parked" : Loading ? "loading" : Running ? "running" : "unknown";
}

internal static class Executor
{
    private const int DefaultPort = 6969;
    private const int MaxScriptBytes = 8 * 1024 * 1024;
    private const int MaxEncodedBodyBytes = 32 * 1024 * 1024;
    private const int MaxOutputChars = 128 * 1024;
    private const string UserAgent = "AstolfoUI/1.0";
    private const int ProbeTimeoutMs = 1500;
    private const int RequestTimeoutMs = 4000;

    private static readonly HttpClient Http = CreateHttpClient();

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase
    };

    public static string WorkspaceDirectory => ResolveWorkspaceDirectory();

    // The module picks either the launcher pointer or the app-data folder at
    // injection time, and that can change while this server stays alive (a new
    // portable folder, a different launcher). Poll both instead of trusting a
    // single path cached at startup.
    private static List<string> CaptureRoots()
    {
        var roots = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string primary = ResolveWorkspaceDirectory();
        if (seen.Add(primary))
            roots.Add(primary);
        string fallback = Path.Combine(AppData, "Astolfo", "workspace");
        if (seen.Add(fallback))
            roots.Add(fallback);
        return roots;
    }

    private static string LocalAppData => Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
    private static string AppData => Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
    private static string SelectionPath => Path.Combine(LocalAppData, "Astolfo", "mcp", "selected-client.txt");

    public static string ExecuteTool(string? script, string? file, int? pid, int? timeoutMs)
    {
        string source;
        if (!string.IsNullOrWhiteSpace(script))
        {
            source = script;
        }
        else if (!string.IsNullOrWhiteSpace(file))
        {
            source = ReadScriptFile(file);
        }
        else
        {
            return Error("Pass either 'script' (Lua source) or 'file' (path to a .lua script).");
        }

        if (string.IsNullOrWhiteSpace(source))
            return Error("The Lua script is empty.");
        if (Encoding.UTF8.GetByteCount(source) > MaxScriptBytes)
            return Error("The script exceeds the 8 MiB bridge limit.");

        if (!TryResolveTarget(pid, out McpBridgeInstance instance, out string targetError))
            return Error(targetError);

        if (!TryProbe(instance, out McpProbeResult probe))
            return Error(probe.Message);
        if (probe.Loading)
            return Error($"Client {instance.Pid} is still loading Roblox; try again once the game has loaded.");

        string resumedFrom = probe.State;
        if (probe.Parked && !TryResume(instance, out string resumeError))
            return Error(resumeError);

        string fileName = "execute-" + Guid.NewGuid().ToString("N") + "-console.txt";
        List<string> roots = CaptureRoots();
        bool prepared = false;
        foreach (string root in roots)
        {
            try
            {
                Directory.CreateDirectory(root);
                string stale = Path.Combine(root, fileName);
                if (File.Exists(stale))
                    File.Delete(stale);
                prepared = true;
            }
            catch
            {
                // Another candidate root may still be writable.
            }
        }
        if (!prepared)
            return Error("Cannot prepare console capture in " + string.Join(", ", roots) + ".");

        string wrapper = BuildExecutionCaptureScript(source, fileName);
        byte[] payload = Encoding.UTF8.GetBytes(wrapper);
        if (payload.Length > MaxScriptBytes)
            return Error("The wrapped script exceeds the 8 MiB bridge limit.");

        if (!TrySendScript(instance, payload, out string sendError))
            return Error(sendError);

        int waitMs = Math.Clamp(timeoutMs ?? 3000, 250, 30_000);
        string output = WaitForCapture(fileName, roots, waitMs, out string captureRoot);
        bool truncated = output.Length > MaxOutputChars;
        if (truncated)
            output = output[^MaxOutputChars..];

        return JsonSerializer.Serialize(new
        {
            ok = true,
            pid = instance.Pid,
            port = instance.Port,
            state = "running",
            resumedFrom,
            consoleFile = fileName,
            workspace = captureRoot.Length > 0 ? captureRoot : roots[0],
            output = output.Length > 0 ? output : "(no console output captured)",
            truncated
        }, JsonOptions);
    }

    public static string ConsoleTool(string? file, int? lines)
    {
        int lineCount = Math.Clamp(lines ?? 100, 1, 500);
        List<string> roots = CaptureRoots();
        foreach (string root in roots)
        {
            try
            {
                Directory.CreateDirectory(root);
            }
            catch
            {
                // Reading an existing directory still works below.
            }
        }

        var recent = new List<object>();
        var captures = new List<FileInfo>();
        try
        {
            foreach (string root in roots)
            {
                if (!Directory.Exists(root))
                    continue;
                foreach (string path in Directory.EnumerateFiles(root, "*-console.txt"))
                {
                    var info = new FileInfo(path);
                    captures.Add(info);
                }
            }
            captures.Sort((a, b) => b.LastWriteTimeUtc.CompareTo(a.LastWriteTimeUtc));
            foreach (FileInfo info in captures.Take(10))
            {
                recent.Add(new
                {
                    file = info.Name,
                    size = info.Length,
                    modifiedUtc = info.LastWriteTimeUtc.ToString("O")
                });
            }
        }
        catch (Exception ex)
        {
            return Error("Cannot list console captures: " + ex.Message);
        }

        FileInfo? selected = null;
        if (!string.IsNullOrWhiteSpace(file))
        {
            string supplied = file.Trim();
            if (Path.IsPathRooted(supplied) || Path.GetFileName(supplied) != supplied)
                return Error("Use a capture file name inside the Astolfo Workspace, for example execute-...-console.txt.");
            foreach (string root in roots)
            {
                string candidate = Path.Combine(root, supplied);
                if (!File.Exists(candidate))
                    continue;
                selected = new FileInfo(candidate);
                break;
            }
            if (selected is null)
                return Error($"Console capture not found in the Workspace: {supplied}");
        }
        else if (captures.Count > 0)
        {
            selected = captures[0];
        }

        if (selected is null)
        {
            return JsonSerializer.Serialize(new
            {
                ok = true,
                workspace = roots[0],
                file = (string?)null,
                lines = Array.Empty<string>(),
                recent,
                message = "No console captures yet. Run a script with astolfo_execute first."
            }, JsonOptions);
        }

        string text;
        try
        {
            text = ReadSharedText(selected.FullName);
        }
        catch (Exception ex)
        {
            return Error("Cannot read console capture: " + ex.Message);
        }

        string[] split = text.Replace("\r\n", "\n", StringComparison.Ordinal)
            .Split('\n', StringSplitOptions.None);
        string[] tail = split.Skip(Math.Max(0, split.Length - lineCount))
            .TakeLast(lineCount)
            .ToArray();
        if (tail.Length > 0 && tail[^1].Length == 0 && split.Length > 1)
            tail = tail[..^1];

        string joined = string.Join('\n', tail);
        if (joined.Length > MaxOutputChars)
            joined = joined[^MaxOutputChars..];

        return JsonSerializer.Serialize(new
        {
            ok = true,
            workspace = selected.DirectoryName ?? roots[0],
            file = selected.Name,
            modifiedUtc = selected.LastWriteTimeUtc.ToString("O"),
            lines = tail,
            text = joined,
            recent
        }, JsonOptions);
    }

    public static string ClientsTool(int? selectPid)
    {
        List<ProcessSnapshot> processes = SnapshotProcesses();
        List<McpBridgeInstance> bridges = DiscoverBridgeInstances();

        int selected = ReadSelectedPid();
        if (selectPid is int requested)
        {
            if (requested < 0)
                return Error("select_pid must be 0 (clear) or a positive Roblox process id.");
            if (requested == 0)
            {
                TryWriteSelection(0);
                selected = 0;
            }
            else
            {
                bool exists = processes.Any(process => process.Pid == requested) ||
                    bridges.Any(bridge => bridge.Pid == requested) ||
                    ProcessAlive(requested);
                if (!exists)
                    return Error($"No Roblox client with pid {requested} is running.");
                if (!TryWriteSelection(requested))
                    return Error("Could not save the selected client pid.");
                selected = requested;
            }
        }

        int? effective = ResolveEffectivePid(selected, bridges);
        var clients = new List<object>();
        var seen = new HashSet<int>();

        foreach (McpBridgeInstance bridge in bridges)
        {
            seen.Add(bridge.Pid);
            McpProbeResult probe = Probe(bridge);
            ProcessSnapshot? process = processes.FirstOrDefault(item => item.Pid == bridge.Pid);
            clients.Add(new
            {
                pid = bridge.Pid,
                port = bridge.Port,
                injected = true,
                alive = process is not null,
                state = probe.State,
                message = probe.Message,
                windowTitle = process?.WindowTitle ?? string.Empty,
                selected = bridge.Pid == selected,
                effective = bridge.Pid == effective,
                tokenFile = Path.GetFileName(bridge.TokenPath)
            });
        }

        foreach (ProcessSnapshot process in processes)
        {
            if (!seen.Add(process.Pid))
                continue;
            clients.Add(new
            {
                pid = process.Pid,
                port = 0,
                injected = false,
                alive = true,
                state = "not injected",
                message = "No Astolfo bridge token exists for this Roblox process yet.",
                windowTitle = process.WindowTitle,
                selected = process.Pid == selected,
                effective = false,
                tokenFile = string.Empty
            });
        }

        clients = clients.OrderByDescending(item =>
        {
            var type = item.GetType();
            int pid = (int)(type.GetProperty("pid")?.GetValue(item) ?? 0);
            return pid;
        }).ToList();

        return JsonSerializer.Serialize(new
        {
            ok = true,
            workspace = WorkspaceDirectory,
            selectedPid = selected > 0 ? selected : (int?)null,
            effectivePid = effective,
            clients,
            note = "Use astolfo_execute with pid to target a specific client, or call astolfo_clients with select_pid to change the default."
        }, JsonOptions);
    }

    public static string ControlTool(string command, int? pid)
    {
        command = command.Trim().ToLowerInvariant();
        if (command is not ("state" or "resume" or "pause"))
            return Error("command must be one of: state, resume, pause.");

        if (!TryResolveTarget(pid, out McpBridgeInstance instance, out string targetError))
            return Error(targetError);

        McpProbeResult before = Probe(instance);
        if (!before.Ok)
        {
            return JsonSerializer.Serialize(new
            {
                ok = false,
                pid = instance.Pid,
                state = before.State,
                error = before.Message
            }, JsonOptions);
        }

        if (command == "state")
        {
            return JsonSerializer.Serialize(new
            {
                ok = true,
                pid = instance.Pid,
                port = instance.Port,
                state = before.State,
                message = before.Message
            }, JsonOptions);
        }

        if (!TrySendControl(instance, command, out string ack, out string controlError))
            return Error(controlError);

        McpProbeResult after = Probe(instance);
        DateTime deadline = DateTime.UtcNow.AddSeconds(3);
        while (DateTime.UtcNow < deadline)
        {
            bool reached = command == "resume" ? after.Running : after.Parked;
            if (reached)
                break;
            Thread.Sleep(120);
            after = Probe(instance);
        }

        bool changed = command == "resume" ? after.Running : after.Parked;
        return JsonSerializer.Serialize(new
        {
            ok = changed,
            pid = instance.Pid,
            port = instance.Port,
            command,
            ackBefore = ack,
            stateBefore = before.State,
            state = after.State,
            message = changed ? after.Message : $"The module did not report '{command}' within 3 seconds."
        }, JsonOptions);
    }

    public static object StatusSnapshot()
    {
        List<McpBridgeInstance> bridges = DiscoverBridgeInstances();
        List<ProcessSnapshot> processes = SnapshotProcesses();
        int selected = ReadSelectedPid();
        return new
        {
            workspace = WorkspaceDirectory,
            workspaceExists = Directory.Exists(WorkspaceDirectory),
            selectedPid = selected > 0 ? selected : (int?)null,
            effectivePid = ResolveEffectivePid(selected, bridges),
            robloxProcesses = processes.Select(process => new { pid = process.Pid, windowTitle = process.WindowTitle }).ToArray(),
            injectedClients = bridges.Select(bridge => new { pid = bridge.Pid, port = bridge.Port }).ToArray()
        };
    }

    public static string BuildExecutionCaptureScript(string script, string fileName)
    {
        int equalsCount = 1;
        while (equalsCount < 64 && script.Contains("]" + new string('=', equalsCount) + "]", StringComparison.Ordinal))
            equalsCount++;

        string equals = new('=', equalsCount);
        string open = "[" + equals + "[";
        string close = "]" + equals + "]";
        string quotedFile = LuaQuote(fileName);

        return
            "local __astolfo_file = " + quotedFile + "\n" +
            "pcall(function() delfile(__astolfo_file) end)\n" +
            "local __astolfo_connection\n" +
            "pcall(function()\n" +
            "    __astolfo_connection = game:GetService(\"LogService\").MessageOut:Connect(function(message, messageType)\n" +
            "        pcall(function()\n" +
            "            local prefix = \"\"\n" +
            "            if messageType == Enum.MessageType.MessageError then prefix = \"error: \"\n" +
            "            elseif messageType == Enum.MessageType.MessageWarning then prefix = \"warning: \" end\n" +
            "            appendfile(__astolfo_file, prefix .. tostring(message) .. \"\\n\")\n" +
            "        end)\n" +
            "    end)\n" +
            "end)\n" +
            "pcall(function() task.delay(10, function() if __astolfo_connection then __astolfo_connection:Disconnect() end end) end)\n" +
            "local __astolfo_source = " + open + "\n" + script + "\n" + close + "\n" +
            "local __astolfo_ok, __astolfo_error = pcall(function()\n" +
            "    local __astolfo_chunk, __astolfo_compile_error = loadstring(__astolfo_source)\n" +
            "    if not __astolfo_chunk then error(__astolfo_compile_error) end\n" +
            "    __astolfo_chunk()\n" +
            "end)\n" +
            "if not __astolfo_ok then\n" +
            "    pcall(function() appendfile(__astolfo_file, \"[Error] \" .. tostring(__astolfo_error) .. \"\\n\") end)\n" +
            "end\n";
    }

    private static string LuaQuote(string value) =>
        "\"" + value.Replace("\\", "\\\\", StringComparison.Ordinal).Replace("\"", "\\\"", StringComparison.Ordinal) + "\"";

    private static string ReadScriptFile(string file)
    {
        string path = file.Trim();
        if (!Path.IsPathRooted(path))
        {
            string[] roots =
            {
                Directory.GetCurrentDirectory(),
                WorkspaceDirectory,
                Path.Combine(Path.GetDirectoryName(WorkspaceDirectory) ?? WorkspaceDirectory, "Scripts")
            };
            foreach (string root in roots)
            {
                string candidate = Path.GetFullPath(Path.Combine(root, path));
                if (File.Exists(candidate))
                {
                    path = candidate;
                    break;
                }
            }
        }

        path = Path.GetFullPath(path);
        var info = new FileInfo(path);
        if (!info.Exists)
            throw new FileNotFoundException("Script file not found: " + file);
        if (info.Length > MaxScriptBytes)
            throw new InvalidOperationException("Script file exceeds the 8 MiB bridge limit.");
        return File.ReadAllText(path, Encoding.UTF8);
    }

    private static string WaitForCapture(string fileName, List<string> roots, int timeoutMs, out string captureRoot)
    {
        captureRoot = string.Empty;
        DateTime deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
        string last = string.Empty;
        DateTime lastChange = DateTime.UtcNow;
        while (true)
        {
            foreach (string root in roots)
            {
                string path = Path.Combine(root, fileName);
                if (!File.Exists(path))
                    continue;
                string content = ReadSharedText(path);
                if (content.Length == 0)
                    continue;
                captureRoot = root;
                if (!string.Equals(content, last, StringComparison.Ordinal))
                {
                    last = content;
                    lastChange = DateTime.UtcNow;
                }
                if ((DateTime.UtcNow - lastChange).TotalMilliseconds >= 450)
                    return content;
                break;
            }

            if (DateTime.UtcNow >= deadline)
                return last;
            Thread.Sleep(100);
        }
    }

    private static string ReadSharedText(string path)
    {
        try
        {
            if (!File.Exists(path))
                return string.Empty;
            using FileStream stream = new(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using StreamReader reader = new(stream, Encoding.UTF8);
            return reader.ReadToEnd();
        }
        catch
        {
            return string.Empty;
        }
    }

    private static bool TryResolveTarget(int? pid, out McpBridgeInstance instance, out string error)
    {
        instance = default!;
        error = string.Empty;
        List<McpBridgeInstance> bridges = DiscoverBridgeInstances();
        if (pid is int requested && requested > 0)
        {
            McpBridgeInstance? match = bridges.FirstOrDefault(bridge => bridge.Pid == requested);
            if (match is null)
            {
                string injected = bridges.Count == 0
                    ? "none"
                    : string.Join(", ", bridges.Select(bridge => bridge.Pid));
                error = $"No Astolfo bridge token exists for pid {requested} (injected pids: {injected}). " +
                        "Inject the module with Astolfo Host first, then call astolfo_clients to refresh the list.";
                return false;
            }
            instance = match;
            return true;
        }

        int selected = ReadSelectedPid();
        if (selected > 0)
        {
            McpBridgeInstance? match = bridges.FirstOrDefault(bridge => bridge.Pid == selected);
            if (match is not null)
            {
                instance = match;
                return true;
            }
            error = $"The selected Roblox client (pid {selected}) has no Astolfo bridge token. " +
                    "Inject that client with Astolfo Host or pick another with astolfo_clients.";
            return false;
        }

        if (bridges.Count == 1)
        {
            instance = bridges[0];
            return true;
        }
        if (bridges.Count == 0)
        {
            error = "No injected Astolfo client was found (no live token under %LOCALAPPDATA%\\Astolfo\\instances). " +
                    "Start Roblox, launch Astolfo.exe, select the client, and inject the module. " +
                    "This MCP server can only execute scripts after the host has injected the module.";
            return false;
        }

        error = "Multiple injected Roblox clients are running. Pass pid to astolfo_execute, " +
                "or select one with astolfo_clients (select_pid). Injected pids: " +
                string.Join(", ", bridges.Select(bridge => bridge.Pid));
        return false;
    }

    private static int? ResolveEffectivePid(int selected, IReadOnlyList<McpBridgeInstance> bridges)
    {
        if (selected > 0 && bridges.Any(bridge => bridge.Pid == selected))
            return selected;
        if (selected <= 0 && bridges.Count == 1)
            return bridges[0].Pid;
        return null;
    }

    private enum HttpFailure { None, Timeout, Connect, Io, Other }

    private readonly record struct HttpReply(int Status, string Body, HttpFailure Failure, string Error)
    {
        public bool TransportOk => Failure == HttpFailure.None;
        public bool Rejected => Status == 401 || Status == 403;
    }

    private static HttpClient CreateHttpClient()
    {
        var handler = new SocketsHttpHandler
        {
            UseProxy = false,
            AllowAutoRedirect = false,
            ConnectTimeout = TimeSpan.FromMilliseconds(ProbeTimeoutMs),
            PooledConnectionIdleTimeout = TimeSpan.FromSeconds(10)
        };
        return new HttpClient(handler) { Timeout = Timeout.InfiniteTimeSpan };
    }

    private static HttpReply PostJson(McpBridgeInstance instance, string route, object payload, int timeoutMs)
    {
        try
        {
            byte[] content = JsonSerializer.SerializeToUtf8Bytes(payload);
            if (content.Length > MaxEncodedBodyBytes)
                return new(0, string.Empty, HttpFailure.Other, "The script exceeds the 8 MiB bridge limit.");

            using var request = new HttpRequestMessage(
                HttpMethod.Post, $"http://127.0.0.1:{instance.Port}/{route}");
            request.Headers.TryAddWithoutValidation("User-Agent", UserAgent);
            request.Headers.TryAddWithoutValidation("GUID", instance.Token);
            request.Content = new ByteArrayContent(content);
            request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/json") { CharSet = "utf-8" };

            using var cts = new CancellationTokenSource(timeoutMs);
            using HttpResponseMessage response = Http.Send(request, HttpCompletionOption.ResponseContentRead, cts.Token);
            using var stream = response.Content.ReadAsStream(cts.Token);
            using var reader = new StreamReader(stream, Encoding.UTF8);
            string body = reader.ReadToEndAsync(cts.Token).GetAwaiter().GetResult();
            return new((int)response.StatusCode, body, HttpFailure.None, string.Empty);
        }
        catch (OperationCanceledException)
        {
            return new(0, string.Empty, HttpFailure.Timeout, "timed out");
        }
        catch (HttpRequestException ex)
        {
            return new(0, string.Empty, HttpFailure.Io, ex.Message);
        }
        catch (Exception ex)
        {
            return new(0, string.Empty, HttpFailure.Other, ex.Message);
        }
    }

    private static bool TryParseState(string body, out bool initialized, out bool suspended)
    {
        initialized = false;
        suspended = false;
        try
        {
            using JsonDocument document = JsonDocument.Parse(body);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
                return false;
            if (!root.TryGetProperty("ok", out JsonElement ok) || ok.ValueKind != JsonValueKind.True)
                return false;
            initialized = root.TryGetProperty("initialized", out JsonElement init) &&
                init.ValueKind == JsonValueKind.True;
            suspended = root.TryGetProperty("suspended", out JsonElement susp) &&
                susp.ValueKind == JsonValueKind.True;
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static bool TryParseExecuteReply(string body, out bool accepted, out bool suspended, out string error)
    {
        accepted = false;
        suspended = false;
        error = string.Empty;
        try
        {
            using JsonDocument document = JsonDocument.Parse(body);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("ok", out JsonElement ok) ||
                ok.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                return false;
            accepted = ok.ValueKind == JsonValueKind.True;
            suspended = root.TryGetProperty("suspended", out JsonElement susp) &&
                susp.ValueKind == JsonValueKind.True;
            if (root.TryGetProperty("error", out JsonElement errorElement) &&
                errorElement.ValueKind == JsonValueKind.String)
                error = errorElement.GetString() ?? string.Empty;
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static bool TrySendScript(McpBridgeInstance instance, byte[] payload, out string error)
    {
        error = string.Empty;
        string script = Encoding.UTF8.GetString(payload);
        for (int attempt = 0; attempt < 2; attempt++)
        {
            HttpReply reply = PostJson(instance, "execute_script",
                new { script, client_id = instance.Pid.ToString() }, RequestTimeoutMs);
            if (!reply.TransportOk)
            {
                error = $"Astolfo is not responding on 127.0.0.1:{instance.Port} (pid {instance.Pid}): {reply.Error}.";
                return false;
            }
            if (reply.Rejected)
            {
                error = "Astolfo Module.dll rejected the bridge token; restart Roblox and inject again.";
                return false;
            }
            if (reply.Status != 200)
            {
                error = $"Bridge execute failed (HTTP {reply.Status}).";
                return false;
            }
            if (!TryParseExecuteReply(reply.Body, out bool accepted, out bool suspended, out string message))
            {
                error = "Astolfo Module bridge sent an invalid execute response.";
                return false;
            }
            if (accepted)
                return true;

            if (suspended && attempt == 0 && TryResume(instance, out error))
                continue;
            error = message.Length > 0 ? message : "Astolfo Module rejected the script.";
            return false;
        }

        error = "Astolfo Module is parked and did not re-arm in time.";
        return false;
    }

    private static bool TryResume(McpBridgeInstance instance, out string error)
    {
        error = string.Empty;
        if (!TrySendControl(instance, "resume", out _, out error))
            return false;

        DateTime deadline = DateTime.UtcNow.AddSeconds(10);
        while (DateTime.UtcNow < deadline)
        {
            Thread.Sleep(120);
            if (TryProbe(instance, out McpProbeResult probe) && probe.Running)
                return true;
        }

        error = "Astolfo Module is parked and did not re-arm within 10 seconds.";
        return false;
    }

    private static bool TrySendControl(McpBridgeInstance instance, string command, out string ack, out string error)
    {
        ack = string.Empty;
        error = string.Empty;
        HttpReply reply = PostJson(instance, "request", new { request = command }, RequestTimeoutMs);
        if (!reply.TransportOk)
        {
            error = $"Astolfo is not responding on 127.0.0.1:{instance.Port} (pid {instance.Pid}): {reply.Error}.";
            return false;
        }
        if (reply.Rejected)
        {
            error = "Astolfo Module.dll rejected the bridge token; restart Roblox and inject again.";
            return false;
        }
        if (reply.Status != 200)
        {
            error = $"Bridge control failed (HTTP {reply.Status}).";
            return false;
        }
        try
        {
            using JsonDocument document = JsonDocument.Parse(reply.Body);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object ||
                !root.TryGetProperty("ok", out JsonElement ok) || ok.ValueKind != JsonValueKind.True)
            {
                error = "Bridge control was rejected by the module.";
                return false;
            }
            bool wasSuspended = root.TryGetProperty("was_suspended", out JsonElement was) &&
                was.ValueKind == JsonValueKind.True;
            bool initialized = root.TryGetProperty("initialized", out JsonElement init) &&
                init.ValueKind == JsonValueKind.True;
            ack = wasSuspended || !initialized ? "S" : "K";
            return true;
        }
        catch (JsonException)
        {
            error = "Bridge control returned an invalid response.";
            return false;
        }
    }

    private static McpProbeResult Probe(McpBridgeInstance instance)
    {
        TryProbe(instance, out McpProbeResult result);
        return result;
    }

    private static bool TryProbe(McpBridgeInstance instance, out McpProbeResult result)
    {
        result = new McpProbeResult(false, false, false,
            $"Astolfo is not listening on 127.0.0.1:{instance.Port} (pid {instance.Pid}).");
        HttpReply reply = PostJson(instance, "state", new { }, ProbeTimeoutMs);
        if (!reply.TransportOk)
        {
            result = new McpProbeResult(false, false, false,
                $"Astolfo is not responding on 127.0.0.1:{instance.Port} (pid {instance.Pid}): {reply.Error}.");
            return false;
        }
        if (reply.Rejected)
        {
            result = new McpProbeResult(false, false, false,
                $"Client {instance.Pid} rejected the bridge token; restart Roblox and inject again.");
            return false;
        }
        if (reply.Status != 200 || !TryParseState(reply.Body, out bool initialized, out bool suspended))
        {
            result = new McpProbeResult(false, false, false,
                $"Client {instance.Pid} returned an invalid bridge state (HTTP {reply.Status}).");
            return false;
        }
        // A parked module was Reset(), so initialized is false as well. Parked
        // must win over Loading so callers know a resume can re-arm it.
        if (suspended)
        {
            result = new McpProbeResult(true, false, true,
                $"Client {instance.Pid} has Astolfo parked; it will be re-armed before the next script.");
            return true;
        }
        if (!initialized)
        {
            result = new McpProbeResult(true, false, false,
                $"Client {instance.Pid} has Astolfo loaded; Roblox is still loading.", true);
            return true;
        }
        result = new McpProbeResult(true, true, false, $"Module is responding (pid {instance.Pid}).");
        return true;
    }

    private static List<McpBridgeInstance> DiscoverBridgeInstances()
    {
        var found = new List<McpBridgeInstance>();
        string folder = Path.Combine(LocalAppData, "Astolfo", "instances");
        if (!Directory.Exists(folder))
            return found;

        var seenPorts = new HashSet<int>();
        try
        {
            foreach (string path in Directory.EnumerateFiles(folder, "*.token"))
            {
                string leaf = Path.GetFileName(path);
                if (string.Equals(leaf, "port.token", StringComparison.OrdinalIgnoreCase))
                    continue;
                string stem = Path.GetFileNameWithoutExtension(path);
                if (!int.TryParse(stem, out int pid) || pid <= 0)
                    continue;
                if (!ProcessAlive(pid))
                    continue;

                string raw;
                try { raw = File.ReadAllText(path, Encoding.UTF8).Trim(); }
                catch { continue; }
                if (raw.Length == 0)
                    continue;

                int port = DefaultPort;
                string token = raw;
                string[] parts = raw.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                if (parts.Length >= 2)
                {
                    if (!int.TryParse(parts[0], out port) || port <= 0 || port > 65535)
                        continue;
                    token = parts[^1];
                }
                if (token.Length != 32 || !token.All(Uri.IsHexDigit))
                    continue;
                if (!seenPorts.Add(port))
                    continue;

                found.Add(new McpBridgeInstance(pid, port, token, path));
            }
        }
        catch
        {
            // A transient directory error simply looks like no clients.
        }

        found.Sort((a, b) => b.Pid.CompareTo(a.Pid));
        return found;
    }

    private static List<ProcessSnapshot> SnapshotProcesses()
    {
        var result = new List<ProcessSnapshot>();
        Process[] processes;
        try { processes = Process.GetProcessesByName("RobloxPlayerBeta"); }
        catch { return result; }

        foreach (Process process in processes)
        {
            try
            {
                if (process.HasExited)
                    continue;
                string title = string.Empty;
                try { title = process.MainWindowTitle; } catch { }
                result.Add(new ProcessSnapshot(process.Id, title));
            }
            catch
            {
                // The client exited while enumerating.
            }
            finally
            {
                process.Dispose();
            }
        }

        result.Sort((a, b) => b.Pid.CompareTo(a.Pid));
        return result;
    }

    private static bool ProcessAlive(int pid)
    {
        try
        {
            using Process process = Process.GetProcessById(pid);
            return !process.HasExited;
        }
        catch
        {
            return false;
        }
    }

    private static int ReadSelectedPid()
    {
        try
        {
            if (!File.Exists(SelectionPath))
                return 0;
            return int.TryParse(File.ReadAllText(SelectionPath).Trim(), out int pid) && pid > 0 ? pid : 0;
        }
        catch
        {
            return 0;
        }
    }

    private static bool TryWriteSelection(int pid)
    {
        try
        {
            if (pid <= 0)
            {
                if (File.Exists(SelectionPath))
                    File.Delete(SelectionPath);
                return true;
            }
            Directory.CreateDirectory(Path.GetDirectoryName(SelectionPath)!);
            File.WriteAllText(SelectionPath, pid.ToString(), new UTF8Encoding(false));
            return true;
        }
        catch
        {
            return false;
        }
    }

    private static string ResolveWorkspaceDirectory()
    {
        // The host writes %APPDATA%\Astolfo\workspace-path.txt with the exact
        // Workspace directory the Lua sandbox uses for appendfile/readfile.
        try
        {
            string pointer = Path.Combine(AppData, "Astolfo", "workspace-path.txt");
            if (File.Exists(pointer))
            {
                string configured = File.ReadAllText(pointer).Trim().Trim('"');
                if (configured.Length > 0 && Path.IsPathFullyQualified(configured))
                    return Path.GetFullPath(configured);
            }
        }
        catch
        {
            // Fall through to the command line and default locations.
        }

        string? explicitRoot = ArgValue("--workspace-root") ??
            Environment.GetEnvironmentVariable("ASTOLFO_WORKSPACE_ROOT");
        if (!string.IsNullOrWhiteSpace(explicitRoot))
        {
            string full = Path.GetFullPath(explicitRoot);
            string trimmed = full.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
            if (string.Equals(Path.GetFileName(trimmed), "Workspace", StringComparison.OrdinalIgnoreCase))
                return full;
            return Path.Combine(full, "Workspace");
        }

        string root = ArgValue("--root") ??
            Environment.GetEnvironmentVariable("ASTOLFO_ROOT") ??
            Directory.GetCurrentDirectory();
        string candidate = Path.Combine(Path.GetFullPath(root), "Workspace");
        if (Directory.Exists(candidate))
            return candidate;

        return Path.Combine(AppData, "Astolfo", "workspace");
    }

    private static string? ArgValue(string name)
    {
        string[] args = Environment.GetCommandLineArgs();
        for (int index = 0; index < args.Length; index++)
        {
            if (args[index].Equals(name, StringComparison.OrdinalIgnoreCase) && index + 1 < args.Length)
                return args[index + 1];
            if (args[index].StartsWith(name + "=", StringComparison.OrdinalIgnoreCase))
                return args[index][(name.Length + 1)..];
        }
        return null;
    }

    private static string Error(string message) =>
        JsonSerializer.Serialize(new { ok = false, error = message }, JsonOptions);

    private sealed record ProcessSnapshot(int Pid, string WindowTitle);
}
