using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace RoFarm.App;

public sealed class HeadlessRunner : IDisposable
{
    static readonly Regex AnsiRe = new(@"\x1B\[[0-9;]*[A-Za-z]", RegexOptions.Compiled);

    readonly VaultStore _store;
    readonly RobloxApi _api;
    readonly WebhookService _webhooks;

    sealed class RunningSlot
    {
        public required Process Process { get; init; }
        public required LiveAltState State { get; init; }
        public required string AccountName { get; init; }
        public required string GroupId { get; init; }
        public string LastStatusPhase { get; set; } = "starting";
        public bool Stopping { get; set; }
        public bool HandledAutoAction { get; set; }
        public DateTime EnteredGroupUtc { get; init; } = DateTime.UtcNow;
        public Dictionary<string, (DateTime Ts, double Val)> StatBaselines { get; } = new(StringComparer.OrdinalIgnoreCase);
        public HashSet<string> NotifiedItems { get; } = new(StringComparer.OrdinalIgnoreCase);
    }

    readonly ConcurrentDictionary<string, RunningSlot> _running = new();
    readonly ConcurrentDictionary<string, LiveAltState> _lastStates = new();
    readonly ConcurrentDictionary<string, LinkedList<LogEntry>> _logs = new();
    readonly ConcurrentDictionary<string, string> _groupActiveJob = new();
    readonly ConcurrentDictionary<string, int> _proxyCursor = new();
    readonly ConcurrentDictionary<string, DateTime> _poolEmptyNotifiedUtc = new();

    public event Action<string>? StateChanged;
    public event Action<string, LogEntry>? LogAppended;

    public HeadlessRunner(VaultStore store, RobloxApi api, WebhookService webhooks)
    {
        _store = store;
        _api = api;
        _webhooks = webhooks;
    }

