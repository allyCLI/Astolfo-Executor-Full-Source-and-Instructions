using System.IO.Pipes;
using System.Text.Json;
using System.Text.RegularExpressions;

/// <summary>
/// Publishes the Astolfo Addon activity in Discord through the local RPC pipe.
///
/// The pipe protocol is trivial: every frame is a little-endian int32 opcode,
/// a little-endian int32 payload length, then that many UTF-8 bytes of JSON.
/// Opcode 0 is the handshake, 1 is a command such as SET_ACTIVITY. Discord
/// keeps the activity while the pipe stays open and clears it the moment the
/// host exits, which is exactly the lifetime we want.
///
/// The application id decides the application name Discord renders. The current
/// id belongs to the existing AstolfoBot application, so its name must be
/// changed to "Astolfo Addon" in the Discord Developer Portal (or replaced by
/// another client id in %APPDATA%\Astolfo\discord-client-id.txt). RPC payload
/// fields cannot rename that top-level Discord label.
///
/// Everything else is editable in %APPDATA%\Astolfo\discord-rpc.json:
///
///   {
///     "clientId": "917838231788204062",
///     "details": "Tab: Untitled Tab",
///     "state": "Injected - PID: 4449",
///     "largeImage": "https://athaya.alwaysdata.net/astolfo/assets/astolfo-logo.png",
///     "largeText": "Astolfo",
///     "smallImage": "https://.../icon.png",
///     "smallText": "online",
///     "buttons": [ { "label": "Visit", "url": "https://discord.gg/haM5KSREFv" } ]
///   }
///
/// Every field is optional and the file is re-read around every refresh, so an
/// edit lands within ~15 seconds. Empty fields use the live tab and injection
/// state shown by the host.
/// "largeImage"/"smallImage" accept either an application asset key uploaded in
/// the Discord developer portal or a direct https image URL. Buttons open in
/// the browser when clicked; Discord allows at most two.
///
/// Discord answers every command, and those replies must be drained: the pipe
/// buffer would otherwise fill up and the activity would silently stop after
/// roughly an hour. The drain loop also reports an application id that Discord
/// rejects instead of failing quietly.
/// </summary>
[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal sealed class DiscordPresence : IDisposable
{
    private const string DefaultClientId = "917838231788204062";
    private const string InviteUrl = "https://discord.gg/haM5KSREFv";
    private const string DefaultLargeImage = "https://athaya.alwaysdata.net/astolfo/assets/astolfo-logo.png";
    private const int RefreshMilliseconds = 15_000;
    private const int ReconnectMilliseconds = 4_000;

    private readonly Action<string>? log;
    private readonly long startedAt = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
    private readonly CancellationTokenSource stop = new();
    private readonly Task worker;
    private volatile string state = "Waiting for Roblox";
    private volatile string tabTitle = "Untitled Tab";
    private volatile string uncScore = "not tested";
    private volatile string suncScore = "not tested";
    private volatile bool enabled = true;
    private volatile bool showTab = true;
    private string clientId = string.Empty;
    private string loggedError = string.Empty;
    private bool disposed;

    public DiscordPresence(Action<string>? log = null)
    {
        this.log = log;
        worker = Task.Run(RunAsync);
    }

    /// <summary>Updates the second activity line; the next refresh picks it up.</summary>
    public void SetState(string value)
    {
        if (!string.IsNullOrWhiteSpace(value))
            state = value.Length <= 120 ? value : value[..120];
    }

    public void SetEnabled(bool value) => enabled = value;

    public void SetShowTab(bool value) => showTab = value;

    public void SetTabTitle(string value)
    {
        if (!string.IsNullOrWhiteSpace(value))
            tabTitle = value.Length <= 64 ? value : value[..64];
    }

    public void SetCapabilityScore(string name, string summary)
    {
        string score = CompactScore(summary);
        if (name.Equals("unc", StringComparison.OrdinalIgnoreCase))
            uncScore = score;
        else if (name.Equals("sunc", StringComparison.OrdinalIgnoreCase))
            suncScore = score;
    }

    private static string CompactScore(string summary)
    {
        Match percent = Regex.Match(summary, @"(?<!\d)(\d{1,3})\s*%", RegexOptions.CultureInvariant);
        if (percent.Success)
            return percent.Groups[1].Value + "%";

        Match passedFailed = Regex.Match(
            summary,
            @"(?i)(\d+)\s*passed[^\d]+(\d+)\s*failed",
            RegexOptions.CultureInvariant);
        if (passedFailed.Success &&
            int.TryParse(passedFailed.Groups[1].Value, out int passed) &&
            int.TryParse(passedFailed.Groups[2].Value, out int failed))
            return $"{passed}/{passed + failed}";

        return string.IsNullOrWhiteSpace(summary) ? "not tested" : Text(summary, 36) ?? "not tested";
    }

    private sealed class RpcConfig
    {
        public static readonly (string Label, string Url)[] DefaultButtons =
            { ("Visit", InviteUrl) };

        public string? ClientId;
        public string? Details;
        public string? State;
        public string? LargeImage;
        public string? LargeText;
        public string? SmallImage;
        public string? SmallText;
        public bool? ShowTab;
        public (string Label, string Url)[] Buttons = DefaultButtons;
    }

    private static string ConfigPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "Astolfo",
        "discord-rpc.json");

    // Written next to the real config on first launch so the schema is
    // discoverable without opening the sources.
    private const string ExampleConfig = """
        {
          "clientId": "917838231788204062",
          "details": "",
          "state": "",
          "largeImage": "https://athaya.alwaysdata.net/astolfo/assets/astolfo-logo.png",
          "largeText": "Astolfo Addon",
          "smallImage": "",
          "smallText": "",
          "showTab": true,
          "buttons": [
            { "label": "Visit", "url": "https://discord.gg/haM5KSREFv" }
          ]
        }
        """;

    private static void EnsureExample()
    {
        try
        {
            string directory = Path.GetDirectoryName(ConfigPath)!;
            string path = Path.Combine(directory, "discord-rpc.example.json");
            if (File.Exists(path))
                return;
            Directory.CreateDirectory(directory);
            File.WriteAllText(path, ExampleConfig);
        }
        catch
        {
            // Documentation only; never block the presence on it.
        }
    }

    private static RpcConfig LoadConfig()
    {
        var config = new RpcConfig();
        try
        {
            if (!File.Exists(ConfigPath))
                return config;

            using JsonDocument document = JsonDocument.Parse(File.ReadAllText(ConfigPath));
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
                return config;

            config.ClientId = ReadString(root, "clientId");
            config.Details = ReadString(root, "details");
            config.State = ReadString(root, "state");
            config.LargeImage = ReadString(root, "largeImage");
            config.LargeText = ReadString(root, "largeText");
            config.SmallImage = ReadString(root, "smallImage");
            config.SmallText = ReadString(root, "smallText");
            if (root.TryGetProperty("showTab", out JsonElement showTab) &&
                (showTab.ValueKind == JsonValueKind.True || showTab.ValueKind == JsonValueKind.False))
                config.ShowTab = showTab.GetBoolean();

            if (root.TryGetProperty("buttons", out JsonElement buttons) &&
                buttons.ValueKind == JsonValueKind.Array)
            {
                var parsed = new List<(string Label, string Url)>();
                foreach (JsonElement button in buttons.EnumerateArray())
                {
                    if (button.ValueKind != JsonValueKind.Object)
                        continue;

                    string? label = ReadString(button, "label");
                    string? url = ReadString(button, "url");
                    if (label is null || url is null || label.Length > 32)
                        continue;
                    if (!Uri.TryCreate(url, UriKind.Absolute, out Uri? target) ||
                        (target.Scheme != Uri.UriSchemeHttps && target.Scheme != Uri.UriSchemeHttp))
                        continue;

                    parsed.Add((label, target.ToString()));
                    if (parsed.Count == 2)
                        break;
                }

                if (parsed.Count > 0)
                    config.Buttons = parsed.ToArray();
            }
        }
        catch
        {
            // A malformed config must never stop the presence.
        }
        return config;
    }

    private static string? ReadString(JsonElement parent, string name)
    {
        if (!parent.TryGetProperty(name, out JsonElement value) || value.ValueKind != JsonValueKind.String)
            return null;
        string text = (value.GetString() ?? string.Empty).Trim();
        return text.Length == 0 ? null : text;
    }

    /// <summary>Discord only renders fields between 2 and 128 characters.</summary>
    private static string? Text(string? value, int max = 128)
    {
        if (string.IsNullOrWhiteSpace(value))
            return null;
        string trimmed = value.Trim();
        if (trimmed.Length < 2)
            return null;
        return trimmed.Length <= max ? trimmed : trimmed[..max];
    }

    private static bool IsClientId(string? value) =>
        value is { Length: >= 15 and <= 21 } && value.All(char.IsAsciiDigit);

    private static string ResolveClientId()
    {
        string? configured = LoadConfig().ClientId;
        if (IsClientId(configured))
            return configured!;

        try
        {
            string path = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
                "Astolfo",
                "discord-client-id.txt");
            if (File.Exists(path))
            {
                string id = File.ReadAllText(path).Trim();
                if (IsClientId(id))
                    return id;
            }
        }
        catch
        {
            // A broken override must never stop the host.
        }
        return DefaultClientId;
    }

    private async Task RunAsync()
    {
        EnsureExample();
        while (!stop.IsCancellationRequested)
        {
            if (!enabled)
            {
                try { await Task.Delay(500, stop.Token); }
                catch (OperationCanceledException) { return; }
                continue;
            }
            try
            {
                clientId = ResolveClientId();
                using NamedPipeClientStream pipe = Connect();
                await SendAsync(pipe, 0, new { v = 1, client_id = clientId }, stop.Token);
                await ReadFrameAsync(pipe, clientId, stop.Token); // READY (or an error frame)

                using CancellationTokenSource link = CancellationTokenSource.CreateLinkedTokenSource(stop.Token);
                Task drain = DrainAsync(pipe, link.Token);
                try
                {
                    while (!stop.IsCancellationRequested && enabled && !drain.IsCompleted)
                    {
                        // A new id in the override file needs a fresh handshake.
                        if (!string.Equals(ResolveClientId(), clientId, StringComparison.Ordinal))
                            break;

                        await SendAsync(pipe, 1, new
                        {
                            cmd = "SET_ACTIVITY",
                            args = new { pid = Environment.ProcessId, activity = BuildActivity() },
                            nonce = Guid.NewGuid().ToString("N")
                        }, stop.Token);

                        await Task.WhenAny(Task.Delay(enabled ? RefreshMilliseconds : 500, stop.Token), drain);
                    }
                }
                finally
                {
                    link.Cancel();
                    try
                    {
                        await drain.ConfigureAwait(false);
                    }
                    catch
                    {
                        // Cancellation or a dropped pipe: reconnect below.
                    }
                }

                // The connection ended without an error (Discord closed the
                // pipe or the id changed); retry after the usual pause.
                loggedError = string.Empty;
            }
            catch (OperationCanceledException)
            {
                return;
            }
            catch (Exception ex)
            {
                // Discord may be closed, restarting, or the id may be invalid.
                // The same error is logged once so a bad id is diagnosable.
                string message = "discord rpc: " + ex.Message;
                if (message != loggedError)
                {
                    loggedError = message;
                    log?.Invoke(message);
                }
            }

            try
            {
                await Task.Delay(ReconnectMilliseconds, stop.Token);
            }
            catch (OperationCanceledException)
            {
                return;
            }
        }
    }

    /// <summary>Reads and discards replies so the pipe never backs up.</summary>
    private async Task DrainAsync(Stream pipe, CancellationToken token)
    {
        byte[] header = new byte[8];
        byte[] body = new byte[1 << 16];
        while (!token.IsCancellationRequested)
        {
            await pipe.ReadExactlyAsync(header, token);
            int length = BitConverter.ToInt32(header, 4);
            if (length <= 0 || length > 1 << 20)
                throw new InvalidDataException("Bad Discord IPC frame length.");
            if (body.Length < length)
                body = new byte[length];
            await pipe.ReadExactlyAsync(body.AsMemory(0, length), token);

            try
            {
                using JsonDocument document = JsonDocument.Parse(body.AsMemory(0, length));
                JsonElement root = document.RootElement;
                if (!root.TryGetProperty("evt", out JsonElement evt) ||
                    evt.ValueKind != JsonValueKind.String ||
                    evt.GetString() != "ERROR")
                    continue;

                string detail = root.TryGetProperty("data", out JsonElement data) &&
                                data.TryGetProperty("message", out JsonElement text)
                    ? text.GetString() ?? "activity rejected"
                    : "activity rejected";
                string line = "discord rpc: " + detail;
                if (line != loggedError)
                {
                    loggedError = line;
                    log?.Invoke(line);
                }
            }
            catch (JsonException)
            {
                // Unknown frame shape: keep draining instead of dropping the link.
            }
        }
    }

    private object BuildActivity()
    {
        RpcConfig config = LoadConfig();
        bool includeTab = config.ShowTab ?? showTab;
        string details = Text(config.Details) ??
            (includeTab && !string.IsNullOrWhiteSpace(tabTitle) ? $"Tab: {tabTitle}" : "Astolfo Addon");
        string activityState = Text(config.State) ?? state;

        var activity = new Dictionary<string, object?>
        {
            ["details"] = details,
            ["state"] = activityState,
            ["timestamps"] = new { start = startedAt },
            ["buttons"] = config.Buttons.Select(button => new { label = button.Label, url = button.Url }).ToArray(),
            ["instance"] = false
        };

        // Discord ignores asset text that has no matching image, so the pair is
        // only added when the image itself is configured.
        var assets = new Dictionary<string, string>();
        string largeImage = Text(config.LargeImage, 256) ?? DefaultLargeImage;
        if (!string.IsNullOrWhiteSpace(largeImage))
        {
            assets["large_image"] = largeImage;
            if (Text(config.LargeText) is string largeText)
                assets["large_text"] = largeText;
        }
        if (Text(config.SmallImage, 256) is string smallImage)
        {
            assets["small_image"] = smallImage;
            if (Text(config.SmallText) is string smallText)
                assets["small_text"] = smallText;
        }
        if (assets.Count > 0)
            activity["assets"] = assets;

        return activity;
    }

    private static NamedPipeClientStream Connect()
    {
        for (int index = 0; index < 10; index++)
        {
            var pipe = new NamedPipeClientStream(
                ".", $"discord-ipc-{index}", PipeDirection.InOut, PipeOptions.Asynchronous);
            try
            {
                pipe.Connect(250);
                return pipe;
            }
            catch (Exception)
            {
                pipe.Dispose();
            }
        }
        throw new IOException("Discord IPC pipe was not found.");
    }

    private static async Task SendAsync(Stream pipe, int opcode, object payload, CancellationToken token)
    {
        byte[] json = JsonSerializer.SerializeToUtf8Bytes(payload);
        byte[] frame = new byte[8 + json.Length];
        BitConverter.TryWriteBytes(frame.AsSpan(0, 4), opcode);
        BitConverter.TryWriteBytes(frame.AsSpan(4, 4), json.Length);
        json.CopyTo(frame, 8);
        await pipe.WriteAsync(frame, token);
        await pipe.FlushAsync(token);
    }

    private static async Task ReadFrameAsync(Stream pipe, string clientId, CancellationToken token)
    {
        byte[] header = new byte[8];
        await pipe.ReadExactlyAsync(header, token);
        int length = BitConverter.ToInt32(header, 4);
        if (length <= 0 || length > 1 << 20)
            throw new InvalidDataException("Bad Discord IPC frame length.");
        byte[] body = new byte[length];
        await pipe.ReadExactlyAsync(body, token);
        using JsonDocument document = JsonDocument.Parse(body);
        if (document.RootElement.TryGetProperty("op", out JsonElement op) && op.TryGetInt32(out int code) && code == 2)
        {
            string detail = document.RootElement.TryGetProperty("message", out JsonElement text)
                ? text.GetString() ?? string.Empty
                : "handshake rejected";
            throw new InvalidOperationException(
                $"Discord rejected the handshake for application {clientId}: {detail}");
        }
    }

    public void Dispose()
    {
        if (disposed)
            return;
        disposed = true;
        try
        {
            stop.Cancel();
        }
        catch
        {
            // Shutdown must not throw.
        }
        // Do not wait on the worker or dispose its token source: Discord clears
        // the activity when the process exits, and a background retry must not
        // keep the host alive or crash it on the way out.
    }
}
