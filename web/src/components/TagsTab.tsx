import { useRef, useState } from 'react';
import type { StatusBannerMsg, TagSummary } from '../types';

interface Props {
  tags: TagSummary[];
  onRefreshTags: () => Promise<void>;
}

export function TagsTab({ tags, onRefreshTags }: Props) {
  const [newName, setNewName] = useState('');
  const [crudMsg, setCrudMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });
  const [jsonMsg, setJsonMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });
  const [peerMsg, setPeerMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });
  const [peerIp, setPeerIp] = useState('');
  const [renameKey, setRenameKey] = useState('');
  const [renameVal, setRenameVal] = useState('');
  const [deleteKey, setDeleteKey] = useState('');
  const fileRef = useRef<HTMLInputElement | null>(null);

  const createTag = async () => {
    const name = newName.trim();
    if (!name) {
      setCrudMsg({ text: 'Tag name required.', tone: 'err' });
      return;
    }
    const res = await fetch('/api/tags', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ name }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setCrudMsg({ text: data.error || 'Create failed', tone: 'err' });
      return;
    }
    setNewName('');
    setCrudMsg({ text: `Created #${data.name}`, tone: '' });
    await onRefreshTags();
  };

  const saveRename = async (oldKey: string) => {
    const res = await fetch('/api/tags/rename', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ old_key: oldKey, new_name: renameVal.trim() }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setCrudMsg({ text: data.error || 'Rename failed', tone: 'err' });
      return;
    }
    setRenameKey('');
    setCrudMsg({ text: 'Tag renamed.', tone: '' });
    await onRefreshTags();
  };

  const confirmDelete = async (key: string) => {
    setDeleteKey('');
    const res = await fetch('/api/tags/delete', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ key }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    setCrudMsg({
      text: res.ok ? 'Tag deleted.' : data.error || 'Delete failed',
      tone: res.ok ? '' : 'err',
    });
    await onRefreshTags();
  };

  const importJson = async () => {
    const file = fileRef.current?.files?.[0];
    if (!file) {
      setJsonMsg({ text: 'Choose a tags JSON file.', tone: 'err' });
      return;
    }
    const text = await file.text();
    const res = await fetch('/api/tags/import', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: text,
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setJsonMsg({ text: data.error || 'Import failed', tone: 'err' });
      return;
    }
    const rej = Number(data.paths_rejected || 0);
    setJsonMsg({
      text: `Merged ${data.entries_merged || 0} entries (${data.tags_merged || 0} tags, ${rej} rejected).`,
      tone: rej > 0 ? 'warn' : '',
    });
    if (fileRef.current) fileRef.current.value = '';
    await onRefreshTags();
  };

  const syncPeer = async () => {
    const peer = peerIp.trim();
    if (!peer) {
      setPeerMsg({ text: 'Peer IP / hostname required.', tone: 'err' });
      return;
    }
    setPeerMsg({ text: 'Syncing...', tone: '' });
    const res = await fetch('/api/tags/sync-peer', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ peer }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setPeerMsg({ text: data.error || 'Sync failed', tone: 'err' });
      return;
    }
    const rej = Number(data.paths_rejected || 0);
    setPeerMsg({
      text: `Synced ${data.entries_merged || 0} entries (${data.tags_merged || 0} tags, ${rej} rejected).`,
      tone: rej > 0 ? 'warn' : '',
    });
    await onRefreshTags();
  };

  return (
    <section id="tabTags" className="phase2-grid">
      <div className="panel">
        <div className="panel-head">
          <h2>Tags</h2>
        </div>
        <div className="row wrap">
          <input
            id="newTagInput"
            type="text"
            placeholder="New tag name"
            style={{ flex: 1, minWidth: '160px' }}
            value={newName}
            onChange={(e) => setNewName(e.target.value)}
          />
          <button type="button" id="createTagBtn" className="primary" onClick={() => void createTag()}>
            + New
          </button>
        </div>

        <div style={{ marginTop: '0.7rem' }}>
          {tags.length === 0 ? (
            <div className="item-meta">No tags yet.</div>
          ) : (
            tags.map((t) =>
              renameKey === t.key ? (
                <div key={t.key} className="tag-row">
                  <input
                    type="text"
                    style={{ flex: 1, minWidth: '140px' }}
                    value={renameVal}
                    onChange={(e) => setRenameVal(e.target.value)}
                  />
                  <div className="row">
                    <button type="button" className="primary" onClick={() => void saveRename(t.key)}>
                      Save
                    </button>
                    <button type="button" onClick={() => setRenameKey('')}>
                      Cancel
                    </button>
                  </div>
                </div>
              ) : (
                <div key={t.key} className="tag-row">
                  <div className="row">
                    <span className="tag-name">#{t.name}</span>
                    <span className="badge">{t.sample_count}</span>
                  </div>
                  <div className="row">
                    <button
                      type="button"
                      onClick={() => {
                        setRenameKey(t.key);
                        setRenameVal(t.name);
                        setDeleteKey('');
                      }}
                    >
                      Rename
                    </button>
                    {deleteKey === t.key ? (
                      <>
                        <button type="button" className="danger" onClick={() => void confirmDelete(t.key)}>
                          Confirm Delete
                        </button>
                        <button type="button" onClick={() => setDeleteKey('')}>
                          Cancel
                        </button>
                      </>
                    ) : (
                      <button
                        type="button"
                        className="danger"
                        onClick={() => {
                          setDeleteKey(t.key);
                          setRenameKey('');
                        }}
                      >
                        Delete
                      </button>
                    )}
                  </div>
                </div>
              ),
            )
          )}
        </div>
        {crudMsg.text && <div className={`msg ${crudMsg.tone}`}>{crudMsg.text}</div>}
      </div>

      <div style={{ display: 'grid', gap: '0.6rem' }}>
        <div className="panel">
          <div className="panel-head">
            <h2>Tags JSON</h2>
          </div>
          <div className="row wrap">
            <button
              type="button"
              id="exportTagsBtn"
              className="primary"
              onClick={() => {
                window.location.href = '/api/tags/export';
              }}
            >
              Export JSON
            </button>
          </div>
          <div className="row wrap" style={{ marginTop: '0.6rem' }}>
            <input
              ref={fileRef}
              id="tagsFile"
              className="file-input"
              type="file"
              accept=".json,application/json"
              style={{ flex: 1, minWidth: '180px' }}
            />
            <button type="button" id="importTagsBtn" onClick={() => void importJson()}>
              Import &amp; Merge
            </button>
          </div>
          {jsonMsg.text && <div className={`msg ${jsonMsg.tone}`}>{jsonMsg.text}</div>}
        </div>

        <div className="panel">
          <div className="panel-head">
            <h2>Sync from MPC</h2>
          </div>
          <div className="row wrap">
            <input
              id="peerIpInput"
              type="text"
              placeholder="Peer MPC IP / hostname"
              style={{ flex: 1, minWidth: '160px' }}
              value={peerIp}
              onChange={(e) => setPeerIp(e.target.value)}
            />
            <button type="button" id="syncPeerBtn" className="primary" onClick={() => void syncPeer()}>
              Sync
            </button>
          </div>
          {peerMsg.text && <div className={`msg ${peerMsg.tone}`}>{peerMsg.text}</div>}
        </div>
      </div>
    </section>
  );
}
