using System.Net.Http.Json;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Astolfo.LicenseTool;

internal static class Program
{
    private const string DefaultEndpoint = "https://athaya.alwaysdata.net/astolfo/v1/license";
    private const string DefaultProject = "astolfo";
    private const string DefaultVersion = "1.2.3";

    private static async Task<int> Main(string[] args)
    {
        try
        {
            if (args.Length == 0 || args[0] is "-h" or "--help" or "help")
            {
                PrintHelp();
                return 0;
            }

            switch (args[0])
            {
                case "hwid":
                    Console.WriteLine(HardwareId.Compute());
                    return 0;

                case "check":
                {
                    string key = Option(args, "--key") ?? Environment.GetEnvironmentVariable("ASTOLFO_LICENSE")
                        ?? throw new ArgumentException("--key is required (or set ASTOLFO_LICENSE)");
                    string endpoint = Option(args, "--endpoint") ?? DefaultEndpoint;
                    string project = Option(args, "--project") ?? DefaultProject;
                    string version = Option(args, "--version") ?? DefaultVersion;
                    bool bindDevice = !args.Contains("--no-device");
                    string? reason = await CheckAsync(endpoint, project, version, key, bindDevice);
                    return reason is null ? 0 : 2;
                }

                default:
                    Console.Error.WriteLine($"unknown command: {args[0]}");
                    PrintHelp();
                    return 1;
            }
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine(ex.Message);
            return 1;
        }
    }

    private static async Task<string?> CheckAsync(string endpoint, string project, string version, string key,
        bool bindDevice)
    {
        var request = new JsonObject
        {
            ["project"] = project,
            ["key"] = key.Trim(),
            ["client_version"] = version
        };
        if (bindDevice)
            request["device_id"] = HardwareId.Compute();

        Console.WriteLine($"endpoint : {endpoint}");
        Console.WriteLine($"project  : {project}");
        Console.WriteLine($"device   : {(bindDevice ? HardwareId.Compute() : "(not sent)")}");
        Console.WriteLine($"key      : {Mask(key)}");

        using var http = new HttpClient { Timeout = TimeSpan.FromSeconds(20) };
        http.DefaultRequestHeaders.UserAgent.ParseAdd("Astolfo-LicenseTool");
        using HttpResponseMessage response = await http.PostAsJsonAsync(endpoint, request);
        string body = await response.Content.ReadAsStringAsync();
        Console.WriteLine($"http     : {(int)response.StatusCode}");
        Console.WriteLine($"body     : {body}");

        JsonNode? node;
        try
        {
            node = JsonNode.Parse(body);
        }
        catch
        {
            return $"license server returned non-JSON ({(int)response.StatusCode})";
        }

        bool active = node?["active"]?.GetValue<bool>() ?? false;
        string reason = node?["reason"]?.GetValue<string>() ?? "invalid";
        string? returnedProject = node?["project"]?.GetValue<string>();
        long expires = node?["expires"]?.GetValue<long>() ?? 0;

        if (!response.IsSuccessStatusCode || !active)
            return $"denied: {reason}";

        if (returnedProject is not null && !string.Equals(returnedProject, project, StringComparison.Ordinal))
            return $"denied: project mismatch ({returnedProject})";

        if (expires <= DateTimeOffset.UtcNow.ToUnixTimeMilliseconds())
            return "denied: expired";

        Console.WriteLine($"expires  : {DateTimeOffset.FromUnixTimeMilliseconds(expires):u}");
        return null;
    }

    private static string Mask(string key) =>
        key.Length <= 8 ? new string('*', key.Length) : key[..4] + new string('*', key.Length - 8) + key[^4..];

    private static string? Option(string[] args, string name)
    {
        int index = Array.IndexOf(args, name);
        return index >= 0 && index + 1 < args.Length ? args[index + 1] : null;
    }

    private static void PrintHelp()
    {
        Console.WriteLine("""
            Astolfo license tool

              hwid                        print this machine's device id (64 lowercase hex)
              check --key KEY [--no-device] [--endpoint URL] [--project NAME] [--version X.Y.Z]
                                          validate a key against the license API

            The device id uses the same algorithm as the module (gethwid()).
            """);
    }
}
