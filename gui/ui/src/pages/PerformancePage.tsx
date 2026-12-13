import { AppSettings } from '../types';
import { Dict } from '../i18n';

interface Props {
  settings: AppSettings;
  t: Dict;
  onUpdate: (patch: Partial<AppSettings>) => void;
}

export function PerformancePage({ settings, t, onUpdate }: Props) {
  return (
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.perfTitle}</h1>
          <p class="page-sub">{t.perfSub}</p>
        </div>
      </div>

      <div class="panel">
        <div class="set-row">
          <div class="set-info">
            <strong>Built-in Core Anti-AFK</strong>
            <span>Emits subtle movement/input pulses inside the C++ RakNet client to prevent 20-minute idle kicks.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.antiAfk}
            onClick={() => onUpdate({ antiAfk: !settings.antiAfk })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Anti-AFK Interval (seconds)</strong>
            <span>Recommended: 180–300 seconds. Minimum 30s.</span>
          </div>
          <input
            type="number"
            class="input"
            style={{ width: '110px' }}
            min={30}
            max={1100}
            value={settings.antiAfkSecs}
            onChange={(e) => onUpdate({ antiAfkSecs: Math.max(30, Number((e.target as HTMLInputElement).value) || 240) })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Automatic Overnight Rejoin</strong>
            <span>Automatically reconnects with exponential backoff after 0x15 disconnects or network drops.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.autoRejoin}
            onClick={() => onUpdate({ autoRejoin: !settings.autoRejoin })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Max Rejoin Attempts (0 = Unlimited)</strong>
            <span>Keep at 0 for uninterrupted overnight farming.</span>
          </div>
          <input
            type="number"
            class="input"
            style={{ width: '110px' }}
            min={0}
            max={999}
            value={settings.maxRejoins}
            onChange={(e) => onUpdate({ maxRejoins: Math.max(0, Number((e.target as HTMLInputElement).value) || 0) })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Launch Stagger Delay (ms)</strong>
            <span>Delay between starting accounts in a group to avoid Roblox join rate limits.</span>
          </div>
          <input
            type="number"
            class="input"
            style={{ width: '110px' }}
            min={300}
            max={15000}
            step={200}
            value={settings.launchStaggerMs}
            onChange={(e) => onUpdate({ launchStaggerMs: Math.max(300, Number((e.target as HTMLInputElement).value) || 2200) })}
          />
        </div>
      </div>

      <div class="panel">
        <strong style={{ fontSize: '14.5px' }}>Custom Engine Preset Defaults</strong>

        <div class="set-row">
          <div class="set-info">
            <strong>RakNet Loop Period (--pump-ms)</strong>
            <span>Higher values (25–50ms) slash CPU usage dramatically for AFK farming. Default 25ms.</span>
          </div>
          <input
            type="number"
            class="input"
            style={{ width: '110px' }}
            min={2}
            max={100}
            value={settings.pumpMs}
            onChange={(e) => onUpdate({ pumpMs: Math.min(100, Math.max(2, Number((e.target as HTMLInputElement).value) || 25)) })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Replicated Luau Scripts (--scripts)</strong>
            <span>Run game LocalScripts & custom executor scripts in the embedded Luau VM.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.enableScripts}
            onClick={() => onUpdate({ enableScripts: !settings.enableScripts })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Client GUI Tree (--gui)</strong>
            <span>Keep OFF for lowest memory unless a script specifically reads PlayerGui elements.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.enableGui}
            onClick={() => onUpdate({ enableGui: !settings.enableGui })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Jolt Physics Simulation (--physics)</strong>
            <span>Keep OFF to minimize CPU per headless instance.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.enablePhysics}
            onClick={() => onUpdate({ enablePhysics: !settings.enablePhysics })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Auto Spawn Retry (--spawn-retry 3)</strong>
            <span>Automatically retries join if the server doesn't spawn a Character within 30s.</span>
          </div>
          <button
            class="toggle"
            role="switch"
            aria-checked={settings.spawnRetry}
            onClick={() => onUpdate({ spawnRetry: !settings.spawnRetry })}
          />
        </div>
      </div>
    </div>
  );
}
