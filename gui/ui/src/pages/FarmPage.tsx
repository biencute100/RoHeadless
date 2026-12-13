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
  Grid2x2,
  ShieldCheck,
  RefreshCw,
  Gamepad2,
  Users,
  Cpu,
  AlertTriangle,
  Zap,
  CheckCircle2,
  Flag,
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

function folderKindTag(kind: GroupItem['folderKind']) {
  switch (kind) {
    case 'sdk':
      return { label: 'SDK', cls: 'tag-busy' };
    case 'pool':
      return { label: 'POOL', cls: 'tag-good' };
    case 'flagged':
      return { label: 'FLAGGED', cls: 'tag-bad' };
    default:
      return { label: 'UNIVERSAL', cls: 'tag-accent' };
  }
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
  let inGameCount = 0;
  let busyCount = 0;
  for (const a of accounts) {
    const st = live[a.id]?.state ?? 'stopped';
    if (st === 'in-game') inGameCount++;
    else if (st === 'starting' || st === 'joining' || st === 'handshaking' || st === 'loading' || st === 'rejoining')
      busyCount++;
  }

  const anyRunning = inGameCount + busyCount > 0;

  return (
    <div class="page">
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
            <Play size={15} /> {t.startAll}
          </button>
          <button
            class="btn btn-danger"
            disabled={!anyRunning}
            onClick={() => postHost({ type: 'stopAll' })}
          >
            <Square size={14} /> {t.stopAll}
          </button>
        </div>
      </div>

      {!coreFound && (
        <div class="banner">
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <AlertTriangle size={17} />
            <span>{t.coreMissing}</span>
          </div>
          <button class="btn btn-sm" onClick={() => onGoToPage('settings')}>
            {t.navSettings}
          </button>
        </div>
      )}

      <div class="toolbar">
        <div style={{ display: 'flex', alignItems: 'center', gap: '10px', flexWrap: 'wrap' }}>
          <button
            class={`mini-chip ${settings.antiAfk ? 'is-on' : ''}`}
            onClick={() => onUpdateSettings({ antiAfk: !settings.antiAfk })}
          >
            <ShieldCheck size={13} /> {t.antiAfk}: {settings.antiAfk ? `ON (${settings.antiAfkSecs}s)` : 'OFF'}
          </button>
          <button
            class={`mini-chip ${settings.autoRejoin ? 'is-on' : ''}`}
            onClick={() => onUpdateSettings({ autoRejoin: !settings.autoRejoin })}
          >
            <RefreshCw size={13} /> {t.autoRejoin}: {settings.autoRejoin ? (settings.maxRejoins === 0 ? '∞' : `${settings.maxRejoins}x`) : 'OFF'}
          </button>
        </div>

        <div class="segmented">
          <button
            class={settings.layout === 'cards' ? 'is-on' : ''}
            onClick={() => onUpdateSettings({ layout: 'cards' })}
            title="Cards"
          >
            <LayoutGrid size={13} /> Cards
          </button>
          <button
            class={settings.layout === 'list' ? 'is-on' : ''}
            onClick={() => onUpdateSettings({ layout: 'list' })}
            title="List"
          >
            <List size={13} /> List
          </button>
          <button
            class={settings.layout === 'compact' ? 'is-on' : ''}
            onClick={() => onUpdateSettings({ layout: 'compact' })}
            title="Compact"
          >
            <Grid2x2 size={13} /> Compact
          </button>
        </div>
      </div>

      {accounts.length === 0 && (
        <div class="panel" style={{ alignItems: 'center', padding: '36px 20px', textAlign: 'center' }}>
          <Users size={30} style={{ color: 'var(--accent)' }} />
          <strong style={{ fontSize: '15px' }}>Ready for headless multi-account farming</strong>
          <span style={{ color: 'var(--ink-3)', maxWidth: '42ch', fontSize: '13px' }}>
            {t.accSub}
          </span>
          <button class="btn btn-primary" onClick={() => onGoToPage('accounts')}>
            <Plus size={15} /> {t.navAccounts}
          </button>
        </div>
      )}

      {groups.map((grp) => {
        const members = accounts.filter((a) => a.groupId === grp.id);
        const activeCount = members.filter((a) => {
          const st = live[a.id]?.state ?? 'stopped';
          return st !== 'stopped' && st !== 'error' && st !== 'disconnected';
        }).length;
        const kindTag = folderKindTag(grp.folderKind);
        const isRunnable = grp.folderKind !== 'pool' && grp.folderKind !== 'flagged';

        return (
          <section class="group-box" key={grp.id}>
            <div class="group-head">
              <div class="group-title-wrap">
                {grp.placeIconUrl ? (
                  <img class="group-icon" src={grp.placeIconUrl} alt="" />
                ) : (
                  <div class="group-icon">
                    <Gamepad2 size={20} />
                  </div>
                )}
                <div style={{ minWidth: 0 }}>
                  <div class="group-name">
                    <span>{grp.name}</span>
                    <span class="tag">{activeCount}/{members.length}</span>
                    <span class={`tag ${kindTag.cls}`}>{kindTag.label}</span>
                    {isRunnable && <span class="tag">{grp.enginePreset.toUpperCase()}</span>}
                    {grp.fpsCap > 0 && isRunnable && <span class="tag">{grp.fpsCap} FPS</span>}
                    {grp.proxyGroup && <span class="tag">Proxy: {grp.proxyGroup}</span>}
                    {grp.maxConcurrent > 0 && <span class="tag">Max {grp.maxConcurrent}</span>}
                    {grp.finishRules?.length > 0 && <span class="tag tag-good">{grp.finishRules.length} rule(s)</span>}
                  </div>
                  <div class="group-meta">
                    {isRunnable ? (
                      <>
                        <span>{grp.placeName || `Place ${grp.placeId}`}</span>
                        <span>·</span>
                        <span style={{ fontFamily: 'var(--font-mono)' }}>ID {grp.placeId || '—'}</span>
                        <span>·</span>
                        <span>
                          {grp.privateServer
                            ? 'VIP Server'
                            : grp.serverMode === 'same'
                              ? t.serverSame
                              : grp.serverMode === 'emptiest'
                                ? t.serverEmptiest
                                : t.serverAny}
                        </span>
                        {grp.folderKind === 'universal' && grp.scriptIds?.length > 0 && (
                          <>
                            <span>·</span>
                            <span>{grp.scriptIds.length} script(s)</span>
                          </>
                        )}
                      </>
                    ) : (
                      <span>
                        {grp.folderKind === 'pool'
                          ? 'Standby spares pool for Auto-Replace'
                          : 'Quarantine folder for flagged accounts'}
                      </span>
                    )}
                  </div>
                </div>
              </div>

              <div class="actions-row">
                {isRunnable && (
                  <>
                    <button
                      class="btn btn-sm btn-primary"
                      disabled={!coreFound || members.length === 0}
                      onClick={() => postHost({ type: 'startGroup', id: grp.id })}
                    >
                      <Play size={13} /> {t.start}
                    </button>
                    <button
                      class="btn btn-sm"
                      disabled={activeCount === 0}
                      onClick={() => postHost({ type: 'stopGroup', id: grp.id })}
                    >
                      <Square size={12} /> {t.stop}
                    </button>
                  </>
                )}
                <button
                  class="btn btn-sm btn-icon"
                  title={t.editGroup}
                  onClick={() => onOpenGroupModal(grp)}
                >
                  <Pencil size={13} />
                </button>
                {groups.length > 1 && (
                  <button
                    class="btn btn-sm btn-icon btn-danger"
                    title={t.deleteGroup}
                    onClick={() => postHost({ type: 'deleteGroup', id: grp.id })}
                  >
                    <Trash2 size={13} />
                  </button>
                )}
              </div>
            </div>

            {members.length === 0 ? (
              <div style={{ fontSize: '12.5px', color: 'var(--ink-3)', padding: '6px 2px' }}>
                No accounts assigned to this folder yet. Assign them in the {t.navAccounts} page.
              </div>
            ) : (
              <div class={`alt-grid layout-${settings.layout}`}>
                {members.map((acc) => {
                  const st = live[acc.id] ?? emptyLive(acc.id);
                  const meta = stateMeta(st.state, t);
                  const name = acc.displayName || acc.username;
                  const statEntries = Object.entries(st.stats ?? {}).slice(0, 3);
                  const flag = acc.flag || st.flag;

                  if (settings.layout === 'list') {
                    return (
                      <div class="alt-row" key={acc.id}>
                        <div style={{ display: 'flex', alignItems: 'center', gap: '9px', minWidth: 0 }}>
                          {acc.avatarUrl ? (
                            <img class="avatar" style={{ width: '30px', height: '30px' }} src={acc.avatarUrl} alt="" />
                          ) : (
                            <div class="avatar" style={{ width: '30px', height: '30px', fontSize: '12px' }}>
                              {name.slice(0, 1).toUpperCase()}
                            </div>
                          )}
                          <div style={{ minWidth: 0 }}>
                            <div class={`alt-name ${settings.streamMode ? 'blurred' : ''}`}>{name}</div>
                            <div class={`alt-user ${settings.streamMode ? 'blurred' : ''}`}>@{acc.username}</div>
                          </div>
                        </div>

                        <div style={{ display: 'flex', gap: '4px', alignItems: 'center', flexWrap: 'wrap' }}>
                          <span class={`tag ${meta.cls}`}>
                            <span class={`dot ${meta.dot}`} /> {meta.label}
                          </span>
                          {flag && <span class="tag tag-bad">{flag.toUpperCase()}</span>}
                        </div>

                        <div style={{ fontFamily: 'var(--font-mono)', fontSize: '12px', color: 'var(--ink-2)', display: 'flex', gap: '12px', flexWrap: 'wrap' }}>
                          <span>{formatUptime(st.uptimeSecs)}</span>
                          <span>{st.ramMb > 0 ? `${st.ramMb} MB` : '—'}</span>
                          <span>{st.playersCount > 0 ? `${st.playersCount} pl` : '—'}</span>
                          {st.statusText && <span style={{ color: 'var(--accent)' }}>{st.statusText}</span>}
                          {statEntries.map(([k, v]) => (
                            <span key={k}>{k}: {String(v)}</span>
                          ))}
                        </div>

                        <div class="alt-actions">
                          {isRunnable && (!meta.running ? (
                            <button class="btn btn-sm btn-primary" disabled={!coreFound} onClick={() => postHost({ type: 'startAlt', id: acc.id })}>
                              <Play size={12} />
                            </button>
                          ) : (
                            <>
                              <button class="btn btn-sm" onClick={() => postHost({ type: 'stopAlt', id: acc.id })}>
                                <Square size={11} />
                              </button>
                              <button class="btn btn-sm" title={t.rejoin} onClick={() => postHost({ type: 'rejoinAlt', id: acc.id })}>
                                <RotateCw size={12} />
                              </button>
                            </>
                          ))}
                          <button class="btn btn-sm" title={t.console} onClick={() => onOpenConsole(acc.id)}>
                            <Terminal size={12} />
                          </button>
                        </div>
                      </div>
                    );
                  }

                  return (
                    <div
                      class={`alt-card ${st.state === 'in-game' ? 'is-ingame' : ''} ${st.state === 'error' || flag ? 'is-error' : ''}`}
                      key={acc.id}
                    >
                      <div class="alt-head">
                        {acc.avatarUrl ? (
                          <img class="avatar" src={acc.avatarUrl} alt="" />
                        ) : (
                          <div class="avatar">{name.slice(0, 1).toUpperCase()}</div>
                        )}
                        <div class="alt-ident">
                          <div class={`alt-name ${settings.streamMode ? 'blurred' : ''}`}>{name}</div>
                          <div class={`alt-user ${settings.streamMode ? 'blurred' : ''}`}>@{acc.username}</div>
                        </div>
                        <div style={{ display: 'flex', flexDirection: 'column', alignItems: 'flex-end', gap: '4px' }}>
                          <span class={`tag ${meta.cls}`}>
                            <span class={`dot ${meta.dot}`} /> {meta.label}
                          </span>
                          {flag && (
                            <span class="tag tag-bad" title={acc.flagDetail}>
                              <Flag size={10} /> {flag.toUpperCase()}
                            </span>
                          )}
                        </div>
                      </div>

                      {settings.layout === 'cards' && (
                        <>
                          <div class="alt-stats">
                            <div class="stat-cell">
                              <span>Uptime</span>
                              <strong>{meta.running ? formatUptime(st.uptimeSecs) : '—'}</strong>
                            </div>
                            <div class="stat-cell">
                              <span>RAM / Lua</span>
                              <strong>
                                {st.ramMb > 0 ? `${st.ramMb}M` : '—'}
                                {st.luaKb > 0 ? ` · ${(st.luaKb / 1024).toFixed(1)}M` : ''}
                              </strong>
                            </div>
                            <div class="stat-cell">
                              <span>Players</span>
                              <strong>{meta.running ? `${st.playersCount} (${st.instances})` : '—'}</strong>
                            </div>
                          </div>

                          {(statEntries.length > 0 || st.boost?.active || st.finished) && (
                            <div style={{ display: 'flex', flexWrap: 'wrap', gap: '5px' }}>
                              {st.finished && (
                                <span class="tag tag-good" title={st.finishReason}>
                                  <CheckCircle2 size={11} /> DONE {st.finishReason ? `· ${st.finishReason}` : ''}
                                </span>
                              )}
                              {st.boost?.active && (
                                <span class="tag tag-accent" title={`Blocked scripts: ${st.boost.scriptsBlocked}, Muted remotes: ${st.boost.remotesMuted}`}>
                                  <Zap size={11} /> Boost −{st.boost.dropped}
                                </span>
                              )}
                              {statEntries.map(([k, v]) => (
                                <span class="tag" key={k} style={{ fontFamily: 'var(--font-mono)' }}>
                                  {k}: {String(v)}
                                </span>
                              ))}
                            </div>
                          )}

                          <div class="alt-msg" title={st.statusText || st.message || st.serverIp}>
                            {st.statusText
                              ? st.statusText
                              : st.state === 'in-game'
                                ? `XYZ (${st.avatarPos[0]}, ${st.avatarPos[1]}, ${st.avatarPos[2]}) · RX ${st.rxDgrams} · RJ ${st.rejoins}`
                                : st.message || (st.lastDisconnectReason ? `Last: ${st.lastDisconnectReason}` : 'Ready')}
                          </div>
                        </>
                      )}

                      <div class="alt-actions">
                        {isRunnable && (!meta.running ? (
                          <button
                            class="btn btn-sm btn-primary"
                            disabled={!coreFound}
                            onClick={() => postHost({ type: 'startAlt', id: acc.id })}
                          >
                            <Play size={12} /> {t.start}
                          </button>
                        ) : (
                          <>
                            <button
                              class="btn btn-sm"
                              onClick={() => postHost({ type: 'stopAlt', id: acc.id })}
                            >
                              <Square size={11} /> {t.stop}
                            </button>
                            <button
                              class="btn btn-sm"
                              title={t.rejoin}
                              onClick={() => postHost({ type: 'rejoinAlt', id: acc.id })}
                            >
                              <RotateCw size={12} />
                            </button>
                          </>
                        ))}
                        <button
                          class="btn btn-sm"
                          onClick={() => onOpenConsole(acc.id)}
                        >
                          <Terminal size={12} /> {t.console}
                        </button>
                        {flag && (
                          <button
                            class="btn btn-sm"
                            onClick={() => postHost({ type: 'updateAccount', id: acc.id, clearFlag: true })}
                          >
                            {t.clearFlag}
                          </button>
                        )}
                        {st.execPort > 0 && (
                          <span style={{ marginLeft: 'auto', fontFamily: 'var(--font-mono)', fontSize: '11px', color: 'var(--ink-3)', display: 'inline-flex', alignItems: 'center', gap: '3px' }}>
                            <Cpu size={11} /> :{st.execPort}
                          </span>
                        )}
                      </div>
                    </div>
                  );
                })}
              </div>
            )}
          </section>
        );
      })}
    </div>
  );
}
