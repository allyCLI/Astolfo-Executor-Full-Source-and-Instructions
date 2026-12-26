using System.Diagnostics;
using System.IO.Compression;
using System.Net.Http;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;

internal static class Program
{
    // Full self-update channel. The release is public so an installed launcher
    // can update itself without shipping a GitHub token. The signed manifest
    // is the authority: the asset is only accepted when its size and SHA-256
    // match the payload covered by the ECDSA signature below.
    private const string UpdateRepo = "allyCLI/astolfo-executor-updates";
    private const string UpdateManifestAsset = "update.json";
    private const string EcdsaAlgorithm = "ECDSA-P256-SHA256-P1363";
    private const string TrustedReleasePublicKeyPem = """
        -----BEGIN PUBLIC KEY-----
        MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEVmTUVD2UtyZbwXu2tKGVQmk7Rl5b
        7yk6XvlC11JSx3l8Q5lhdgVxLbZ9MJZXhCO14UUtzZkQyKHqS0oSDrHPJA==
        -----END PUBLIC KEY-----
        """;

    private enum UpdateOutcome
    {
        None,
        Available,
        Applied
    }

    private sealed record UpdateManifest(string Version, string Asset, long Size, string Sha256);

    [STAThread]
    private static int Main(string[] args)
    {
        bool smoke = HasArg(args, "--smoke");
        bool checkOnly = HasArg(args, "--update-check");
        bool applyOnly = HasArg(args, "--update-apply");
        bool support = HasArg(args, "--doctor") || HasArg(args, "--module-check");
        bool explicitUpdate = checkOnly || applyOnly;
        bool skipAuto = HasArg(args, "--no-update") || smoke || support ||
                        string.Equals(Environment.GetEnvironmentVariable("ASTOLFO_UPDATED"), "1",
                            StringComparison.Ordinal);

        if (explicitUpdate || !skipAuto)
        {
            try
            {
                UpdateOutcome outcome = RunUpdateAsync(checkOnly, applyOnly, args).GetAwaiter().GetResult();
                if (outcome == UpdateOutcome.Applied)
                    return 0;
                if (checkOnly)
                    return outcome == UpdateOutcome.Available ? 10 : 0;
                if (applyOnly)
                    return 0;
            }
            catch (Exception ex)
            {
                LogUpdate("update check failed: " + ex.Message);
                if (explicitUpdate)
                    return 11;
                // A normal launch never blocks on the update channel.
            }
        }

        TryDeleteBackup();

        string extractionRoot = Path.Combine(
            Path.GetTempPath(), "Astolfo-portable-" + Guid.NewGuid().ToString("N"));

        try
        {
            Directory.CreateDirectory(extractionRoot);
            Assembly assembly = Assembly.GetExecutingAssembly();
            string resourceName = assembly.GetManifestResourceNames()
                .Single(name => name.EndsWith("Astolfo-PortablePayload.zip", StringComparison.OrdinalIgnoreCase));

            using Stream resource = assembly.GetManifestResourceStream(resourceName)
                ?? throw new InvalidOperationException("Portable payload is missing.");
            using var archive = new ZipArchive(resource, ZipArchiveMode.Read, leaveOpen: false);
            archive.ExtractToDirectory(extractionRoot, overwriteFiles: true);

            // The launcher folder is the user-visible home of the portable
            // build: Workspace keeps files written by scripts and saveinstance,
            // Scripts is the default open/save location, and Auto-Execute is
            // scanned after every injection. The host is told about the root
            // through ASTOLFO_ROOT so no path is baked into the exe.
            string root = Path.GetDirectoryName(Environment.ProcessPath) ?? AppContext.BaseDirectory;
            try
            {
                Directory.CreateDirectory(Path.Combine(root, "Workspace"));
                Directory.CreateDirectory(Path.Combine(root, "Auto-Execute"));
                Directory.CreateDirectory(Path.Combine(root, "Scripts"));
            }
            catch
            {
                // A read-only launcher folder: the host falls back to app-data.
                root = string.Empty;
            }

            string hostPath = Path.Combine(extractionRoot, "Astolfo.Core.exe");
            if (!File.Exists(hostPath))
                throw new FileNotFoundException("Astolfo.Core.exe is missing from the portable payload.");

            if (smoke)
            {
                string[] required =
                {
                    "Astolfo Module.dll",
                    "ManualMapper.exe",
                    "decompiler.exe",
                    "Astolfo.Mcp.exe",
                    "Astolfo.Core.exe",
                    "puhh.dll"
                };
                return required.All(file => File.Exists(Path.Combine(extractionRoot, file))) ? 0 : 2;
            }

            // UseShellExecute is required because the host asks for elevation;
            // the launcher folder travels as --root (and ASTOLFO_ROOT for an
            // older host) because the host runs from the temp extraction dir.
            if (root.Length > 0)
                Environment.SetEnvironmentVariable("ASTOLFO_ROOT", root);

            string arguments = "--payload-root " + Quote(extractionRoot) +
                               " --root " + Quote(root);
            if (args.Length > 0)
                arguments += " " + string.Join(' ', args.Select(Quote));
            using Process host = Process.Start(new ProcessStartInfo
            {
                FileName = hostPath,
                Arguments = arguments,
                WorkingDirectory = extractionRoot,
                UseShellExecute = true
            }) ?? throw new InvalidOperationException("Astolfo.Core.exe could not be started.");

            host.WaitForExit();
            return host.ExitCode;
        }
        catch
        {
            return 1;
        }
        finally
        {
            try
            {
                if (Directory.Exists(extractionRoot))
                    Directory.Delete(extractionRoot, recursive: true);
            }
            catch
            {
                // A locked file can be cleaned by the next portable run.
            }
        }
    }

