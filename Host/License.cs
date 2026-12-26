using System.Net.Http.Json;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

internal readonly record struct LicenseState(bool Ok, string Message, long Expires)
{
    public static LicenseState Denied(string message) => new(false, message, 0);
}

internal readonly record struct DeviceResetResult(bool Ok, string Message);

/// <summary>
/// Calls the same license endpoint the website uses. The key is bound to the
/// machine's device id, so copying the DLL (or the key file) to another PC
/// does not work. Successful answers are cached for a few minutes to keep the
/// auto-inject timer from hammering the API.
/// </summary>
[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal static class LicenseClient
{
    private const string EndpointRoot = "https://athaya.alwaysdata.net/astolfo/v1";
    private const string Endpoint = EndpointRoot + "/license";
    private const string Project = "astolfo-xs";
    // The invite is a second, host-side gate. The plaintext is not shipped in
    // the UI; the host checks a salted PBKDF2-HMAC-SHA256 digest instead of an
    // unsalted SHA-256 of the code.
    private const string InviteSaltBase64 = "Izv3op6qrsU0TYuIaD8kFA==";
    private const int InviteIterations = 200_000;
    private const string InviteHashHex =
        "4f17b9afbc18459e10e30ed99e6625d8de9ecf736e9d8139bcfba7362bf47bb0";
    public const string ClientVersion = "1.2.3";
    private static readonly TimeSpan CacheLifetime = TimeSpan.FromMinutes(10);
    private static readonly TimeSpan OfflineCacheLifetime = TimeSpan.FromHours(72);

    // The site currently returns 404 for both reset routes. Keep the request
    // implementation ready, but require an explicit source change before a
    // client can ever send a device-reset request.
    public const bool DeviceResetApiEnabled = false;
    private static readonly string[] DeviceResetRoutes = ["recover", "reset"];

    private static readonly HttpClient Http = CreateClient();
    private static readonly object Gate = new();
    private static CachedLicense? cached;

    public static string RootPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Astolfo");

    // The module reads the same DPAPI-protected blob. The raw key is never
    // persisted in the browser profile, logs, or a plaintext file.
    public static string KeyPath => Path.Combine(RootPath, "license.bin");
    private static string LegacyKeyPath => Path.Combine(RootPath, "license.txt");
    public static string DevFlagPath => Path.Combine(RootPath, "dev.flag");
    private static string CachePath => Path.Combine(RootPath, "license.cache");

    public static bool IsInviteValid(string invite)
    {
        invite = invite.Trim().ToLowerInvariant();
        if (invite.Length == 0)
            return false;
        byte[] actual = Rfc2898DeriveBytes.Pbkdf2(
            invite, Convert.FromBase64String(InviteSaltBase64), InviteIterations,
            HashAlgorithmName.SHA256, 32);
        byte[] expected = Convert.FromHexString(InviteHashHex);
        return CryptographicOperations.FixedTimeEquals(actual, expected);
    }

    public static string DeviceId { get; } = HardwareId.Compute();

    public static bool TryGetKey(out string key)
    {
        TryReadKey(out key);
        return key.Length > 0;
    }

    /// <summary>Stores the key the module will also read, then re-checks it.</summary>
    public static async Task<LicenseState> ActivateAsync(string key)
    {
        key = key.Trim();
        if (key.Length == 0)
            return LicenseState.Denied("Enter a license key.");

        byte[]? previous = null;
        try
        {
            Directory.CreateDirectory(RootPath);
            if (File.Exists(KeyPath))
                previous = File.ReadAllBytes(KeyPath);
            if (!StoreKey(key))
                return LicenseState.Denied("Could not protect the license key.");
        }
        catch
        {
            return LicenseState.Denied("Could not save the license key.");
        }

        LicenseState state = await CheckAsync(force: true);
        if (!state.Ok)
        {
            // A typo at the login screen must not overwrite a previously
            // working key with an invalid one.
            try
            {
                if (previous is not null)
                    File.WriteAllBytes(KeyPath, previous);
                else if (File.Exists(KeyPath))
                    File.Delete(KeyPath);
            }
            catch
            {
                // The server already denied this key; nothing else to do.
            }
        }
        return state;
    }

    private static HttpClient CreateClient()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Astolfo-Host");
        return client;
    }

    public static async Task<LicenseState> CheckAsync(bool force = false)
    {
#if ASTOLFO_DEV
        if (File.Exists(DevFlagPath))
            return new(true, "Developer mode (dev.flag)", long.MaxValue);
#endif

        lock (Gate)
        {
            if (!force && cached is CachedLicense entry &&
                DateTime.UtcNow - entry.CheckedAt < CacheLifetime)
            {
                return entry.State;
            }
        }

        TryReadKey(out string key);

        if (key.Length == 0)
            return Remember(LicenseState.Denied("License key not found. Enter your key above."));

        string keyHash = HashKey(key);
        if (!force && ReadCache(keyHash, CacheLifetime) is LicenseState fresh)
            return Remember(fresh);

        try
        {
            // Keep the request shape identical to the native module and the
            // public website API. The endpoint currently answers 400 "Invalid
            // license challenge" when an unsolicited nonce is sent, so only the
            // four documented fields belong here.
            var request = new JsonObject
            {
                ["project"] = Project,
                ["key"] = key,
                ["client_version"] = ClientVersion,
                ["device_id"] = DeviceId
            };

            using HttpResponseMessage response = await Http.PostAsJsonAsync(Endpoint, request);
            string body = await response.Content.ReadAsStringAsync();

            JsonNode? node;
            try
            {
                node = JsonNode.Parse(body);
            }
            catch
            {
                return Remember(OfflineOrDenied("License server returned an invalid response."));
            }

            bool active = node?["active"]?.GetValue<bool>() ?? false;
            string? reasonNode = node?["reason"]?.GetValue<string>();
            string reason = reasonNode ?? "invalid";
            string? project = node?["project"]?.GetValue<string>();
            long expires = node?["expires"]?.GetValue<long>() ?? 0;
            string? errorText = node?["error"]?.GetValue<string>();

            if (!response.IsSuccessStatusCode || !active)
            {
                if (IsTerminalReason(reason))
                    DeleteCache();
                if (reasonNode is null && !string.IsNullOrWhiteSpace(errorText))
                    return Remember(LicenseState.Denied("License server error: " + errorText));
                return Remember(LicenseState.Denied(Describe(reason)));
            }

            if (project is not null && !string.Equals(project, Project, StringComparison.Ordinal))
            {
                DeleteCache();
                return Remember(LicenseState.Denied($"License is for another project ({project})."));
            }

            if (expires <= DateTimeOffset.UtcNow.ToUnixTimeMilliseconds())
            {
                DeleteCache();
                return Remember(LicenseState.Denied("License expired."));
            }

            WriteCache(keyHash, expires);
            return Remember(new LicenseState(true, $"Licensed until {FormatExpiry(expires)}", expires));
        }
        catch (Exception ex)
        {
            DebugLog("license check failed: " + ex.Message);
            return Remember(OfflineOrDenied("License server is unreachable."));
        }
    }

    /// <summary>Status line for the UI; never hits the network.</summary>
    public static LicenseState Current()
    {
#if ASTOLFO_DEV
        if (File.Exists(DevFlagPath))
            return new(true, "Developer mode (dev.flag)", long.MaxValue);
#endif
        lock (Gate)
            return cached?.State ?? LicenseState.Denied("License not checked yet.");
    }

    private static LicenseState OfflineOrDenied(string reason)
    {
        TryReadKey(out string key);

        if (key.Length > 0 && ReadCache(HashKey(key), OfflineCacheLifetime) is LicenseState cachedLicense)
        {
            DebugLog("license: " + reason + " using cached license");
            return cachedLicense;
        }

        return LicenseState.Denied($"{reason} Offline license window expired; connect to the license server.");
    }

    private static LicenseState? ReadCache(string keyHash, TimeSpan maxAge)
    {
        try
        {
            if (!File.Exists(CachePath))
                return null;

            byte[] encrypted = File.ReadAllBytes(CachePath);
            if (encrypted.Length == 0)
                return null;

            byte[] plain = ProtectedData.Unprotect(
                encrypted, optionalEntropy: null, DataProtectionScope.CurrentUser);
            using JsonDocument document = JsonDocument.Parse(Encoding.UTF8.GetString(plain));
            JsonElement root = document.RootElement;
            string? storedHash = root.TryGetProperty("key", out JsonElement keyElement) ? keyElement.GetString() : null;
            string? storedDevice = root.TryGetProperty("device", out JsonElement deviceElement) ? deviceElement.GetString() : null;
            long expires = root.TryGetProperty("expires", out JsonElement expiresElement) ? expiresElement.GetInt64() : 0;
            long checkedAt = root.TryGetProperty("checked", out JsonElement checkedElement) ? checkedElement.GetInt64() : 0;

            if (storedHash != keyHash || storedDevice != DeviceId)
                return null;
            if (expires <= DateTimeOffset.UtcNow.ToUnixTimeMilliseconds())
                return null;

            if (checkedAt <= 0)
                return null;

            var age = DateTimeOffset.UtcNow - DateTimeOffset.FromUnixTimeMilliseconds(checkedAt);
            if (age < TimeSpan.Zero || age > maxAge)
                return null;

            return new LicenseState(true, $"Licensed until {FormatExpiry(expires)}", expires);
        }
        catch
        {
            return null;
        }
    }

    private static void WriteCache(string keyHash, long expires)
    {
        string temporary = CachePath + ".tmp";
        try
        {
            Directory.CreateDirectory(RootPath);
            var payload = new JsonObject
            {
                ["key"] = keyHash,
                ["device"] = DeviceId,
                ["expires"] = expires,
                ["checked"] = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds()
            };
            byte[] plain = Encoding.UTF8.GetBytes(payload.ToJsonString());
            byte[] encrypted = ProtectedData.Protect(
                plain, optionalEntropy: null, DataProtectionScope.CurrentUser);
            File.WriteAllBytes(temporary, encrypted);
            File.Move(temporary, CachePath, overwrite: true);
        }
        catch
        {
            // Cache is an optimisation; the server stays authoritative.
            try { if (File.Exists(temporary)) File.Delete(temporary); } catch { }
        }
    }

    private static void DeleteCache()
    {
        try { if (File.Exists(CachePath)) File.Delete(CachePath); } catch { }
    }

    public static async Task<DeviceResetResult> ResetDeviceAsync()
    {
        if (!IsDeviceResetApiEnabled())
            return new(false, "Contact support to reset the device.");

        if (!TryGetKey(out string key))
            return new(false, "License key not found. Enter your key first.");

        var request = new JsonObject
        {
            ["project"] = Project,
            ["key"] = key,
            ["device_id"] = DeviceId
        };

        try
        {
            foreach (string route in DeviceResetRoutes)
            {
                using HttpResponseMessage response = await Http.PostAsJsonAsync(
                    $"{EndpointRoot}/{route}", request);
                if ((int)response.StatusCode is 404 or 405)
                    continue;
                if (!response.IsSuccessStatusCode)
                    return new(false, "Device reset was rejected by the license service.");

                DeleteCache();
                return new(true, "Device reset accepted. Checking license…");
            }
        }
        catch
        {
            return new(false, "License service is unreachable. Try again later.");
        }

        return new(false, "Contact support to reset the device.");
    }

    private static bool IsDeviceResetApiEnabled() => DeviceResetApiEnabled;

    private static LicenseState Remember(LicenseState state)
    {
        lock (Gate)
            cached = new CachedLicense(state, DateTime.UtcNow);
        return state;
    }

    private static string Describe(string reason) => reason switch
    {
        "invalid" => "License key is invalid.",
        "revoked" => "License was revoked.",
        "expired" => "License expired.",
        "service_disabled" => "License service is disabled.",
        "update_required" => "Update Astolfo to the latest version.",
        "client_version_required" => "This Astolfo build is no longer supported.",
        _ => "License verification was denied."
    };

    private static bool IsTerminalReason(string reason) => reason is
        "revoked" or "expired" or "service_disabled";

    private static string FormatExpiry(long ms) =>
        DateTimeOffset.FromUnixTimeMilliseconds(ms).ToLocalTime().ToString("yyyy-MM-dd HH:mm");

    private static string HashKey(string key) =>
        Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(key))).ToLowerInvariant();

    private static bool TryReadKey(out string key)
    {
        key = string.Empty;
        try
        {
            if (File.Exists(KeyPath) && TryUnprotect(File.ReadAllBytes(KeyPath), out byte[] plain))
            {
                key = Encoding.UTF8.GetString(plain).Trim();
                return key.Length > 0;
            }

            // One-time migration for installations created by the previous
            // build. The old plaintext file is removed after successful
            // protection and is never copied into the WebView or logs.
            if (!File.Exists(LegacyKeyPath))
                return false;

            string legacy = File.ReadAllText(LegacyKeyPath).Trim();
            if (legacy.Length == 0 || !StoreKey(legacy))
                return false;

            try { File.Delete(LegacyKeyPath); } catch { }
            key = legacy;
            return true;
        }
        catch
        {
            key = string.Empty;
            return false;
        }
    }

    private static bool StoreKey(string key)
    {
        byte[] plain = Encoding.UTF8.GetBytes(key);
        if (!TryProtect(plain, out byte[] protectedKey))
            return false;

        string temporary = KeyPath + ".tmp";
        File.WriteAllBytes(temporary, protectedKey);
        File.Move(temporary, KeyPath, overwrite: true);
        try { if (File.Exists(LegacyKeyPath)) File.Delete(LegacyKeyPath); } catch { }
        return true;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct DataBlob
    {
        public int Length;
        public IntPtr Data;
    }

    [DllImport("Crypt32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool CryptProtectData(
        ref DataBlob dataIn, string? description, IntPtr optionalEntropy, string? reserved,
        IntPtr prompt, uint flags, ref DataBlob dataOut);

    [DllImport("Crypt32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern bool CryptUnprotectData(
        ref DataBlob dataIn, IntPtr description, IntPtr optionalEntropy, string? reserved,
        IntPtr prompt, uint flags, ref DataBlob dataOut);

    [DllImport("Kernel32.dll")]
    private static extern IntPtr LocalFree(IntPtr memory);

    private static bool TryProtect(byte[] plain, out byte[] protectedKey)
    {
        protectedKey = Array.Empty<byte>();
        IntPtr inputMemory = Marshal.AllocHGlobal(plain.Length);
        try
        {
            Marshal.Copy(plain, 0, inputMemory, plain.Length);
            var input = new DataBlob { Length = plain.Length, Data = inputMemory };
            var output = new DataBlob();
            if (!CryptProtectData(ref input, null, IntPtr.Zero, null, IntPtr.Zero, 0, ref output))
                return false;

            try
            {
                protectedKey = new byte[output.Length];
                Marshal.Copy(output.Data, protectedKey, 0, output.Length);
                return true;
            }
            finally { if (output.Data != IntPtr.Zero) LocalFree(output.Data); }
        }
        finally { Marshal.FreeHGlobal(inputMemory); }
    }

    private static bool TryUnprotect(byte[] protectedKey, out byte[] plain)
    {
        plain = Array.Empty<byte>();
        if (protectedKey.Length == 0)
            return false;

        IntPtr inputMemory = Marshal.AllocHGlobal(protectedKey.Length);
        try
        {
            Marshal.Copy(protectedKey, 0, inputMemory, protectedKey.Length);
            var input = new DataBlob { Length = protectedKey.Length, Data = inputMemory };
            var output = new DataBlob();
            if (!CryptUnprotectData(ref input, IntPtr.Zero, IntPtr.Zero, null, IntPtr.Zero, 0, ref output))
                return false;

            try
            {
                plain = new byte[output.Length];
                Marshal.Copy(output.Data, plain, 0, output.Length);
                return true;
            }
            finally { if (output.Data != IntPtr.Zero) LocalFree(output.Data); }
        }
        finally { Marshal.FreeHGlobal(inputMemory); }
    }

    private static void DebugLog(string text)
    {
        try
        {
            string folder = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Astolfo", "workspace");
            Directory.CreateDirectory(folder);
            File.AppendAllText(Path.Combine(folder, "host-debug.log"),
                $"{DateTime.Now:HH:mm:ss.fff} {text}{Environment.NewLine}");
        }
        catch
        {
            // Diagnostics must never break the host.
        }
    }

    private readonly record struct CachedLicense(LicenseState State, DateTime CheckedAt);
}

internal static class HardwareId
{
    private const string Fallback = "fallback";

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct HwProfileInfo
    {
        public uint Size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 39)] public string Guid;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)] public string Name;
    }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool GetCurrentHwProfileW(ref HwProfileInfo info);

    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    private static extern bool GetComputerNameA([Out] byte[] buffer, ref uint size);

    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    private static extern bool GetVolumeInformationA(string root, byte[]? volumeName, uint volumeNameSize,
        out uint serial, out uint maxComponent, out uint flags, byte[]? fileSystemName, uint fileSystemNameSize);

    public static string Compute()
    {
        var info = new HwProfileInfo { Size = (uint)Marshal.SizeOf<HwProfileInfo>() };
        var clean = new StringBuilder();
        if (GetCurrentHwProfileW(ref info))
        {
            foreach (char c in info.Guid)
            {
                if (c is not ('{' or '}' or '-'))
                    clean.Append(c);
            }
        }

        if (clean.Length == 0)
            clean.Append(Fallback);

        var name = new byte[256];
        uint nameLength = (uint)name.Length;
        if (!GetComputerNameA(name, ref nameLength))
            nameLength = 0;

        uint serial = 0;
        GetVolumeInformationA("C:\\", null, 0, out serial, out _, out _, null, 0);

        var payload = new byte[clean.Length + nameLength + sizeof(uint)];
        int offset = Encoding.ASCII.GetBytes(clean.ToString(), payload);
        Array.Copy(name, 0, payload, offset, nameLength);
        offset += (int)nameLength;
        BitConverter.TryWriteBytes(payload.AsSpan(offset), serial);

        return Convert.ToHexString(SHA256.HashData(payload)).ToLowerInvariant();
    }
}
