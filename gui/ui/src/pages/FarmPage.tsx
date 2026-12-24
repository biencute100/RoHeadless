import { useState } from 'preact/hooks';
import {
  Play,
  Square,
  RotateCw,
  Terminal,
  Plus,
  Pencil,
  Trash2,
  LayoutGrid,
  List,
  ShieldCheck,
  RefreshCw,
  Gamepad2,
  Users,
  AlertTriangle,
  Flag,
  Search,
  ChevronDown,
  ChevronRight,
  CheckCircle2,
  Loader2,
  PowerOff,
  FlagOff,
} from 'lucide-preact';
import { AccountItem, AppSettings, GroupItem, LiveAltState, PageId } from '../types';
import { Dict, formatUptime } from '../i18n';
import { postHost } from '../bridge';

interface Props {
  accounts: AccountItem[];
  groups: GroupItem[];
  live: Record<string, LiveAltState>;
  settings: AppSettings;
  coreFound: boolean;
  t: Dict;
  onUpdateSettings: (patch: Partial<AppSettings>) => void;
  onOpenConsole: (accountId: string) => void;
  onOpenGroupModal: (group: Partial<GroupItem>) => void;
  onGoToPage: (page: PageId) => void;
}

type StatusFilter = 'all' | 'in-game' | 'busy' | 'stopped' | 'issue';

const emptyLive = (id: string): LiveAltState => ({
  accountId: id,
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
});

function isBusyState(state: LiveAltState['state']) {
  return state === 'starting' || state === 'joining' || state === 'handshaking' || state === 'loading' || state === 'rejoining';
}

function stateMeta(state: LiveAltState['state'], t: Dict) {
  switch (state) {
    case 'in-game':
      return { label: t.state_in_game, cls: 'tag-good', dot: 'dot-good', running: true };
    case 'starting':
      return { label: t.state_starting, cls: 'tag-busy', dot: 'dot-busy', running: true };
    case 'joining':
      return { label: t.state_joining, cls: 'tag-busy', dot: 'dot-busy', running: true };
    case 'handshaking':
      return { label: t.state_handshaking, cls: 'tag-busy', dot: 'dot-busy', running: true };
    case 'loading':
      return { label: t.state_loading, cls: 'tag-busy', dot: 'dot-busy', running: true };
    case 'rejoining':
      return { label: t.state_rejoining, cls: 'tag-warn', dot: 'dot-warn', running: true };
    case 'disconnected':
      return { label: t.state_disconnected, cls: 'tag-warn', dot: 'dot-warn', running: false };
    case 'error':
      return { label: t.state_error, cls: 'tag-bad', dot: 'dot-bad', running: false };
    default:
      return { label: t.state_stopped, cls: '', dot: 'dot-idle', running: false };
  }
}

function cleanBotDetail(acc: AccountItem, st: LiveAltState): string {
  if (acc.flagDetail) return acc.flagDetail;
  if (st.statusText) return st.statusText;
  if (st.state === 'error' || st.state === 'disconnected') {
    return st.message || st.lastDisconnectReason || '—';
  }
  if (st.state === 'in-game') {
    const parts: string[] = [];
    if (st.playersCount > 0) parts.push(`${st.playersCount} người chơi`);
    if (st.rejoins > 0) parts.push(`RJ ${st.rejoins}x`);
    const statEntries = Object.entries(st.stats ?? {}).slice(0, 2);
    for (const [k, v] of statEntries) parts.push(`${k}: ${String(v)}`);
    return parts.join(' · ') || 'Đang hoạt động';
  }
  return st.message || '—';
}

