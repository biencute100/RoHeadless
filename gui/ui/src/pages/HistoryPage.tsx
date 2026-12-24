import { useState } from 'preact/hooks';
import { Trash2 } from 'lucide-preact';
import { HistoryItem } from '../types';
import { Dict } from '../i18n';
import { postHost } from '../bridge';

interface Props {
  history: HistoryItem[];
  streamMode: boolean;
  t: Dict;
}

function kindBadge(kind: HistoryItem['kind']) {
  switch (kind) {
    case 'in-game':
      return 'tag-good';
    case 'rejoin':
      return 'tag-warn';
    case 'disconnect':
    case 'error':
      return 'tag-bad';
    case 'script':
    case 'finish':
      return 'tag-accent';
    case 'replace':
    case 'webhook':
      return 'tag-warn';
    default:
      return 'tag-busy';
  }
}

export function HistoryPage({ history, streamMode, t }: Props) {
  const [filter, setFilter] = useState<string>('all');
  const rows = filter === 'all' ? history : history.filter((h) => h.kind === filter);

  const totalJoins = history.filter((h) => h.kind === 'in-game').length;
  const totalRejoins = history.filter((h) => h.kind === 'rejoin').length;
  const totalErrors = history.filter((h) => h.kind === 'error' || h.kind === 'disconnect').length;

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: '14px' }}>
      <div class="toolbar">
        <div class="segmented">
          {['all', 'in-game', 'rejoin', 'disconnect', 'script', 'error'].map((k) => (
            <button key={k} class={filter === k ? 'is-on' : ''} onClick={() => setFilter(k)}>
              {k === 'all' ? t.filterAll : k}
            </button>
          ))}
        </div>
        <div style={{ display: 'flex', alignItems: 'center', gap: '12px' }}>
          <span class="mono" style={{ fontSize: '12px', color: 'var(--ink-3)' }}>
            Vào game: <strong style={{ color: 'var(--good)' }}>{totalJoins}</strong> · Rejoin:{' '}
            <strong style={{ color: 'var(--warn)' }}>{totalRejoins}</strong> · Lỗi:{' '}
            <strong style={{ color: 'var(--bad)' }}>{totalErrors}</strong>
          </span>
          <button
            class="btn btn-xs btn-danger"
            disabled={history.length === 0}
            onClick={() => postHost({ type: 'clearHistory' })}
          >
            <Trash2 size={12} /> {t.clearHistory}
          </button>
        </div>
      </div>

      {rows.length === 0 ? (
        <div class="panel" style={{ color: 'var(--ink-3)', textAlign: 'center', padding: '28px' }}>
          Chưa có lịch sử hoạt động.
        </div>
      ) : (
        <div class="hist-list">
          {rows.map((h) => (
            <div class="hist-row" key={h.id}>
              <span class="mono" style={{ fontSize: '11.5px', color: 'var(--ink-3)' }}>
                {new Date(h.timestampUtc).toLocaleString()}
              </span>
              <span class={`tag ${kindBadge(h.kind)}`} style={{ justifySelf: 'start' }}>
                {h.kind}
              </span>
              <strong class={streamMode ? 'blurred' : ''} style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
                {h.accountName}
              </strong>
              <span>{h.message}</span>
              <span class="mono" style={{ fontSize: '11.5px', color: 'var(--ink-3)', textAlign: 'right' }}>
                {h.detail}
              </span>
            </div>
          ))}
        </div>
      )}
    </div>
  );
}
