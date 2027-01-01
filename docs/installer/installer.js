import { unzipArchive } from './fflate.mjs';

const PRESERVED_EXACT = new Set([
  'cratebridge-settings.json',
  'cratebridge-tags.json',
  'cratebridge.vault',
  'cratebridge.autounlock',
  'cratebridge.log',
]);

const PRESERVED_DIRS = new Set(['screenshots', 'models']);

const state = {
  latest: null,
  manifest: null,
  pickedHandle: null,
  launcherDir: null,
  modelsDir: null,
  isUpgrade: false,
  selectedModelIds: new Set(),
  installedFileNames: new Set(),
  installedModelIds: new Set(),
  installedRuntime: false,
};

const el = (id) => document.getElementById(id);

function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes <= 0) return '0 MB';
  const mb = bytes / (1024 * 1024);
  if (mb >= 1024) return `${(mb / 1024).toFixed(2)} GB`;
  return `${mb.toFixed(1)} MB`;
}

async function sha256Hex(bufferOrBytes) {
  const digest = await crypto.subtle.digest('SHA-256', bufferOrBytes);
  const view = new Uint8Array(digest);
  return Array.from(view, (b) => b.toString(16).padStart(2, '0')).join('');
}

function setStatus(msg, cls = '') {
  const node = el('installStatus');
  node.textContent = msg;
  node.className = `status ${cls}`;
}

function setFsStatus(msg, cls = '') {
  const node = el('fsStatus');
  if (!node) return;
  node.textContent = msg;
  node.className = msg ? `status ${cls}` : 'status hidden';
}

function updateTotalSize() {
  let total = state.latest ? Number(state.latest.size || 0) : 0;
  const anyModel = state.selectedModelIds.size > 0;
  if (state.manifest) {
    if (anyModel && state.manifest.runtime && Array.isArray(state.manifest.runtime.files)) {
      for (const f of state.manifest.runtime.files) {
        if (!state.installedFileNames.has(f.filename)) total += Number(f.size || 0);
      }
    }
    for (const m of state.manifest.models || []) {
      if (!state.selectedModelIds.has(m.id)) continue;
      for (const f of m.files || []) {
        if (!state.installedFileNames.has(f.filename)) total += Number(f.size || 0);
      }
    }
  }
  el('totalSizeLabel').textContent = `Total download: ${formatBytes(total)}`;
}

async function hasEntry(dirHandle, name, kind = 'file') {
  try {
    if (kind === 'directory') {
      await dirHandle.getDirectoryHandle(name, { create: false });
    } else {
      await dirHandle.getFileHandle(name, { create: false });
    }
    return true;
  } catch {
    return false;
  }
}

async function isFileInstalledOnModelsDir(fileSpec) {
  if (!state.modelsDir || !fileSpec?.filename) return false;
  try {
    const fh = await state.modelsDir.getFileHandle(fileSpec.filename, { create: false });
    const file = await fh.getFile();
    const expectSize = Number(fileSpec.size || 0);
    return expectSize > 0 ? file.size === expectSize : file.size > 0;
  } catch {
    return false;
  }
}

async function readInstalledReceipt(specId) {
  if (!state.modelsDir || !specId) return null;
  try {
    const fh = await state.modelsDir.getFileHandle(`${specId}.installed.json`, { create: false });
    const file = await fh.getFile();
    return JSON.parse(await file.text());
  } catch {
    return null;
  }
}

async function checkSpecInstalled(spec) {
  const files = Array.isArray(spec?.files) ? spec.files : [];
  if (files.length === 0 || !state.modelsDir) return false;
  const receipt = await readInstalledReceipt(spec.id);
  for (const f of files) {
    if (!(await isFileInstalledOnModelsDir(f))) return false;
    state.installedFileNames.add(f.filename);
    if (receipt && Array.isArray(receipt.files)) {
      const rf = receipt.files.find((x) => x && x.filename === f.filename);
      if (rf && Number(rf.size || 0) > 0 && Number(f.size || 0) > 0 &&
          Number(rf.size) !== Number(f.size)) {
        state.installedFileNames.delete(f.filename);
        return false;
      }
    }
  }
  return true;
}

async function refreshInstalledModels() {
  state.installedFileNames.clear();
  state.installedModelIds.clear();
  state.installedRuntime = false;
  if (!state.modelsDir || !state.manifest) {
    renderModelsList();
    updateTotalSize();
    return;
  }
  if (state.manifest.runtime) {
    state.installedRuntime = await checkSpecInstalled(state.manifest.runtime);
  }
  for (const m of state.manifest.models || []) {
    if (await checkSpecInstalled(m)) {
      state.installedModelIds.add(m.id);
    }
  }
  renderModelsList();
  updateTotalSize();
}

