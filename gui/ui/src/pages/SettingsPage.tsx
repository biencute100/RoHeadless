import { FolderOpen, FileSearch } from 'lucide-preact';
import { AppSettings } from '../types';
import { Dict } from '../i18n';
import { postHost } from '../bridge';

interface Props {
  settings: AppSettings;
  coreFound: boolean;
  corePath: string;
  dataDir: string;
  version: string;
  t: Dict;
  onUpdate: (patch: Partial<AppSettings>) => void;
}

export function SettingsPage({ settings, coreFound, corePath, dataDir, version, t, onUpdate }: Props) {
  return (
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.setTitle}</h1>
          <p class="page-sub">{t.setSub}</p>
        </div>
      </div>

      <div class="panel">
        <div class="set-row">
          <div class="set-info">
            <strong>{t.skin}</strong>
            <span>Night (deep blue + gold), Hatchery (bright sky), Console (dense graphite + cyan).</span>
          </div>
          <div class="segmented">
            {(['night', 'hatchery', 'console'] as const).map((sk) => (
              <button key={sk} class={settings.skin === sk ? 'is-on' : ''} onClick={() => onUpdate({ skin: sk })}>
                {sk[0].toUpperCase() + sk.slice(1)}
              </button>
            ))}
          </div>
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>{t.language}</strong>
            <span>Switch UI language instantaneously.</span>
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
            <span>Blurs account names and usernames everywhere for safe screenshots/streaming.</span>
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
            <span>Keep headless accounts farming silently in the Windows notification tray.</span>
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
            <strong>Headless Core Binary (roblox.exe)</strong>
            <span style={{ fontFamily: 'var(--font-mono)', color: coreFound ? 'var(--good)' : 'var(--bad)' }}>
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
            <strong>Local Vault & Config Folder</strong>
            <span style={{ fontFamily: 'var(--font-mono)' }}>{dataDir}</span>
          </div>
          <button class="btn btn-sm" onClick={() => postHost({ type: 'openFolder', which: 'data' })}>
            <FolderOpen size={13} /> {t.openDataDir}
          </button>
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>RoFarm v{version}</strong>
            <span>Zero telemetry · Local Windows DPAPI encryption · Native C++17 RakNet + Luau headless core</span>
          </div>
        </div>
      </div>
    </div>
  );
}
