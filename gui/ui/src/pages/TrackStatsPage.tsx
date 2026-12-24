import { useState } from 'preact/hooks';
import { BarChart3, Package, Search, Activity } from 'lucide-preact';
import { AccountItem, GroupItem, LiveAltState } from '../types';
import { Dict } from '../i18n';

interface Props {
  accounts: AccountItem[];
  groups: GroupItem[];
  live: Record<string, LiveAltState>;
  streamMode: boolean;
  t: Dict;
}

function fmtNum(n: number): string {
  if (!Number.isFinite(n)) return '0';
  if (Math.abs(n) >= 1_000_000) return `${(n / 1_000_000).toFixed(2)}M`;
  if (Math.abs(n) >= 10_000) return `${(n / 1_000).toFixed(1)}K`;
  return Number.isInteger(n) ? n.toLocaleString() : n.toFixed(1);
}

export function TrackStatsPage({ accounts, groups, live, streamMode, t }: Props) {
  const [folderId, setFolderId] = useState('');
  const [query, setQuery] = useState('');

  const q = query.trim().toLowerCase();
  const groupMap = new Map(groups.map((g) => [g.id, g]));

  const filteredAccounts = accounts.filter((a) => {
    if (folderId && a.groupId !== folderId) return false;
    if (!q) return true;
    const st = live[a.id];
    if (a.username.toLowerCase().includes(q) || a.displayName.toLowerCase().includes(q)) return true;
    if (st?.statusText?.toLowerCase().includes(q)) return true;
    if (st?.stats && Object.keys(st.stats).some((k) => k.toLowerCase().includes(q))) return true;
    if (st?.inventory?.some((it) => it.name.toLowerCase().includes(q) || it.rarity.toLowerCase().includes(q))) return true;
    return false;
  });

  const statAgg = new Map<string, { sum: number; max: number; count: number; rateHr: number }>();
  const itemAgg = new Map<
    string,
    { name: string; rarity: string; kind: string; count: number; value: number; holders: Set<string> }
  >();

  for (const acc of filteredAccounts) {
    const st = live[acc.id];
    if (!st) continue;
    if (st.stats) {
      for (const [k, raw] of Object.entries(st.stats)) {
        const num = typeof raw === 'number' ? raw : Number(raw);
        if (!Number.isFinite(num)) continue;
        const cur = statAgg.get(k) ?? { sum: 0, max: -Infinity, count: 0, rateHr: 0 };
        cur.sum += num;
        if (num > cur.max) cur.max = num;
        cur.count += 1;
        cur.rateHr += st.statRatesPerHour?.[k] ?? 0;
        statAgg.set(k, cur);
      }
    }
    if (st.inventory) {
      for (const it of st.inventory) {
        if (q && !it.name.toLowerCase().includes(q) && !it.rarity.toLowerCase().includes(q) && !acc.username.toLowerCase().includes(q)) {
          continue;
        }
        const key = `${it.name}||${it.rarity}||${it.kind}`;
        const cur = itemAgg.get(key) ?? {
          name: it.name,
          rarity: it.rarity,
          kind: it.kind,
          count: 0,
          value: 0,
          holders: new Set<string>(),
        };
        cur.count += it.count || 1;
        cur.value += (it.value || 0) * (it.count || 1);
        cur.holders.add(acc.id);
        itemAgg.set(key, cur);
      }
    }
  }

  const statList = Array.from(statAgg.entries()).sort((a, b) => b[1].sum - a[1].sum);
  const itemList = Array.from(itemAgg.values()).sort((a, b) => b.count - a.count);

  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: '14px' }}>
      <div class="toolbar">
        <div class="search-wrap">
          <Search size={14} />
          <input
            class="input"
            placeholder={t.searchPlaceholder}
            value={query}
            onInput={(e) => setQuery((e.target as HTMLInputElement).value)}
          />
        </div>
        <select
          class="select"
          style={{ width: '200px', height: '32px', padding: '0 8px', fontSize: '12.5px' }}
          value={folderId}
          onChange={(e) => setFolderId((e.target as HTMLSelectElement).value)}
        >
          <option value="">{t.allFolders}</option>
          {groups.map((g) => (
            <option key={g.id} value={g.id}>
              {g.name}
            </option>
          ))}
        </select>
      </div>

      {statList.length > 0 && (
        <div class="panel">
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <BarChart3 size={16} style={{ color: 'var(--cobalt)' }} />
            <strong>Chỉ số tổng hợp ({statList.length})</strong>
          </div>
          <div class="kpi-grid">
            {statList.map(([key, agg]) => (
              <div class="kpi-card" key={key}>
                <span>{key}</span>
                <strong>{fmtNum(agg.sum)}</strong>
                <small>
                  TB {fmtNum(agg.sum / Math.max(1, agg.count))} · Max {fmtNum(agg.max)}
                  {agg.rateHr > 0 ? ` · +${fmtNum(agg.rateHr)}/h` : ''}
                </small>
              </div>
            ))}
          </div>
        </div>
      )}

      {itemList.length > 0 && (
        <div class="panel">
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <Package size={16} style={{ color: 'var(--cobalt)' }} />
            <strong>Kho vật phẩm tổng hợp ({itemList.length})</strong>
          </div>
          <div style={{ overflowX: 'auto' }}>
            <table class="data-table">
              <thead>
                <tr>
                  <th>Vật phẩm</th>
                  <th>Độ hiếm</th>
                  <th>Số lượng</th>
                  <th>Số acc</th>
                </tr>
              </thead>
              <tbody>
                {itemList.map((it) => (
                  <tr key={`${it.name}-${it.rarity}-${it.kind}`}>
                    <td><strong>{it.name}</strong></td>
                    <td>{it.rarity ? <span class="tag tag-accent">{it.rarity}</span> : '—'}</td>
                    <td class="mono" style={{ fontWeight: 700 }}>{fmtNum(it.count)}</td>
                    <td class="mono">{it.holders.size}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>
      )}

      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
          <Activity size={16} style={{ color: 'var(--cobalt)' }} />
          <strong>Dữ liệu từng bot ({filteredAccounts.length})</strong>
        </div>
        {statList.length === 0 && itemList.length === 0 && (
          <div style={{ fontSize: '12.5px', color: 'var(--ink-3)' }}>
            Chưa có script nào gửi dữ liệu qua <code>WService.track()</code> hoặc <code>WService.inventory()</code>.
          </div>
        )}
        <div style={{ overflowX: 'auto' }}>
          <table class="data-table">
            <thead>
              <tr>
                <th>Tài khoản</th>
                <th>Thư mục</th>
                <th>RAM</th>
                <th>Trạng thái</th>
                <th>Chỉ số</th>
              </tr>
            </thead>
            <tbody>
              {filteredAccounts.map((acc) => {
                const st = live[acc.id];
                const grp = acc.groupId ? groupMap.get(acc.groupId) : null;
                const statPairs = st?.stats ? Object.entries(st.stats) : [];
                return (
                  <tr key={acc.id}>
                    <td>
                      <strong class={streamMode ? 'blurred' : ''}>{acc.displayName || acc.username}</strong>
                    </td>
                    <td>{grp?.name ?? '—'}</td>
                    <td class="mono" style={{ fontSize: '12px' }}>
                      {st && st.ramMb > 0 ? `${st.ramMb} MB` : '—'}
                    </td>
                    <td>{st?.statusText || st?.state || 'stopped'}</td>
                    <td>
                      <div style={{ display: 'flex', flexWrap: 'wrap', gap: '4px' }}>
                        {statPairs.slice(0, 4).map(([k, v]) => (
                          <span class="tag mono" key={k}>
                            {k}: {String(v)}
                          </span>
                        ))}
                        {statPairs.length === 0 && <span style={{ color: 'var(--ink-3)' }}>—</span>}
                      </div>
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      </div>
    </div>
  );
}
