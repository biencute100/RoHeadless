import { useState } from 'preact/hooks';
import {
  LogIn,
  FileUp,
  KeyRound,
  Trash2,
  Shield,
  Flag,
  FlagOff,
  SlidersHorizontal,
  Search,
  Plus,
  X,
} from 'lucide-preact';
import { AccountItem, GroupItem, LiveAltState, ProxyItem, ScriptItem } from '../types';
import { Dict } from '../i18n';
import { postHost } from '../bridge';

interface Props {
  accounts: AccountItem[];
  groups: GroupItem[];
  scripts: ScriptItem[];
  proxies: ProxyItem[];
  live: Record<string, LiveAltState>;
  streamMode: boolean;
  t: Dict;
}

function accStateLabel(st: string, t: Dict): { label: string; cls: string; dot: string } {
  switch (st) {
    case 'in-game':
      return { label: t.state_in_game, cls: 'tag-good', dot: 'dot-good' };
    case 'starting':
    case 'joining':
    case 'handshaking':
    case 'loading':
      return { label: t.state_joining, cls: 'tag-busy', dot: 'dot-busy' };
    case 'rejoining':
      return { label: t.state_rejoining, cls: 'tag-warn', dot: 'dot-warn' };
    case 'disconnected':
      return { label: t.state_disconnected, cls: 'tag-warn', dot: 'dot-warn' };
    case 'error':
      return { label: t.state_error, cls: 'tag-bad', dot: 'dot-bad' };
    default:
      return { label: t.state_stopped, cls: '', dot: 'dot-idle' };
  }
}

