using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

internal readonly record struct McpReleaseIntegrityResult(bool Ok, string Message);

[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal static class McpReleaseIntegrity
{
    private const string ManifestName = "release-manifest.json";
    private const string Algorithm = "ECDSA-P256-SHA256-P1363";
    private const string PublicKeyPem = """
        -----BEGIN PUBLIC KEY-----
        MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEVmTUVD2UtyZbwXu2tKGVQmk7Rl5b
        7yk6XvlC11JSx3l8Q5lhdgVxLbZ9MJZXhCO14UUtzZkQyKHqS0oSDrHPJA==
        -----END PUBLIC KEY-----
        """;

    public static McpReleaseIntegrityResult Validate()
    {
        string manifestPath = Path.Combine(AppContext.BaseDirectory, ManifestName);
        if (!File.Exists(manifestPath))
            return new(true, "no release manifest (developer build)");

        try
        {
            using JsonDocument wrapper = JsonDocument.Parse(File.ReadAllText(manifestPath, Encoding.UTF8));
            JsonElement root = wrapper.RootElement;
            string payloadText = root.GetProperty("payload").GetString() ?? "";
            string signature = root.GetProperty("signature").GetString() ?? "";
            string algorithm = root.GetProperty("signature_algorithm").GetString() ?? "";
            byte[] payloadBytes = Convert.FromBase64String(payloadText);
            bool requireSignature = string.Equals(
                Environment.GetEnvironmentVariable("ASTOLFO_REQUIRE_SIGNED_MANIFEST"), "1",
                StringComparison.Ordinal);

            if (signature.Length > 0)
            {
                if (!string.Equals(algorithm, Algorithm, StringComparison.Ordinal))
                    return new(false, "unknown release signature algorithm");
                using ECDsa ecdsa = ECDsa.Create();
                ecdsa.ImportFromPem(PublicKeyPem);
                if (!ecdsa.VerifyData(payloadBytes, Convert.FromBase64String(signature),
                    HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation))
                    return new(false, "release manifest signature is invalid");
            }
            else if (requireSignature)
            {
                return new(false, "release manifest is unsigned");
            }

            using JsonDocument payload = JsonDocument.Parse(payloadBytes);
            JsonElement? entry = null;
            foreach (JsonElement candidate in payload.RootElement.GetProperty("files").EnumerateArray())
            {
                if (string.Equals(candidate.GetProperty("path").GetString(), "Astolfo.Mcp.exe", StringComparison.OrdinalIgnoreCase))
                {
                    entry = candidate;
                    break;
                }
            }
            if (entry is null)
                return new(false, "MCP is absent from the release manifest");

            string executable = Path.Combine(AppContext.BaseDirectory, "Astolfo.Mcp.exe");
            long size = new FileInfo(executable).Length;
            string hash = Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(executable)));
            if (size != entry.Value.GetProperty("size").GetInt64() ||
                !string.Equals(hash, entry.Value.GetProperty("sha256").GetString(), StringComparison.OrdinalIgnoreCase))
                return new(false, "Astolfo.Mcp.exe hash mismatch");

            return new(true, signature.Length > 0 ? "signed release verified" : "hash-only release verified");
        }
        catch (Exception ex)
        {
            return new(false, ex.Message);
        }
    }
}
