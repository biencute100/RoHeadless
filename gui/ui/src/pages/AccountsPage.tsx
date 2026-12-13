import { useState } from 'preact/hooks';
import { LogIn, FileUp, KeyRound, Trash2, Shield, Flag, Link2, Globe } from 'lucide-preact';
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

export function AccountsPage({ accounts, groups, scripts, proxies, live, streamMode, t }: Props) {
  const [pasteText, setPasteText] = useState('');
  const [targetGroup, setTargetGroup] = useState(groups[0]?.id ?? '');
  const [importing, setImporting] = useState(false);

  const doImport = () => {
    if (!pasteText.trim()) return;
    setImporting(true);
    postHost({ type: 'importCookies', text: pasteText, groupId: targetGroup || null });
    setPasteText('');
    setTimeout(() => setImporting(false), 1200);
  };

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
            onClick={() => postHost({ type: 'loginRoblox', groupId: targetGroup || null })}
          >
            <LogIn size={15} /> {t.loginRoblox}
          </button>
          <button
            class="btn"
            onClick={() => postHost({ type: 'importFile', groupId: targetGroup || null })}
          >
            <FileUp size={15} /> {t.importFile}
          </button>
        </div>
      </div>

      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: '12px', flexWrap: 'wrap' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <KeyRound size={16} style={{ color: 'var(--accent)' }} />
            <strong>{t.pasteCookies}</strong>
          </div>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>{t.group}:</span>
            <select
              class="select"
              style={{ width: '210px', padding: '5px 8px' }}
              value={targetGroup}
              onChange={(e) => setTargetGroup((e.target as HTMLSelectElement).value)}
            >
              {groups.map((g) => (
                <option key={g.id} value={g.id}>
                  {g.name} ({g.folderKind})
                </option>
              ))}
            </select>
          </div>
        </div>
        <p style={{ margin: 0, fontSize: '12.5px', color: 'var(--ink-3)' }}>{t.pasteHint}</p>
        <textarea
          class="textarea"
          rows={3}
          placeholder="user:pass:_|WARNING:-DO-NOT-SHARE-THIS... or user:_|WARNING:... :https://www.roblox.com/share?code=..."
          value={pasteText}
          onInput={(e) => setPasteText((e.target as HTMLTextAreaElement).value)}
        />
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
          <span style={{ fontSize: '11.5px', color: 'var(--ink-3)', display: 'inline-flex', alignItems: 'center', gap: '5px' }}>
            <Shield size={13} /> Encrypted with Windows DPAPI (CurrentUser)
          </span>
          <button class="btn btn-primary" disabled={!pasteText.trim() || importing} onClick={doImport}>
            {t.importBtn}
          </button>
        </div>
      </div>

      <div class="panel" style={{ gap: '10px' }}>
        <strong style={{ fontSize: '14.5px' }}>
          Saved Accounts ({accounts.length})
        </strong>
        {accounts.length === 0 ? (
          <div style={{ color: 'var(--ink-3)', fontSize: '13px', padding: '14px 0' }}>
            No accounts stored yet. Click "{t.loginRoblox}" or paste a cookie above.
          </div>
        ) : (
          accounts.map((acc) => {
            const st = live[acc.id]?.state ?? 'stopped';
            const name = acc.displayName || acc.username;
            return (
              <div
                key={acc.id}
                style={{
                  display: 'flex',
                  flexDirection: 'column',
                  gap: '8px',
                  padding: '10px 12px',
                  borderRadius: 'var(--r-m)',
                  border: acc.flag ? '1px solid color-mix(in srgb, var(--bad) 50%, var(--line))' : '1px solid var(--line)',
                  background: 'var(--panel)',
                }}
              >
                <div
                  style={{
                    display: 'grid',
                    gridTemplateColumns: '1fr 175px 175px auto',
                    alignItems: 'center',
                    gap: '10px',
                  }}
                >
                  <div style={{ display: 'flex', alignItems: 'center', gap: '10px', minWidth: 0 }}>
                    {acc.avatarUrl ? (
                      <img class="avatar" src={acc.avatarUrl} alt="" />
                    ) : (
                      <div class="avatar">{name.slice(0, 1).toUpperCase()}</div>
                    )}
                    <div style={{ minWidth: 0 }}>
                      <div style={{ display: 'flex', alignItems: 'center', gap: '6px' }}>
                        <span class={`alt-name ${streamMode ? 'blurred' : ''}`}>{name}</span>
                        {acc.flag && (
                          <span class="tag tag-bad" title={acc.flagDetail}>
                            <Flag size={10} /> {acc.flag.toUpperCase()}
                          </span>
                        )}
                      </div>
                      <div class={`alt-user ${streamMode ? 'blurred' : ''}`}>
                        @{acc.username} · ID {acc.userId} · {st}
                        {acc.flagDetail ? ` · ${acc.flagDetail}` : ''}
                      </div>
                    </div>
                  </div>

                  <select
                    class="select"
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

                  <select
                    class="select"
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

                  <div style={{ display: 'flex', gap: '6px' }}>
                    {acc.flag && (
                      <button
                        class="btn btn-sm"
                        onClick={() => postHost({ type: 'updateAccount', id: acc.id, clearFlag: true })}
                      >
                        {t.clearFlag}
                      </button>
                    )}
                    <button
                      class="btn btn-sm btn-danger"
                      onClick={() => postHost({ type: 'deleteAccount', id: acc.id })}
                    >
                      <Trash2 size={13} /> {t.remove}
                    </button>
                  </div>
                </div>

                <div style={{ display: 'grid', gridTemplateColumns: '1fr 220px', gap: '10px', alignItems: 'center' }}>
                  <div style={{ display: 'flex', alignItems: 'center', gap: '6px' }}>
                    <Link2 size={13} style={{ color: 'var(--ink-3)', flex: 'none' }} />
                    <input
                      class="input"
                      style={{ padding: '5px 8px', fontSize: '12px' }}
                      placeholder={`${t.privateServer} (optional override)`}
                      value={acc.privateServer ?? ''}
                      onBlur={(e) => {
                        const val = (e.target as HTMLInputElement).value.trim();
                        if (val !== (acc.privateServer ?? '')) {
                          postHost({ type: 'updateAccount', id: acc.id, privateServer: val });
                        }
                      }}
                    />
                  </div>
                  <div style={{ display: 'flex', alignItems: 'center', gap: '6px' }}>
                    <Globe size={13} style={{ color: 'var(--ink-3)', flex: 'none' }} />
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
              </div>
            );
          })
        )}
      </div>
    </div>
  );
}
