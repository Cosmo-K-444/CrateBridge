import { useCallback, useEffect, useState } from 'react';
import { BrowseTab } from './components/BrowseTab';
import { MountsTab } from './components/MountsTab';
import { SystemTab } from './components/SystemTab';
import { TagsTab } from './components/TagsTab';
import type {
  BrowseResponse,
  DriveEntry,
  LocalDrive,
  StatusBannerMsg,
  StatusResponse,
  TabId,
  TagSummary,
} from './types';

function readBootVersion(): string {
  const v = document.body.getAttribute('data-cb-version') || '';
  return v.startsWith('__') ? '' : v;
}

interface HistoryEntry {
  driveId: string;
  relPath: string;
}

export default function App() {
  const [status, setStatus] = useState<StatusResponse | null>(null);
  const [tags, setTags] = useState<TagSummary[]>([]);
  const [drives, setDrives] = useState<LocalDrive[]>([]);
  const [activeTab, setActiveTab] = useState<TabId>('mounts');
  const [activeDriveId, setActiveDriveId] = useState('');
  const [activeDrivePath, setActiveDrivePath] = useState('');
  const [browseHistory, setBrowseHistory] = useState<HistoryEntry[]>([]);
  const [browseEntries, setBrowseEntries] = useState<DriveEntry[]>([]);
  const [browseMsg, setBrowseMsg] = useState<StatusBannerMsg>({ text: '', tone: '' });

  const refreshStatus = useCallback(async () => {
    const res = await fetch('/api/status');
    if (!res.ok) return;
    const data = (await res.json()) as StatusResponse;
    setStatus(data);
  }, []);

  const refreshTags = useCallback(async () => {
    const res = await fetch('/api/tags');
    if (!res.ok) return;
    const data = (await res.json()) as { ok: boolean; tags?: TagSummary[] };
    setTags(data.tags || []);
  }, []);

  const refreshDrives = useCallback(async () => {
    const res = await fetch('/api/drives');
    if (!res.ok) return;
    const data = (await res.json()) as { ok: boolean; drives?: LocalDrive[] };
    const nextDrives = data.drives || [];
    setDrives(nextDrives);
    setActiveTab((prevTab) => {
      if (prevTab !== 'browse') return prevTab;
      if (activeDriveId === '__screenshots__') return 'browse';
      return nextDrives.some((d) => d.id === activeDriveId) ? 'browse' : 'mounts';
    });
  }, [activeDriveId]);

  const openDriveFolder = useCallback(
    async (driveId: string, relPath: string, pushHistory = true) => {
      if (
        pushHistory &&
        activeTab === 'browse' &&
        activeDriveId &&
        (activeDriveId !== driveId || activeDrivePath !== relPath)
      ) {
        setBrowseHistory((prev) => [
          ...prev.slice(-63),
          { driveId: activeDriveId, relPath: activeDrivePath },
        ]);
      }
      setActiveDriveId(driveId);
      setActiveDrivePath(relPath);
      setActiveTab('browse');
      setBrowseMsg({ text: '', tone: '' });
      const res = await fetch(
        `/api/drives/list?drive=${encodeURIComponent(driveId)}&path=${encodeURIComponent(relPath)}`,
      );
      const data = (await res.json().catch(() => ({ ok: false, error: 'Browse failed' }))) as BrowseResponse;
      if (!res.ok || !data.ok) {
        setBrowseEntries([]);
        setBrowseMsg({ text: data.error || 'Browse failed', tone: 'err' });
        return;
      }
      setActiveDrivePath(data.rel_path || '');
      setBrowseEntries(data.entries || []);
    },
    [activeTab, activeDriveId, activeDrivePath],
  );

  const navigateBack = useCallback(async () => {
    if (browseHistory.length === 0) return;
    const prev = browseHistory[browseHistory.length - 1];
    setBrowseHistory((h) => h.slice(0, -1));
    await openDriveFolder(prev.driveId, prev.relPath, false);
  }, [browseHistory, openDriveFolder]);

  useEffect(() => {
    const refreshAll = async () => {
      await Promise.all([refreshStatus(), refreshTags(), refreshDrives()]);
    };
    void refreshAll();
    const timer = window.setInterval(() => void refreshAll(), 4000);
    return () => window.clearInterval(timer);
  }, [refreshStatus, refreshTags, refreshDrives]);

  const versionText = status?.version || readBootVersion();
  const activeDrive: LocalDrive | null =
    activeDriveId === '__screenshots__'
      ? {
          id: '__screenshots__',
          label: 'Screenshots',
          read_only: false,
          has_space_info: false,
          free_bytes: 0,
          total_bytes: 0,
        }
      : drives.find((d) => d.id === activeDriveId) || null;
  const connectedCount = status?.profiles.filter((p) => p.connected).length || 0;

  return (
    <div className="app">
      <header className="transport">
        <div className="brand-row">
          <img
            className="brand-logo"
            alt="CRATEBRIDGE"
            width={500}
            height={42}
            src="data:image/png;base64,__CB_LOGO__"
          />
          {versionText && (
            <span id="hdrVer" className="badge">
              v{versionText}
            </span>
          )}
        </div>

        <div className="row wrap">
          <span className={`badge${connectedCount > 0 ? ' ok' : ''}`}>
            Mounts: {connectedCount}
          </span>
          <span className={`badge${status?.vault_unlocked ? ' ok' : ' warn-badge'}`}>
            Vault: {status?.vault_unlocked ? 'Unlocked' : 'Locked'}
          </span>
          {status?.lan_ip && <span className="badge">{status.lan_ip}</span>}
        </div>
      </header>

      <div className="shell">
        <aside className="sidebar" id="sidebarNav">
          <div id="driveNavList" className="drive-nav-list">
            {drives.map((d) => (
              <button
                key={d.id}
                type="button"
                data-drive={d.id}
                className={`sidebar-page${activeTab === 'browse' && activeDriveId === d.id ? ' active' : ''}`}
                onClick={() => void openDriveFolder(d.id, '')}
              >
                <span className="side-drv-lbl">{d.label}</span>
                {d.read_only && <span className="badge">RO</span>}
              </button>
            ))}
          </div>

          <div className="side-div" />

          <button
            type="button"
            data-tab="mounts"
            className={`sidebar-page${activeTab === 'mounts' ? ' active' : ''}`}
            onClick={() => setActiveTab('mounts')}
          >
            Mounts
          </button>
          <button
            type="button"
            data-tab="tags"
            className={`sidebar-page${activeTab === 'tags' ? ' active' : ''}`}
            onClick={() => setActiveTab('tags')}
          >
            Tags
          </button>
          <button
            type="button"
            data-tab="screenshots"
            className={`sidebar-page${activeTab === 'browse' && activeDriveId === '__screenshots__' ? ' active' : ''}`}
            onClick={() => void openDriveFolder('__screenshots__', '')}
          >
            Screenshots
          </button>
          <button
            type="button"
            data-tab="system"
            className={`sidebar-page${activeTab === 'system' ? ' active' : ''}`}
            onClick={() => setActiveTab('system')}
          >
            System
          </button>
        </aside>

        <main className="page-area">
          {activeTab === 'mounts' && (
            <MountsTab
              profiles={status?.profiles || []}
              connectionHistory={status?.connection_history || []}
              onRefreshStatus={refreshStatus}
            />
          )}
          {activeTab === 'tags' && <TagsTab tags={tags} onRefreshTags={refreshTags} />}
          {activeTab === 'system' && (
            <SystemTab status={status} onRefreshStatus={refreshStatus} />
          )}
          {activeTab === 'browse' && activeDrive && (
            <BrowseTab
              drive={activeDrive}
              relPath={activeDrivePath}
              entries={browseEntries}
              canGoBack={browseHistory.length > 0}
              msg={browseMsg}
              onGoBack={navigateBack}
              onOpenFolder={openDriveFolder}
              onSetMsg={setBrowseMsg}
            />
          )}
        </main>
      </div>
    </div>
  );
}
