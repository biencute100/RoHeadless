import { useEffect, useRef, useState } from 'preact/hooks';
import { X, Trash2, Send, Terminal } from 'lucide-preact';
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
  const [evalCode, setEvalCode] = useState('');
  const endRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    endRef.current?.scrollIntoView({ behavior: 'auto' });
  }, [logs.length]);

  const visible = filter === 'ALL' ? logs : logs.filter((l) => l.level === filter);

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

  return (
    <div class="drawer-backdrop" onClick={onClose}>
      <div class="drawer" onClick={(e) => e.stopPropagation()}>
        <div class="drawer-head">
          <div style={{ display: 'flex', alignItems: 'center', gap: '10px', minWidth: 0 }}>
            <Terminal size={18} />
            <div>
              <div style={{ fontWeight: 700, fontSize: '14.5px' }} class={streamMode ? 'blurred' : ''}>
                {account.displayName || account.username}
              </div>
              <div style={{ fontSize: '11.5px', color: 'var(--ink-3)', fontFamily: 'var(--font-mono)' }}>
                PID {live.pid || '—'} · TCP :{live.execPort || '—'} · {live.serverIp ? `${live.serverIp}:${live.serverPort}` : live.state}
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
            <button
              class="btn btn-sm btn-ghost"
              title="Clear"
              onClick={() => postHost({ type: 'clearConsole', accountId: account.id })}
            >
              <Trash2 size={14} />
            </button>
            <button class="btn btn-sm btn-ghost" onClick={onClose}>
              <X size={16} />
            </button>
          </div>
        </div>

        <div class="drawer-logs selectable">
          {visible.length === 0 && (
            <div style={{ color: 'var(--ink-3)', padding: '24px 0', textAlign: 'center' }}>
              No log lines yet.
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
            class="input"
            style={{ fontFamily: 'var(--font-mono)', fontSize: '12.5px' }}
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