    public string? ResolveCorePath()
    {
        var custom = _store.State.Settings.CorePathOverride?.Trim();
        if (!string.IsNullOrEmpty(custom) && File.Exists(custom))
            return custom;

        var baseDir = AppContext.BaseDirectory;
        string[] candidates =
        [
            Path.Combine(baseDir, "core", "roblox.exe"),
            Path.Combine(baseDir, "roblox.exe"),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "build-win", "client", "roblox.exe")),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "..", "..", "build-win", "client", "roblox.exe")),
        ];
        return candidates.FirstOrDefault(File.Exists);
    }

    public bool IsRunning(string accountId) => _running.ContainsKey(accountId);

    public Dictionary<string, LiveAltState> SnapshotStates()
    {
        var map = new Dictionary<string, LiveAltState>();
        foreach (var acc in _store.State.Accounts)
        {
            if (_running.TryGetValue(acc.Id, out var slot))
            {
                try
                {
                    if (!slot.Process.HasExited)
                    {
                        slot.Process.Refresh();
                        slot.State.RamMb = Math.Round(slot.Process.WorkingSet64 / (1024.0 * 1024.0), 1);
                    }
                }
                catch { }
                if (slot.State.StartedUtc is { } started)
                    slot.State.UptimeSecs = Math.Max(0, (long)(DateTime.UtcNow - started).TotalSeconds);
                map[acc.Id] = slot.State;
            }
            else if (_lastStates.TryGetValue(acc.Id, out var last))
            {
                map[acc.Id] = last;
            }
            else
            {
                map[acc.Id] = new LiveAltState { AccountId = acc.Id, State = "stopped" };
            }
        }
        return map;
    }

    public (int RunningCount, double TotalRamMb) GetResourceTotals()
    {
        int count = 0;
        double ram = 0;
        foreach (var kv in _running)
        {
            try
            {
                if (!kv.Value.Process.HasExited)
                {
                    count++;
                    ram += kv.Value.Process.WorkingSet64 / (1024.0 * 1024.0);
                }
            }
            catch { }
        }
        return (count, ram);
    }

    public List<LogEntry> GetLogs(string accountId)
    {
        if (!_logs.TryGetValue(accountId, out var list)) return [];
        lock (list) return [.. list];
    }

    public void ClearLogs(string accountId)
    {
        if (_logs.TryGetValue(accountId, out var list))
        {
            lock (list) list.Clear();
        }
    }

    void AppendLog(string accountId, string level, string text)
    {
        if (string.IsNullOrWhiteSpace(text)) return;
        var clean = AnsiRe.Replace(text, "").TrimEnd();
        if (string.IsNullOrWhiteSpace(clean)) return;

        var entry = new LogEntry
        {
            Ts = DateTime.Now.ToString("HH:mm:ss"),
            Level = level,
            Text = clean,
        };
        var list = _logs.GetOrAdd(accountId, _ => new LinkedList<LogEntry>());
        lock (list)
        {
            list.AddLast(entry);
            while (list.Count > 500) list.RemoveFirst();
        }
        LogAppended?.Invoke(accountId, entry);
    }

    public async Task<(bool Ok, string Message)> StartAccountAsync(string accountId, string? overrideJobId = null)
    {
        var acc = _store.State.Accounts.FirstOrDefault(a => a.Id == accountId);
        if (acc is null) return (false, "Account not found.");
        if (_running.ContainsKey(accountId)) return (true, "Already running.");

        var corePath = ResolveCorePath();
        if (corePath is null)
            return (false, "Core binary core\\roblox.exe not found. Build or set Core Path in Settings.");

        var grp = _store.State.Groups.FirstOrDefault(g => g.Id == acc.GroupId)
                  ?? _store.State.Groups.FirstOrDefault();
        if (grp is null)
            return (false, "Assign this account to a folder first.");
        if (grp.FolderKind is "pool" or "flagged")
            return (false, $"Folder '{grp.Name}' is a {grp.FolderKind} pool and does not run accounts directly.");
        if (grp.FolderKind != "sdk" && grp.PlaceId <= 0)
            return (false, "Assign this account to a folder with a valid Place ID first.");
        if (grp.FolderKind == "sdk" && string.IsNullOrWhiteSpace(grp.SdkBundleDir))
            return (false, $"SDK folder '{grp.Name}' has no SDK Bundle directory configured.");
        if (grp.MaxConcurrent > 0)
        {
            int activeInGroup = _running.Values.Count(v => v.GroupId == grp.Id && !v.Stopping);
            if (activeInGroup >= grp.MaxConcurrent)
                return (false, $"Folder '{grp.Name}' is at its Max Concurrent limit ({grp.MaxConcurrent}).");
        }

        string rawCookie;
        try
        {
            rawCookie = VaultStore.UnprotectCookie(acc.SealedCookie);
            if (string.IsNullOrWhiteSpace(rawCookie))
                return (false, "Missing stored cookie for this account.");
        }
        catch (Exception ex)
        {
            return (false, $"Could not decrypt cookie (DPAPI): {ex.Message}");
        }

        string jobId = overrideJobId ?? "";
        if (string.IsNullOrWhiteSpace(jobId))
        {
            if (!string.IsNullOrWhiteSpace(grp.PinnedJobId))
            {
                jobId = grp.PinnedJobId.Trim();
            }
            else if (grp.ServerMode == "same" && _groupActiveJob.TryGetValue(grp.Id, out var sharedJob) && !string.IsNullOrEmpty(sharedJob))
            {
                jobId = sharedJob;
            }
            else if (grp.ServerMode == "emptiest")
            {
                AppendLog(acc.Id, "SYS", $"Searching for emptiest public server in place {grp.PlaceId}...");
                jobId = await _api.FindEmptiestServerAsync(grp.PlaceId, rawCookie) ?? "";
                if (!string.IsNullOrEmpty(jobId))
                    AppendLog(acc.Id, "SYS", $"Selected low-pop server JobId={jobId}");
            }
        }

        var settings = _store.State.Settings;
        var psi = new ProcessStartInfo
        {
            FileName = corePath,
            WorkingDirectory = Path.GetDirectoryName(corePath) ?? AppContext.BaseDirectory,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };

        // Pass core directory first in PATH so bundled MSYS2 UCRT64 DLLs always resolve.
        var coreDir = Path.GetDirectoryName(corePath) ?? "";
        var curPath = Environment.GetEnvironmentVariable("PATH") ?? "";
        psi.Environment["PATH"] = $"{coreDir};{curPath}";
        var caBundle = Path.Combine(coreDir, "ca-bundle.crt");
        if (File.Exists(caBundle))
        {
            psi.Environment["CURL_CA_BUNDLE"] = caBundle;
            psi.Environment["SSL_CERT_FILE"] = caBundle;
        }
        // Pass cookie strictly through process environment, NEVER CLI arguments.
        psi.Environment["RBX_ROBLOSECURITY"] = rawCookie;

        var args = psi.ArgumentList;
        args.Add("--connection-type=raknet");
        args.Add("--headless");
        args.Add("--place-id");
        args.Add(grp.PlaceId.ToString());
        if (!string.IsNullOrWhiteSpace(jobId))
        {
            args.Add("--job-id");
            args.Add(jobId);
        }
        args.Add("--status-json");
        args.Add("--status-ms");
        args.Add("1000");
        args.Add("--exec-port");
        args.Add("0");

        // Rejoin policy
        if (settings.AutoRejoin)
        {
            args.Add("--max-rejoins");
            args.Add(Math.Max(0, settings.MaxRejoins).ToString());
        }
        else
        {
            args.Add("--no-rejoin");
        }

        // Anti-AFK
        if (settings.AntiAfk)
        {
            args.Add("--anti-afk");
            args.Add("--anti-afk-secs");
            args.Add(Math.Clamp(settings.AntiAfkSecs, 30, 1200).ToString());
        }
        else
        {
            args.Add("--no-anti-afk");
        }

        // Engine preset
        switch (grp.EnginePreset)
        {
            case "ultralite":
                args.Add("--no-scripts");
                args.Add("--no-gui");
                args.Add("--no-physics");
                args.Add("--pump-ms");
                args.Add("50");
                break;
            case "script":
                args.Add("--scripts");
                args.Add("--gui");
                args.Add("--no-physics");
                args.Add("--pump-ms");
                args.Add(Math.Clamp(settings.PumpMs, 2, 100).ToString());
                break;
            case "full":
                args.Add("--scripts");
                args.Add("--gui");
                args.Add("--physics");
                args.Add("--pump-ms");
                args.Add("16");
                break;
            default:
                args.Add(settings.EnableScripts ? "--scripts" : "--no-scripts");
                args.Add(settings.EnableGui ? "--gui" : "--no-gui");
                args.Add(settings.EnablePhysics ? "--physics" : "--no-physics");
                args.Add("--pump-ms");
                args.Add(Math.Clamp(settings.PumpMs, 2, 100).ToString());
                break;
        }

        if (settings.SpawnRetry)
        {
            args.Add("--spawn-retry");
            args.Add("3");
        }

        // Shared per-folder workspace directory
        args.Add("--workspace");
        args.Add(_store.GetFolderWorkspaceDir(grp.Id));

        // Per-account proxy (pinned proxy > folder proxy group round-robin)
        string? proxyUrl = ResolveProxyForAccount(acc, grp);
        if (!string.IsNullOrWhiteSpace(proxyUrl))
        {
            args.Add("--proxy");
            args.Add(proxyUrl);
        }

        // Private server (account override > folder private server)
        string privServer = !string.IsNullOrWhiteSpace(acc.PrivateServer) ? acc.PrivateServer.Trim() : grp.PrivateServer.Trim();
        if (!string.IsNullOrWhiteSpace(privServer))
        {
            args.Add("--private-server");
            args.Add(privServer);
        }

        // FPS cap
        if (grp.FpsCap > 0)
        {
            args.Add("--fps-cap");
            args.Add(Math.Clamp(grp.FpsCap, 1, 240).ToString());
        }

        // SDK Mode vs Universal Multi-Script Mode
        if (grp.FolderKind == "sdk")
        {
            args.Add("--sdk");
            args.Add(grp.SdkBundleDir.Trim());
        }
        else
        {
            var scriptFiles = new List<(string Name, string Content)>();
            if (!string.IsNullOrWhiteSpace(acc.ScriptOverrideId))
            {
                var ov = _store.State.Scripts.FirstOrDefault(s => s.Id == acc.ScriptOverrideId);
                if (ov is not null && !string.IsNullOrWhiteSpace(ov.Content))
                    scriptFiles.Add((ov.Name, ov.Content));
            }
            else if (grp.ScriptIds.Count > 0)
            {
                foreach (var sid in grp.ScriptIds)
                {
                    var sc = _store.State.Scripts.FirstOrDefault(s => s.Id == sid);
                    if (sc is not null && !string.IsNullOrWhiteSpace(sc.Content))
                        scriptFiles.Add((sc.Name, sc.Content));
                }
            }
            else if (!string.IsNullOrWhiteSpace(grp.DefaultScriptId))
            {
                var sc = _store.State.Scripts.FirstOrDefault(s => s.Id == grp.DefaultScriptId);
                if (sc is not null && !string.IsNullOrWhiteSpace(sc.Content))
                    scriptFiles.Add((sc.Name, sc.Content));
            }

            if (scriptFiles.Count == 1)
            {
                var runFile = _store.WriteRunScript(acc.Id, scriptFiles[0].Content);
                args.Add("--exec");
                args.Add(runFile);
            }
            else if (scriptFiles.Count > 1)
            {
                var paths = _store.WriteRunScripts(acc.Id, scriptFiles);
                args.Add("--exec-list");
                args.Add(string.Join(";", paths));
            }
        }

        // Custom args if provided on group
        if (!string.IsNullOrWhiteSpace(grp.CustomArgs))
        {
            foreach (var tok in SplitArgs(grp.CustomArgs))
                args.Add(tok);
        }

        var proc = new Process { StartInfo = psi, EnableRaisingEvents = true };
        var live = new LiveAltState
        {
            AccountId = acc.Id,
            State = "starting",
            Message = $"Launching headless core for place {grp.PlaceId}...",
            PlaceId = grp.PlaceId,
            JobId = jobId,
            StartedUtc = DateTime.UtcNow,
        };
        var slot = new RunningSlot
        {
            Process = proc,
            State = live,
            AccountName = string.IsNullOrWhiteSpace(acc.DisplayName) ? acc.Username : acc.DisplayName,
            GroupId = grp.Id,
        };

        if (!_running.TryAdd(acc.Id, slot))
            return (true, "Already running.");

        _lastStates[acc.Id] = live;

        proc.OutputDataReceived += (_, e) =>
        {
            if (e.Data is null) return;
            HandleStdoutLine(acc.Id, slot, e.Data);
        };
        proc.ErrorDataReceived += (_, e) =>
        {
            if (e.Data is null) return;
            AppendLog(acc.Id, "ERR", e.Data);
        };
        proc.Exited += (_, _) => HandleProcessExit(acc.Id, slot);

        try
        {
            if (!proc.Start())
            {
                _running.TryRemove(acc.Id, out _);
                return (false, "Failed to start roblox.exe process.");
            }
            live.Pid = proc.Id;
            proc.BeginOutputReadLine();
            proc.BeginErrorReadLine();
            AppendLog(acc.Id, "SYS", $"Started PID {proc.Id} | Preset={grp.EnginePreset} | Place={grp.PlaceId}");
            _store.AddHistory(new HistoryEntry
            {
                AccountId = acc.Id,
                AccountName = slot.AccountName,
                Kind = "join",
                Message = $"Started headless session in {grp.PlaceName}",
                Detail = $"Place {grp.PlaceId} ({grp.EnginePreset})",
            });
            StateChanged?.Invoke(acc.Id);
            return (true, "Started.");
        }
        catch (Exception ex)
        {
            _running.TryRemove(acc.Id, out _);
            live.State = "error";
            live.Message = ex.Message;
            AppendLog(acc.Id, "ERR", $"Launch error: {ex.Message}");
            StateChanged?.Invoke(acc.Id);
            return (false, ex.Message);
        }
    }

    void HandleStdoutLine(string accountId, RunningSlot slot, string line)
    {
        if (line.StartsWith("@@STATUS ", StringComparison.Ordinal))
        {
            ParseStatusJson(accountId, slot, line[9..]);
            return;
        }

        string lvl = "SYS";
        if (line.Contains("[lua]", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("exec:", StringComparison.OrdinalIgnoreCase) ||
            line.Contains("[AntiAFK]") || line.Contains("[Watchdog]"))
            lvl = "LUA";
        else if (line.Contains("raknet:", StringComparison.OrdinalIgnoreCase) ||
                 line.Contains("join", StringComparison.OrdinalIgnoreCase) ||
                 line.Contains("0x15") || line.Contains("disconnect", StringComparison.OrdinalIgnoreCase))
            lvl = "NET";
        else if (line.Contains("error", StringComparison.OrdinalIgnoreCase) ||
                 line.Contains("failed", StringComparison.OrdinalIgnoreCase))
            lvl = "ERR";

        AppendLog(accountId, lvl, line);
    }

    void ParseStatusJson(string accountId, RunningSlot slot, string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var r = doc.RootElement;
            var s = slot.State;

            string phase = r.TryGetProperty("state", out var st) ? (st.GetString() ?? s.State) : s.State;
            string detail = r.TryGetProperty("detail", out var dt) ? (dt.GetString() ?? "") : "";
            s.State = phase;
            if (!string.IsNullOrEmpty(detail)) s.Message = detail;

            if (r.TryGetProperty("execPort", out var ep)) s.ExecPort = ep.GetInt32();
            if (r.TryGetProperty("placeId", out var pid) && pid.GetInt64() > 0) s.PlaceId = pid.GetInt64();
            if (r.TryGetProperty("jobId", out var jid))
            {
                var job = jid.GetString() ?? "";
                if (!string.IsNullOrEmpty(job))
                {
                    s.JobId = job;
                    _groupActiveJob.TryAdd(slot.GroupId, job);
                }
            }
            if (r.TryGetProperty("serverIp", out var sip)) s.ServerIp = sip.GetString() ?? "";
            if (r.TryGetProperty("serverPort", out var sp)) s.ServerPort = sp.GetInt32();
            if (r.TryGetProperty("instances", out var inst)) s.Instances = inst.GetInt32();
            if (r.TryGetProperty("rxDgrams", out var rx)) s.RxDgrams = rx.GetInt64();
            if (r.TryGetProperty("txDgrams", out var tx)) s.TxDgrams = tx.GetInt64();
            if (r.TryGetProperty("srvAcks", out var acks)) s.SrvAcks = acks.GetInt64();
            if (r.TryGetProperty("silentMs", out var sil)) s.SilentMs = sil.GetInt64();
            if (r.TryGetProperty("rejoins", out var rej)) s.Rejoins = rej.GetInt32();
            if (r.TryGetProperty("antiAfkPulses", out var afk)) s.AntiAfkPulses = afk.GetInt32();
            if (r.TryGetProperty("scriptsRun", out var sr)) s.ScriptsRun = sr.GetInt32();
            if (r.TryGetProperty("scriptsFailed", out var sf)) s.ScriptsFailed = sf.GetInt32();
            if (r.TryGetProperty("lastDisconnectCode", out var dc)) s.LastDisconnectCode = dc.GetInt32();
            if (r.TryGetProperty("lastDisconnectReason", out var dr)) s.LastDisconnectReason = dr.GetString() ?? "";
            if (r.TryGetProperty("playersCount", out var pc)) s.PlayersCount = pc.GetInt32();

            if (r.TryGetProperty("avatarPos", out var pos) && pos.ValueKind == JsonValueKind.Array && pos.GetArrayLength() == 3)
            {
                s.AvatarPos =
                [
                    Math.Round(pos[0].GetDouble(), 1),
                    Math.Round(pos[1].GetDouble(), 1),
                    Math.Round(pos[2].GetDouble(), 1),
                ];
            }

            if (r.TryGetProperty("players", out var pls) && pls.ValueKind == JsonValueKind.Array)
            {
                var roster = new List<PlayerBriefDto>();
                foreach (var p in pls.EnumerateArray())
                {
                    roster.Add(new PlayerBriefDto
                    {
                        UserId = p.TryGetProperty("userId", out var u) ? u.GetInt64() : 0,
                        Name = p.TryGetProperty("name", out var n) ? (n.GetString() ?? "") : "",
                        DisplayName = p.TryGetProperty("displayName", out var dn) ? (dn.GetString() ?? "") : "",
                    });
                }
                s.Players = roster;
                if (s.PlayersCount == 0 && roster.Count > 0) s.PlayersCount = roster.Count;
            }

            if (r.TryGetProperty("mode", out var md)) s.Mode = md.GetString() ?? s.Mode;
            if (r.TryGetProperty("flag", out var fl)) s.Flag = fl.GetString() ?? "";
            if (r.TryGetProperty("fpsCap", out var fc)) s.FpsCap = fc.GetInt32();
            if (r.TryGetProperty("moveFps", out var mf)) s.MoveFps = mf.GetInt32();
            if (r.TryGetProperty("luaKb", out var lk)) s.LuaKb = lk.GetInt32();
            if (r.TryGetProperty("statusText", out var stt)) s.StatusText = stt.GetString() ?? "";
            if (r.TryGetProperty("infoText", out var inf)) s.InfoText = inf.GetString() ?? "";
            if (r.TryGetProperty("finished", out var fin)) s.Finished = fin.GetBoolean();
            if (r.TryGetProperty("finishReason", out var fr)) s.FinishReason = fr.GetString() ?? "";

            if (r.TryGetProperty("boost", out var bst) && bst.ValueKind == JsonValueKind.Object)
            {
                s.Boost = new BoostStatsDto
                {
                    Active = bst.TryGetProperty("active", out var ba) && ba.GetBoolean(),
                    Dropped = bst.TryGetProperty("dropped", out var bd) ? bd.GetInt64() : 0,
                    ScriptsBlocked = bst.TryGetProperty("scriptsBlocked", out var bs) ? bs.GetInt64() : 0,
                    CodeSkipped = bst.TryGetProperty("codeSkipped", out var bc) ? bc.GetInt64() : 0,
                    RemotesMuted = bst.TryGetProperty("remotesMuted", out var bm) ? bm.GetInt64() : 0,
                };
            }

            if (r.TryGetProperty("stats", out var statsEl) && statsEl.ValueKind == JsonValueKind.Object)
            {
                var dict = new Dictionary<string, object?>(StringComparer.OrdinalIgnoreCase);
                var now = DateTime.UtcNow;
                foreach (var prop in statsEl.EnumerateObject())
                {
                    if (prop.Value.ValueKind == JsonValueKind.Number && prop.Value.TryGetDouble(out var num))
                    {
                        dict[prop.Name] = num;
                        if (!slot.StatBaselines.TryGetValue(prop.Name, out var baseSample))
                        {
                            slot.StatBaselines[prop.Name] = (now, num);
                        }
                        else
                        {
                            double hrs = (now - baseSample.Ts).TotalHours;
                            if (hrs >= 1.0 / 360.0) // >= 10 seconds
                                s.StatRatesPerHour[prop.Name] = Math.Round((num - baseSample.Val) / hrs, 1);
                        }
                    }
                    else if (prop.Value.ValueKind == JsonValueKind.True || prop.Value.ValueKind == JsonValueKind.False)
                        dict[prop.Name] = prop.Value.GetBoolean();
                    else if (prop.Value.ValueKind == JsonValueKind.String)
                        dict[prop.Name] = prop.Value.GetString();
                }
                s.Stats = dict;
            }

            if (r.TryGetProperty("inventory", out var invEl) && invEl.ValueKind == JsonValueKind.Array)
            {
                var items = new List<TrackedItemDto>();
                foreach (var itemEl in invEl.EnumerateArray())
                {
                    var item = new TrackedItemDto
                    {
                        Name = itemEl.TryGetProperty("name", out var nm) ? (nm.GetString() ?? "") : "",
                        Id = itemEl.TryGetProperty("id", out var idp) ? (idp.GetString() ?? "") : "",
                        Count = itemEl.TryGetProperty("count", out var cnt) ? cnt.GetInt64() : 1,
                        Kind = itemEl.TryGetProperty("kind", out var knd) ? (knd.GetString() ?? "") : "",
                        Rarity = itemEl.TryGetProperty("rarity", out var rar) ? (rar.GetString() ?? "") : "",
                        Rank = itemEl.TryGetProperty("rank", out var rnk) ? rnk.GetInt32() : 0,
                        Value = itemEl.TryGetProperty("value", out var val) ? val.GetDouble() : 0,
                    };
                    if (!string.IsNullOrEmpty(item.Name))
                    {
                        items.Add(item);
                        var dedupKey = $"{item.Id}|{item.Name}|{item.Rarity}";
                        if (!string.IsNullOrEmpty(item.Rarity) && slot.NotifiedItems.Add(dedupKey))
                        {
                            _webhooks.Emit(
                                "item.found",
                                new { accountId, account = slot.AccountName, item },
                                $"Item Found: {item.Name}",
                                $"**{slot.AccountName}** obtained **{item.Count}× {item.Name}** ({item.Rarity}).");
                        }
                    }
                }
                s.Inventory = items;
            }

            if (phase != slot.LastStatusPhase)
            {
                slot.LastStatusPhase = phase;
                if (phase == "in-game")
                {
                    s.Flag = "";
                    slot.HandledAutoAction = false;
                    var acc = _store.State.Accounts.FirstOrDefault(a => a.Id == accountId);
                    if (acc is not null && (!string.IsNullOrEmpty(acc.Flag) || !string.IsNullOrEmpty(acc.FlagDetail)))
                    {
                        acc.Flag = "";
                        acc.FlagDetail = "";
                        _store.SaveState();
                    }
                    _store.AddHistory(new HistoryEntry
                    {
                        AccountId = accountId,
                        AccountName = slot.AccountName,
                        Kind = "in-game",
                        Message = $"Entered game server ({s.ServerIp}:{s.ServerPort})",
                        Detail = string.IsNullOrEmpty(s.JobId) ? $"Place {s.PlaceId}" : $"Job {s.JobId[..Math.Min(12, s.JobId.Length)]}",
                    });
                }
                else if (phase == "rejoining")
                {
                    _store.AddHistory(new HistoryEntry
                    {
                        AccountId = accountId,
                        AccountName = slot.AccountName,
                        Kind = "rejoin",
                        Message = $"Auto-rejoining (attempt #{s.Rejoins})",
                        Detail = string.IsNullOrEmpty(s.LastDisconnectReason) ? detail : $"{s.LastDisconnectReason} (0x{s.LastDisconnectCode:x4})",
                    });
                }
                else if (phase == "disconnected" || phase == "error")
                {
                    _store.AddHistory(new HistoryEntry
                    {
                        AccountId = accountId,
                        AccountName = slot.AccountName,
                        Kind = phase == "error" ? "error" : "disconnect",
                        Message = string.IsNullOrEmpty(detail) ? $"Session {phase}" : detail,
                        Detail = s.LastDisconnectCode > 0 ? $"0x{s.LastDisconnectCode:x4} {s.LastDisconnectReason}" : "",
                    });
                }
                StateChanged?.Invoke(accountId);
            }

            // Evaluate Auto-Replace (on account flag) & Auto-Finish rules
            if (!slot.Stopping && !slot.HandledAutoAction)
                EvaluateAutomation(accountId, slot);
        }
        catch { }
    }

    void HandleProcessExit(string accountId, RunningSlot slot)
    {
        _running.TryRemove(accountId, out _);
        int code = 0;
        try { code = slot.Process.ExitCode; } catch { }

        var s = slot.State;
        s.Pid = 0;
        s.ExecPort = 0;
        s.RamMb = 0;
        s.StartedUtc = null;
        if (slot.Stopping || code == 0)
        {
            s.State = "stopped";
            s.Message = slot.Stopping ? "Stopped cleanly." : "Session ended.";
        }
        else
        {
            s.State = "error";
            if (string.IsNullOrWhiteSpace(s.Message))
                s.Message = $"Core exited with code {code}.";
        }
        AppendLog(accountId, code == 0 || slot.Stopping ? "SYS" : "ERR", $"Process exited (code {code}).");
        _store.AddHistory(new HistoryEntry
        {
            AccountId = accountId,
            AccountName = slot.AccountName,
            Kind = slot.Stopping || code == 0 ? "stop" : "error",
            Message = s.Message,
            Detail = $"Exit code {code}",
        });
        try { slot.Process.Dispose(); } catch { }
        StateChanged?.Invoke(accountId);
    }

    public async Task StopAccountAsync(string accountId)
    {
        if (!_running.TryGetValue(accountId, out var slot)) return;
        slot.Stopping = true;
        slot.State.Message = "Stopping gracefully...";
        StateChanged?.Invoke(accountId);

        if (slot.State.ExecPort > 0)
        {
            await SendRawTcpAsync(slot.State.ExecPort, "__BOBLOX_CMD__:STOP\n");
            for (int i = 0; i < 20; i++)
            {
                if (slot.Process.HasExited) return;
                await Task.Delay(120);
            }
        }

        try
        {
            if (!slot.Process.HasExited)
                slot.Process.Kill(entireProcessTree: true);
        }
        catch { }
    }

    public async Task<(bool Ok, string Message)> RejoinAccountAsync(string accountId)
    {
        if (!_running.TryGetValue(accountId, out var slot))
            return await StartAccountAsync(accountId);

        if (slot.State.ExecPort > 0)
        {
            var ok = await SendRawTcpAsync(slot.State.ExecPort, "__BOBLOX_CMD__:REJOIN\n");
            if (ok)
            {
                AppendLog(accountId, "SYS", "Sent graceful REJOIN command over local control port.");
                return (true, "Rejoin command sent.");
            }
        }

        await StopAccountAsync(accountId);
        await Task.Delay(400);
        return await StartAccountAsync(accountId);
    }

    public async Task<(bool Ok, string Message)> PushScriptAsync(string accountId, string luauCode, string scriptLabel = "Live Script")
    {
        if (!_running.TryGetValue(accountId, out var slot))
            return (false, "Account is not running.");
        if (slot.State.ExecPort <= 0)
            return (false, "Executor port not ready yet (wait until account finishes joining).");
        if (string.IsNullOrWhiteSpace(luauCode))
            return (false, "Script content is empty.");

        var ok = await SendRawTcpAsync(slot.State.ExecPort, luauCode);
        if (ok)
        {
            AppendLog(accountId, "LUA", $"Pushed '{scriptLabel}' ({luauCode.Length} bytes) -> 127.0.0.1:{slot.State.ExecPort}");
            _store.AddHistory(new HistoryEntry
            {
                AccountId = accountId,
                AccountName = slot.AccountName,
                Kind = "script",
                Message = $"Pushed live script '{scriptLabel}'",
                Detail = $"{luauCode.Length} bytes via TCP :{slot.State.ExecPort}",
            });
            return (true, "Script pushed.");
        }
        return (false, $"Failed to send to 127.0.0.1:{slot.State.ExecPort}.");
    }

    public async Task StartGroupAsync(string groupId)
    {
        var grp = _store.State.Groups.FirstOrDefault(g => g.Id == groupId);
        if (grp is null || grp.FolderKind is "pool" or "flagged") return;
        var accounts = _store.State.Accounts.Where(a => a.GroupId == groupId && string.IsNullOrEmpty(a.Flag)).ToList();
        if (accounts.Count == 0) return;

        _groupActiveJob.TryRemove(groupId, out _);
        int stagger = Math.Clamp(_store.State.Settings.LaunchStaggerMs, 300, 15000);
        int limit = grp.MaxConcurrent > 0 ? Math.Min(grp.MaxConcurrent, accounts.Count) : accounts.Count;

        for (int i = 0; i < limit; i++)
        {
            var acc = accounts[i];
            if (_running.ContainsKey(acc.Id)) continue;

            string? jobOverride = null;
            if (grp.ServerMode == "same" && _groupActiveJob.TryGetValue(groupId, out var activeJob))
                jobOverride = activeJob;

            await StartAccountAsync(acc.Id, jobOverride);

            // If ServerMode == "same" and this is the leader alt, wait briefly for its JobId
            if (i == 0 && grp.ServerMode == "same" && string.IsNullOrWhiteSpace(grp.PinnedJobId))
            {
                for (int w = 0; w < 30; w++)
                {
                    if (_groupActiveJob.ContainsKey(groupId) || !_running.ContainsKey(acc.Id)) break;
                    await Task.Delay(500);
                }
            }
            else if (i < limit - 1)
            {
                await Task.Delay(stagger);
            }
        }
    }

    string? ResolveProxyForAccount(AccountRecord acc, GroupRecord grp)
    {
        if (!string.IsNullOrWhiteSpace(acc.PinnedProxyId))
        {
            var pinned = _store.State.Proxies.FirstOrDefault(p => p.Id == acc.PinnedProxyId && p.Enabled && !string.IsNullOrWhiteSpace(p.Url));
            if (pinned is not null) return pinned.Url.Trim();
        }
        if (!string.IsNullOrWhiteSpace(grp.ProxyGroup))
        {
            var pool = _store.State.Proxies
                .Where(p => p.Enabled && !string.IsNullOrWhiteSpace(p.Url) &&
                            p.Group.Equals(grp.ProxyGroup, StringComparison.OrdinalIgnoreCase))
                .ToList();
            if (pool.Count > 0)
            {
                int idx = _proxyCursor.AddOrUpdate(grp.ProxyGroup, 0, (_, cur) => (cur + 1) % pool.Count);
                return pool[idx % pool.Count].Url.Trim();
            }
        }
        return null;
    }

    void EvaluateAutomation(string accountId, RunningSlot slot)
    {
        var acc = _store.State.Accounts.FirstOrDefault(a => a.Id == accountId);
        var grp = _store.State.Groups.FirstOrDefault(g => g.Id == slot.GroupId);
        if (acc is null || grp is null) return;

        var s = slot.State;
        // 1. Flagged -> Auto-Replace from Spares Pool
        if (!string.IsNullOrEmpty(s.Flag) && grp.SpareFlags.Contains(s.Flag, StringComparer.OrdinalIgnoreCase))
        {
            slot.HandledAutoAction = true;
            acc.Flag = s.Flag;
            acc.FlagDetail = s.LastDisconnectReason;
            _store.SaveState();
            _ = HandleAutoReplaceAsync(acc, grp, s.Flag, s.LastDisconnectReason);
            return;
        }

        // 2. Auto-Finish Rules (priority order)
        foreach (var rule in grp.FinishRules.Where(r => r.Enabled))
        {
            if (MatchesFinishRule(rule, slot))
            {
                slot.HandledAutoAction = true;
                _ = HandleAutoFinishAsync(acc, grp, rule, s.FinishReason);
                return;
            }
        }
    }

    static bool MatchesFinishRule(FinishRuleRecord rule, RunningSlot slot)
    {
        var s = slot.State;
        switch (rule.TriggerKind)
        {
            case "script":
                return s.Finished;
            case "stat":
                if (string.IsNullOrWhiteSpace(rule.StatKey)) return false;
                if (s.Stats.TryGetValue(rule.StatKey, out var val) && val is double d)
                    return d >= rule.StatTarget;
                return false;
            case "item":
                foreach (var it in s.Inventory)
                {
                    bool nameMatch = string.IsNullOrWhiteSpace(rule.ItemPattern) ||
                                     it.Name.Contains(rule.ItemPattern, StringComparison.OrdinalIgnoreCase);
                    bool rarityMatch = string.IsNullOrWhiteSpace(rule.ItemRarity) ||
                                       it.Rarity.Equals(rule.ItemRarity, StringComparison.OrdinalIgnoreCase);
                    if (nameMatch && rarityMatch &&
                        (!string.IsNullOrWhiteSpace(rule.ItemPattern) || !string.IsNullOrWhiteSpace(rule.ItemRarity)))
                        return true;
                }
                return false;
            case "time":
                return rule.TimeMinutes > 0 && (DateTime.UtcNow - slot.EnteredGroupUtc).TotalMinutes >= rule.TimeMinutes;
            default:
                return false;
        }
    }

    async Task HandleAutoReplaceAsync(AccountRecord flaggedAcc, GroupRecord grp, string flag, string detail)
    {
        AppendLog(flaggedAcc.Id, "ERR", $"[AutoReplace] Account flagged '{flag}' ({detail}). Stopping and replacing...");
        await StopAccountAsync(flaggedAcc.Id);

        var evtName = flag == "banned" ? "account.banned" : "account.dead";
        _webhooks.Emit(
            evtName,
            new { accountId = flaggedAcc.Id, username = flaggedAcc.Username, folder = grp.Name, flag, detail },
            $"Account {flag.ToUpperInvariant()}: {flaggedAcc.Username}",
            $"**{flaggedAcc.Username}** in **{grp.Name}** flagged `{flag}` ({detail}).");

        if (!string.IsNullOrWhiteSpace(grp.FlaggedFolderId))
            flaggedAcc.GroupId = grp.FlaggedFolderId;

        var replacement = PickNextSpare(grp);
        if (replacement is not null)
        {
            flaggedAcc.ReplacedByAccountId = replacement.Id;
            replacement.GroupId = grp.Id;
            replacement.LastRestedUtc = DateTime.UtcNow;
            _store.SaveState();

            _store.AddHistory(new HistoryEntry
            {
                AccountId = replacement.Id,
                AccountName = replacement.Username,
                Kind = "replace",
                Message = $"Auto-replaced flagged account {flaggedAcc.Username} ({flag})",
                Detail = $"Moved from spares pool -> {grp.Name}",
            });
            _webhooks.Emit(
                "account.replaced",
                new { flagged = flaggedAcc.Username, replacement = replacement.Username, folder = grp.Name, flag },
                $"Auto-Replaced in {grp.Name}",
                $"Replaced **{flaggedAcc.Username}** (`{flag}`) with spare **{replacement.Username}**.");
            StateChanged?.Invoke(flaggedAcc.Id);
            await StartAccountAsync(replacement.Id);
        }
        else
        {
            _store.SaveState();
            NotifyPoolEmpty(grp);
            StateChanged?.Invoke(flaggedAcc.Id);
        }
    }

    async Task HandleAutoFinishAsync(AccountRecord acc, GroupRecord grp, FinishRuleRecord rule, string scriptReason)
    {
        var reason = string.IsNullOrWhiteSpace(scriptReason) ? rule.Name : scriptReason;
        AppendLog(acc.Id, "SYS", $"[AutoFinish] Matched rule '{rule.Name}' ({reason}).");
        await StopAccountAsync(acc.Id);

        string targetName = "(stopped)";
        if (!string.IsNullOrWhiteSpace(rule.TargetFolderId))
        {
            var targetGrp = _store.State.Groups.FirstOrDefault(g => g.Id == rule.TargetFolderId);
            if (targetGrp is not null)
            {
                acc.GroupId = targetGrp.Id;
                acc.LastRestedUtc = DateTime.UtcNow;
                targetName = targetGrp.Name;
            }
        }
        _store.SaveState();

        _store.AddHistory(new HistoryEntry
        {
            AccountId = acc.Id,
            AccountName = acc.Username,
            Kind = "finish",
            Message = $"Finished '{grp.Name}' -> {targetName}",
            Detail = $"Rule: {rule.Name} ({reason})",
        });
        _webhooks.Emit(
            "account.output",
            new { accountId = acc.Id, username = acc.Username, from = grp.Name, to = targetName, rule = rule.Name, reason },
            $"Account Finished: {acc.Username}",
            $"**{acc.Username}** matched `{rule.Name}` ({reason}) -> **{targetName}**.");

        if (rule.AutoStartInTarget && !string.IsNullOrWhiteSpace(rule.TargetFolderId))
            _ = StartAccountAsync(acc.Id);

        // Pull next spare to keep farm slot running
        var spare = PickNextSpare(grp);
        if (spare is not null)
        {
            spare.GroupId = grp.Id;
            _store.SaveState();
            _ = StartAccountAsync(spare.Id);
        }
        else if (!string.IsNullOrWhiteSpace(grp.SpareFolderId))
        {
            NotifyPoolEmpty(grp);
        }

        StateChanged?.Invoke(acc.Id);
    }

    AccountRecord? PickNextSpare(GroupRecord grp)
    {
        if (string.IsNullOrWhiteSpace(grp.SpareFolderId)) return null;
        return _store.State.Accounts
            .Where(a => a.GroupId == grp.SpareFolderId &&
                        string.IsNullOrEmpty(a.Flag) &&
                        !_running.ContainsKey(a.Id))
            .OrderBy(a => a.LastRestedUtc.HasValue ? 1 : 0) // never-placed first
            .ThenBy(a => a.LastRestedUtc ?? DateTime.MinValue) // longest-rested next
            .FirstOrDefault();
    }

    void NotifyPoolEmpty(GroupRecord grp)
    {
        if (string.IsNullOrWhiteSpace(grp.SpareFolderId)) return;
        var now = DateTime.UtcNow;
        if (_poolEmptyNotifiedUtc.TryGetValue(grp.SpareFolderId, out var prev) && (now - prev).TotalMinutes < 60)
            return;
        _poolEmptyNotifiedUtc[grp.SpareFolderId] = now;
        _webhooks.Emit(
            "pool.empty",
            new { folder = grp.Name, spareFolderId = grp.SpareFolderId },
            $"Spares Pool Empty ({grp.Name})",
            $"No clean spare accounts remaining to replace slots in **{grp.Name}**.");
    }

    public object BuildTrackStatsSummary(string? folderId = null)
    {
        var live = SnapshotStates();
        var accs = _store.State.Accounts
            .Where(a => string.IsNullOrEmpty(folderId) || a.GroupId == folderId)
            .ToList();

        var statTotals = new Dictionary<string, (double Sum, double Max, int Count, double RateSum)>(StringComparer.OrdinalIgnoreCase);
        var itemTotals = new Dictionary<string, (long Count, string Rarity, double Value, int Accounts)>(StringComparer.OrdinalIgnoreCase);

        foreach (var acc in accs)
        {
            if (!live.TryGetValue(acc.Id, out var lv)) continue;
            foreach (var kv in lv.Stats)
            {
                if (kv.Value is double d)
                {
                    lv.StatRatesPerHour.TryGetValue(kv.Key, out var rate);
                    if (!statTotals.TryGetValue(kv.Key, out var cur))
                        statTotals[kv.Key] = (d, d, 1, rate);
                    else
                        statTotals[kv.Key] = (cur.Sum + d, Math.Max(cur.Max, d), cur.Count + 1, cur.RateSum + rate);
                }
            }
            var seenItems = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var it in lv.Inventory)
            {
                var k = $"{it.Name}|{it.Rarity}";
                int incAcc = seenItems.Add(k) ? 1 : 0;
                if (!itemTotals.TryGetValue(k, out var cur))
                    itemTotals[k] = (it.Count, it.Rarity, it.Value * it.Count, incAcc);
                else
                    itemTotals[k] = (cur.Count + it.Count, string.IsNullOrEmpty(cur.Rarity) ? it.Rarity : cur.Rarity, cur.Value + it.Value * it.Count, cur.Accounts + incAcc);
            }
        }

        return new
        {
            accountsTotal = accs.Count,
            running = accs.Count(a => live.TryGetValue(a.Id, out var lv) && lv.State == "in-game"),
            stats = statTotals.Select(kv => new
            {
                key = kv.Key,
                sum = Math.Round(kv.Value.Sum, 2),
                avg = Math.Round(kv.Value.Sum / Math.Max(1, kv.Value.Count), 2),
                max = Math.Round(kv.Value.Max, 2),
                ratePerHour = Math.Round(kv.Value.RateSum, 1),
                accounts = kv.Value.Count,
            }).OrderByDescending(x => x.sum).ToList(),
            items = itemTotals.Select(kv => new
            {
                name = kv.Key.Split('|')[0],
                rarity = kv.Value.Rarity,
                count = kv.Value.Count,
                totalValue = Math.Round(kv.Value.Value, 2),
                accounts = kv.Value.Accounts,
            }).OrderByDescending(x => x.count).ToList(),
        };
    }

    public async Task StopGroupAsync(string groupId)
    {
        var ids = _store.State.Accounts.Where(a => a.GroupId == groupId).Select(a => a.Id).ToList();
        await Task.WhenAll(ids.Select(StopAccountAsync));
        _groupActiveJob.TryRemove(groupId, out _);
    }

    public async Task StartAllAsync()
    {
        foreach (var grp in _store.State.Groups)
            await StartGroupAsync(grp.Id);
    }

    public async Task StopAllAsync()
    {
        var ids = _running.Keys.ToList();
        await Task.WhenAll(ids.Select(StopAccountAsync));
        _groupActiveJob.Clear();
    }

    static async Task<bool> SendRawTcpAsync(int port, string payload)
    {
        try
        {
            using var client = new TcpClient();
            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(3));
            await client.ConnectAsync("127.0.0.1", port, cts.Token);
            using var stream = client.GetStream();
            var bytes = Encoding.UTF8.GetBytes(payload);
            await stream.WriteAsync(bytes, cts.Token);
            await stream.FlushAsync(cts.Token);
            client.Client.Shutdown(SocketShutdown.Send);

            var ackBuf = new byte[16];
            try
            {
                _ = await stream.ReadAsync(ackBuf.AsMemory(0, ackBuf.Length), cts.Token);
            }
            catch { }
            return true;
        }
        catch
        {
            return false;
        }
    }

    static IEnumerable<string> SplitArgs(string raw)
    {
        var list = new List<string>();
        var cur = new StringBuilder();
        bool inQuotes = false;
        foreach (char c in raw)
        {
            if (c == '"') { inQuotes = !inQuotes; continue; }
            if (char.IsWhiteSpace(c) && !inQuotes)
            {
                if (cur.Length > 0) { list.Add(cur.ToString()); cur.Clear(); }
            }
            else cur.Append(c);
        }
        if (cur.Length > 0) list.Add(cur.ToString());
        return list;
    }

    public void Dispose()
    {
        foreach (var kv in _running)
        {
            try
            {
                if (!kv.Value.Process.HasExited)
                    kv.Value.Process.Kill(entireProcessTree: true);
            }
            catch { }
        }
        _running.Clear();
    }
}
