# Decisions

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

## Closed decisions

### D1. Project licence: GPL-3.0

- Status: closed.
- Decision: CrateBridge is licensed under GPL-3.0.
- `LICENSE` contains the official GPL-3.0 text.
- Dependency licence notices are included in packaging.
- AFP uses the decided Netatalk Client GPL-2.0 separate-helper design.

### D2. Userspace client, no native mount assumption

- Status: closed.
- The app browses, previews, inspects, and copies.
- It must not assume the share appears as a native MPC drive.

### D3. All browsing sources in consolidated build

- Status: closed.
- Every source is implemented in the one consolidated build: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive.
- Every source is read-only, decided by Kramer: no delete, move,
  rename, or overwrite-in-place. Import/copy destinations are explicit
  and copy/import must not mutate the source.
- Every listed source is included in the consolidated build. Provider, API, licence, and platform errors are reported with error evidence for Kramer's decision, never silently dropped.
- Preview, inspection, import, and kit building depend only on the
  `RemoteSource` abstraction, never on SMB-specific types.

### D4. SMB1 refused

- Status: closed.
- SMB1-only servers get a clear refusal message.

## Closed design decisions

### D5. Language and runtime

- Status: closed, decided by Kramer.
- C++17 native app, CMake, LVGL, libcurl for HTTP and cloud sources, native C libraries behind `RemoteSource`.

### D6. UI shell route

- Status: decided. Full-screen takeover app.
- Kramer decision supersedes web or companion UI as main UI and plugin UI.
- Official SDK facts: [Official SDK](OFFICIAL-SDK.md).
- MPC 3.11 launcher is headless while MPC runs. It cannot show the
  browser on the MPC screen by itself.
- Route: launcher tile starts CrateBridge, save-work warning before
  takeover, MPC app stopped or suspended only by the documented
  route, CrateBridge owns the full MPC touchscreen.
- Clean exit restores MPC. Supervisor or watchdog restores MPC
  after crash or hang. No stranded black screen is acceptable.
  Restore must be idempotent and tested for exit, crash, and hang.
- Touch input required. Pads, buttons, and encoder mapping are
  decision needed from Kramer.
- LVGL Linux DRM/evdev design. No separate proof phase.
- Enumerate `/dev/dri/card*` and `/dev/input/event*` at runtime.
  Read panel mode from DRM. Software rendering, double buffering
  and page flip where DRM allows it, evdev touch calibration and
  axis handling, clean restore and watchdog restore.
- Framework: LVGL, decided by Kramer. No silent framework switch.
  If the DRM/KMS route fails, report error evidence for Kramer's
  decision.
- Web UI is not the main UI. Secondary debug is built-in SSH.
- No plugin touchscreen UI.

### D7. SMB library

- Status: closed, decided by Kramer.
- SMB library is `libsmb2` behind `RemoteSource`.
- Guest and password login, share and folder listing, stat,
  range reads, download, signing, encryption, clear errors, and
  SMB1-only refusal are required behaviour.

### D8. AFP included

- Status: closed. AFP is implemented in the consolidated build.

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

### D11. Account sources included

- Status: closed. Google Drive, Dropbox, and OneDrive are implemented in the consolidated build.
- Account sources use safe OAuth/device-code/companion sign-in, read-only scopes, token storage and refresh, shared-drive/folder, shortcut, quota, and rate-limit handling.

### D15. Preview warp

- Status: closed for engines and toggles; setting sources decision needed from Kramer.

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

### D9. Credential storage

- Status: closed, decided by Kramer.
- Saved secrets go in a libsodium encrypted vault.
- Kramer unlocks the vault with PIN or passphrase.
- Kramer can key in PIN or passphrase once and choose
  "don't ask again", so later starts auto-unlock saved secrets.
- Kramer can turn "don't ask again" off.
- No plain-text secrets. No secrets in logs, repository, fixtures,
  or screenshots.

