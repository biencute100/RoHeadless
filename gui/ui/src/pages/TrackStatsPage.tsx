import { useState } from 'preact/hooks';
import { BarChart3, Package, Search, Zap, Activity } from 'lucide-preact';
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
    if (
      st?.inventory?.some(
        (it) =>
          it.name.toLowerCase().includes(q) ||
          it.rarity.toLowerCase().includes(q) ||
          it.kind.toLowerCase().includes(q),
      )
    )
      return true;
    return false;
  });

  // Aggregate numeric stats
  const statAgg = new Map<string, { sum: number; max: number; count: number; rateHr: number }>();
  const itemAgg = new Map<
    string,
    { name: string; rarity: string; kind: string; count: number; value: number; holders: Set<string> }
  >();

  let activeBoostCount = 0;
  let totalDroppedNodes = 0;

  for (const acc of filteredAccounts) {
    const st = live[acc.id];
    if (!st) continue;
    if (st.boost?.active) {
      activeBoostCount++;
      totalDroppedNodes += st.boost.dropped || 0;
    }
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
        if (
          q &&
          !it.name.toLowerCase().includes(q) &&
          !it.rarity.toLowerCase().includes(q) &&
          !it.kind.toLowerCase().includes(q) &&
          !acc.username.toLowerCase().includes(q)
        ) {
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
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.statsTitle}</h1>
          <p class="page-sub">{t.statsSub}</p>
        </div>
        <div class="actions-row">
          <select
            class="select"
            style={{ width: '210px', padding: '6px 10px' }}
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
          <div style={{ position: 'relative', width: '240px' }}>
            <Search
              size={14}
              style={{
                position: 'absolute',
                left: '10px',
                top: '50%',
                transform: 'translateY(-50%)',
                color: 'var(--ink-3)',
              }}
            />
            <input
              class="input"
              style={{ paddingLeft: '30px', paddingTop: '6px', paddingBottom: '6px' }}
              placeholder={t.searchPlaceholder}
              value={query}
              onInput={(e) => setQuery((e.target as HTMLInputElement).value)}
            />
          </div>
        </div>
      </div>

      {/* Aggregated Stat KPI Cards */}
      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <BarChart3 size={16} style={{ color: 'var(--accent)' }} />
            <strong>Aggregated Tracked Stats ({statList.length})</strong>
          </div>
          {activeBoostCount > 0 && (
            <span class="tag tag-accent">
              <Zap size={11} /> Ultra Boost active on {activeBoostCount} acc · −{totalDroppedNodes.toLocaleString()} nodes
            </span>
          )}
        </div>

        {statList.length === 0 ? (
          <div style={{ color: 'var(--ink-3)', fontSize: '12.5px' }}>
            No numeric stats reported yet. Call <code>WService.track("gems", 1200)</code> in Universal mode or{' '}
            <code>api.set_stat("gems", 1200)</code> in SDK mode.
          </div>
        ) : (
          <div class="kpi-grid">
            {statList.map(([key, agg]) => (
              <div class="kpi-card" key={key}>
                <span>{key}</span>
                <strong>{fmtNum(agg.sum)}</strong>
                <small>
                  avg {fmtNum(agg.sum / Math.max(1, agg.count))} · max {fmtNum(agg.max)}
                  {agg.rateHr > 0 ? ` · +${fmtNum(agg.rateHr)}/hr` : ''}
                </small>
              </div>
            ))}
          </div>
        )}
      </div>

      {/* Aggregated Inventory */}
      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
          <Package size={16} style={{ color: 'var(--accent)' }} />
          <strong>Aggregated Inventory ({itemList.length})</strong>
        </div>

        {itemList.length === 0 ? (
          <div style={{ color: 'var(--ink-3)', fontSize: '12.5px' }}>
            No inventory items reported yet. Call <code>WService.inventory(&#123;&#123; name="Huge Cat", rarity="Secret", count=1 &#125;&#125;)</code> or{' '}
            <code>api.report_item(...)</code>.
          </div>
        ) : (
          <div style={{ overflowX: 'auto' }}>
            <table class="data-table">
              <thead>
                <tr>
                  <th>Item</th>
                  <th>Rarity</th>
                  <th>Kind</th>
                  <th>Total Qty</th>
                  <th>Accounts</th>
                  <th>Total Value</th>
                </tr>
              </thead>
              <tbody>
                {itemList.map((it) => (
                  <tr key={`${it.name}-${it.rarity}-${it.kind}`}>
                    <td><strong>{it.name}</strong></td>
                    <td>{it.rarity ? <span class="tag tag-accent">{it.rarity}</span> : '—'}</td>
                    <td style={{ color: 'var(--ink-3)' }}>{it.kind || '—'}</td>
                    <td style={{ fontFamily: 'var(--font-mono)', fontWeight: 700 }}>{fmtNum(it.count)}</td>
                    <td style={{ fontFamily: 'var(--font-mono)' }}>{it.holders.size}</td>
                    <td style={{ fontFamily: 'var(--font-mono)' }}>{it.value > 0 ? fmtNum(it.value) : '—'}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>

      {/* Per-Account Live Telemetry */}
      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
          <Activity size={16} style={{ color: 'var(--accent)' }} />
          <strong>Per-Account Telemetry ({filteredAccounts.length})</strong>
        </div>

        <div style={{ overflowX: 'auto' }}>
          <table class="data-table">
            <thead>
              <tr>
                <th>Account</th>
                <th>Folder</th>
                <th>Mode / FPS</th>
                <th>RAM / Lua</th>
                <th>Boost</th>
                <th>Status</th>
                <th>Stats & Items</th>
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
                      <div class={`alt-user ${streamMode ? 'blurred' : ''}`}>@{acc.username}</div>
                    </td>
                    <td>{grp?.name ?? '—'}</td>
                    <td style={{ fontFamily: 'var(--font-mono)', fontSize: '12px' }}>
                      <span class="tag">{(st?.mode || grp?.folderKind || 'universal').toUpperCase()}</span>{' '}
                      {st?.fpsCap ? `${st.fpsCap}fps` : ''}
                    </td>
                    <td style={{ fontFamily: 'var(--font-mono)', fontSize: '12px' }}>
                      {st && st.ramMb > 0 ? `${st.ramMb}M` : '—'}
                      {st && st.luaKb > 0 ? ` / ${(st.luaKb / 1024).toFixed(1)}M` : ''}
                    </td>
                    <td style={{ fontFamily: 'var(--font-mono)', fontSize: '12px' }}>
                      {st?.boost?.active ? `−${st.boost.dropped}` : '—'}
                    </td>
                    <td style={{ maxWidth: '200px', overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
                      {st?.finished ? (
                        <span class="tag tag-good">DONE {st.finishReason}</span>
                      ) : (
                        st?.statusText || st?.state || 'stopped'
                      )}
                    </td>
                    <td>
                      <div style={{ display: 'flex', flexWrap: 'wrap', gap: '4px' }}>
                        {statPairs.slice(0, 4).map(([k, v]) => (
                          <span class="tag" key={k} style={{ fontFamily: 'var(--font-mono)' }}>
                            {k}: {String(v)}
                          </span>
                        ))}
                        {(st?.inventory?.length ?? 0) > 0 && (
                          <span class="tag tag-accent">{st!.inventory.length} item(s)</span>
                        )}
                        {statPairs.length === 0 && !(st?.inventory?.length ?? 0) && (
                          <span style={{ color: 'var(--ink-3)' }}>—</span>
                        )}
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
