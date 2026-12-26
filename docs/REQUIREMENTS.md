# Requirements

## Product statement

CrateBridge is a userspace sound-file source client for MPC standalone
units.

It lets the user browse local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB2/3 (`libsmb2`, no SMB1), and AFP (separate GPL-2.0 helper), preview audio with Warp, inspect MPC files, copy selected material to local MPC storage, and Load/Save (with overwrite; no rename or move) on Network mounts. Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to an expansion stage.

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
- Decided by Kramer: main UI is the LVGL UI on the MPC touchscreen,
  with a local web UI / companion page allowed for configuring mounts
  and credentials alongside the on-device UI. Secondary debug is
  built-in key-only SSH.
- Decided by Kramer: Network mounts allow Load and Save (with
  overwrite). Explicitly no delete, no rename, and no move for now.
  Browsing and preview must not modify source files. Explicit
  Copy/Import to a chosen local destination is included; it must not
  mutate the source.

## Users

- MPC standalone owner with samples on local drives, NAS/computer shares, account/cloud storage, or another included source.
- Large library user, including libraries over 250 GB.
- User who wants to audition before copying.
- User who wants to check a project or program before import.

## Functional requirements

### Sources and connection

1. Core sources are local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB2/3 (`libsmb2`, SMB1 refused), and AFP (`Netatalk/netatalk-client` GPL-2.0 helper via Unix domain socket). Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to an expansion stage. Add each core source with its safe host/login flow.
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

Preview Warp requirements (full rules in [Decisions](DECISIONS.md#d15-preview-warp)):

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
4. Copy/Import name clashes use skip, or rename-the-incoming-copy choices (never overwrite an existing file). Network mounts allow Load and Save (with overwrite); explicitly no delete, no rename, and no move for now.
5. Retry failed files without restarting the whole queue.
6. Check copied size, and checksum when practical.
7. Keep partial files clearly marked or remove them on failure.

### Kit builder, in consolidated build

1. Build a drum kit `.xpm` from browsed or previewed samples.
2. Assign samples to pads.
3. Set mute or choke groups.
4. Audition pads before saving.
5. Copy samples into the program data folder beside the program.
6. **Expansion export scope (decided):** export standalone `.xpm` drum
   kits + sample folders only; defer full MPC Expansion bundle
   packaging (`Expansion.xml`, artwork, preview clips, tags).
7. See [Kit-builder references](KIT-BUILDER-REFERENCES.md).

### UI shell: hybrid Launcher + opt-in startup add-in

1. Mode-menu Launcher tile (`Launchers/CrateBridge/`) provides easy
   opening.
2. One-time opt-in startup add-in (OpenMPC v3.0 style) runs alongside
   `acvs`, opens CrateBridge without stopping MPC or losing unsaved
   work, hooks stock MPC Save/Load to add a 3rd **Network** option
   beside **Internal** and **External**, and leaves root `autorun.sh`
   free for other mods.
3. **Standalone fallback (if user skips the add-in):** Launcher stops
   `acvs` (Launcher tap is the save-first commitment; **no fake
   pre-takeover Cancel popup**). Clean exit restores MPC; supervisor or
   watchdog restores MPC after crash or hang. No stranded black screen.
   Restore is idempotent.
4. Touch input is primary. Baseline control map is shared across MPC
   One G2 and Live III (Data encoder, cursor arrows & `+`/`-`,
   Play/Stop + `SHIFT` Warp, Pads 1–16, Q-Links 1–4); see
   [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in).
5. Standalone takeover uses LVGL Linux DRM/evdev (enumerate
   `/dev/dri/card*` and `/dev/input/event*`, read panel mode, software
   rendering, double buffering/page flip, evdev touch calibration).
6. Audio preview is direct ALSA output, runtime card enumeration,
   candidate `hw:CARD=Audio,DEV=0`, device query, resample, close
   ALSA before MPC restore.
7. Framework: LVGL. No silent framework switch. If the DRM/KMS
   route fails, report error evidence for Kramer's decision.
   Dependency licence notices are included in packaging.
8. **Local web UI / companion page is allowed** for configuring mounts
   and credentials alongside the on-device LVGL UI. Secondary debug is
   built-in key-only SSH.
9. No plugin touchscreen UI.

### Local storage source, required

1. Local storage is a core source in the consolidated build,
   equal to SMB2/3 and AFP.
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
7. Decided by Kramer: browsing and preview do not modify source files,
   and Copy/Import never deletes or changes the source. Network mounts
   allow Load and Save (with overwrite); explicitly no delete, no
   rename, and no move for now.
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

### Core vs deferred sources

1. Core sources in this consolidated build: **Local storage**,
   **SMB2/3** (`libsmb2`, SMB1 refused), and **AFP**
   (`Netatalk/netatalk-client` GPL-2.0 separate helper via Unix domain
   socket).
2. Each fits the same browsing, preview, inspection, import, cache, and
   kit-builder model through `RemoteSource`.
3. **Cloud OAuth sources (deferred):** Google Drive, Dropbox, and
   OneDrive (plus OAuth/device-code sign-in) are deferred to an
   expansion stage and out of scope for the current build. See
   [Decisions](DECISIONS.md#d11-cloud-oauth-sources-deferred).

## Non-functional requirements

- Responsive UI during network reads.
- Takeover UI stays responsive during network reads, preview,
  import, and watchdog supervision.
- Bounded cache size with user-visible clear-cache action.
- Safe handling of network drops and server sleep.
- No plain-text password storage.
- No credential material in logs, crash reports, or screenshots.
- LAN sources work on home LAN. Exposing the MPC itself to the public
  internet is out of scope. (Cloud OAuth sources are deferred to an
  expansion stage.)
- Clear decision-needed labels where platform behaviour is not decided.

## User stories

1. As a user, I connect to my NAS and browse my sample folders.
2. As a user, I tap a WAV file and hear it before copying.
3. As a user, I open a program file and see which samples it needs.
4. As a user, I copy a chosen kit folder to local storage.
5. As a user, I see exactly which referenced files are missing.
6. As a user, I reconnect after NAS sleep without retyping everything.
7. As a user, I configure mounts and credentials via the on-device LVGL
   UI or the local web UI / companion page.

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
- Opt-in startup add-in runs alongside `acvs` (3rd **Network** option
  in stock MPC Save/Load, leaving `autorun.sh` free); standalone
  fallback stops `acvs` on Launcher tap (save-first commitment, no fake
  pre-takeover Cancel popup), with clean exit, crash restore, and hang
  watchdog restore all passing on MPC hardware with no black screen.
- Consolidated build and test suite pass on host Linux first, then
  target MPC cross-compile sysroot and `file32`/`file64` arch are
  pinned and verified before hardware-ready packaging.
- Hardware limits are documented from tests, not guessed.

Local storage acceptance:

- Internal, SD, USB/external, and NVMe-if-present appear in source
  picker with present/absent/read-only state.
- Browse/search/preview/inspect/import/kit flow matches SMB.
- Drive removal, permission denial, hidden/system folders, large
  folders, symlink loop/escape, and same-drive copy clash are
  handled without data loss or false success.

## Decided design

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates).
