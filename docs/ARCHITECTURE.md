# Architecture

## Principle

Kramer decides included, excluded, and decision-needed scope.
Muse and Gemini do not decide scope exclusions. Everything
Kramer listed is included. Anything not yet decided by Kramer is
marked decision needed from Kramer. Kramer also decides
implementation order; lists are scope inventories, not order, and
technical dependencies are explained as dependencies only.


One browsing, preview, inspection, import, and kit-builder model.
Core sources in the consolidated build are Local storage, SMB2/3
(`libsmb2`, no SMB1), and AFP (separate GPL-2.0 helper) behind the
same interface. Cloud OAuth sources (Google Drive, Dropbox, OneDrive)
are deferred to an expansion stage (see [Decisions](DECISIONS.md)).
No feature above the interface may depend on SMB-specific types,
paths, errors, or auth.

## Modules

### Core

- App state, navigation, settings, and error model.
- No protocol code.
- No UI toolkit code.

### RemoteSource abstraction

Interface sketch, documentation only:

```text
RemoteSource
  capabilities() -> flags
  auth_state() -> signed_out | signing_in | ready | expired
  connect(profile) -> session
  list(node) -> entries
  stat(node) -> metadata
  search(query, scope) -> entries        (server search or local-index search)
  read_range(node, offset, length) -> bytes
  download(node, destination, progress) -> result
  write_file(node, stream, overwrite) -> result   (Network Save only)
  disconnect()
```

Rules:

- Nodes are opaque source references, not local filesystem paths and
  not assumed to be SMB paths. A node carries display name, kind, size,
  modified date, and a stable source-local identifier when available.
- Capability flags declare what a source can do: browse, range-read,
  search, offline cache, save/overwrite (no rename or move).
- Range reads are required for preview and inspection. A source
  without range-read must declare it, and preview falls back to cache
  download or is disabled with a plain message.
- Search is included for every source: provider/server search where available, otherwise bounded local index/cache search with limits declared.
- Decided by Kramer: Network mounts allow Load and Save (with
  overwrite). Explicitly no delete, no rename, and no move for now.
  Browsing and preview must not modify source files. Explicit
  Copy/Import to a chosen local destination is included.
- Errors are typed: unreachable, auth, expired sign-in, not found,
  permission, quota or rate limit, timeout, unsupported, cancelled.
- Backends must not log credentials or tokens.

### Source registry

- A registry lists available source kinds and creates backends.
- Each backend registers its display name, profile fields, auth method,
  and capability flags.
- Adding a source means adding one backend plus registry entry and
  tests. It must not require changes to preview, inspection, import,
  or kit-builder code.
- Backend code stays behind the registry boundary. UI asks the
  registry and the capability flags, never the backend directly.

### SMB backend

- SMB2/3 client.
- NTLM authentication.
- SMB library is `libsmb2` behind `RemoteSource`.
- Signing and encryption are required behaviour.
- Share listing and manual share entry are required behaviour.
- Load and Save (with overwrite) supported; no delete, rename, or move.
- Manual host entry always available.

### AFP backend, required

- Upstream: **`Netatalk/netatalk-client`** (GPL-2.0) in a separate
  helper process calling **`libafpsl` / `libafpclient`** C API directly.
- IPC: **Unix domain socket** with length-prefixed JSON control
  messages and raw binary data streaming for reads/writes.
- Do not link or copy Netatalk Client code into the GPL-3.0
  CrateBridge binary. Ship GPL-2.0 licence notices and corresponding
  source/offer for the helper.
- Supports Load and Save (with overwrite; no rename or move) behind
  `RemoteSource`, with no AFP-specific UI unless a real difference
  needs it.