async function normalizePickedFolder(handle) {
  const cleanName = String(handle.name || '').replace(/^[\\/]+|[\\/]+$/g, '');
  // Accept drive root, Launchers/, or Launchers/CrateBridge/ cleanly without nesting.
  if (cleanName === 'CrateBridge' || (await hasEntry(handle, 'cratebridge')) ||
      (await hasEntry(handle, 'cratebridge-settings.json'))) {
    return {
      launcherDir: handle,
      modelsDir: null,
      label: cleanName ? `.../${cleanName}` : '.../CrateBridge',
    };
  }
  if (cleanName === 'Launchers') {
    const cbDir = await handle.getDirectoryHandle('CrateBridge', { create: true });
    return {
      launcherDir: cbDir,
      modelsDir: null,
      label: 'Launchers/CrateBridge',
    };
  }
  const launchers = await handle.getDirectoryHandle('Launchers', { create: true });
  const cbDir = await launchers.getDirectoryHandle('CrateBridge', { create: true });
  const cbDataDir = await handle.getDirectoryHandle('CrateBridge', { create: true });
  const modelsDir = await cbDataDir.getDirectoryHandle('models', { create: true });
  return {
    launcherDir: cbDir,
    modelsDir,
    label: cleanName ? `${cleanName}/Launchers/CrateBridge` : 'Launchers/CrateBridge',
  };
}

function renderModelsList() {
  const container = el('modelsList');
  container.textContent = '';
  if (!state.manifest || !Array.isArray(state.manifest.models)) return;

  const rt = state.manifest.runtime;
  const rtRow = document.createElement('div');
  rtRow.className = 'model-row';
  const rtLabel = document.createElement('label');
  const rtCheck = document.createElement('input');
  rtCheck.type = 'checkbox';
  rtCheck.id = 'runtimeAutoCheck';
  rtCheck.disabled = true;
  rtCheck.checked = state.selectedModelIds.size > 0 || state.installedRuntime;
  rtLabel.append(rtCheck, document.createTextNode(`${rt?.name || 'ONNX Runtime'} (auto-included)`));
  const rtSize = (rt?.files || []).reduce((s, f) => s + Number(f.size || 0), 0);
  const rtRight = document.createElement('span');
  rtRight.className = 'row';
  if (state.installedRuntime) {
    const rtBadge = document.createElement('span');
    rtBadge.className = 'badge ok';
    rtBadge.textContent = 'Installed';
    rtRight.appendChild(rtBadge);
  }
  const rtMeta = document.createElement('span');
  rtMeta.className = 'model-meta';
  rtMeta.textContent = formatBytes(rtSize);
  rtRight.appendChild(rtMeta);
  rtRow.append(rtLabel, rtRight);
  container.appendChild(rtRow);

  for (const m of state.manifest.models) {
    const row = document.createElement('div');
    row.className = 'model-row';
    const lbl = document.createElement('label');
    const cb = document.createElement('input');
    cb.type = 'checkbox';
    const installed = state.installedModelIds.has(m.id);
    if (installed) state.selectedModelIds.delete(m.id);
    cb.disabled = installed;
    cb.checked = installed || state.selectedModelIds.has(m.id);
    cb.addEventListener('change', () => {
      if (cb.disabled) return;
      if (cb.checked) state.selectedModelIds.add(m.id);
      else state.selectedModelIds.delete(m.id);
      rtCheck.checked = state.selectedModelIds.size > 0 || state.installedRuntime;
      updateTotalSize();
    });
    lbl.append(cb, document.createTextNode(m.name || m.id));
    const mSize = (m.files || []).reduce((s, f) => s + Number(f.size || 0), 0);
    const right = document.createElement('span');
    right.className = 'row';
    if (state.installedModelIds.has(m.id)) {
      const mBadge = document.createElement('span');
      mBadge.className = 'badge ok';
      mBadge.textContent = 'Installed';
      right.appendChild(mBadge);
    }
    const meta = document.createElement('span');
    meta.className = 'model-meta';
    meta.textContent = formatBytes(mSize);
    right.appendChild(meta);
    row.append(lbl, right);
    container.appendChild(row);
  }
}

