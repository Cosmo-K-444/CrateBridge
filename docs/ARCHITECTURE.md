# Architecture

## Principle

One browsing, preview, inspection, import, and kit-builder model.
SMB in the consolidated build. AFP, Google Drive, and other
sources are designed-for behind
the same interface. No feature above the interface may depend on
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
  search(query, scope) -> entries        (optional capability)
  read_range(node, offset, length) -> bytes
  download(node, destination, progress) -> result
  disconnect()
```

Rules:

- Nodes are opaque source references, not local filesystem paths and
  not assumed to be SMB paths. A node carries display name, kind, size,
  modified date, and a stable source-local identifier when available.
- Capability flags declare what a source can do: browse, range-read,
  search, write, offline cache, account auth.
- Range reads are required for preview and inspection. A source
  without range-read must declare it, and preview falls back to cache
  download or is disabled with a plain message.
- Search is optional. Sources without search use folder browsing and
  local index search only.
- Write is optional and off by default. Consolidated build is read, preview,
  and copy-to-local only.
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

### AFP backend, designed-for only

- Same `RemoteSource` interface.
- Added only after decision and licence check.
- No AFP-specific UI unless a real difference needs it.

### Future source backends, designed-for only

Candidate sources, each behind `RemoteSource` and each needing its own
decision before coding:

1. Google Drive.
2. Dropbox.
3. OneDrive.
4. WebDAV.
5. SFTP.
6. HTTP index.
7. Local folder or USB.
8. S3-compatible storage.

Google Drive notes:

- OAuth device flow or companion sign-in. No password handling.
- Drive API listing and metadata for browse and search.
- File download with range requests for preview and inspection.
- Least-privilege read-only scope first.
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
- Companion or web entry is allowed if on-device typing is poor.
- Account sources store refresh material only through the chosen
  credential store, with revoke and sign-out actions.

### Browser, index, and cache

- Folder listing with paging or incremental load.
- Optional index for search across large libraries.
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
- FLAC, MP3, and OGG next.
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
- Clash policy: skip, replace, rename.
- Retry and resume where practical.
- Verification by size, checksum when practical.
- Sync rules only after plain copy is proven.

### UI shell options

Official SDK facts are in [Official SDK](OFFICIAL-SDK.md).
Key limit: a 3.11 launcher is headless while MPC runs.
It gets no window, screen, input, or progress display.

1. Launcher-started headless service plus web or companion UI.
   Consolidated build route. Launcher folder with `launcher.json`
   starts the service from the mode menu. Browsing, preview control,
   inspection, import, settings, and credential entry happen in a
   browser on the local network.
2. App-like plugin.
   Touchscreen UI inside MPC, built with the plugin SDK.
   Not in consolidated build. File, network, helper, background, and audio
   limits decide fit.
3. Log or file signalling.
   Fixed jobs and diagnostics only. Not a browsing UI.
4. Full-screen takeover.
   Stop the MPC app service, then run a full-screen program.
   High risk. Not in consolidated build. Any future use needs
   save-work warning and proven
   MPC restore after exit and crash.

Core modules must not depend on the shell. Preview audio route must
still be proven on hardware for every shell.

### Launcher service rules

- Entry script is POSIX `sh`, small, and logs before real work.
- `HOME` and `USER` are unset. Use `AZ0X_SCRIPT_SRCDIR` and explicit
  paths only.
- Same rights as the MPC app. Browsed files are data, never code.
- Silent crash is normal launcher behaviour, so health must be
  visible in the web UI or a status file.
- Multiple starts are possible. Single-instance behaviour is required.
- Read-only launcher drive needs a log fallback location.
- Clear stop path required.

### Logging and errors

- User errors in plain language.
- Developer logs without credentials or private paths by default.
- Network errors keep source, location, and operation context without
  credentials or tokens.
- Unknown platform behaviour is labelled unknown in docs and UI.
