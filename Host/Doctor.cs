using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

/// <summary>
/// Support report for a machine we cannot touch. The host is the only part of
/// the product that can see the module, the license state and the Roblox
/// install at once, so "Astolfo.exe --doctor" writes one plain-text file with
/// everything needed to explain a crash that only reproduces elsewhere.
/// </summary>
internal static class Doctor
{
    private static readonly string[] RuntimeDlls =
    {
        "vcruntime140.dll",
        "vcruntime140_1.dll",
        "msvcp140.dll",
        "d3dcompiler_47.dll",
        "d3d11.dll"
    };

    // Only these come from the VC++ redistributable; the rest are inbox.
    private static readonly string[] ShippedRuntimeDlls =
    {
        "vcruntime140.dll",
        "vcruntime140_1.dll",
        "msvcp140.dll"
    };

    public static int Run()
    {
        var text = new StringBuilder();
        void Line(string value = "") => text.AppendLine(value);

        string payloadRoot = LaunchOptions.PayloadRoot ?? AppContext.BaseDirectory;
        string? processPath = Environment.ProcessPath;

        Line("Astolfo doctor");
        Line("generated: " + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss zzz"));
        Line("host exe: " + (processPath ?? "<unknown>"));
        Line("host version: " + HostVersion());
        Line("payload root: " + payloadRoot);
        Line("data root: " + (LaunchOptions.Root ?? DataFolder()));
        Line("elevated: " + IsElevated());
        Line("machine: " + Environment.MachineName + " / " + Environment.UserName);
        Line("os: " + RuntimeInformation.OSDescription + " (" + RuntimeInformation.OSArchitecture + ")");
        Line("runtime: .NET " + Environment.Version + ", processors: " + Environment.ProcessorCount);
        Line();

        ReleaseIntegrityResult integrity = ReleaseIntegrity.Validate(payloadRoot, requireSignature: false);
        Line("integrity: " + (integrity.Ok ? "ok" : "FAILED - " + integrity.Message));
        Line();

        Line("--- Roblox ---");
        string? robloxFolder = null;
        foreach (Process process in SafeProcesses())
        {
            try
            {
                if (!process.ProcessName.StartsWith("RobloxPlayerBeta", StringComparison.OrdinalIgnoreCase))
                    continue;
                string? path = process.MainModule?.FileName;
                Line("running: pid " + process.Id + " " + (path ?? "<path denied>") +
                     " version " + (path is null ? "?" : FileVersion(path)));
                robloxFolder ??= path is null ? null : Path.GetDirectoryName(path);
            }
            catch
            {
                // A protected process can deny the module path.
            }
            finally
            {
                process.Dispose();
            }
        }

        foreach (string versionFolder in InstalledRobloxFolders())
        {
            string exe = Path.Combine(versionFolder, "RobloxPlayerBeta.exe");
            Line("installed: " + versionFolder + " version " + FileVersion(exe));
            robloxFolder ??= versionFolder;
        }
        if (robloxFolder is null)
            Line("installed: none found under LOCALAPPDATA");
        Line();

        Line("--- native dependencies ---");
        string cacheFolder = DllInjector.LocalDataDirectory;
        int shipped = 0;
        foreach (string name in RuntimeDlls)
        {
            string system = Path.Combine(Environment.SystemDirectory, name);
            string payload = Path.Combine(payloadRoot, name);
            string cache = cacheFolder.Length == 0 ? "" : Path.Combine(cacheFolder, name);
            string beside = robloxFolder is null ? "" : Path.Combine(robloxFolder, name);
            if (File.Exists(payload))
                shipped++;
            Line(name + ": system32=" + Present(system) +
                 " payload=" + Present(payload) +
                 " module-dir=" + Present(cache) +
                 " roblox=" + Present(beside));
        }
        // The mapper resolves an import from the module folder, then from its
        // own folder, then from the system path, and fails with the DLL name
        // when none of them has it. Shipping the VC++ runtime makes a clean
        // Windows install work without the redistributable.
        Line("shipped runtime: " + ShippedRuntimeDlls.Count(name => File.Exists(Path.Combine(payloadRoot, name))) +
             "/" + ShippedRuntimeDlls.Length + " present in the payload (" + shipped + " files total)");
        Line();

        Line("--- module ---");
        string modulePath = new DllInjector().DefaultModulePath;
        Line("resolution: " + DllInjector.DescribeResolution());
        Line("module: " + Describe(modulePath));
        Line("payload: " + Describe(DllInjector.PayloadPath(DllInjector.ModuleFileName)));
        Line("mapper: " + Describe(DllInjector.ManualMapperPath));
        Line("cache: " + Describe(DllInjector.CachePath));
        Line("decompiler: " + Describe(Path.Combine(DllInjector.LocalDataDirectory, "decompiler.exe")));
        Line();

        Line("--- license ---");
        Line("key stored: " + (LicenseClient.TryGetKey(out _) ? "yes" : "no"));
        string folder = DataFolder();
        Line("license files: " + string.Join(", ",
            new[] { "license.bin", "license.cache", "port.token" }
                .Select(name => name + "=" + (File.Exists(Path.Combine(folder, name)) ? "yes" : "no"))));
        Line();

        Line("--- launcher log ---");
        Line(Tail(Path.Combine(folder, "launcher.log"), 20));
        Line();

        Line("--- module log (tail) ---");
        Line(Tail(Path.Combine(folder, "Logs.log"), 120));

        Directory.CreateDirectory(folder);
        string report = Path.Combine(folder, "doctor.txt");
        try
        {
            File.WriteAllText(report, text.ToString(), new UTF8Encoding(false));
        }
        catch (Exception ex)
        {
            MessageBox.Show("Could not write the report:\n\n" + ex.Message, "Astolfo",
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }

        MessageBox.Show(
            "Support report saved:\n\n" + report,
            "Astolfo doctor",
            MessageBoxButtons.OK,
            MessageBoxIcon.Information);
        return 0;
    }

    /// <summary>Resolves the module the injector would use, without injecting.</summary>
    public static int RunModuleCheck()
    {
        string status = DllInjector.DescribeResolution();
        string module = new DllInjector().DefaultModulePath;
        MessageBox.Show(
            "Module resolution: " + status + "\n\n" +
            "Module: " + Describe(module),
            "Astolfo module check",
            MessageBoxButtons.OK,
            MessageBoxIcon.Information);
        return 0;
    }

    private static string DataFolder()
    {
        string root = LaunchOptions.Root ?? string.Empty;
        if (root.Length > 0)
            return root;
        return Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Astolfo");
    }

    private static IEnumerable<string> InstalledRobloxFolders()
    {
        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        foreach (string versions in SafeDirectories(Path.Combine(local, "Bloxstrap"))
                     .Concat(SafeDirectories(Path.Combine(local, "Fishstrap")))
                     .Select(vendor => Path.Combine(vendor, "Versions")))
        {
            foreach (string folder in SafeDirectories(versions))
            {
                string name = Path.GetFileName(folder);
                if (name.StartsWith("version-", StringComparison.OrdinalIgnoreCase) &&
                    File.Exists(Path.Combine(folder, "RobloxPlayerBeta.exe")))
                    yield return folder;
            }
        }
    }

    private static IEnumerable<string> SafeDirectories(string path)
    {
        try
        {
            return Directory.Exists(path) ? Directory.GetDirectories(path) : Array.Empty<string>();
        }
        catch
        {
            return Array.Empty<string>();
        }
    }

    private static IEnumerable<Process> SafeProcesses()
    {
        try
        {
            return Process.GetProcesses();
        }
        catch
        {
            return Array.Empty<Process>();
        }
    }

    private static string Present(string path)
    {
        try
        {
            return File.Exists(path) ? FileVersion(path) : "MISSING";
        }
        catch
        {
            return "MISSING";
        }
    }

    private static string Describe(string path)
    {
        try
        {
            if (!File.Exists(path))
                return path + " (missing)";
            FileInfo info = new(path);
            using FileStream stream = File.OpenRead(path);
            return path + " size=" + info.Length +
                   " sha256=" + Convert.ToHexString(SHA256.HashData(stream)) +
                   " version=" + FileVersion(path) +
                   " modified=" + info.LastWriteTimeUtc.ToString("yyyy-MM-dd HH:mm:ss") + "Z";
        }
        catch (Exception ex)
        {
            return path + " (error: " + ex.Message + ")";
        }
    }

    private static string FileVersion(string path)
    {
        try
        {
            FileVersionInfo info = FileVersionInfo.GetVersionInfo(path);
            return info.FileVersion ?? "?";
        }
        catch
        {
            return "?";
        }
    }

    private static string Tail(string path, int lines)
    {
        try
        {
            if (!File.Exists(path))
                return "<missing: " + path + ">";
            List<string> all = new();
            using (FileStream stream = new(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
            using (var reader = new StreamReader(stream))
            {
                string? line;
                while ((line = reader.ReadLine()) is not null)
                {
                    all.Add(line);
                    if (all.Count > 4000)
                        all.RemoveRange(0, 1000);
                }
            }
            int skip = Math.Max(0, all.Count - lines);
            return string.Join(Environment.NewLine, all.Skip(skip));
        }
        catch (Exception ex)
        {
            return "<error: " + ex.Message + ">";
        }
    }

    private static string HostVersion()
    {
        Assembly assembly = Assembly.GetExecutingAssembly();
        string? informational = assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?
            .InformationalVersion;
        return (informational ?? assembly.GetName().Version?.ToString() ?? "?") +
               " file=" + (Environment.ProcessPath is { } path ? FileVersion(path) : "?");
    }

    private static bool IsElevated()
    {
        try
        {
            using var identity = System.Security.Principal.WindowsIdentity.GetCurrent();
            var principal = new System.Security.Principal.WindowsPrincipal(identity);
            return principal.IsInRole(System.Security.Principal.WindowsBuiltInRole.Administrator);
        }
        catch
        {
            return false;
        }
    }
}
