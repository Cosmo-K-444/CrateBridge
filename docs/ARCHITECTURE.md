# Architecture

## Principle

Kramer decides included, excluded, and decision-needed scope.
Claude and Gemini do not decide scope exclusions. Everything
Kramer listed is included. Anything not yet decided by Kramer is
marked decision needed from Kramer. Kramer also decides
implementation order; lists are scope inventories, not order, and
technical dependencies are explained as dependencies only.


One browsing, preview, inspection, import, and kit-builder model.
Local storage, SMB, AFP, Google Drive, Dropbox, and OneDrive are all included in the consolidated build behind the same interface. No feature above the interface may depend on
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
  auth_state() -> signed_out | signing_in | ready | expired
  connect(profile) -> session
  list(node) -> entries
  stat(node) -> metadata
  search(query, scope) -> entries        (server search or local-index search)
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
- SMB library is `libsmb2` behind `RemoteSource`.
- Signing and encryption are required behaviour.
- Share listing and manual share entry are required behaviour.
- Manual host entry always available.

### AFP backend, required

AFP design, decided by Kramer:

- Treat Netatalk Client as GPL-2.0.
- Do not link Netatalk Client code into the GPL-3.0 CrateBridge
  binary. Do not copy Netatalk Client code into CrateBridge source.
- AFP runs in a separate helper process using Netatalk Client.
- CrateBridge talks to the AFP helper through defined local IPC.
  The helper sits behind `RemoteSource`, with the same browse,
  search, preview, MPC inspection, import/cache, and kit-builder
  flow as every other source.
- Package ships GPL-2.0 licence notices for the helper and the
  corresponding source offer/source for the helper.
- Gemini must not decide the licence, guess or-later status,
  switch AFP library, or drop AFP.
- If the helper route cannot build or run, Gemini reports error
  evidence for Kramer's decision.

- No AFP-specific UI unless a real difference needs it.

### Account and network source backends, required

Included sources, each behind `RemoteSource`:

1. Google Drive.
2. Dropbox.
3. OneDrive.

Google Drive notes:

- OAuth device flow or companion sign-in. No password handling.
- Drive API listing and metadata for browse and search.
- File download with range requests for preview and inspection.
- Least-privilege read-only scope.
- Shared drives and shortcuts handled explicitly.
- Google-native files excluded from preview and import as audio or MPC
  files.
- Token storage, refresh, and expiry use the decided credential vault.
- Quota and rate-limit errors mapped to the common error model.

### Discovery

- Discovery is included: manual entry, mDNS, and WS-Discovery.
- Manual entry always works.
- Account sources use sign-in, not LAN discovery.
- Discovery failure must never block manual entry or sign-in.

### Auth and credential store

- Source profiles store source kind plus non-secret settings: host,
  share, username, account label, and options.
- Saved secrets go in a libsodium encrypted vault, unlocked by
  PIN or passphrase, with "don't ask again" auto-unlock option
  that Kramer can turn off.
- Passwords and tokens are never written to logs.
- On-screen keyboard on the takeover UI is required for server,
  share, username, and search entry. Secondary debug is built-in SSH; normal use never needs it.
- Account sources store refresh material only through the chosen
  credential store, in the decided credential vault.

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

Preview warp, decided by Kramer:

- Preview engine warps BPM and pitch to match current MPC
  settings.
- BPM warp has its own on/off toggle. Pitch warp has its own
  on/off toggle. The toggles are separate.
- Warp style is the Ableton-style Complex Pro job: polyphonic
  time-stretch and pitch shift with transient preservation.
  No Ableton code and no zplane elastique code. UI label is
  "Warp", not "Complex Pro".
- Warp engines included: Rubber Band R3 and Signalsmith Stretch.
  UI has an engine choice option. Default engine is Rubber Band
  R3. SoundTouch is not included.
- BPM warp on: time-stretch from original BPM to target BPM,
  pitch preserved unless pitch warp is also on.
- Pitch warp on: pitch-shift from original key/root to target
  key/root, tempo preserved unless BPM warp is also on.
- Both on: one warp process with time ratio and pitch shift
  together, no double processing.
- Preview shows original BPM/key, target BPM/key, stretch ratio,
  semitone shift, and source/confidence of BPM/key values.
- Manual override for original BPM, original key/root, target
  BPM, and target key/root.

Preview warp setting sources: decision needed from Kramer.
Muse recommendation only, not decided:

- Target BPM/key: read the saved current MPC project `.xpj`
  after the save-first warning; manual entry fallback in
  CrateBridge, remembering last values.
- Sample original BPM/key: file metadata first, filename second,
  detection third with confidence shown, manual override always.
- Low-confidence sample: warp stays off for that sample until
  Kramer sets original BPM/key. No silent wrong warp.
- Gemini must not guess the setting-source route.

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

### Import, copy, and sync

