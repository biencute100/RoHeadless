import { useEffect, useState } from 'preact/hooks';
import {
  LayoutDashboard,
  BarChart3,
  Users,
  Code2,
  Globe,
  Gauge,
  History,
  Settings,
  Minus,
  Square,
  X,
  Eye,
  EyeOff,
  Palette,
  Languages,
} from 'lucide-preact';
import { AppSettings, AppSnapshot, GroupItem, LogEntry, PageId } from './types';
import { getDict } from './i18n';
import { onHostMessage, postHost } from './bridge';
import { FarmPage } from './pages/FarmPage';
import { TrackStatsPage } from './pages/TrackStatsPage';
import { AccountsPage } from './pages/AccountsPage';
import { ScriptsPage } from './pages/ScriptsPage';
import { AutomationPage } from './pages/AutomationPage';
import { PerformancePage } from './pages/PerformancePage';
import { HistoryPage } from './pages/HistoryPage';
import { SettingsPage } from './pages/SettingsPage';
import { ConsoleDrawer } from './components/ConsoleDrawer';
import { GroupModal } from './components/GroupModal';

const defaultSettings: AppSettings = {
  language: 'vi',
  skin: 'night',
  layout: 'cards',
  streamMode: false,
  antiAfk: true,
  antiAfkSecs: 240,
  autoRejoin: true,
  maxRejoins: 0,
  launchStaggerMs: 2200,
  pumpMs: 25,
  enableScripts: true,
  enableGui: false,
  enablePhysics: false,
  spawnRetry: true,
  minimizeToTray: true,
  corePathOverride: '',
  localApiEnabled: true,
  localApiPort: 21900,
  localApiKey: '',
};

const defaultSnapshot: AppSnapshot = {
  accounts: [],
  groups: [],
  scripts: [],
  proxies: [],
  webhooks: [],
  settings: defaultSettings,
  history: [],
  live: {},
  vitals: { cpuPercent: 0, ramUsedGb: 0, ramTotalGb: 0, altsRamMb: 0, runningAlts: 0, estimatedMoreAlts: 0 },
  apiRunning: false,
  apiPort: 21900,
  coreFound: false,
  corePath: '',
  dataDir: '',
  version: '2.0.0',
  maximized: false,
};

interface ToastMsg {
  id: number;
  kind: 'ok' | 'error';
  message: string;
}

