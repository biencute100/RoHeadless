import { AppSettings } from '../types';
import { Dict } from '../i18n';

interface Props {
  settings: AppSettings;
  t: Dict;
  onUpdate: (patch: Partial<AppSettings>) => void;
}

export function PerformancePage({ settings, onUpdate }: Props) {
  return (
    <div style={{ display: 'flex', flexDirection: 'column', gap: '14px' }}>
      <div class="panel">
        <div class="set-row">
          <div class="set-info">
            <strong>Anti-AFK tích hợp trong Core</strong>
            <span>Tự gửi tín hiệu chống kick 20 phút khi treo máy.</span>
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
            <strong>Chu kỳ Anti-AFK (giây)</strong>
            <span>Khuyên dùng: 180–300 giây.</span>
          </div>
          <input
            type="number"
            class="input mono"
            style={{ width: '100px' }}
            min={30}
            max={1100}
            value={settings.antiAfkSecs}
            onChange={(e) => onUpdate({ antiAfkSecs: Math.max(30, Number((e.target as HTMLInputElement).value) || 240) })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Tự động vào lại (Auto-Rejoin)</strong>
            <span>Tự kết nối lại khi rớt mạng hoặc mất kết nối server.</span>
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
            <strong>Số lần thử vào lại tối đa (0 = vô hạn)</strong>
            <span>Để 0 nếu treo 24/7.</span>
          </div>
          <input
            type="number"
            class="input mono"
            style={{ width: '100px' }}
            min={0}
            max={999}
            value={settings.maxRejoins}
            onChange={(e) => onUpdate({ maxRejoins: Math.max(0, Number((e.target as HTMLInputElement).value) || 0) })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Giãn cách mở bot (ms)</strong>
            <span>Độ trễ giữa mỗi bot khi bấm Chạy tất cả để tránh rate-limit.</span>
          </div>
          <input
            type="number"
            class="input mono"
            style={{ width: '100px' }}
            min={300}
            max={15000}
            step={200}
            value={settings.launchStaggerMs}
            onChange={(e) => onUpdate({ launchStaggerMs: Math.max(300, Number((e.target as HTMLInputElement).value) || 2200) })}
          />
        </div>
      </div>

      <div class="panel">
        <strong style={{ fontSize: '14px' }}>Cấu hình Engine tùy chỉnh (Custom Preset)</strong>

        <div class="set-row">
          <div class="set-info">
            <strong>Chu kỳ mạng RakNet (--pump-ms)</strong>
            <span>25–50ms giúp giảm CPU rõ rệt khi treo nhiều acc.</span>
          </div>
          <input
            type="number"
            class="input mono"
            style={{ width: '100px' }}
            min={2}
            max={100}
            value={settings.pumpMs}
            onChange={(e) => onUpdate({ pumpMs: Math.min(100, Math.max(2, Number((e.target as HTMLInputElement).value) || 25)) })}
          />
        </div>

        <div class="set-row">
          <div class="set-info">
            <strong>Chạy Luau Scripts (--scripts)</strong>
            <span>Bật VM Luau để chạy script game và script tự động.</span>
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
            <strong>Cây GUI Client (--gui)</strong>
            <span>Chỉ bật nếu script cần đọc PlayerGui.</span>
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
            <strong>Mô phỏng vật lý Jolt (--physics)</strong>
            <span>Tắt để tiết kiệm CPU cho máy chủ.</span>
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
            <strong>Tự thử lại khi chưa spawn (--spawn-retry)</strong>
            <span>Tự join lại nếu quá 30s vẫn chưa tạo nhân vật.</span>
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
