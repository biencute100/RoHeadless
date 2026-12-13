import { useState } from 'preact/hooks';
import {
  Globe,
  Webhook,
  Server,
  Trash2,
  Plus,
  Send,
  KeyRound,
  Copy,
  RefreshCw,
  Eye,
  EyeOff,
  Save,
} from 'lucide-preact';
import { AppSettings, ProxyItem, WebhookItem } from '../types';
import { Dict } from '../i18n';
import { postHost } from '../bridge';

interface Props {
  proxies: ProxyItem[];
  webhooks: WebhookItem[];
  settings: AppSettings;
  apiRunning: boolean;
  apiPort: number;
  t: Dict;
  onUpdateSettings: (patch: Partial<AppSettings>) => void;
}

const ALL_WEBHOOK_EVENTS = [
  'account.banned',
  'account.dead',
  'account.captcha',
  'account.kicked',
  'account.replaced',
  'account.output',
  'item.found',
  'pool.empty',
] as const;

export function AutomationPage({
  proxies,
  webhooks,
  settings,
  apiRunning,
  apiPort,
  t,
  onUpdateSettings,
}: Props) {
  // Proxies
  const [proxyGroup, setProxyGroup] = useState('default');
  const [proxyBulk, setProxyBulk] = useState('');

  // Webhooks
  const [whId, setWhId] = useState('');
  const [whName, setWhName] = useState('Discord Alerts');
  const [whUrl, setWhUrl] = useState('');
  const [whSecret, setWhSecret] = useState('');
  const [whEnabled, setWhEnabled] = useState(true);
  const [whEvents, setWhEvents] = useState<string[]>([
    'account.banned',
    'account.dead',
    'account.replaced',
    'account.output',
    'item.found',
    'pool.empty',
  ]);

  // Local API
  const [portInput, setPortInput] = useState(settings.localApiPort || 21900);
  const [showKey, setShowKey] = useState(false);

  const importProxies = () => {
    if (!proxyBulk.trim()) return;
    postHost({ type: 'importProxies', group: proxyGroup.trim() || 'default', text: proxyBulk });
    setProxyBulk('');
  };

  const toggleWhEvent = (ev: string) => {
    setWhEvents((prev) => (prev.includes(ev) ? prev.filter((x) => x !== ev) : [...prev, ev]));
  };

  const editWebhook = (w: WebhookItem) => {
    setWhId(w.id);
    setWhName(w.name);
    setWhUrl(w.url);
    setWhSecret(w.secret);
    setWhEnabled(w.enabled);
    setWhEvents(w.events?.length ? [...w.events] : []);
  };

  const resetWebhookForm = () => {
    setWhId('');
    setWhName('Discord Alerts');
    setWhUrl('');
    setWhSecret('');
    setWhEnabled(true);
    setWhEvents(['account.banned', 'account.dead', 'account.replaced', 'account.output', 'item.found', 'pool.empty']);
  };

  const saveWebhook = () => {
    if (!whUrl.trim()) return;
    postHost({
      type: 'saveWebhook',
      webhook: {
        id: whId,
        name: whName.trim() || 'Webhook',
        url: whUrl.trim(),
        secret: whSecret.trim(),
        enabled: whEnabled,
        events: whEvents,
      },
    });
    resetWebhookForm();
  };

  const copyApiKey = () => {
    if (!settings.localApiKey) return;
    navigator.clipboard?.writeText(settings.localApiKey).catch(() => {});
  };

  const activePort = apiPort || settings.localApiPort || 21900;

  return (
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.autoTitle}</h1>
          <p class="page-sub">{t.autoSub}</p>
        </div>
      </div>

      {/* Section 1: Proxy Groups */}
      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
          <Globe size={16} style={{ color: 'var(--accent)' }} />
          <strong>{t.proxyGroups} ({proxies.length})</strong>
        </div>
        <div class="form-grid">
          <div class="field">
            <label>Proxy Group Name</label>
            <input
              class="input"
              placeholder="default / residential-us / datacenter"
              value={proxyGroup}
              onInput={(e) => setProxyGroup((e.target as HTMLInputElement).value)}
            />
          </div>
          <div class="field" style={{ gridColumn: 'span 2' }}>
            <label>Bulk Import (one per line: http://user:pass@host:port, socks5://..., or host:port:user:pass)</label>
            <div style={{ display: 'flex', gap: '8px' }}>
              <textarea
                class="textarea"
                rows={2}
                placeholder="http://user:pass@1.2.3.4:8080&#10;1.2.3.4:8080:user:pass"
                value={proxyBulk}
                onInput={(e) => setProxyBulk((e.target as HTMLTextAreaElement).value)}
              />
              <button class="btn btn-primary" disabled={!proxyBulk.trim()} onClick={importProxies}>
                <Plus size={14} /> {t.importProxiesBtn}
              </button>
            </div>
          </div>
        </div>

        {proxies.length > 0 && (
          <div style={{ overflowX: 'auto' }}>
            <table class="data-table">
              <thead>
                <tr>
                  <th>Group</th>
                  <th>Endpoint</th>
                  <th>Enabled</th>
                  <th></th>
                </tr>
              </thead>
              <tbody>
                {proxies.map((p) => (
                  <tr key={p.id}>
                    <td><span class="tag tag-accent">{p.group}</span></td>
                    <td style={{ fontFamily: 'var(--font-mono)', fontSize: '12px' }}>
                      {p.url.replace(/\/\/([^:@]+):([^@]+)@/, '//$1:***@')}
                    </td>
                    <td>
                      <button
                        class="toggle"
                        role="switch"
                        aria-checked={p.enabled}
                        onClick={() => postHost({ type: 'toggleProxy', id: p.id })}
                      />
                    </td>
                    <td style={{ textAlign: 'right' }}>
                      <button
                        class="btn btn-sm btn-danger"
                        onClick={() => postHost({ type: 'deleteProxy', id: p.id })}
                      >
                        <Trash2 size={12} />
                      </button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>

      {/* Section 2: Webhooks */}
      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <Webhook size={16} style={{ color: 'var(--accent)' }} />
            <strong>{t.webhooksTitle} ({webhooks.length})</strong>
          </div>
          {whId && (
            <button class="btn btn-sm" onClick={resetWebhookForm}>
              New Webhook
            </button>
          )}
        </div>

        <div class="form-grid">
          <div class="field">
            <label>Name</label>
            <input class="input" value={whName} onInput={(e) => setWhName((e.target as HTMLInputElement).value)} />
          </div>
          <div class="field">
            <label>Webhook URL (Discord or custom HTTP endpoint)</label>
            <input
              class="input"
              placeholder="https://discord.com/api/webhooks/..."
              value={whUrl}
              onInput={(e) => setWhUrl((e.target as HTMLInputElement).value)}
            />
          </div>
          <div class="field">
            <label>HMAC Secret (optional — sends WService-Signature header)</label>
            <input
              class="input"
              type="password"
              placeholder="whsec_..."
              value={whSecret}
              onInput={(e) => setWhSecret((e.target as HTMLInputElement).value)}
            />
          </div>
        </div>

        <div class="field">
          <label>Subscribed Events</label>
          <div class="check-list">
            {ALL_WEBHOOK_EVENTS.map((ev) => {
              const on = whEvents.includes(ev);
              return (
                <button
                  type="button"
                  key={ev}
                  class={`check-chip ${on ? 'is-on' : ''}`}
                  onClick={() => toggleWhEvent(ev)}
                >
                  {on ? '✓' : '+'} {ev}
                </button>
              );
            })}
          </div>
        </div>

        <div style={{ display: 'flex', justifyContent: 'flex-end', gap: '8px' }}>
          <button class="btn btn-primary" disabled={!whUrl.trim()} onClick={saveWebhook}>
            <Save size={14} /> {whId ? t.save : t.addWebhook}
          </button>
        </div>

        {webhooks.length > 0 && (
          <div style={{ display: 'flex', flexDirection: 'column', gap: '8px', marginTop: '4px' }}>
            {webhooks.map((w) => (
              <div
                key={w.id}
                style={{
                  display: 'flex',
                  alignItems: 'center',
                  justifyContent: 'space-between',
                  gap: '10px',
                  padding: '10px 12px',
                  borderRadius: 'var(--r-m)',
                  border: '1px solid var(--line)',
                  background: 'var(--panel)',
                  flexWrap: 'wrap',
                }}
              >
                <div style={{ minWidth: 0 }}>
                  <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
                    <strong>{w.name}</strong>
                    <span class={`tag ${w.enabled ? 'tag-good' : ''}`}>{w.enabled ? 'ON' : 'OFF'}</span>
                    {w.lastStatus && <span class="tag">{w.lastStatus}</span>}
                  </div>
                  <div style={{ fontSize: '12px', color: 'var(--ink-3)', fontFamily: 'var(--font-mono)' }}>
                    {w.url.slice(0, 64)}{w.url.length > 64 ? '…' : ''} · {w.events?.length ?? 0} event(s)
                  </div>
                </div>
                <div class="actions-row">
                  <button class="btn btn-sm" onClick={() => postHost({ type: 'testWebhook', id: w.id })}>
                    <Send size={12} /> {t.testWebhook}
                  </button>
                  <button class="btn btn-sm" onClick={() => editWebhook(w)}>
                    Edit
                  </button>
                  <button class="btn btn-sm btn-danger" onClick={() => postHost({ type: 'deleteWebhook', id: w.id })}>
                    <Trash2 size={12} />
                  </button>
                </div>
              </div>
            ))}
          </div>
        )}
      </div>

      {/* Section 3: Local REST API & SSE */}
      <div class="panel">
        <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
            <Server size={16} style={{ color: 'var(--accent)' }} />
            <strong>{t.localApiTitle}</strong>
          </div>
          <span class={`tag ${apiRunning ? 'tag-good' : 'tag-bad'}`}>
            <span class={`dot ${apiRunning ? 'dot-good' : 'dot-bad'}`} />
            {apiRunning ? `ONLINE http://127.0.0.1:${activePort}` : 'STOPPED'}
          </span>
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Enable Local REST API & SSE Stream</strong>
            <span>Binds strictly to loopback 127.0.0.1 with Bearer API key authentication.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.localApiEnabled}
            onClick={() => onUpdateSettings({ localApiEnabled: !settings.localApiEnabled })}
          />
        </div>

        <div class="form-grid">
          <div class="field">
            <label>Loopback Port</label>
            <div style={{ display: 'flex', gap: '8px' }}>
              <input
                class="input"
                type="number"
                min={1024}
                max={65535}
                value={portInput}
                onInput={(e) => setPortInput(Number((e.target as HTMLInputElement).value) || 21900)}
              />
              <button class="btn" onClick={() => onUpdateSettings({ localApiPort: portInput })}>
                <Save size={14} /> Apply
              </button>
            </div>
          </div>

          <div class="field" style={{ gridColumn: 'span 2' }}>
            <label>Bearer API Key</label>
            <div style={{ display: 'flex', gap: '8px' }}>
              <input
                class="input selectable"
                style={{ fontFamily: 'var(--font-mono)' }}
                readOnly
                type={showKey ? 'text' : 'password'}
                value={settings.localApiKey || ''}
              />
              <button class="btn btn-icon" title="Show / Hide" onClick={() => setShowKey((s) => !s)}>
                {showKey ? <EyeOff size={14} /> : <Eye size={14} />}
              </button>
              <button class="btn" onClick={copyApiKey}>
                <Copy size={14} /> {t.copyKey}
              </button>
              <button class="btn" onClick={() => postHost({ type: 'regenerateApiKey' })}>
                <RefreshCw size={14} /> {t.regenerateKey}
              </button>
            </div>
          </div>
        </div>

        <div class="field">
          <label style={{ display: 'inline-flex', alignItems: 'center', gap: '6px' }}>
            <KeyRound size={13} /> Endpoints Quick Reference
          </label>
          <div class="code-box selectable">
{`GET  http://127.0.0.1:${activePort}/api/v1/status
GET  http://127.0.0.1:${activePort}/api/v1/folders
GET  http://127.0.0.1:${activePort}/api/v1/accounts
GET  http://127.0.0.1:${activePort}/api/v1/inventory/stats?folder=<id>
GET  http://127.0.0.1:${activePort}/api/v1/stream                  (SSE event: tick)
POST http://127.0.0.1:${activePort}/api/v1/accounts/execute        {"script":"...","groupId":""}
POST http://127.0.0.1:${activePort}/api/v1/accounts/{id}/start|stop|rejoin
Header: Authorization: Bearer ${showKey ? settings.localApiKey : '<API_KEY>'}`}
          </div>
        </div>
      </div>
    </div>
  );
}
