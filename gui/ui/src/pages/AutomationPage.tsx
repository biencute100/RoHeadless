import { useState } from 'preact/hooks';
import {
  Globe,
  Webhook,
  Server,
  Trash2,
  Plus,
  Send,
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
  const [subTab, setSubTab] = useState<'proxies' | 'webhooks' | 'api'>('proxies');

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
    setWhEvents(['account.banned', 'account.dead', 'account.replaced']);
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
        <span class={`tag ${apiRunning ? 'tag-good' : 'tag-bad'}`}>
          <span class={`dot ${apiRunning ? 'dot-good' : 'dot-bad'}`} />
          {apiRunning ? `API :${activePort}` : 'API OFF'}
        </span>
      </div>

      <div class="subtabs">
        <button class={`subtab ${subTab === 'proxies' ? 'is-on' : ''}`} onClick={() => setSubTab('proxies')}>
          <Globe size={14} /> {t.tabProxies} ({proxies.length})
        </button>
        <button class={`subtab ${subTab === 'webhooks' ? 'is-on' : ''}`} onClick={() => setSubTab('webhooks')}>
          <Webhook size={14} /> {t.tabWebhooks} ({webhooks.length})
        </button>
        <button class={`subtab ${subTab === 'api' ? 'is-on' : ''}`} onClick={() => setSubTab('api')}>
          <Server size={14} /> {t.tabApi}
        </button>
      </div>

      {/* Proxies */}
      {subTab === 'proxies' && (
        <div class="panel">
          <div class="form-grid">
            <div class="field">
              <label>Tên nhóm Proxy</label>
              <input
                class="input"
                placeholder="default / sg / us"
                value={proxyGroup}
                onInput={(e) => setProxyGroup((e.target as HTMLInputElement).value)}
              />
            </div>
            <div class="field" style={{ gridColumn: 'span 2' }}>
              <label>Nhập hàng loạt (mỗi dòng 1 proxy: http://user:pass@host:port hoặc host:port:user:pass)</label>
              <div style={{ display: 'flex', gap: '8px' }}>
                <textarea
                  class="textarea"
                  rows={2}
                  placeholder="http://user:pass@1.2.3.4:8080"
                  value={proxyBulk}
                  onInput={(e) => setProxyBulk((e.target as HTMLTextAreaElement).value)}
                />
                <button class="btn btn-primary" disabled={!proxyBulk.trim()} onClick={importProxies}>
                  <Plus size={14} /> {t.importProxiesBtn}
                </button>
              </div>
            </div>
          </div>

          {proxies.length === 0 ? (
            <div style={{ color: 'var(--ink-3)', fontSize: '13px', padding: '12px 0' }}>
              Chưa có proxy nào.
            </div>
          ) : (
            <div style={{ overflowX: 'auto' }}>
              <table class="data-table">
                <thead>
                  <tr>
                    <th>Nhóm</th>
                    <th>Địa chỉ</th>
                    <th>Bật</th>
                    <th></th>
                  </tr>
                </thead>
                <tbody>
                  {proxies.map((p) => (
                    <tr key={p.id}>
                      <td><span class="tag tag-accent">{p.group}</span></td>
                      <td class="mono" style={{ fontSize: '12px' }}>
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
                        <button class="btn btn-xs btn-danger" onClick={() => postHost({ type: 'deleteProxy', id: p.id })}>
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
      )}

      {/* Webhooks */}
      {subTab === 'webhooks' && (
        <div class="panel">
          <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between' }}>
            <strong>{whId ? 'Sửa Webhook' : t.addWebhook}</strong>
            {whId && (
              <button class="btn btn-xs" onClick={resetWebhookForm}>
                Tạo mới
              </button>
            )}
          </div>

          <div class="form-grid">
            <div class="field">
              <label>Tên</label>
              <input class="input" value={whName} onInput={(e) => setWhName((e.target as HTMLInputElement).value)} />
            </div>
            <div class="field">
              <label>Webhook URL</label>
              <input
                class="input"
                placeholder="https://discord.com/api/webhooks/..."
                value={whUrl}
                onInput={(e) => setWhUrl((e.target as HTMLInputElement).value)}
              />
            </div>
            <div class="field">
              <label>HMAC Secret (tùy chọn)</label>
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
            <label>Sự kiện nhận thông báo</label>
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

          <div style={{ display: 'flex', justifyContent: 'flex-end' }}>
            <button class="btn btn-primary" disabled={!whUrl.trim()} onClick={saveWebhook}>
              <Save size={14} /> {whId ? t.save : t.addWebhook}
            </button>
          </div>

          {webhooks.length > 0 && (
            <div style={{ display: 'flex', flexDirection: 'column', gap: '8px', marginTop: '6px' }}>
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
                    background: 'var(--subtle)',
                    flexWrap: 'wrap',
                  }}
                >
                  <div style={{ minWidth: 0 }}>
                    <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
                      <strong>{w.name}</strong>
                      <span class={`tag ${w.enabled ? 'tag-good' : ''}`}>{w.enabled ? 'ON' : 'OFF'}</span>
                      {w.lastStatus && <span class="tag">{w.lastStatus}</span>}
                    </div>
                    <div class="mono" style={{ fontSize: '12px', color: 'var(--ink-3)' }}>
                      {w.url.slice(0, 60)}{w.url.length > 60 ? '…' : ''} · {w.events?.length ?? 0} sự kiện
                    </div>
                  </div>
                  <div class="actions-row">
                    <button class="btn btn-xs" onClick={() => postHost({ type: 'testWebhook', id: w.id })}>
                      <Send size={12} /> {t.testWebhook}
                    </button>
                    <button class="btn btn-xs" onClick={() => editWebhook(w)}>
                      Sửa
                    </button>
                    <button class="btn btn-xs btn-danger" onClick={() => postHost({ type: 'deleteWebhook', id: w.id })}>
                      <Trash2 size={12} />
                    </button>
                  </div>
                </div>
              ))}
            </div>
          )}
        </div>
      )}

      {/* Local REST API */}
      {subTab === 'api' && (
        <div class="panel">
          <div class="set-row">
            <div class="set-info">
              <strong>Bật Local REST API (127.0.0.1)</strong>
              <span>Cho phép worker ngoài điều khiển bot và đọc trạng thái qua HTTP + SSE.</span>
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
              <label>Cổng (Port)</label>
              <div style={{ display: 'flex', gap: '8px' }}>
                <input
                  class="input mono"
                  type="number"
                  min={1024}
                  max={65535}
                  value={portInput}
                  onInput={(e) => setPortInput(Number((e.target as HTMLInputElement).value) || 21900)}
                />
                <button class="btn" onClick={() => onUpdateSettings({ localApiPort: portInput })}>
                  <Save size={14} /> {t.save}
                </button>
              </div>
            </div>

            <div class="field" style={{ gridColumn: 'span 2' }}>
              <label>Bearer API Key</label>
              <div style={{ display: 'flex', gap: '8px' }}>
                <input
                  class="input selectable mono"
                  readOnly
                  type={showKey ? 'text' : 'password'}
                  value={settings.localApiKey || ''}
                />
                <button class="btn btn-icon" title="Hiện / Ẩn" onClick={() => setShowKey((s) => !s)}>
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

          <div class="code-box selectable">
{`GET  http://127.0.0.1:${activePort}/api/v1/status
GET  http://127.0.0.1:${activePort}/api/v1/accounts
POST http://127.0.0.1:${activePort}/api/v1/accounts/{id}/start|stop|rejoin
POST http://127.0.0.1:${activePort}/api/v1/accounts/execute   {"script":"...","groupId":""}
Header: Authorization: Bearer ${showKey ? settings.localApiKey : '<API_KEY>'}`}
          </div>
        </div>
      )}
    </div>
  );
}
