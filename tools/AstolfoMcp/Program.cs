using System.Diagnostics;
using System.Text;
using System.Text.Json;

[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal static class Program
{
    private static readonly JsonSerializerOptions JsonOptions = new(JsonSerializerDefaults.Web);
    private static readonly string ProjectRoot = ResolveRoot(Environment.GetCommandLineArgs());
    private static readonly string[] AllowedDirectories = { "Host", "src", "tools", "tests" };

    private static int Main()
    {
        McpReleaseIntegrityResult integrity = McpReleaseIntegrity.Validate();
        if (!integrity.Ok)
        {
            Console.Error.WriteLine("MCP release integrity failed: " + integrity.Message);
            return 2;
        }

        Console.InputEncoding = Encoding.UTF8;
        Console.OutputEncoding = Encoding.UTF8;
        string? line;
        while ((line = Console.ReadLine()) is not null)
        {
            if (string.IsNullOrWhiteSpace(line))
                continue;
            try
            {
                Handle(line);
            }
            catch (Exception ex)
            {
                WriteError(null, -32603, ex.Message);
            }
        }
        return 0;
    }

    private static void Handle(string line)
    {
        using JsonDocument document = JsonDocument.Parse(line);
        JsonElement root = document.RootElement;
        string method = root.TryGetProperty("method", out JsonElement methodValue)
            ? methodValue.GetString() ?? string.Empty
            : string.Empty;
        JsonElement? id = root.TryGetProperty("id", out JsonElement idValue) ? idValue : null;

        if (method is "notifications/initialized" or "notifications/cancelled")
            return;

        switch (method)
        {
            case "initialize":
                WriteResult(id, new
                {
                    protocolVersion = "2024-11-05",
                    capabilities = new { tools = new { } },
                    serverInfo = new { name = "astolfo", version = "0.2.0" }
                });
                return;
            case "ping":
                WriteResult(id, new { });
                return;
            case "tools/list":
                WriteResult(id, new { tools = Tools() });
                return;
            case "tools/call":
                WriteResult(id, CallTool(root));
                return;
            default:
                WriteError(id, -32601, "Method not found: " + method);
                return;
        }
    }

    private static object[] Tools() =>
    [
        new
        {
            name = "astolfo_status",
            description = "Read safe project status plus the current executor workspace, Roblox clients, and injected bridges.",
            inputSchema = new { type = "object", properties = new { } }
        },
        new
        {
            name = "astolfo_clients",
            description = "List Roblox clients and injected Astolfo bridges, with running/parked/not-injected state. Pass select_pid to choose the default target client (0 clears the selection).",
            inputSchema = new
            {
                type = "object",
                properties = new
                {
                    select_pid = new { type = "integer", description = "Optional Roblox process id to select as the default target; use 0 to clear." }
                }
            }
        },
        new
        {
            name = "astolfo_execute",
            description = "Execute a Lua script inside the selected (or given pid) injected Roblox client through the Astolfo bridge and return the captured Output/console lines. A parked module is re-armed automatically.",
            inputSchema = new
            {
                type = "object",
                properties = new
                {
                    script = new { type = "string", description = "Lua source to execute. Provide this or file." },
                    file = new { type = "string", description = "Path to a .lua file to execute instead of inline script." },
                    pid = new { type = "integer", description = "Optional Roblox process id; defaults to the selected or only injected client." },
                    timeout_ms = new { type = "integer", description = "How long to collect Output in milliseconds (250-30000, default 3000)." }
                }
            }
        },
        new
        {
            name = "astolfo_console",
            description = "Read captured Output from Astolfo script executions (the newest capture by default, or a specific *-console.txt file from the Workspace).",
            inputSchema = new
            {
                type = "object",
                properties = new
                {
                    file = new { type = "string", description = "Optional capture file name inside the Astolfo Workspace." },
                    lines = new { type = "integer", description = "Number of trailing lines to return (1-500, default 100)." }
                }
            }
        },
        new
        {
            name = "astolfo_control",
            description = "Inspect or change an injected client's bridge state: state, resume (re-arm parked module), or pause (park module).",
            inputSchema = new
            {
                type = "object",
                required = new[] { "command" },
                properties = new
                {
                    command = new { type = "string", description = "state, resume, or pause" },
                    pid = new { type = "integer", description = "Optional Roblox process id." }
                }
            }
        },
        new
        {
            name = "list_project_files",
            description = "List source and configuration files inside the Astolfo project.",
            inputSchema = new
            {
                type = "object",
                properties = new { directory = new { type = "string", description = "Host, src, tools, or tests" } }
            }
        },
        new
        {
            name = "read_project_file",
            description = "Read a bounded text file from the Astolfo project.",
            inputSchema = new
            {
                type = "object",
                required = new[] { "path" },
                properties = new { path = new { type = "string", description = "Relative path inside the project" } }
            }
        },
        new
        {
            name = "write_workspace_file",
            description = "Write a text file only under Workspace or Scripts, with a 2 MiB limit.",
            inputSchema = new
            {
                type = "object",
                required = new[] { "path", "content" },
                properties = new
                {
                    path = new { type = "string", description = "Relative path under Workspace or Scripts" },
                    content = new { type = "string" }
                }
            }
        },
        new
        {
            name = "build_host",
            description = "Build the Astolfo Host project and return the bounded compiler output.",
            inputSchema = new { type = "object", properties = new { } }
        }
    ];

    private static object CallTool(JsonElement request)
    {
        JsonElement arguments = request.TryGetProperty("params", out JsonElement parameters) &&
            parameters.TryGetProperty("arguments", out JsonElement supplied)
            ? supplied
            : default;
        string name = request.TryGetProperty("params", out JsonElement named) &&
            named.TryGetProperty("name", out JsonElement nameValue)
            ? nameValue.GetString() ?? string.Empty
            : string.Empty;

        string text = name switch
        {
            "astolfo_status" => Status(),
            "astolfo_clients" => Executor.ClientsTool(ReadInt(arguments, "select_pid")),
            "astolfo_execute" => Executor.ExecuteTool(
                ReadString(arguments, "script"),
                ReadString(arguments, "file"),
                ReadInt(arguments, "pid"),
                ReadInt(arguments, "timeout_ms")),
            "astolfo_console" => Executor.ConsoleTool(
                ReadString(arguments, "file"),
                ReadInt(arguments, "lines")),
            "astolfo_control" => Executor.ControlTool(
                ReadString(arguments, "command") ?? string.Empty,
                ReadInt(arguments, "pid")),
            "list_project_files" => ListFiles(ReadString(arguments, "directory") ?? "Host"),
            "read_project_file" => ReadFile(ReadString(arguments, "path") ?? string.Empty),
            "write_workspace_file" => WriteWorkspaceFile(
                ReadString(arguments, "path") ?? string.Empty,
                ReadString(arguments, "content") ?? string.Empty),
            "build_host" => BuildHost(),
            _ => throw new InvalidOperationException("Unknown tool: " + name)
        };
        return new { content = new[] { new { type = "text", text } } };
    }

    private static string Status()
    {
        string[] projects = Directory.Exists(ProjectRoot)
            ? Directory.GetFiles(ProjectRoot, "*.sln", SearchOption.TopDirectoryOnly)
                .Select(Path.GetFileName).Where(name => name is not null).Cast<string>().ToArray()
            : [];
        return JsonSerializer.Serialize(new
        {
            projectRoot = ProjectRoot,
            solutions = projects,
            directories = AllowedDirectories,
            executor = Executor.StatusSnapshot(),
            note = "Executor tools use the local Astolfo bridge; project tools are limited to inspection, workspace writes, and fixed Host builds."
        }, JsonOptions);
    }

    private static string ListFiles(string directory)
    {
        if (!AllowedDirectories.Contains(directory, StringComparer.OrdinalIgnoreCase))
            throw new InvalidOperationException("Directory is outside the MCP allowlist.");
        string root = SafeProjectPath(directory);
        var files = Directory.Exists(root)
            ? Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories)
                .Where(path => !path.Contains("\\bin\\", StringComparison.OrdinalIgnoreCase) &&
                               !path.Contains("\\obj\\", StringComparison.OrdinalIgnoreCase))
                .Take(500)
                .Select(path => Path.GetRelativePath(ProjectRoot, path))
                .ToArray()
            : [];
        return JsonSerializer.Serialize(new { directory, files }, JsonOptions);
    }

    private static string ReadFile(string relative)
    {
        string path = SafeProjectPath(relative);
        if (!File.Exists(path))
            throw new FileNotFoundException("Project file not found.", relative);
        FileInfo info = new(path);
        if (info.Length > 2 * 1024 * 1024)
            throw new InvalidOperationException("File exceeds the 2 MiB MCP read limit.");
        return File.ReadAllText(path, Encoding.UTF8);
    }

    private static string WriteWorkspaceFile(string relative, string content)
    {
        string normalized = relative.Replace('/', Path.DirectorySeparatorChar);
        if (!normalized.StartsWith("Workspace" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) &&
            !normalized.StartsWith("Scripts" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("MCP writes are limited to Workspace and Scripts.");
        if (Encoding.UTF8.GetByteCount(content) > 2 * 1024 * 1024)
            throw new InvalidOperationException("File exceeds the 2 MiB MCP write limit.");
        string path = SafeProjectPath(normalized);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, content, new UTF8Encoding(false));
        return "Wrote " + Path.GetRelativePath(ProjectRoot, path);
    }

    private static string BuildHost()
    {
        using var process = new Process();
        process.StartInfo = new ProcessStartInfo
        {
            FileName = "dotnet",
            Arguments = "build Host\\Astolfo.Host.csproj -c Release --no-restore",
            WorkingDirectory = ProjectRoot,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
            CreateNoWindow = true
        };
        process.Start();
        string stdout = process.StandardOutput.ReadToEnd();
        string stderr = process.StandardError.ReadToEnd();
        if (!process.WaitForExit(120_000))
        {
            try { process.Kill(true); } catch { }
            throw new TimeoutException("Host build exceeded 120 seconds.");
        }
        string output = (stdout + Environment.NewLine + stderr).Trim();
        if (output.Length > 12_000)
            output = output[^12_000..];
        return $"exit={process.ExitCode}\n{output}";
    }

    private static string SafeProjectPath(string relative)
    {
        if (Path.IsPathRooted(relative))
            throw new InvalidOperationException("Absolute paths are not allowed.");
        string root = Path.GetFullPath(ProjectRoot).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
        string path = Path.GetFullPath(Path.Combine(ProjectRoot, relative));
        if (!path.StartsWith(root, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("Path escapes the Astolfo project.");
        return path;
    }

    private static string? ReadString(JsonElement element, string name)
    {
        return element.ValueKind == JsonValueKind.Object &&
            element.TryGetProperty(name, out JsonElement value) &&
            value.ValueKind == JsonValueKind.String
            ? value.GetString()
            : null;
    }

    private static int? ReadInt(JsonElement element, string name)
    {
        if (element.ValueKind != JsonValueKind.Object ||
            !element.TryGetProperty(name, out JsonElement value))
            return null;
        if (value.ValueKind == JsonValueKind.Number && value.TryGetInt32(out int number))
            return number;
        if (value.ValueKind == JsonValueKind.String && int.TryParse(value.GetString(), out int parsed))
            return parsed;
        return null;
    }

    private static string ResolveRoot(string[] args)
    {
        for (int index = 0; index < args.Length; index++)
        {
            if (args[index].StartsWith("--root=", StringComparison.OrdinalIgnoreCase))
                return Path.GetFullPath(args[index]["--root=".Length..]);
            if (args[index].Equals("--root", StringComparison.OrdinalIgnoreCase) && index + 1 < args.Length)
                return Path.GetFullPath(args[index + 1]);
        }
        string? configured = Environment.GetEnvironmentVariable("ASTOLFO_ROOT");
        return !string.IsNullOrWhiteSpace(configured)
            ? Path.GetFullPath(configured)
            : Directory.GetCurrentDirectory();
    }

    private static void WriteResult(JsonElement? id, object result)
    {
        Write(JsonSerializer.Serialize(new { jsonrpc = "2.0", id, result }, JsonOptions));
    }

    private static void WriteError(JsonElement? id, int code, string message)
    {
        Write(JsonSerializer.Serialize(new { jsonrpc = "2.0", id, error = new { code, message } }, JsonOptions));
    }

    private static void Write(string json)
    {
        Console.WriteLine(json);
        Console.Out.Flush();
    }
}
