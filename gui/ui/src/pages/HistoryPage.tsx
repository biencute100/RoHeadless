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
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.histTitle}</h1>
          <p class="page-sub">{t.histSub}</p>
        </div>
        <div class="actions-row">
          <div class="segmented">
            {['all', 'in-game', 'rejoin', 'disconnect', 'script', 'replace', 'finish', 'error'].map((k) => (
              <button key={k} class={filter === k ? 'is-on' : ''} onClick={() => setFilter(k)}>
                {k}
              </button>
            ))}
          </div>
          <button class="btn btn-sm btn-danger" disabled={history.length === 0} onClick={() => postHost({ type: 'clearHistory' })}>
            <Trash2 size={13} /> {t.clearHistory}
          </button>
        </div>
      </div>

      <div class="form-grid">
        <div class="panel" style={{ padding: '12px 16px', gap: '2px' }}>
          <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>Sessions Entered</span>
          <strong style={{ fontSize: '22px', fontFamily: 'var(--font-mono)', color: 'var(--good)' }}>{totalJoins}</strong>
        </div>
        <div class="panel" style={{ padding: '12px 16px', gap: '2px' }}>
          <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>Auto-Rejoins</span>
          <strong style={{ fontSize: '22px', fontFamily: 'var(--font-mono)', color: 'var(--warn)' }}>{totalRejoins}</strong>
        </div>
        <div class="panel" style={{ padding: '12px 16px', gap: '2px' }}>
          <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>Drops / Errors</span>
          <strong style={{ fontSize: '22px', fontFamily: 'var(--font-mono)', color: 'var(--bad)' }}>{totalErrors}</strong>
        </div>
      </div>

      {rows.length === 0 ? (
        <div class="panel" style={{ color: 'var(--ink-3)', textAlign: 'center', padding: '28px' }}>
          No events recorded yet.
        </div>
      ) : (
        <div class="hist-list">
          {rows.map((h) => (
            <div class="hist-row" key={h.id}>
              <span style={{ fontFamily: 'var(--font-mono)', fontSize: '11.5px', color: 'var(--ink-3)' }}>
                {new Date(h.timestampUtc).toLocaleString()}
              </span>
              <span class={`tag ${kindBadge(h.kind)}`} style={{ justifySelf: 'start' }}>
                {h.kind}
              </span>
              <strong class={streamMode ? 'blurred' : ''} style={{ overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
                {h.accountName}
              </strong>
              <span>{h.message}</span>
              <span style={{ fontFamily: 'var(--font-mono)', fontSize: '11.5px', color: 'var(--ink-3)', textAlign: 'right' }}>
                {h.detail}
              </span>
            </div>
          ))}
        </div>
      )}
    </div>
  );
}