- Queue with per-file state.
- Destination abstraction for local storage.
- Clash policy: skip, or rename the incoming copy. Never overwrite an existing file.
- Retry and resume where practical.
- Size check, checksum when practical.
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
   Exact warning surface before MPC stops is to check; if no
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
   included only where decided by Kramer; controls not decided by Kramer are marked decision needed from Kramer and must not be claimed working.
7. LVGL Linux DRM/evdev design. No separate proof phase.
   Enumerate `/dev/dri/card*` and `/dev/input/event*`, read panel
   mode from DRM, software rendering, double buffering and page
   flip, evdev touch calibration and axis handling.
8. Audio preview is direct ALSA output with runtime card
   enumeration and clean ALSA close before MPC restore.

Framework:

- Chosen framework: LVGL. Embedded touch UI, lists, buttons,
  sliders, keyboard, light runtime.
- No silent framework switch. If the DRM/KMS route fails,
  report error evidence for Kramer's decision.
- Web UI is not the main UI. Secondary debug is built-in SSH. It does not replace the LVGL takeover UI.
- Plugin touchscreen UI is not the CrateBridge UI.

Core modules must not depend on the shell. Preview audio route must
still be decided on hardware.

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
- Read-only launcher drive needs an alternate log location.
- Clear exit path on screen, plus a hardware escape route only if
  decided. Exit, crash, and watchdog restore are all tested.
- Save-work warning before takeover, every time the risk exists.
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

## Decided design

Kramer decided this design. Muse researches design choices and
recommends to Kramer first. Kramer decides. Gemini implements the
decided design and parse-checks it. Gemini does not choose a design
route. A design choice not decided by Kramer is marked decision
needed from Kramer.

Implementation order decided by Kramer: start with items 1-7, then
items 8-9. Item 10 from the earlier list is included into item 3, so
all sources are in item 3 together.

1. Launcher, full-screen takeover app, and packaging.
2. `RemoteSource` core.
3. All sources together: local storage, SMB, AFP, Google Drive,
   Dropbox, and OneDrive.
4. Audio preview and cache.
5. MPC file inspection.
6. Import and copy.
7. Full-screen takeover UI.
8. Kit builder.
9. Tests, docs, and packaging.

Stack decided by Kramer:

- C++17 native app.
- CMake.
- LVGL.
- libcurl for HTTP and cloud sources.
- Native C libraries behind `RemoteSource`.
- SMB library: `libsmb2` behind `RemoteSource`.

Sources and credentials:

- Every source is read-only.
- No delete, move, rename, or overwrite-in-place.
- Explicit copy/import to a chosen local destination is included.
- Saved secrets go in a libsodium encrypted vault.
- Kramer unlocks the vault with PIN or passphrase.
- Kramer can key in PIN or passphrase once and choose
  "don't ask again", so later starts auto-unlock saved secrets.
- Kramer can turn "don't ask again" off.
- No plain-text secrets.
- No secrets in logs, repository, fixtures, or screenshots.
- Saved profiles show source, host or account label, and username,
  never password or token.

Audio preview:

- Direct ALSA output from CrateBridge.
- Enumerate ALSA cards at runtime.
- Prefer the MPC audio card, candidate `hw:CARD=Audio,DEV=0`.
- Query rate, format, channels, and period from the device.
- Use `S32_LE` and the other formats the device reports.
- Decode to stereo float, resample to the device rate, then convert
  to the device format.
- Play, stop, seek, loop, waveform peaks, and network buffering stay
  inside CrateBridge.
- Close ALSA before MPC restore on exit, crash, hang, and watchdog
  restore.
- The consolidated hardware test checks the exact MPC One G2 result:
  preview sound, volume behaviour, exit restore, and MPC sound after
  restore.

Display and touch:

1. LVGL Linux DRM/evdev design. No separate proof phase.
2. Enumerate `/dev/dri/card*` and `/dev/input/event*` at runtime.
3. Read panel mode from DRM: width, height, refresh, connector,
   and plane.
4. Software rendering. No GPU or EGL dependency.
5. Double buffering and page flip where DRM allows it.
6. Read touch through evdev, with calibration and axis handling
   matching the MPC touchscreen.
7. Restore MPC cleanly on exit, crash, hang, and watchdog restore.
   No stranded black screen.
8. The consolidated hardware test checks touch accuracy, scroll,
   keyboard entry, exit restore, and MPC screen after restore.
9. If the DRM/KMS route fails on the exact unit, report error
   evidence for Kramer's decision. No silent framework switch.

Debug:

- Main UI is the LVGL full-screen takeover UI.
- Secondary debug is built-in SSH.
- SSH debug is key-only safe.
- No password-auth assumption.
- No credentials or tokens in logs or repository.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, account switching is explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route stops a source working, Gemini reports error evidence for Kramer's decision. A source with an error is never silently dropped or claimed working.
