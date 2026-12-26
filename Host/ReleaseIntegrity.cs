using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

internal readonly record struct ReleaseIntegrityResult(bool Ok, bool ManifestPresent, bool SignatureVerified, string Message)
{
    public static ReleaseIntegrityResult Development(string message) => new(true, false, false, message);
}

/// <summary>
/// Verifies the release manifest placed beside the host by the portable packager.
/// The manifest contains a signed, base64-encoded payload so the exact bytes
/// covered by the site signature are unambiguous. Hash checks still protect
/// every bundled file when a local development package has no signature yet.
/// </summary>
internal static class ReleaseIntegrity
{
    private const string ManifestName = "release-manifest.json";
    private const string EcdsaAlgorithm = "ECDSA-P256-SHA256-P1363";
    private const string TrustedReleasePublicKeyPem = """
        -----BEGIN PUBLIC KEY-----
        MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEVmTUVD2UtyZbwXu2tKGVQmk7Rl5b
        7yk6XvlC11JSx3l8Q5lhdgVxLbZ9MJZXhCO14UUtzZkQyKHqS0oSDrHPJA==
        -----END PUBLIC KEY-----
        """;

    public static ReleaseIntegrityResult Validate(string directory, bool requireSignature)
    {
        string manifestPath = Path.Combine(directory, ManifestName);
        if (!File.Exists(manifestPath))
            return ReleaseIntegrityResult.Development("release-manifest.json is not present (developer build)");

        try
        {
            using JsonDocument wrapper = JsonDocument.Parse(File.ReadAllText(manifestPath, Encoding.UTF8));
            JsonElement root = wrapper.RootElement;
            string? encodedPayload = GetString(root, "payload");
            string? signature = GetString(root, "signature");
            string algorithm = GetString(root, "signature_algorithm") ?? "";
            if (string.IsNullOrWhiteSpace(encodedPayload))
                return Fail("release manifest has no payload");

            byte[] payloadBytes;
            try
            {
                payloadBytes = Convert.FromBase64String(encodedPayload);
            }
            catch (FormatException)
            {
                return Fail("release manifest payload is not valid base64");
            }

            bool signatureVerified = false;
            if (!string.IsNullOrWhiteSpace(signature))
            {
                if (!string.Equals(algorithm, EcdsaAlgorithm, StringComparison.Ordinal))
                    return Fail("release manifest uses an unknown signature algorithm");

                byte[] signatureBytes = Convert.FromBase64String(signature);
                using ECDsa ecdsa = ECDsa.Create();
                ecdsa.ImportFromPem(TrustedReleasePublicKeyPem);
                signatureVerified = ecdsa.VerifyData(
                    payloadBytes,
                    signatureBytes,
                    HashAlgorithmName.SHA256,
                    DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
                if (!signatureVerified)
                    return Fail("release manifest signature is invalid");
            }
            else if (requireSignature)
            {
                return Fail("release manifest is unsigned");
            }

            using JsonDocument payload = JsonDocument.Parse(payloadBytes);
            JsonElement payloadRoot = payload.RootElement;
            if (!payloadRoot.TryGetProperty("files", out JsonElement files) ||
                files.ValueKind != JsonValueKind.Array)
            {
                return Fail("release manifest has no file list");
            }

            int checkedFiles = 0;
            string baseDirectory = Path.GetFullPath(directory) + Path.DirectorySeparatorChar;
            foreach (JsonElement entry in files.EnumerateArray())
            {
                string? relativePath = GetString(entry, "path");
                string? expectedHash = GetString(entry, "sha256");
                long expectedSize = entry.TryGetProperty("size", out JsonElement sizeElement) &&
                    sizeElement.TryGetInt64(out long parsedSize) ? parsedSize : -1;
                if (string.IsNullOrWhiteSpace(relativePath) || string.IsNullOrWhiteSpace(expectedHash) || expectedSize < 0)
                    return Fail("release manifest contains an invalid file entry");
                if (Path.IsPathRooted(relativePath) || relativePath.Contains("..", StringComparison.Ordinal))
                    return Fail("release manifest contains an unsafe path");

                string fullPath = Path.GetFullPath(Path.Combine(directory, relativePath));
                if (!fullPath.StartsWith(baseDirectory, StringComparison.OrdinalIgnoreCase) || !File.Exists(fullPath))
                    return Fail($"release file is missing: {relativePath}");

                FileInfo file = new(fullPath);
                if (file.Length != expectedSize)
                    return Fail($"release file size mismatch: {relativePath}");

                string actualHash = Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(fullPath)));
                if (!string.Equals(actualHash, expectedHash, StringComparison.OrdinalIgnoreCase))
                    return Fail($"release file hash mismatch: {relativePath}");
                checkedFiles++;
            }

            if (checkedFiles == 0)
                return Fail("release manifest contains no files");

            string mode = signatureVerified ? "signed" : "hash-only";
            return new ReleaseIntegrityResult(true, true, signatureVerified,
                $"release integrity verified ({mode}, {checkedFiles} files)");
        }
        catch (Exception ex)
        {
            return Fail("release manifest could not be verified: " + ex.Message);
        }
    }

    private static string? GetString(JsonElement element, string name) =>
        element.TryGetProperty(name, out JsonElement value) && value.ValueKind == JsonValueKind.String
            ? value.GetString()
            : null;

    private static ReleaseIntegrityResult Fail(string message) => new(false, true, false, message);
}
