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
} from 'lucide-preact';
import { AccountItem, GroupItem, LiveAltState, ScriptItem, WorkspaceFileItem } from '../types';
import { Dict } from '../i18n';
import { onHostMessage, postHost } from '../bridge';

interface Props {
  scripts: ScriptItem[];
  accounts: AccountItem[];
  groups: GroupItem[];
  live: Record<string, LiveAltState>;
  t: Dict;
  lastSavedId: string;
}

export function ScriptsPage({ scripts, accounts, groups, live, t, lastSavedId }: Props) {
  const [subTab, setSubTab] = useState<'editor' | 'workspace'>('editor');
  const [selectedId, setSelectedId] = useState<string>(scripts[0]?.id ?? '__new__');
  const [name, setName] = useState(scripts[0]?.name ?? 'My Farm Script');
  const [description, setDescription] = useState(scripts[0]?.description ?? '');
  const [content, setContent] = useState(
    scripts[0]?.content ?? '-- Write Luau code here\nprint("Hello from RoFarm!", game.PlaceId)\n',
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
    setName('New Script ' + (scripts.length + 1));
    setDescription('Custom headless Luau script');
    setContent(
      '--[==[@wservice.boot\nreturn function(B)\n  B.world.drop("Workspace.Effects")\nend\n]==]\nlocal Players = game:GetService("Players")\nlocal lp = Players.LocalPlayer\nWService.track("status", "Farming")\nprint("Running on", lp and lp.Name or "LocalPlayer", "PlaceId:", game.PlaceId)\n',
    );
  };

  const openRunOnce = () => {
    setRunOnceMode(true);
    setSelectedId('__new__');
    setName('Scratch Snippet');
    setDescription('One-shot push (not saved to library)');
    setContent('-- Run Once scratch snippet\nprint("PlaceId:", game.PlaceId, "Players:", #game.Players:GetPlayers())\n');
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
        <div class="actions-row">
          <div class="segmented">
            <button class={subTab === 'editor' ? 'is-on' : ''} onClick={() => setSubTab('editor')}>
              <Code2 size={13} /> {t.tabEditor}
            </button>
            <button class={subTab === 'workspace' ? 'is-on' : ''} onClick={() => setSubTab('workspace')}>
              <FolderOpen size={13} /> {t.tabWorkspace}
            </button>
          </div>
        </div>
      </div>

      {subTab === 'editor' ? (
        <>
          <div class="toolbar">
            <div class="actions-row">
              <button class="btn btn-sm" onClick={createNew}>
                <Plus size={14} /> {t.newScript}
              </button>
              <button class={`btn btn-sm ${runOnceMode ? 'btn-primary' : ''}`} onClick={openRunOnce}>
                <Sparkles size={14} /> {t.runOnce}
              </button>
              {!runOnceMode && (
                <button class="btn btn-sm" onClick={saveScript}>
                  <Save size={14} /> {t.save}
                </button>
              )}
              {selectedScript && (
                <button
                  class={`btn btn-sm ${showVersions ? 'btn-primary' : ''}`}
                  onClick={() => setShowVersions((v) => !v)}
                >
                  <HistoryIcon size={14} /> {t.versionHistory} ({versions.length})
                </button>
              )}
            </div>
            <button class="btn btn-primary" disabled={runningAlts.length === 0 || !content.trim()} onClick={pushNow}>
              <Send size={15} /> {t.pushNow} ({runningAlts.length})
            </button>
          </div>

          <div class="scripts-layout">
            <div class="panel" style={{ padding: '12px' }}>
              <div style={{ display: 'flex', alignItems: 'center', gap: '6px', fontSize: '12.5px', fontWeight: 700, color: 'var(--ink-2)' }}>
                <Code2 size={15} /> Library ({scripts.length})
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
                      {s.description || `${s.content.length} chars`}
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
                    <label>Script Name</label>
                    <input class="input" value={name} onInput={(e) => setName((e.target as HTMLInputElement).value)} />
                  </div>
                  <div class="field">
                    <label>Description</label>
                    <input class="input" value={description} onInput={(e) => setDescription((e.target as HTMLInputElement).value)} />
                  </div>
                </div>
              )}

              <div class="toolbar" style={{ padding: '8px 12px' }}>
                <div style={{ display: 'flex', alignItems: 'center', gap: '8px', flexWrap: 'wrap' }}>
                  <span style={{ fontSize: '12px', color: 'var(--ink-3)', fontWeight: 600 }}>Target:</span>
                  <select
                    class="select"
                    style={{ width: '175px', padding: '5px 8px' }}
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
                      style={{ width: '185px', padding: '5px 8px' }}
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
                            {a.displayName || a.username} (:{live[a.id]?.execPort})
                          </option>
                        ))
                      )}
                    </select>
                  )}
                </div>

                {!runOnceMode && selectedId && selectedId !== '__new__' && (
                  <button
                    class="btn btn-sm btn-danger"
                    onClick={() => postHost({ type: 'deleteScript', id: selectedId })}
                  >
                    <Trash2 size={13} /> Delete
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
                      No previous revisions saved yet. Saving edits creates automatic snapshots (up to 20).
                    </span>
                  ) : (
                    <div style={{ display: 'flex', flexDirection: 'column', gap: '6px', maxHeight: '180px', overflowY: 'auto' }}>
                      {versions.map((v) => (
                        <div
                          key={v.id}
                          style={{
                            display: 'flex',
                            alignItems: 'center',
                            justifyContent: 'space-between',
                            padding: '6px 10px',
                            borderRadius: 'var(--r-s)',
                            background: 'var(--bg)',
                            border: '1px solid var(--line)',
                            fontSize: '12px',
                          }}
                        >
                          <span style={{ fontFamily: 'var(--font-mono)' }}>
                            {new Date(v.savedUtc).toLocaleString()} · {v.content.length} chars
                          </span>
                          <button
                            class="btn btn-sm"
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
                style={{ minHeight: '360px', flex: 1 }}
                spellcheck={false}
                value={content}
                onInput={(e) => setContent((e.target as HTMLTextAreaElement).value)}
              />
            </div>
          </div>
        </>
      ) : (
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
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', fontSize: '12px', color: 'var(--ink-2)', fontWeight: 700 }}>
              <span>Files ({wsFiles.length})</span>
              <button
                class="btn btn-sm"
                onClick={() => {
                  setWsPath('new_config.json');
                  setWsContent('{\n}\n');
                }}
              >
                <Plus size={12} /> New
              </button>
            </div>
            <div class="script-list">
              {wsFiles.length === 0 ? (
                <span style={{ fontSize: '12px', color: 'var(--ink-3)', padding: '8px 4px' }}>
                  Workspace is empty. Files saved here are shared by readfile() / writefile() across all accounts in this folder.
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
                class="input"
                style={{ fontFamily: 'var(--font-mono)', flex: 1 }}
                placeholder="config.json or notes/targets.txt"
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
              style={{ minHeight: '380px', flex: 1 }}
              spellcheck={false}
              value={wsContent}
              onInput={(e) => setWsContent((e.target as HTMLTextAreaElement).value)}
            />
          </div>
        </div>
      )}
    </div>
  );
}