export function App() {
  const [snap, setSnap] = useState<AppSnapshot>(defaultSnapshot);
  const [page, setPage] = useState<PageId>('farm');
  const [consoleAccId, setConsoleAccId] = useState<string | null>(null);
  const [consoleLogs, setConsoleLogs] = useState<LogEntry[]>([]);
  const [editingGroup, setEditingGroup] = useState<Partial<GroupItem> | null>(null);
  const [lastSavedScriptId, setLastSavedScriptId] = useState('');
  const [toasts, setToasts] = useState<ToastMsg[]>([]);

  useEffect(() => {
    document.documentElement.dataset.skin = snap.settings.skin;
  }, [snap.settings.skin]);

  useEffect(() => {
    const off = onHostMessage((msg) => {
      if (!msg || typeof msg !== 'object') return;
      if (msg.type === 'snapshot') {
        setSnap((prev) => ({
          ...defaultSnapshot,
          ...prev,
          ...(msg as AppSnapshot),
          proxies: (msg as AppSnapshot).proxies ?? [],
          webhooks: (msg as AppSnapshot).webhooks ?? [],
        }));
      } else if (msg.type === 'tick') {
        setSnap((prev) => ({ ...prev, live: msg.live, vitals: msg.vitals }));
      } else if (msg.type === 'logHistory') {
        setConsoleLogs(msg.entries ?? []);
      } else if (msg.type === 'logLine') {
        setConsoleLogs((prev) => [...prev.slice(-499), msg.entry]);
      } else if (msg.type === 'scriptSaved' && msg.id) {
        setLastSavedScriptId(String(msg.id));
      } else if (msg.type === 'toast') {
        const id = Date.now() + Math.random();
        setToasts((prev) => [...prev.slice(-3), { id, kind: msg.kind ?? 'ok', message: msg.message ?? '' }]);
        setTimeout(() => setToasts((prev) => prev.filter((x) => x.id !== id)), 3600);
      }
    });
    postHost({ type: 'ready' });
    return off;
  }, []);

  const t = getDict(snap.settings.language);

  const updateSettings = (patch: Partial<AppSettings>) => {
    const next = { ...snap.settings, ...patch };
    setSnap((prev) => ({ ...prev, settings: next }));
    postHost({ type: 'saveSettings', settings: next });
  };

  const openConsole = (accId: string) => {
    setConsoleAccId(accId);
    setConsoleLogs([]);
    postHost({ type: 'subscribeConsole', accountId: accId });
  };

  const closeConsole = () => {
    setConsoleAccId(null);
    postHost({ type: 'subscribeConsole', accountId: '' });
  };

  const cycleSkin = () => {
    const order: AppSettings['skin'][] = ['night', 'hatchery', 'console'];
    const idx = (order.indexOf(snap.settings.skin) + 1) % order.length;
    updateSettings({ skin: order[idx] });
  };

  const ramPct = snap.vitals.ramTotalGb > 0 ? Math.min(100, (snap.vitals.ramUsedGb / snap.vitals.ramTotalGb) * 100) : 0;
  const cpuPct = Math.min(100, snap.vitals.cpuPercent);
  const consoleAccount = consoleAccId ? snap.accounts.find((a) => a.id === consoleAccId) : null;

  return (
    <div class="shell">
      <header class="topbar">
        <div
          class="topbar-drag"
          onMouseDown={(e) => {
            if (e.button === 0) postHost({ type: 'windowAction', action: 'drag' });
          }}
          onDblClick={() => postHost({ type: 'windowAction', action: 'maximize' })}
        >
          <span class="brand-dot" />
          <span class="brand-title">RoFarm</span>
          <span class="brand-badge">v{snap.version} · Headless C++</span>
        </div>

        <div class="topbar-right">
          <div class="topbar-pills">
            <button
              class={`mini-chip ${snap.settings.streamMode ? 'is-on' : ''}`}
              onClick={() => updateSettings({ streamMode: !snap.settings.streamMode })}
              title={t.streamMode}
            >
              {snap.settings.streamMode ? <EyeOff size={13} /> : <Eye size={13} />}
              {t.streamMode}
            </button>
            <button class="mini-chip" onClick={cycleSkin} title={t.skin}>
              <Palette size={13} />
              {snap.settings.skin}
            </button>
            <button
              class="mini-chip"
              onClick={() => updateSettings({ language: snap.settings.language === 'vi' ? 'en' : 'vi' })}
              title={t.language}
            >
              <Languages size={13} />
              {snap.settings.language.toUpperCase()}
            </button>
          </div>
          <div class="win-btns">
            <button class="win-btn" onClick={() => postHost({ type: 'windowAction', action: 'minimize' })}>
              <Minus size={14} />
            </button>
            <button class="win-btn" onClick={() => postHost({ type: 'windowAction', action: 'maximize' })}>
              <Square size={12} />
            </button>
            <button class="win-btn is-close" onClick={() => postHost({ type: 'windowAction', action: 'close' })}>
              <X size={15} />
            </button>
          </div>
        </div>
      </header>

      <aside class="sidebar">
        <nav class="nav-list">
          <button class={`nav-item ${page === 'farm' ? 'is-active' : ''}`} onClick={() => setPage('farm')}>
            <LayoutDashboard size={16} />
            <span>{t.navFarm}</span>
            <span class="nav-count">{snap.vitals.runningAlts}/{snap.accounts.length}</span>
          </button>
          <button class={`nav-item ${page === 'stats' ? 'is-active' : ''}`} onClick={() => setPage('stats')}>
            <BarChart3 size={16} />
            <span>{t.navStats}</span>
          </button>
          <button class={`nav-item ${page === 'accounts' ? 'is-active' : ''}`} onClick={() => setPage('accounts')}>
            <Users size={16} />
            <span>{t.navAccounts}</span>
            <span class="nav-count">{snap.accounts.length}</span>
          </button>
          <button class={`nav-item ${page === 'scripts' ? 'is-active' : ''}`} onClick={() => setPage('scripts')}>
            <Code2 size={16} />
            <span>{t.navScripts}</span>
            <span class="nav-count">{snap.scripts.length}</span>
          </button>
          <button class={`nav-item ${page === 'automation' ? 'is-active' : ''}`} onClick={() => setPage('automation')}>
            <Globe size={16} />
            <span>{t.navAutomation}</span>
            {snap.apiRunning && <span class="nav-count">API</span>}
          </button>
          <button class={`nav-item ${page === 'performance' ? 'is-active' : ''}`} onClick={() => setPage('performance')}>
            <Gauge size={16} />
            <span>{t.navPerformance}</span>
          </button>
          <button class={`nav-item ${page === 'history' ? 'is-active' : ''}`} onClick={() => setPage('history')}>
            <History size={16} />
            <span>{t.navHistory}</span>
          </button>
          <button class={`nav-item ${page === 'settings' ? 'is-active' : ''}`} onClick={() => setPage('settings')}>
            <Settings size={16} />
            <span>{t.navSettings}</span>
          </button>
        </nav>

        <div class="side-vitals">
          <div class="vital-row">
            <div class="vital-top">
              <span>{t.pcCpu}</span>
              <strong>{cpuPct.toFixed(0)}%</strong>
            </div>
            <div class="bar-track">
              <div class={`bar-fill ${cpuPct > 85 ? 'is-bad' : cpuPct > 65 ? 'is-warn' : 'is-good'}`} style={{ width: `${cpuPct}%` }} />
            </div>
          </div>

          <div class="vital-row">
            <div class="vital-top">
              <span>{t.pcRam}</span>
              <strong>{snap.vitals.ramUsedGb.toFixed(1)}/{snap.vitals.ramTotalGb.toFixed(0)}G</strong>
            </div>
            <div class="bar-track">
              <div class={`bar-fill ${ramPct > 85 ? 'is-bad' : ramPct > 70 ? 'is-warn' : ''}`} style={{ width: `${ramPct}%` }} />
            </div>
          </div>

          <div class="vital-top">
            <span>{t.altsRam}</span>
            <strong>{snap.vitals.altsRamMb.toFixed(0)} MB</strong>
          </div>
          <div class="vital-top">
            <span>{t.capacity}</span>
            <strong style={{ color: 'var(--good)' }}>{t.moreAlts(snap.vitals.estimatedMoreAlts)}</strong>
          </div>

          <div class="core-pill">
            <span class={`dot ${snap.coreFound ? 'dot-good' : 'dot-bad'}`} />
            <span>{snap.coreFound ? t.coreReady : 'Core missing'}</span>
          </div>
        </div>
      </aside>

      <main class="main-scroll">
        {page === 'farm' && (
          <FarmPage
            accounts={snap.accounts}
            groups={snap.groups}
            live={snap.live}
            settings={snap.settings}
            coreFound={snap.coreFound}
            t={t}
            onUpdateSettings={updateSettings}
            onOpenConsole={openConsole}
            onOpenGroupModal={(g) => setEditingGroup(g)}
            onGoToPage={(p) => setPage(p)}
          />
        )}
        {page === 'stats' && (
          <TrackStatsPage
            accounts={snap.accounts}
            groups={snap.groups}
            live={snap.live}
            streamMode={snap.settings.streamMode}
            t={t}
          />
        )}
        {page === 'accounts' && (
          <AccountsPage
            accounts={snap.accounts}
            groups={snap.groups}
            scripts={snap.scripts}
            proxies={snap.proxies}
            live={snap.live}
            streamMode={snap.settings.streamMode}
            t={t}
          />
        )}
        {page === 'scripts' && (
          <ScriptsPage
            scripts={snap.scripts}
            accounts={snap.accounts}
            groups={snap.groups}
            live={snap.live}
            t={t}
            lastSavedId={lastSavedScriptId}
          />
        )}
        {page === 'automation' && (
          <AutomationPage
            proxies={snap.proxies}
            webhooks={snap.webhooks}
            settings={snap.settings}
            apiRunning={snap.apiRunning}
            apiPort={snap.apiPort}
            t={t}
            onUpdateSettings={updateSettings}
          />
        )}
        {page === 'performance' && (
          <PerformancePage settings={snap.settings} t={t} onUpdate={updateSettings} />
        )}
        {page === 'history' && (
          <HistoryPage history={snap.history} streamMode={snap.settings.streamMode} t={t} />
        )}
        {page === 'settings' && (
          <SettingsPage
            settings={snap.settings}
            coreFound={snap.coreFound}
            corePath={snap.corePath}
            dataDir={snap.dataDir}
            version={snap.version}
            t={t}
            onUpdate={updateSettings}
          />
        )}
      </main>

      {consoleAccount && (
        <ConsoleDrawer
          account={consoleAccount}
          live={
            snap.live[consoleAccount.id] ?? {
              accountId: consoleAccount.id,
              state: 'stopped',
              message: '',
              mode: 'universal',
              flag: '',
              pid: 0,
              execPort: 0,
              placeId: 0,
              jobId: '',
              serverIp: '',
              serverPort: 0,
              playersCount: 0,
              players: [],
              instances: 0,
              avatarPos: [0, 0, 0],
              rxDgrams: 0,
              txDgrams: 0,
              srvAcks: 0,
              silentMs: 0,
              rejoins: 0,
              antiAfkPulses: 0,
              scriptsRun: 0,
              scriptsFailed: 0,
              lastDisconnectCode: 0,
              lastDisconnectReason: '',
              ramMb: 0,
              luaKb: 0,
              fpsCap: 60,
              moveFps: 0,
              uptimeSecs: 0,
              statusText: '',
              infoText: '',
              finished: false,
              finishReason: '',
              stats: {},
              statRatesPerHour: {},
              inventory: [],
              boost: { active: false, dropped: 0, scriptsBlocked: 0, codeSkipped: 0, remotesMuted: 0 },
            }
          }
          logs={consoleLogs}
          t={t}
          streamMode={snap.settings.streamMode}
          onClose={closeConsole}
        />
      )}

      {editingGroup && (
        <GroupModal
          initial={editingGroup}
          groups={snap.groups}
          scripts={snap.scripts}
          proxies={snap.proxies}
          t={t}
          onClose={() => setEditingGroup(null)}
        />
      )}

      <div class="toast-wrap">
        {toasts.map((m) => (
          <div class={`toast toast-${m.kind}`} key={m.id}>
            {m.message}
          </div>
        ))}
      </div>
    </div>
  );
}
