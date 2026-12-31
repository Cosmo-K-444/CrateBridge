import { useEffect, useRef, useState } from 'react';
import type { DriveEntry, LocalDrive, StatusBannerMsg, UploadJob } from '../types';

interface Props {
  drive: LocalDrive;
  relPath: string;
  entries: DriveEntry[];
  canGoBack: boolean;
  msg: StatusBannerMsg;
  onGoBack: () => Promise<void>;
  onOpenFolder: (driveId: string, relPath: string, pushHistory?: boolean) => Promise<void>;
  onSetMsg: (msg: StatusBannerMsg) => void;
}

function fmtBytes(n: number): string {
  if (n >= 1024 * 1024 * 1024) return `${(n / (1024 * 1024 * 1024)).toFixed(1)} GB`;
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  if (n >= 1024) return `${Math.round(n / 1024)} KB`;
  return `${n} B`;
}

function fmtTime(sec: number): string {
  if (!(sec > 0)) return '-';
  const d = new Date(sec * 1000);
  if (Number.isNaN(d.getTime())) return '-';
  const p = (v: number) => (v < 10 ? `0${v}` : String(v));
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())} ${p(d.getHours())}:${p(d.getMinutes())}`;
}

function isAudioName(name: string): boolean {
  const dot = name.lastIndexOf('.');
  if (dot < 0) return false;
  const ext = name.slice(dot).toLowerCase();
  return ext === '.wav' || ext === '.aif' || ext === '.aiff' ||
         ext === '.flac' || ext === '.mp3' || ext === '.ogg';
}

function EntryIcon({ entry }: { entry: DriveEntry }) {
  if (entry.is_dir) {
    return (
      <svg className="entry-ico dir" viewBox="0 0 20 20" width="17" height="17" aria-hidden="true">
        <path
          fill="currentColor"
          d="M2.5 4.5A1.5 1.5 0 0 1 4 3h4l1.6 1.8H16A1.5 1.5 0 0 1 17.5 6.3v8.2A1.5 1.5 0 0 1 16 16H4a1.5 1.5 0 0 1-1.5-1.5z"
        />
      </svg>
    );
  }
  if (isAudioName(entry.name)) {
    return (
      <svg className="entry-ico audio" viewBox="0 0 20 20" width="17" height="17" aria-hidden="true">
        <path
          fill="none"
          stroke="currentColor"
          strokeWidth="1.6"
          strokeLinecap="round"
          strokeLinejoin="round"
          d="M8.5 14.5a2 2 0 1 1-4 0 2 2 0 0 1 4 0zm7-1.5a2 2 0 1 1-4 0 2 2 0 0 1 4 0zm-7 1.5V5.2l7-1.4v9.2"
        />
      </svg>
    );
  }
  return (
    <svg className="entry-ico file" viewBox="0 0 20 20" width="17" height="17" aria-hidden="true">
      <path
        fill="none"
        stroke="currentColor"
        strokeWidth="1.6"
        strokeLinejoin="round"
        d="M5 3.5h6.5L15.5 7.5v9H5z"
      />
    </svg>
  );
}

function isValidMoveTarget(sources: string[], destDir: string): boolean {
  return sources.every((src) => {
    const slash = src.lastIndexOf('/');
    const parent = slash >= 0 ? src.slice(0, slash) : '';
    if (parent === destDir) return false;
    if (destDir === src || destDir.startsWith(`${src}/`)) return false;
    return true;
  });
}

export function BrowseTab({
  drive,
  relPath,
  entries,
  canGoBack,
  msg,
  onGoBack,
  onOpenFolder,
  onSetMsg,
}: Props) {
  const [selectedIds, setSelectedIds] = useState<string[]>([]);
  const [anchorIndex, setAnchorIndex] = useState<number>(-1);
  const [dropActive, setDropActive] = useState(false);
  const [hoverCrumb, setHoverCrumb] = useState<string | null>(null);
  const [hoverRowId, setHoverRowId] = useState<string | null>(null);
  const [uploadJobs, setUploadJobs] = useState<UploadJob[]>([]);
  const [moveOpen, setMoveOpen] = useState(false);
  const [moveSources, setMoveSources] = useState<string[]>([]);
  const [moveDest, setMoveDest] = useState('');
  const [moveChooseDest, setMoveChooseDest] = useState(false);
  const [moveOverwrite, setMoveOverwrite] = useState(false);
  const [moveErr, setMoveErr] = useState('');
  const [deleteOpen, setDeleteOpen] = useState(false);
  const [deleteErr, setDeleteErr] = useState('');

  const uploadInputRef = useRef<HTMLInputElement | null>(null);
  const dragGhostRef = useRef<HTMLDivElement | null>(null);
  const dragMoveRef = useRef<string[]>([]);
  const prevNavRef = useRef({ driveId: '', relPath: '' });
  const nextJobIdRef = useRef(1);
  const activeContextRef = useRef({ driveId: drive.id, relPath });
  activeContextRef.current = { driveId: drive.id, relPath };

  useEffect(() => {
    const navChanged =
      prevNavRef.current.driveId !== drive.id ||
      prevNavRef.current.relPath !== relPath;
    prevNavRef.current = { driveId: drive.id, relPath };
    if (navChanged) {
      setSelectedIds([]);
      setAnchorIndex(-1);
      return;
    }
    const valid = new Set(entries.map((e) => e.id));
    setSelectedIds((prev) => prev.filter((id) => valid.has(id)));
  }, [drive.id, relPath, entries]);

  useEffect(() => {
    const activeCount = uploadJobs.filter((j) => j.state === 'uploading').length;
    if (activeCount >= 2) return;
    const next = uploadJobs.find((j) => j.state === 'queued');
    if (!next) return;

    const form = new FormData();
    form.append('file', next.file, next.name);
    const xhr = new XMLHttpRequest();
    const url =
      `/api/drives/upload?drive=${encodeURIComponent(next.driveId)}` +
      `&path=${encodeURIComponent(next.targetDir)}` +
      (next.overwrite ? '&overwrite=1' : '');

    setUploadJobs((prev) =>
      prev.map((j) => (j.id === next.id ? { ...j, state: 'uploading', pct: 0, xhr } : j)),
    );

    xhr.open('POST', url, true);
    xhr.upload.onprogress = (ev) => {
      if (ev.lengthComputable && ev.total > 0) {
        const pct = Math.round((ev.loaded / ev.total) * 100);
        setUploadJobs((prev) => prev.map((j) => (j.id === next.id ? { ...j, pct } : j)));
      }
    };
    xhr.onload = () => {
      if (xhr.status >= 200 && xhr.status < 300) {
        setUploadJobs((prev) =>
          prev.map((j) => (j.id === next.id ? { ...j, state: 'done', pct: 100, xhr: null } : j)),
        );
        if (
          activeContextRef.current.driveId === next.driveId &&
          activeContextRef.current.relPath === next.targetDir
        ) {
          void onOpenFolder(next.driveId, next.targetDir);
        }
      } else if (xhr.status === 409) {
        setUploadJobs((prev) =>
          prev.map((j) =>
            j.id === next.id ? { ...j, state: 'conflict', error: 'exists', xhr: null } : j,
          ),
        );
      } else {
        let errTxt = 'failed';
        try {
          errTxt = JSON.parse(xhr.responseText).error || errTxt;
        } catch {
          // keep default message
        }
        setUploadJobs((prev) =>
          prev.map((j) =>
            j.id === next.id ? { ...j, state: 'error', error: errTxt, xhr: null } : j,
          ),
        );
      }
    };
    xhr.onerror = () => {
      setUploadJobs((prev) =>
        prev.map((j) =>
          j.id === next.id ? { ...j, state: 'error', error: 'network error', xhr: null } : j,
        ),
      );
    };
    xhr.onabort = () => {
      setUploadJobs((prev) =>
        prev.map((j) => (j.id === next.id ? { ...j, state: 'cancelled', xhr: null } : j)),
      );
    };
    xhr.send(form);
  }, [uploadJobs, onOpenFolder]);

  const queueUploads = (files: FileList | null) => {
    if (drive.read_only || !files || files.length === 0) return;
    const added: UploadJob[] = Array.from(files).map((file) => ({
      id: nextJobIdRef.current++,
      driveId: drive.id,
      targetDir: relPath,
      file,
      name: file.name,
      pct: 0,
      state: 'queued',
      overwrite: false,
      error: '',
      xhr: null,
    }));
    setUploadJobs((prev) => [...prev, ...added]);
  };

  const parts = relPath ? relPath.split('/').filter(Boolean) : [];
  const crumbs: Array<{ label: string; path: string }> = [{ label: drive.label, path: '' }];
  let acc = '';
  for (const seg of parts) {
    acc = acc ? `${acc}/${seg}` : seg;
    crumbs.push({ label: seg, path: acc });
  }

  const moveDestOptions: Array<{ val: string; lbl: string }> = [];
  if (moveChooseDest) {
    if (relPath) {
      moveDestOptions.push({ val: '', lbl: '/' });
      const slash = relPath.lastIndexOf('/');
      if (slash >= 0) {
        const parent = relPath.slice(0, slash);
        moveDestOptions.push({ val: parent, lbl: `/${parent}` });
      }
    }
    for (const e of entries) {
      if (e.is_dir && isValidMoveTarget(moveSources, e.id)) {
        moveDestOptions.push({ val: e.id, lbl: `/${e.id}` });
      }
    }
  }

  const openMoveModal = (sources: string[], destDir: string, chooseDest: boolean) => {
    if (sources.length === 0) return;
    if (chooseDest) {
      const opts: Array<{ val: string; lbl: string }> = [];
      if (relPath) {
        opts.push({ val: '', lbl: '/' });
        const slash = relPath.lastIndexOf('/');
        if (slash >= 0) {
          const parent = relPath.slice(0, slash);
          opts.push({ val: parent, lbl: `/${parent}` });
        }
      }
      for (const e of entries) {
        if (e.is_dir && isValidMoveTarget(sources, e.id)) {
          opts.push({ val: e.id, lbl: `/${e.id}` });
        }
      }
      if (opts.length === 0) {
        onSetMsg({ text: 'No valid destination folder.', tone: 'err' });
        return;
      }
      setMoveDest(opts[0].val);
    } else {
      if (!isValidMoveTarget(sources, destDir)) {
        onSetMsg({ text: 'Invalid move destination.', tone: 'err' });
        return;
      }
      setMoveDest(destDir);
    }
    setMoveSources(sources);
    setMoveChooseDest(chooseDest);
    setMoveOverwrite(false);
    setMoveErr('');
    setMoveOpen(true);
  };

  const commitMove = async () => {
    if (moveSources.length === 0) return;
    if (!isValidMoveTarget(moveSources, moveDest)) {
      setMoveErr('Invalid destination folder.');
      return;
    }
    const res = await fetch('/api/drives/move', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        drive: drive.id,
        sources: moveSources,
        dest_dir: moveDest,
        overwrite: moveOverwrite,
      }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setMoveErr(data.error || 'Move failed');
      return;
    }
    setMoveOpen(false);
    setMoveSources([]);
    onSetMsg({ text: `Moved ${data.count || 0} item(s).`, tone: '' });
    await onOpenFolder(drive.id, relPath);
  };

  const commitDelete = async () => {
    const targets = entries.filter((e) => selectedIds.includes(e.id)).map((e) => e.id);
    if (targets.length === 0) return;
    const res = await fetch('/api/drives/delete', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ drive: drive.id, sources: targets }),
    });
    const data = await res.json().catch(() => ({ ok: false, error: 'invalid response' }));
    if (!res.ok) {
      setDeleteErr(data.error || 'Delete failed');
      return;
    }
    setDeleteOpen(false);
    setSelectedIds([]);
    setAnchorIndex(-1);
    onSetMsg({ text: `Deleted ${data.count || 0} item(s).`, tone: '' });
    await onOpenFolder(drive.id, relPath, false);
  };

  const handleRowClick = (
    ev: React.MouseEvent<HTMLTableRowElement>,
    entryId: string,
    rowIndex: number,
  ) => {
    if (ev.shiftKey && anchorIndex >= 0 && entries.length > 0) {
      const lo = Math.min(anchorIndex, rowIndex);
      const hi = Math.max(anchorIndex, rowIndex);
      const rangeIds = entries.slice(lo, hi + 1).map((e) => e.id);
      if (ev.ctrlKey || ev.metaKey) {
        setSelectedIds((prev) => Array.from(new Set([...prev, ...rangeIds])));
      } else {
        setSelectedIds(rangeIds);
      }
      return;
    }
    if (ev.ctrlKey || ev.metaKey) {
      setSelectedIds((prev) =>
        prev.includes(entryId) ? prev.filter((x) => x !== entryId) : [...prev, entryId],
      );
      setAnchorIndex(rowIndex);
      return;
    }
    setSelectedIds([entryId]);
    setAnchorIndex(rowIndex);
  };

  const selEntries = entries.filter((e) => selectedIds.includes(e.id));
  const hasFileSel = selEntries.some((e) => !e.is_dir);

  return (
    <section id="tabBrowse" className="panel">
      <div className="panel-head">
        <div className="row wrap">
          <h2>{drive.label}</h2>
          <span className="badge">{drive.read_only ? 'Read-Only' : 'Writable'}</span>
          {drive.has_space_info && (
            <span className="badge">{`${fmtBytes(drive.free_bytes)} / ${fmtBytes(drive.total_bytes)}`}</span>
          )}
        </div>

        <div className="row wrap">
          <button type="button" disabled={!canGoBack} onClick={() => void onGoBack()}>
            Back
          </button>
          <button
            type="button"
            disabled={!relPath}
            onClick={() => {
              const slash = relPath.lastIndexOf('/');
              const parent = slash >= 0 ? relPath.slice(0, slash) : '';
              void onOpenFolder(drive.id, parent);
            }}
          >
            Up
          </button>
          <button type="button" onClick={() => void onOpenFolder(drive.id, relPath, false)}>
            Refresh
          </button>
          <button
            type="button"
            disabled={!hasFileSel}
            onClick={() => {
              const firstFile = selEntries.find((e) => !e.is_dir);
              if (!firstFile) return;
              window.location.href = `/api/drives/download?drive=${encodeURIComponent(drive.id)}&path=${encodeURIComponent(firstFile.id)}`;
            }}
          >
            Download
          </button>
          <button
            type="button"
            disabled={selEntries.length < 2}
            onClick={() => {
              if (selEntries.length < 2) return;
              const zp = new URLSearchParams({ drive: drive.id });
              for (const s of selEntries) zp.append('path', s.id);
              window.location.href = `/api/drives/download-zip?${zp.toString()}`;
            }}
          >
            Download ZIP
          </button>
          <button
            type="button"
            disabled={drive.read_only || selEntries.length === 0}
            onClick={() =>
              openMoveModal(
                selEntries.map((e) => e.id),
                relPath,
                true,
              )
            }
          >
            Move to...
          </button>
          <button
            type="button"
            disabled={drive.read_only || selEntries.length === 0}
            onClick={() => {
              setDeleteErr('');
              setDeleteOpen(true);
            }}
          >
            Delete
          </button>
          <input
            ref={uploadInputRef}
            type="file"
            multiple
            style={{ display: 'none' }}
            onChange={(e) => {
              queueUploads(e.target.files);
              e.target.value = '';
            }}
          />
          <button
            type="button"
            className="primary"
            disabled={drive.read_only}
            onClick={() => uploadInputRef.current?.click()}
          >
            Upload...
          </button>
        </div>
      </div>

      <div id="browseBreadcrumbs" className="crumbs">
        {crumbs.map((c, idx) => (
          <span key={c.path} className="row" style={{ gap: '0.2rem' }}>
            {idx > 0 && <span className="crumb-sep">/</span>}
            <button
              type="button"
              className={`crumb-btn${hoverCrumb === c.path ? ' drop-hover' : ''}`}
              onClick={() => void onOpenFolder(drive.id, c.path)}
              onDragOver={(ev) => {
                const mv = dragMoveRef.current;
                if (mv.length > 0 && isValidMoveTarget(mv, c.path)) {
                  ev.preventDefault();
                  if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
                  setHoverCrumb(c.path);
                }
              }}
              onDragLeave={() => setHoverCrumb((prev) => (prev === c.path ? null : prev))}
              onDrop={(ev) => {
                setHoverCrumb(null);
                const mv = dragMoveRef.current.slice();
                if (mv.length > 0 && isValidMoveTarget(mv, c.path)) {
                  ev.preventDefault();
                  dragMoveRef.current = [];
                  openMoveModal(mv, c.path, false);
                }
              }}
            >
              {c.label}
            </button>
          </span>
        ))}
      </div>

      {!drive.read_only && (
        <div
          id="browseDropzone"
          className={`dropzone${dropActive ? ' active' : ''}`}
          onDragOver={(ev) => {
            if (ev.dataTransfer?.types && Array.from(ev.dataTransfer.types).includes('Files')) {
              ev.preventDefault();
              setDropActive(true);
            }
          }}
          onDragLeave={() => setDropActive(false)}
          onDrop={(ev) => {
            setDropActive(false);
            if (ev.dataTransfer?.files && ev.dataTransfer.files.length > 0) {
              ev.preventDefault();
              queueUploads(ev.dataTransfer.files);
            }
          }}
        >
          Drop files here
        </div>
      )}

      {uploadJobs.length > 0 && (
        <div id="browseUploadQueue" className="up-queue">
          {uploadJobs.map((u) => {
            const pct = Math.max(0, Math.min(100, Math.round(u.pct || 0)));
            const stTxt =
              u.state === 'uploading'
                ? `${pct}%`
                : u.state === 'error' && u.error
                  ? u.error
                  : u.state;
            return (
              <div key={u.id} className="up-row">
                <span className="up-name">{u.name}</span>
                <div className="up-bar">
                  <div className="up-fill" style={{ width: `${pct}%` }} />
                </div>
                <span className="up-st">{stTxt}</span>
                <div className="row">
                  {(u.state === 'queued' || u.state === 'uploading') && (
                    <button
                      type="button"
                      onClick={() => {
                        if (u.xhr) u.xhr.abort();
                        else {
                          setUploadJobs((prev) =>
                            prev.map((x) => (x.id === u.id ? { ...x, state: 'cancelled' } : x)),
                          );
                        }
                      }}
                    >
                      Cancel
                    </button>
                  )}
                  {u.state === 'conflict' && (
                    <>
                      <button
                        type="button"
                        className="primary"
                        onClick={() =>
                          setUploadJobs((prev) =>
                            prev.map((x) =>
                              x.id === u.id
                                ? { ...x, overwrite: true, state: 'queued', error: '' }
                                : x,
                            ),
                          )
                        }
                      >
                        Overwrite
                      </button>
                      <button
                        type="button"
                        onClick={() => setUploadJobs((prev) => prev.filter((x) => x.id !== u.id))}
                      >
                        Dismiss
                      </button>
                    </>
                  )}
                  {u.state !== 'queued' && u.state !== 'uploading' && u.state !== 'conflict' && (
                    <button
                      type="button"
                      onClick={() => setUploadJobs((prev) => prev.filter((x) => x.id !== u.id))}
                    >
                      Dismiss
                    </button>
                  )}
                </div>
              </div>
            );
          })}
        </div>
      )}

      {msg.text && <div className={`msg ${msg.tone}`}>{msg.text}</div>}

      <div className="tbl-wrap">
        <table className="browse-tbl">
          <thead>
            <tr>
              <th>Name</th>
              <th style={{ width: '96px' }}>Size</th>
              <th style={{ width: '148px' }}>Modified</th>
            </tr>
          </thead>
          <tbody>
            {entries.length === 0 ? (
              <tr>
                <td colSpan={3} className="item-meta">
                  Empty folder.
                </td>
              </tr>
            ) : (
              entries.map((entry, idx) => {
                const isSel = selectedIds.includes(entry.id);
                const isPartOfMultiSel =
                  selectedIds.length > 1 && selectedIds.includes(entry.id);
                const dragIds = isPartOfMultiSel ? selectedIds.slice() : [entry.id];
                const dragEntries = entries.filter((e) => dragIds.includes(e.id));
                const canDragZip = dragEntries.length >= 2;
                const canDragSingleFile =
                  dragEntries.length === 1 && !dragEntries[0].is_dir;
                const canDragOut = canDragSingleFile || canDragZip;
                const canDragMove = !drive.read_only;
                return (
                  <tr
                    key={entry.id}
                    draggable={canDragOut || canDragMove}
                    className={`${isSel ? 'selected' : ''}${hoverRowId === entry.id ? ' drop-hover' : ''}`}
                    onClick={(ev) => handleRowClick(ev, entry.id, idx)}
                    onDoubleClick={() => {
                      if (entry.is_dir) void onOpenFolder(drive.id, entry.id);
                    }}
                    onDragStart={(ev) => {
                      if (!canDragOut && !canDragMove) {
                        ev.preventDefault();
                        return;
                      }
                      window.getSelection()?.removeAllRanges();
                      const mv = canDragMove ? dragIds : [];
                      dragMoveRef.current = mv;
                      if (ev.dataTransfer) {
                        ev.dataTransfer.effectAllowed = canDragMove ? 'copyMove' : 'copy';
                        if (dragGhostRef.current) {
                          dragGhostRef.current.textContent =
                            dragIds.length > 1 ? `${dragIds.length} items` : entry.name;
                          ev.dataTransfer.setDragImage(dragGhostRef.current, 14, 14);
                        }
                        if (canDragSingleFile) {
                          const safeName = entry.name.replace(/:/g, '_');
                          const dlUrl =
                            `${window.location.origin}/api/drives/download` +
                            `?drive=${encodeURIComponent(drive.id)}` +
                            `&path=${encodeURIComponent(entry.id)}`;
                          ev.dataTransfer.setData(
                            'DownloadURL',
                            `application/octet-stream:${safeName}:${dlUrl}`,
                          );
                        } else if (canDragZip) {
                          const zp = new URLSearchParams({ drive: drive.id });
                          for (const p of dragIds) zp.append('path', p);
                          const zipUrl =
                            `${window.location.origin}/api/drives/download-zip?${zp.toString()}`;
                          ev.dataTransfer.setData(
                            'DownloadURL',
                            `application/zip:CrateBridge-selection.zip:${zipUrl}`,
                          );
                        }
                        if (mv.length > 0) {
                          ev.dataTransfer.setData('application/x-cb-move', JSON.stringify(mv));
                        }
                        ev.dataTransfer.setData(
                          'text/plain',
                          dragEntries.map((e) => e.name).join('\n'),
                        );
                      }
                    }}
                    onDragEnd={() => {
                      dragMoveRef.current = [];
                      setHoverCrumb(null);
                      setHoverRowId(null);
                    }}
                    onDragOver={(ev) => {
                      const mv = dragMoveRef.current;
                      if (
                        entry.is_dir &&
                        mv.length > 0 &&
                        isValidMoveTarget(mv, entry.id)
                      ) {
                        ev.preventDefault();
                        if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
                        setHoverRowId(entry.id);
                      }
                    }}
                    onDragLeave={() => setHoverRowId((prev) => (prev === entry.id ? null : prev))}
                    onDrop={(ev) => {
                      setHoverRowId(null);
                      const mv = dragMoveRef.current.slice();
                      if (
                        entry.is_dir &&
                        mv.length > 0 &&
                        isValidMoveTarget(mv, entry.id)
                      ) {
                        ev.preventDefault();
                        dragMoveRef.current = [];
                        openMoveModal(mv, entry.id, false);
                      }
                    }}
                  >
                    <td className="entry-name">
                      <span className="entry-name-cell">
                        <EntryIcon entry={entry} />
                        <span>{entry.name}</span>
                      </span>
                    </td>
                    <td className="entry-mono">{entry.is_dir ? '-' : fmtBytes(entry.size)}</td>
                    <td className="entry-mono">{fmtTime(entry.modified_unix)}</td>
                  </tr>
                );
              })
            )}
          </tbody>
        </table>
      </div>

      <div ref={dragGhostRef} className="drag-ghost" aria-hidden="true" />

      {deleteOpen && (
        <div id="deleteModal" className="modal-back">
          <div className="panel modal-card">
            <div className="panel-head">
              <h2>Delete Items</h2>
            </div>
            <div className="item-meta" style={{ color: 'var(--text)', fontSize: '0.92rem' }}>
              {`Delete ${selEntries.length} selected item(s)?`}
            </div>
            {deleteErr && <div className="msg err">{deleteErr}</div>}
            <div className="row" style={{ justifyContent: 'flex-end', marginTop: '0.8rem' }}>
              <button type="button" onClick={() => setDeleteOpen(false)}>
                Cancel
              </button>
              <button type="button" className="primary" onClick={() => void commitDelete()}>
                Delete
              </button>
            </div>
          </div>
        </div>
      )}

      {moveOpen && (
        <div id="moveModal" className="modal-back">
          <div className="panel modal-card">
            <div className="panel-head">
              <h2>Move Items</h2>
            </div>
            <div className="item-meta" style={{ color: 'var(--text)', fontSize: '0.92rem' }}>
              {moveChooseDest
                ? `Move ${moveSources.length} item(s)`
                : `Move ${moveSources.length} item(s) to ${moveDest ? `/${moveDest}` : '/'}`}
            </div>
            {moveChooseDest && (
              <div style={{ marginTop: '0.5rem' }}>
                <label htmlFor="moveDestSelect">Destination</label>
                <select
                  id="moveDestSelect"
                  value={moveDest}
                  onChange={(e) => setMoveDest(e.target.value)}
                >
                  {moveDestOptions.map((o) => (
                    <option key={o.val} value={o.val}>
                      {o.lbl}
                    </option>
                  ))}
                </select>
              </div>
            )}
            <label className="chk">
              <input
                type="checkbox"
                checked={moveOverwrite}
                onChange={(e) => setMoveOverwrite(e.target.checked)}
              />
              Overwrite existing
            </label>
            {moveErr && <div className="msg err">{moveErr}</div>}
            <div className="row" style={{ justifyContent: 'flex-end', marginTop: '0.8rem' }}>
              <button type="button" onClick={() => setMoveOpen(false)}>
                Cancel
              </button>
              <button type="button" className="primary" onClick={() => void commitMove()}>
                Move
              </button>
            </div>
          </div>
        </div>
      )}
    </section>
  );
}
