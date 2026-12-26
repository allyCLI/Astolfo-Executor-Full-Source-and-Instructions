using System.Text;
using System.Text.Json;

internal static class McpConfig
{
    public static string PrepareAndCopy()
    {
        string projectRoot = FindProjectRoot();
        string dataRoot = FindDataRoot();
        (string Command, string[] Args) launch = ResolveLaunch(projectRoot, dataRoot);
        string command = JsonSerializer.Serialize(launch.Command);
        string args = string.Join(", ", launch.Args.Select(value => JsonSerializer.Serialize(value)));
        string claude = JsonSerializer.Serialize(new
        {
            mcpServers = new
            {
                astolfo = new { command = launch.Command, args = launch.Args }
            }
        }, new JsonSerializerOptions { WriteIndented = true });
        string codex = "[mcp_servers.astolfo]" + Environment.NewLine +
                       "command = " + command + Environment.NewLine +
                       "args = [" + args + "]" + Environment.NewLine;

        string directory = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Astolfo", "mcp");
        Directory.CreateDirectory(directory);
        File.WriteAllText(Path.Combine(directory, "claude-desktop.json"), claude, new UTF8Encoding(false));
        File.WriteAllText(Path.Combine(directory, "codex-mcp.toml"), codex, new UTF8Encoding(false));

        string clipboard =
            "# Claude Desktop: merge into %APPDATA%\\Claude\\claude_desktop_config.json\n" +
            claude + Environment.NewLine +
            "# Codex CLI: merge into %USERPROFILE%\\.codex\\config.toml\n" +
            codex;
        Clipboard.SetText(clipboard);
        return "Copied. Files saved to %APPDATA%\\Astolfo\\mcp\\ (Claude + Codex).";
    }

    private static (string Command, string[] Args) ResolveLaunch(string projectRoot, string dataRoot)
    {
        string stableDirectory = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "Astolfo", "mcp");
        Directory.CreateDirectory(stableDirectory);

        string stableExecutable = Path.Combine(stableDirectory, "Astolfo.Mcp.exe");
        var bundledCandidates = new List<string>();
        if (!string.IsNullOrWhiteSpace(LaunchOptions.PayloadRoot))
            bundledCandidates.Add(Path.Combine(LaunchOptions.PayloadRoot, "Astolfo.Mcp.exe"));
        bundledCandidates.Add(Path.Combine(AppContext.BaseDirectory, "Astolfo.Mcp.exe"));
        bundledCandidates.Add(Path.Combine(AppContext.BaseDirectory, "Mcp", "Astolfo.Mcp.exe"));

        foreach (string candidate in bundledCandidates)
        {
            if (!File.Exists(candidate))
                continue;

            InstallExecutable(candidate, stableExecutable, stableDirectory);
            return (stableExecutable, LaunchArgs(projectRoot, dataRoot));
        }

        var publishedCandidates = new[]
        {
            Path.Combine(projectRoot, "tools", "AstolfoMcp", "bin", "Release", "net8.0", "win-x64", "publish", "Astolfo.Mcp.exe"),
            Path.Combine(projectRoot, "tools", "AstolfoMcp", "bin", "Release", "net8.0", "publish", "Astolfo.Mcp.exe"),
            Path.Combine(projectRoot, "tools", "AstolfoMcp", "bin", "Release", "net8.0", "win-x64", "Astolfo.Mcp.exe"),
            Path.Combine(projectRoot, "tools", "AstolfoMcp", "bin", "Release", "net8.0", "Astolfo.Mcp.exe")
        };
        foreach (string published in publishedCandidates)
        {
            if (!File.Exists(published))
                continue;
            InstallExecutable(published, stableExecutable, stableDirectory);
            return (stableExecutable, LaunchArgs(projectRoot, dataRoot));
        }

