import { useState } from 'preact/hooks';
import { FolderOpen, FileSearch, Sliders, Gauge, History as HistoryIcon } from 'lucide-preact';
import { AppSettings, HistoryItem } from '../types';
import { Dict } from '../i18n';
import { postHost } from '../bridge';
import { PerformancePage } from './PerformancePage';
import { HistoryPage } from './HistoryPage';

interface Props {
  settings: AppSettings;
  history: HistoryItem[];
  coreFound: boolean;
  corePath: string;
  dataDir: string;
  version: string;
  t: Dict;
  onUpdate: (patch: Partial<AppSettings>) => void;
}

export function SettingsPage({ settings, history, coreFound, corePath, dataDir, version, t, onUpdate }: Props) {
  const [subTab, setSubTab] = useState<'general' | 'perf' | 'history'>('general');
  const isLight = settings.skin === 'hatchery';

  return (
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.setTitle}</h1>
          <p class="page-sub">{t.setSub}</p>
        </div>
      </div>

      <div class="subtabs">
        <button class={`subtab ${subTab === 'general' ? 'is-on' : ''}`} onClick={() => setSubTab('general')}>
          <Sliders size={14} /> {t.tabGeneral}
        </button>
        <button class={`subtab ${subTab === 'perf' ? 'is-on' : ''}`} onClick={() => setSubTab('perf')}>
          <Gauge size={14} /> {t.tabPerf}
        </button>
        <button class={`subtab ${subTab === 'history' ? 'is-on' : ''}`} onClick={() => setSubTab('history')}>
          <HistoryIcon size={14} /> {t.tabHistory} ({history.length})
        </button>
      </div>

      {subTab === 'general' && (
        <>
          <div class="panel">
            <div class="set-row">
              <div class="set-info">
                <strong>{t.skin}</strong>
                <span>Chuyển nhanh giữa giao diện Sáng (Cobalt) và Tối (Midnight).</span>
              </div>
              <div class="segmented">
                <button class={isLight ? 'is-on' : ''} onClick={() => onUpdate({ skin: 'hatchery' })}>
                  {t.skinLight}
                </button>
                <button class={!isLight ? 'is-on' : ''} onClick={() => onUpdate({ skin: 'night' })}>
                  {t.skinDark}
                </button>
              </div>
            </div>

            <div class="set-row">
              <div class="set-info">
                <strong>{t.language}</strong>
                <span>Đổi ngôn ngữ giao diện ngay lập tức.</span>
              </div>
              <div class="segmented">
                <button class={settings.language === 'vi' ? 'is-on' : ''} onClick={() => onUpdate({ language: 'vi' })}>
                  Tiếng Việt
                </button>
                <button class={settings.language === 'en' ? 'is-on' : ''} onClick={() => onUpdate({ language: 'en' })}>
                  English
                </button>
              </div>
            </div>

            <div class="set-row">
              <div class="set-info">
                <strong>{t.streamMode}</strong>
                <span>Làm mờ toàn bộ tên tài khoản để chụp ảnh / quay màn hình an toàn.</span>
              </div>
              <button
                class="toggle"
                role="switch"
                aria-checked={settings.streamMode}
                onClick={() => onUpdate({ streamMode: !settings.streamMode })}
              />
            </div>

            <div class="set-row">
              <div class="set-info">
                <strong>{t.minToTray}</strong>
                <span>{t.minToTraySub}</span>
              </div>
              <button
                class="toggle"
                role="switch"
                aria-checked={settings.minimizeToTray}
                onClick={() => onUpdate({ minimizeToTray: !settings.minimizeToTray })}
              />
            </div>
          </div>

          <div class="panel">
            <div class="set-row">
              <div class="set-info">
                <strong>Core Headless (roblox.exe)</strong>
                <span class="mono" style={{ color: coreFound ? 'var(--good)' : 'var(--bad)' }}>
                  {coreFound ? corePath : t.coreMissing}
                </span>
              </div>
              <div class="actions-row">
                <button class="btn btn-sm" onClick={() => postHost({ type: 'browseCore' })}>
                  <FileSearch size={13} /> {t.browseCore}
                </button>
                <button class="btn btn-sm" onClick={() => postHost({ type: 'openFolder', which: 'core' })}>
                  <FolderOpen size={13} /> {t.openCoreDir}
                </button>
              </div>
            </div>

            <div class="set-row">
              <div class="set-info">
                <strong>Thư mục dữ liệu & cấu hình</strong>
                <span class="mono">{dataDir}</span>
              </div>
              <button class="btn btn-sm" onClick={() => postHost({ type: 'openFolder', which: 'data' })}>
                <FolderOpen size={13} /> {t.openDataDir}
              </button>
            </div>

            <div class="set-row">
              <div class="set-info">
                <strong>RoFarm v{version}</strong>
                <span>C++17 RakNet + Luau Headless · Mã hóa cục bộ Windows DPAPI</span>
              </div>
            </div>
          </div>
        </>
      )}

      {subTab === 'perf' && (
        <PerformancePage settings={settings} t={t} onUpdate={onUpdate} />
      )}

      {subTab === 'history' && (
        <HistoryPage history={history} streamMode={settings.streamMode} t={t} />
      )}
    </div>
  );
}
