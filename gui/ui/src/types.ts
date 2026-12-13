export interface AccountItem {
  id: string;
  userId: number;
  username: string;
  displayName: string;
  avatarUrl: string;
  groupId: string | null;
  scriptOverrideId: string | null;
  privateServer: string;
  pinnedProxyId: string | null;
  flag: '' | 'banned' | 'dead' | 'captcha' | 'kicked' | string;
  flagDetail: string;
  replacedByAccountId: string | null;
  addedUtc: string;
  hasCookie: boolean;
  hasPassword: boolean;
}

export interface FinishRuleItem {
  id: string;
  name: string;
  enabled: boolean;
  triggerKind: 'script' | 'stat' | 'item' | 'time';
  statKey: string;
  statTarget: number;
  itemPattern: string;
  itemRarity: string;
  timeMinutes: number;
  targetFolderId: string | null;
  autoStartInTarget: boolean;
}

export interface GroupItem {
  id: string;
  name: string;
  folderKind: 'universal' | 'sdk' | 'pool' | 'flagged';
  placeId: number;
  placeName: string;
  placeIconUrl: string;
  serverMode: 'any' | 'same' | 'emptiest';
  pinnedJobId: string;
  privateServer: string;
  defaultScriptId: string | null;
  scriptIds: string[];
  sdkBundleDir: string;
  enginePreset: 'ultralite' | 'script' | 'full' | 'custom';
  fpsCap: number;
  maxConcurrent: number;
  proxyGroup: string;
  spareFolderId: string | null;
  flaggedFolderId: string | null;
  spareFlags: string[];
  finishRules: FinishRuleItem[];
  customArgs: string;
}

export interface ScriptVersionItem {
  id: string;
  savedUtc: string;
  content: string;
}

export interface ScriptItem {
  id: string;
  name: string;
  description: string;
  content: string;
  updatedUtc: string;
  versions: ScriptVersionItem[];
}

export interface ProxyItem {
  id: string;
  group: string;
  url: string;
  note: string;
  enabled: boolean;
}

export interface WebhookItem {
  id: string;
  name: string;
  url: string;
  secret: string;
  enabled: boolean;
  events: string[];
  lastStatus: string;
  lastSentUtc: string | null;
}

export interface WorkspaceFileItem {
  path: string;
  sizeBytes: number;
  modifiedUtc: string;
}

export interface AppSettings {
  language: 'vi' | 'en';
  skin: 'night' | 'hatchery' | 'console';
  layout: 'cards' | 'list' | 'compact';
  streamMode: boolean;
  antiAfk: boolean;
  antiAfkSecs: number;
  autoRejoin: boolean;
  maxRejoins: number;
  launchStaggerMs: number;
  pumpMs: number;
  enableScripts: boolean;
  enableGui: boolean;
  enablePhysics: boolean;
  spawnRetry: boolean;
  minimizeToTray: boolean;
  corePathOverride: string;
  localApiEnabled: boolean;
  localApiPort: number;
  localApiKey: string;
}

export interface HistoryItem {
  id: string;
  timestampUtc: string;
  accountId: string;
  accountName: string;
  kind: 'join' | 'in-game' | 'rejoin' | 'disconnect' | 'stop' | 'script' | 'error' | 'replace' | 'finish' | 'webhook' | string;
  message: string;
  detail: string;
}

export interface PlayerBrief {
  userId: number;
  name: string;
  displayName: string;
}

export interface TrackedItem {
  name: string;
  id: string;
  count: number;
  kind: string;
  rarity: string;
  rank: number;
  value: number;
}

export interface BoostStats {
  active: boolean;
  dropped: number;
  scriptsBlocked: number;
  codeSkipped: number;
  remotesMuted: number;
}

export interface LiveAltState {
  accountId: string;
  state: 'stopped' | 'starting' | 'joining' | 'handshaking' | 'loading' | 'in-game' | 'rejoining' | 'disconnected' | 'error';
  message: string;
  mode: 'universal' | 'sdk' | string;
  flag: string;
  pid: number;
  execPort: number;
  placeId: number;
  jobId: string;
  serverIp: string;
  serverPort: number;
  playersCount: number;
  players: PlayerBrief[];
  instances: number;
  avatarPos: [number, number, number];
  rxDgrams: number;
  txDgrams: number;
  srvAcks: number;
  silentMs: number;
  rejoins: number;
  antiAfkPulses: number;
  scriptsRun: number;
  scriptsFailed: number;
  lastDisconnectCode: number;
  lastDisconnectReason: string;
  ramMb: number;
  luaKb: number;
  fpsCap: number;
  moveFps: number;
  uptimeSecs: number;
  startedUtc?: string | null;
  statusText: string;
  infoText: string;
  finished: boolean;
  finishReason: string;
  stats: Record<string, unknown>;
  statRatesPerHour: Record<string, number>;
  inventory: TrackedItem[];
  boost: BoostStats;
}

export interface PcVitalsSnapshot {
  cpuPercent: number;
  ramUsedGb: number;
  ramTotalGb: number;
  altsRamMb: number;
  runningAlts: number;
  estimatedMoreAlts: number;
}

export interface LogEntry {
  ts: string;
  level: 'NET' | 'LUA' | 'SYS' | 'ERR';
  text: string;
}

export interface AppSnapshot {
  accounts: AccountItem[];
  groups: GroupItem[];
  scripts: ScriptItem[];
  proxies: ProxyItem[];
  webhooks: WebhookItem[];
  settings: AppSettings;
  history: HistoryItem[];
  live: Record<string, LiveAltState>;
  vitals: PcVitalsSnapshot;
  apiRunning: boolean;
  apiPort: number;
  coreFound: boolean;
  corePath: string;
  dataDir: string;
  version: string;
  maximized: boolean;
}

export type PageId =
  | 'farm'
  | 'stats'
  | 'accounts'
  | 'scripts'
  | 'automation'
  | 'performance'
  | 'history'
  | 'settings';