        string project = Path.Combine(projectRoot, "tools", "AstolfoMcp", "Astolfo.Mcp.csproj");
        return ("dotnet", new[] { "run", "--project", project, "--" }.Concat(LaunchArgs(projectRoot, dataRoot)).ToArray());
    }

    private static string[] LaunchArgs(string projectRoot, string dataRoot) =>
        new[] { "--root", projectRoot, "--workspace-root", dataRoot };

    private static void InstallExecutable(string sourceExecutable, string stableExecutable, string stableDirectory)
    {
        string sourceDirectory = Path.GetDirectoryName(sourceExecutable)!;
        if (!string.Equals(Path.GetFullPath(sourceExecutable), Path.GetFullPath(stableExecutable), StringComparison.OrdinalIgnoreCase))
            File.Copy(sourceExecutable, stableExecutable, overwrite: true);

        // A framework-dependent publish output (developer builds) needs its
        // companion DLL/runtimeconfig files next to the exe. The shipped
        // portable payload is a self-contained single file, so only the exe
        // and manifest are copied there.
        string companion = Path.Combine(sourceDirectory, "Astolfo.Mcp.dll");
        if (File.Exists(companion))
        {
            foreach (string file in Directory.EnumerateFiles(sourceDirectory))
            {
                string name = Path.GetFileName(file);
                if (name.EndsWith(".pdb", StringComparison.OrdinalIgnoreCase) ||
                    name.Equals("release-manifest.json", StringComparison.OrdinalIgnoreCase) ||
                    name.Equals(Path.GetFileName(stableExecutable), StringComparison.OrdinalIgnoreCase))
                    continue;
                File.Copy(file, Path.Combine(stableDirectory, name), overwrite: true);
            }
        }

        CopyReleaseManifest(sourceDirectory, stableDirectory);
    }

    private static void CopyReleaseManifest(string sourceDirectory, string destinationDirectory)
    {
        string source = Path.Combine(sourceDirectory, "release-manifest.json");
        string destination = Path.Combine(destinationDirectory, "release-manifest.json");
        if (File.Exists(source))
        {
            if (!string.Equals(Path.GetFullPath(source), Path.GetFullPath(destination), StringComparison.OrdinalIgnoreCase))
                File.Copy(source, destination, overwrite: true);
            return;
        }

        // Never leave a stale manifest from an older portable payload beside a
        // freshly copied developer build: its hashes would reject the new exe.
        try { if (File.Exists(destination)) File.Delete(destination); } catch { }
    }

    private static string FindProjectRoot()
    {
        string current = AppContext.BaseDirectory;
        while (!string.IsNullOrEmpty(current))
        {
            if (File.Exists(Path.Combine(current, "Astolfo.sln")))
                return current;
            string? parent = Directory.GetParent(current)?.FullName;
            if (parent is null || string.Equals(parent, current, StringComparison.OrdinalIgnoreCase))
                break;
            current = parent;
        }

        string? configured = !string.IsNullOrWhiteSpace(LaunchOptions.Root) &&
            Path.IsPathFullyQualified(LaunchOptions.Root)
            ? LaunchOptions.Root
            : Environment.GetEnvironmentVariable("ASTOLFO_ROOT");
        if (!string.IsNullOrWhiteSpace(configured) && Directory.Exists(configured))
            return Path.GetFullPath(configured);
        return AppContext.BaseDirectory;
    }

    private static string FindDataRoot()
    {
        // workspace-path.txt is published by the host on startup and names the
        // exact Workspace directory the Lua sandbox uses. Its parent is the
        // launcher folder that also holds Scripts and Auto-Execute.
        try
        {
            string pointer = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                "Astolfo", "workspace-path.txt");
            if (File.Exists(pointer))
            {
                string workspace = File.ReadAllText(pointer).Trim().Trim('"');
                if (workspace.Length > 0 && Path.IsPathFullyQualified(workspace))
                {
                    string full = Path.GetFullPath(workspace);
                    string? parent = Directory.GetParent(full)?.FullName;
                    return string.IsNullOrWhiteSpace(parent) ? full : parent;
                }
            }
        }
        catch
        {
            // Fall back to the launch options below.
        }

        if (!string.IsNullOrWhiteSpace(LaunchOptions.Root) && Path.IsPathFullyQualified(LaunchOptions.Root))
            return Path.GetFullPath(LaunchOptions.Root);
        string? configured = Environment.GetEnvironmentVariable("ASTOLFO_ROOT");
        if (!string.IsNullOrWhiteSpace(configured) && Path.IsPathFullyQualified(configured))
            return Path.GetFullPath(configured);
        return AppContext.BaseDirectory;
    }
}