async function writeRelativeFile(rootDir, relPath, bytes) {
  const parts = relPath.split('/').filter(Boolean);
  if (parts.length === 0) return;
  const top = parts[0];
  if (parts.length === 1 && PRESERVED_EXACT.has(top)) return;
  if (parts.length > 1 && PRESERVED_DIRS.has(top)) return;

  let dir = rootDir;
  for (let i = 0; i < parts.length - 1; i++) {
    dir = await dir.getDirectoryHandle(parts[i], { create: true });
  }
  let fh;
  const fileName = parts[parts.length - 1];
  try {
    fh = await dir.getFileHandle(fileName, { create: true });
  } catch (err) {
    const msg = err?.message || String(err);
    if (relPath === 'startup-addin/device-restore/cb_restore.ini' &&
        /not allowed/i.test(msg)) {
      return;
    }
    throw new Error(`${relPath}: ${msg}`);
  }
  const writable = await fh.createWritable();
  try {
    await writable.write(bytes);
    await writable.close();
  } catch (err) {
    await writable.abort().catch(() => {});
    throw err;
  }
}

function stripArchivePrefix(entryName) {
  return entryName.replace(/^Launchers\/CrateBridge\//, '');
}

function addCorsFallbackLink(file, reason) {
  const box = el('corsFallbacks');
  box.classList.remove('hidden');
  const item = document.createElement('div');
  item.className = 'fallback-item';
  const info = document.createElement('span');
  info.textContent = `${file.filename} (${reason}) — Save into CrateBridge/models/${file.filename}`;
  const link = document.createElement('a');
  link.className = 'btn';
  link.href = file.url;
  link.target = '_blank';
  link.rel = 'noopener';
  link.textContent = 'Direct Download';
  item.append(info, link);
  box.appendChild(item);
}

async function installSelectedModels() {
  if (state.selectedModelIds.size === 0 || !state.manifest) return;
  if (!state.modelsDir) {
    const picked = [];
    if (state.manifest.runtime) picked.push(state.manifest.runtime);
    for (const m of state.manifest.models || []) {
      if (state.selectedModelIds.has(m.id)) picked.push(m);
    }
    for (const entry of picked) {
      for (const f of entry.files || []) {
        addCorsFallbackLink(f, 'pick drive root or copy manually');
      }
    }
    return;
  }

  const queue = [];
  if (state.manifest.runtime) queue.push({ spec: state.manifest.runtime, isRuntime: true });
  for (const m of state.manifest.models || []) {
    if (state.selectedModelIds.has(m.id)) queue.push({ spec: m, isRuntime: false });
  }

  for (const item of queue) {
    const allOk = [];
    let anyDownloaded = false;
    for (const f of item.spec.files || []) {
      if (await isFileInstalledOnModelsDir(f)) {
        state.installedFileNames.add(f.filename);
        allOk.push(true);
        continue;
      }
      setStatus(`Downloading ${f.filename}...`);
      try {
        const resp = await fetch(f.url, { mode: 'cors' });
        if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
        const buf = new Uint8Array(await resp.arrayBuffer());
        const gotSha = await sha256Hex(buf);
        if (f.sha256 && gotSha !== f.sha256.toLowerCase()) {
          throw new Error('SHA-256 mismatch');
        }
        const fh = await state.modelsDir.getFileHandle(f.filename, { create: true });
        const wr = await fh.createWritable();
        await wr.write(buf);
        await wr.close();
        state.installedFileNames.add(f.filename);
        anyDownloaded = true;
        allOk.push(true);
      } catch (err) {
        allOk.push(false);
        const msg = err?.name === 'QuotaExceededError' ? 'disk full' : 'CORS/network blocked';
        addCorsFallbackLink(f, msg);
      }
    }
    const existingReceipt = await readInstalledReceipt(item.spec.id);
    if (allOk.length > 0 && allOk.every(Boolean) && (anyDownloaded || !existingReceipt)) {
      const receipt = {
        id: item.spec.id,
        name: item.spec.name,
        version: item.spec.version || '1.0.0',
        adapter: item.spec.adapter || '',
        stems: item.spec.stems || [],
        stem_count: Array.isArray(item.spec.stems) ? item.spec.stems.length : 0,
        expected_sample_rate: 44100,
        files: (item.spec.files || []).map((f) => ({
          filename: f.filename,
          size: Number(f.size || 0),
          sha256: String(f.sha256 || '').toLowerCase(),
        })),
      };
      const rf = await state.modelsDir.getFileHandle(`${item.spec.id}.installed.json`, { create: true });
      const rw = await rf.createWritable();
      await rw.write(JSON.stringify(receipt, null, 2) + '\n');
      await rw.close();
    }
  }
}

async function handleInstall() {
  if (!state.launcherDir || !state.latest) return;
  const bar = el('progressBar');
  const btn = el('installBtn');
  btn.disabled = true;
  el('pickFolderBtn').disabled = true;
  el('corsFallbacks').textContent = '';
  el('corsFallbacks').classList.add('hidden');
  bar.classList.remove('hidden');
  bar.value = 5;

  try {
    setStatus(`Downloading ${state.latest.asset_name} (${formatBytes(state.latest.size)})...`);
    const resp = await fetch(`./${state.latest.asset_name}`);
    if (!resp.ok) throw new Error(`HTTP ${resp.status} fetching archive`);
    const zipBuf = new Uint8Array(await resp.arrayBuffer());
    bar.value = 35;

    setStatus('Verifying SHA-256 checksum...');
    const actualSha = await sha256Hex(zipBuf);
    if (state.latest.sha256 && actualSha !== String(state.latest.sha256).toLowerCase()) {
      throw new Error('Archive SHA-256 checksum mismatch');
    }
    bar.value = 50;

    setStatus('Unzipping release bundle in memory...');
    const files = await unzipArchive(zipBuf);
    const entries = Object.entries(files);
    if (entries.length === 0) throw new Error('Archive contains zero files');
    bar.value = 65;

    setStatus('Writing CrateBridge files to drive...');
    let written = 0;
    for (const [rawName, bytes] of entries) {
      const clean = stripArchivePrefix(rawName);
      if (!clean) continue;
      await writeRelativeFile(state.launcherDir, clean, bytes);
      written += 1;
      bar.value = 65 + Math.round((written / entries.length) * 25);
    }

    bar.value = 90;
    await installSelectedModels();
    await refreshInstalledModels();
    bar.value = 100;
    setStatus(`Installed CrateBridge v${state.latest.version}. Reboot MPC once before opening.`, 'ok');
  } catch (err) {
    const msg = err?.name === 'QuotaExceededError'
      ? 'Not enough free space on target drive.'
      : (err?.message || String(err));
    setStatus(`Install failed: ${msg}`, 'err');
  } finally {
    btn.disabled = false;
    el('pickFolderBtn').disabled = false;
  }
}

async function init() {
  const hasFsAccess = typeof window.showDirectoryPicker === 'function';
  if (!hasFsAccess) {
    el('fsCard').classList.add('hidden');
    el('modelsCard').classList.add('hidden');
    el('browserFallbackCard').classList.remove('hidden');
  }

  try {
    const [latestResp, manifestResp] = await Promise.all([
      fetch('./latest.json'),
      fetch('./manifest.json'),
    ]);
    if (latestResp.ok) {
      state.latest = await latestResp.json();
      el('releaseBadge').textContent = `Latest: ${state.latest.tag} (${formatBytes(state.latest.size)})`;
      if (state.latest.asset_name) el('directZipLink').href = `./${state.latest.asset_name}`;
      if (state.latest.notes_url) el('releaseNotesLink').href = state.latest.notes_url;
    } else {
      el('releaseBadge').textContent = 'No published release yet';
    }
    if (manifestResp.ok) {
      state.manifest = await manifestResp.json();
      renderModelsList();
    }
  } catch {
    el('releaseBadge').textContent = 'Offline / manifest unavailable';
  }
  updateTotalSize();

  el('pickFolderBtn')?.addEventListener('click', async () => {
    try {
      setFsStatus('');
      const picked = await window.showDirectoryPicker({ mode: 'readwrite' });
      const norm = await normalizePickedFolder(picked);
      state.pickedHandle = picked;
      state.launcherDir = norm.launcherDir;
      state.modelsDir = norm.modelsDir;
      state.isUpgrade =
        (await hasEntry(norm.launcherDir, 'cratebridge')) ||
        (await hasEntry(norm.launcherDir, 'cratebridge-settings.json'));

      el('targetLabel').textContent = norm.label;
      const mb = el('modeBadge');
      mb.classList.remove('hidden', 'fresh', 'upgrade');
      mb.textContent = state.isUpgrade ? 'Upgrade' : 'Fresh Install';
      mb.classList.add(state.isUpgrade ? 'upgrade' : 'fresh');
      await refreshInstalledModels();
      el('modelsCard').classList.remove('hidden');
      el('installBtn').disabled = !state.latest;
      setStatus('');
    } catch (err) {
      if (err?.name !== 'AbortError') {
        if (!state.launcherDir) {
          el('modelsCard')?.classList.add('hidden');
        }
        setFsStatus(`Folder selection failed: ${err?.message || String(err)}`, 'err');
      }
    }
  });

  el('installBtn')?.addEventListener('click', handleInstall);
}

init();
