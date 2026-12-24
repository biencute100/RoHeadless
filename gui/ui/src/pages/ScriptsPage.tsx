import { useEffect, useState } from 'preact/hooks';
import {
  Plus,
  Save,
  Trash2,
  Send,
  Code2,
  History as HistoryIcon,
  RotateCcw,
  FolderOpen,
  FileText,
  Sparkles,
  BarChart3,
} from 'lucide-preact';
import { AccountItem, GroupItem, LiveAltState, ScriptItem, WorkspaceFileItem } from '../types';
import { Dict } from '../i18n';
import { onHostMessage, postHost } from '../bridge';
import { TrackStatsPage } from './TrackStatsPage';

interface Props {
  scripts: ScriptItem[];
  accounts: AccountItem[];
  groups: GroupItem[];
  live: Record<string, LiveAltState>;
  streamMode: boolean;
  t: Dict;
  lastSavedId: string;
}

export function ScriptsPage({ scripts, accounts, groups, live, streamMode, t, lastSavedId }: Props) {
  const [subTab, setSubTab] = useState<'editor' | 'workspace' | 'stats'>('editor');
  const [selectedId, setSelectedId] = useState<string>(scripts[0]?.id ?? '__new__');
  const [name, setName] = useState(scripts[0]?.name ?? 'My Farm Script');
  const [description, setDescription] = useState(scripts[0]?.description ?? '');
  const [content, setContent] = useState(
    scripts[0]?.content ?? '-- Luau script\nprint("Hello from RoFarm!", game.PlaceId)\n',
  );
  const [runOnceMode, setRunOnceMode] = useState(false);
  const [showVersions, setShowVersions] = useState(false);

  const [targetType, setTargetType] = useState<'all' | 'group' | 'alt'>('all');
  const [targetId, setTargetId] = useState('');

  // Workspace state
  const [wsGroupId, setWsGroupId] = useState(groups[0]?.id ?? '');
  const [wsFiles, setWsFiles] = useState<WorkspaceFileItem[]>([]);
  const [wsPath, setWsPath] = useState('config.json');
  const [wsContent, setWsContent] = useState('{\n  "farmEnabled": true\n}\n');

  useEffect(() => {
    if (lastSavedId) {
      const saved = scripts.find((s) => s.id === lastSavedId);
      if (saved) {
        setSelectedId(saved.id);
        setName(saved.name);
        setDescription(saved.description);
        setContent(saved.content);
        setRunOnceMode(false);
      }
    }
  }, [lastSavedId]);

  useEffect(() => {
    if (selectedId === '__new__' || runOnceMode) return;
    const found = scripts.find((s) => s.id === selectedId);
    if (found) {
      setName(found.name);
      setDescription(found.description);
      setContent(found.content);
    } else if (scripts.length > 0) {
      setSelectedId(scripts[0].id);
      setName(scripts[0].name);
      setDescription(scripts[0].description);
      setContent(scripts[0].content);
    }
  }, [selectedId, scripts.length]);

  useEffect(() => {
    return onHostMessage((msg) => {
      if (msg?.type === 'workspaceFiles' && msg.groupId === wsGroupId) {
        setWsFiles(Array.isArray(msg.files) ? msg.files : []);
      } else if (msg?.type === 'workspaceContent' && msg.groupId === wsGroupId) {
        setWsPath(String(msg.path ?? ''));
        setWsContent(String(msg.content ?? ''));
      }
    });
  }, [wsGroupId]);

  useEffect(() => {
    if (subTab === 'workspace' && wsGroupId) {
      postHost({ type: 'listWorkspace', groupId: wsGroupId });
    }
  }, [subTab, wsGroupId]);

  const runningAlts = accounts.filter((a) => (live[a.id]?.execPort ?? 0) > 0);
  const selectedScript = scripts.find((s) => s.id === selectedId);
  const versions = selectedScript?.versions ?? [];

  const createNew = () => {
    setRunOnceMode(false);
    setSelectedId('__new__');
    setName('Script ' + (scripts.length + 1));
    setDescription('');
    setContent('-- Luau script\nlocal Players = game:GetService("Players")\nprint("Running on", Players.LocalPlayer.Name)\n');
  };

  const openRunOnce = () => {
    setRunOnceMode(true);
    setSelectedId('__new__');
    setName('Scratch');
    setDescription('');
    setContent('-- Chạy 1 lần (không lưu)\nprint("PlaceId:", game.PlaceId, "Players:", #game.Players:GetPlayers())\n');
  };

  const saveScript = () => {
    setRunOnceMode(false);
    postHost({
      type: 'saveScript',
      script: {
        id: selectedId === '__new__' ? '' : selectedId,
        name: name.trim() || 'Untitled Script',
        description,
        content,
      },
    });
  };

  const pushNow = () => {
    postHost({
      type: 'pushScript',
      targetType,
      targetId:
        targetType === 'group'
          ? targetId || groups[0]?.id || ''
          : targetType === 'alt'
            ? targetId || runningAlts[0]?.id || ''
            : '',
      label: runOnceMode ? 'Run Once' : name || 'Live Script',
      code: content,
    });
  };

  return (
    <div class="page">
      <div class="page-head">
        <div>
          <h1>{t.scriptsTitle}</h1>
          <p class="page-sub">{t.scriptsSub}</p>
        </div>
      </div>

      <div class="subtabs">
        <button class={`subtab ${subTab === 'editor' ? 'is-on' : ''}`} onClick={() => setSubTab('editor')}>
          <Code2 size={14} /> {t.tabEditor}
        </button>
        <button class={`subtab ${subTab === 'workspace' ? 'is-on' : ''}`} onClick={() => setSubTab('workspace')}>
          <FolderOpen size={14} /> {t.tabWorkspace}
        </button>
        <button class={`subtab ${subTab === 'stats' ? 'is-on' : ''}`} onClick={() => setSubTab('stats')}>
          <BarChart3 size={14} /> {t.tabStats}
        </button>
      </div>

      {subTab === 'editor' && (
        <>
          <div class="toolbar">
            <div class="actions-row">
              <button class="btn btn-sm" onClick={createNew}>
                <Plus size={14} /> {t.newScript}
              </button>
              <button class={`btn btn-sm ${runOnceMode ? 'btn-cobalt' : ''}`} onClick={openRunOnce}>
                <Sparkles size={13} /> {t.runOnce}
              </button>
              {!runOnceMode && (
                <button class="btn btn-sm" onClick={saveScript}>
                  <Save size={13} /> {t.save}
                </button>
              )}
              {selectedScript && (
                <button
                  class={`btn btn-sm ${showVersions ? 'btn-cobalt' : ''}`}
                  onClick={() => setShowVersions((v) => !v)}
                >
                  <HistoryIcon size={13} /> {t.versionHistory} ({versions.length})
                </button>
              )}
            </div>
            <button class="btn btn-primary" disabled={runningAlts.length === 0 || !content.trim()} onClick={pushNow}>
              <Send size={14} /> {t.pushNow} ({runningAlts.length})
            </button>
          </div>

          <div class="scripts-layout">
            <div class="panel" style={{ padding: '12px' }}>
              <div style={{ fontSize: '12px', fontWeight: 700, color: 'var(--ink-3)', textTransform: 'uppercase' }}>
                Thư viện ({scripts.length})
              </div>
              <div class="script-list">
                {scripts.map((s) => (
                  <button
                    key={s.id}
                    class={`script-item ${!runOnceMode && selectedId === s.id ? 'is-on' : ''}`}
                    onClick={() => {
                      setRunOnceMode(false);
                      setSelectedId(s.id);
                      setName(s.name);
                      setDescription(s.description);
                      setContent(s.content);
                    }}
                  >
                    <strong>{s.name}</strong>
                    <span>
                      {s.description || `${s.content.length} ký tự`}
                      {s.versions?.length ? ` · ${s.versions.length}v` : ''}
                    </span>
                  </button>
                ))}
              </div>
            </div>

            <div class="panel" style={{ gap: '12px' }}>
              {!runOnceMode && (
                <div class="form-grid">
                  <div class="field">
                    <label>Tên Script</label>
                    <input class="input" value={name} onInput={(e) => setName((e.target as HTMLInputElement).value)} />
                  </div>
                  <div class="field">
                    <label>Mô tả ngắn</label>
                    <input class="input" value={description} onInput={(e) => setDescription((e.target as HTMLInputElement).value)} />
                  </div>
                </div>
              )}

              <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: '8px', flexWrap: 'wrap' }}>
                <div style={{ display: 'flex', alignItems: 'center', gap: '8px', flexWrap: 'wrap' }}>
                  <span style={{ fontSize: '12px', color: 'var(--ink-3)', fontWeight: 700 }}>Đẩy tới:</span>
                  <select
                    class="select"
                    style={{ width: '185px', padding: '5px 8px' }}
                    value={targetType}
                    onChange={(e) => {
                      const v = (e.target as HTMLSelectElement).value as 'all' | 'group' | 'alt';
                      setTargetType(v);
                      setTargetId('');
                    }}
                  >
                    <option value="all">{t.targetAll} ({runningAlts.length})</option>
                    <option value="group">{t.targetGroup}</option>
                    <option value="alt">{t.targetAlt}</option>
                  </select>

                  {targetType === 'group' && (
                    <select
                      class="select"
                      style={{ width: '180px', padding: '5px 8px' }}
                      value={targetId || groups[0]?.id || ''}
                      onChange={(e) => setTargetId((e.target as HTMLSelectElement).value)}
                    >
                      {groups.map((g) => (
                        <option key={g.id} value={g.id}>
                          {g.name}
                        </option>
                      ))}
                    </select>
                  )}

                  {targetType === 'alt' && (
                    <select
                      class="select"
                      style={{ width: '195px', padding: '5px 8px' }}
                      value={targetId || runningAlts[0]?.id || ''}
                      onChange={(e) => setTargetId((e.target as HTMLSelectElement).value)}
                    >
                      {runningAlts.length === 0 ? (
                        <option value="">{t.noRunningForPush}</option>
                      ) : (
                        runningAlts.map((a) => (
                          <option key={a.id} value={a.id}>
                            {a.displayName || a.username}
                          </option>
                        ))
                      )}
                    </select>
                  )}
                </div>

                {!runOnceMode && selectedId && selectedId !== '__new__' && (
                  <button
                    class="btn btn-xs btn-danger"
                    onClick={() => postHost({ type: 'deleteScript', id: selectedId })}
                  >
                    <Trash2 size={12} /> {t.remove}
                  </button>
                )}
              </div>

              {showVersions && selectedScript && (
                <div class="modal-section">
                  <div class="modal-section-title">
                    <span>{t.versionHistory} — {selectedScript.name}</span>
                  </div>
                  {versions.length === 0 ? (
                    <span style={{ fontSize: '12px', color: 'var(--ink-3)' }}>
                      Chưa có phiên bản cũ nào được lưu.
                    </span>
                  ) : (
                    <div style={{ display: 'flex', flexDirection: 'column', gap: '5px', maxHeight: '160px', overflowY: 'auto' }}>
                      {versions.map((v) => (
                        <div
                          key={v.id}
                          style={{
                            display: 'flex',
                            alignItems: 'center',
                            justifyContent: 'space-between',
                            padding: '5px 9px',
                            borderRadius: 'var(--r-s)',
                            background: 'var(--panel)',
                            border: '1px solid var(--line)',
                            fontSize: '12px',
                          }}
                        >
                          <span class="mono">
                            {new Date(v.savedUtc).toLocaleString()} · {v.content.length} ký tự
                          </span>
                          <button
                            class="btn btn-xs"
                            onClick={() => {
                              postHost({ type: 'restoreScriptVersion', scriptId: selectedScript.id, versionId: v.id });
                              setContent(v.content);
                            }}
                          >
                            <RotateCcw size={12} /> {t.restoreVersion}
                          </button>
                        </div>
                      ))}
                    </div>
                  )}
                </div>
              )}

              <textarea
                class="textarea selectable"
                style={{ minHeight: '350px', flex: 1 }}
                spellcheck={false}
                value={content}
                onInput={(e) => setContent((e.target as HTMLTextAreaElement).value)}
              />
            </div>
          </div>
        </>
      )}

      {subTab === 'workspace' && (
        <div class="scripts-layout">
          <div class="panel" style={{ padding: '12px' }}>
            <div class="field">
              <label>{t.group}</label>
              <select
                class="select"
                value={wsGroupId}
                onChange={(e) => setWsGroupId((e.target as HTMLSelectElement).value)}
              >
                {groups.map((g) => (
                  <option key={g.id} value={g.id}>
                    {g.name}
                  </option>
                ))}
              </select>
            </div>
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: '12px', color: 'var(--ink-3)', fontWeight: 700 }}>
              <span>FILES ({wsFiles.length})</span>
              <button
                class="btn btn-xs"
                onClick={() => {
                  setWsPath('new_config.json');
                  setWsContent('{\n}\n');
                }}
              >
                <Plus size={12} /> Mới
              </button>
            </div>
            <div class="script-list">
              {wsFiles.length === 0 ? (
                <span style={{ fontSize: '12px', color: 'var(--ink-3)', padding: '6px 2px' }}>
                  Workspace đang trống.
                </span>
              ) : (
                wsFiles.map((f) => (
                  <button
                    key={f.path}
                    class={`script-item ${wsPath === f.path ? 'is-on' : ''}`}
                    onClick={() => postHost({ type: 'readWorkspace', groupId: wsGroupId, path: f.path })}
                  >
                    <strong style={{ display: 'flex', alignItems: 'center', gap: '5px' }}>
                      <FileText size={13} /> {f.path}
                    </strong>
                    <span>{f.sizeBytes} bytes</span>
                  </button>
                ))
              )}
            </div>
          </div>

          <div class="panel" style={{ gap: '10px' }}>
            <div style={{ display: 'flex', gap: '8px', alignItems: 'center' }}>
              <input
                class="input mono"
                style={{ flex: 1 }}
                placeholder="config.json"
                value={wsPath}
                onInput={(e) => setWsPath((e.target as HTMLInputElement).value)}
              />
              <button
                class="btn btn-primary"
                disabled={!wsGroupId || !wsPath.trim()}
                onClick={() => postHost({ type: 'writeWorkspace', groupId: wsGroupId, path: wsPath.trim(), content: wsContent })}
              >
                <Save size={14} /> {t.save}
              </button>
              <button
                class="btn btn-danger"
                disabled={!wsGroupId || !wsPath.trim()}
                onClick={() => postHost({ type: 'deleteWorkspace', groupId: wsGroupId, path: wsPath.trim() })}
              >
                <Trash2 size={14} />
              </button>
            </div>
            <textarea
              class="textarea selectable"
              style={{ minHeight: '370px', flex: 1 }}
              spellcheck={false}
              value={wsContent}
              onInput={(e) => setWsContent((e.target as HTMLTextAreaElement).value)}
            />
          </div>
        </div>
      )}

      {subTab === 'stats' && (
        <TrackStatsPage
          accounts={accounts}
          groups={groups}
          live={live}
          streamMode={streamMode}
          t={t}
        />
      )}
    </div>
  );
}
