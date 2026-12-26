using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

internal readonly record struct PolicyState(bool Verified, bool Enabled, string Version, string MinimumVersion,
    string[] RobloxVersions, long Sequence, string Message)
{
    public static PolicyState Unknown(string message) => new(false, true, "", "", Array.Empty<string>(), 0, message);

    /// <summary>Blocks only when a verified policy says so.</summary>
    public string? BlockReason(string clientVersion, string? robloxVersion)
    {
        if (!Verified)
            return null;
        if (!Enabled)
            return "Astolfo is temporarily disabled by the release policy.";
        if (MinimumVersion.Length > 0 && CompareVersions(clientVersion, MinimumVersion) < 0)
            return $"This build ({clientVersion}) is older than the supported {MinimumVersion}.";
        // The signed policy is published for the license site's current package
        // and can lag behind a newer host build. This host is compiled for one
        // exact client build, so that build stays allowed alongside the remote
        // list while unknown Roblox versions are still blocked by the policy.
        bool isLocalBuild = HyperionModes.IsSupportedVersionFolder(robloxVersion);
        if (robloxVersion is { Length: > 0 } && RobloxVersions.Length > 0 && !isLocalBuild &&
            !RobloxVersions.Contains(robloxVersion, StringComparer.OrdinalIgnoreCase))
        {
            return $"Roblox {robloxVersion} is not supported by this release yet.";
        }
        return null;
    }

    private static int CompareVersions(string left, string right)
    {
        string[] a = left.Split('.');
        string[] b = right.Split('.');
        int length = Math.Max(a.Length, b.Length);
        for (int i = 0; i < length; i++)
        {
            int x = i < a.Length && int.TryParse(a[i], out int parsedA) ? parsedA : 0;
            int y = i < b.Length && int.TryParse(b[i], out int parsedB) ? parsedB : 0;
            if (x != y)
                return x.CompareTo(y);
        }
        return 0;
    }
}

/// <summary>
/// Downloads /v1/policy and verifies its ECDSA P-256 signature with the public
/// key shipped in the config.json of the license site. The payload is only
/// trusted after the signature checks out, so a compromised DNS or proxy
/// cannot disable or redirect the release.
/// </summary>
[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal static class PolicyClient
{
    private const string Endpoint = "https://athaya.alwaysdata.net/astolfo/v1/policy";
    private const string PublicKeyPem = """
        -----BEGIN PUBLIC KEY-----
        MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEwq/gg5DfHqf3JCOMHOFmBqqnYZ7c
        eQlVfguVH0EKIfmo0G1omiVNWe0KE7lhMRlpZaKqsMc4Ps5gmz/WQa5E4Q==
        -----END PUBLIC KEY-----
        """;

    private static readonly TimeSpan CacheLifetime = TimeSpan.FromMinutes(10);
    private static readonly HttpClient Http = CreateClient();

    private static readonly object Gate = new();
    private static PolicyState? cached;
    private static DateTime checkedAt;

    public static PolicyState Current
    {
        get
        {
            lock (Gate)
                return cached ?? PolicyState.Unknown("Release policy has not been fetched yet.");
        }
    }

    private static HttpClient CreateClient()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Astolfo-Host");
        return client;
    }

    public static async Task<PolicyState> RefreshAsync(bool force = false)
    {
        lock (Gate)
        {
            if (!force && cached is PolicyState fresh && DateTime.UtcNow - checkedAt < CacheLifetime)
                return fresh;
        }

        PolicyState state;
        try
        {
            string body = await Http.GetStringAsync(Endpoint);
            using JsonDocument document = JsonDocument.Parse(body);
            JsonElement root = document.RootElement;
            string? payload = root.TryGetProperty("payload", out JsonElement payloadElement)
                ? payloadElement.GetString()
                : null;
            string? signature = root.TryGetProperty("signature", out JsonElement signatureElement)
                ? signatureElement.GetString()
                : null;

            if (payload is null || signature is null)
            {
                state = PolicyState.Unknown("Policy response has no payload/signature.");
            }
            else if (!Verify(payload, signature))
            {
                state = PolicyState.Unknown("Policy signature is invalid.");
            }
            else
            {
                state = Parse(payload);
            }
        }
        catch (Exception ex)
        {
            state = PolicyState.Unknown("Policy fetch failed: " + ex.Message);
        }

        lock (Gate)
        {
            cached = state;
            checkedAt = DateTime.UtcNow;
        }
        return state;
    }

    private static bool Verify(string payload, string signature)
    {
        byte[] raw = Convert.FromBase64String(signature);
        if (raw.Length != 64)
            return false;

        using ECDsa ecdsa = ECDsa.Create();
        ecdsa.ImportFromPem(PublicKeyPem);
        try
        {
            // ECDsa.VerifyData expects IEEE P1363 (r||s), which is what the site emits.
            return ecdsa.VerifyData(Encoding.UTF8.GetBytes(payload), raw, HashAlgorithmName.SHA256);
        }
        catch (CryptographicException)
        {
            return false;
        }
    }

    private static PolicyState Parse(string payload)
    {
        using JsonDocument document = JsonDocument.Parse(payload);
        JsonElement root = document.RootElement;

        long sequence = root.TryGetProperty("sequence", out JsonElement sequenceElement) && sequenceElement.TryGetInt64(out long parsedSequence)
            ? parsedSequence
            : 0;
        bool enabled = !root.TryGetProperty("enabled", out JsonElement enabledElement) || enabledElement.GetBoolean();
        string version = root.TryGetProperty("version", out JsonElement versionElement) ? versionElement.GetString() ?? "" : "";
        string minimum = root.TryGetProperty("min_supported_version", out JsonElement minimumElement)
            ? minimumElement.GetString() ?? ""
            : "";

        var versions = new List<string>();
        if (root.TryGetProperty("roblox_versions", out JsonElement versionsElement) &&
            versionsElement.ValueKind == JsonValueKind.Array)
        {
            foreach (JsonElement item in versionsElement.EnumerateArray())
            {
                string? value = item.GetString();
                if (!string.IsNullOrWhiteSpace(value))
                    versions.Add(value);
            }
        }

        string message = enabled
            ? $"Policy {version} (sequence {sequence}) verified."
            : $"Policy {version} disabled this release.";
        return new PolicyState(true, enabled, version, minimum, versions.ToArray(), sequence, message);
    }
}