### D10. Audio output route

- Status: closed, decided by Kramer.
- Direct ALSA output from CrateBridge.
- Enumerate ALSA cards at runtime, prefer the MPC audio card,
  candidate `hw:CARD=Audio,DEV=0`, query rate, format, channels,
  and period, use `S32_LE` and other reported formats, resample
  to the device rate, close ALSA before MPC restore.

### D12. One consolidated build, no small phases

- Status: closed.
- Kramer: no small phases, waste of time and tokens.
- Gemini does launcher, full-screen takeover UI, watchdog and MPC
  restore, `RemoteSource` core, SMB client, browse and search,
  preview, inspection, import and cache, kit builder, tests,
  packaging, and docs in one pass. D6 takeover is inside the same
  consolidated build, not a separate phase.
- Implementation order decided by Kramer: start with items 1-7,
  then items 8-9, with all sources included into item 3.
- Parse-check, wait Kramer confirmation, then whole scope.
- Muse builds, packages, and tests once consolidated.
- One consolidated hardware test plan and one hardware test run.

### D13. Local storage included source

- Decided: include local storage browsing in consolidated build.
- Drives: internal, SD, USB/external, NVMe if fitted/present.
- Same LVGL UI and browse/search/preview/import/cache/kit flow as SMB.
- Behind `RemoteSource`; read-only, decided by Kramer: no delete,
  move, rename, or overwrite-in-place. Explicit copy/import
  destinations; copy/import must not mutate the source.
- Removal/unmount, permissions, hidden/system folders, large
  folders, and symlinks must be handled safely and honestly.

### D14. Every source is read-only

- Status: closed, decided by Kramer.
- No delete, move, rename, overwrite-in-place, cleanup, or other
  source mutation for any source.
- Explicit copy/import to a chosen local destination is included.
  Copy/import creates new destination files and must not mutate the
  source. Name clashes use skip, or rename the incoming copy; never
  overwrite an existing file.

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
## Design Update — 26 December 2026 (Supersedes Earlier Conflicting Lines)

All items below were decided on 26 December 2026 and take precedence over earlier boilerplate until folded into the remaining docs.

### Scope Changes Summary
- **Added / Expanded:**
  - Hybrid Launcher + one-time startup add-in (OpenMPC v3.0 style).
  - Local web UI / companion page allowed (old "no web debug/admin surface" rule removed).
  - Network mounts support **Load and Save (with overwrite)**.
  - Shared MPC One G2 / MPC Live III baseline control map locked in.
- **Removed / Deferred:**
  - **Cloud OAuth sources** (Google Drive, Dropbox, OneDrive) deferred to an expansion stage / out of scope for now.
  - **"sync"** removed entirely (keep strictly to Copy/Import plus Save/Load).
  - **No rename and no move** on Network mounts for now.
  - **MPC Expansion bundle export** deferred (standalone `.xpm` drum kits + sample folders only).
  - Fake pre-takeover Cancel popup dropped (if user skips the startup add-in, Launcher tap is the save-first commitment).
- **Unchanged:** C++17, CMake, LVGL UI, direct ALSA audio preview, libsodium encrypted vault, key-only SSH debug, Rubber Band R3 (default) + Signalsmith Stretch (no SoundTouch, no Ableton/zplane code), GPL-3.0, single consolidated build (items 1-7, then 8-9), and no silent switches, fallbacks, or guards.

### Locked-In Decisions (Q1-Q11)
1. **Q1 — Hybrid Launcher + one-time startup add-in:**
   - Mode-menu Launcher tile (`Launchers/CrateBridge/`) provides easy access.
   - One-time opt-in startup add-in lets CrateBridge run alongside `acvs`, open without stopping MPC or losing unsaved work, and hook stock MPC Save/Load to add a 3rd **Network** option beside **Internal** and **External** for saving and loading.
   - Leaves root `autorun.sh` free for other mods and boot selectors.
   - If the user skips the add-in, the Launcher still works standalone by stopping `acvs` (save-first commitment, no fake pre-takeover Cancel popup).