- Full rules: [Decisions](DECISIONS.md#d8-afp-included--pinned-upstream-and-ipc).

### Cloud OAuth backends (deferred)

Google Drive, Dropbox, and OneDrive (plus OAuth/device-code sign-in and
`libcurl` integration) are **deferred to an expansion stage** and out
of scope for the initial consolidated build. See
[Decisions](DECISIONS.md#d11-cloud-oauth-sources-deferred).

### Discovery

- Discovery is included: manual entry, mDNS, and WS-Discovery.
- Manual entry always works.
- Discovery failure must never block manual entry.

### Auth and credential store

- Source profiles store source kind plus non-secret settings: host,
  share, username, account label, and options.
- Saved secrets go in a libsodium encrypted vault, unlocked by
  PIN or passphrase, with a `"don't ask again"` auto-unlock option
  that Kramer can turn off. **Threat model:** `"don't ask again"` is
  convenience-only (prevents casual plaintext exposure in logs,
  configs, and screenshots; does not protect against root, SSH, or
  SD-card access). See [Decisions](DECISIONS.md#d9-credential-storage).
- Passwords and tokens are never written to logs.
- On-screen keyboard on the LVGL UI is required for server, share,
  username, and search entry. A local web UI / companion page is also
  allowed for configuring mounts and credentials alongside the
  on-device UI. Secondary debug is built-in key-only SSH.

### Browser, index, and cache

- Folder listing with paging or incremental load.
- Search index for large libraries is included, with declared limits.
- Metadata cache with expiry.
- Audio peak cache.
- Downloaded preview cache with size limit.

### Preview engine

- Streaming reader over `RemoteSource.read_range`.
- Decoder selection by file type.
- Player with play, stop, seek, loop, and volume.
- Waveform peak generation.
- Cancellation when selection changes.

Preview Warp (summary; full rules in [Decisions](DECISIONS.md#d15-preview-warp)):

- Separate BPM and Pitch toggles; UI label is `"Warp"`.
- Engines: Rubber Band R3 (default) and Signalsmith Stretch (no
  SoundTouch, no Ableton/zplane code).
- **R3 CPU underrun behavior:** pre-render/buffer the R3 preview clip
  to local cache before playing (with a brief `"Rendering Warp..."`
  indicator) and show a one-tap manual switch to Signalsmith Stretch.
  No silent engine switching.
- **Setting sources (decided):** target BPM/key from saved `.xpj`
  (manual override/fallback remembering last values); sample original
  BPM/key from metadata first, filename second, detection third (with
  confidence shown), manual override always. Low-confidence samples
  stay unwarped until manually set.

### Audio decoder and player

- WAV, AIFF/AIF, FLAC, MP3, and OGG in consolidated build.
- FLAC, MP3, and OGG are included.
- Sample-rate conversion only where needed.
- Audio output is direct ALSA, runtime card enumeration,
  candidate `hw:CARD=Audio,DEV=0`, device query, resample, close
  ALSA before MPC restore.

### MPC file inspector

- Detects MPC file types.
- Reads metadata safely.
- Extracts referenced samples and related files.
- Resolves relative paths.
- Reports missing dependencies.
- Links resolvable referenced audio to preview.

### Import, copy, and Network Save/Load

- Queue with per-file state.
- Destination abstraction for local storage.
- Copy/Import clash policy: skip, or rename the incoming copy. Never
  overwrite an existing file.
- Network Save/Load: allow **Load and Save (with overwrite)** on
  Network mounts; explicitly **no delete, no rename, and no move**.
- Retry and resume where practical.
- Size check, checksum when practical.

### UI shell: hybrid Launcher + opt-in startup add-in

Official SDK facts are in [Official SDK](OFFICIAL-SDK.md).
Key limit: a 3.11 launcher is headless while MPC runs.

Route (full details in [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in)):

1. Mode-menu Launcher tile (`Launchers/CrateBridge/`) provides easy
   opening.
2. One-time opt-in startup add-in (OpenMPC v3.0 style) runs alongside
   `acvs`, opens CrateBridge without stopping MPC or losing unsaved
   work, hooks stock MPC Save/Load to add a 3rd **Network** option
   beside **Internal** and **External**, and leaves root `autorun.sh`
   free for other mods and boot selectors.
3. **Standalone fallback (if user skips the add-in):** the Launcher
   stops `acvs` (the Launcher tap is the save-first commitment; **no
   fake pre-takeover Cancel popup**). Clean exit restores MPC;
   supervisor/watchdog restores MPC after crash or hang. No stranded
   black screen.
4. CrateBridge UI covers browse, search, preview/Warp, inspection,
   import queue, kit builder, settings, health, and errors.
5. **Baseline control map (decided — shared MPC One G2 / Live III;
   touchscreen primary):** Data encoder, cursor arrows & `+`/`-`,
   Play/Stop (`SHIFT` toggles Warp), Pads 1–16, Q-Links 1–4. See
   [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in).
6. Standalone takeover uses LVGL Linux DRM/evdev (enumerate
   `/dev/dri/card*` and `/dev/input/event*`, read panel mode, software
   rendering, double buffering/page flip, evdev touch calibration).
7. Audio preview is direct ALSA output with runtime card enumeration
   and clean ALSA close before MPC restore.

Cold-boot auto-restore (verified on MPC OS 3.11.0, commit `6524eb3`):
`/` is read-only `dm-verity`, `/etc` is a read-only overlay, and
`/run/systemd/system/` is `tmpfs` (wiped on reboot), while root
`autorun.sh` remains untouched. `install-addin.sh` installs `cb_restore.so`
to `/data/mpc-addins/cratebridge/cb_restore.so` (mode `755`) when
`/data/mpc-addins` exists and is writable. On cold boot, OpenMPC Addin
Restore (1.3.0) discovers `cb_restore.so` and writes
`/run/systemd/system/acvs.service.d/90-mpc-addins.conf` with
`LD_PRELOAD=/data/mpc-addins/cratebridge/cb_restore.so`. Its
`__attribute__((constructor))` (`cb_restore_ctor`) returns immediately for
non-`MPC` processes (`is_mpc_process()`). On the first `MPC` launch
(guarded by `/tmp/cratebridge-boot-restarted`), `cb_restore_check()` logs to
`/tmp/cb-restore.log`, runs `install-addin.sh` with `LD_PRELOAD` unset in
child processes, runs `systemctl daemon-reload`, starts
`cratebridge-daemon.service`, and performs a single detached
`systemctl restart acvs`. Because `cratebridge.conf` sorts alphabetically
after `90-mpc-addins.conf`, the restarted `MPC` process hands off
`LD_PRELOAD` from `cb_restore.so` to `libcratebridge_vfs.so` with
`CRATEBRIDGE_DBUS_DRIVE=1`, `CRATEBRIDGE_VFS_ROOT=/media/CrateBridge`, and
`CRATEBRIDGE_ALLOW_SAVE=1`.
Framework:

- Chosen framework: LVGL. Embedded touch UI, lists, buttons,
  sliders, keyboard, light runtime.
- No silent framework switch. If the DRM/KMS route fails,
  report error evidence for Kramer's decision.
- **Local web UI / companion page is allowed** for configuring mounts
  and credentials alongside the on-device LVGL UI. Secondary debug is
  built-in key-only SSH.
- Plugin touchscreen UI is not the CrateBridge UI.

Core modules must not depend on the shell. Preview audio route must
still be checked on hardware.

### Launcher and takeover rules

- Entry script is POSIX `sh`, small, and logs before real work.
- Startup add-in leaves root `autorun.sh` free for other mods.
- `HOME` and `USER` are unset. Use `AZ0X_SCRIPT_SRCDIR` and explicit
  paths only.
- Same rights as the MPC app. Browsed files are data, never code.
- Silent crash is normal launcher behaviour, so in standalone mode a
  supervisor or watchdog outside the UI process must detect crash or
  hang and restore MPC, with status and logs kept for diagnosis.
- Multiple starts are possible. Single-instance behaviour is
  required; a second start must not stop MPC twice or strand it.
- Read-only launcher drive needs an alternate log location.
- Clear exit path on screen. Exit, crash, and watchdog restore are
  all tested in standalone mode.
- Standalone Launcher tap is the save-first commitment (**no fake
  pre-takeover Cancel popup**); the opt-in startup add-in avoids
  stopping MPC altogether.
- Restore must be idempotent: running restore twice is safe.

### Logging and errors

- User errors in plain language.
- Developer logs without credentials or private paths by default.
- Network errors keep source, location, and operation context without
  credentials or tokens.
- Behaviour not decided by Kramer is marked decision needed from Kramer in docs and UI.

### Local storage backend, required

- Implements `RemoteSource`; nodes remain opaque references, with
  drive identity, present/absent/read-only state, and capability
  flags. No local path leaks into UI/preview/kit code.
- Drives: internal storage, SD card, USB/external drives, NVMe if
  fitted/present. Discovery is re-checked on source-picker open,
  resume, error, and drive-change event where available.
- Browsing, preview, search, and inspection do not mutate sources.
  Writes happen only as new files at an explicit Copy/Import
  destination, kit save (standalone `.xpm` + sample folder), or
  Network Save (with overwrite).
- No delete, rename, or move in this build.
- Removal/unmount: cancel or pause operations safely, invalidate
  cached listings for that drive, mark partial copies incomplete,
  never report success, allow retry after reinsertion.
- Permissions/read-only: per-folder/file errors with context;
  search skips unreadable entries and reports skipped count.
- Hidden/system folders hidden by default; explicit show-hidden
  setting; system folders labelled/protected as destinations.
- Large folders: paged/incremental listing, cancelable indexing,
  bounded memory, UI stays responsive.
- Symlinks not followed outside selected root by default; loop,
  broken, and escaping links labelled; canonical path checks block
  `..` escape.

## Decided design

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates,
control map, AFP helper IPC, Warp setting sources & R3 underrun
behavior, vault threat model, deferred cloud OAuth sources, and host
Linux / target sysroot build exit criteria).
