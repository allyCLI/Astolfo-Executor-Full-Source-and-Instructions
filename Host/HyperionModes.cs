using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

internal readonly record struct EmulatorLaunchResult(bool Ok, string Message, int Pid = 0, string StageDirectory = "");

/// <summary>
/// Hyperion Emulator deployment built around the puhh replacement for
/// RobloxPlayerBeta.dll (build c1f9d027352b4852 / 0.751.0.7511602).
/// Pinned to that build while Solara mode targets 52ce; HyperionPatches for
/// 52ce is not re-verified, so the emulator keeps using the c1f9 staging.
/// Roblox's own version folder is never modified: the host stages a shadow
/// directory containing hard links to the installed client files, the puhh
/// emulator DLL, the Astolfo module and a generated emu.ini.
/// </summary>
internal static class HyperionModes
{
    public const string ClientVersion = "c1f9d027352b4852";
    public const string ClientBuild = "0.751.0.7511602";
    public const string VersionFolderName = "version-" + ClientVersion;
    public const long ClientExeSize = 150101968;
    public const string ClientExeSha256 = "0B173BBF7444C8E7F479638B08C9FC6718D24EC0AACA60CEA00577A75C30A1A4";
    private static readonly object ExeMatchGate = new();
    private static readonly Dictionary<string, (long Length, long WriteTicks, bool Match)> ExeMatchCache =
        new(StringComparer.OrdinalIgnoreCase);
    public const string PuhhPayloadName = "puhh.dll";
    public const string EmulatorClientDllName = "RobloxPlayerBeta.dll";
    public const string EmulatorModuleName = "module.dll";
    public const string EmuIniName = "emu.ini";
    public const string EmuStatusName = "emu_status.txt";

    public static string EmulatorRoot => Path.Combine(DllInjector.LocalDataDirectory, "Emulator");
    public static string StageDirectory => Path.Combine(EmulatorRoot, VersionFolderName);
    public static string StatusPath => Path.Combine(StageDirectory, EmuStatusName);
    public static string PuhhPayloadPath => DllInjector.PayloadPath(PuhhPayloadName);

    public static bool IsReady =>
        File.Exists(PuhhPayloadPath) &&
        File.Exists(DllInjector.PayloadPath(DllInjector.ModuleFileName));

    public static string ReadinessText()
    {
        if (!File.Exists(PuhhPayloadPath))
            return "puhh.dll is missing beside the host";
        if (!File.Exists(DllInjector.PayloadPath(DllInjector.ModuleFileName)))
            return "Astolfo Module.dll is missing beside the host";
        if (FindInstalledVersionFolder() is null)
            return "Roblox " + ClientBuild + " (" + ClientVersion + ") is not installed";
        return "ready";
    }

    private static readonly string[] Vendors = { "Bloxstrap", "Fishstrap", "Roblox" };

    /// <summary>
    /// Bloxstrap/Fishstrap folder names follow the launcher's version GUID and
    /// can differ even when RobloxPlayerBeta.exe is the exact same binary (for
    /// example version-52ce6b53b208434f ships the c1f9 build). Match the
    /// executable by content so those aliases resolve to the supported build.
    /// </summary>
    private static bool ClientExeMatches(string path)
    {
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists || info.Length != ClientExeSize)
                return false;

            long ticks = info.LastWriteTimeUtc.Ticks;
            lock (ExeMatchGate)
            {
                if (ExeMatchCache.TryGetValue(path, out var cached) &&
                    cached.Length == info.Length && cached.WriteTicks == ticks)
                {
                    return cached.Match;
                }
            }

