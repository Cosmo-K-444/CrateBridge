# Requirements

## Product statement

CrateBridge is a userspace sound-file source client for MPC standalone
units.

It lets the user browse local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive, preview audio, inspect MPC files, and copy selected material to local MPC storage, from a full-screen takeover UI on the MPC touchscreen.

## Scope authority

- Kramer decides what is included, excluded, or decision-needed.
- Kramer also decides implementation order. Muse and Gemini do
  not decide what is implemented first or later. Lists are scope
  inventories, not order. Technical dependencies may be explained
  as dependencies only. If an order decision is needed, mark it
  decision needed from Kramer.
  Muse and Gemini do not decide scope exclusions.
- Everything Kramer listed is included in the consolidated build:
  every browsing source, discovery, browse, search, preview,
  inspection, import/copy, cache, kit builder, LVGL full-screen
  takeover UI, restore/watchdog, tests, docs, and packaging.
- Nothing listed by Kramer may be labelled as a lesser scope item,
  dropped, or deferred by Muse or Gemini.
- Anything not yet decided by Kramer is marked
  "decision needed from Kramer" in the parse-check. Gemini asks;
  Gemini does not decide it alone.
- Decided by Kramer: main UI is the LVGL full-screen takeover UI.
  Secondary debug is built-in SSH, not a web debug/admin surface.
- Decided by Kramer: every source is read-only. No delete, move,
  rename, or overwrite-in-place. Browsing and preview must not modify
  source files. Explicit copy/import to a chosen local destination is
  included; it must not mutate the source.

## Users

- MPC standalone owner with samples on local drives, NAS/computer shares, account/cloud storage, or another included source.
- Large library user, including libraries over 250 GB.
- User who wants to audition before copying.
- User who wants to check a project or program before import.

## Functional requirements

### Sources and connection

1. All sources are included: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive. Add each with its safe host/account/sign-in flow.
2. Support guest access only when the server allows it.
3. Test connection before saving.
4. Save multiple source profiles.
5. Show clear errors for unreachable host, bad share, bad login, and
   expired account sign-in.
6. Never log passwords, tokens, or full credential material.
7. Every source declares its capabilities before use: browse,
   range-read, search, offline cache, and account auth.
8. UI hides or disables actions the selected source cannot do.
9. Preview, inspection, import, and kit building use only the common
   source abstraction. They must not depend on SMB types.

### Browsing

1. List shares, drives, or top-level folders when the source supports it.
2. Browse folders and files.
3. Show name, type, size, and modified date when available.
4. Sort by name, date, size, and type.
5. Filter by audio, MPC files, folders, or all files.
6. Search within the current folder.
7. Search indexed folders when an index exists.
8. Handle very large folders without freezing the UI.
9. Remember last folder per source profile.

### Audio preview

1. Preview WAV, AIFF/AIF, FLAC, MP3, and OGG files.
2. Provide play, stop, seek, and loop where practical.
3. Show duration, sample rate, channels, and bit depth when known.
4. Show waveform when peaks can be read or cached.
5. Start preview without downloading the whole file when possible.
6. Cache recently previewed files or peaks.
7. Stop preview cleanly when leaving the file or folder.
8. Report unsupported or damaged audio plainly.
9. Warp preview BPM and pitch to match current MPC settings,
   with separate on/off toggles and engine choice.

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

### MPC file inspection

1. Inspect MPC project, program, expansion, track, pattern, sequence,
   MIDI, and preset files listed in [File types](FILE-TYPES.md).
2. Show metadata that can be read safely.
3. List referenced samples and related files.
4. Resolve relative paths against the inspected file location.
5. Report missing dependencies by name and expected path.
6. Preview referenced audio when it can be resolved in the source.
7. Never claim full project playback preview unless decided on hardware.

### Import and copy

1. Copy one file, several files, or a folder.
2. Choose explicit destination on internal, SD, USB/external,
   or NVMe storage if present. Show source and destination.
3. Show queue, progress, speed, and remaining files.
4. Handle name clashes with skip, or rename-the-incoming-copy choices. Never overwrite an existing file.
5. Retry failed files without restarting the whole queue.
6. check copied size, and checksum when practical.
7. Keep partial files clearly marked or remove them on failure.

### Kit builder, in consolidated build

1. Build a drum kit `.xpm` from browsed or previewed network samples.
2. Assign samples to pads.
3. Set mute or choke groups.
4. Audition pads before saving.
5. Copy samples into the program data folder beside the program.
6. Expansion export scope is decision needed from Kramer.
7. See [Kit-builder references](KIT-BUILDER-REFERENCES.md).

### Full-screen takeover UI

1. UI is a full-screen takeover app on the MPC touchscreen. This
   supersedes web or companion UI as main UI and plugin UI.
2. Launcher starts CrateBridge. Save-work warning before takeover,
   with cancel back to MPC. MPC stopped or suspended only by the
   documented route.
3. Clean exit restores MPC. Supervisor or watchdog restores MPC
   after crash or hang. No stranded black screen. Restore is
   idempotent.
4. Touch input required for all normal use. Pads, buttons, and
   encoder mapping are decision needed from Kramer.
5. LVGL Linux DRM/evdev design. No separate proof phase.
   Enumerate `/dev/dri/card*` and `/dev/input/event*`, read panel
   mode from DRM, software rendering, double buffering and page
   flip, evdev touch calibration and axis handling.
6. Audio preview is direct ALSA output, runtime card enumeration,
   candidate `hw:CARD=Audio,DEV=0`, device query, resample, close
   ALSA before MPC restore.
