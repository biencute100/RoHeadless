using System.Text.Json;

namespace RoFarm.App;

public sealed class AccountRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..12];
    public long UserId { get; set; }
    public string Username { get; set; } = "";
    public string DisplayName { get; set; } = "";
    public string AvatarUrl { get; set; } = "";
    public string SealedCookie { get; set; } = "";
    public string SealedPassword { get; set; } = "";
    public string PrivateServer { get; set; } = "";
    public string? PinnedProxyId { get; set; }
    public string? GroupId { get; set; }
    public string? ScriptOverrideId { get; set; }
    /// <summary>"" | banned | dead | captcha | kicked</summary>
    public string Flag { get; set; } = "";
    public string FlagDetail { get; set; } = "";
    public string? ReplacedByAccountId { get; set; }
    public DateTime? LastRestedUtc { get; set; }
    public DateTime AddedUtc { get; set; } = DateTime.UtcNow;
}

public sealed class FinishRuleRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..8];
    public string Name { get; set; } = "Rule";
    public bool Enabled { get; set; } = true;
    /// <summary>script | stat | item | time</summary>
    public string TriggerKind { get; set; } = "script";
    public string StatKey { get; set; } = "";
    public double StatTarget { get; set; }
    public string ItemPattern { get; set; } = "";
    public string ItemRarity { get; set; } = "";
    public int TimeMinutes { get; set; } = 60;
    public string? TargetFolderId { get; set; }
    public bool AutoStartInTarget { get; set; } = false;
}

public sealed class GroupRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..10];
    public string Name { get; set; } = "Default Farm";
    /// <summary>universal | sdk | pool | flagged</summary>
    public string FolderKind { get; set; } = "universal";
    public long PlaceId { get; set; }
    public string PlaceName { get; set; } = "";
    public string PlaceIconUrl { get; set; } = "";
    /// <summary>any | same | emptiest</summary>
    public string ServerMode { get; set; } = "any";
    public string PinnedJobId { get; set; } = "";
    public string PrivateServer { get; set; } = "";
    public string? DefaultScriptId { get; set; }
    /// <summary>Ordered list of enabled script IDs for Universal multi-script folders.</summary>
    public List<string> ScriptIds { get; set; } = [];
    public string SdkBundleDir { get; set; } = "";
    /// <summary>ultralite | script | full | custom</summary>
    public string EnginePreset { get; set; } = "script";
    public int FpsCap { get; set; } = 30;
    public int MaxConcurrent { get; set; } = 0;
    public string ProxyGroup { get; set; } = "";
    public string? SpareFolderId { get; set; }
    public string? FlaggedFolderId { get; set; }
    public List<string> SpareFlags { get; set; } = ["banned", "dead", "captcha"];
    public List<FinishRuleRecord> FinishRules { get; set; } = [];
    public string CustomArgs { get; set; } = "";
}

public sealed class ScriptVersionRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..8];
    public DateTime SavedUtc { get; set; } = DateTime.UtcNow;
    public string Content { get; set; } = "";
}

public sealed class ScriptRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..10];
    public string Name { get; set; } = "Untitled Script";
    public string Description { get; set; } = "";
    public string Content { get; set; } = "";
    public DateTime UpdatedUtc { get; set; } = DateTime.UtcNow;
    public List<ScriptVersionRecord> Versions { get; set; } = [];
}

public sealed class ProxyRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..10];
    public string Group { get; set; } = "default";
    public string Url { get; set; } = "";
    public string Note { get; set; } = "";
    public bool Enabled { get; set; } = true;
}

public sealed class WebhookRecord
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..10];
    public string Name { get; set; } = "Discord Alerts";
    public string Url { get; set; } = "";
    public string Secret { get; set; } = "";
    public bool Enabled { get; set; } = true;
    public List<string> Events { get; set; } =
    [
        "account.banned",
        "account.dead",
        "account.replaced",
        "account.output",
        "item.found",
        "pool.empty",
    ];
    public string LastStatus { get; set; } = "";
    public DateTime? LastSentUtc { get; set; }
}

public sealed class AppSettings
{
    /// <summary>vi | en</summary>
    public string Language { get; set; } = "vi";
    /// <summary>night | hatchery | console</summary>
    public string Skin { get; set; } = "night";
    /// <summary>cards | list | compact</summary>
    public string Layout { get; set; } = "cards";
    public bool StreamMode { get; set; } = false;
    public bool AntiAfk { get; set; } = true;
    public int AntiAfkSecs { get; set; } = 240;
    public bool AutoRejoin { get; set; } = true;
    /// <summary>0 = unlimited overnight rejoin</summary>
    public int MaxRejoins { get; set; } = 0;
    public int LaunchStaggerMs { get; set; } = 2200;
    public int PumpMs { get; set; } = 25;
    public bool EnableScripts { get; set; } = true;
    public bool EnableGui { get; set; } = false;
    public bool EnablePhysics { get; set; } = false;
    public bool SpawnRetry { get; set; } = true;
    public bool MinimizeToTray { get; set; } = true;
    public string CorePathOverride { get; set; } = "";
    public bool LocalApiEnabled { get; set; } = true;
    public int LocalApiPort { get; set; } = 21900;
    public string LocalApiKey { get; set; } = "";
}

