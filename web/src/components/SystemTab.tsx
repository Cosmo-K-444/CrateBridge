import { useState } from 'react';
import type { StatusBannerMsg, StatusResponse } from '../types';

interface Props {
  status: StatusResponse | null;
  onRefreshStatus: () => Promise<void>;
}

export function SystemTab({ status, onRefreshStatus }: Props) {
  const [pin, setPin] = useState('');
  const [showPin, setShowPin] = useState(false);
  const [msg, setMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });

  const unlock = async () => {
    const cur = pin;
    setShowPin(false);
    const res = await fetch('/api/vault/unlock', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ passphrase: cur }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    setMsg({ text: res.ok ? 'Vault unlocked.' : data.error || 'Unlock failed', tone: res.ok ? '' : 'err' });
    await onRefreshStatus();
  };

  const lock = async () => {
    setShowPin(false);
    const res = await fetch('/api/vault/lock', { method: 'POST' });
    setMsg({ text: res.ok ? 'Vault locked.' : 'Lock failed', tone: res.ok ? '' : 'err' });
    await onRefreshStatus();
  };

  return (
    <section id="tabSystem" className="phase2-grid">
      <div className="panel">
        <div className="panel-head">
          <h2>Encrypted Credential Vault</h2>
          <span className={`badge${status?.vault_unlocked ? ' ok' : ''}`}>
            {status?.vault_unlocked ? 'UNLOCKED' : 'LOCKED'}
          </span>
        </div>
        <div className="row wrap">
          <input
            id="vaultPin"
            type={showPin ? 'text' : 'password'}
            placeholder="PIN / passphrase"
            style={{ flex: 1, minWidth: '180px' }}
            value={pin}
            onChange={(e) => setPin(e.target.value)}
          />
          <button type="button" id="vaultPinEye" onClick={() => setShowPin((v) => !v)}>
            {showPin ? 'Hide' : 'Show'}
          </button>
          <button type="button" className="primary" onClick={() => void unlock()}>
            Unlock
          </button>
          <button type="button" onClick={() => void lock()}>
            Lock
          </button>
        </div>
        {msg.text && <div className={`msg ${msg.tone}`}>{msg.text}</div>}
      </div>

      <div className="panel">
        <div className="panel-head">
          <h2>Device Status</h2>
        </div>
        <div className="kv">
          <div className="k">Version</div>
          <div>{status?.version || '-'}</div>
          <div className="k">Mode</div>
          <div>{status?.mode || '-'}</div>
          <div className="k">LAN IP</div>
          <div>{status?.lan_ip || '-'}</div>
          <div className="k">Don&apos;t Ask Again</div>
          <div>{status?.vault_dont_ask_again ? 'On' : 'Off'}</div>
        </div>
      </div>
    </section>
  );
}