7. Framework: LVGL. No silent framework switch. If the DRM/KMS
   route fails, report error evidence for Kramer's decision.
   Dependency licence notices are included in packaging.
8. Web UI is not the main UI. Secondary debug is built-in SSH.
   Normal use never needs another device.
9. No plugin touchscreen UI.

### Local storage source, required

1. Local storage is a included source in the consolidated build,
   equal to SMB and every other included source.
2. Browse MPC internal storage, SD card, USB/external drives, and
   NVMe if fitted and present. Absent drives are shown as absent or
   omitted plainly, never as empty working drives.
3. Same LVGL full-screen UI and same browse, search, sort, filter,
   preview, MPC inspection, import/copy, cache, and kit-builder flow
   as SMB.
4. Local backend implements the same `RemoteSource` abstraction
   (local source behind the common interface). UI, preview,
   inspection, import, cache, and kit builder must not depend on
   local filesystem paths or SMB types.
5. Read-only browsing and preview for every source. Browsing, searching,
   previewing, inspecting, and kit audition must not modify source
   files, timestamps where avoidable, or folder contents.
6. Import/copy destinations are explicit: user picks destination
   drive and folder, sees source and destination, clash handling,
   and progress. Copying within same drive, between local drives,
   and SMB-to-local/local-to-local all use the same queue rules.
7. Decided by Kramer: every source is read-only. No delete, move,
   rename, overwrite-in-place, cleanup, or other source mutation.
   Browsing and preview do not modify source files, and import never
   deletes or changes the source.
8. Handle drive removal, unmount, sleep, and reinsertion during
   browse, preview, search, import, and kit building: stop safely,
   mark source unavailable, keep partial-copy state honest, offer
   retry/resume only when safe, never claim success.
9. Handle permissions and read-only drives: unreadable folders/files
   show a clear reason, are skipped in search with a count, and do
   not crash browsing.
10. Hidden and system folders: hidden by default, with an explicit
    show-hidden setting. System/reserved folders are labelled and
    protected from import destination mistakes where identifiable.
11. Large folders and libraries: incremental/paged listing, search
    index/cache with invalidation, cancelable scan, progress, no UI
    freeze, bounded memory.
12. Symlinks: do not follow by default outside the selected drive
    root; detect loops, broken links, and links escaping the root,
    label them, and require explicit setting before following.
13. Path safety: canonicalise paths, prevent `..` escape from the
    selected root, handle long names, Unicode, case sensitivity,
    reserved names, and duplicate names differing only by case.

### All included sources

1. AFP, Google Drive, Dropbox, and OneDrive are implemented in the consolidated build, together with local storage and SMB.
2. Each fits the same browsing, preview, inspection, import, cache, and kit-builder model through `RemoteSource`.
3. Licence, account approval, quota, privacy, rate-limit, and maintenance evidence is recorded per source. A source error is reported as decided/documented/decision-needed/stopped by an error, never silently dropped.

### Google Drive

1. Sign-in uses OAuth device flow or companion sign-in. No password is
   typed into or stored by the app.
2. Scope is least privilege, read-only access.
3. Browse My Drive and shared drives when the account allows them.
4. Shortcuts resolve to their target or are labelled unresolved.
5. Google-native documents are excluded from audio and MPC preview.
6. Token storage, refresh, expiry, and expiry handling must be designed before
   coding. Tokens never appear in repo, logs, or screenshots.
7. Quota and rate-limit errors are shown plainly with retry guidance.

## Non-functional requirements

- Responsive UI during network reads.
- Takeover UI stays responsive during network reads, preview,
  import, and watchdog supervision.
- Bounded cache size with user-visible clear-cache action.
- Safe handling of network drops and server sleep.
- No plain-text password storage.
- No credential material in logs, crash reports, or screenshots.
- LAN sources work on home LAN. Account/cloud sources use official sign-in and API rules; exposing the MPC itself to the public internet is out of scope.
- Clear decision-needed labels where platform behaviour is not decided.

## User stories

1. As a user, I connect to my NAS and browse my sample folders.
2. As a user, I tap a WAV file and hear it before copying.
3. As a user, I open a program file and see which samples it needs.
4. As a user, I copy a chosen kit folder to local storage.
5. As a user, I see exactly which referenced files are missing.
6. As a user, I reconnect after NAS sleep without retyping everything.
7. As a user, I sign in to Google Drive, Dropbox, or OneDrive and preview samples there with the same browse and preview flow as every other source.

## Acceptance criteria

- SMB2/3 browse works against at least one NAS and one computer share.
- SMB1-only servers are refused with a clear message.
- Audio preview starts quickly on LAN for short samples.
- Long audio can seek without full download, or the limit is documented.
- MPC inspection reports metadata and dependencies honestly.
- Missing dependencies are listed, not hidden.
- Copy queue completes, reports failures, and can retry.
- Passwords and account tokens never appear in logs.
- A fake second source can drive browse, preview, and import tests
  without SMB code, proving the abstraction is real.
- Save-work warning, takeover, clean exit, crash restore, and hang
  watchdog restore all pass on MPC hardware with no black screen.
- Hardware limits are documented from tests, not guessed.

Local storage acceptance:

- Internal, SD, USB/external, and NVMe-if-present appear in source
  picker with present/absent/read-only state.
- Browse/search/preview/inspect/import/kit flow matches SMB.
- Drive removal, permission denial, hidden/system folders, large
  folders, symlink loop/escape, and same-drive copy clash are
  handled without data loss or false success.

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