export function FarmPage({
  accounts,
  groups,
  live,
  settings,
  coreFound,
  t,
  onUpdateSettings,
  onOpenConsole,
  onOpenGroupModal,
  onGoToPage,
}: Props) {
  const [selectedFolder, setSelectedFolder] = useState<string>('__all__');
  const [statusFilter, setStatusFilter] = useState<StatusFilter>('all');
  const [query, setQuery] = useState('');
  const [collapsed, setCollapsed] = useState<Record<string, boolean>>({});

  let inGameCount = 0;
  let busyCount = 0;
  let stoppedCount = 0;
  let issueCount = 0;
  const flaggedAccounts: AccountItem[] = [];

  for (const a of accounts) {
    const st = live[a.id]?.state ?? 'stopped';
    const hasFlag = Boolean(a.flag || live[a.id]?.flag);
    if (hasFlag && st !== 'in-game') flaggedAccounts.push(a);
    if (st === 'in-game') inGameCount++;
    else if (isBusyState(st)) busyCount++;
    else if (st === 'stopped') stoppedCount++;
    if (st !== 'in-game' && (hasFlag || st === 'error' || st === 'disconnected')) issueCount++;
  }

  const anyRunning = inGameCount + busyCount > 0;
  const viewMode: 'list' | 'cards' = settings.layout === 'cards' ? 'cards' : 'list';
  const q = query.trim().toLowerCase();

  const matchesAccount = (acc: AccountItem): boolean => {
    const st = live[acc.id] ?? emptyLive(acc.id);
    const hasFlag = st.state !== 'in-game' && Boolean(acc.flag || st.flag);
    if (statusFilter === 'in-game' && st.state !== 'in-game') return false;
    if (statusFilter === 'busy' && !isBusyState(st.state)) return false;
    if (statusFilter === 'stopped' && st.state !== 'stopped') return false;
    if (statusFilter === 'issue' && !hasFlag && st.state !== 'error' && st.state !== 'disconnected') return false;
    if (q) {
      const hay = `${acc.username} ${acc.displayName} ${acc.flag} ${acc.flagDetail} ${st.message} ${st.statusText}`.toLowerCase();
      if (!hay.includes(q)) return false;
    }
    return true;
  };

  const clearAllFlags = () => {
    for (const acc of flaggedAccounts) {
      postHost({ type: 'updateAccount', id: acc.id, clearFlag: true });
    }
  };

  const toggleCollapse = (gid: string) => {
    setCollapsed((prev) => ({ ...prev, [gid]: !prev[gid] }));
  };

  const visibleGroups = groups.filter((g) => selectedFolder === '__all__' || g.id === selectedFolder);
  const allCollapsed = visibleGroups.length > 0 && visibleGroups.every((g) => collapsed[g.id]);

  const toggleCollapseAll = () => {
    const next: Record<string, boolean> = { ...collapsed };
    for (const g of visibleGroups) next[g.id] = !allCollapsed;
    setCollapsed(next);
  };

  return (
    <div class="page">
      {/* Header */}
      <div class="page-head">
        <div>
          <h1>{t.navFarm}</h1>
          <p class="page-sub">{t.runningSummary(inGameCount, busyCount, accounts.length)}</p>
        </div>
        <div class="actions-row">
          <button class="btn" onClick={() => onOpenGroupModal({})}>
            <Plus size={15} /> {t.addGroup}
          </button>
          <button
            class="btn btn-primary"
            disabled={!coreFound || accounts.length === 0}
            onClick={() => postHost({ type: 'startAll' })}
          >
            <Play size={14} /> {t.startAll}
          </button>
          <button
            class="btn btn-danger"
            disabled={!anyRunning}
            onClick={() => postHost({ type: 'stopAll' })}
          >
            <Square size={13} /> {t.stopAll}
          </button>
        </div>
      </div>

      {!coreFound && (
        <div class="banner">
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <AlertTriangle size={16} />
            <span>{t.coreMissing}</span>
          </div>
          <button class="btn btn-sm" onClick={() => onGoToPage('settings')}>
            {t.navSettings}
          </button>
        </div>
      )}

      {/* 4 Clickable KPI Filter Tiles */}
      <div class="kpi-strip">
        <button
          class={`kpi-tile ${statusFilter === 'in-game' ? 'is-active' : ''}`}
          onClick={() => setStatusFilter(statusFilter === 'in-game' ? 'all' : 'in-game')}
        >
          <div>
            <span class="kpi-label">{t.filterInGame}</span>
            <strong class="kpi-val" style={{ color: 'var(--good)' }}>{inGameCount}</strong>
          </div>
          <div class="kpi-icon" style={{ background: 'var(--tint-good)', color: 'var(--good)' }}>
            <CheckCircle2 size={18} />
          </div>
        </button>

        <button
          class={`kpi-tile ${statusFilter === 'busy' ? 'is-active' : ''}`}
          onClick={() => setStatusFilter(statusFilter === 'busy' ? 'all' : 'busy')}
        >
          <div>
            <span class="kpi-label">{t.filterBusy}</span>
            <strong class="kpi-val" style={{ color: 'var(--busy)' }}>{busyCount}</strong>
          </div>
          <div class="kpi-icon" style={{ background: 'var(--tint-busy)', color: 'var(--busy)' }}>
            <Loader2 size={18} />
          </div>
        </button>

        <button
          class={`kpi-tile ${statusFilter === 'stopped' ? 'is-active' : ''}`}
          onClick={() => setStatusFilter(statusFilter === 'stopped' ? 'all' : 'stopped')}
        >
          <div>
            <span class="kpi-label">{t.filterStopped}</span>
            <strong class="kpi-val">{stoppedCount}</strong>
          </div>
          <div class="kpi-icon" style={{ background: 'var(--subtle)', color: 'var(--ink-3)' }}>
            <PowerOff size={17} />
          </div>
        </button>

        <button
          class={`kpi-tile ${statusFilter === 'issue' ? 'is-active' : ''}`}
          style={issueCount > 0 ? { borderColor: 'color-mix(in srgb, var(--bad) 50%, var(--line))' } : undefined}
          onClick={() => setStatusFilter(statusFilter === 'issue' ? 'all' : 'issue')}
        >
          <div>
            <span class="kpi-label">{t.filterIssue}</span>
            <strong class="kpi-val" style={{ color: issueCount > 0 ? 'var(--bad)' : 'var(--ink-3)' }}>
              {issueCount}
            </strong>
          </div>
          <div class="kpi-icon" style={{ background: issueCount > 0 ? 'var(--tint-bad)' : 'var(--subtle)', color: issueCount > 0 ? 'var(--bad)' : 'var(--ink-3)' }}>
            <Flag size={17} />
          </div>
        </button>
      </div>

      {/* Folder Quick-Switch Pills */}
      {groups.length > 1 && (
        <div class="folder-pills">
          <button
            class={`pill-tab ${selectedFolder === '__all__' ? 'is-on' : ''}`}
            onClick={() => setSelectedFolder('__all__')}
          >
            {t.filterAll} <span class="pill-cnt">{accounts.length}</span>
          </button>
          {groups.map((grp) => {
            const members = accounts.filter((a) => a.groupId === grp.id);
            const active = members.filter((a) => (live[a.id]?.state ?? 'stopped') === 'in-game').length;
            return (
              <button
                key={grp.id}
                class={`pill-tab ${selectedFolder === grp.id ? 'is-on' : ''}`}
                onClick={() => setSelectedFolder(grp.id)}
              >
                {grp.name}
                <span class="pill-cnt">
                  {active}/{members.length}
                </span>
              </button>
            );
          })}
        </div>
      )}

      {/* Search + Controls Toolbar */}
      <div class="toolbar">
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px', flex: 1, flexWrap: 'wrap' }}>
          <div class="search-wrap">
            <Search size={14} />
            <input
              class="input"
              placeholder={t.searchBot}
              value={query}
              onInput={(e) => setQuery((e.target as HTMLInputElement).value)}
            />
          </div>

          <button
            class={`mini-chip ${settings.antiAfk ? 'is-on' : ''}`}
            onClick={() => onUpdateSettings({ antiAfk: !settings.antiAfk })}
          >
            <ShieldCheck size={13} /> {t.antiAfk} {settings.antiAfk ? 'ON' : 'OFF'}
          </button>
          <button
            class={`mini-chip ${settings.autoRejoin ? 'is-on' : ''}`}
            onClick={() => onUpdateSettings({ autoRejoin: !settings.autoRejoin })}
          >
            <RefreshCw size={13} /> {t.autoRejoin} {settings.autoRejoin ? 'ON' : 'OFF'}
          </button>
          {flaggedAccounts.length > 0 && (
            <button class="btn btn-xs btn-danger" onClick={clearAllFlags}>
              <FlagOff size={12} /> {t.clearAllFlags} ({flaggedAccounts.length})
            </button>
          )}
        </div>

        <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
          {visibleGroups.length > 1 && (
            <button class="btn btn-xs btn-ghost" onClick={toggleCollapseAll}>
              {allCollapsed ? t.expandAll : t.collapseAll}
            </button>
          )}
          <div class="segmented">
            <button
              class={viewMode === 'list' ? 'is-on' : ''}
              onClick={() => onUpdateSettings({ layout: 'list' })}
            >
              <List size={13} /> {t.viewTable}
            </button>
            <button
              class={viewMode === 'cards' ? 'is-on' : ''}
              onClick={() => onUpdateSettings({ layout: 'cards' })}
            >
              <LayoutGrid size={13} /> {t.viewCards}
            </button>
          </div>
        </div>
      </div>

      {/* Empty State */}
      {accounts.length === 0 && (
        <div class="panel" style={{ alignItems: 'center', padding: '40px 20px', textAlign: 'center' }}>
          <Users size={28} style={{ color: 'var(--cobalt)' }} />
          <strong style={{ fontSize: '15px' }}>{t.noAccountsYet}</strong>
          <button class="btn btn-primary" onClick={() => onGoToPage('accounts')}>
            <Plus size={15} /> {t.addAccount}
          </button>
        </div>
      )}

      {/* Groups List */}
      {visibleGroups.map((grp) => {
        const allMembers = accounts.filter((a) => a.groupId === grp.id);
        const members = allMembers.filter(matchesAccount);
        if ((q || statusFilter !== 'all') && members.length === 0) return null;

        const inGameGrp = allMembers.filter((a) => (live[a.id]?.state ?? 'stopped') === 'in-game').length;
        const activeGrp = allMembers.filter((a) => {
          const st = live[a.id]?.state ?? 'stopped';
          return st === 'in-game' || isBusyState(st);
        }).length;
        const isRunnable = grp.folderKind !== 'pool' && grp.folderKind !== 'flagged';
        const isCollapsed = Boolean(collapsed[grp.id]);

        const metaParts: string[] = [];
        if (isRunnable) {
          metaParts.push(grp.placeName || (grp.placeId ? `Place ${grp.placeId}` : 'Chưa đặt Place'));
          if (grp.privateServer) metaParts.push('VIP Server');
          else if (grp.serverMode === 'same') metaParts.push(t.serverSame);
          else if (grp.serverMode === 'emptiest') metaParts.push(t.serverEmptiest);
          if (grp.proxyGroup) metaParts.push(`Proxy: ${grp.proxyGroup}`);
        } else {
          metaParts.push(grp.folderKind === 'pool' ? t.kindPool : t.kindFlagged);
        }

        return (
          <section class="group-box" key={grp.id}>
            <div class={`group-head ${isCollapsed ? 'is-collapsed' : ''}`}>
              <button class="group-title-btn" onClick={() => toggleCollapse(grp.id)}>
                {isCollapsed ? <ChevronRight size={16} style={{ color: 'var(--ink-3)' }} /> : <ChevronDown size={16} style={{ color: 'var(--ink-3)' }} />}
                {grp.placeIconUrl ? (
                  <img class="group-icon" src={grp.placeIconUrl} alt="" />
                ) : (
                  <div class="group-icon">
                    <Gamepad2 size={17} />
                  </div>
                )}
                <div style={{ minWidth: 0 }}>
                  <div class="group-name">
                    <span>{grp.name}</span>
                    <span class={`tag ${inGameGrp === allMembers.length && allMembers.length > 0 ? 'tag-good' : ''}`}>
                      {inGameGrp}/{allMembers.length}
                    </span>
                    {grp.folderKind === 'sdk' && <span class="tag tag-busy">SDK</span>}
                    {grp.folderKind === 'flagged' && <span class="tag tag-bad">FLAGGED</span>}
                    {grp.folderKind === 'pool' && <span class="tag tag-accent">POOL</span>}
                  </div>
                  <div class="group-meta">{metaParts.join(' · ')}</div>
                </div>
              </button>

              <div class="actions-row">
                {isRunnable && (
                  <>
                    <button
                      class="btn btn-xs btn-cobalt"
                      disabled={!coreFound || allMembers.length === 0}
                      onClick={() => postHost({ type: 'startGroup', id: grp.id })}
                    >
                      <Play size={12} /> {t.start}
                    </button>
                    <button
                      class="btn btn-xs"
                      disabled={activeGrp === 0}
                      onClick={() => postHost({ type: 'stopGroup', id: grp.id })}
                    >
                      <Square size={11} /> {t.stop}
                    </button>
                  </>
                )}
                <button
                  class="btn btn-xs btn-ghost btn-icon"
                  title={t.editGroup}
                  onClick={() => onOpenGroupModal(grp)}
                >
                  <Pencil size={13} />
                </button>
                {groups.length > 1 && (
                  <button
                    class="btn btn-xs btn-ghost btn-icon"
                    style={{ color: 'var(--bad)' }}
                    title={t.deleteGroup}
                    onClick={() => postHost({ type: 'deleteGroup', id: grp.id })}
                  >
                    <Trash2 size={13} />
                  </button>
                )}
              </div>
            </div>

            {!isCollapsed && (
              members.length === 0 ? (
                <div style={{ fontSize: '12.5px', color: 'var(--ink-3)', padding: '14px 16px' }}>
                  {t.emptyFolder}
                </div>
              ) : viewMode === 'list' ? (
                <table class="fleet-table">
                  <thead>
                    <tr>
                      <th style={{ width: '240px' }}>{t.colBot}</th>
                      <th style={{ width: '165px' }}>{t.colStatus}</th>
                      <th>{t.colInfo}</th>
                      <th style={{ width: '150px' }}>{t.colResources}</th>
                      <th style={{ width: '160px', textAlign: 'right' }}>{t.colActions}</th>
                    </tr>
                  </thead>
                  <tbody>
                    {members.map((acc) => {
                      const st = live[acc.id] ?? emptyLive(acc.id);
                      const meta = stateMeta(st.state, t);
                      const flag = st.state === 'in-game' ? '' : (acc.flag || st.flag);
                      const display = acc.displayName || acc.username;
                      const showHandle = acc.displayName && acc.displayName.toLowerCase() !== acc.username.toLowerCase();
                      const detail = cleanBotDetail(acc, st);

                      return (
                        <tr key={acc.id} class={st.state === 'error' || flag ? 'row-err' : ''}>
                          <td>
                            <div style={{ display: 'flex', alignItems: 'center', gap: '9px', minWidth: 0 }}>
                              {acc.avatarUrl ? (
                                <img class="avatar" style={{ width: '28px', height: '28px' }} src={acc.avatarUrl} alt="" />
                              ) : (
                                <div class="avatar" style={{ width: '28px', height: '28px', fontSize: '11.5px' }}>
                                  {display.slice(0, 1).toUpperCase()}
                                </div>
                              )}
                              <div style={{ minWidth: 0 }}>
                                <div class={`alt-name ${settings.streamMode ? 'blurred' : ''}`}>{display}</div>
                                {showHandle && (
                                  <div class={`alt-user ${settings.streamMode ? 'blurred' : ''}`}>@{acc.username}</div>
                                )}
                              </div>
                            </div>
                          </td>
                          <td>
                            <div style={{ display: 'flex', alignItems: 'center', gap: '5px', flexWrap: 'wrap' }}>
                              <span class={`tag ${meta.cls}`}>
                                <span class={`dot ${meta.dot}`} /> {meta.label}
                              </span>
                              {flag && (
                                <span class="tag tag-bad" title={acc.flagDetail}>
                                  {flag.toUpperCase()}
                                </span>
                              )}
                            </div>
                          </td>
                          <td style={{ maxWidth: '280px' }}>
                            <div class="alt-msg" title={detail} style={{ color: st.state === 'error' || flag ? 'var(--bad)' : 'var(--ink-2)' }}>
                              {detail}
                            </div>
                          </td>
                          <td class="mono" style={{ fontSize: '12px', color: 'var(--ink-2)' }}>
                            {st.ramMb > 0 ? `${st.ramMb} MB` : '—'}
                            {' · '}
                            {meta.running ? formatUptime(st.uptimeSecs) : '—'}
                          </td>
                          <td style={{ textAlign: 'right' }}>
                            <div class="alt-actions" style={{ justifyContent: 'flex-end' }}>
                              {flag && (
                                <button
                                  class="btn btn-xs btn-danger"
                                  title={t.clearFlag}
                                  onClick={() => postHost({ type: 'updateAccount', id: acc.id, clearFlag: true })}
                                >
                                  <FlagOff size={12} />
                                </button>
                              )}
                              {isRunnable && (!meta.running ? (
                                <button
                                  class="btn btn-xs btn-cobalt"
                                  disabled={!coreFound}
                                  title={t.start}
                                  onClick={() => postHost({ type: 'startAlt', id: acc.id })}
                                >
                                  <Play size={11} />
                                </button>
                              ) : (
                                <>
                                  <button
                                    class="btn btn-xs"
                                    title={t.stop}
                                    onClick={() => postHost({ type: 'stopAlt', id: acc.id })}
                                  >
                                    <Square size={10} />
                                  </button>
                                  <button
                                    class="btn btn-xs"
                                    title={t.rejoin}
                                    onClick={() => postHost({ type: 'rejoinAlt', id: acc.id })}
                                  >
                                    <RotateCw size={11} />
                                  </button>
                                </>
                              ))}
                              <button
                                class="btn btn-xs"
                                title={t.console}
                                onClick={() => onOpenConsole(acc.id)}
                              >
                                <Terminal size={11} />
                              </button>
                            </div>
                          </td>
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              ) : (
                <div class="alt-grid">
                  {members.map((acc) => {
                    const st = live[acc.id] ?? emptyLive(acc.id);
                    const meta = stateMeta(st.state, t);
                    const flag = st.state === 'in-game' ? '' : (acc.flag || st.flag);
                    const display = acc.displayName || acc.username;
                    const showHandle = acc.displayName && acc.displayName.toLowerCase() !== acc.username.toLowerCase();
                    const detail = cleanBotDetail(acc, st);

                    return (
                      <div
                        class={`alt-card ${st.state === 'in-game' ? 'is-ingame' : ''} ${st.state === 'error' || flag ? 'is-error' : ''}`}
                        key={acc.id}
                      >
                        <div class="alt-head">
                          {acc.avatarUrl ? (
                            <img class="avatar" src={acc.avatarUrl} alt="" />
                          ) : (
                            <div class="avatar">{display.slice(0, 1).toUpperCase()}</div>
                          )}
                          <div class="alt-ident">
                            <div class={`alt-name ${settings.streamMode ? 'blurred' : ''}`}>{display}</div>
                            {showHandle && (
                              <div class={`alt-user ${settings.streamMode ? 'blurred' : ''}`}>@{acc.username}</div>
                            )}
                          </div>
                          <span class={`tag ${meta.cls}`}>
                            <span class={`dot ${meta.dot}`} /> {meta.label}
                          </span>
                        </div>

                        <div class="alt-meta-line">
                          <span class="mono">{st.ramMb > 0 ? `${st.ramMb} MB` : '—'}</span>
                          <span style={{ opacity: 0.35 }}>·</span>
                          <span class="mono">{meta.running ? formatUptime(st.uptimeSecs) : '—'}</span>
                          {flag && (
                            <span class="tag tag-bad" style={{ marginLeft: 'auto' }}>
                              {flag.toUpperCase()}
                            </span>
                          )}
                        </div>

                        <div class="alt-msg" title={detail} style={{ color: st.state === 'error' || flag ? 'var(--bad)' : 'var(--ink-3)' }}>
                          {detail}
                        </div>

                        <div class="alt-actions">
                          {isRunnable && (!meta.running ? (
                            <button
                              class="btn btn-xs btn-cobalt"
                              disabled={!coreFound}
                              onClick={() => postHost({ type: 'startAlt', id: acc.id })}
                            >
                              <Play size={11} /> {t.start}
                            </button>
                          ) : (
                            <>
                              <button class="btn btn-xs" onClick={() => postHost({ type: 'stopAlt', id: acc.id })}>
                                <Square size={10} /> {t.stop}
                              </button>
                              <button class="btn btn-xs" title={t.rejoin} onClick={() => postHost({ type: 'rejoinAlt', id: acc.id })}>
                                <RotateCw size={11} />
                              </button>
                            </>
                          ))}
                          <button class="btn btn-xs" onClick={() => onOpenConsole(acc.id)}>
                            <Terminal size={11} /> {t.console}
                          </button>
                          {flag && (
                            <button
                              class="btn btn-xs btn-danger"
                              style={{ marginLeft: 'auto' }}
                              onClick={() => postHost({ type: 'updateAccount', id: acc.id, clearFlag: true })}
                            >
                              {t.clearFlag}
                            </button>
                          )}
                        </div>
                      </div>
                    );
                  })}
                </div>
              )
            )}
          </section>
        );
      })}

      {accounts.length > 0 && visibleGroups.every((g) => accounts.filter((a) => a.groupId === g.id && matchesAccount(a)).length === 0) && (
        <div class="panel" style={{ alignItems: 'center', padding: '28px', color: 'var(--ink-3)' }}>
          {t.noMatchBots}
        </div>
      )}
    </div>
  );
}
