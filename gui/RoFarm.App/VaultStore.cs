using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace RoFarm.App;

public sealed class VaultStore
{
    static readonly byte[] Entropy = Encoding.UTF8.GetBytes("RoFarm.cookie.v1");
    static readonly byte[] LegacyEntropy = Encoding.UTF8.GetBytes("BobloxFarm.cookie.v1");
    static readonly JsonSerializerOptions JsonOpts = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true,
    };

    readonly object _gate = new();
    public string DataDir { get; }
    public string StatePath => Path.Combine(DataDir, "state.json");
    public string HistoryPath => Path.Combine(DataDir, "history.json");
    public string RunScriptsDir => Path.Combine(DataDir, "run-scripts");
    public string WorkspacesDir => Path.Combine(DataDir, "workspaces");

    public AppStateFile State { get; private set; } = new();
    public List<HistoryEntry> History { get; private set; } = [];

    public VaultStore()
    {
        var localApp = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        DataDir = Path.Combine(localApp, "RoFarm");
        Directory.CreateDirectory(DataDir);
        Directory.CreateDirectory(RunScriptsDir);
        Directory.CreateDirectory(WorkspacesDir);
        MigrateLegacyVaultIfNeeded(Path.Combine(localApp, "BobloxFarm"));
        Load();
    }

    void MigrateLegacyVaultIfNeeded(string legacyDir)
    {
        try
        {
            var legacyState = Path.Combine(legacyDir, "state.json");
            if (File.Exists(StatePath) || !File.Exists(legacyState)) return;
            File.Copy(legacyState, StatePath, overwrite: false);
            var legacyHist = Path.Combine(legacyDir, "history.json");
            if (File.Exists(legacyHist) && !File.Exists(HistoryPath))
                File.Copy(legacyHist, HistoryPath, overwrite: false);
        }
        catch { }
    }

    public sealed record ImportedAccountToken(string Cookie, string Password = "", string PrivateServer = "");

    public static List<ImportedAccountToken> ExtractAccountImports(string text)
    {
        var result = new List<ImportedAccountToken>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        if (string.IsNullOrWhiteSpace(text)) return result;

        var trimmed = text.Trim();
        if (trimmed.StartsWith('[') || trimmed.StartsWith('{'))
        {
            foreach (var c in ExtractCookiesFromText(trimmed))
                if (seen.Add(c)) result.Add(new ImportedAccountToken(c));
            if (result.Count > 0) return result;
        }

        foreach (var rawLine in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
        {
            var line = rawLine.Trim();
            if (string.IsNullOrEmpty(line) || line.StartsWith('#')) continue;
            string password = "";
            string privServer = "";
            string cookie;

            int warnIdx = line.IndexOf("_|WARNING:-", StringComparison.Ordinal);
            if (warnIdx >= 0)
            {
                // Prefix may be "user:" or "user:pass:"
                if (warnIdx > 0)
                {
                    var prefix = line[..warnIdx].TrimEnd(':');
                    int colon = prefix.IndexOf(':');
                    if (colon >= 0 && colon + 1 < prefix.Length)
                        password = prefix[(colon + 1)..];
                }
                var rest = line[warnIdx..];
                // Check trailing ":<privateServer>" after the cookie token (Roblox cookie has no ':')
                int psColon = rest.IndexOf(':', "_|WARNING:-".Length);
                if (psColon > 0)
                {
                    cookie = NormalizeCookie(rest[..psColon]);
                    privServer = rest[(psColon + 1)..].Trim();
                }
                else
                {
                    cookie = NormalizeCookie(rest);
                }
            }
            else
            {
                cookie = NormalizeCookie(line);
            }

            if (cookie.Length >= 40 && seen.Add(cookie))
                result.Add(new ImportedAccountToken(cookie, password, privServer));
        }
        return result;
    }

    public string GetFolderWorkspaceDir(string groupId)
    {
        var safe = string.Concat((groupId ?? "default").Where(c => char.IsLetterOrDigit(c) || c == '_' || c == '-'));
        if (string.IsNullOrEmpty(safe)) safe = "default";
        var dir = Path.Combine(WorkspacesDir, safe);
        Directory.CreateDirectory(dir);
        return dir;
    }

    public List<WorkspaceFileDto> ListWorkspaceFiles(string groupId)
    {
        var dir = GetFolderWorkspaceDir(groupId);
        var outList = new List<WorkspaceFileDto>();
        try
        {
            foreach (var fp in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories))
            {
                var fi = new FileInfo(fp);
                var rel = Path.GetRelativePath(dir, fp).Replace('\\', '/');
                outList.Add(new WorkspaceFileDto
                {
                    Path = rel,
                    SizeBytes = fi.Length,
                    ModifiedUtc = fi.LastWriteTimeUtc,
                });
            }
        }
        catch { }
        return outList.OrderBy(x => x.Path, StringComparer.OrdinalIgnoreCase).ToList();
    }

    string? ResolveSafeWorkspaceFile(string groupId, string relPath)
    {
        if (string.IsNullOrWhiteSpace(relPath)) return null;
        var clean = relPath.Trim().Replace('\\', '/').TrimStart('/');
        if (clean.Contains("..")) return null;
        var ext = Path.GetExtension(clean).ToLowerInvariant();
        if (ext is ".exe" or ".bat" or ".cmd" or ".ps1" or ".js" or ".zip") return null;
        var root = Path.GetFullPath(GetFolderWorkspaceDir(groupId));
        var full = Path.GetFullPath(Path.Combine(root, clean));
        if (!full.StartsWith(root, StringComparison.OrdinalIgnoreCase)) return null;
        return full;
    }

    public string ReadWorkspaceFile(string groupId, string relPath)
    {
        var full = ResolveSafeWorkspaceFile(groupId, relPath);
        if (full is null || !File.Exists(full)) return "";
        return File.ReadAllText(full, Encoding.UTF8);
    }

    public bool WriteWorkspaceFile(string groupId, string relPath, string content)
    {
        var full = ResolveSafeWorkspaceFile(groupId, relPath);
        if (full is null) return false;
        var parent = Path.GetDirectoryName(full);
        if (!string.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);
        File.WriteAllText(full, content ?? "", Encoding.UTF8);
        return true;
    }

    public bool DeleteWorkspaceFile(string groupId, string relPath)
    {
        var full = ResolveSafeWorkspaceFile(groupId, relPath);
        if (full is null || !File.Exists(full)) return false;
        File.Delete(full);
        return true;
    }

    public List<string> WriteRunScripts(string accountId, IEnumerable<(string Name, string Content)> scripts)
    {
        var paths = new List<string>();
        int idx = 0;
        foreach (var (_, content) in scripts)
        {
            if (string.IsNullOrWhiteSpace(content)) continue;
            var file = Path.Combine(RunScriptsDir, $"{accountId}_{idx++}.luau");
            File.WriteAllText(file, content, new UTF8Encoding(false));
            paths.Add(file);
        }
        return paths;
    }

    public static string ProtectCookie(string rawCookie)
    {
        var bytes = Encoding.UTF8.GetBytes(rawCookie.Trim());
        var cipher = ProtectedData.Protect(bytes, Entropy, DataProtectionScope.CurrentUser);
        return Convert.ToBase64String(cipher);
    }

    public static string UnprotectCookie(string sealedCookie)
    {
        if (string.IsNullOrWhiteSpace(sealedCookie)) return "";
        var cipher = Convert.FromBase64String(sealedCookie);
        try
        {
            var plain = ProtectedData.Unprotect(cipher, Entropy, DataProtectionScope.CurrentUser);
            return Encoding.UTF8.GetString(plain);
        }
        catch (CryptographicException)
        {
            var plain = ProtectedData.Unprotect(cipher, LegacyEntropy, DataProtectionScope.CurrentUser);
            return Encoding.UTF8.GetString(plain);
        }
    }

    public static string NormalizeCookie(string input)
    {
        var s = input.Trim();
        if (string.IsNullOrEmpty(s)) return "";
        // Handle KEY=VALUE lines like RBX_ROBLOSECURITY=... or .ROBLOSECURITY=...
        if (s.StartsWith("RBX_ROBLOSECURITY=", StringComparison.OrdinalIgnoreCase) ||
            s.StartsWith(".ROBLOSECURITY=", StringComparison.OrdinalIgnoreCase) ||
            s.StartsWith("ROBLOSECURITY=", StringComparison.OrdinalIgnoreCase))
        {
            int idx = s.IndexOf('=');
            if (idx >= 0) s = s[(idx + 1)..].Trim();
        }
        // Strip matching surrounding quotes
        if ((s.StartsWith('"') && s.EndsWith('"')) || (s.StartsWith('\'') && s.EndsWith('\'')))
        {
            if (s.Length >= 2) s = s[1..^1].Trim();
        }
        // Strip trailing semicolon if pasted from cookie header
        if (s.EndsWith(';')) s = s[..^1].Trim();
        return s;
    }

    public static List<string> ExtractCookiesFromText(string text)
    {
        var result = new List<string>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        if (string.IsNullOrWhiteSpace(text)) return result;

        // Try JSON (e.g. Roblox Account Manager AccountData.json)
        var trimmed = text.Trim();
        if (trimmed.StartsWith('[') || trimmed.StartsWith('{'))
        {
            try
            {
                using var doc = JsonDocument.Parse(trimmed);
                ExtractCookiesFromJson(doc.RootElement, result, seen);
                if (result.Count > 0) return result;
            }
            catch { /* fall through to line parser */ }
        }

        foreach (var rawLine in text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
        {
            var line = rawLine.Trim();
            if (string.IsNullOrEmpty(line) || line.StartsWith('#')) continue;
            // Support user:pass:cookie format by finding _|WARNING:-
            int warnIdx = line.IndexOf("_|WARNING:-", StringComparison.Ordinal);
            string candidate = warnIdx >= 0 ? line[warnIdx..] : NormalizeCookie(line);
            candidate = NormalizeCookie(candidate);
            if (candidate.Length >= 40 && seen.Add(candidate))
                result.Add(candidate);
        }
        return result;
    }

    static void ExtractCookiesFromJson(JsonElement el, List<string> dst, HashSet<string> seen)
    {
        if (el.ValueKind == JsonValueKind.Array)
        {
            foreach (var item in el.EnumerateArray())
                ExtractCookiesFromJson(item, dst, seen);
        }
        else if (el.ValueKind == JsonValueKind.Object)
        {
            foreach (var prop in el.EnumerateObject())
            {
                if (prop.Value.ValueKind == JsonValueKind.String &&
                    (prop.Name.Equals("SecurityToken", StringComparison.OrdinalIgnoreCase) ||
                     prop.Name.Equals("Cookie", StringComparison.OrdinalIgnoreCase) ||
                     prop.Name.Equals("Roblosecurity", StringComparison.OrdinalIgnoreCase)))
                {
                    var c = NormalizeCookie(prop.Value.GetString() ?? "");
                    if (c.Length >= 40 && seen.Add(c)) dst.Add(c);
                }
                else
                {
                    ExtractCookiesFromJson(prop.Value, dst, seen);
                }
            }
        }
    }

    public void Load()
    {
        lock (_gate)
        {
            if (File.Exists(StatePath))
            {
                try
                {
                    var loaded = JsonSerializer.Deserialize<AppStateFile>(File.ReadAllText(StatePath), JsonOpts);
                    if (loaded is not null) State = loaded;
                }
                catch { State = new AppStateFile(); }
            }

            if (File.Exists(HistoryPath))
            {
                try
                {
                    var loaded = JsonSerializer.Deserialize<List<HistoryEntry>>(File.ReadAllText(HistoryPath), JsonOpts);
                    if (loaded is not null) History = loaded;
                }
                catch { History = []; }
            }

            bool dirty = false;
            if (State.Scripts.Count == 0)
            {
                SeedDefaultScripts();
                dirty = true;
            }
            if (string.IsNullOrWhiteSpace(State.Settings.LocalApiKey))
            {
                State.Settings.LocalApiKey = "bf_live_" + Guid.NewGuid().ToString("N")[..24];
                dirty = true;
            }
            if (State.Groups.Count == 0)
            {
                State.Groups.Add(new GroupRecord
                {
                    Id = "grp_default",
                    Name = "Main Farm",
                    FolderKind = "universal",
                    PlaceId = 189707,
                    PlaceName = "Natural Disaster Survival",
                    ServerMode = "any",
                    EnginePreset = "script",
                    FpsCap = 30,
                });
                dirty = true;
            }
            if (dirty) SaveStateUnlocked();
        }
    }

    void SeedDefaultScripts()
    {
        State.Scripts.AddRange([
            new ScriptRecord
            {
                Id = "tpl_antiafk",
                Name = "Anti-AFK & Status Pulse",
                Description = "Nudges avatar periodically and prints live server heartbeat.",
                Content = """
                    -- RoFarm Built-in: Anti-AFK & Heartbeat
                    local Players = game:GetService("Players")
                    local lp = Players.LocalPlayer
                    print("[AntiAFK] Attached to", lp and lp.Name or "LocalPlayer", "PlaceId:", game.PlaceId)

                    task.spawn(function()
                        local step = 0
                        while true do
                            task.wait(120)
                            step += 1
                            local count = #Players:GetPlayers()
                            print(string.format("[AntiAFK] Heartbeat #%d | Players=%d | JobId=%s",
                                step, count, tostring(game.JobId)))
                        end
                    end)
                    """,
            },
            new ScriptRecord
            {
                Id = "tpl_inspector",
                Name = "Server & Player Inspector",
                Description = "Lists current players, server JobId, and instance summary.",
                Content = """
                    -- RoFarm Built-in: Server Inspector
                    local Players = game:GetService("Players")
                    print("=== Server Inspector ===")
                    print("PlaceId:", game.PlaceId, "| JobId:", game.JobId)
                    local list = Players:GetPlayers()
                    print("Online Players:", #list)
                    for i, p in ipairs(list) do
                        print(string.format("  [%d] %s (@%s) UserId=%d", i, p.DisplayName, p.Name, p.UserId))
                    end
                    print("Total Instances:", #getinstances())
                    """,
            },
            new ScriptRecord
            {
                Id = "tpl_remotes",
                Name = "RemoteEvent Scanner",
                Description = "Enumerates RemoteEvents and RemoteFunctions in ReplicatedStorage.",
                Content = """
                    -- RoFarm Built-in: Remote Scanner
                    local RS = game:GetService("ReplicatedStorage")
                    local found = 0
                    for _, inst in ipairs(RS:GetDescendants()) do
                        if inst:IsA("RemoteEvent") or inst:IsA("RemoteFunction") then
                            found += 1
                            print(string.format("[%s] %s", inst.ClassName, inst:GetFullName()))
                        end
                    end
                    print("Total remotes in ReplicatedStorage:", found)
                    """,
            },
            new ScriptRecord
            {
                Id = "tpl_watchdog",
                Name = "Auto-Rejoin Watchdog",
                Description = "Automatically triggers boblox.rejoin() if server empties or stalls.",
                Content = """
                    -- RoFarm Built-in: Empty Server Rejoin Watchdog
                    local Players = game:GetService("Players")
                    print("[Watchdog] Monitoring server population...")
                    task.spawn(function()
                        while true do
                            task.wait(60)
                            if #Players:GetPlayers() <= 1 then
                                print("[Watchdog] Server empty, requesting clean rejoin...")
                                boblox.rejoin()
                                break
                            end
                        end
                    end)
                    """,
            },
        ]);
    }

    public void SaveState()
    {
        lock (_gate) SaveStateUnlocked();
    }

    void SaveStateUnlocked()
    {
        var tmp = StatePath + ".tmp";
        File.WriteAllText(tmp, JsonSerializer.Serialize(State, JsonOpts));
        File.Move(tmp, StatePath, overwrite: true);
    }

    public void AddHistory(HistoryEntry entry)
    {
        lock (_gate)
        {
            History.Insert(0, entry);
            if (History.Count > 500)
                History.RemoveRange(500, History.Count - 500);
            try
            {
                var tmp = HistoryPath + ".tmp";
                File.WriteAllText(tmp, JsonSerializer.Serialize(History, JsonOpts));
                File.Move(tmp, HistoryPath, overwrite: true);
            }
            catch { }
        }
    }

    public void ClearHistory()
    {
        lock (_gate)
        {
            History.Clear();
            try
            {
                File.WriteAllText(HistoryPath, "[]");
            }
            catch { }
        }
    }

    public string WriteRunScript(string accountId, string scriptContent)
    {
        Directory.CreateDirectory(RunScriptsDir);
        var path = Path.Combine(RunScriptsDir, $"{accountId}.luau");
        File.WriteAllText(path, scriptContent, new UTF8Encoding(false));
        return path;
    }
}
