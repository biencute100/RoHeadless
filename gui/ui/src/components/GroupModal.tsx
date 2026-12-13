import { useEffect, useRef, useState } from 'preact/hooks';
import { X, Save, FolderOpen, Plus, Trash2, ArrowUp, ArrowDown } from 'lucide-preact';
import { FinishRuleItem, GroupItem, ProxyItem, ScriptItem } from '../types';
import { Dict } from '../i18n';
import { onHostMessage, postHost } from '../bridge';

interface Props {
  initial: Partial<GroupItem> | null;
  groups: GroupItem[];
  scripts: ScriptItem[];
  proxies: ProxyItem[];
  t: Dict;
  onClose: () => void;
}

const ALL_FLAGS = ['banned', 'dead', 'captcha', 'kicked'] as const;

export function GroupModal({ initial, groups, scripts, proxies, t, onClose }: Props) {
  const [name, setName] = useState(initial?.name ?? '');
  const [folderKind, setFolderKind] = useState<GroupItem['folderKind']>(initial?.folderKind ?? 'universal');
  const [placeInput, setPlaceInput] = useState(initial?.placeId ? String(initial.placeId) : '');
  const [serverMode, setServerMode] = useState<GroupItem['serverMode']>(initial?.serverMode ?? 'any');
  const [pinnedJobId, setPinnedJobId] = useState(initial?.pinnedJobId ?? '');
  const [privateServer, setPrivateServer] = useState(initial?.privateServer ?? '');
  const [defaultScriptId, setDefaultScriptId] = useState(initial?.defaultScriptId ?? '');
  const [scriptIds, setScriptIds] = useState<string[]>(
    initial?.scriptIds && initial.scriptIds.length > 0
      ? [...initial.scriptIds]
      : initial?.defaultScriptId
        ? [initial.defaultScriptId]
        : [],
  );
  const [sdkBundleDir, setSdkBundleDir] = useState(initial?.sdkBundleDir ?? '');
  const [enginePreset, setEnginePreset] = useState<GroupItem['enginePreset']>(initial?.enginePreset ?? 'script');
  const [fpsCap, setFpsCap] = useState<number>(initial?.fpsCap ?? 30);
  const [maxConcurrent, setMaxConcurrent] = useState<number>(initial?.maxConcurrent ?? 0);
  const [proxyGroup, setProxyGroup] = useState(initial?.proxyGroup ?? '');
  const [spareFolderId, setSpareFolderId] = useState(initial?.spareFolderId ?? '');
  const [flaggedFolderId, setFlaggedFolderId] = useState(initial?.flaggedFolderId ?? '');
  const [spareFlags, setSpareFlags] = useState<string[]>(
    initial?.spareFlags && initial.spareFlags.length > 0 ? [...initial.spareFlags] : ['banned', 'dead', 'captcha'],
  );
  const [finishRules, setFinishRules] = useState<FinishRuleItem[]>(
    initial?.finishRules ? initial.finishRules.map((r) => ({ ...r })) : [],
  );
  const [customArgs, setCustomArgs] = useState(initial?.customArgs ?? '');

  const reqIdRef = useRef('sdk_' + Math.random().toString(36).slice(2, 8));

  useEffect(() => {
    return onHostMessage((msg) => {
      if (msg?.type === 'sdkDirPicked' && msg.reqId === reqIdRef.current && typeof msg.path === 'string') {
        setSdkBundleDir(msg.path);
      }
    });
  }, []);

  const proxyGroupNames = Array.from(new Set(proxies.map((p) => p.group).filter(Boolean)));
  const otherGroups = groups.filter((g) => g.id !== initial?.id);
  const isRunnable = folderKind === 'universal' || folderKind === 'sdk';

  const toggleScript = (sid: string) => {
    setScriptIds((prev) => (prev.includes(sid) ? prev.filter((x) => x !== sid) : [...prev, sid]));
  };

  const moveScript = (idx: number, delta: -1 | 1) => {
    setScriptIds((prev) => {
      const next = [...prev];
      const target = idx + delta;
      if (target < 0 || target >= next.length) return prev;
      [next[idx], next[target]] = [next[target], next[idx]];
      return next;
    });
  };

  const toggleFlag = (fl: string) => {
    setSpareFlags((prev) => (prev.includes(fl) ? prev.filter((x) => x !== fl) : [...prev, fl]));
  };

  const addFinishRule = () => {
    if (finishRules.length >= 8) return;
    setFinishRules((prev) => [
      ...prev,
      {
        id: 'r_' + Math.random().toString(36).slice(2, 8),
        name: `Rule ${prev.length + 1}`,
        enabled: true,
        triggerKind: 'script',
        statKey: '',
        statTarget: 100,
        itemPattern: '',
        itemRarity: '',
        timeMinutes: 60,
        targetFolderId: otherGroups[0]?.id ?? null,
        autoStartInTarget: false,
      },
    ]);
  };

  const updateRule = (idx: number, patch: Partial<FinishRuleItem>) => {
    setFinishRules((prev) => prev.map((r, i) => (i === idx ? { ...r, ...patch } : r)));
  };

  const removeRule = (idx: number) => {
    setFinishRules((prev) => prev.filter((_, i) => i !== idx));
  };

  const save = () => {
    postHost({
      type: 'saveGroup',
      group: {
        id: initial?.id ?? '',
        name,
        folderKind,
        placeInput,
        placeName: initial?.placeName ?? '',
        placeIconUrl: initial?.placeIconUrl ?? '',
        serverMode,
        pinnedJobId,
        privateServer,
        defaultScriptId: scriptIds[0] ?? (defaultScriptId || null),
        scriptIds,
        sdkBundleDir,
        enginePreset,
        fpsCap: Number(fpsCap) || 0,
        maxConcurrent: Math.max(0, Number(maxConcurrent) || 0),
        proxyGroup,
        spareFolderId: spareFolderId || null,
        flaggedFolderId: flaggedFolderId || null,
        spareFlags,
        finishRules,
        customArgs,
      },
    });
    onClose();
  };

  return (
    <div class="modal-backdrop" onClick={onClose}>
      <div class="modal" onClick={(e) => e.stopPropagation()}>
        <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
          <h2 style={{ margin: 0, fontSize: '17px' }}>{initial?.id ? t.editGroup : t.addGroup}</h2>
          <button class="btn btn-sm btn-ghost" onClick={onClose}>
            <X size={16} />
          </button>
        </div>

        <div class="form-grid">
          <div class="field">
            <label>Folder Name</label>
            <input
              class="input"
              placeholder="e.g. Main Farm / SDK Worker / Spares"
              value={name}
              onInput={(e) => setName((e.target as HTMLInputElement).value)}
            />
          </div>

          <div class="field">
            <label>{t.folderKind}</label>
            <select
              class="select"
              value={folderKind}
              onChange={(e) => setFolderKind((e.target as HTMLSelectElement).value as GroupItem['folderKind'])}
            >
              <option value="universal">{t.kindUniversal}</option>
              <option value="sdk">{t.kindSdk}</option>
              <option value="pool">{t.kindPool}</option>
              <option value="flagged">{t.kindFlagged}</option>
            </select>
          </div>
        </div>

        {isRunnable && (
          <>
            <div class="form-grid">
              <div class="field">
                <label>Place ID or Roblox Game URL</label>
                <input
                  class="input"
                  placeholder="1828509885 or https://www.roblox.com/games/..."
                  value={placeInput}
                  onInput={(e) => setPlaceInput((e.target as HTMLInputElement).value)}
                />
              </div>

              <div class="field">
                <label>{t.privateServer} (optional)</label>
                <input
                  class="input"
                  placeholder="https://www.roblox.com/share?code=... or privateServerLinkCode"
                  value={privateServer}
                  onInput={(e) => setPrivateServer((e.target as HTMLInputElement).value)}
                />
              </div>
            </div>

            <div class="form-grid">
              <div class="field">
                <label>Server Selection</label>
                <select
                  class="select"
                  value={serverMode}
                  onChange={(e) => setServerMode((e.target as HTMLSelectElement).value as GroupItem['serverMode'])}
                >
                  <option value="any">{t.serverAny}</option>
                  <option value="same">{t.serverSame}</option>
                  <option value="emptiest">{t.serverEmptiest}</option>
                </select>
              </div>

              <div class="field">
                <label>Headless Engine Preset</label>
                <select
                  class="select"
                  value={enginePreset}
                  onChange={(e) => setEnginePreset((e.target as HTMLSelectElement).value as GroupItem['enginePreset'])}
                >
                  <option value="ultralite">{t.presetUltralite}</option>
                  <option value="script">{t.presetScript}</option>
                  <option value="full">{t.presetFull}</option>
                  <option value="custom">{t.presetCustom}</option>
                </select>
              </div>
            </div>

            <div class="form-grid">
              <div class="field">
                <label>FPS Cap (0 = unlimited, 10-60 recommended)</label>
                <input
                  class="input"
                  type="number"
                  min={0}
                  max={240}
                  value={fpsCap}
                  onInput={(e) => setFpsCap(Number((e.target as HTMLInputElement).value) || 0)}
                />
              </div>

              <div class="field">
                <label>Max Concurrent Alts (0 = unlimited)</label>
                <input
                  class="input"
                  type="number"
                  min={0}
                  max={500}
                  value={maxConcurrent}
                  onInput={(e) => setMaxConcurrent(Number((e.target as HTMLInputElement).value) || 0)}
                />
              </div>

              <div class="field">
                <label>Proxy Group</label>
                <select
                  class="select"
                  value={proxyGroup}
                  onChange={(e) => setProxyGroup((e.target as HTMLSelectElement).value)}
                >
                  <option value="">Direct (no proxy)</option>
                  {proxyGroupNames.map((g) => (
                    <option key={g} value={g}>
                      {g} ({proxies.filter((p) => p.group === g && p.enabled).length} enabled)
                    </option>
                  ))}
                  {proxyGroup && !proxyGroupNames.includes(proxyGroup) && (
                    <option value={proxyGroup}>{proxyGroup}</option>
                  )}
                </select>
              </div>
            </div>

            {folderKind === 'sdk' ? (
              <div class="modal-section">
                <div class="modal-section-title">
                  <span>SDK Bundle Directory (sdk.json + main.lua)</span>
                </div>
                <div style={{ display: 'flex', gap: '8px' }}>
                  <input
                    class="input"
                    style={{ fontFamily: 'var(--font-mono)', fontSize: '12px' }}
                    placeholder="C:\path\to\my-sdk-bundle"
                    value={sdkBundleDir}
                    onInput={(e) => setSdkBundleDir((e.target as HTMLInputElement).value)}
                  />
                  <button
                    class="btn"
                    type="button"
                    onClick={() => postHost({ type: 'browseSdkDir', reqId: reqIdRef.current })}
                  >
                    <FolderOpen size={14} /> Browse
                  </button>
                </div>
              </div>
            ) : (
              <div class="modal-section">
                <div class="modal-section-title">
                  <span>Multi-Script Auto-Exec Order ({scriptIds.length})</span>
                </div>
                {scripts.length === 0 ? (
                  <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>
                    No scripts in library yet. Create scripts in Scripts & Luau.
                  </span>
                ) : (
                  <>
                    <div class="check-list">
                      {scripts.map((s) => {
                        const on = scriptIds.includes(s.id);
                        return (
                          <button
                            type="button"
                            key={s.id}
                            class={`check-chip ${on ? 'is-on' : ''}`}
                            onClick={() => toggleScript(s.id)}
                          >
                            <span>{on ? '✓' : '+'}</span>
                            <span>{s.name}</span>
                          </button>
                        );
                      })}
                    </div>
                    {scriptIds.length > 1 && (
                      <div style={{ display: 'flex', flexDirection: 'column', gap: '4px', marginTop: '4px' }}>
                        {scriptIds.map((sid, idx) => {
                          const sc = scripts.find((x) => x.id === sid);
                          return (
                            <div
                              key={sid}
                              style={{
                                display: 'flex',
                                alignItems: 'center',
                                justifyContent: 'space-between',
                                fontSize: '12px',
                                padding: '4px 8px',
                                background: 'var(--bg)',
                                borderRadius: 'var(--r-s)',
                                border: '1px solid var(--line)',
                              }}
                            >
                              <span>
                                <strong>#{idx + 1}</strong> {sc?.name ?? sid}
                              </span>
                              <div style={{ display: 'flex', gap: '4px' }}>
                                <button
                                  type="button"
                                  class="btn btn-sm btn-ghost"
                                  disabled={idx === 0}
                                  onClick={() => moveScript(idx, -1)}
                                >
                                  <ArrowUp size={12} />
                                </button>
                                <button
                                  type="button"
                                  class="btn btn-sm btn-ghost"
                                  disabled={idx === scriptIds.length - 1}
                                  onClick={() => moveScript(idx, 1)}
                                >
                                  <ArrowDown size={12} />
                                </button>
                              </div>
                            </div>
                          );
                        })}
                      </div>
                    )}
                  </>
                )}
              </div>
            )}

            <div class="modal-section">
              <div class="modal-section-title">
                <span>{t.sparesSection}</span>
              </div>
              <div class="form-grid">
                <div class="field">
                  <label>Spares Pool Folder</label>
                  <select
                    class="select"
                    value={spareFolderId}
                    onChange={(e) => setSpareFolderId((e.target as HTMLSelectElement).value)}
                  >
                    <option value="">{t.none}</option>
                    {otherGroups.map((g) => (
                      <option key={g.id} value={g.id}>
                        {g.name} ({g.folderKind})
                      </option>
                    ))}
                  </select>
                </div>
                <div class="field">
                  <label>Move Flagged Accounts To</label>
                  <select
                    class="select"
                    value={flaggedFolderId}
                    onChange={(e) => setFlaggedFolderId((e.target as HTMLSelectElement).value)}
                  >
                    <option value="">Keep in current folder</option>
                    {otherGroups.map((g) => (
                      <option key={g.id} value={g.id}>
                        {g.name} ({g.folderKind})
                      </option>
                    ))}
                  </select>
                </div>
              </div>
              <div class="field">
                <label>Trigger Auto-Replace on Flags</label>
                <div class="check-list">
                  {ALL_FLAGS.map((fl) => {
                    const on = spareFlags.includes(fl);
                    return (
                      <button
                        type="button"
                        key={fl}
                        class={`check-chip ${on ? 'is-on' : ''}`}
                        onClick={() => toggleFlag(fl)}
                      >
                        {on ? '✓' : '+'} {fl.toUpperCase()}
                      </button>
                    );
                  })}
                </div>
              </div>
            </div>

            <div class="modal-section">
              <div class="modal-section-title">
                <span>{t.finishRules} ({finishRules.length}/8)</span>
                <button type="button" class="btn btn-sm" disabled={finishRules.length >= 8} onClick={addFinishRule}>
                  <Plus size={12} /> {t.addRule}
                </button>
              </div>
              {finishRules.length === 0 ? (
                <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>
                  Route accounts to another folder when WService.finish() / api.finish() is called, a stat reaches a target, an item drops, or uptime expires.
                </span>
              ) : (
                finishRules.map((rule, idx) => (
                  <div
                    key={rule.id}
                    style={{
                      border: '1px solid var(--line)',
                      borderRadius: 'var(--r-s)',
                      padding: '10px',
                      background: 'var(--bg)',
                      display: 'flex',
                      flexDirection: 'column',
                      gap: '8px',
                    }}
                  >
                    <div style={{ display: 'flex', gap: '8px', alignItems: 'center' }}>
                      <input
                        class="input"
                        style={{ flex: 1, padding: '5px 8px' }}
                        value={rule.name}
                        placeholder="Rule name"
                        onInput={(e) => updateRule(idx, { name: (e.target as HTMLInputElement).value })}
                      />
                      <select
                        class="select"
                        style={{ width: '130px', padding: '5px 8px' }}
                        value={rule.triggerKind}
                        onChange={(e) =>
                          updateRule(idx, {
                            triggerKind: (e.target as HTMLSelectElement).value as FinishRuleItem['triggerKind'],
                          })
                        }
                      >
                        <option value="script">Script finish()</option>
                        <option value="stat">Stat &gt;= target</option>
                        <option value="item">Item dropped</option>
                        <option value="time">Uptime (mins)</option>
                      </select>
                      <button
                        type="button"
                        class="btn btn-sm btn-danger"
                        onClick={() => removeRule(idx)}
                      >
                        <Trash2 size={12} />
                      </button>
                    </div>

                    <div class="form-grid">
                      {rule.triggerKind === 'stat' && (
                        <>
                          <input
                            class="input"
                            style={{ padding: '5px 8px' }}
                            placeholder="Stat key (e.g. gems)"
                            value={rule.statKey}
                            onInput={(e) => updateRule(idx, { statKey: (e.target as HTMLInputElement).value })}
                          />
                          <input
                            class="input"
                            type="number"
                            style={{ padding: '5px 8px' }}
                            placeholder="Target value"
                            value={rule.statTarget}
                            onInput={(e) => updateRule(idx, { statTarget: Number((e.target as HTMLInputElement).value) || 0 })}
                          />
                        </>
                      )}
                      {rule.triggerKind === 'item' && (
                        <>
                          <input
                            class="input"
                            style={{ padding: '5px 8px' }}
                            placeholder="Item name contains..."
                            value={rule.itemPattern}
                            onInput={(e) => updateRule(idx, { itemPattern: (e.target as HTMLInputElement).value })}
                          />
                          <input
                            class="input"
                            style={{ padding: '5px 8px' }}
                            placeholder="Rarity (optional)"
                            value={rule.itemRarity}
                            onInput={(e) => updateRule(idx, { itemRarity: (e.target as HTMLInputElement).value })}
                          />
                        </>
                      )}
                      {rule.triggerKind === 'time' && (
                        <input
                          class="input"
                          type="number"
                          min={1}
                          style={{ padding: '5px 8px' }}
                          placeholder="Minutes"
                          value={rule.timeMinutes}
                          onInput={(e) => updateRule(idx, { timeMinutes: Number((e.target as HTMLInputElement).value) || 1 })}
                        />
                      )}

                      <select
                        class="select"
                        style={{ padding: '5px 8px' }}
                        value={rule.targetFolderId ?? ''}
                        onChange={(e) => updateRule(idx, { targetFolderId: (e.target as HTMLSelectElement).value || null })}
                      >
                        <option value="">Stop only (no move)</option>
                        {otherGroups.map((g) => (
                          <option key={g.id} value={g.id}>
                            Move → {g.name}
                          </option>
                        ))}
                      </select>

                      <label style={{ display: 'inline-flex', alignItems: 'center', gap: '6px', fontSize: '12px', cursor: 'pointer' }}>
                        <input
                          type="checkbox"
                          checked={rule.autoStartInTarget}
                          onChange={(e) => updateRule(idx, { autoStartInTarget: (e.target as HTMLInputElement).checked })}
                        />
                        Auto-start in target folder
                      </label>
                    </div>
                  </div>
                ))
              )}
            </div>

            <div class="form-grid">
              <div class="field">
                <label>Pinned JobId (optional)</label>
                <input
                  class="input"
                  placeholder="xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"
                  value={pinnedJobId}
                  onInput={(e) => setPinnedJobId((e.target as HTMLInputElement).value)}
                />
              </div>
              <div class="field">
                <label>Extra CLI Flags (optional)</label>
                <input
                  class="input"
                  style={{ fontFamily: 'var(--font-mono)', fontSize: '12px' }}
                  placeholder="--pump-ms 20 --spawn-retry 5"
                  value={customArgs}
                  onInput={(e) => setCustomArgs((e.target as HTMLInputElement).value)}
                />
              </div>
            </div>
          </>
        )}

        <div style={{ display: 'flex', justifyContent: 'flex-end', gap: '8px', marginTop: '4px' }}>
          <button class="btn" onClick={onClose}>
            {t.cancel}
          </button>
          <button class="btn btn-primary" onClick={save}>
            <Save size={14} /> {t.save}
          </button>
        </div>
      </div>
    </div>
  );
}