            string hash = Sha256(path);
            bool match = string.Equals(hash, ClientExeSha256, StringComparison.OrdinalIgnoreCase);
            lock (ExeMatchGate)
                ExeMatchCache[path] = (info.Length, ticks, match);
            return match;
        }
        catch
        {
            return false;
        }
    }

    public static bool IsSupportedVersionFolder(string? folderName)
    {
        if (string.IsNullOrWhiteSpace(folderName))
            return false;
        if (string.Equals(folderName, VersionFolderName, StringComparison.OrdinalIgnoreCase))
            return true;
        // Reject paths or arbitrary names; only real installed version folders
        // whose executable matches the supported build count as a local build.
        if (!string.Equals(Path.GetFileName(folderName), folderName, StringComparison.Ordinal))
            return false;

        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        foreach (string vendor in Vendors)
        {
            string candidate = Path.Combine(local, vendor, "Versions", folderName, "RobloxPlayerBeta.exe");
            if (ClientExeMatches(candidate))
                return true;
        }
        return false;
    }

    public static string? FindInstalledVersionFolder()
    {
        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);

        // Prefer the canonical folder name when it is the exact supported binary.
        foreach (string vendor in Vendors)
        {
            string exact = Path.Combine(local, vendor, "Versions", VersionFolderName);
            if (ClientExeMatches(Path.Combine(exact, "RobloxPlayerBeta.exe")))
                return exact;
        }

        // Otherwise accept alias folders (version-52..., version-f5...) that
        // contain the identical executable, newest folder first.
        var aliases = new List<(string Path, DateTime Modified)>();
        foreach (string vendor in Vendors)
        {
            try
            {
                string versions = Path.Combine(local, vendor, "Versions");
                if (!Directory.Exists(versions))
                    continue;
                foreach (string directory in Directory.GetDirectories(versions, "version-*"))
                {
                    string exe = Path.Combine(directory, "RobloxPlayerBeta.exe");
                    if (!File.Exists(exe))
                        continue;
                    aliases.Add((directory, Directory.GetLastWriteTimeUtc(directory)));
                }
            }
            catch
            {
                // Keep checking the remaining install locations.
            }
        }

        foreach (var alias in aliases
            .OrderByDescending(item => item.Modified)
            .ThenByDescending(item => item.Path, StringComparer.OrdinalIgnoreCase))
        {
            if (ClientExeMatches(Path.Combine(alias.Path, "RobloxPlayerBeta.exe")))
                return alias.Path;
        }
        return null;
    }

    public static EmulatorLaunchResult Launch(string modulePath)
    {
        if (!File.Exists(PuhhPayloadPath))
            return new(false, "puhh.dll was not found beside the host.");
        if (!File.Exists(modulePath))
            return new(false, "Astolfo Module.dll was not found.");

        string? source = FindInstalledVersionFolder();
        if (source is null)
            return new(false, $"No installed Roblox client matches build {ClientBuild} ({ClientVersion}) under Bloxstrap/Fishstrap/Roblox Versions.");

        string stage = StageDirectory;
        try
        {
            Directory.CreateDirectory(stage);

            foreach (string file in Directory.GetFiles(source, "*", SearchOption.TopDirectoryOnly))
            {
                string name = Path.GetFileName(file);
                if (name.Equals(EmulatorClientDllName, StringComparison.OrdinalIgnoreCase) ||
                    name.Equals(EmulatorModuleName, StringComparison.OrdinalIgnoreCase) ||
                    name.Equals(EmuIniName, StringComparison.OrdinalIgnoreCase) ||
                    name.Equals(EmuStatusName, StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }

                LinkOrCopy(file, Path.Combine(stage, name));
            }

            // Mirror the client content folders (ssl, content, shaders, ClientSettings, ...)
            // so the staged emulator sees the same certificates and assets as the install.
            foreach (string directory in Directory.GetDirectories(source, "*", SearchOption.TopDirectoryOnly))
            {
                string name = Path.GetFileName(directory);
                if (name.Equals("logs", StringComparison.OrdinalIgnoreCase) ||
                    name.Equals("Logs", StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }
                MirrorDirectory(directory, Path.Combine(stage, name));
            }

            string stagedDll = Path.Combine(stage, EmulatorClientDllName);
            if (!CopyIfChanged(PuhhPayloadPath, stagedDll))
                return new(false, "Could not update the staged RobloxPlayerBeta.dll (is an emulator client still running?).");

            string stagedModule = Path.Combine(stage, EmulatorModuleName);
            if (!CopyIfChanged(modulePath, stagedModule))
                return new(false, "Could not update the staged module.dll (is an emulator client still running?).");

            File.WriteAllText(Path.Combine(stage, EmuIniName), BuildEmuIni(), new UTF8Encoding(false));
            try
            {
                if (File.Exists(StatusPath))
                    File.Delete(StatusPath);
            }
            catch
            {
                // A running instance may still be writing it; puhh rewrites the file.
            }

            string exe = Path.Combine(stage, "RobloxPlayerBeta.exe");
            if (!File.Exists(exe))
                return new(false, "The staged RobloxPlayerBeta.exe is missing.");

            var startInfo = new ProcessStartInfo
            {
                FileName = exe,
                WorkingDirectory = stage,
                UseShellExecute = false
            };
            foreach (string key in new List<string>(startInfo.Environment.Keys))
            {
                if (key.Equals("http_proxy", StringComparison.OrdinalIgnoreCase) ||
                    key.Equals("https_proxy", StringComparison.OrdinalIgnoreCase) ||
                    key.Equals("all_proxy", StringComparison.OrdinalIgnoreCase) ||
                    key.Equals("no_proxy", StringComparison.OrdinalIgnoreCase))
                {
                    startInfo.Environment.Remove(key);
                }
            }
            Process? launched = null;
            int pid = 0;
            for (int attempt = 1; attempt <= MaxSettingsAttempts; attempt++)
            {
                launched = Process.Start(startInfo);
                if (launched is null)
                    return new(false, "RobloxPlayerBeta.exe could not be started.");

                pid = launched.Id;

                // The staged client fetches its flags from clientsettingscdn on
                // boot. When that TLS handshake fails it parks on a modal
                // "Failed to download or apply critical settings" dialog and
                // never builds a DataModel, so the module stays in
                // "Waiting for a loaded DataModel" forever and every script
                // sent to it is compiled but never executed. Retry in the
                // dialog does not recover it; a fresh process does.
                bool settingsFailed = false;
                DateTime deadline = DateTime.UtcNow + SettingsDialogGrace;
                while (DateTime.UtcNow < deadline)
                {
                    Thread.Sleep(250);
                    if (launched.HasExited)
                        break;
                    if (HasCriticalSettingsDialog(pid))
                    {
                        settingsFailed = true;
                        break;
                    }
                    // The client only creates its game window after the flag
                    // fetch succeeded, so a visible non-dialog window means the
                    // boot settings loaded and the wait can stop early.
                    if (HasGameWindow(pid))
                        break;
                }

                if (!settingsFailed)
                    break;

                try { launched.Kill(); } catch { }
                try { launched.WaitForExit(3000); } catch { }

                if (attempt == MaxSettingsAttempts)
                    return new(false,
                        $"The emulator client could not load its boot settings after {attempt} attempts " +
                        "(clientsettingscdn.roblox.com is unreachable). Check the network and launch again.");
            }

            if (launched is null)
                return new(false, "RobloxPlayerBeta.exe could not be started.");

            Thread.Sleep(250);
            if (launched.HasExited)
                return new(false, $"The emulator client exited immediately (code 0x{launched.ExitCode:X8}). See emu_status.txt in {stage}.");

            return new(true, $"Hyperion Emulator launched (pid {pid}). puhh loads module.dll about 5 seconds after boot.", pid, stage);
        }
        catch (Exception ex)
        {
            return new(false, "Hyperion Emulator staging failed: " + ex.Message);
        }
    }

    public static string BuildEmuIni()
    {
        return string.Join("\r\n", new[]
        {
            "# Astolfo Hyperion Emulator configuration (generated by Astolfo Host)",
            "# Build " + ClientBuild + " (" + ClientVersion + ")",
            "[general]",
            "status_file = true",
            "debug_log = false",
            "debug_console = false",
            "stealth = true",
            "iat_clean = true",
            "multi_instance = true",
            "win_crash_dialog = false",
            "tls_enable = true",
            "violation_enable = true",
            "mux_write = false",
            "",
            "[hwid]",
            "rand_hwid = true",
            "rand_id = true",
            "rotate_hwid = true",
            "hwid_seed = auto",
            "",
            "[module]",
            "load_module = true",
            "module_dll = " + EmulatorModuleName,
            ""
        });
    }

    /// <summary>
    /// Summarises the newest Roblox client log lines that describe voice chat,
    /// its signalling WebSocket and TLS failures. This surfaces network-side
    /// voice blockers in the host log even when the emulator itself loaded.
    /// </summary>
    public static string ReadVoiceDiagnostics(int maxLines = 24)
    {
        try
        {
            string logDirectory = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Roblox", "logs");
            if (!Directory.Exists(logDirectory))
                return "voice-diag: Roblox log directory not found";

            string[] keywords =
            {
                "VoiceChat", "UseNewJoinFlow", "WebSocket", "5052", "bad signature",
                "SslConnectFail", "Timedout", "Microphone", "InputDevice", "OutputDevice",
                "Invalid DM for Voice"
            };
            var files = Directory.GetFiles(logDirectory, "*.log")
                .Where(path => !Path.GetFileName(path).Contains("CrashHandler", StringComparison.OrdinalIgnoreCase))
                .OrderByDescending(path => File.GetLastWriteTimeUtc(path))
                .Take(3)
                .ToList();
            if (files.Count == 0)
                return "voice-diag: no Roblox client logs found";

            var matched = new List<string>();
            string source = files[0];
            foreach (string file in files)
            {
                try
                {
                    using FileStream stream = new(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                    using var reader = new StreamReader(stream, Encoding.UTF8, detectEncodingFromByteOrderMarks: true);
                    var local = new List<string>();
                    string? line;
                    while ((line = reader.ReadLine()) is not null)
                    {
                        if (keywords.Any(keyword => line.Contains(keyword, StringComparison.OrdinalIgnoreCase)))
                            local.Add(line.Trim());
                    }
                    if (local.Count > 0)
                    {
                        source = file;
                        matched.AddRange(local);
                        break;
                    }
                }
                catch
                {
                    // A log may be flushed while it is being read; try the next one.
                }
            }
            if (matched.Count == 0)
                return "voice-diag: no voice/network lines in newest logs";

            if (matched.Count > maxLines)
                matched = matched.GetRange(matched.Count - maxLines, maxLines);
            var builder = new StringBuilder();
            builder.Append("voice-diag: log=").Append(Path.GetFileName(source)).Append('\n');
            foreach (string line in matched)
                builder.Append("  ").Append(line).Append('\n');
            return builder.ToString().TrimEnd();
        }
        catch (Exception ex)
        {
            return "voice-diag: " + ex.Message;
        }
    }

    public static string ReadStatusTail(int maxChars = 4000)
    {
        try
        {
            if (!File.Exists(StatusPath))
                return string.Empty;
            using FileStream stream = new(StatusPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var reader = new StreamReader(stream, Encoding.UTF8, detectEncodingFromByteOrderMarks: true);
            string text = reader.ReadToEnd();
            if (text.Length <= maxChars)
                return text;
            return text[^maxChars..];
        }
        catch
        {
            return string.Empty;
        }
    }

    private const int MaxSettingsAttempts = 3;
    private static readonly TimeSpan SettingsDialogGrace = TimeSpan.FromSeconds(6);

    private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern bool EnumChildWindows(IntPtr parent, EnumWindowsProc callback, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassNameW(IntPtr hWnd, StringBuilder text, int count);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetWindowTextW(IntPtr hWnd, StringBuilder text, int count);

    /// <summary>
    /// True when the client is parked on the modal "Failed to download or apply
    /// critical settings" dialog. The window is a #32770 message box whose
    /// static text names the failure.
    /// </summary>
    private static bool HasCriticalSettingsDialog(int pid)
    {
        bool found = false;
        EnumWindows((window, _) =>
        {
            if (found)
                return false;

            GetWindowThreadProcessId(window, out uint owner);
            if (owner != (uint)pid)
                return true;

            var className = new StringBuilder(64);
            GetClassNameW(window, className, className.Capacity);
            if (!string.Equals(className.ToString(), "#32770", StringComparison.Ordinal))
                return true;

            EnumChildWindows(window, (child, __) =>
            {
                var childClass = new StringBuilder(64);
                GetClassNameW(child, childClass, childClass.Capacity);
                if (!string.Equals(childClass.ToString(), "Static", StringComparison.Ordinal))
                    return true;

                var text = new StringBuilder(512);
                GetWindowTextW(child, text, text.Capacity);
                if (text.ToString().Contains("critical settings", StringComparison.OrdinalIgnoreCase))
                {
                    found = true;
                    return false;
                }
                return true;
            }, IntPtr.Zero);

            return !found;
        }, IntPtr.Zero);

        return found;
    }

    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr hWnd);

    /// <summary>
    /// True once the client has a visible window that is not the settings
    /// failure dialog. The flag fetch runs before the game window exists, so
    /// this is the signal that boot settings loaded.
    /// </summary>
    private static bool HasGameWindow(int pid)
    {
        bool found = false;
        EnumWindows((window, _) =>
        {
            if (found)
                return false;

            GetWindowThreadProcessId(window, out uint owner);
            if (owner != (uint)pid || !IsWindowVisible(window))
                return true;

            var className = new StringBuilder(64);
            GetClassNameW(window, className, className.Capacity);
            if (string.Equals(className.ToString(), "#32770", StringComparison.Ordinal))
                return true;

            found = true;
            return false;
        }, IntPtr.Zero);

        return found;
    }

    private static void MirrorDirectory(string source, string target)
    {
        Directory.CreateDirectory(target);
        foreach (string file in Directory.GetFiles(source, "*", SearchOption.TopDirectoryOnly))
        {
            LinkOrCopy(file, Path.Combine(target, Path.GetFileName(file)));
        }
        foreach (string directory in Directory.GetDirectories(source, "*", SearchOption.TopDirectoryOnly))
        {
            MirrorDirectory(directory, Path.Combine(target, Path.GetFileName(directory)));
        }
    }

    private static void LinkOrCopy(string source, string target)
    {
        try
        {
            if (File.Exists(target))
            {
                FileInfo existing = new(target);
                FileInfo incoming = new(source);
                if (existing.Length == incoming.Length)
                    return;
                File.Delete(target);
            }
            if (!CreateHardLinkW(target, source, IntPtr.Zero))
                File.Copy(source, target, overwrite: true);
        }
        catch
        {
            File.Copy(source, target, overwrite: true);
        }
    }

    private static bool CopyIfChanged(string source, string target)
    {
        try
        {
            if (File.Exists(target) && SameContent(source, target))
                return true;

            string temp = target + ".new";
            File.Copy(source, temp, overwrite: true);
            if (File.Exists(target))
                File.Delete(target);
            File.Move(temp, target);
            return true;
        }
        catch
        {
            return false;
        }
    }

    private static bool SameContent(string left, string right)
    {
        try
        {
            FileInfo a = new(left);
            FileInfo b = new(right);
            if (a.Length != b.Length)
                return false;
            return string.Equals(Sha256(left), Sha256(right), StringComparison.OrdinalIgnoreCase);
        }
        catch
        {
            return false;
        }
    }

    private static string Sha256(string path)
    {
        using FileStream stream = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool CreateHardLinkW(string lpFileName, string lpExistingFileName, IntPtr lpSecurityAttributes);
}
