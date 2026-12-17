# Implementation plan

## One consolidated build, no small phases

Coding is one consolidated Gemini build scope in one pass.
Muse provides plan, requirements, review, then builds, packages,
and tests once consolidated. Kramer does one consolidated hardware
test run, not piecemeal rounds.

Implementation order decided by Kramer: start with items 1-7, then
items 8-9. All sources are in item 3 together. Technical
dependencies are explained as dependencies only. They are not
separate Kramer approvals, builds, installs, or tests.

## Consolidated scope

1. Launcher, full-screen takeover app, and packaging
   - Re-read current official SDK launcher material.
     See [Official SDK](OFFICIAL-SDK.md).
   - `Launchers` folder, `launcher.json`, 70x70 `button.png` icon (launcher works without the icon), POSIX `sh` entry script.
   - Mode-menu appearance, rescan without restart, start, logging,
     read-only-drive alternate log, single-instance guard.
   - Save-work warning before takeover. MPC app stopped or
     suspended only by the documented route.
   - Full-screen UI owns the MPC touchscreen. Clean exit restores
     MPC. Supervisor or watchdog restores MPC after crash or hang.
     No stranded black screen.
   - LVGL Linux DRM/evdev design. No separate proof phase.
   - Enumerate `/dev/dri/card*` and `/dev/input/event*`, read panel
     mode from DRM, software rendering, double buffering and page
     flip, evdev touch calibration and axis handling.
   - Pads, buttons, and encoder mapping are decision needed from
     Kramer.
2. `RemoteSource` core
   - Interface, capability flags, auth states, source registry,
     errors, profiles, and fake second source for tests.
   - Browse, preview, inspection, import, and kit building depend
     only on this abstraction, never on SMB-specific types.
3. All sources together: local storage, SMB, AFP, Google Drive,
   Dropbox, and OneDrive
   - SMB library is `libsmb2` behind `RemoteSource`.
   - Stack is C++17, CMake, LVGL, libcurl for HTTP and cloud sources, native C libraries behind `RemoteSource`.
   - Manual server entry, connection test, share and folder listing,
     sorting, filtering, search, saved profiles without plain-text
     passwords, clear errors, SMB1 refusal.
   - Discovery is included: manual entry, mDNS, and WS-Discovery.
     Manual entry always works. Discovery errors are reported with
     error evidence for Kramer's decision.
4. Audio preview and cache
   - Range-read streaming reader.
   - Decoders for WAV, AIFF/AIF, FLAC, MP3, and OGG.
   - Play, stop, seek, loop, waveform peaks, cache, latency and
     network-drop handling.
5. MPC file inspection
   - File-type detection, metadata readers per
     [File types](FILE-TYPES.md), referenced-sample extraction,
     relative-path resolution, missing-file report, and
     referenced-audio preview links.
6. Import and copy
   - Destination picker, copy queue, progress, retry, clash
     handling, size check, checksum when practical, and
     network-interruption recovery.
7. Full-screen takeover UI
   - Sources, browse, search, preview, inspection, import queue,
     kit builder, settings, health and error states, on the MPC
     touchscreen. Touch is primary input; pads, buttons, and encoder mapping are decision needed from Kramer.
   - LVGL Linux DRM/evdev design. No separate proof phase.
   - No silent framework switch. If the DRM/KMS route fails,
     report error evidence for Kramer's decision.
   - Dependency licence notices are included in packaging.
   - Web UI is not the main UI. Secondary debug is built-in SSH.
   - No plugin touchscreen UI.
8. Kit builder
   - Select samples from browse and preview.
   - Pad assignment, mute/choke groups, audition.
   - Save drum kit `.xpm` with copied samples in program data
     folder. Exact layout is checked with fixtures and in the
     consolidated hardware test.
   - References and licence notes:
     [Kit-builder references](KIT-BUILDER-REFERENCES.md).
9. Tests, docs, packaging
   - Unit and fixture tests, fake-source tests, redaction tests.
   - Updated docs and decision records.
   - Install, stop, remove, and recovery instructions.
   - One consolidated hardware test plan: exact steps in order,
     expected screen, sound, and file results, pass, fail, and
     decision-needed outcomes, and how to stop and remove CrateBridge.

## All sources implemented in this build

AFP, Google Drive, Dropbox, and OneDrive are implemented behind `RemoteSource`, together with local storage and SMB. Every source is included; source errors are reported with error evidence for Kramer's decision.

Google Drive design notes stay in [Protocols](PROTOCOLS.md):
OAuth device or companion flow, least-privilege read-only scope,
shared drives, shortcuts, Google-native exclusion, token storage,
refresh, quota, and rate limits.

## Decision-needed items

- Pads, buttons, and encoder mapping in takeover.
- Preview warp setting sources (target BPM/key route and sample original BPM/key route). Muse recommendation is stated in the preview warp section; Kramer decides.
- Expansion export scope.
- Exact kit program-data layout details not decided by Kramer.
- MPC metadata fields not decided by Kramer are left blank in UI.

Muse researches each item and recommends to Kramer first. Kramer
decides. Gemini implements the decided design and parse-checks it.

## Consolidated hardware test

One run, in order:

1. Install launcher, enable enhancements, open mode menu.
2. Save MPC work, start CrateBridge, check save-work warning,
   takeover screen, touch input, health, and logs.
3. Exit CrateBridge, confirm MPC restores cleanly. Start again,
   force crash and hang cases in the test plan, confirm watchdog
   restores MPC with no stranded black screen.
4. Connect to NAS share and computer share, browse and search.
5. Preview short and long audio, check waveform, cache, and sound.
6. Inspect MPC project, program, and expansion fixtures.
7. Import/copy to explicit internal, SD, USB/external, and
   NVMe-if-present destinations; local-to-local and SMB-to-local.
8. Build and save a kit, exit to MPC, load it in normal workflow.
9. Recover from Wi-Fi drop and NAS sleep.
10. Exit, remove CrateBridge, confirm MPC returns to normal.

Local storage work inside the same consolidated build:

1. Drive discovery/state for internal, SD, USB/external, NVMe if
   fitted/present; absent/read-only/unmounted states.
2. `RemoteSource` local backend: list/stat/search/range-read/
   download-copy, capabilities, opaque nodes, no path leakage.
3. Read-only browse/preview for every source; explicit destination picker;
   no delete/move/rename/overwrite-in-place.
4. Removal/unmount, permissions, hidden/system folders, large
   folder paging/indexing, symlink loop/escape, path canonicalisation.
5. Same LVGL browse/search/preview/inspect/import/cache/kit flow as
   SMB, including kit samples sourced from local drives.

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
