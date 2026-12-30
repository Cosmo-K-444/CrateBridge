import { useEffect, useState } from 'react';
import type { MountProfile, StatusBannerMsg } from '../types';

interface Props {
  profiles: MountProfile[];
  connectionHistory: string[];
  onRefreshStatus: () => Promise<void>;
}

export function MountsTab({ profiles, connectionHistory, onRefreshStatus }: Props) {
  const [editId, setEditId] = useState('');
  const [kind, setKind] = useState('smb');
  const [label, setLabel] = useState('');
  const [guest, setGuest] = useState(false);
  const [host, setHost] = useState('');
  const [port, setPort] = useState('');
  const [share, setShare] = useState('');
  const [subpath, setSubpath] = useState('');
  const [username, setUsername] = useState('');
  const [password, setPassword] = useState('');
  const [showPw, setShowPw] = useState(false);
  const [formMsg, setFormMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });
  const [listMsg, setListMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });
  const [pendingDelId, setPendingDelId] = useState('');

  useEffect(() => {
    if (guest) setShowPw(false);
  }, [guest]);

  const resetForm = () => {
    setEditId('');
    setKind('smb');
    setLabel('');
    setGuest(false);
    setHost('');
    setPort('');
    setShare('');
    setSubpath('');
    setUsername('');
    setPassword('');
    setShowPw(false);
  };

  const editProfile = (p: MountProfile) => {
    if (p.connected) return;
    setEditId(p.id);
    setKind(p.kind || 'smb');
    setLabel(p.label || '');
    setGuest(Boolean(p.guest));
    setHost(p.host || '');
    setPort(p.port > 0 ? String(p.port) : '');
    setShare(p.share || '');
    setSubpath(p.subpath || '');
    setUsername(p.username || '');
    setPassword('');
    setShowPw(false);
    setFormMsg({ text: '', tone: '' });
  };

  const saveProfile = async () => {
    const portRaw = port.trim();
    const portNum = portRaw ? Number(portRaw) : 0;
    if (portRaw && (!Number.isInteger(portNum) || portNum < 0 || portNum > 65535)) {
      setFormMsg({ text: 'Port must be 0..65535.', tone: 'err' });
      return;
    }
    const payload = {
      kind,
      label: label.trim(),
      guest,
      host: host.trim(),
      port: portNum,
      share: share.trim(),
      subpath: subpath.trim(),
      username: guest ? '' : username.trim(),
      password: guest ? '' : password,
    };
    if (!payload.host || !payload.share) {
      setFormMsg({ text: 'Host / IP and Share / Volume required.', tone: 'err' });
      return;
    }
    const url = editId ? `/api/profiles/${encodeURIComponent(editId)}` : '/api/profiles';
    const method = editId ? 'PUT' : 'POST';
    const res = await fetch(url, {
      method,
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setFormMsg({ text: data.error || 'Save failed', tone: 'err' });
      return;
    }
    setFormMsg({ text: editId ? 'Profile updated.' : 'Profile added.', tone: '' });
    resetForm();
    await onRefreshStatus();
  };

  const postAction = async (url: string, method: string, okText: string) => {
    const res = await fetch(url, {
      method,
      headers: { 'Content-Type': 'application/json' },
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setListMsg({ text: data.error || 'Request failed', tone: 'err' });
      return false;
    }
    setListMsg({ text: okText, tone: '' });
    await onRefreshStatus();
    return true;
  };

  return (
    <section id="tabMounts" className="phase2-grid">
      <div className="panel">
        <div className="panel-head">
          <h2>{editId ? `Edit Mount (${editId})` : 'Add Mount Profile'}</h2>
        </div>
        <label htmlFor="kind">Protocol</label>
        <select id="kind" value={kind} onChange={(e) => setKind(e.target.value)}>
          <option value="smb">SMB2/3</option>
        </select>

        <label htmlFor="labelInput">Label</label>
        <input
          id="labelInput"
          type="text"
          placeholder="StudioNAS"
          value={label}
          onChange={(e) => setLabel(e.target.value)}
        />

        <label className="chk">
          <input id="guest" type="checkbox" checked={guest} onChange={(e) => setGuest(e.target.checked)} />
          Guest
        </label>

        <div className="three-col">
          <div>
            <label htmlFor="host">Host / IP</label>
            <input
              id="host"
              type="text"
              placeholder="NAS IP / hostname"
              value={host}
              onChange={(e) => setHost(e.target.value)}
            />
          </div>
          <div>
            <label htmlFor="portInput">Port</label>
            <input
              id="portInput"
              type="number"
              min={0}
              max={65535}
              placeholder="445"
              value={port}
              onChange={(e) => setPort(e.target.value)}
            />
          </div>
        </div>

        <div className="two-col">
          <div>
            <label htmlFor="share">Share / Volume</label>
            <input
              id="share"
              type="text"
              placeholder="Samples"
              value={share}
              onChange={(e) => setShare(e.target.value)}
            />
          </div>
          <div>
            <label htmlFor="subpath">Folder / Subpath</label>
            <input
              id="subpath"
              type="text"
              placeholder="optional"
              value={subpath}
              onChange={(e) => setSubpath(e.target.value)}
            />
          </div>
        </div>

        <label htmlFor="username">Username</label>
        <input
          id="username"
          type="text"
          placeholder="username"
          disabled={guest}
          value={username}
          onChange={(e) => setUsername(e.target.value)}
        />

        <label htmlFor="password">Password</label>
        <div className="row">
          <input
            id="password"
            type={showPw && !guest ? 'text' : 'password'}
            placeholder="blank keeps saved"
            disabled={guest}
            style={{ flex: 1 }}
            value={password}
            onChange={(e) => setPassword(e.target.value)}
          />
          <button
            type="button"
            id="passwordEye"
            disabled={guest}
            onClick={() => setShowPw((v) => !v)}
          >
            {showPw ? 'Hide' : 'Show'}
          </button>
        </div>

        <div className="row" style={{ marginTop: '0.7rem' }}>
          <button type="button" id="saveProfileBtn" className="primary" onClick={() => void saveProfile()}>
            Save Profile
          </button>
          {editId && (
            <button type="button" id="cancelEditBtn" onClick={resetForm}>
              Cancel Edit
            </button>
          )}
        </div>
        {formMsg.text && <div className={`msg ${formMsg.tone}`}>{formMsg.text}</div>}
      </div>

      <div style={{ display: 'grid', gap: '0.6rem' }}>
        <div className="panel">
          <div className="panel-head">
            <h2>Saved Mounts</h2>
          </div>
          <div id="mountList">
            {profiles.length === 0 ? (
              <div className="item-meta">No saved mounts.</div>
            ) : (
              profiles.map((p) => {
                const title = p.label || `${p.host}/${p.share}`;
                const portTxt = p.port > 0 ? `:${p.port}` : '';
                const subTxt = p.subpath ? `/${p.subpath}` : '';
                const userTxt = p.guest ? 'guest' : p.username;
                const isSelected = editId !== '' && editId === p.id;
                return (
                  <div key={p.id} className={`item-card${isSelected ? ' selected' : ''}`}>
                    <div className="item-top">
                      <strong>
                        [{p.kind}] {title}
                      </strong>
                      {p.connected && <span className="badge ok">Connected</span>}
                    </div>
                    <div className="item-meta">
                      {`${p.host}${portTxt}/${p.share}${subTxt}${userTxt ? ` · ${userTxt}` : ''}`}
                    </div>
                    <div className="row wrap" style={{ marginTop: '0.5rem' }}>
                      {p.connected ? (
                        <button
                          type="button"
                          onClick={() =>
                            void postAction(
                              `/api/profiles/${encodeURIComponent(p.id)}/disconnect`,
                              'POST',
                              'Disconnect queued.',
                            )
                          }
                        >
                          Disconnect
                        </button>
                      ) : (
                        <button
                          type="button"
                          className="primary"
                          onClick={() =>
                            void postAction(
                              `/api/profiles/${encodeURIComponent(p.id)}/connect`,
                              'POST',
                              'Connect queued.',
                            )
                          }
                        >
                          Connect
                        </button>
                      )}
                      <button type="button" disabled={p.connected} onClick={() => editProfile(p)}>
                        Edit
                      </button>
                      <button
                        type="button"
                        disabled={p.connected}
                        onClick={() =>
                          void postAction(
                            `/api/profiles/${encodeURIComponent(p.id)}/duplicate`,
                            'POST',
                            'Profile duplicated.',
                          )
                        }
                      >
                        Duplicate
                      </button>
                      {pendingDelId === p.id ? (
                        <>
                          <button
                            type="button"
                            className="danger"
                            onClick={async () => {
                              setPendingDelId('');
                              await postAction(
                                `/api/profiles/${encodeURIComponent(p.id)}`,
                                'DELETE',
                                'Profile removed.',
                              );
                            }}
                          >
                            Confirm Delete
                          </button>
                          <button type="button" onClick={() => setPendingDelId('')}>
                            Cancel
                          </button>
                        </>
                      ) : (
                        <button
                          type="button"
                          className="danger"
                          disabled={p.connected}
                          onClick={() => setPendingDelId(p.id)}
                        >
                          Delete
                        </button>
                      )}
                    </div>
                  </div>
                );
              })
            )}
          </div>
          {listMsg.text && <div className={`msg ${listMsg.tone}`}>{listMsg.text}</div>}
        </div>

        <div className="panel">
          <div className="panel-head">
            <h2>Connection History</h2>
          </div>
          <div id="connHistory" className="hist">
            {connectionHistory.length === 0 ? (
              <div>No events yet.</div>
            ) : (
              connectionHistory.map((line, i) => <div key={i}>{line}</div>)
            )}
          </div>
        </div>
      </div>
    </section>
  );
}