export function AccountsPage({ accounts, groups, scripts, proxies, live, streamMode, t }: Props) {
  const [showImport, setShowImport] = useState(accounts.length === 0);
  const [pasteText, setPasteText] = useState('');
  const [targetGroup, setTargetGroup] = useState(groups[0]?.id ?? '');
  const [importing, setImporting] = useState(false);

  const [query, setQuery] = useState('');
  const [filterGroup, setFilterGroup] = useState('__all__');
  const [onlyFlagged, setOnlyFlagged] = useState(false);
  const [expandedId, setExpandedId] = useState<string | null>(null);

  const doImport = () => {
    if (!pasteText.trim()) return;
    setImporting(true);
    postHost({ type: 'importCookies', text: pasteText, groupId: targetGroup || null });
    setPasteText('');
    setTimeout(() => setImporting(false), 1000);
  };

  const issueAccounts = accounts.filter((a) => {
    const st = live[a.id]?.state ?? 'stopped';
    if (st === 'in-game') return false;
    return Boolean(a.flag || live[a.id]?.flag) || st === 'error' || st === 'disconnected';
  });
  const flaggedAccounts = accounts.filter((a) => (live[a.id]?.state ?? 'stopped') !== 'in-game' && Boolean(a.flag || live[a.id]?.flag));

  const clearAllFlags = () => {
    for (const acc of flaggedAccounts) {
      postHost({ type: 'updateAccount', id: acc.id, clearFlag: true });
    }
  };

  const q = query.trim().toLowerCase();
  const filtered = accounts.filter((acc) => {
    if (filterGroup !== '__all__' && acc.groupId !== filterGroup) return false;
    const st = live[acc.id]?.state ?? 'stopped';
    const isIssue = st !== 'in-game' && (Boolean(acc.flag || live[acc.id]?.flag) || st === 'error' || st === 'disconnected');
    if (onlyFlagged && !isIssue) return false;
    if (q) {
      const hay = `${acc.username} ${acc.displayName} ${acc.userId} ${acc.flag} ${acc.flagDetail}`.toLowerCase();
      if (!hay.includes(q)) return false;
    }
    return true;
  });

  return (
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.accTitle}</h1>
          <p class="page-sub">{t.accSub}</p>
        </div>
        <div class="actions-row">
          <button
            class="btn btn-primary"
            onClick={() => setShowImport((v) => !v)}
          >
            {showImport ? <X size={14} /> : <Plus size={14} />}
            {t.addAccount}
          </button>
          <button
            class="btn"
            onClick={() => postHost({ type: 'loginRoblox', groupId: targetGroup || null })}
          >
            <LogIn size={14} /> {t.loginRoblox}
          </button>
          <button
            class="btn"
            onClick={() => postHost({ type: 'importFile', groupId: targetGroup || null })}
          >
            <FileUp size={14} /> {t.importFile}
          </button>
        </div>
      </div>

      {/* Collapsible Batch Cookie Importer */}
      {showImport && (
        <div class="panel">
          <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: '12px', flexWrap: 'wrap' }}>
            <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
              <KeyRound size={16} style={{ color: 'var(--cobalt)' }} />
              <strong>{t.pasteCookies}</strong>
            </div>
            <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
              <span style={{ fontSize: '12px', color: 'var(--ink-3)', fontWeight: 600 }}>{t.group}:</span>
              <select
                class="select"
                style={{ width: '200px', padding: '5px 8px' }}
                value={targetGroup}
                onChange={(e) => setTargetGroup((e.target as HTMLSelectElement).value)}
              >
                {groups.map((g) => (
                  <option key={g.id} value={g.id}>
                    {g.name}
                  </option>
                ))}
              </select>
            </div>
          </div>
          <p style={{ margin: 0, fontSize: '12.5px', color: 'var(--ink-3)' }}>{t.pasteHint}</p>
          <textarea
            class="textarea"
            rows={3}
            placeholder="user:pass:_|WARNING:-DO-NOT-SHARE-THIS..."
            value={pasteText}
            onInput={(e) => setPasteText((e.target as HTMLTextAreaElement).value)}
          />
          <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', flexWrap: 'wrap', gap: '8px' }}>
            <span style={{ fontSize: '11.5px', color: 'var(--ink-3)', display: 'inline-flex', alignItems: 'center', gap: '5px' }}>
              <Shield size={13} /> Windows DPAPI Local Encryption
            </span>
            <button class="btn btn-primary" disabled={!pasteText.trim() || importing} onClick={doImport}>
              {t.importBtn}
            </button>
          </div>
        </div>
      )}

      {/* Search & Filter Toolbar */}
      <div class="toolbar">
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px', flex: 1, flexWrap: 'wrap' }}>
          <div class="search-wrap">
            <Search size={14} />
            <input
              class="input"
              placeholder={t.searchAccount}
              value={query}
              onInput={(e) => setQuery((e.target as HTMLInputElement).value)}
            />
          </div>
          <select
            class="select"
            style={{ width: '180px', height: '32px', padding: '0 8px', fontSize: '12.5px' }}
            value={filterGroup}
            onChange={(e) => setFilterGroup((e.target as HTMLSelectElement).value)}
          >
            <option value="__all__">{t.allFolders} ({accounts.length})</option>
            {groups.map((g) => (
              <option key={g.id} value={g.id}>
                {g.name}
              </option>
            ))}
          </select>
          <button
            class={`mini-chip ${onlyFlagged ? 'is-on' : ''}`}
            onClick={() => setOnlyFlagged((v) => !v)}
          >
            <Flag size={12} /> {t.filterIssue} ({issueAccounts.length})
          </button>
        </div>

        {flaggedAccounts.length > 0 && (
          <button class="btn btn-xs btn-danger" onClick={clearAllFlags}>
            <FlagOff size={12} /> {t.clearAllFlags} ({flaggedAccounts.length})
          </button>
        )}
      </div>

      {/* Clean Accounts Table */}
      <div class="group-box">
        {filtered.length === 0 ? (
          <div style={{ padding: '28px', textAlign: 'center', color: 'var(--ink-3)', fontSize: '13px' }}>
            {accounts.length === 0 ? t.noAccountsYet : t.noMatchBots}
          </div>
        ) : (
          <table class="fleet-table">
            <thead>
              <tr>
                <th>{t.colBot}</th>
                <th style={{ width: '145px' }}>{t.colStatus}</th>
                <th style={{ width: '200px' }}>{t.colFolder}</th>
                <th style={{ width: '165px', textAlign: 'right' }}>{t.colActions}</th>
              </tr>
            </thead>
            <tbody>
              {filtered.map((acc) => {
                const st = live[acc.id]?.state ?? 'stopped';
                const stMeta = accStateLabel(st, t);
                const flag = st === 'in-game' ? '' : (acc.flag || live[acc.id]?.flag);
                const display = acc.displayName || acc.username;
                const showHandle = acc.displayName && acc.displayName.toLowerCase() !== acc.username.toLowerCase();
                const isExpanded = expandedId === acc.id;
                const hasOverrides = Boolean(acc.scriptOverrideId || acc.privateServer || acc.pinnedProxyId);

                return (
                  <>
                    <tr key={acc.id} class={flag ? 'row-err' : ''}>
                      <td style={{ maxWidth: '420px' }}>
                        <div style={{ display: 'flex', alignItems: 'center', gap: '9px', minWidth: 0 }}>
                          {acc.avatarUrl ? (
                            <img class="avatar" style={{ width: '30px', height: '30px' }} src={acc.avatarUrl} alt="" />
                          ) : (
                            <div class="avatar" style={{ width: '30px', height: '30px', fontSize: '12px' }}>
                              {display.slice(0, 1).toUpperCase()}
                            </div>
                          )}
                          <div style={{ minWidth: 0, flex: 1 }}>
                            <div style={{ display: 'flex', alignItems: 'center', gap: '6px' }}>
                              <span class={`alt-name ${streamMode ? 'blurred' : ''}`}>{display}</span>
                              {hasOverrides && <span class="tag tag-accent">Custom</span>}
                            </div>
                            <div
                              class={`alt-user mono ${streamMode ? 'blurred' : ''}`}
                              title={acc.flagDetail || `@${acc.username} · ID ${acc.userId}`}
                            >
                              {showHandle ? `@${acc.username} · ` : ''}ID {acc.userId}
                              {acc.flagDetail ? ` · ${acc.flagDetail}` : ''}
                            </div>
                          </div>
                        </div>
                      </td>
                      <td>
                        <div style={{ display: 'flex', alignItems: 'center', gap: '5px', flexWrap: 'wrap' }}>
                          <span class={`tag ${stMeta.cls}`}>
                            <span class={`dot ${stMeta.dot}`} />
                            {stMeta.label}
                          </span>
                          {flag && (
                            <span class="tag tag-bad" title={acc.flagDetail}>
                              {flag.toUpperCase()}
                            </span>
                          )}
                        </div>
                      </td>
                      <td>
                        <select
                          class="select"
                          style={{ padding: '4px 8px', fontSize: '12.5px' }}
                          value={acc.groupId ?? ''}
                          onChange={(e) =>
                            postHost({
                              type: 'updateAccount',
                              id: acc.id,
                              groupId: (e.target as HTMLSelectElement).value,
                            })
                          }
                        >
                          {groups.map((g) => (
                            <option key={g.id} value={g.id}>
                              {g.name}
                            </option>
                          ))}
                        </select>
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
                          <button
                            class={`btn btn-xs ${isExpanded ? 'btn-cobalt' : ''}`}
                            title={t.advancedOverrides}
                            onClick={() => setExpandedId(isExpanded ? null : acc.id)}
                          >
                            <SlidersHorizontal size={12} />
                          </button>
                          <button
                            class="btn btn-xs btn-danger"
                            title={t.remove}
                            onClick={() => postHost({ type: 'deleteAccount', id: acc.id })}
                          >
                            <Trash2 size={12} />
                          </button>
                        </div>
                      </td>
                    </tr>

                    {isExpanded && (
                      <tr key={`${acc.id}-ovr`}>
                        <td colSpan={4} style={{ padding: 0 }}>
                          <div class="override-box">
                            <div class="field">
                              <label>{t.autoScript}</label>
                              <select
                                class="select"
                                style={{ padding: '5px 8px', fontSize: '12px' }}
                                value={acc.scriptOverrideId ?? ''}
                                onChange={(e) =>
                                  postHost({
                                    type: 'updateAccount',
                                    id: acc.id,
                                    scriptOverrideId: (e.target as HTMLSelectElement).value,
                                  })
                                }
                              >
                                <option value="">{t.useGroupDefault}</option>
                                {scripts.map((s) => (
                                  <option key={s.id} value={s.id}>
                                    {s.name}
                                  </option>
                                ))}
                              </select>
                            </div>

                            <div class="field">
                              <label>{t.privateServer}</label>
                              <input
                                class="input"
                                style={{ padding: '5px 8px', fontSize: '12px' }}
                                placeholder="https://www.roblox.com/share?code=..."
                                value={acc.privateServer ?? ''}
                                onBlur={(e) => {
                                  const val = (e.target as HTMLInputElement).value.trim();
                                  if (val !== (acc.privateServer ?? '')) {
                                    postHost({ type: 'updateAccount', id: acc.id, privateServer: val });
                                  }
                                }}
                              />
                            </div>

                            <div class="field">
                              <label>{t.pinnedProxy}</label>
                              <select
                                class="select"
                                style={{ padding: '5px 8px', fontSize: '12px' }}
                                value={acc.pinnedProxyId ?? ''}
                                onChange={(e) =>
                                  postHost({
                                    type: 'updateAccount',
                                    id: acc.id,
                                    pinnedProxyId: (e.target as HTMLSelectElement).value,
                                  })
                                }
                              >
                                <option value="">{t.proxyAuto}</option>
                                {proxies.map((p) => (
                                  <option key={p.id} value={p.id}>
                                    [{p.group}] {p.url.replace(/\/\/[^@]+@/, '//***@')}
                                  </option>
                                ))}
                              </select>
                            </div>
                          </div>
                        </td>
                      </tr>
                    )}
                  </>
                );
              })}
            </tbody>
          </table>
        )}
      </div>
    </div>
  );
}