    /// <summary>
    /// Checks the public release channel and, unless this is a check-only run,
    /// downloads and installs the new launcher. The running image is renamed
    /// aside (Windows allows that for an executing file) and the new one is
    /// started with the same arguments. Any failure leaves the current build
    /// untouched and the normal startup continues.
    /// </summary>
    private static async Task<UpdateOutcome> RunUpdateAsync(bool checkOnly, bool applyOnly, string[] args)
    {
        string? processPath = Environment.ProcessPath;
        if (string.IsNullOrWhiteSpace(processPath) ||
            !processPath.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
            return UpdateOutcome.None;

        Version current = Assembly.GetExecutingAssembly().GetName().Version ?? new Version(0, 0, 0, 0);

        // The API and the manifest share one short budget so an offline launch
        // pays a few seconds at most. The binary download has its own timeout.
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(6));
        using HttpClient api = CreateClient(TimeSpan.FromSeconds(6));
        string releaseJson = await api.GetStringAsync(
            $"https://api.github.com/repos/{UpdateRepo}/releases/latest", timeout.Token);

        using JsonDocument release = JsonDocument.Parse(releaseJson);
        JsonElement root = release.RootElement;
        if (!root.TryGetProperty("assets", out JsonElement assets) ||
            assets.ValueKind != JsonValueKind.Array)
        {
            LogUpdate("update: latest release has no assets");
            return UpdateOutcome.None;
        }

        JsonElement? manifestAsset = FindAsset(assets, UpdateManifestAsset);
        if (manifestAsset is null)
        {
            LogUpdate("update: update.json is missing from the latest release");
            return UpdateOutcome.None;
        }

        string manifestUrl = GetString(manifestAsset.Value, "browser_download_url") ?? "";
        if (manifestUrl.Length == 0)
        {
            LogUpdate("update: update.json has no download URL");
            return UpdateOutcome.None;
        }

        string manifestText = await api.GetStringAsync(manifestUrl, timeout.Token);
        if (!TryReadManifest(manifestText, out UpdateManifest manifest))
        {
            LogUpdate("update: signed manifest is invalid");
            return UpdateOutcome.None;
        }

        if (!Version.TryParse(manifest.Version, out Version? remote))
        {
            LogUpdate("update: manifest version is not parseable: " + manifest.Version);
            return UpdateOutcome.None;
        }

        if (remote <= current)
        {
            LogUpdate($"update: up to date ({current})");
            return UpdateOutcome.None;
        }

        LogUpdate($"update: {current} -> {remote} available");
        if (checkOnly)
            return UpdateOutcome.Available;

        JsonElement? exeAsset = FindAsset(assets, manifest.Asset);
        if (exeAsset is null)
        {
            LogUpdate("update: release asset is missing: " + manifest.Asset);
            return UpdateOutcome.None;
        }

        if (exeAsset.Value.TryGetProperty("size", out JsonElement assetSizeElement) &&
            assetSizeElement.TryGetInt64(out long assetSize) && assetSize != manifest.Size)
        {
            LogUpdate("update: release asset size does not match the signed manifest");
            return UpdateOutcome.None;
        }

        string url = GetString(exeAsset.Value, "browser_download_url") ?? "";
        if (url.Length == 0)
        {
            LogUpdate("update: release asset has no download URL");
            return UpdateOutcome.None;
        }

        string directory = Path.GetDirectoryName(processPath) ?? "";
        string temporary = Path.Combine(directory, "Astolfo.update.exe");
        try
        {
            using HttpClient download = CreateClient(TimeSpan.FromMinutes(20));
            using HttpResponseMessage response =
                await download.GetAsync(url, HttpCompletionOption.ResponseHeadersRead);
            response.EnsureSuccessStatusCode();

            long? contentLength = response.Content.Headers.ContentLength;
            if (contentLength.HasValue && contentLength.Value != manifest.Size)
                throw new InvalidDataException("downloaded size header does not match the signed manifest");

            await using (FileStream file = new(temporary, FileMode.Create, FileAccess.Write, FileShare.None,
                             1 << 20, useAsync: true))
                await response.Content.CopyToAsync(file);

            FileInfo info = new(temporary);
            if (info.Length != manifest.Size)
                throw new InvalidDataException($"downloaded size {info.Length} does not match {manifest.Size}");

            string hash;
            await using (FileStream file = File.OpenRead(temporary))
                hash = Convert.ToHexString(await SHA256.HashDataAsync(file));
            if (!hash.Equals(manifest.Sha256, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("downloaded hash does not match the signed manifest");

            string backup = processPath + ".old";
            try { File.Delete(backup); } catch { }
            File.Move(processPath, backup);
            try
            {
                File.Move(temporary, processPath);
            }
            catch
            {
                File.Move(backup, processPath);
                throw;
            }

            LogUpdate($"update: installed {remote}");
            // In normal mode the child continues into the portable startup. In
            // --update-apply mode it only re-checks and exits, so tests never
            // open the host UI.
            StartUpdated(processPath, directory, args, checkOnlyChild: applyOnly);
            return UpdateOutcome.Applied;
        }
        catch
        {
            try { File.Delete(temporary); } catch { }
            throw;
        }
    }

    private static void StartUpdated(string exe, string directory, string[] args, bool checkOnlyChild)
    {
        var childArgs = new System.Collections.Generic.List<string>();
        foreach (string arg in args)
        {
            if (arg is "--update-check" or "--update-apply" or "--no-update")
                continue;
            childArgs.Add(arg);
        }
        // The child must not run the update check again: normal mode continues
        // straight into the portable startup, while --update-apply only
        // re-checks once and exits. A command-line flag is used instead of an
        // environment variable because UseShellExecute (needed for the UAC
        // handoff inside the host) rejects the Environment collection.
        childArgs.Add(checkOnlyChild ? "--update-check" : "--no-update");

        var start = new ProcessStartInfo
        {
            FileName = exe,
            Arguments = string.Join(' ', childArgs.Select(Quote)),
            WorkingDirectory = directory.Length > 0 ? directory : AppContext.BaseDirectory,
            UseShellExecute = true
        };
        Process? child = Process.Start(start);
        if (child is null)
            LogUpdate("update: the updated launcher could not be started");
    }

    private static HttpClient CreateClient(TimeSpan timeout)
    {
        var client = new HttpClient { Timeout = timeout };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Astolfo-Launcher/1.0");
        return client;
    }

    private static JsonElement? FindAsset(JsonElement assets, string name)
    {
        foreach (JsonElement asset in assets.EnumerateArray())
        {
            if (string.Equals(GetString(asset, "name"), name, StringComparison.OrdinalIgnoreCase))
                return asset;
        }
        return null;
    }

    private static string? GetString(JsonElement element, string name) =>
        element.TryGetProperty(name, out JsonElement value) && value.ValueKind == JsonValueKind.String
            ? value.GetString()
            : null;

    private static bool TryReadManifest(string json, out UpdateManifest manifest)
    {
        manifest = default!;
        try
        {
            using JsonDocument wrapper = JsonDocument.Parse(json);
            JsonElement root = wrapper.RootElement;
            string? payload = GetString(root, "payload");
            string? signature = GetString(root, "signature");
            string algorithm = GetString(root, "signature_algorithm") ?? "";
            if (payload is null || signature is null || algorithm != EcdsaAlgorithm)
                return false;

            byte[] payloadBytes = Convert.FromBase64String(payload);
            byte[] signatureBytes = Convert.FromBase64String(signature);
            using ECDsa ecdsa = ECDsa.Create();
            ecdsa.ImportFromPem(TrustedReleasePublicKeyPem);
            if (!ecdsa.VerifyData(payloadBytes, signatureBytes, HashAlgorithmName.SHA256,
                    DSASignatureFormat.IeeeP1363FixedFieldConcatenation))
                return false;

            using JsonDocument document = JsonDocument.Parse(payloadBytes);
            JsonElement body = document.RootElement;
            string? version = GetString(body, "version");
            string? asset = GetString(body, "asset");
            string? sha256 = GetString(body, "sha256");
            long size = body.TryGetProperty("size", out JsonElement sizeElement) &&
                        sizeElement.TryGetInt64(out long parsed)
                ? parsed
                : -1;
            if (string.IsNullOrWhiteSpace(version) || string.IsNullOrWhiteSpace(asset) ||
                string.IsNullOrWhiteSpace(sha256) || size <= 0)
                return false;

            manifest = new UpdateManifest(version, asset, size, sha256.ToUpperInvariant());
            return true;
        }
        catch
        {
            return false;
        }
    }

    private static void TryDeleteBackup()
    {
        try
        {
            string? path = Environment.ProcessPath;
            if (string.IsNullOrEmpty(path))
                return;
            string backup = path + ".old";
            if (File.Exists(backup))
                File.Delete(backup);
        }
        catch
        {
            // The next launch can retry.
        }
    }

    private static void LogUpdate(string message)
    {
        try
        {
            string directory = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Astolfo");
            Directory.CreateDirectory(directory);
            string path = Path.Combine(directory, "launcher.log");
            FileInfo info = new(path);
            if (info.Exists && info.Length > 1_000_000)
                File.Delete(path);
            File.AppendAllText(path,
                $"[{DateTime.Now:yyyy-MM-dd HH:mm:ss}] {message}{Environment.NewLine}");
        }
        catch
        {
            // Logging must never break startup.
        }
    }

    private static bool HasArg(string[] args, string name) =>
        args.Any(arg => string.Equals(arg, name, StringComparison.OrdinalIgnoreCase));

    private static string Quote(string value) =>
        value.Length == 0 || value.Contains(' ')
            ? "\"" + value.Replace("\"", "\\\"") + "\""
            : value;
}
