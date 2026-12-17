# UX

## Shell reality

- Decided: CrateBridge UI is a full-screen takeover app on the MPC
  touchscreen. This supersedes web or companion UI as main UI and
  plugin UI.
- MPC 3.11 launcher start is headless while MPC runs, so the
  launcher starts CrateBridge, the user is warned to save MPC work,
  MPC is stopped or suspended by the documented route, then
  CrateBridge owns the full screen.
- Save-work warning before takeover, every time the risk exists.
  The warning must say MPC will close or suspend, unsaved work may
  be lost, and how to cancel and return to MPC to save first.
- Clean exit is always visible on screen and restores MPC.
  Crash or hang is caught by a supervisor or watchdog, which
  restores MPC. No stranded black screen.
- Touch is the primary input. Pads, buttons, and encoder mapping
  are decision needed from Kramer.
- Service health, version, source state, and last error are visible
  in the takeover UI, including after a restored crash.
- Second launcher start behaviour must be plain: already running,
  restarted, or stopped, never silent confusion, and never a
  second takeover attempt over a running CrateBridge.
- Web UI is not the main UI; secondary debug is built-in SSH. Normal use never needs a phone,
  tablet, or computer browser.
- No plugin touchscreen UI.

## Main screens

1. Sources.
2. Browse.
3. Preview or inspect.
4. Import queue.
5. Settings.

## Browse

- Breadcrumb path.
- Folder and file rows with type icon or label.
- Size and modified date where space allows.
- Sort control.
- Filter control: all, audio, MPC, folders.
- Search in current folder.
- Indexed search when available.
- Multi-select for import.
- Clear loading, empty, and error states.

## Preview

- File name and folder.
- Waveform when available.
- Play, stop, seek, loop.
- Time, duration, format metadata.
- Previous and next audio file.
- Import button.
- Unsupported file message in plain language.
- Warp controls: BPM warp toggle, pitch warp toggle, engine
  choice (Rubber Band R3 default, Signalsmith Stretch).
- Warp readout: original BPM/key, target BPM/key, stretch
  ratio, semitone shift, source/confidence, manual override.

## Inspect

- MPC file summary.
- Referenced samples list.
- Found and missing counts.
- Tap a found sample to preview it.
- Copy file only, or copy with dependencies.
- Fields not read are left blank.

## Import

- Destination picker.
- Queue list with per-file progress.
- Overall progress.
- Pause, cancel, and retry failed.
- Clash choices: skip, or rename the incoming copy. Never overwrite an existing file.
- Completion summary with failures listed.

## Source and credential entry

- Source picker shows source kind and capability limits plainly.
- Actions a source cannot do are hidden or disabled with a reason.
- On-device entry must be usable with touch. Hardware controls
  help only where their mapping is decided.
- On-screen keyboard is required. Secondary debug is built-in SSH; normal entry is on the MPC screen.
- Password field is masked. Account sources use sign-in flow, never a
  password field in the app.
- Test connection or sign-in before save.
- Saved profile shows source, host or account label, and username,
  never password or token.
- Expired sign-in offers sign-in again, not a dead error screen.

## Errors

- Say what failed.
- Say what the user can check.
- Keep technical detail available but secondary.
- Never show passwords or tokens in error text.
- Quota and rate-limit errors say when to retry.
- Network drop during preview stops cleanly and offers retry.

Framework: LVGL, chosen. No silent framework switch. If LVGL display or input backend cannot work, report evidence
as decision needed from Kramer.

## Local storage UX

- Source picker lists Internal, SD Card, USB/External drives, and
  NVMe if fitted/present, each with present, absent, read-only, or
  unavailable state and free space when known.
- Same browse/search/preview/inspect/import/kit screens as SMB.
  Source badge stays visible so local vs SMB is never ambiguous.
- Read-only for every source: no delete/move/rename/overwrite-in-place buttons.
- Import/copy always shows source, destination drive/folder, clash
  choice, and progress. Same-drive copy warns if destination is
  inside source folder.
- Drive removed/unmounted: clear banner, operations stop safely,
  partial copy marked incomplete, retry offered after reinsertion.
- Hidden/system folders hidden by default; show-hidden is explicit
  setting; system folders labelled.
- Large folders load incrementally with progress and cancel; search
  shows indexing/skipped-unreadable counts.
- Symlinks labelled; escaping/loop/broken links not followed by
  default, with reason shown.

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
