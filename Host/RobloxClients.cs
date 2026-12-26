using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

internal readonly record struct RobloxProfile(string Name, string DisplayName, string Avatar);

/// <summary>
/// Resolves the Roblox account behind a client pid. The client log records the
/// signed-in userid for every join, and the public users/thumbnails endpoints
/// turn that id into the nickname and headshot the client picker shows. Every
/// answer is cached: the picker is polled once per second and must not put a
/// network request or a log scan on that path.
/// </summary>
internal sealed class RobloxProfiles
{
    private static readonly HttpClient Http = CreateClient();
    private static readonly Regex LogStamp = new(
        @"_(\d{8}T\d{6}Z)_Player_",
        RegexOptions.Compiled | RegexOptions.CultureInvariant);

    private readonly object gate = new();
    private readonly Dictionary<int, IdEntry> ids = new();
    private readonly Dictionary<long, ProfileEntry> profiles = new();
    private readonly HashSet<long> fetching = new();

    private readonly record struct IdEntry(long UserId, DateTime CheckedAt);
    private readonly record struct ProfileEntry(RobloxProfile Profile, DateTime CheckedAt);

    private static string LogsFolder => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Roblox", "logs");

    private static HttpClient CreateClient()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(8) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Astolfo-Host/1.0");
        return client;
    }

    /// <summary>
    /// Userid of the account signed in to <paramref name="pid"/>. The log file
    /// carries the process start time in its name, so a log written by a
    /// different client window is never attributed to this pid.
    /// </summary>
    public long ResolveUserId(int pid, DateTime startedUtc)
    {
        lock (gate)
        {
            if (ids.TryGetValue(pid, out IdEntry cached))
            {
                // A client that is still joining has no userid yet; retry
                // shortly instead of scanning its log on every poll.
                if (cached.UserId > 0 || DateTime.UtcNow - cached.CheckedAt < TimeSpan.FromSeconds(10))
                    return cached.UserId;
            }
        }

        long found = ReadUserIdFromLogs(startedUtc);
        lock (gate)
            ids[pid] = new IdEntry(found, DateTime.UtcNow);
        return found;
    }

    /// <summary>Profile from the cache; a missing one is fetched in the background.</summary>
    public RobloxProfile Cached(long userId)
    {
        if (userId <= 0)
            return default;

        lock (gate)
            if (profiles.TryGetValue(userId, out ProfileEntry entry))
                return entry.Profile;
        return default;
    }

    /// <summary>Starts a background fetch unless a fresh profile is cached.</summary>
    public void Prefetch(long userId)
    {
        if (userId <= 0)
            return;

        lock (gate)
        {
            if (fetching.Contains(userId))
                return;
            if (profiles.TryGetValue(userId, out ProfileEntry entry))
            {
                TimeSpan ttl = entry.Profile.Name.Length > 0
                    ? TimeSpan.FromMinutes(30)
                    : TimeSpan.FromSeconds(20);
                if (DateTime.UtcNow - entry.CheckedAt < ttl)
                    return;
            }
            fetching.Add(userId);
        }

        _ = Task.Run(() => FetchProfileAsync(userId));
    }

    /// <summary>Drops per-pid state of clients that are gone.</summary>
    public void Prune(IReadOnlyCollection<int> livePids)
    {
        lock (gate)
        {
            foreach (int pid in ids.Keys.Where(pid => !livePids.Contains(pid)).ToArray())
                ids.Remove(pid);
        }
    }

    private async Task FetchProfileAsync(long userId)
    {
        RobloxProfile fetched = default;
        try
        {
            string json = await Http
                .GetStringAsync($"https://users.roblox.com/v1/users/{userId}")
                .ConfigureAwait(false);
            using JsonDocument document = JsonDocument.Parse(json);
            string name = ReadString(document.RootElement, "name");
            string display = ReadString(document.RootElement, "displayName");
            if (display.Length == 0)
                display = name;
            fetched = new RobloxProfile(name, display, await FetchAvatarAsync(userId).ConfigureAwait(false));
        }
        catch
        {
            // Offline or a private profile: keep whatever was cached before.
        }

        lock (gate)
        {
            fetching.Remove(userId);
            if (profiles.TryGetValue(userId, out ProfileEntry previous) &&
                previous.Profile.Name.Length > 0 && fetched.Name.Length == 0)
                fetched = previous.Profile;
            profiles[userId] = new ProfileEntry(fetched, DateTime.UtcNow);
        }
    }

    private static async Task<string> FetchAvatarAsync(long userId)
    {
        try
        {
            string json = await Http
                .GetStringAsync($"https://thumbnails.roblox.com/v1/users/avatar-headshot?userIds={userId}&size=48x48&format=Png&isCircular=true")
                .ConfigureAwait(false);
            using JsonDocument document = JsonDocument.Parse(json);
            if (document.RootElement.TryGetProperty("data", out JsonElement data) &&
                data.ValueKind == JsonValueKind.Array &&
                data.GetArrayLength() > 0)
                return ReadString(data[0], "imageUrl");
        }
        catch
        {
            // The nickname is still useful without the headshot.
        }
        return string.Empty;
    }

    private static string ReadString(JsonElement element, string property)
    {
        return element.TryGetProperty(property, out JsonElement value) &&
            value.ValueKind == JsonValueKind.String
            ? value.GetString() ?? string.Empty
            : string.Empty;
    }

    private static long ReadUserIdFromLogs(DateTime startedUtc)
    {
        try
        {
            if (!Directory.Exists(LogsFolder))
                return 0;

            // Without a readable start time the newest log is the best guess;
            // with one, only logs written around that moment belong to the pid.
            bool haveStart = startedUtc != DateTime.MinValue;
            string? best = null;
            TimeSpan bestDistance = TimeSpan.MaxValue;
            foreach (string path in Directory.EnumerateFiles(LogsFolder, "*_last.log"))
            {
                string file = Path.GetFileName(path);
                if (file.Contains("CrashHandler", StringComparison.OrdinalIgnoreCase))
                    continue;

                DateTime stamp;
                Match match = LogStamp.Match(file);
                if (match.Success)
                {
                    if (!DateTime.TryParseExact(
                            match.Groups[1].Value,
                            "yyyyMMdd'T'HHmmss'Z'",
                            CultureInfo.InvariantCulture,
                            DateTimeStyles.AdjustToUniversal | DateTimeStyles.AssumeUniversal,
                            out stamp))
                        continue;
                }
                else
                {
                    try { stamp = File.GetCreationTimeUtc(path); }
                    catch { continue; }
                }

                TimeSpan distance = haveStart
                    ? (stamp - startedUtc).Duration()
                    : (DateTime.UtcNow - File.GetLastWriteTimeUtc(path)).Duration();
                if ((haveStart && distance > TimeSpan.FromSeconds(300)) || distance >= bestDistance)
                    continue;

                best = path;
                bestDistance = distance;
            }

            return best is null ? 0 : ScanUserId(best);
        }
        catch
        {
            return 0;
        }
    }

    private static long ScanUserId(string path)
    {
        try
        {
            using FileStream stream = new(
                path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var reader = new StreamReader(stream, Encoding.UTF8);
            long userId = 0;
            string? line;
            while ((line = reader.ReadLine()) is not null)
            {
                int index = line.IndexOf("userid:", StringComparison.Ordinal);
                if (index < 0)
                    continue;
                int start = index + "userid:".Length;
                int end = start;
                while (end < line.Length && line[end] >= '0' && line[end] <= '9')
                    end++;
                if (end > start && long.TryParse(line.AsSpan(start, end - start), out long value) && value > 0)
                    userId = value;
            }
            return userId;
        }
        catch
        {
            return 0;
        }
    }
}
