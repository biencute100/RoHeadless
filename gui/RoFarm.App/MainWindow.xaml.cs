using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Threading;
using Microsoft.Web.WebView2.Core;
using WinForms = System.Windows.Forms;

namespace RoFarm.App;

public partial class MainWindow : Window
{
    static readonly JsonSerializerOptions JsonOpts = new(JsonSerializerDefaults.Web);
    readonly PcVitals _vitals = new();
    readonly DispatcherTimer _tick = new() { Interval = TimeSpan.FromSeconds(1) };

    WinForms.NotifyIcon? _tray;
    bool _webReady;
    bool _reallyClosing;
    string? _activeConsoleAccountId;

    static string UiFolder => Path.Combine(AppContext.BaseDirectory, "ui");

    public MainWindow()
    {
        InitializeComponent();
        Web.DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 16, 21, 43);

        App.Runner.StateChanged += id =>
            Dispatcher.BeginInvoke(() => PushFullSnapshot());

        App.Runner.LogAppended += (id, entry) =>
        {
            if (_activeConsoleAccountId == id)
                Dispatcher.BeginInvoke(() => Post(new { type = "logLine", accountId = id, entry }));
        };

        SetupTray();

        Loaded += (_, _) => _ = InitWebAsync();
        StateChanged += (_, _) =>
        {
            // Adjust border thickness when maximized so content doesn't clip off-screen
            RootGrid.Margin = WindowState == WindowState.Maximized ? new Thickness(7) : new Thickness(0);
            Post(new { type = "windowState", maximized = WindowState == WindowState.Maximized });
        };
        Closing += OnWindowClosing;
    }

    void SetupTray()
    {
        try
        {
            var icoPath = Path.Combine(AppContext.BaseDirectory, "Assets", "RoFarm.ico");
            var icon = File.Exists(icoPath)
                ? new System.Drawing.Icon(icoPath)
                : System.Drawing.SystemIcons.Application;

            var menu = new WinForms.ContextMenuStrip();
            menu.Items.Add("Open RoFarm", null, (_, _) => Dispatcher.Invoke(RestoreFromTray));
            menu.Items.Add(new WinForms.ToolStripSeparator());
            menu.Items.Add("Start All", null, (_, _) => _ = App.Runner.StartAllAsync());
            menu.Items.Add("Stop All", null, (_, _) => _ = App.Runner.StopAllAsync());
            menu.Items.Add(new WinForms.ToolStripSeparator());
            menu.Items.Add("Exit", null, (_, _) => Dispatcher.Invoke(ExitApplication));

            _tray = new WinForms.NotifyIcon
            {
                Icon = icon,
                Text = "RoFarm — Headless Multi-Account Manager",
                Visible = true,
                ContextMenuStrip = menu,
            };
            _tray.DoubleClick += (_, _) => Dispatcher.Invoke(RestoreFromTray);
        }
        catch { }
    }

    void RestoreFromTray()
    {
        Show();
        if (WindowState == WindowState.Minimized)
            WindowState = WindowState.Normal;
        Activate();
    }

    async void ExitApplication()
    {
        _reallyClosing = true;
        _tick.Stop();
        try { await App.Runner.StopAllAsync(); } catch { }
        if (_tray is not null)
        {
            _tray.Visible = false;
            _tray.Dispose();
            _tray = null;
        }
        Close();
    }

    void OnWindowClosing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        if (!_reallyClosing && App.Store.State.Settings.MinimizeToTray)
        {
            e.Cancel = true;
            Hide();
            return;
        }
        _tick.Stop();
        if (_tray is not null)
        {
            _tray.Visible = false;
            _tray.Dispose();
            _tray = null;
        }
    }

    async Task InitWebAsync()
    {
        try
        {
            var uiIndex = Path.Combine(UiFolder, "index.html");
            if (!File.Exists(uiIndex))
            {
                SplashStatus.Text = $"UI bundle not found at {uiIndex}. Run npm run build in gui/ui.";
                return;
            }

            var webData = Path.Combine(App.Store.DataDir, "webui");
            Directory.CreateDirectory(webData);
            var env = await CoreWebView2Environment.CreateAsync(null, webData);
            await Web.EnsureCoreWebView2Async(env);

            var core = Web.CoreWebView2;
            core.Settings.AreDefaultContextMenusEnabled = false;
            core.Settings.IsStatusBarEnabled = false;
            core.Settings.IsZoomControlEnabled = false;
            core.SetVirtualHostNameToFolderMapping("rofarm.local", UiFolder, CoreWebView2HostResourceAccessKind.DenyCors);

            core.WebMessageReceived += (_, e) => _ = HandleWebMessageAsync(e.WebMessageAsJson);
            core.NewWindowRequested += (_, e) => { e.Handled = true; OpenExternal(e.Uri); };
            core.NavigationStarting += (_, e) =>
            {
                if (!e.Uri.StartsWith("https://rofarm.local/", StringComparison.OrdinalIgnoreCase))
                {
                    e.Cancel = true;
                    OpenExternal(e.Uri);
                }
            };
            core.DOMContentLoaded += (_, _) =>
            {
                _webReady = true;
                SplashCover.Visibility = Visibility.Collapsed;
                PushFullSnapshot();
                _tick.Tick += (_, _) => PushTelemetryTick();
                _tick.Start();
            };

            core.Navigate("https://rofarm.local/index.html");
        }
        catch (Exception ex)
        {
            SplashStatus.Text = $"WebView2 init failed: {ex.Message}";
        }
    }

    void Post(object payload)
    {
        if (!_webReady || Web.CoreWebView2 is null) return;
        try
        {
            Web.CoreWebView2.PostWebMessageAsJson(JsonSerializer.Serialize(payload, JsonOpts));
        }
        catch { }
    }

    void PushFullSnapshot()
    {
        var (runCount, ramMb) = App.Runner.GetResourceTotals();
        var vitals = _vitals.Sample(runCount, ramMb);
        var corePath = App.Runner.ResolveCorePath();

        // Never expose SealedCookie / SealedPassword to frontend JS
        var safeAccounts = App.Store.State.Accounts.Select(a => new
        {
            a.Id,
            a.UserId,
            a.Username,
            a.DisplayName,
            a.AvatarUrl,
            a.GroupId,
            a.ScriptOverrideId,
            a.PrivateServer,
            a.PinnedProxyId,
            a.Flag,
            a.FlagDetail,
            a.ReplacedByAccountId,
            a.AddedUtc,
            HasCookie = !string.IsNullOrWhiteSpace(a.SealedCookie),
            HasPassword = !string.IsNullOrWhiteSpace(a.SealedPassword),
        }).ToList();

        Post(new
        {
            type = "snapshot",
            accounts = safeAccounts,
            groups = App.Store.State.Groups,
            scripts = App.Store.State.Scripts,
            proxies = App.Store.State.Proxies,
            webhooks = App.Store.State.Webhooks,
            settings = App.Store.State.Settings,
            history = App.Store.History.Take(200).ToList(),
            live = App.Runner.SnapshotStates(),
            vitals,
            apiRunning = App.LocalApi.IsRunning,
            apiPort = App.LocalApi.Port,
            coreFound = corePath is not null,
            corePath = corePath ?? "",
            dataDir = App.Store.DataDir,
            version = "2.0.0",
            maximized = WindowState == WindowState.Maximized,
        });
    }

    void PushTelemetryTick()
    {
        var (runCount, ramMb) = App.Runner.GetResourceTotals();
        var vitals = _vitals.Sample(runCount, ramMb);
        Post(new
        {
            type = "tick",
            live = App.Runner.SnapshotStates(),
            vitals,
        });
    }

    void Toast(string kind, string message) =>
        Post(new { type = "toast", kind, message });

    async Task HandleWebMessageAsync(string rawJson)
    {
        JsonNode? msg;
        try { msg = JsonNode.Parse(rawJson); }
        catch { return; }
        if (msg is null) return;

        string type = msg["type"]?.GetValue<string>() ?? "";
        try
        {
            switch (type)
            {
                case "ready":
                    _webReady = true;
                    PushFullSnapshot();
                    break;

                case "windowAction":
                    HandleWindowAction(msg["action"]?.GetValue<string>() ?? "");
                    break;

                // ---- Accounts ----
                case "loginRoblox":
                    await HandleLoginRobloxAsync(msg["groupId"]?.GetValue<string>());
                    break;

                case "importCookies":
                    await HandleImportCookiesAsync(
                        msg["text"]?.GetValue<string>() ?? "",
                        msg["groupId"]?.GetValue<string>());
                    break;

                case "importFile":
                    await HandleImportFileAsync(msg["groupId"]?.GetValue<string>());
                    break;

                case "updateAccount":
                    HandleUpdateAccount(msg);
                    break;

                case "deleteAccount":
                    await HandleDeleteAccountAsync(msg["id"]?.GetValue<string>() ?? "");
                    break;

                // ---- Groups ----
                case "saveGroup":
                    await HandleSaveGroupAsync(msg);
                    break;

                case "deleteGroup":
                    await HandleDeleteGroupAsync(msg["id"]?.GetValue<string>() ?? "");
                    break;

                case "resolvePlace":
                    await HandleResolvePlaceAsync(msg["input"]?.GetValue<string>() ?? "", msg["reqId"]?.GetValue<string>() ?? "");
                    break;

                // ---- Farm Control ----
                case "startAlt":
                    {
                        var id = msg["id"]?.GetValue<string>() ?? "";
                        var res = await App.Runner.StartAccountAsync(id);
                        if (!res.Ok) Toast("error", res.Message);
                        PushFullSnapshot();
                    }
                    break;

                case "stopAlt":
                    await App.Runner.StopAccountAsync(msg["id"]?.GetValue<string>() ?? "");
                    PushFullSnapshot();
                    break;

                case "rejoinAlt":
                    {
                        var res = await App.Runner.RejoinAccountAsync(msg["id"]?.GetValue<string>() ?? "");
                        Toast(res.Ok ? "ok" : "error", res.Message);
                        PushFullSnapshot();
                    }
                    break;

                case "startGroup":
                    _ = App.Runner.StartGroupAsync(msg["id"]?.GetValue<string>() ?? "");
                    break;

                case "stopGroup":
                    await App.Runner.StopGroupAsync(msg["id"]?.GetValue<string>() ?? "");
                    PushFullSnapshot();
                    break;

                case "startAll":
                    _ = App.Runner.StartAllAsync();
                    break;

                case "stopAll":
                    await App.Runner.StopAllAsync();
                    PushFullSnapshot();
                    break;

                // ---- Console ----
                case "subscribeConsole":
                    {
                        var id = msg["accountId"]?.GetValue<string>();
                        _activeConsoleAccountId = string.IsNullOrWhiteSpace(id) ? null : id;
                        if (_activeConsoleAccountId is not null)
                        {
                            Post(new
                            {
                                type = "logHistory",
                                accountId = _activeConsoleAccountId,
                                entries = App.Runner.GetLogs(_activeConsoleAccountId),
                            });
                        }
                    }
                    break;

                case "clearConsole":
                    {
                        var id = msg["accountId"]?.GetValue<string>() ?? "";
                        App.Runner.ClearLogs(id);
                        Post(new { type = "logHistory", accountId = id, entries = Array.Empty<LogEntry>() });
                    }
                    break;

                // ---- Scripts & Live Executor ----
                case "saveScript":
                    HandleSaveScript(msg);
                    break;

                case "deleteScript":
                    HandleDeleteScript(msg["id"]?.GetValue<string>() ?? "");
                    break;

                case "pushScript":
                    await HandlePushScriptAsync(msg);
                    break;

                case "restoreScriptVersion":
                    HandleRestoreScriptVersion(msg);
                    break;

                // ---- Folder Workspace ----
                case "listWorkspace":
                    HandleListWorkspace(msg["groupId"]?.GetValue<string>() ?? "");
                    break;

                case "readWorkspace":
                    HandleReadWorkspace(
                        msg["groupId"]?.GetValue<string>() ?? "",
                        msg["path"]?.GetValue<string>() ?? "");
                    break;

                case "writeWorkspace":
                    HandleWriteWorkspace(
                        msg["groupId"]?.GetValue<string>() ?? "",
                        msg["path"]?.GetValue<string>() ?? "",
                        msg["content"]?.GetValue<string>() ?? "");
                    break;

                case "deleteWorkspace":
                    HandleDeleteWorkspace(
                        msg["groupId"]?.GetValue<string>() ?? "",
                        msg["path"]?.GetValue<string>() ?? "");
                    break;

                // ---- Proxies ----
                case "importProxies":
                    HandleImportProxies(
                        msg["group"]?.GetValue<string>() ?? "default",
                        msg["text"]?.GetValue<string>() ?? "");
                    break;

                case "toggleProxy":
                    HandleToggleProxy(msg["id"]?.GetValue<string>() ?? "");
                    break;

                case "deleteProxy":
                    HandleDeleteProxy(msg["id"]?.GetValue<string>() ?? "");
                    break;

                // ---- Webhooks ----
                case "saveWebhook":
                    HandleSaveWebhook(msg["webhook"]);
                    break;

                case "deleteWebhook":
                    HandleDeleteWebhook(msg["id"]?.GetValue<string>() ?? "");
                    break;

                case "testWebhook":
                    await HandleTestWebhookAsync(msg["id"]?.GetValue<string>() ?? "");
                    break;

                // ---- Local API ----
                case "regenerateApiKey":
                    App.Store.State.Settings.LocalApiKey = "bf_live_" + Guid.NewGuid().ToString("N")[..24];
                    App.Store.SaveState();
                    App.LocalApi.Restart();
                    Toast("ok", "Regenerated Local REST API key.");
                    PushFullSnapshot();
                    break;

                case "browseSdkDir":
                    HandleBrowseSdkDir(msg["reqId"]?.GetValue<string>() ?? "");
                    break;

                // ---- Settings & History ----
                case "saveSettings":
                    HandleSaveSettings(msg["settings"]);
                    break;

                case "clearHistory":
                    App.Store.ClearHistory();
                    PushFullSnapshot();
                    break;

                case "openFolder":
                    HandleOpenFolder(msg["which"]?.GetValue<string>() ?? "data");
                    break;

                case "browseCore":
                    HandleBrowseCore();
                    break;
            }
        }
        catch (Exception ex)
        {
            Toast("error", ex.Message);
        }
    }

    void HandleWindowAction(string action)
    {
        switch (action)
        {
            case "drag":
                try { DragMove(); } catch { }
                break;
            case "minimize":
                WindowState = WindowState.Minimized;
                break;
            case "maximize":
                WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;
                break;
            case "close":
                Close();
                break;
            case "exit":
                ExitApplication();
                break;
        }
    }

    async Task HandleLoginRobloxAsync(string? groupId)
    {
        var win = new LoginWindow(App.Api, this);
        if (win.ShowDialog() != true || win.Result is not { } res) return;

        UpsertAccount(res.User, res.RawCookie, res.AvatarUrl, groupId);
        App.Store.SaveState();
        Toast("ok", $"Added @{res.User.Name}");
        PushFullSnapshot();
    }

    async Task HandleImportCookiesAsync(string text, string? groupId)
    {
        var tokens = VaultStore.ExtractAccountImports(text);
        if (tokens.Count == 0)
        {
            Toast("error", "No valid .ROBLOSECURITY cookies detected.");
            return;
        }

        int ok = 0, fail = 0;
        foreach (var tok in tokens)
        {
            try
            {
                var user = await App.Api.ValidateCookieAsync(tok.Cookie);
                var avatar = await App.Api.GetAvatarHeadshotAsync(user.Id);
                UpsertAccount(user, tok.Cookie, avatar, groupId, tok.Password, tok.PrivateServer);
                ok++;
            }
            catch
            {
                fail++;
            }
        }
        App.Store.SaveState();
        Toast(ok > 0 ? "ok" : "error",
            fail > 0 ? $"Imported {ok} account(s), {fail} invalid/expired." : $"Imported {ok} account(s).");
        PushFullSnapshot();
    }

    async Task HandleImportFileAsync(string? groupId)
    {
        var dlg = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Import Accounts (.env, .txt, AccountData.json)",
            Filter = "Supported files (*.env;*.txt;*.json)|*.env;*.txt;*.json|All files (*.*)|*.*",
        };
        if (dlg.ShowDialog(this) != true) return;
        var text = await File.ReadAllTextAsync(dlg.FileName);
        await HandleImportCookiesAsync(text, groupId);
    }

    void UpsertAccount(RobloxApi.AuthUser user, string rawCookie, string avatarUrl, string? groupId,
                       string password = "", string privateServer = "")
    {
        var defaultGroup = groupId ?? App.Store.State.Groups.FirstOrDefault()?.Id;
        var existing = App.Store.State.Accounts.FirstOrDefault(a => a.UserId == user.Id);
        if (existing is not null)
        {
            existing.Username = user.Name;
            existing.DisplayName = user.DisplayName;
            if (!string.IsNullOrEmpty(avatarUrl)) existing.AvatarUrl = avatarUrl;
            existing.SealedCookie = VaultStore.ProtectCookie(rawCookie);
            if (!string.IsNullOrWhiteSpace(password)) existing.SealedPassword = VaultStore.ProtectCookie(password);
            if (!string.IsNullOrWhiteSpace(privateServer)) existing.PrivateServer = privateServer;
            if (!string.IsNullOrWhiteSpace(groupId)) existing.GroupId = groupId;
            existing.Flag = "";
            existing.FlagDetail = "";
        }
        else
        {
            App.Store.State.Accounts.Add(new AccountRecord
            {
                UserId = user.Id,
                Username = user.Name,
                DisplayName = user.DisplayName,
                AvatarUrl = avatarUrl,
                SealedCookie = VaultStore.ProtectCookie(rawCookie),
                SealedPassword = string.IsNullOrWhiteSpace(password) ? "" : VaultStore.ProtectCookie(password),
                PrivateServer = privateServer,
                GroupId = defaultGroup,
            });
        }
    }

    void HandleUpdateAccount(JsonNode msg)
    {
        var id = msg["id"]?.GetValue<string>() ?? "";
        var acc = App.Store.State.Accounts.FirstOrDefault(a => a.Id == id);
        if (acc is null) return;
        if (msg["groupId"] is not null) acc.GroupId = msg["groupId"]?.GetValue<string>();
        if (msg["scriptOverrideId"] is not null)
        {
            var sid = msg["scriptOverrideId"]?.GetValue<string>();
            acc.ScriptOverrideId = string.IsNullOrWhiteSpace(sid) ? null : sid;
        }
        if (msg["privateServer"] is not null)
            acc.PrivateServer = (msg["privateServer"]?.GetValue<string>() ?? "").Trim();
        if (msg["pinnedProxyId"] is not null)
        {
            var pid = msg["pinnedProxyId"]?.GetValue<string>();
            acc.PinnedProxyId = string.IsNullOrWhiteSpace(pid) ? null : pid;
        }
        if (msg["clearFlag"]?.GetValue<bool>() == true)
        {
            acc.Flag = "";
            acc.FlagDetail = "";
        }
        App.Store.SaveState();
        PushFullSnapshot();
    }

    async Task HandleDeleteAccountAsync(string id)
    {
        await App.Runner.StopAccountAsync(id);
        App.Store.State.Accounts.RemoveAll(a => a.Id == id);
        App.Store.SaveState();
        Toast("ok", "Account removed.");
        PushFullSnapshot();
    }

    async Task HandleSaveGroupAsync(JsonNode msg)
    {
        var g = msg["group"];
        if (g is null) return;

        var id = g["id"]?.GetValue<string>() ?? "";
        var name = (g["name"]?.GetValue<string>() ?? "").Trim();
        var placeInput = g["placeInput"]?.GetValue<string>() ?? g["placeId"]?.ToString() ?? "";
        var serverMode = g["serverMode"]?.GetValue<string>() ?? "any";
        var pinnedJobId = (g["pinnedJobId"]?.GetValue<string>() ?? "").Trim();
        var defaultScriptId = g["defaultScriptId"]?.GetValue<string>();
        var preset = g["enginePreset"]?.GetValue<string>() ?? "script";
        var customArgs = (g["customArgs"]?.GetValue<string>() ?? "").Trim();

        long placeId = RobloxApi.ParsePlaceId(placeInput);
        string placeName = g["placeName"]?.GetValue<string>() ?? "";
        string placeIcon = g["placeIconUrl"]?.GetValue<string>() ?? "";

        if (placeId > 0)
        {
            try
            {
                var info = await App.Api.ResolvePlaceAsync(placeId.ToString());
                placeId = info.PlaceId;
                placeName = info.Name;
                placeIcon = info.IconUrl;
            }
            catch { }
        }

        var existing = App.Store.State.Groups.FirstOrDefault(x => x.Id == id);
        if (existing is null)
        {
            existing = new GroupRecord();
            App.Store.State.Groups.Add(existing);
        }

        existing.Name = string.IsNullOrWhiteSpace(name) ? (string.IsNullOrWhiteSpace(placeName) ? "New Folder" : placeName) : name;
        existing.FolderKind = g["folderKind"]?.GetValue<string>() ?? existing.FolderKind ?? "universal";
        existing.PlaceId = placeId;
        existing.PlaceName = placeName;
        existing.PlaceIconUrl = placeIcon;
        existing.ServerMode = serverMode;
        existing.PinnedJobId = pinnedJobId;
        existing.PrivateServer = (g["privateServer"]?.GetValue<string>() ?? "").Trim();
        existing.DefaultScriptId = string.IsNullOrWhiteSpace(defaultScriptId) ? null : defaultScriptId;
        existing.SdkBundleDir = (g["sdkBundleDir"]?.GetValue<string>() ?? "").Trim();
        existing.EnginePreset = preset;
        existing.FpsCap = Math.Clamp(g["fpsCap"]?.GetValue<int>() ?? existing.FpsCap, 0, 240);
        existing.MaxConcurrent = Math.Max(0, g["maxConcurrent"]?.GetValue<int>() ?? existing.MaxConcurrent);
        existing.ProxyGroup = (g["proxyGroup"]?.GetValue<string>() ?? "").Trim();
        var spId = g["spareFolderId"]?.GetValue<string>();
        existing.SpareFolderId = string.IsNullOrWhiteSpace(spId) ? null : spId;
        var flId = g["flaggedFolderId"]?.GetValue<string>();
        existing.FlaggedFolderId = string.IsNullOrWhiteSpace(flId) ? null : flId;
        existing.CustomArgs = customArgs;

        if (g["scriptIds"] is JsonArray sarr)
        {
            existing.ScriptIds = sarr
                .Select(x => x?.GetValue<string>() ?? "")
                .Where(x => !string.IsNullOrWhiteSpace(x))
                .Distinct()
                .ToList();
        }
        if (g["spareFlags"] is JsonArray farr)
        {
            existing.SpareFlags = farr
                .Select(x => x?.GetValue<string>() ?? "")
                .Where(x => !string.IsNullOrWhiteSpace(x))
                .Distinct()
                .ToList();
        }
        if (g["finishRules"] is JsonArray rarr)
        {
            try
            {
                var parsed = rarr.Deserialize<List<FinishRuleRecord>>(JsonOpts);
                if (parsed is not null) existing.FinishRules = parsed.Take(8).ToList();
            }
            catch { }
        }

        App.Store.SaveState();
        Toast("ok", $"Saved folder '{existing.Name}'.");
        PushFullSnapshot();
    }

    async Task HandleDeleteGroupAsync(string id)
    {
        await App.Runner.StopGroupAsync(id);
        App.Store.State.Groups.RemoveAll(g => g.Id == id);
        var fallback = App.Store.State.Groups.FirstOrDefault()?.Id;
        foreach (var a in App.Store.State.Accounts.Where(a => a.GroupId == id))
            a.GroupId = fallback;
        App.Store.SaveState();
        Toast("ok", "Group deleted.");
        PushFullSnapshot();
    }

    async Task HandleResolvePlaceAsync(string input, string reqId)
    {
        try
        {
            var info = await App.Api.ResolvePlaceAsync(input);
            Post(new { type = "placeResolved", reqId, ok = true, info });
        }
        catch (Exception ex)
        {
            Post(new { type = "placeResolved", reqId, ok = false, error = ex.Message });
        }
    }

    void HandleSaveScript(JsonNode msg)
    {
        var s = msg["script"];
        if (s is null) return;
        var id = s["id"]?.GetValue<string>() ?? "";
        var existing = App.Store.State.Scripts.FirstOrDefault(x => x.Id == id);
        if (existing is null)
        {
            existing = new ScriptRecord();
            App.Store.State.Scripts.Add(existing);
        }
        var newContent = s["content"]?.GetValue<string>() ?? "";
        if (!string.IsNullOrEmpty(existing.Content) && existing.Content != newContent)
        {
            existing.Versions.Insert(0, new ScriptVersionRecord
            {
                SavedUtc = existing.UpdatedUtc,
                Content = existing.Content,
            });
            if (existing.Versions.Count > 20)
                existing.Versions.RemoveRange(20, existing.Versions.Count - 20);
        }
        existing.Name = (s["name"]?.GetValue<string>() ?? "Untitled Script").Trim();
        existing.Description = (s["description"]?.GetValue<string>() ?? "").Trim();
        existing.Content = newContent;
        existing.UpdatedUtc = DateTime.UtcNow;
        App.Store.SaveState();
        Toast("ok", $"Saved script '{existing.Name}'.");
        PushFullSnapshot();
        Post(new { type = "scriptSaved", id = existing.Id });
    }

    void HandleRestoreScriptVersion(JsonNode msg)
    {
        var sid = msg["scriptId"]?.GetValue<string>() ?? "";
        var vid = msg["versionId"]?.GetValue<string>() ?? "";
        var sc = App.Store.State.Scripts.FirstOrDefault(x => x.Id == sid);
        var ver = sc?.Versions.FirstOrDefault(v => v.Id == vid);
        if (sc is null || ver is null) return;
        sc.Content = ver.Content;
        sc.UpdatedUtc = DateTime.UtcNow;
        App.Store.SaveState();
        Toast("ok", $"Restored version from {ver.SavedUtc.ToLocalTime():HH:mm:ss}.");
        PushFullSnapshot();
        Post(new { type = "scriptSaved", id = sc.Id });
    }

    void HandleListWorkspace(string groupId)
    {
        if (string.IsNullOrWhiteSpace(groupId)) return;
        Post(new
        {
            type = "workspaceFiles",
            groupId,
            files = App.Store.ListWorkspaceFiles(groupId),
        });
    }

    void HandleReadWorkspace(string groupId, string relPath)
    {
        Post(new
        {
            type = "workspaceContent",
            groupId,
            path = relPath,
            content = App.Store.ReadWorkspaceFile(groupId, relPath),
        });
    }

    void HandleWriteWorkspace(string groupId, string relPath, string content)
    {
        if (App.Store.WriteWorkspaceFile(groupId, relPath, content))
        {
            Toast("ok", $"Saved workspace file '{relPath}'.");
            HandleListWorkspace(groupId);
        }
        else
        {
            Toast("error", $"Refused unsafe or invalid workspace path '{relPath}'.");
        }
    }

    void HandleDeleteWorkspace(string groupId, string relPath)
    {
        if (App.Store.DeleteWorkspaceFile(groupId, relPath))
        {
            Toast("ok", $"Deleted '{relPath}'.");
            HandleListWorkspace(groupId);
        }
    }

    void HandleImportProxies(string group, string text)
    {
        var grp = string.IsNullOrWhiteSpace(group) ? "default" : group.Trim();
        int added = 0;
        var existingUrls = App.Store.State.Proxies.Select(p => p.Url).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var raw in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
        {
            var line = raw.Trim();
            if (string.IsNullOrEmpty(line) || line.StartsWith('#')) continue;
            if (!line.Contains("://", StringComparison.Ordinal))
            {
                // Support host:port or host:port:user:pass shorthand
                var parts = line.Split(':');
                if (parts.Length == 4)
                    line = $"http://{parts[2]}:{parts[3]}@{parts[0]}:{parts[1]}";
                else if (parts.Length == 2)
                    line = $"http://{parts[0]}:{parts[1]}";
            }
            if (existingUrls.Add(line))
            {
                App.Store.State.Proxies.Add(new ProxyRecord { Group = grp, Url = line, Enabled = true });
                added++;
            }
        }
        App.Store.SaveState();
        Toast(added > 0 ? "ok" : "error", added > 0 ? $"Added {added} proxy(ies) to '{grp}'." : "No new proxies parsed.");
        PushFullSnapshot();
    }

    void HandleToggleProxy(string id)
    {
        var p = App.Store.State.Proxies.FirstOrDefault(x => x.Id == id);
        if (p is null) return;
        p.Enabled = !p.Enabled;
        App.Store.SaveState();
        PushFullSnapshot();
    }

    void HandleDeleteProxy(string id)
    {
        App.Store.State.Proxies.RemoveAll(x => x.Id == id);
        foreach (var a in App.Store.State.Accounts.Where(a => a.PinnedProxyId == id))
            a.PinnedProxyId = null;
        App.Store.SaveState();
        Toast("ok", "Proxy removed.");
        PushFullSnapshot();
    }

    void HandleSaveWebhook(JsonNode? node)
    {
        if (node is null) return;
        var id = node["id"]?.GetValue<string>() ?? "";
        var wh = App.Store.State.Webhooks.FirstOrDefault(x => x.Id == id);
        if (wh is null)
        {
            wh = new WebhookRecord();
            App.Store.State.Webhooks.Add(wh);
        }
        wh.Name = (node["name"]?.GetValue<string>() ?? "Webhook").Trim();
        wh.Url = (node["url"]?.GetValue<string>() ?? "").Trim();
        wh.Secret = (node["secret"]?.GetValue<string>() ?? "").Trim();
        wh.Enabled = node["enabled"]?.GetValue<bool>() ?? true;
        if (node["events"] is JsonArray earr)
            wh.Events = earr.Select(x => x?.GetValue<string>() ?? "").Where(x => !string.IsNullOrWhiteSpace(x)).ToList();
        App.Store.SaveState();
        Toast("ok", $"Saved webhook '{wh.Name}'.");
        PushFullSnapshot();
    }

    void HandleDeleteWebhook(string id)
    {
        App.Store.State.Webhooks.RemoveAll(x => x.Id == id);
        App.Store.SaveState();
        Toast("ok", "Webhook deleted.");
        PushFullSnapshot();
    }

    async Task HandleTestWebhookAsync(string id)
    {
        var r = await App.Webhooks.TestWebhookAsync(id);
        Toast(r.Ok ? "ok" : "error", r.Message);
        PushFullSnapshot();
    }

    void HandleBrowseSdkDir(string reqId)
    {
        var dlg = new Microsoft.Win32.OpenFolderDialog
        {
            Title = "Select SDK Bundle Directory (containing sdk.json & main.lua)",
        };
        if (dlg.ShowDialog(this) != true) return;
        Post(new { type = "sdkDirPicked", reqId, path = dlg.FolderName });
    }

    void HandleDeleteScript(string id)
    {
        App.Store.State.Scripts.RemoveAll(s => s.Id == id);
        foreach (var g in App.Store.State.Groups.Where(g => g.DefaultScriptId == id)) g.DefaultScriptId = null;
        foreach (var a in App.Store.State.Accounts.Where(a => a.ScriptOverrideId == id)) a.ScriptOverrideId = null;
        App.Store.SaveState();
        Toast("ok", "Script deleted.");
        PushFullSnapshot();
    }

    async Task HandlePushScriptAsync(JsonNode msg)
    {
        var code = msg["code"]?.GetValue<string>() ?? "";
        var label = msg["label"]?.GetValue<string>() ?? "Live Script";
        var targetType = msg["targetType"]?.GetValue<string>() ?? "all"; // alt | group | all
        var targetId = msg["targetId"]?.GetValue<string>() ?? "";

        List<string> ids = targetType switch
        {
            "alt" => string.IsNullOrEmpty(targetId) ? [] : [targetId],
            "group" => App.Store.State.Accounts.Where(a => a.GroupId == targetId && App.Runner.IsRunning(a.Id)).Select(a => a.Id).ToList(),
            _ => App.Store.State.Accounts.Where(a => App.Runner.IsRunning(a.Id)).Select(a => a.Id).ToList(),
        };

        if (ids.Count == 0)
        {
            Toast("error", "No running target alts found.");
            return;
        }

        int ok = 0;
        string lastErr = "";
        foreach (var id in ids)
        {
            var r = await App.Runner.PushScriptAsync(id, code, label);
            if (r.Ok) ok++;
            else lastErr = r.Message;
        }
        Toast(ok > 0 ? "ok" : "error",
            ok == ids.Count ? $"Pushed to {ok} running alt(s)." : $"Pushed to {ok}/{ids.Count} ({lastErr}).");
        PushFullSnapshot();
    }

    void HandleSaveSettings(JsonNode? node)
    {
        if (node is null) return;
        try
        {
            var next = node.Deserialize<AppSettings>(JsonOpts);
            if (next is not null)
            {
                App.Store.State.Settings = next;
                App.Store.SaveState();
                App.LocalApi.Restart();
                PushFullSnapshot();
            }
        }
        catch (Exception ex)
        {
            Toast("error", ex.Message);
        }
    }

    void HandleOpenFolder(string which)
    {
        var dir = which == "core"
            ? (Path.GetDirectoryName(App.Runner.ResolveCorePath() ?? "") ?? AppContext.BaseDirectory)
            : App.Store.DataDir;
        Directory.CreateDirectory(dir);
        Process.Start(new ProcessStartInfo("explorer.exe", $"\"{dir}\"") { UseShellExecute = true });
    }

    void HandleBrowseCore()
    {
        var dlg = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Select RoHeadless core roblox.exe",
            Filter = "Executable (*.exe)|*.exe",
        };
        if (dlg.ShowDialog(this) != true) return;
        App.Store.State.Settings.CorePathOverride = dlg.FileName;
        App.Store.SaveState();
        Toast("ok", "Updated core binary path.");
        PushFullSnapshot();
    }

    static void OpenExternal(string uri)
    {
        if (Uri.TryCreate(uri, UriKind.Absolute, out var u) && u.Scheme is "https" or "http")
            Process.Start(new ProcessStartInfo(u.ToString()) { UseShellExecute = true });
    }
}
