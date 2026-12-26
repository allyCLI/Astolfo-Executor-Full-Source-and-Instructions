using System.Diagnostics;
using System.IO.Compression;
using System.Net;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;

internal static class LaunchOptions
{
    /// <summary>
    /// Data root passed by the portable launcher. It lives in its own type so
    /// <see cref="MainForm"/>'s static initializer sees the parsed value.
    /// </summary>
    public static string? Root;
    /// <summary>Original portable payload directory passed by the launcher.</summary>
    public static string? PayloadRoot;
}

internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        for (int index = 0; index < args.Length; index++)
        {
            string argument = args[index];
            if (argument.StartsWith("--root=", StringComparison.OrdinalIgnoreCase))
                LaunchOptions.Root = argument["--root=".Length..];
            else if (argument.Equals("--root", StringComparison.OrdinalIgnoreCase) && index + 1 < args.Length)
                LaunchOptions.Root = args[++index];
            else if (argument.StartsWith("--payload-root=", StringComparison.OrdinalIgnoreCase))
                LaunchOptions.PayloadRoot = argument["--payload-root=".Length..];
            else if (argument.Equals("--payload-root", StringComparison.OrdinalIgnoreCase) && index + 1 < args.Length)
                LaunchOptions.PayloadRoot = args[++index];
        }

        bool doctor = args.Any(argument =>
            argument.Equals("--doctor", StringComparison.OrdinalIgnoreCase));
        bool moduleCheck = args.Any(argument =>
            argument.Equals("--module-check", StringComparison.OrdinalIgnoreCase));
        if (doctor || moduleCheck)
        {
            // Support entry points: no WebView, no license prompt, no injection.
            // --doctor writes a full report next to Logs.log; --module-check only
            // says which module the injector would use and where it came from.
            return doctor ? Doctor.Run() : Doctor.RunModuleCheck();
        }

        bool requireSignedManifest = string.Equals(
            Environment.GetEnvironmentVariable("ASTOLFO_REQUIRE_SIGNED_MANIFEST"), "1",
            StringComparison.Ordinal);
        string payloadDirectory = LaunchOptions.PayloadRoot ?? AppContext.BaseDirectory;
        ReleaseIntegrityResult integrity = ReleaseIntegrity.Validate(payloadDirectory, requireSignedManifest);
        if (!integrity.Ok)
        {
            MessageBox.Show(
                "Release integrity check failed:\n\n" + integrity.Message,
                "Astolfo",
                MessageBoxButtons.OK,
                MessageBoxIcon.Error);
            return 1;
        }

        // The portable launcher unpacks the host into a temp folder, so the
        // data root cannot be derived from AppContext.BaseDirectory and an
        // environment variable may not survive the elevated ShellExecute.
        // A command-line argument is the reliable channel.
        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm(args));
        return 0;
    }
}

