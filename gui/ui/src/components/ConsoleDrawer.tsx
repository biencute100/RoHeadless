import { useEffect, useRef, useState } from 'preact/hooks';
import { X, Trash2, Send, Terminal, Copy, Check } from 'lucide-preact';
import { AccountItem, LiveAltState, LogEntry } from '../types';
import { Dict } from '../i18n';
import { postHost } from '../bridge';

interface Props {
  account: AccountItem;
  live: LiveAltState;
  logs: LogEntry[];
  t: Dict;
  streamMode: boolean;
  onClose: () => void;
}

export function ConsoleDrawer({ account, live, logs, t, streamMode, onClose }: Props) {
  const [filter, setFilter] = useState<'ALL' | 'NET' | 'LUA' | 'SYS' | 'ERR'>('ALL');
  const [search, setSearch] = useState('');
  const [evalCode, setEvalCode] = useState('');
  const [copied, setCopied] = useState(false);
  const endRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    endRef.current?.scrollIntoView({ behavior: 'auto' });
  }, [logs.length]);

  const q = search.trim().toLowerCase();
  const visible = logs.filter((l) => {
    if (filter !== 'ALL' && l.level !== filter) return false;
    if (q && !l.text.toLowerCase().includes(q)) return false;
    return true;
  });

  const sendEval = () => {
    const code = evalCode.trim();
    if (!code) return;
    postHost({
      type: 'pushScript',
      targetType: 'alt',
      targetId: account.id,
      label: 'Console Eval',
      code,
    });
    setEvalCode('');
  };

  const copyLogs = () => {
    const text = visible.map((l) => `[${l.ts}] [${l.level}] ${l.text}`).join('\n');
    navigator.clipboard?.writeText(text).catch(() => {});
    setCopied(true);
    setTimeout(() => setCopied(false), 1500);
  };

  return (
    <div class="drawer-backdrop" onClick={onClose}>
      <div class="drawer" onClick={(e) => e.stopPropagation()}>
        <div class="drawer-head">
          <div style={{ display: 'flex', alignItems: 'center', gap: '10px', minWidth: 0 }}>
            <Terminal size={17} style={{ color: '#facc15', flex: 'none' }} />
            <div style={{ minWidth: 0 }}>
              <div style={{ fontWeight: 700, fontSize: '14.5px', color: '#f8fafc' }} class={streamMode ? 'blurred' : ''}>
                {account.displayName || account.username}
              </div>
              <div class="mono" style={{ fontSize: '11.5px', color: '#94a3b8' }}>
                PID {live.pid || '—'} · {live.ramMb > 0 ? `${live.ramMb} MB · ` : ''}{live.state}
              </div>
            </div>
          </div>
          <div style={{ display: 'flex', alignItems: 'center', gap: '6px' }}>
            <div class="segmented">
              {(['ALL', 'LUA', 'NET', 'SYS', 'ERR'] as const).map((lv) => (
                <button key={lv} class={filter === lv ? 'is-on' : ''} onClick={() => setFilter(lv)}>
                  {lv}
                </button>
              ))}
            </div>
            <button class="btn btn-xs btn-ghost" title={t.copyKey} onClick={copyLogs}>
              {copied ? <Check size={13} style={{ color: '#4ade80' }} /> : <Copy size={13} />}
            </button>
            <button
              class="btn btn-xs btn-ghost"
              title="Clear"
              onClick={() => postHost({ type: 'clearConsole', accountId: account.id })}
            >
              <Trash2 size={13} />
            </button>
            <button class="btn btn-xs btn-ghost" onClick={onClose}>
              <X size={15} />
            </button>
          </div>
        </div>

        <div style={{ padding: '8px 14px', borderBottom: '1px solid #1e2f52', background: '#0b1120' }}>
          <input
            class="input"
            style={{ background: '#070c17', borderColor: '#233457', color: '#f1f5f9', padding: '5px 10px', fontSize: '12px' }}
            placeholder="Lọc log..."
            value={search}
            onInput={(e) => setSearch((e.target as HTMLInputElement).value)}
          />
        </div>

        <div class="drawer-logs selectable">
          {visible.length === 0 && (
            <div style={{ color: '#64748b', padding: '24px 0', textAlign: 'center' }}>
              Chưa có dòng log nào.
            </div>
          )}
          {visible.map((l, idx) => (
            <div class="log-line" key={idx}>
              <span class="log-ts">{l.ts}</span>
              <span class={`log-lvl log-lvl-${l.level}`}>{l.level}</span>
              <span class="log-text">{l.text}</span>
            </div>
          ))}
          <div ref={endRef} />
        </div>

        <div class="drawer-eval">
          <input
            class="input mono"
            style={{ fontSize: '12.5px' }}
            placeholder={t.evalPlaceholder}
            value={evalCode}
            disabled={live.execPort <= 0}
            onInput={(e) => setEvalCode((e.target as HTMLInputElement).value)}
            onKeyDown={(e) => {
              if (e.key === 'Enter') sendEval();
            }}
          />
          <button
            class="btn btn-primary"
            disabled={live.execPort <= 0 || !evalCode.trim()}
            onClick={sendEval}
          >
            <Send size={14} />
          </button>
        </div>
      </div>
    </div>
  );
}
