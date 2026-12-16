# Architecture

## Principle

Kramer decides included, excluded, and decision-needed scope.
Claude and Gemini do not decide scope exclusions. Everything
Kramer listed is included. Anything not yet decided by Kramer is
marked decision needed from Kramer. Kramer also decides
implementation order; lists are scope inventories, not order, and
technical dependencies are explained as dependencies only.


One browsing, preview, inspection, import, and kit-builder model.
Local storage, SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage are all included in the consolidated build behind the same interface. No feature above the interface may depend on
SMB-specific types, paths, errors, or auth.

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
  auth_state() -> signed_out | signing_in | ready | expired | revoked
  connect(profile) -> session
  list(node) -> entries
  stat(node) -> metadata
  search(query, scope) -> entries        (server search or local-index fallback)
  read_range(node, offset, length) -> bytes
  download(node, destination, progress) -> result
  disconnect()
```

Rules:

- Nodes are opaque source references, not local filesystem paths and
  not assumed to be SMB paths. A node carries display name, kind, size,
  modified date, and a stable source-local identifier when available.
- Capability flags declare what a source can do: browse, range-read,
  search, offline cache, account auth.
- Range reads are required for preview and inspection. A source
  without range-read must declare it, and preview falls back to cache
  download or is disabled with a plain message.
- Search is included for every source: provider/server search where available, otherwise bounded local index/cache search with limits declared.
- Decided by Kramer: every source is read-only. No delete, move,
  rename, or overwrite-in-place, and no source mutation. Explicit
  copy/import to a chosen local destination is included.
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
- Signing and encryption when the chosen library supports them.
- Share listing when supported.
- Manual host entry always available.

### AFP backend, required

- Same `RemoteSource` interface.
- Licence/API evidence recorded; blockers reported, never silently dropped.
- No AFP-specific UI unless a real difference needs it.

### Account and network source backends, required

Included sources, each behind `RemoteSource`:

1. Google Drive.
2. Dropbox.
3. OneDrive.
4. WebDAV.
5. SFTP.
6. HTTP index.
8. S3-compatible storage.

Google Drive notes:

- OAuth device flow or companion sign-in. No password handling.
- Drive API listing and metadata for browse and search.
- File download with range requests for preview and inspection.
- Least-privilege read-only scope.
- Shared drives and shortcuts handled explicitly.
- Google-native files excluded from preview and import as audio or MPC
  files.
- Token storage, refresh, expiry, and revoke designed before coding.
- Quota and rate-limit errors mapped to the common error model.

### Discovery

- SMB: manual IP or hostname, plus discovery evaluation in the
  same consolidated build.
- mDNS and WS-Discovery evaluated in the same build; include only
  if proven without weakening core scope.
- Account sources use sign-in, not LAN discovery.
- Discovery failure must never block manual entry or sign-in.

### Auth and credential store

- Source profiles store source kind plus non-secret settings: host,
  share, username, account label, and options.
- Password and token storage mechanism is an open decision.
- Passwords and tokens are never written to logs.
- On-screen keyboard on the takeover UI is required for server,
  share, username, and search entry. Secondary debug/admin web
  entry is decision needed from Kramer; normal use never needs it.
- Account sources store refresh material only through the chosen
  credential store, with revoke and sign-out actions.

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

### Audio decoder and player

- WAV, AIFF/AIF, FLAC, MP3, and OGG in consolidated build.
- FLAC, MP3, and OGG are included.
- Sample-rate conversion only where needed.
- Audio output route is a hardware-verified decision.

### MPC file inspector

- Detects MPC file types.
- Reads metadata safely.
- Extracts referenced samples and related files.
- Resolves relative paths.
- Reports missing dependencies.
- Links resolvable referenced audio to preview.

### Import, copy, and sync

- Queue with per-file state.
- Destination abstraction for local storage.
- Clash policy: skip, or rename the incoming copy. Never overwrite an existing file.
- Retry and resume where practical.
- Verification by size, checksum when practical.
- Sync rules are included with plain copy; any order decision is
  decision needed from Kramer.

### UI shell: full-screen takeover app

Decided. CrateBridge UI is a full-screen takeover app on the MPC
touchscreen. This supersedes web or companion UI as main UI and plugin UI.
Official SDK facts are in [Official SDK](OFFICIAL-SDK.md).
Key limit: a 3.11 launcher is headless while MPC runs.
It gets no window, screen, input, or progress display.

Route:

1. User presses the CrateBridge launcher tile in the mode menu.
2. Launcher shows or records the save-work warning path required
   before takeover. Unsaved MPC work must never be lost silently.
   Exact warning surface before MPC stops is to verify; if no
   pre-takeover screen is available, the warning and confirmation
   must happen by the safest documented route and be labelled
   honestly, never assumed.
3. MPC app is stopped or suspended only by the documented route.
   No undocumented kill route as the normal path.
4. CrateBridge owns the full screen: browse, search, preview,
   inspection, import queue, kit builder, settings, health, errors.
5. Clean exit restores MPC. Crash, hang, or watchdog timeout also
   restores MPC. No stranded black screen is acceptable.
6. Touch input is required. Pads, buttons, and encoder mapping are
   included only where proven; unproven controls stay unknown and
   must not be claimed working.
7. Display route is to verify before UI coding: resolution,
   framebuffer or DRM/KMS, evdev touch and controls, rotation,
   refresh, and recovery of the display after exit and crash.
8. Audio preview output route is to verify on hardware, including
   device selection after MPC stops and clean release before MPC
   restarts.

Framework:

- Chosen framework: LVGL. Embedded touch UI, lists, buttons,
  sliders, keyboard, light runtime.
- No planned framework fallback and no silent framework switch.
  If LVGL display or input backend cannot work, stop and report
  the evidence as unknown or blocked for Kramer's decision.
- Gemini must verify licence, aarch64 static packaging, display
  backend, and input backend before coding the UI, and report
  proven, documented-only, and unknown separately.
- Web UI is not the main UI. Whether a secondary debug/admin web
  surface is included is decision needed from Kramer; it must not
  delay or replace the LVGL takeover UI.
- Plugin touchscreen UI is not the CrateBridge UI.

Core modules must not depend on the shell. Preview audio route must
still be proven on hardware.

### Launcher and takeover rules

- Entry script is POSIX `sh`, small, and logs before real work.
- `HOME` and `USER` are unset. Use `AZ0X_SCRIPT_SRCDIR` and explicit
  paths only.
- Same rights as the MPC app. Browsed files are data, never code.
- Silent crash is normal launcher behaviour, so a supervisor or
  watchdog outside the UI process must detect crash or hang and
  restore MPC, with status and logs kept for diagnosis.
- Multiple starts are possible. Single-instance behaviour is
  required; a second start must not stop MPC twice or strand it.
- Read-only launcher drive needs a log fallback location.
- Clear exit path on screen, plus a hardware escape route only if
  proven. Exit, crash, and watchdog restore are all tested.
- Save-work warning before takeover, every time the risk exists.
- Restore must be idempotent: running restore twice is safe.

### Logging and errors

- User errors in plain language.
- Developer logs without credentials or private paths by default.
- Network errors keep source, location, and operation context without
  credentials or tokens.
- Unknown platform behaviour is labelled unknown in docs and UI.

### Local storage backend, required

- Implements `RemoteSource`; nodes remain opaque references, with
  drive identity, present/absent/read-only state, and capability
  flags. No local path leaks into UI/preview/kit code.
- Drives: internal storage, SD card, USB/external drives, NVMe if
  fitted/present. Discovery is re-checked on source-picker open,
  resume, error, and drive-change event where available.
- Read-only browse/preview/search/inspect for every source. Writes
  happen only as new files at an explicit import/copy destination or
  kit save, never by mutating a source file.
- No delete/move/rename/overwrite-in-place in this build.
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

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