public sealed class AppStateFile
{
    public List<AccountRecord> Accounts { get; set; } = [];
    public List<GroupRecord> Groups { get; set; } = [];
    public List<ScriptRecord> Scripts { get; set; } = [];
    public List<ProxyRecord> Proxies { get; set; } = [];
    public List<WebhookRecord> Webhooks { get; set; } = [];
    public AppSettings Settings { get; set; } = new();
}

public sealed class HistoryEntry
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..10];
    public DateTime TimestampUtc { get; set; } = DateTime.UtcNow;
    public string AccountId { get; set; } = "";
    public string AccountName { get; set; } = "";
    /// <summary>join | in-game | rejoin | disconnect | stop | script | error | replace | finish | webhook</summary>
    public string Kind { get; set; } = "join";
    public string Message { get; set; } = "";
    public string Detail { get; set; } = "";
}

public sealed class PlayerBriefDto
{
    public long UserId { get; set; }
    public string Name { get; set; } = "";
    public string DisplayName { get; set; } = "";
}

public sealed class TrackedItemDto
{
    public string Name { get; set; } = "";
    public string Id { get; set; } = "";
    public long Count { get; set; } = 1;
    public string Kind { get; set; } = "";
    public string Rarity { get; set; } = "";
    public int Rank { get; set; }
    public double Value { get; set; }
}

public sealed class BoostStatsDto
{
    public bool Active { get; set; }
    public long Dropped { get; set; }
    public long ScriptsBlocked { get; set; }
    public long CodeSkipped { get; set; }
    public long RemotesMuted { get; set; }
}

public sealed class LiveAltState
{
    public string AccountId { get; set; } = "";
    public string State { get; set; } = "stopped";
    public string Message { get; set; } = "";
    public string Mode { get; set; } = "universal";
    public string Flag { get; set; } = "";
    public int Pid { get; set; }
    public int ExecPort { get; set; }
    public long PlaceId { get; set; }
    public string JobId { get; set; } = "";
    public string ServerIp { get; set; } = "";
    public int ServerPort { get; set; }
    public int PlayersCount { get; set; }
    public List<PlayerBriefDto> Players { get; set; } = [];
    public int Instances { get; set; }
    public double[] AvatarPos { get; set; } = [0, 0, 0];
    public long RxDgrams { get; set; }
    public long TxDgrams { get; set; }
    public long SrvAcks { get; set; }
    public long SilentMs { get; set; }
    public int Rejoins { get; set; }
    public int AntiAfkPulses { get; set; }
    public int ScriptsRun { get; set; }
    public int ScriptsFailed { get; set; }
    public int LastDisconnectCode { get; set; }
    public string LastDisconnectReason { get; set; } = "";
    public double RamMb { get; set; }
    public int LuaKb { get; set; }
    public int FpsCap { get; set; } = 60;
    public int MoveFps { get; set; }
    public long UptimeSecs { get; set; }
    public DateTime? StartedUtc { get; set; }
    public string StatusText { get; set; } = "";
    public string InfoText { get; set; } = "";
    public bool Finished { get; set; }
    public string FinishReason { get; set; } = "";
    public Dictionary<string, object?> Stats { get; set; } = [];
    public Dictionary<string, double> StatRatesPerHour { get; set; } = [];
    public List<TrackedItemDto> Inventory { get; set; } = [];
    public BoostStatsDto Boost { get; set; } = new();
}

public sealed class LogEntry
{
    public string Ts { get; set; } = "";
    /// <summary>NET | LUA | SYS | ERR</summary>
    public string Level { get; set; } = "SYS";
    public string Text { get; set; } = "";
}

public sealed class WorkspaceFileDto
{
    public string Path { get; set; } = "";
    public long SizeBytes { get; set; }
    public DateTime ModifiedUtc { get; set; }
}

public sealed class PcVitalsSnapshot
{
    public double CpuPercent { get; set; }
    public double RamUsedGb { get; set; }
    public double RamTotalGb { get; set; }
    public double AltsRamMb { get; set; }
    public int RunningAlts { get; set; }
    public int EstimatedMoreAlts { get; set; }
}
