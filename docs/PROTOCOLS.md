# Protocols and sources

Every browsing source is included in the consolidated build: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive. Filename stays `PROTOCOLS.md` for link stability.

## SMB, required

- SMB2 and SMB3 are required.
- SMB1 is refused by design.
- NTLM authentication is required.
- Guest access is allowed only when the server offers it.
- Signing and encryption are required behaviour with `libsmb2`.
- Range reads are required for preview and inspection.
- Share listing and manual share entry are required behaviour.

Discovery:

1. Manual hostname or IP address always works.
2. mDNS discovery is included.
3. WS-Discovery is included.
4. If a discovery method errors on the MPC platform, report error evidence for Kramer's decision; manual entry still works and no browsing source is dropped.
5. Discovery results are suggestions, not trust decisions.

## SMB library

- SMB library is `libsmb2` behind `RemoteSource`, decided by Kramer.
- Guest and password login are required behaviour.
- Share and folder listing, stat, range reads, and download are
  required behaviour.
- Signing and encryption are required behaviour.
- SMB1-only servers get a clear refusal message.
- Dependency licence notices are included in packaging.

## AFP, required

- AFP is implemented in the consolidated build.
- Target AFP 3.x over TCP port 548, with guest/password authentication where offered and clear identity/security warnings.
- Modern macOS and NAS AFP behaviour is reported in the
  consolidated hardware test results.
- AFP fits the same `RemoteSource` interface as every other source: list, stat, search, range-read, download, auth state, capabilities.

Licence and helper design:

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

## Account and network sources, required

Google Drive, Dropbox, and OneDrive are implemented in the consolidated build. Each needs licence/API evidence, safe auth, capability declaration, pagination, quota/rate-limit handling, offline/error states, and tests. All fit `RemoteSource`; none leaks source-specific types into preview, inspection, import, cache, or kit building.

Source auth and behaviour:

1. Google Drive, Dropbox, OneDrive: OAuth/device-code/companion sign-in, read-only scope, token refresh/expiry handling, shared drives/folders/team spaces, shortcuts/links, provider search and range download where API permits.

### Google Drive notes

- Sign-in: OAuth device flow or companion sign-in. The app never sees
  or stores the account password.
- API use: file listing and metadata for browse and search; file
  download with range requests for preview and inspection.
- Scope: least privilege, read-only. No write scope.
- Shared drives: list and browse when the account permits.
- Shortcuts: resolve to target metadata, or label unresolved.
- Google-native files: excluded from audio and MPC preview/import.
- Tokens: storage in the decided credential vault, with refresh
  and expiry handling.
  No tokens in repo, fixtures, logs, crash reports, or screenshots.
- Quota and rate limits: map to common errors, back off, and tell the
  user plainly when to retry.
- Included in the same consolidated build as AFP and every other source.

## Security rules

- No credential logging.
- No plain-text password storage.
- No SMB1 support.
- Clear warning for guest or unencrypted connections.
- SMB is a LAN source. Cloud sources use official sign-in and APIs only.
  Exposing the MPC itself to the public internet is out of scope.
- Account tokens get the same protection as passwords.
- Server identity changes should be surfaced to the user.

## Local storage, required

- Internal storage, SD card, USB/external drives, NVMe if
  fitted/present, behind the same `RemoteSource` interface.
- Read-only browse/search/preview/inspect for every source; writes
  only as new files via explicit import/copy destination or kit save.
- No delete/move/rename/overwrite-in-place in this build.
- Handle removal/unmount, permissions/read-only media, hidden and
  system folders, large folders, Unicode/long names, case clashes,
  and symlinks (no follow outside root, loops, broken links).
- Local source is not a network protocol and needs no credentials;
  do not expose raw filesystem paths to UI/preview/kit layers.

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

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, account switching is explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route stops a source working, Gemini reports error evidence for Kramer's decision. A source with an error is never silently dropped or claimed working.