2. **Web UI guard removed:**
   - Drop the "no web debug/admin surface" restriction. A local web UI / companion page is allowed for configuring mounts and credentials alongside the on-device UI.
3. **Q2 — Network Save/Load permissions:**
   - Allow **Load and Save (with overwrite)** on Network mounts.
   - Explicitly **no rename and no move** for now.
4. **Q3 — Cloud sources deferred:**
   - Google Drive, Dropbox, and OneDrive (plus OAuth) are deferred to an expansion stage and out of scope for the current build.
   - Initial core sources: **Local storage** (internal, SD, USB/external, NVMe if present), **SMB2/3** (`libsmb2`, SMB1 refused), and **AFP** (separate GPL-2.0 helper).
5. **Q4 — Vault "don't ask again" threat model:**
   - Keep the "don't ask again" auto-unlock toggle for convenience, and explicitly document it as **convenience-only** (prevents casual plaintext exposure in logs/configs/screenshots; does not protect against root/SSH/SD-card access).
6. **Q5 — AFP helper pinned upstream and IPC:**
   - Pin **`Netatalk/netatalk-client`** (GPL-2.0) in a separate helper process calling its C API (`libafpsl` / `libafpclient`) directly.
   - IPC between CrateBridge (GPL-3.0) and helper (GPL-2.0): **Unix domain socket** with length-prefixed JSON control messages and raw binary data streaming for reads/writes.
   - Ship GPL-2.0 license notices and corresponding source/offer for the helper.
7. **Q6 — Warp R3 CPU underrun behavior:**
   - Pre-render/buffer Rubber Band R3 preview clips to local cache before playing (showing a brief "Rendering Warp..." indicator) if real-time playback cannot keep up.
   - Show a one-tap manual switch to Signalsmith Stretch. Never silently switch warp engines.
8. **Q7 — "Sync" removed:**
   - Remove all "sync" wording from `README.md`, `docs/ARCHITECTURE.md`, and related docs. Stick strictly to Copy/Import plus Save/Load (with overwrite, no rename or move).
9. **Q8 — Preview Warp setting sources:**
   - **Target BPM/key:** read from saved `.xpj` project (with manual override/fallback remembering last values).
   - **Sample original BPM/key:** file metadata first, filename second, detection third (showing confidence), manual override always.
   - **Low-confidence sample:** keep Warp off for that sample until original BPM/key is set manually (no silent wrong warp).
10. **Q9 — Baseline control map (touchscreen stays primary):**
    - Data encoder: turn = scroll file/folder lists, push = open/select.
    - Cursor arrows and `+` / `-`: move selection and step folders.
    - Play / Stop: audition or stop selected sample (`SHIFT` toggles Warp preview).
    - Pads 1-16: audition first 16 visible audio files (or trigger assigned pads in Kit Builder).
    - Q-Links 1-4: Preview Volume, Seek/Start offset, Target BPM, Pitch shift (semitones).
    - Note: MPC One G2 and MPC Live III share the Gen 2 8-core ARM platform. Live III adds MPCe 3D pads, 16 step buttons, a touch strip, 8 GB RAM, and 128 GB + SATA bay (One G2: 4 GB RAM, 64 GB). Baseline map stays on shared controls.
11. **Q10 — Expansion export scope:**
    - Export standalone `.xpm` drum kits + their sample folders only. Defer full MPC Expansion bundle packaging (`Expansion.xml`, artwork, preview clips, tags).
12. **Q11 — First build target and exit criteria:**
    - Prove the full consolidated build (Local, SMB2/3, AFP, UI, Warp, Kit Builder, tests) on **host Linux first**.
    - Pin and verify the target MPC cross-compile sysroot and `file32` / `file64` arch in `launcher.json` before claiming hardware-ready packaging.