[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal sealed class MainForm : Form
{
    private const string Origin = "https://astolfo.local/";
    private static readonly Size PageSize = new(1024, 700);
    private static readonly Color Background = Color.FromArgb(5, 5, 5);

    // The portable launcher creates Workspace and Auto-Execute next to the
    // launcher exe and passes that root in --root (and ASTOLFO_ROOT). A
    // directly published host uses its own folder, with app-data as a last
    // resort.
    private static readonly string DataRoot = ResolveDataRoot();
    private static readonly string WorkspaceDirectory = Path.Combine(DataRoot, "Workspace");
    private static readonly string AutoExecuteDirectory = Path.Combine(DataRoot, "Auto-Execute");
    private static readonly string ScriptsDirectory = Path.Combine(DataRoot, "Scripts");

    private readonly WebView2 web = new() { Dock = DockStyle.Fill, DefaultBackgroundColor = Background };
    private readonly AstolfoBridge bridge = new();
    private readonly DllInjector injector = new();
    private readonly DiscordPresence presence = new(DebugLog);
    private readonly System.Windows.Forms.Timer autoTimer = new() { Interval = 4000 };
    private readonly string? startupTest;
    private readonly Dictionary<int, DateTime> injectAttempts = new();
    private readonly Dictionary<int, DateTime> autoExecuteAt = new();
    private readonly HashSet<int> autoBlocked = new();

    // Manual attach has its own short cooldown keyed by pid and process start
    // time: a second click before the bridge token appears must not map a
    // second copy into the same client, and a reused pid must look fresh.
    private readonly Dictionary<(int Pid, long Start), DateTime> manualInjectAt = new();
    private readonly HashSet<(int Pid, int Port)> resumeSent = new();

    private LicenseState license = LicenseState.Denied("License not checked yet.");
    private DateTime licenseErrorLoggedAt = DateTime.MinValue;
    private PolicyState policy = PolicyState.Unknown("Release policy has not been fetched yet.");
    private DateTime policyCheckedAt = DateTime.MinValue;
    private bool autoBusy;

    // Auto-attach is opt-in: a fresh host never injects on its own. The UI
    // enables it with {"cmd":"auto","enabled":true}; the state is echoed back
    // in every state payload so any front-end can render the toggle.
    private bool autoAttach;
    private bool multiInstanceEnabled;
    private string toolMode = "emulator";
    private int emulatorPid;
    private bool discordRpcEnabled = true;
    private bool showRpcTab = true;
    private string rpcTabTitle = "Untitled Tab";
    // The module finishes booting long after the mapping completes, so the
    // host has to re-publish the bridge state even when it did not inject on
    // this tick. Keyed by the live PID list to avoid a post every 5 seconds.
    private string lastLiveKey = string.Empty;

    public MainForm(string[] args)
    {
        Text = "Astolfo";
        Icon = System.Drawing.Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? SystemIcons.Application;
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.None;
        BackColor = Background;
        Controls.Add(web);

        int testIndex = Array.IndexOf(args, "--test");
        if (testIndex >= 0 && testIndex + 1 < args.Length)
            startupTest = args[testIndex + 1];

        Load += async (_, _) =>
        {
            PublishWorkspacePath();
            await InitializeWebViewAsync();
            if (IsDisposed)
                return;

            license = await LicenseClient.CheckAsync(force: true);
            DebugLog($"license: {license.Ok} {license.Message}");
            policy = await PolicyClient.RefreshAsync(force: true);
            policyCheckedAt = DateTime.UtcNow;
            DebugLog("policy: " + policy.Message);

            autoTimer.Tick += AutoInjectTick;
            autoTimer.Start();

            if (startupTest is not null)
            {
                await Task.Delay(1500);
                _ = RunTestAsync(startupTest);
            }
        };
    }

    /// <summary>
    /// Injects every Roblox client that does not have a live bridge yet, so
    /// several windows can run side by side (one bridge per PID).
    /// </summary>
    private async void AutoInjectTick(object? sender, EventArgs e)
    {
        if (autoBusy)
            return;

        // Nothing is injected unless the user turned auto-attach on.
        if (!autoAttach)
            return;

        // Only Solara mode live-attaches to an already running Roblox client.
        // Emulator mode launches its own staged client; never direct-inject
        // into the live Roblox process from the emulator UI.
        if (!string.Equals(toolMode, "solara", StringComparison.Ordinal))
            return;

        try
        {
            autoBusy = true;

            Process[] players = Process.GetProcessesByName("RobloxPlayerBeta");
            if (players.Length == 0)
            {
                injectAttempts.Clear();
                return;
            }

            // A license is checked before every injection burst; CheckAsync
            // answers from its cache until the cached answer gets old.
            license = await LicenseClient.CheckAsync();
            if (!license.Ok)
            {
                if (DateTime.UtcNow - licenseErrorLoggedAt > TimeSpan.FromMinutes(1))
                {
                    licenseErrorLoggedAt = DateTime.UtcNow;
                    DebugLog("auto-inject blocked: " + license.Message);
                    await PostAsync(new { cmd = "license", ok = false, message = license.Message });
                }
                return;
            }

            if (DateTime.UtcNow - policyCheckedAt > TimeSpan.FromMinutes(10))
            {
                policy = await PolicyClient.RefreshAsync(force: true);
                policyCheckedAt = DateTime.UtcNow;
                DebugLog("policy: " + policy.Message);
            }

            string? robloxVersion = RunningRobloxVersion();
            string? policyBlock = policy.BlockReason(LicenseClient.ClientVersion, robloxVersion);
            if (policyBlock is not null)
            {
                if (DateTime.UtcNow - licenseErrorLoggedAt > TimeSpan.FromMinutes(1))
                {
                    licenseErrorLoggedAt = DateTime.UtcNow;
                    DebugLog("auto-inject blocked by policy: " + policyBlock);
                    await PostAsync(new { cmd = "policy", ok = false, message = policyBlock });
                }
                return;
            }

            HashSet<int> live = bridge.Discover(true)
                .Where(instance => instance.Pid != 0)
                .Select(instance => instance.Pid)
                .ToHashSet();

            bool injected = false;
            Process? singleTarget = players.FirstOrDefault(player => player.MainWindowHandle != IntPtr.Zero);
            IEnumerable<Process> targets = multiInstanceEnabled
                ? players
                : singleTarget is null ? Array.Empty<Process>() : new[] { singleTarget };
            foreach (Process player in targets)
            {
                int pid = player.Id;
                if (player.MainWindowHandle == IntPtr.Zero)
                    continue; // the desktop app's tray helper has no game window
                if (live.Contains(pid))
                {
                    injectAttempts.Remove(pid);
                    // A module parked by the previous host session is still a
                    // live bridge; re-arm it once instead of mapping a second
                    // copy that the duplicate guard would refuse.
                    BridgeInstance? attached = bridge.Find(pid);
                    if (attached is BridgeInstance parked && resumeSent.Add((parked.Pid, parked.Port)))
                    {
                        DllInjector.TryResumeMaintenance(pid, DebugLog);
                        string? state = bridge.Control(parked, "resume");
                        DebugLog($"auto-inject: resume pid={pid} state={state ?? "no-answer"}");
                        if (state is null)
                            resumeSent.Remove((parked.Pid, parked.Port));
                        else if (state == "S")
                            ScheduleAutoExecute(pid);
                    }
                    continue;
                }

                if (injectAttempts.TryGetValue(pid, out DateTime last) &&
                    DateTime.UtcNow - last < TimeSpan.FromSeconds(10))
                {
                    continue;
                }

                // Mapping during the loading screen loses the renderer hook
                // when the client recreates its swapchain, so the module loads
                // but no menu ever appears. Wait until the client has settled.
                try
                {
                    if (DateTime.UtcNow - player.StartTime.ToUniversalTime() < TimeSpan.FromSeconds(12))
                        continue;
                }
                catch
                {
                    // StartTime can be unreadable for a protected process; an
                    // early attempt is better than never attaching at all.
                }

                injectAttempts[pid] = DateTime.UtcNow;
                string? liveBlock = DllInjector.LiveCompatibilityError(player);
                if (liveBlock is not null)
                {
                    if (autoBlocked.Add(pid))
                        DebugLog($"auto-inject {pid} blocked: {liveBlock}");
                    continue;
                }
                autoBlocked.Remove(pid);
                PublishWorkspacePath();
                string dllPath = await ResolveModulePathAsync();
                bool patchHyperion = false;
                InjectionResult result = await Task.Run(() => injector.Inject(dllPath, pid, patchHyperion));
                DebugLog($"auto-inject {pid} ({dllPath}) patcher={patchHyperion}: {result.Ok} {result.Message}");
                if (result.Ok)
                {
                    injected = true;
                    if (!patchHyperion)
                        DllInjector.ArmMaintenance(pid, result, dllPath, DebugLog);
                    ScheduleAutoExecute(pid);
                }
            }

            string liveKey = string.Join(",", live.OrderBy(pid => pid));
            if (injected || liveKey != lastLiveKey)
            {
                lastLiveKey = liveKey;
                await Task.Delay(700);
                await PostBridgeStateAsync();
            }
        }
        catch (Exception ex)
        {
            DebugLog("auto-inject tick failed: " + ex.Message);
        }
        finally
        {
            autoBusy = false;
        }
    }

    private static string? RobloxVersionOf(Process process)
    {
        try
        {
            // The desktop app keeps a hidden RobloxPlayerBeta.exe in the tray.
            // It is not a game session and its folder may be an older install,
            // so only a process with a real game window counts.
            if (process.MainWindowHandle == IntPtr.Zero)
                return null;
            string? path = process.MainModule?.FileName;
            if (path is null)
                return null;
            string? folder = Path.GetFileName(Path.GetDirectoryName(path));
            return folder is not null && folder.StartsWith("version-", StringComparison.OrdinalIgnoreCase)
                ? folder
                : null;
        }
        catch
        {
            return null;
        }
    }

    /// <summary>Pid of a real game window, so the mapper never picks the tray helper.</summary>
    private static int GamePid()
    {
        foreach (Process player in Process.GetProcessesByName("RobloxPlayerBeta"))
        {
            try
            {
                if (player.MainWindowHandle != IntPtr.Zero)
                    return player.Id;
            }
            catch
            {
                // The process exited between the enumeration and the check.
            }
        }
        return 0;
    }

    private static string? RunningRobloxVersion()
    {
        foreach (Process player in Process.GetProcessesByName("RobloxPlayerBeta"))
        {
            string? version = RobloxVersionOf(player);
            if (version is not null)
                return version;
        }
        return null;
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        int round = 2;
        DwmSetWindowAttribute(Handle, 33, ref round, sizeof(int));
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        // Closing the panel parks every attached module: hooks and the Lua
        // environment are torn down, so the client is left as if Astolfo was
        // never injected. The token stays on disk and the next launch can
        // re-arm the same mapping instead of mapping a second copy.
        try
        {
            int paused = bridge.PauseAll();
            DebugLog($"host closing: parked {paused} module instance(s)");
        }
        catch (Exception ex)
        {
            DebugLog("host closing: pause failed: " + ex.Message);
        }

        presence.Dispose();

        base.OnFormClosing(e);
    }

    protected override void OnLoad(EventArgs e)
    {
        float scale = GetDpiForWindow(Handle) / 96f;
        ClientSize = new Size((int)(PageSize.Width * scale), (int)(PageSize.Height * scale));

        // The window is borderless and fixed-size. On a small display, or when
        // the previous position is odd, keep every control reachable instead
        // of letting the inject button fall off the right edge.
        Rectangle area = Screen.FromControl(this).WorkingArea;
        if (Width > area.Width)
            Width = area.Width;
        if (Height > area.Height)
            Height = area.Height;
        Left = Math.Clamp(Left, area.Left, Math.Max(area.Left, area.Right - Width));
        Top = Math.Clamp(Top, area.Top, Math.Max(area.Top, area.Bottom - Height));

        CenterToScreen();
        base.OnLoad(e);
    }

    private const int WM_MOVING = 0x0216;

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeRect
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    protected override void WndProc(ref Message m)
    {
        // The UI drags the window through WM_NCLBUTTONDOWN, so the native move
        // loop can put the caption (and the inject button) past the screen
        // edge. Clamp each move to the working area of the nearest display.
        if (m.Msg == WM_MOVING && m.LParam != IntPtr.Zero)
        {
            NativeRect rect = Marshal.PtrToStructure<NativeRect>(m.LParam);
            Rectangle area = Screen.FromRectangle(
                Rectangle.FromLTRB(rect.Left, rect.Top, rect.Right, rect.Bottom)).WorkingArea;
            int width = rect.Right - rect.Left;
            int height = rect.Bottom - rect.Top;
            rect.Left = Math.Clamp(rect.Left, area.Left, Math.Max(area.Left, area.Right - width));
            rect.Top = Math.Clamp(rect.Top, area.Top, Math.Max(area.Top, area.Bottom - height));
            rect.Right = rect.Left + width;
            rect.Bottom = rect.Top + height;
            Marshal.StructureToPtr(rect, m.LParam, false);
            m.Result = new IntPtr(1);
            return;
        }

        base.WndProc(ref m);
    }

    private async Task InitializeWebViewAsync()
    {
        try
        {
            string data = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Astolfo-host");
            var environment = await CoreWebView2Environment.CreateAsync(null, data);
            await web.EnsureCoreWebView2Async(environment);
        }
        catch (WebView2RuntimeNotFoundException)
        {
            MessageBox.Show("Microsoft Edge WebView2 Runtime is not installed.", Text,
                MessageBoxButtons.OK, MessageBoxIcon.Error);
            Close();
            return;
        }

        var core = web.CoreWebView2;
        core.Settings.AreDefaultContextMenusEnabled = false;
        core.Settings.IsStatusBarEnabled = false;
        core.Settings.IsZoomControlEnabled = false;
        core.Settings.AreBrowserAcceleratorKeysEnabled = false;
#if !DEBUG
        core.Settings.AreDevToolsEnabled = false;
#endif
        core.AddWebResourceRequestedFilter(
            $"{Origin}*", CoreWebView2WebResourceContext.All);
        core.WebResourceRequested += ServeEmbeddedUiResource;
        core.WebMessageReceived += OnWebMessage;
        // UI assets are embedded in Astolfo.Core.exe and served from memory;
        // no ui/index.html or loose WebView files are placed beside the user EXE.
        core.Navigate($"{Origin}index.html?v={DateTime.UtcNow.Ticks}");
    }

    private void ServeEmbeddedUiResource(object? sender, CoreWebView2WebResourceRequestedEventArgs e)
    {
        try
        {
            Uri uri = new(e.Request.Uri);
            string path = Uri.UnescapeDataString(uri.AbsolutePath).TrimStart('/');
            if (path.Length == 0 || path.Contains("..", StringComparison.Ordinal))
            {
                e.Response = web.CoreWebView2.Environment.CreateWebResourceResponse(
                    null, 403, "Forbidden", "Content-Type: text/plain\r\n");
                return;
            }

            string resourceName = "Astolfo.UI/" + path.Replace('/', '\\');
            Stream? stream = typeof(MainForm).Assembly.GetManifestResourceStream(resourceName);
            if (stream is null)
            {
                e.Response = web.CoreWebView2.Environment.CreateWebResourceResponse(
                    null, 404, "Not Found", "Content-Type: text/plain\r\n");
                return;
            }

            string mime = Path.GetExtension(path).ToLowerInvariant() switch
            {
                ".html" => "text/html; charset=utf-8",
                ".css" => "text/css; charset=utf-8",
                ".js" => "text/javascript; charset=utf-8",
                ".json" => "application/json; charset=utf-8",
                ".svg" => "image/svg+xml",
                ".png" => "image/png",
                ".jpg" or ".jpeg" => "image/jpeg",
                ".gif" => "image/gif",
                ".woff" => "font/woff",
                ".woff2" => "font/woff2",
                ".ttf" => "font/ttf",
                ".ico" => "image/x-icon",
                _ => "application/octet-stream"
            };
            e.Response = web.CoreWebView2.Environment.CreateWebResourceResponse(
                stream, 200, "OK",
                $"Content-Type: {mime}\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n");
        }
        catch
        {
            e.Response = web.CoreWebView2.Environment.CreateWebResourceResponse(
                null, 500, "Internal Server Error", "Content-Type: text/plain\r\n");
        }
    }

    private void OnWebMessage(object? sender, CoreWebView2WebMessageReceivedEventArgs e)
    {
        _ = HandleWebMessageAsync(e);
    }

    private async Task HandleWebMessageAsync(CoreWebView2WebMessageReceivedEventArgs e)
    {
        try
        {
            if (!IsTrustedWebMessage(e.Source))
                return;

            using JsonDocument document = JsonDocument.Parse(e.WebMessageAsJson);
            JsonElement root = document.RootElement;
            string? command = root.TryGetProperty("cmd", out JsonElement cmd) ? cmd.GetString() : null;

            if (string.Equals(command, "execute", StringComparison.Ordinal))
            {
                int chars = root.TryGetProperty("script", out JsonElement executeScript) &&
                    executeScript.ValueKind == JsonValueKind.String
                    ? (executeScript.GetString() ?? string.Empty).Length
                    : 0;
                DebugLog($"web execute received chars={chars}");
            }

            switch (command)
            {
                case "ready":
                    await PollStatusAsync();
                    break;
                case "minimize":
                    WindowState = FormWindowState.Minimized;
                    break;
                case "close":
                    Close();
                    break;
                case "drag":
                    ReleaseCapture();
                    SendMessage(Handle, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                    break;
                case "execute":
                    await ExecuteAsync(root.TryGetProperty("script", out JsonElement script)
                        ? script.GetString() ?? string.Empty
                        : string.Empty);
                    break;
                case "inject":
                    if (!string.Equals(toolMode, "solara", StringComparison.Ordinal))
                    {
                        await PostAsync(new { cmd = "injectResult", ok = false, message = "Switch to Solara mode to inject into a running Roblox client." });
                        break;
                    }
                    await InjectAsync(patchHyperion: false);
                    break;
                case "setMode":
                {
                    string mode = root.TryGetProperty("mode", out JsonElement modeElement)
                        ? modeElement.GetString() ?? string.Empty
                        : string.Empty;
                    if (mode == "patcher")
                    {
                        await PostAsync(new { cmd = "toolMode", ok = false, mode = toolMode, message = "Hyperion Patcher is temporarily disabled in this build." });
                        break;
                    }
                    if (mode is not ("emulator" or "solara"))
                    {
                        await PostAsync(new { cmd = "toolMode", ok = false, mode = toolMode, message = "Unknown tool mode." });
                        break;
                    }
                    toolMode = mode;
                    DebugLog("tool mode: " + toolMode);
                    await PostAsync(new
                    {
                        cmd = "toolMode",
                        ok = true,
                        mode = toolMode,
                        emulatorReady = HyperionModes.IsReady,
                        emulatorReadiness = HyperionModes.IsReady ? "ready" : HyperionModes.ReadinessText()
                    });
                    break;
                }
                case "emulatorLaunch":
                    await LaunchEmulatorAsync();
                    break;
                case "auto":
                {
                    bool enabled = root.TryGetProperty("enabled", out JsonElement autoElement) &&
                        autoElement.ValueKind == JsonValueKind.True;
                    autoAttach = enabled;
                    injectAttempts.Clear();
                    DebugLog("auto-attach " + (enabled ? "enabled" : "disabled"));
                    await PostAsync(new { cmd = "auto", ok = true, enabled });
                    if (enabled)
                        AutoInjectTick(null, EventArgs.Empty);
                    break;
                }
                case "multiInstance":
                {
                    multiInstanceEnabled = root.TryGetProperty("enabled", out JsonElement multiElement) &&
                        multiElement.ValueKind == JsonValueKind.True;
                    DebugLog("multi-instance " + (multiInstanceEnabled ? "enabled" : "disabled"));
                    await PostAsync(new { cmd = "multiInstance", ok = true, enabled = multiInstanceEnabled });
                    break;
                }
                case "discordRpc":
                {
                    discordRpcEnabled = root.TryGetProperty("enabled", out JsonElement rpcElement) &&
                        rpcElement.ValueKind == JsonValueKind.True;
                    presence.SetEnabled(discordRpcEnabled);
                    DebugLog("discord rpc " + (discordRpcEnabled ? "enabled" : "disabled"));
                    await PostAsync(new { cmd = "rpc", ok = true, enabled = discordRpcEnabled, showTab = showRpcTab });
                    break;
                }
                case "rpcTab":
                {
                    showRpcTab = root.TryGetProperty("enabled", out JsonElement tabElement) &&
                        tabElement.ValueKind == JsonValueKind.True;
                    presence.SetShowTab(showRpcTab);
                    await PostAsync(new { cmd = "rpc", ok = true, enabled = discordRpcEnabled, showTab = showRpcTab });
                    break;
                }
                case "tabTitle":
                {
                    string title = root.TryGetProperty("title", out JsonElement titleElement)
                        ? titleElement.GetString() ?? string.Empty
                        : string.Empty;
                    if (!string.IsNullOrWhiteSpace(title))
                    {
                        rpcTabTitle = title.Length <= 64 ? title : title[..64];
                        presence.SetTabTitle(rpcTabTitle);
                    }
                    break;
                }
                case "licenseKey":
                {
                    string key = root.TryGetProperty("key", out JsonElement keyElement)
                        ? keyElement.GetString() ?? string.Empty
                        : string.Empty;
                    string invite = root.TryGetProperty("invite", out JsonElement inviteElement)
                        ? inviteElement.GetString() ?? string.Empty
                        : string.Empty;
                    if (!LicenseClient.IsInviteValid(invite))
                    {
                        license = LicenseState.Denied("Invalid invite code.");
                        await PostAsync(new { cmd = "license", ok = false, message = license.Message });
                        break;
                    }
                    license = await LicenseClient.ActivateAsync(key);
                    DebugLog($"license activation: {license.Ok} {license.Message}");
                    await PostAsync(new { cmd = "license", ok = license.Ok, message = license.Message });
                    break;
                }
                case "resetDevice":
                {
                    DeviceResetResult reset = await LicenseClient.ResetDeviceAsync();
                    await PostAsync(new { cmd = "deviceReset", ok = reset.Ok, message = reset.Message });
                    if (reset.Ok)
                    {
                        license = await LicenseClient.CheckAsync(force: true);
                        await PostAsync(new { cmd = "license", ok = license.Ok, message = license.Message });
                    }
                    break;
                }
                case "mcpConfig":
                {
                    try
                    {
                        string message = McpConfig.PrepareAndCopy();
                        await PostAsync(new { cmd = "mcpConfig", ok = true, message });
                    }
                    catch (Exception ex)
                    {
                        DebugLog("mcp config failed: " + ex.Message);
                        await PostAsync(new { cmd = "mcpConfig", ok = false, message = "MCP config could not be prepared." });
                    }
                    break;
                }
                case "runTest":
                    _ = RunTestAsync(root.TryGetProperty("test", out JsonElement test) ? test.GetString() ?? string.Empty : string.Empty);
                    break;
                case "open":
                    OpenScript();
                    break;
                case "save":
                    SaveScript(
                        root.TryGetProperty("content", out JsonElement content) ? content.GetString() ?? string.Empty : string.Empty,
                        root.TryGetProperty("name", out JsonElement name) ? name.GetString() ?? "main.lua" : "main.lua");
                    break;
                case "clipboardWrite":
                    if (root.TryGetProperty("text", out JsonElement text))
                        Clipboard.SetText(text.GetString() ?? string.Empty);
                    break;
            }
        }
        catch (Exception ex)
        {
            DebugLog($"web message failed: {ex.GetType().Name} {ex.Message}");
            await PostAsync(new { cmd = "hostError", message = "The host could not process that request." });
        }
    }

    private static bool IsTrustedWebMessage(string? source)
    {
        return Uri.TryCreate(source, UriKind.Absolute, out Uri? uri) &&
            string.Equals(uri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase) &&
            string.Equals(uri.Host, "astolfo.local", StringComparison.OrdinalIgnoreCase);
    }

    private async Task ExecuteAsync(string script)
    {
        DebugLog($"execute request chars={script.Length}");
        if (string.IsNullOrWhiteSpace(script))
        {
            await PostAsync(new { cmd = "executionResult", ok = false, message = "The editor is empty." });
            return;
        }

        string fileName = "execute-" + Guid.NewGuid().ToString("N") + "-console.txt";
        string consolePath = Path.Combine(WorkspaceDirectory, fileName);
        try
        {
            Directory.CreateDirectory(WorkspaceDirectory);
            if (File.Exists(consolePath))
                File.Delete(consolePath);
        }
        catch (Exception ex)
        {
            DebugLog($"console output preparation failed: {ex.GetType().Name} {ex.Message}");
            await PostAsync(new { cmd = "executionResult", ok = false, message = "Cannot prepare console output." });
            return;
        }

        string wrappedScript = BuildExecutionCaptureScript(script, fileName);
        BridgeInstance? target = bridge.Current();
        DebugLog($"execute target pid={target?.Pid ?? 0} port={target?.Port ?? 0}");
        BridgeResult result = await Task.Run(() => bridge.Execute(wrappedScript));
        DebugLog($"execute result ok={result.Ok} message={result.Message}");
        await PostAsync(new { cmd = "executionResult", ok = result.Ok, message = result.Ok ? string.Empty : result.Message });
        if (result.Ok)
            _ = CaptureExecutionConsoleAsync(consolePath);
    }

    private async Task CaptureExecutionConsoleAsync(string path)
    {
        int seenLines = 0;
        DateTime deadline = DateTime.UtcNow.AddSeconds(15);
        while (DateTime.UtcNow < deadline)
        {
            await Task.Delay(250);
            seenLines = await PumpExecutionConsoleAsync(path, seenLines);
        }
    }

    private async Task<int> PumpExecutionConsoleAsync(string path, int seenLines, string command = "executionLog")
    {
        string raw = ReadSharedFile(path);
        if (raw.Length == 0)
            return seenLines;

        string[] lines = raw.Split('\n');
        if (lines.Length <= seenLines)
            return seenLines;

        int limit = Math.Min(lines.Length, seenLines + 300);
        for (int index = seenLines; index < limit; index++)
        {
            string text = lines[index].TrimEnd('\r');
            if (text.Length == 0)
                continue;

            string lowered = text.ToLowerInvariant();
            bool ok = !lowered.Contains("error") && !lowered.Contains("failed") && !lowered.Contains("вњ—");
            await PostAsync(new { cmd = command, text, ok });
        }

        return lines.Length;
    }

    private static string BuildExecutionCaptureScript(string script, string fileName)
    {
        int equalsCount = 1;
        while (equalsCount < 64 && script.Contains("]" + new string('=', equalsCount) + "]", StringComparison.Ordinal))
            equalsCount++;

        string equals = new('=', equalsCount);
        string open = "[" + equals + "[";
        string close = "]" + equals + "]";
        string quotedFile = LuaQuote(fileName);

        return
            "local __astolfo_file = " + quotedFile + "\n" +
            "pcall(function() delfile(__astolfo_file) end)\n" +
            "local __astolfo_connection\n" +
            "pcall(function()\n" +
            "    __astolfo_connection = game:GetService(\"LogService\").MessageOut:Connect(function(message, messageType)\n" +
            "        pcall(function()\n" +
            "            local prefix = \"\"\n" +
            "            if messageType == Enum.MessageType.MessageError then prefix = \"error: \"\n" +
            "            elseif messageType == Enum.MessageType.MessageWarning then prefix = \"warning: \" end\n" +
            "            appendfile(__astolfo_file, prefix .. tostring(message) .. \"\\n\")\n" +
            "        end)\n" +
            "    end)\n" +
            "end)\n" +
            "pcall(function() task.delay(10, function() if __astolfo_connection then __astolfo_connection:Disconnect() end end) end)\n" +
            "local __astolfo_source = " + open + "\n" + script + "\n" + close + "\n" +
            "local __astolfo_ok, __astolfo_error = pcall(function()\n" +
            "    local __astolfo_chunk, __astolfo_compile_error = loadstring(__astolfo_source)\n" +
            "    if not __astolfo_chunk then error(__astolfo_compile_error) end\n" +
            "    __astolfo_chunk()\n" +
            "end)\n" +
            "if not __astolfo_ok then\n" +
            "    pcall(function() appendfile(__astolfo_file, \"[Error] \" .. tostring(__astolfo_error) .. \"\\n\") end)\n" +
            "end\n";
    }

    private static string LuaQuote(string value)
    {
        return "\"" + value.Replace("\\", "\\\\", StringComparison.Ordinal).Replace("\"", "\\\"", StringComparison.Ordinal) + "\"";
    }

    private async Task LaunchEmulatorAsync()
    {
        string modulePath = injector.DefaultModulePath;
        DebugLog("emulator launch request module=" + modulePath);
        EmulatorLaunchResult result = await Task.Run(() => HyperionModes.Launch(modulePath));
        if (result.Ok)
            emulatorPid = result.Pid;
        string voiceDiag = result.Ok ? HyperionModes.ReadVoiceDiagnostics() : string.Empty;
        DebugLog($"emulator launch ok={result.Ok} pid={result.Pid} stage={result.StageDirectory} message={result.Message}");
        if (!string.IsNullOrEmpty(voiceDiag))
            DebugLog(voiceDiag);
        await PostAsync(new
        {
            cmd = "emulatorResult",
            ok = result.Ok,
            message = result.Message,
            pid = result.Pid,
            stage = result.StageDirectory,
            status = HyperionModes.ReadStatusTail(1200),
            voice = voiceDiag
        });
    }

    private async Task InjectAsync(bool patchHyperion = false)
    {
        license = await LicenseClient.CheckAsync();
        if (!license.Ok)
        {
            await PostAsync(new { cmd = "injectResult", ok = false, message = license.Message });
            await PostAsync(new { cmd = "license", ok = false, message = license.Message });
            return;
        }

        policy = await PolicyClient.RefreshAsync();
        string? policyBlock = policy.BlockReason(LicenseClient.ClientVersion, RunningRobloxVersion());
        if (policyBlock is not null)
        {
            await PostAsync(new { cmd = "injectResult", ok = false, message = policyBlock });
            await PostAsync(new { cmd = "policy", ok = false, message = policyBlock });
            return;
        }

        Process? target = InjectTarget();
        if (target is null)
        {
            string message = VisibleRobloxClients().Count == 0
                ? "Roblox is not running. Start the game first."
                : "That Roblox window closed. Pick a client again.";
            await PostAsync(new { cmd = "injectResult", ok = false, message });
            await PostBridgeStateAsync();
            return;
        }

        int pid = target.Id;
        DateTime started;
        try { started = target.StartTime; }
        catch { started = DateTime.MinValue; }

        // Reopening the host after closing it finds the module parked on the
        // bridge. POST /request {"request":"resume"} re-arms the existing
        // mapping instead of mapping a second copy, which the duplicate guard
        // would reject.
        BridgeInstance? existing = bridge.Find(pid);
        if (existing is BridgeInstance parked)
        {
            string? state = bridge.Control(parked, "resume");
            DebugLog($"inject: existing bridge pid={pid} state={state ?? "no-answer"}");
            // A token whose port no longer answers belongs to a dead mapping
            // (pid reuse); fall through and map the module normally.
            if (state is not null)
            {
                await PostAsync(new
                {
                    cmd = "injectResult",
                    ok = true,
                    message = state == "S"
                        ? "Astolfo Module is already attached; it is re-arming for this client."
                        : "Astolfo Module is already attached to this client."
                });
                // A parked module lost its Lua environment when the previous
                // host closed, so the auto-execute scripts run again after it
                // is re-armed. A live module keeps what it already executed.
                if (state == "S")
                    ScheduleAutoExecute(pid);
                await Task.Delay(700);
                bridge.Select(pid);
                await PostBridgeStateAsync();
                return;
            }
        }

        // Solara mode live-attaches the module without Hyperion patches, so
        // the target must be the build its offsets were compiled for. Refuse
        // unsupported clients before the mapper touches the process.
        if (!patchHyperion)
        {
            string? liveBlock = DllInjector.LiveCompatibilityError(target);
            if (liveBlock is not null)
            {
                DebugLog($"inject blocked: {liveBlock}");
                await PostAsync(new { cmd = "injectResult", ok = false, message = liveBlock });
                return;
            }
        }

        // Process.StartTime is reported in local time; comparing it with
        // DateTime.UtcNow made the age negative on any non-UTC machine, so
        // every inject click was rejected as "Roblox is still starting".
        DateTime startedUtc = started == DateTime.MinValue ? DateTime.MinValue : started.ToUniversalTime();
        if (startedUtc != DateTime.MinValue && DateTime.UtcNow - startedUtc < TimeSpan.FromSeconds(12))
        {
            await PostAsync(new
            {
                cmd = "injectResult",
                ok = false,
                message = "Roblox is still starting. Wait for the game to finish loading, then press inject again."
            });
            return;
        }

        // Clicking twice while the module is still booting used to start a
        // second manual map, which the module then refused after a 20 second
        // mapper timeout. Answer from the host instead.
        var injectKey = (pid, started.Ticks);
        if (manualInjectAt.TryGetValue(injectKey, out DateTime injectedAt) &&
            DateTime.UtcNow - injectedAt < TimeSpan.FromSeconds(20))
        {
            await PostAsync(new
            {
                cmd = "injectResult",
                ok = true,
                message = $"Astolfo Module is already injected into pid {pid}; waiting for the game to load."
            });
            return;
        }

        DebugLog($"inject request pid={pid}");
        // The module reads this file while it boots, so publish the current
        // workspace right before the mapping.
        PublishWorkspacePath();
        string dllPath = await ResolveModulePathAsync();
        InjectionResult result = await Task.Run(() => injector.Inject(dllPath, pid, patchHyperion));
        DebugLog($"inject pid={pid} patcher={patchHyperion} ok={result.Ok} detail={result.Message}");
        if (result.Ok)
        {
            manualInjectAt[injectKey] = DateTime.UtcNow;
            await PostAsync(new
            {
                cmd = "injectResult",
                ok = true,
                message = patchHyperion
                    ? result.Message
                    : $"Astolfo Module injected into pid {pid}. It starts when the game finishes loading."
            });
            if (!patchHyperion)
                DllInjector.ArmMaintenance(pid, result, dllPath, DebugLog);
            ScheduleAutoExecute(pid);
            await Task.Delay(800);
            bridge.Select(pid);
            await PostBridgeStateAsync();
        }
        else
        {
            await PostAsync(new { cmd = "injectResult", ok = false, message = result.Message });
        }
    }

    /// <summary>
    /// Runs every *.lua file in the Auto-Execute folder after a fresh mapping.
    /// The module only opens its bridge once the client finished loading, so
    /// the batch waits for a live probe instead of firing at inject time.
    /// </summary>
    private void ScheduleAutoExecute(int pid)
    {
        lock (autoExecuteAt)
        {
            // A resume and a running auto-attach tick can both notice the same
            // client; one batch per client is enough.
            if (autoExecuteAt.TryGetValue(pid, out DateTime last) &&
                DateTime.UtcNow - last < TimeSpan.FromSeconds(5))
                return;
            autoExecuteAt[pid] = DateTime.UtcNow;
        }
        _ = Task.Run(() => RunAutoExecuteAsync(pid));
    }

    private async Task RunAutoExecuteAsync(int pid)
    {
        var scripts = new List<(string Name, string Source)>();
        try
        {
            if (!Directory.Exists(AutoExecuteDirectory))
                Directory.CreateDirectory(AutoExecuteDirectory);

            string[] files = Directory.GetFiles(AutoExecuteDirectory, "*.lua", SearchOption.TopDirectoryOnly);
            Array.Sort(files, StringComparer.OrdinalIgnoreCase);
            foreach (string file in files)
            {
                try { scripts.Add((Path.GetFileName(file), File.ReadAllText(file))); }
                catch (Exception ex) { DebugLog($"auto-execute: cannot read {Path.GetFileName(file)}: {ex.Message}"); }
            }
        }
        catch (Exception ex)
        {
            DebugLog("auto-execute: scan failed: " + ex.Message);
            return;
        }

        if (scripts.Count == 0)
            return;

        BridgeInstance? instance = await WaitForBridgeAsync(pid, TimeSpan.FromSeconds(120));
        if (instance is not BridgeInstance ready)
        {
            DebugLog($"auto-execute: pid {pid} never answered");
            await PostAsync(new
            {
                cmd = "autoExecute",
                ok = false,
                message = $"{scripts.Count} script(s) are waiting because the module in pid {pid} did not finish loading."
            });
            return;
        }

        string fileName = "auto-execute-" + Guid.NewGuid().ToString("N") + "-console.txt";
        string consolePath = Path.Combine(WorkspaceDirectory, fileName);
        try
        {
            Directory.CreateDirectory(WorkspaceDirectory);
            if (File.Exists(consolePath))
                File.Delete(consolePath);
        }
        catch
        {
            // The scripts still run; only their captured output is lost.
        }

        string batch = BuildAutoExecuteBatch(scripts, fileName);
        BridgeResult result = await Task.Run(() => bridge.Execute(ready, batch));
        DebugLog($"auto-execute pid={pid} files={scripts.Count} ok={result.Ok} {result.Message}");
        await PostAsync(new
        {
            cmd = "autoExecute",
            ok = result.Ok,
            message = result.Ok
                ? $"running {scripts.Count} script(s) from the Auto-Execute folder."
                : result.Message
        });
        if (result.Ok)
            await CaptureAutoExecuteConsoleAsync(consolePath);
    }

    /// <summary>Polls the module until it answers, resuming a parked mapping.</summary>
    private async Task<BridgeInstance?> WaitForBridgeAsync(int pid, TimeSpan timeout)
    {
        DateTime deadline = DateTime.UtcNow + timeout;
        while (DateTime.UtcNow < deadline)
        {
            BridgeInstance? instance = bridge.Find(pid);
            if (instance is BridgeInstance candidate)
            {
                BridgeResult probe = await Task.Run(() => bridge.Probe(candidate));
                if (probe.Ok && !probe.Suspended && !probe.Loading)
                    return candidate;
                if (probe.Suspended)
                    bridge.Control(candidate, "resume");
            }
            await Task.Delay(1000);
        }
        return null;
    }

    private async Task CaptureAutoExecuteConsoleAsync(string path)
    {
        int seenLines = 0;
        DateTime deadline = DateTime.UtcNow.AddSeconds(10);
        while (DateTime.UtcNow < deadline)
        {
            await Task.Delay(400);
            seenLines = await PumpExecutionConsoleAsync(path, seenLines, "autoExecute");
        }
    }

    private static string BuildAutoExecuteBatch(IEnumerable<(string Name, string Source)> scripts, string fileName)
    {
        const string marker = "[Auto-Execute] ";
        var builder = new StringBuilder();
        builder.Append("local __astolfo_file = ").Append(LuaQuote(fileName)).Append('\n');
        builder.Append("pcall(function() delfile(__astolfo_file) end)\n");
        builder.Append("local __astolfo_connection\n");
        builder.Append("pcall(function()\n");
        builder.Append("    __astolfo_connection = game:GetService(\"LogService\").MessageOut:Connect(function(message, messageType)\n");
        builder.Append("        pcall(function()\n");
        builder.Append("            local prefix = \"\"\n");
        builder.Append("            if messageType == Enum.MessageType.MessageError then prefix = \"error: \"\n");
        builder.Append("            elseif messageType == Enum.MessageType.MessageWarning then prefix = \"warning: \" end\n");
        builder.Append("            appendfile(__astolfo_file, prefix .. tostring(message) .. \"\\n\")\n");
        builder.Append("        end)\n");
        builder.Append("    end)\n");
        builder.Append("end)\n");
        builder.Append("pcall(function() task.delay(120, function() if __astolfo_connection then __astolfo_connection:Disconnect() end end) end)\n");
        builder.Append("local function __astolfo_auto(name, source)\n");
        builder.Append("    local chunk, compile = loadstring(source, \"@Auto-Execute/\" .. name)\n");
        builder.Append("    if not chunk then\n");
        builder.Append("        pcall(function() appendfile(__astolfo_file, ").Append(LuaQuote(marker))
            .Append(" .. name .. \" compile error: \" .. tostring(compile) .. \"\\n\") end)\n");
        builder.Append("        return\n");
        builder.Append("    end\n");
        builder.Append("    local ok, err = pcall(chunk)\n");
        builder.Append("    pcall(function()\n");
        builder.Append("        if ok then appendfile(__astolfo_file, ").Append(LuaQuote(marker)).Append(" .. name .. \" ok\\n\")\n");
        builder.Append("        else appendfile(__astolfo_file, ").Append(LuaQuote(marker)).Append(" .. name .. \" error: \" .. tostring(err) .. \"\\n\") end\n");
        builder.Append("    end)\n");
        builder.Append("end\n");

        foreach ((string name, string source) in scripts)
        {
            int equalsCount = 1;
            while (equalsCount < 64 && source.Contains("]" + new string('=', equalsCount) + "]", StringComparison.Ordinal))
                equalsCount++;
            string equals = new('=', equalsCount);
            builder.Append("task.spawn(function() __astolfo_auto(").Append(LuaQuote(name))
                .Append(", [").Append(equals).Append("[\n").Append(source)
                .Append("\n]").Append(equals).Append("]) end)\n");
        }

        return builder.ToString();
    }

    /// <summary>
    /// Picks what a manual attach should target. An explicit client choice in
    /// the UI wins; otherwise the first visible client without a live bridge,
    /// so a second Roblox window can be injected while the first one is
    /// already attached.
    /// </summary>
    private Process? InjectTarget()
    {
        List<Process> visible = VisibleRobloxClients();
        if (visible.Count == 0)
            return null;

        IReadOnlyList<BridgeInstance> attached = bridge.Discover(true);
        foreach (Process player in visible)
        {
            bool isAttached = false;
            foreach (BridgeInstance instance in attached)
            {
                if (instance.Pid == player.Id)
                {
                    isAttached = true;
                    break;
                }
            }
            if (!isAttached)
                return player;
        }

        return visible[0];
    }

    private static List<Process> VisibleRobloxClients()
    {
        var players = new List<Process>();
        foreach (Process player in Process.GetProcessesByName("RobloxPlayerBeta"))
        {
            try
            {
                if (player.MainWindowHandle != IntPtr.Zero)
                    players.Add(player);
            }
            catch
            {
                // The process exited between enumeration and the check.
            }
        }
        return players;
    }

    private bool moduleSourceLogged;

    /// <summary>
    /// Resolves the module from the local payload only. Remote downloads and
    /// automatic updates are disabled while the tool modes are being simplified.
    /// </summary>
    private Task<string> ResolveModulePathAsync()
    {
        string path = injector.DefaultModulePath;
        if (!moduleSourceLogged)
        {
            moduleSourceLogged = true;
            DebugLog("local-only module source: " + path);
        }
        return Task.FromResult(path);
    }

    private int statusPollBusy;

    /// <summary>
    /// The UI asks for the status once per poll. Overlapping requests are
    /// dropped so a slow probe cannot stack up behind the message queue.
    /// </summary>
    private async Task PollStatusAsync()
    {
        if (Interlocked.Exchange(ref statusPollBusy, 1) == 1)
            return;

        try
        {
            await PostBridgeStateAsync();
        }
        finally
        {
            Interlocked.Exchange(ref statusPollBusy, 0);
        }
    }

    private async Task PostBridgeStateAsync()
    {
        // Probing talks to Roblox over a blocking socket, so it never runs on
        // the UI thread: a stale token used to freeze the window for the whole
        // probe timeout on every status poll.
        var snapshot = await Task.Run(() =>
        {
            BridgeInstance? current = bridge.Current();
            bool ready = bridge.IsReady();
            int count = bridge.Discover().Count;
            string message = bridge.StatusMessage();
            bool emulatorReady = HyperionModes.IsReady;
            string emulatorReadiness = emulatorReady ? "ready" : HyperionModes.ReadinessText();
            string emulatorStatus = HyperionModes.ReadStatusTail(1500);
            return (current, ready, count, message, emulatorReady, emulatorReadiness, emulatorStatus);
        });

        await PostAsync(new
        {
            cmd = "bridgeStatus",
            ready = snapshot.ready,
            pid = snapshot.current?.Pid ?? 0,
            count = snapshot.count,
            auto = autoAttach,
            multiInstance = multiInstanceEnabled,
            message = snapshot.message,
            mode = toolMode,
            emulatorReady = snapshot.emulatorReady,
            emulatorReadiness = snapshot.emulatorReadiness,
            emulatorPid = emulatorPid,
            emulatorStatus = snapshot.emulatorStatus
        });
        presence.SetState(snapshot.ready
            ? $"Injected - PID: {snapshot.current?.Pid ?? 0}"
            : "Not injected");
        presence.SetEnabled(discordRpcEnabled);
        presence.SetShowTab(showRpcTab);
        presence.SetTabTitle(rpcTabTitle);
        await PostAsync(new { cmd = "rpc", enabled = discordRpcEnabled, showTab = showRpcTab });
        await PostAsync(new { cmd = "license", ok = license.Ok, message = license.Message });
    }

    private static string ResolveDataRoot()
    {
        string appDataRoot = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Astolfo");

        string? configured = LaunchOptions.Root;
        if (string.IsNullOrWhiteSpace(configured))
            configured = Environment.GetEnvironmentVariable("ASTOLFO_ROOT");
        if (!string.IsNullOrWhiteSpace(configured) && Path.IsPathFullyQualified(configured))
        {
            try
            {
                Directory.CreateDirectory(Path.Combine(configured, "Workspace"));
                Directory.CreateDirectory(Path.Combine(configured, "Auto-Execute"));
                Directory.CreateDirectory(Path.Combine(configured, "Scripts"));
                return configured;
            }
            catch
            {
                // A read-only launcher folder falls back to app-data below.
            }
        }

        try
        {
            Directory.CreateDirectory(Path.Combine(AppContext.BaseDirectory, "Workspace"));
            Directory.CreateDirectory(Path.Combine(AppContext.BaseDirectory, "Auto-Execute"));
            Directory.CreateDirectory(Path.Combine(AppContext.BaseDirectory, "Scripts"));
            return AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        }
        catch
        {
            try
            {
                Directory.CreateDirectory(Path.Combine(appDataRoot, "Workspace"));
                Directory.CreateDirectory(Path.Combine(appDataRoot, "Auto-Execute"));
                Directory.CreateDirectory(Path.Combine(appDataRoot, "Scripts"));
            }
            catch
            {
                // The module still has its app-data default.
            }
            return appDataRoot;
        }
    }

    /// <summary>
    /// The module resolves its filesystem sandbox from this file. The host is
    /// the authority because only it knows whether it was started by the
    /// portable launcher or directly from a build folder.
    /// </summary>
    private static void PublishWorkspacePath()
    {
        try
        {
            string folder = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Astolfo");
            Directory.CreateDirectory(folder);
            File.WriteAllText(
                Path.Combine(folder, "workspace-path.txt"),
                WorkspaceDirectory,
                new UTF8Encoding(false));
        }
        catch
        {
            // The module then keeps its own app-data workspace.
        }
    }

    private static string HostDebugPath => Path.Combine(WorkspaceDirectory, "host-debug.log");

    private static void DebugLog(string text)
    {
        try
        {
            Directory.CreateDirectory(WorkspaceDirectory);
            File.AppendAllText(HostDebugPath, $"{DateTime.Now:HH:mm:ss.fff} {text}{Environment.NewLine}");
        }
        catch
        {
            // Diagnostics must never break the host.
        }
    }

    private static string ReadSharedFile(string path)
    {
        try
        {
            using FileStream stream = new(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using StreamReader reader = new(stream, Encoding.UTF8);
            return reader.ReadToEnd();
        }
        catch
        {
            return string.Empty;
        }
    }

    private async Task<int> PumpConsoleAsync(string path, int seenLines)
    {
        string[] lines;
        try
        {
            using FileStream stream = new(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using StreamReader reader = new(stream, Encoding.UTF8);
            lines = reader.ReadToEnd().Split('\n');
        }
        catch (Exception ex)
        {
            DebugLog($"pump open failed: {ex.GetType().Name} {ex.Message}");
            return seenLines;
        }

        if (lines.Length <= seenLines)
            return seenLines;

        DebugLog($"pump {Path.GetFileName(path)} lines={lines.Length} seen={seenLines}");
        int limit = Math.Min(lines.Length, seenLines + 300);
        for (int index = seenLines; index < limit; index++)
        {
            string text = lines[index].TrimEnd('\r');
            if (text.Length == 0)
                continue;
            string lowered = text.ToLowerInvariant();
            bool ok = !lowered.Contains("error") && !lowered.Contains("failed") && !lowered.Contains("вњ—");
            await PostAsync(new { cmd = "testLog", text, ok });
        }

        return lines.Length;
    }

    private async Task RunTestAsync(string test)
    {
        try
        {
            await RunTestCoreAsync(test);
        }
        catch (Exception ex)
        {
            DebugLog($"runTest failed: {ex}");
            await PostAsync(new { cmd = "testDone", ok = false, message = "The host could not run the test." });
        }
    }

    private async Task RunTestCoreAsync(string test)
    {
        DebugLog($"runTest start '{test}'");
        string key = test.Trim().ToLowerInvariant();
        if (key is not ("sunc" or "unc"))
        {
            await PostAsync(new { cmd = "testDone", ok = false, message = $"Unknown test '{test}'." });
            return;
        }

        string runnerPath = Path.Combine(AppContext.BaseDirectory, "ui", "tests", key + ".lua");
        if (!File.Exists(runnerPath))
        {
            await PostAsync(new { cmd = "testDone", ok = false, message = "The selected test runner is missing." });
            return;
        }

        string consolePath = Path.Combine(WorkspaceDirectory, key + "-console.txt");
        string donePath = Path.Combine(WorkspaceDirectory, key + "-done.txt");
        string resultPath = Path.Combine(WorkspaceDirectory, key + "-result.txt");

        try
        {
            Directory.CreateDirectory(WorkspaceDirectory);
            foreach (string stale in new[] { consolePath, donePath, resultPath })
                if (File.Exists(stale))
                    File.Delete(stale);
        }
        catch
        {
            // A leftover file only costs a little duplicate output.
        }

        BridgeResult sent = await Task.Run(() => bridge.Execute(File.ReadAllText(runnerPath)));
        if (!sent.Ok)
        {
            await PostAsync(new { cmd = "testDone", ok = false, message = sent.Message });
            return;
        }

        DateTime deadline = DateTime.UtcNow.AddMinutes(25);
        int seenLines = 0;
        while (DateTime.UtcNow < deadline)
        {
            await Task.Delay(1200);
            seenLines = await PumpConsoleAsync(consolePath, seenLines);

            if (!File.Exists(donePath))
                continue;

            await Task.Delay(400);
            await PumpConsoleAsync(consolePath, seenLines);

            string status = ReadSharedFile(donePath).Trim();
            string summary = ReadSharedFile(resultPath).Trim();
            bool ok = status.StartsWith("OK", StringComparison.OrdinalIgnoreCase);
            presence.SetCapabilityScore(key, summary);
            await PostAsync(new
            {
                cmd = "testDone",
                ok,
                message = summary.Length > 0 ? summary : (status.Length > 0 ? status : "Test finished.")
            });
            return;
        }

        await PostAsync(new { cmd = "testDone", ok = false, message = "The test did not finish within 25 minutes." });
    }

    private void OpenScript()
    {
        using OpenFileDialog dialog = new()
        {
            Filter = "Lua scripts (*.lua;*.luau;*.txt)|*.lua;*.luau;*.txt|All files (*.*)|*.*",
            Title = "Open script",
            InitialDirectory = ScriptsDirectory
        };
        if (dialog.ShowDialog(this) != DialogResult.OK)
        {
            _ = PostAsync(new { cmd = "openResult", ok = false, message = "Open cancelled." });
            return;
        }

        try
        {
            string content = File.ReadAllText(dialog.FileName);
            _ = PostAsync(new { cmd = "openResult", ok = true, name = Path.GetFileName(dialog.FileName), content });
        }
        catch (Exception ex)
        {
            DebugLog($"open failed: {ex.GetType().Name} {ex.Message}");
            _ = PostAsync(new { cmd = "openResult", ok = false, message = "Open failed." });
        }
    }

    private void SaveScript(string content, string name)
    {
        using SaveFileDialog dialog = new()
        {
            Filter = "Lua scripts (*.lua)|*.lua|Text files (*.txt)|*.txt|All files (*.*)|*.*",
            FileName = Path.GetFileNameWithoutExtension(name) + ".lua",
            Title = "Save script",
            InitialDirectory = ScriptsDirectory
        };
        if (dialog.ShowDialog(this) != DialogResult.OK)
        {
            _ = PostAsync(new { cmd = "saveResult", ok = false, name, message = "Save cancelled." });
            return;
        }

        try
        {
            File.WriteAllText(dialog.FileName, content, new UTF8Encoding(false));
            _ = PostAsync(new { cmd = "saveResult", ok = true, name = Path.GetFileName(dialog.FileName) });
        }
        catch (Exception ex)
        {
            DebugLog($"save failed: {ex.GetType().Name} {ex.Message}");
            _ = PostAsync(new { cmd = "saveResult", ok = false, name, message = "Save failed." });
        }
    }

    private Task PostAsync(object message)
    {
        string json = JsonSerializer.Serialize(message);

        if (IsDisposed || Disposing)
            return Task.CompletedTask;

        if (InvokeRequired)
        {
            try
            {
                BeginInvoke(new Action(() => SendJson(json)));
            }
            catch (Exception ex)
            {
                DebugLog($"post marshal failed: {ex.GetType().Name} {ex.Message}");
            }
            return Task.CompletedTask;
        }

        SendJson(json);
        return Task.CompletedTask;
    }

    private void SendJson(string json)
    {
        try
        {
            web.CoreWebView2?.PostWebMessageAsJson(json);
        }
        catch (Exception ex)
        {
            DebugLog($"post failed: {ex.GetType().Name} {ex.Message}");
        }
    }

    [DllImport("user32.dll")] private static extern int GetDpiForWindow(IntPtr hWnd);
    [DllImport("user32.dll")] private static extern bool ReleaseCapture();
    [DllImport("user32.dll")] private static extern IntPtr SendMessage(IntPtr hWnd, int msg, int wParam, int lParam);
    [DllImport("dwmapi.dll")] private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
    private const int WM_NCLBUTTONDOWN = 0xA1;
    private const int HTCAPTION = 2;
}

internal readonly record struct BridgeResult(bool Ok, string Message, bool Suspended = false, bool Loading = false);

internal readonly record struct BridgeInstance(int Pid, int Port, string Token, string TokenPath);

[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal sealed class AstolfoBridge
{
    private const int DefaultPort = 6969;
    private const int TokenBytes = 32;
    private const int MaxScriptBytes = 8 * 1024 * 1024;
    private const int MaxEncodedBodyBytes = 32 * 1024 * 1024;
    private const string UserAgent = "AstolfoUI/1.0";
    private const int ProbeTimeoutMs = 1200;
    private const int RequestTimeoutMs = 4000;

    private static readonly HttpClient Http = CreateHttpClient();

    private enum HttpFailure { None, Timeout, Connect, Io, Other }

    private readonly record struct HttpReply(int Status, string Body, HttpFailure Failure, string Error)
    {
        public bool TransportOk => Failure == HttpFailure.None;
    }

    private readonly object gate = new();
    private List<BridgeInstance> instances = new();
    private DateTime scannedAt = DateTime.MinValue;
    private int probePid = -1;
    private DateTime probeAt = DateTime.MinValue;
    private bool probeOk;
    private bool probeSuspended;
    private bool probeLoading;

    private static HttpClient CreateHttpClient()
    {
        var handler = new SocketsHttpHandler
        {
            UseProxy = false,
            AllowAutoRedirect = false,
            ConnectTimeout = TimeSpan.FromMilliseconds(ProbeTimeoutMs),
            PooledConnectionIdleTimeout = TimeSpan.FromSeconds(10)
        };
        return new HttpClient(handler) { Timeout = Timeout.InfiniteTimeSpan };
    }

    private static string LocalAppData => Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);

    public BridgeInstance? Selected { get; private set; }

    /// <summary>True only after the UI explicitly picked a client.</summary>
    public bool SelectedByUser { get; private set; }

    public IReadOnlyList<BridgeInstance> Discover(bool force = false)
    {
        lock (gate)
        {
            if (!force && DateTime.UtcNow - scannedAt < TimeSpan.FromMilliseconds(750))
                return instances;
            scannedAt = DateTime.UtcNow;

            var found = new List<BridgeInstance>();
            var seenPorts = new HashSet<int>();
            foreach (string path in EnumerateTokenFiles())
            {
                if (ReadInstance(path) is not BridgeInstance instance)
                    continue;
                // A crashed client can leave its token behind. Offering that
                // ghost as the selected client makes every later probe and
                // manual attach target a pid that no longer exists.
                if (instance.Pid > 0 && !ProcessAlive(instance.Pid))
                    continue;
                if (!seenPorts.Add(instance.Port))
                    continue;
                found.Add(instance);
            }

            found.Sort((a, b) => b.Pid.CompareTo(a.Pid));
            instances = found;

            // The legacy single-instance token has no pid, so a leftover file
            // would otherwise look like a live client. Drop everything when no
            // Roblox process is running.
            if (instances.Count > 0 && Process.GetProcessesByName("RobloxPlayerBeta").Length == 0)
                instances = new List<BridgeInstance>();

            if (Selected is BridgeInstance selected &&
                !found.Any(i => i.Pid == selected.Pid && i.Port == selected.Port))
            {
                Selected = null;
                SelectedByUser = false;
            }

            return instances;
        }
    }

    public bool Select(int pid)
    {
        IReadOnlyList<BridgeInstance> list = Discover(true);
        BridgeInstance? match = null;
        foreach (BridgeInstance instance in list)
        {
            if (pid <= 0 || instance.Pid == pid)
            {
                match = instance;
                break;
            }
        }

        if (match is not BridgeInstance selected)
            return false;

        Selected = selected;
        SelectedByUser = true;
        probePid = -1;
        return true;
    }

    public BridgeInstance? Current()
    {
        IReadOnlyList<BridgeInstance> list = Discover();
        if (Selected is BridgeInstance selected)
        {
            foreach (BridgeInstance instance in list)
            {
                if (instance.Pid == selected.Pid && instance.Port == selected.Port)
                    return instance;
            }
        }

        if (list.Count > 0)
        {
            Selected = list[0];
            return Selected;
        }

        return null;
    }

    /// <summary>Token for a pid, even when another client is selected in the UI.</summary>
    public BridgeInstance? Find(int pid)
    {
        foreach (BridgeInstance instance in Discover(true))
        {
            if (instance.Pid == pid)
                return instance;
        }
        return null;
    }

    /// <summary>
    /// Sends a control request to an already mapped module over POST /request.
    /// Returns "K" (was live), "S" (was parked and is being re-armed) or null
    /// when the bridge did not answer.
    /// </summary>
    public string? Control(BridgeInstance instance, string command)
    {
        HttpReply reply = PostJson(instance, "request", new { request = command }, RequestTimeoutMs);
        if (!reply.TransportOk || reply.Status != 200)
            return null;

        try
        {
            using JsonDocument document = JsonDocument.Parse(reply.Body);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
                return null;
            if (!root.TryGetProperty("ok", out JsonElement ok) || ok.ValueKind != JsonValueKind.True)
                return null;
            bool wasSuspended = root.TryGetProperty("was_suspended", out JsonElement was) &&
                was.ValueKind == JsonValueKind.True;
            bool initialized = root.TryGetProperty("initialized", out JsonElement init) &&
                init.ValueKind == JsonValueKind.True;
            return wasSuspended || !initialized ? "S" : "K";
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>
    /// Parks every module this user has running, so closing the host does not
    /// leave executor hooks inside a live Roblox client.
    /// </summary>
    public int PauseAll()
    {
        int paused = 0;
        foreach (BridgeInstance instance in Discover(true))
        {
            try
            {
                if (Control(instance, "pause") is not null)
                    paused++;
            }
            catch
            {
                // The client exited between discovery and the control request.
            }
        }
        return paused;
    }

    public bool IsReady() => Probe() is { Ok: true, Suspended: false, Loading: false };

    public string StatusMessage()
    {
        IReadOnlyList<BridgeInstance> list = Discover(true);
        BridgeInstance? current = Current();
        if (current is null)
            return "Astolfo Module.dll is not loaded. Click the plug icon to inject it.";

        BridgeInstance instance = current.Value;
        BridgeResult probe = Probe();
        if (!probe.Ok)
            return $"Client {instance.Pid} does not answer. Restart Roblox and click the plug icon again.";
        if (probe.Suspended)
            return $"Client {instance.Pid} has Astolfo parked. Click inject to re-arm it.";
        if (probe.Loading)
            return $"Client {instance.Pid} has Astolfo loaded; waiting for Roblox to finish loading.";

        return list.Count > 1
            ? $"Module is responding in {list.Count} clients."
            : "Module is responding.";
    }

    /// <summary>
    /// Probes the selected module over the loopback HTTP bridge, so a stale
    /// token cannot look healthy.
    /// </summary>
    public BridgeResult Probe()
    {
        if (Current() is not BridgeInstance instance)
            return new(false, "Astolfo Module.dll is not loaded.");
        return Probe(instance);
    }

    /// <summary>
    /// Checks that the mapped module answers without handing it a script. The
    /// module exposes the Solara-style loopback API: POST /state with the GUID
    /// header returns the bridge state and never enters Lua.
    /// </summary>
    public BridgeResult Ping(BridgeInstance instance)
    {
        HttpReply reply = PostJson(instance, "state", new { }, ProbeTimeoutMs);
        if (!reply.TransportOk)
            return new(false, "Module is not responding: " + reply.Error);
        if (reply.Status == 401 || reply.Status == 403)
            return new(false, "Astolfo Module.dll rejected the bridge token; restart Roblox.");
        if (reply.Status != 200)
            return new(false, $"Astolfo Module bridge returned HTTP {reply.Status}.");

        if (!TryReadState(reply.Body, out bool initialized, out bool suspended))
            return new(false, "Astolfo Module bridge sent an invalid state response.");
        // A parked module has been Reset(), so it also reports initialized=false.
        // Only an initialized=false module that is not parked is still loading.
        if (suspended)
            return new(true, "Module is parked.", Suspended: true);
        if (!initialized)
            return new(true, "Roblox is still loading.", Loading: true);
        return new(true, "Module is responding.");
    }

    /// <summary>Probe a specific client instead of the selected one.</summary>
    public BridgeResult Probe(BridgeInstance instance)
    {
        if (instance.Pid == probePid && DateTime.UtcNow - probeAt < TimeSpan.FromSeconds(2))
        {
            string message = probeSuspended ? "Module is parked."
                : probeLoading ? "Roblox is still loading."
                : probeOk ? "Module is responding."
                : "Module is not responding.";
            return new(probeOk, message, probeSuspended, probeLoading);
        }

        probePid = instance.Pid;
        probeAt = DateTime.UtcNow;
        BridgeResult result = Ping(instance);
        probeOk = result.Ok;
        probeSuspended = result.Suspended;
        probeLoading = result.Loading;
        return result;
    }

    public BridgeResult Execute(string script)
    {
        if (Current() is not BridgeInstance instance)
            return new(false, "Astolfo Module.dll is not loaded in Roblox; no bridge token was created.");
        return Execute(instance, script);
    }

    /// <summary>Sends a script to one client, even when another one is selected.</summary>
    public BridgeResult Execute(BridgeInstance instance, string script)
    {
        if (string.IsNullOrWhiteSpace(script))
            return new(false, "The editor is empty.");

        int payloadLength = Encoding.UTF8.GetByteCount(script);
        if (payloadLength > MaxScriptBytes)
            return new(false, "The script exceeds the 8 MiB bridge limit.");

        HttpReply reply = PostJson(instance, "execute_script",
            new { script, client_id = instance.Pid.ToString() }, RequestTimeoutMs);
        if (!reply.TransportOk)
        {
            string message = reply.Failure switch
            {
                HttpFailure.Timeout => $"Astolfo Module bridge timed out on 127.0.0.1:{instance.Port} (pid {instance.Pid}).",
                HttpFailure.Connect => $"Astolfo is not listening on 127.0.0.1:{instance.Port} (pid {instance.Pid}).",
                HttpFailure.Io => "Astolfo Module.dll closed the bridge connection; restart Roblox.",
                _ => "Bridge error: " + reply.Error
            };
            return new(false, message);
        }
        if (reply.Status == 401 || reply.Status == 403)
            return new(false, "Astolfo Module.dll rejected the bridge token; restart Roblox.");

        if (!TryReadExecuteReply(reply.Body, out bool accepted, out bool suspended, out string error))
            return new(false, $"Astolfo Module bridge returned HTTP {reply.Status}.");
        if (!accepted)
        {
            string message = error.Length > 0
                ? error
                : $"Astolfo Module rejected the script (HTTP {reply.Status}).";
            return new(false, message, suspended);
        }

        return new(true, $"Sent {payloadLength:n0} bytes to Astolfo (pid {instance.Pid}).");
    }

    private static HttpReply PostJson(BridgeInstance instance, string route, object payload, int timeoutMs)
    {
        try
        {
            byte[] content = JsonSerializer.SerializeToUtf8Bytes(payload);
            if (content.Length > MaxEncodedBodyBytes)
                return new(0, string.Empty, HttpFailure.Other, "The script exceeds the 8 MiB bridge limit.");

            using HttpRequestMessage request = new(
                HttpMethod.Post, $"http://127.0.0.1:{instance.Port}/{route}");
            request.Headers.TryAddWithoutValidation("User-Agent", UserAgent);
            request.Headers.TryAddWithoutValidation("GUID", instance.Token);
            request.Content = new ByteArrayContent(content);
            request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/json") { CharSet = "utf-8" };

            using CancellationTokenSource cts = new(timeoutMs);
            using HttpResponseMessage response = Http.Send(request, HttpCompletionOption.ResponseContentRead, cts.Token);
            using Stream stream = response.Content.ReadAsStream(cts.Token);
            using StreamReader reader = new(stream, Encoding.UTF8);
            string body = reader.ReadToEndAsync(cts.Token).GetAwaiter().GetResult();
            return new((int)response.StatusCode, body, HttpFailure.None, string.Empty);
        }
        catch (OperationCanceledException)
        {
            return new(0, string.Empty, HttpFailure.Timeout, "timed out");
        }
        catch (HttpRequestException ex) when (ex.InnerException is SocketException socketError)
        {
            HttpFailure failure = socketError.SocketErrorCode switch
            {
                SocketError.TimedOut => HttpFailure.Timeout,
                SocketError.ConnectionRefused => HttpFailure.Connect,
                _ => HttpFailure.Io
            };
            return new(0, string.Empty, failure, socketError.Message);
        }
        catch (HttpRequestException ex)
        {
            return new(0, string.Empty, HttpFailure.Io, ex.Message);
        }
        catch (IOException ex)
        {
            return new(0, string.Empty, HttpFailure.Io, ex.Message);
        }
        catch (Exception ex)
        {
            return new(0, string.Empty, HttpFailure.Other, ex.Message);
        }
    }

    private static bool TryReadState(string body, out bool initialized, out bool suspended)
    {
        initialized = false;
        suspended = false;
        try
        {
            using JsonDocument document = JsonDocument.Parse(body);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
                return false;
            if (!root.TryGetProperty("ok", out JsonElement ok) || ok.ValueKind != JsonValueKind.True)
                return false;
            initialized = root.TryGetProperty("initialized", out JsonElement init) &&
                init.ValueKind == JsonValueKind.True;
            suspended = root.TryGetProperty("suspended", out JsonElement susp) &&
                susp.ValueKind == JsonValueKind.True;
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static bool TryReadExecuteReply(string body, out bool accepted, out bool suspended, out string error)
    {
        accepted = false;
        suspended = false;
        error = string.Empty;
        try
        {
            using JsonDocument document = JsonDocument.Parse(body);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("ok", out JsonElement ok) ||
                ok.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                return false;
            accepted = ok.ValueKind == JsonValueKind.True;
            suspended = root.TryGetProperty("suspended", out JsonElement susp) &&
                susp.ValueKind == JsonValueKind.True;
            if (root.TryGetProperty("error", out JsonElement errorElement) &&
                errorElement.ValueKind == JsonValueKind.String)
                error = errorElement.GetString() ?? string.Empty;
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static bool ProcessAlive(int pid)
    {
        try
        {
            using Process process = Process.GetProcessById(pid);
            return !process.HasExited;
        }
        catch
        {
            return false;
        }
    }

    private static IEnumerable<string> EnumerateTokenFiles()
    {
        string folder = Path.Combine(LocalAppData, "Astolfo", "instances");
        if (!Directory.Exists(folder))
            yield break;

        // The module always writes a per-pid token. The old single-instance
        // port.token is deliberately ignored: after a crash it survives with
        // the dead client's token and used to look like a live bridge. The
        // current module still mirrors token 6969 into port.token, so it must
        // be skipped here or the shared port can hide the real per-pid entry.
        foreach (string path in Directory.EnumerateFiles(folder, "*.token"))
        {
            if (string.Equals(Path.GetFileName(path), "port.token", StringComparison.OrdinalIgnoreCase))
                continue;
            yield return path;
        }
    }

    private static BridgeInstance? ReadInstance(string path)
    {
        int pid = 0;
        string stem = Path.GetFileNameWithoutExtension(path);
        if (!string.Equals(stem, "port", StringComparison.OrdinalIgnoreCase))
            int.TryParse(stem, out pid);

        string raw;
        try
        {
            raw = File.ReadAllText(path, Encoding.UTF8).Trim();
        }
        catch
        {
            return null;
        }

        if (raw.Length == 0)
            return null;

        int port = DefaultPort;
        string token = raw;
        int space = raw.IndexOf(' ');
        if (space > 0)
        {
            if (!int.TryParse(raw[..space], out port) || port <= 0 || port > 65535)
                return null;
            token = raw[(space + 1)..].Trim();
        }

        if (token.Length != TokenBytes || token.Any(c => !Uri.IsHexDigit(c)))
            return null;

        if (pid != 0)
        {
            Process probe;
            try
            {
                probe = Process.GetProcessById(pid);
            }
            catch
            {
                // The client is gone; drop its file so the list stays clean.
                try { File.Delete(path); } catch { }
                return null;
            }

            bool reusedPid = false;
            try
            {
                reusedPid = !string.Equals(probe.ProcessName, "RobloxPlayerBeta", StringComparison.OrdinalIgnoreCase);
            }
            catch
            {
                // The process exited or cannot be inspected; keep the entry.
            }
            finally
            {
                probe.Dispose();
            }

            if (reusedPid)
            {
                // The pid now belongs to another process: the token is a
                // leftover from a dead client and must not shadow a fresh one.
                try { File.Delete(path); } catch { }
                return null;
            }
        }

        return new BridgeInstance(pid, port, token, path);
    }
}

internal readonly record struct InjectionResult(bool Ok, string Message, string BaseAddress = "", string SnapshotDir = "");

[System.Reflection.Obfuscation(Feature = "strings", Exclude = false, ApplyToMembers = true)]
[System.Reflection.Obfuscation(Feature = "mutation", Exclude = false, ApplyToMembers = true)]
internal sealed class DllInjector
{
    public const string ModuleFileName = "Astolfo Module.dll";
    public const string ManualMapperFileName = "ManualMapper.exe";
    public const string LiveSupportedBuild = "0.751.0.7511605";
    public const string LiveSupportedVersion = "version-52ce6b53b208434f";
    public const string LiveSupportedDllSha256 = "EDD15703D5C962232593409ACC76AF903BED2156CC8B72EF546AE7ADD6E3994C";

    /// <summary>
    /// The module's client offsets and live hooks are compiled for the build
    /// identified by this RobloxPlayerBeta.dll hash. Solara mode has no
    /// Hyperion patch table to fall back on, so a mismatch is reported before
    /// ManualMapper is started.
    /// </summary>
    public static string? LiveCompatibilityError(Process target)
    {
        string? exePath;
        try
        {
            exePath = target.MainModule?.FileName;
        }
        catch
        {
            exePath = null;
        }
        if (string.IsNullOrWhiteSpace(exePath))
            return "Solara mode cannot read the Roblox client path to verify its build.";

        string? folder = Path.GetDirectoryName(exePath);
        if (string.IsNullOrWhiteSpace(folder))
            return "Solara mode cannot locate the Roblox client folder.";
        string dllPath = Path.Combine(folder, "RobloxPlayerBeta.dll");
        if (!File.Exists(dllPath))
            return "Solara mode could not find RobloxPlayerBeta.dll beside the running client.";

        string sha = Sha256Of(dllPath);
        if (sha.Length == 0)
            return "Solara mode could not hash RobloxPlayerBeta.dll from the running client.";
        if (string.Equals(sha, LiveSupportedDllSha256, StringComparison.OrdinalIgnoreCase))
            return null;

        string folderName = Path.GetFileName(folder.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar));
        return $"Solara mode supports Roblox {LiveSupportedBuild} ({LiveSupportedVersion}) only; " +
               $"this client is {folderName} (RobloxPlayerBeta.dll SHA-256 {sha}). " +
               "Use Hyperion Emulator or a supported client build.";
    }

    public static string PayloadDirectory => LaunchOptions.PayloadRoot ?? AppContext.BaseDirectory;

    public static string LocalDataDirectory => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Astolfo");

    public static string PayloadPath(string name) => Path.Combine(PayloadDirectory, name);

    public static string CachePath => Path.Combine(LocalDataDirectory, ModuleFileName);

    public static string ManualMapperPath
    {
        get
        {
            string[] candidates =
            {
                Path.Combine(PayloadDirectory, ManualMapperFileName),
                Path.Combine(AppContext.BaseDirectory, ManualMapperFileName)
            };
            foreach (string candidate in candidates)
            {
                string full = Path.GetFullPath(candidate);
                if (File.Exists(full))
                    return full;
            }
            return Path.GetFullPath(candidates[0]);
        }
    }

    /// <summary>
    /// Local-only module resolution. Remote downloads, license-site listings
    /// and automatic updates were removed, so the module always comes from the
    /// payload shipped with this host (or the last local cache as a fallback).
    /// </summary>
    public string DefaultModulePath
    {
        get
        {
            string[] candidates =
            {
                Path.Combine(PayloadDirectory, ModuleFileName),
                Path.Combine(AppContext.BaseDirectory, ModuleFileName),
                Path.Combine(LocalDataDirectory, ModuleFileName),
                Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "..", "..", "build", "bin", "x64", "Release", ModuleFileName),
                Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "..", "build", "bin", "x64", "Release", ModuleFileName)
            };

            foreach (string candidate in candidates)
            {
                string fullPath = Path.GetFullPath(candidate);
                if (File.Exists(fullPath))
                    return fullPath;
            }

            return Path.GetFullPath(candidates[0]);
        }
    }

    public static string LastResolution { get; private set; } = "local-only resolution not checked";

    public static string DescribeResolution()
    {
        string module = new DllInjector().DefaultModulePath;
        string mapper = ManualMapperPath;
        LastResolution = "local-only; module=" + module + " mapper=" + mapper;
        return LastResolution;
    }

    public static string Sha256Of(string path)
    {
        try
        {
            using FileStream stream = File.OpenRead(path);
            return Convert.ToHexString(SHA256.HashData(stream));
        }
        catch
        {
            return string.Empty;
        }
    }

    public InjectionResult Inject(string dllPath, int pid = 0, bool patchHyperion = false)
    {
        if (!File.Exists(dllPath))
            return new(false, "Astolfo Module.dll was not found.");

        string fullPath = Path.GetFullPath(dllPath);
        if (!File.Exists(ManualMapperPath))
            return new(false, "ManualMapper.exe was not found beside the host.");

        var arguments = new List<string> { fullPath };
        if (pid > 0)
        {
            arguments.Add("--pid");
            arguments.Add(pid.ToString());
        }
        if (patchHyperion)
            arguments.Add("--patch");

        // Live (Solara) injection maps the module over a signed system DLL view
        // so Hyperion's image trust check accepts it. The overwritten pages of
        // that view are then swapped back to the pristine host bytes during
        // each integrity tick window (see ImageMaintenance).
        string snapshotDir = string.Empty;
        var extraEnv = new Dictionary<string, string>();
        if (!patchHyperion && pid > 0)
        {
            string? hostImage = SelectHostImage(fullPath);
            if (hostImage is null)
                return new(false, "Live injection needs a signed system DLL image at least as large as Astolfo Module.dll.");
            snapshotDir = Path.Combine(LocalDataDirectory, "live", pid.ToString());
            try
            {
                if (Directory.Exists(snapshotDir))
                    Directory.Delete(snapshotDir, true);
                Directory.CreateDirectory(snapshotDir);
            }
            catch (Exception ex)
            {
                return new(false, "Live injection could not prepare its snapshot folder: " + ex.Message);
            }
            extraEnv["ORION_HOSTIMAGE"] = hostImage;
            extraEnv["ORION_SNAPSHOT_DIR"] = snapshotDir;
        }
        InjectionResult result = RunManualMapper(arguments, patchHyperion, extraEnv: extraEnv);
        if (result.Ok && snapshotDir.Length > 0)
            return result with { SnapshotDir = snapshotDir };
        return result;
    }

    private static uint ModuleImageSize(string modulePath)
    {
        try
        {
            using FileStream stream = File.OpenRead(modulePath);
            using var reader = new BinaryReader(stream);
            stream.Seek(0x3C, SeekOrigin.Begin);
            int pe = reader.ReadInt32();
            if (pe <= 0)
                return 0;
            stream.Seek(pe + 24 + 56, SeekOrigin.Begin);
            return reader.ReadUInt32();
        }
        catch
        {
            return 0;
        }
    }

    private static string? SelectHostImage(string modulePath)
    {
        uint need = ModuleImageSize(modulePath);
        if (need == 0)
            return null;
        string system = Environment.SystemDirectory;
        foreach (string name in new[] { "dbgeng.dll", "shell32.dll" })
        {
            string path = Path.Combine(system, name);
            try
            {
                FileInfo info = new(path);
                if (info.Exists && info.Length >= need)
                    return path;
            }
            catch
            {
            }
        }
        return null;
    }

    public static void ArmMaintenance(int pid, InjectionResult result, string modulePath, Action<string> log)
    {
        if (string.IsNullOrEmpty(result.BaseAddress) || string.IsNullOrEmpty(result.SnapshotDir))
        {
            log("maint: not armed (missing image base or snapshot folder)");
            return;
        }
        string text = result.BaseAddress.Trim();
        if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
            text = text[2..];
        if (!ulong.TryParse(text, System.Globalization.NumberStyles.HexNumber,
                            System.Globalization.CultureInfo.InvariantCulture, out ulong imageBase) ||
            imageBase == 0)
        {
            log("maint: not armed (bad image base " + result.BaseAddress + ")");
            return;
        }
        ImageMaintenance.Start(pid, imageBase, result.SnapshotDir, modulePath, log);
    }

    /// <summary>
    /// Restarts the tick-window maintenance for an already mapped live module
    /// (a module parked by a previous host session). The snapshot folder and
    /// image base are kept beside the snapshots, so a reopened host can arm
    /// the same mapping again without remapping it.
    /// </summary>
    public static bool TryResumeMaintenance(int pid, Action<string> log)
    {
        try
        {
            string snapshotDir = Path.Combine(LocalDataDirectory, "live", pid.ToString());
            string baseFile = Path.Combine(snapshotDir, "base.txt");
            if (!File.Exists(baseFile) ||
                !File.Exists(Path.Combine(snapshotDir, "host_pristine.bin")))
                return false;
            string text = File.ReadAllText(baseFile).Trim();
            if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                text = text[2..];
            if (!ulong.TryParse(text, System.Globalization.NumberStyles.HexNumber,
                                System.Globalization.CultureInfo.InvariantCulture, out ulong imageBase) ||
                imageBase == 0)
                return false;
            return ImageMaintenance.Start(pid, imageBase, snapshotDir, new DllInjector().DefaultModulePath, log);
        }
        catch (Exception ex)
        {
            log("maint: resume failed: " + ex.Message);
            return false;
        }
    }

    /// <summary>Applies the validated Hyperion patch set to the target's RobloxPlayerBeta.dll.</summary>
    public InjectionResult PatchHyperion(int pid)
    {
        if (pid <= 0)
            return new(false, "Select a Roblox client first.");
        if (!File.Exists(ManualMapperPath))
            return new(false, "ManualMapper.exe was not found beside the host.");

        var arguments = new List<string> { "--patch-only", "--pid", pid.ToString() };
        return RunManualMapper(arguments, patchHyperion: false, patchOnly: true);
    }

    private static InjectionResult RunManualMapper(List<string> arguments, bool patchHyperion, bool patchOnly = false,
                                                   Dictionary<string, string>? extraEnv = null)
    {
        var startInfo = new ProcessStartInfo
        {
            FileName = ManualMapperPath,
            WorkingDirectory = Path.GetDirectoryName(ManualMapperPath)!,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true
        };
        foreach (string argument in arguments)
            startInfo.ArgumentList.Add(argument);
        if (patchHyperion)
        {
            startInfo.Environment["ORION_PATCH_HYPERION"] = "1";
            startInfo.Environment.Remove("ORION_LOADLIB");
            startInfo.Environment.Remove("ORION_HOSTIMAGE");
            startInfo.Environment.Remove("ORION_SNAPSHOT_DIR");
        }
        else if (patchOnly)
        {
            startInfo.Environment.Remove("ORION_LOADLIB");
            startInfo.Environment.Remove("ORION_HOSTIMAGE");
            startInfo.Environment.Remove("ORION_SNAPSHOT_DIR");
        }
        else
        {
            // Live injection always goes through the signed host-image view;
            // never inherit stale overrides from the parent environment.
            startInfo.Environment.Remove("ORION_LOADLIB");
            startInfo.Environment.Remove("ORION_SECIMAGE");
            startInfo.Environment.Remove("ORION_HOSTIMAGE");
            startInfo.Environment.Remove("ORION_SNAPSHOT_DIR");
        }
        if (extraEnv is not null)
        {
            foreach (KeyValuePair<string, string> pair in extraEnv)
                startInfo.Environment[pair.Key] = pair.Value;
        }

        using Process? mapper = Process.Start(startInfo);
        if (mapper is null)
            return new(false, "ManualMapper.exe could not be started.");

        if (!mapper.WaitForExit(60000))
        {
            try { mapper.Kill(entireProcessTree: true); } catch { }
            return new(false, "ManualMapper.exe timed out after 60 seconds.");
        }

        string output = mapper.StandardOutput.ReadToEnd().Trim();
        string error = mapper.StandardError.ReadToEnd().Trim();
        string detail = string.Join(" | ", new[] { output, error }.Where(text => !string.IsNullOrWhiteSpace(text)));
        if (mapper.ExitCode != 0)
        {
            // The mapper reports an unusable dependency on stderr before it
            // fails ("inject failed: MSVCP140.dll"). That line is the whole
            // answer for the user, so never replace it with a bare exit code.
            int marker = error.IndexOf("inject failed:", StringComparison.OrdinalIgnoreCase);
            if (marker >= 0)
                return new(false, error[marker..].Replace('\r', ' ').Replace('\n', ' ').Trim());
            return new(false, string.IsNullOrWhiteSpace(detail)
                ? $"Manual mapper failed with exit code {mapper.ExitCode}."
                : detail);
        }

        string success = patchOnly
            ? "Hyperion patch completed."
            : patchHyperion
                ? "Hyperion patches applied and Astolfo Module injected."
                : "Manual map completed.";

        string baseAddress = string.Empty;
        System.Text.RegularExpressions.Match baseMatch =
            System.Text.RegularExpressions.Regex.Match(output, @"(?:^|\s)base:\s*0x([0-9a-fA-F]+)");
        if (baseMatch.Success)
            baseAddress = "0x" + baseMatch.Groups[1].Value;
        if (baseAddress.Length > 0 && extraEnv is not null &&
            extraEnv.TryGetValue("ORION_SNAPSHOT_DIR", out string? snapshotDir) && snapshotDir.Length > 0)
        {
            try { File.WriteAllText(Path.Combine(snapshotDir, "base.txt"), baseAddress); }
            catch { }
        }
        return new(true, string.IsNullOrWhiteSpace(detail) ? success : detail, baseAddress);
    }
}
