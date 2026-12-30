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
- Decided by Kramer: main UI is the LVGL full-screen takeover / overlay UI,
  with a local web UI / companion page allowed for configuring mounts
  and credentials alongside the on-device UI. Secondary debug is
  built-in key-only SSH.
- Decided by Kramer: Network mounts allow Load and Save (with
  overwrite). Explicitly no delete, no rename, and no move for now.
  Browsing and preview must not modify source files. Explicit
  Copy/Import to a chosen local destination is included; it must not
  mutate the source.

## Closed decisions

### D1. Project licence: GPL-3.0

- Status: closed.
- Decision: CrateBridge is licensed under GPL-3.0.
- `LICENSE` contains the official GPL-3.0 text.
- Dependency licence notices are included in packaging.
- AFP uses the decided Netatalk Client GPL-2.0 separate-helper design.

### D2. Userspace client, no OS/kernel mount assumption

- Status: closed.
- The app browses, previews, inspects, and copies in userspace.
- It must not assume the share appears as a native OS/kernel MPC drive.
- When the opt-in startup add-in is installed, stock MPC Save/Load is
  hooked to add a 3rd **Network** option beside **Internal** and
  **External** for saving and loading.

### D3. Core browsing sources in consolidated build

- Status: closed (updated 26 Dec 2026).
- Core sources in the consolidated build: local storage (internal, SD,
  USB/external drives, NVMe if fitted/present), SMB2/3 (`libsmb2`, SMB1
  refused), and AFP (separate GPL-2.0 helper).
- Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to
  an expansion stage / out of scope for the current build (see D11).
- Network mounts allow Load and Save (with overwrite). Explicitly no
  delete, no rename, and no move for now. Copy/Import destinations are
  explicit and copy/import must not mutate the source.
- Core sources are never silently dropped. Provider, API, licence, and
  platform errors are reported with error evidence for Kramer's decision.
- Preview, inspection, import, and kit building depend only on the
  `RemoteSource` abstraction, never on SMB-specific types.

### D4. SMB1 refused

- Status: closed.
- SMB1-only servers get a clear refusal message.

## Closed design decisions

### D5. Language and runtime

- Status: closed, decided by Kramer.
- C++17 native app, CMake, LVGL, native C libraries behind `RemoteSource` (`libsmb2` for SMB2/3). `libcurl` is not required for the initial core build while cloud OAuth sources are deferred (see D11).

### D6. UI shell route — Hybrid Launcher + one-time startup add-in

- Status: closed (updated 26 Dec 2026).
- Official SDK facts: [Official SDK](OFFICIAL-SDK.md).
- Mode-menu Launcher tile (`Launchers/CrateBridge/`) provides easy
  opening.
- One-time opt-in startup add-in (OpenMPC v3.0 style) lets CrateBridge
  run alongside `acvs`, open without stopping MPC or losing unsaved
  work, and hook stock MPC Save/Load to add a 3rd **Network** option
  beside **Internal** and **External** for saving and loading. Leaves
  root `autorun.sh` free for other mods and boot selectors.
- Standalone fallback (if the user skips the startup add-in): the
  Launcher still works standalone by stopping `acvs` (the Launcher tap
  is the save-first commitment; **no fake pre-takeover Cancel popup**).
  Clean exit restores MPC; supervisor or watchdog restores MPC after
  crash or hang. No stranded black screen is acceptable. Restore must
  be idempotent and tested for exit, crash, and hang.
- **Baseline control map (decided — shared MPC One G2 / Live III;
  touchscreen stays primary):**
  - Data encoder: turn = scroll file/folder lists, push = open/select.
  - Cursor arrows and `+` / `-`: move selection / step folders.
  - Play / Stop: audition or stop selected sample (`SHIFT` toggles Warp).
  - Pads 1–16: audition first 16 visible audio files (or trigger
    assigned pads in Kit Builder).
  - Q-Links 1–4: Preview Volume, Seek/Start offset, Target BPM, Pitch
    shift (semitones).
- **Hardware platform note:** MPC One G2 and MPC Live III share the
  Gen 2 8-core ARM platform. Live III adds 8 GB RAM, 128 GB + SATA bay,
  MPCe 3D pads, 16 step buttons, and a touch strip (One G2: 4 GB RAM,
  64 GB). Baseline map stays on shared controls.
- LVGL Linux DRM/evdev design for standalone takeover. No separate
  proof phase. Enumerate `/dev/dri/card*` and `/dev/input/event*` at
  runtime. Read panel mode from DRM. Software rendering, double
  buffering and page flip where DRM allows it, evdev touch calibration
  and axis handling, clean restore and watchdog restore.
- Framework: LVGL, decided by Kramer. No silent framework switch.
  If the DRM/KMS route fails, report error evidence for Kramer's
  decision.
- **Web UI guard removed:** a local web UI / companion page is allowed
  for configuring mounts and credentials alongside the on-device LVGL
  UI. Secondary debug remains built-in key-only SSH.
- No plugin touchscreen UI.

### D7. SMB library

- Status: closed, decided by Kramer.
- SMB library is `libsmb2` behind `RemoteSource`.
- Guest and password login, share and folder listing, stat,
  range reads, download, Load and Save (with overwrite; no rename or
  move), signing, encryption, clear errors, and SMB1-only refusal are
  required behaviour.

### D8. AFP included — pinned upstream and IPC

- Status: closed (updated 26 Dec 2026). AFP is implemented in the
  consolidated build.
- Upstream: **`Netatalk/netatalk-client`** (GPL-2.0).
- Do not link Netatalk Client code into the GPL-3.0 CrateBridge
  binary. Do not copy Netatalk Client code into CrateBridge source.
- AFP runs in a separate helper process calling the **`libafpsl` /
  `libafpclient`** C API directly.
- IPC between CrateBridge (GPL-3.0) and helper (GPL-2.0): **Unix domain
  socket** with length-prefixed JSON control messages and raw binary
  data streaming for reads/writes.
- The helper sits behind `RemoteSource`, with the same browse,
  search, preview, MPC inspection, import/cache, Save/Load (with
  overwrite; no rename or move), and kit-builder flow as every other
  source.
- Package ships GPL-2.0 licence notices for the helper and the
  corresponding source offer/source for the helper.
- Gemini must not decide the licence, guess or-later status,
  switch AFP library, or drop AFP.
- If the helper route cannot build or run, Gemini reports error
  evidence for Kramer's decision.

### D11. Cloud OAuth sources deferred

- Status: deferred (26 Dec 2026).
- Google Drive, Dropbox, and OneDrive (plus OAuth/device-code sign-in)
  are deferred to an expansion stage and out of scope for the current
  consolidated build.
- Initial core sources are Local storage, SMB2/3 (`libsmb2`, no SMB1),
  and AFP (separate GPL-2.0 helper).

### D15. Preview warp

- Status: closed (updated 26 Dec 2026).
- Preview engine warps BPM and pitch to match current MPC settings.
- BPM warp has its own on/off toggle. Pitch warp has its own on/off
  toggle. The toggles are separate.
- Warp style is the Ableton-style Complex Pro job: polyphonic
  time-stretch and pitch shift with transient preservation.
  No Ableton code and no zplane elastique code. UI label is
  "Warp", not "Complex Pro".
- Warp engines included: Rubber Band R3 (default) and Signalsmith
  Stretch. UI has an engine choice option. SoundTouch is not included.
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
- **Setting sources (decided 26 Dec 2026):**
  - Target BPM/key: read from saved `.xpj` project (manual
    override/fallback remembering last values).
  - Sample original BPM/key: file metadata first, filename second,
    detection third (with confidence shown), manual override always.
  - Low-confidence samples stay unwarped until original BPM/key is set
    manually (no silent wrong warp).
- **Rubber Band R3 CPU underrun behavior (decided 26 Dec 2026):**
  - Pre-render/buffer the R3 preview clip to local cache before playing
    (with a brief `"Rendering Warp..."` indicator) if real-time
    playback cannot keep up.
  - Show a one-tap manual switch to Signalsmith Stretch. Never silently
    switch warp engines.

### D9. Credential storage

- Status: closed (updated 26 Dec 2026).
- Saved secrets go in a libsodium encrypted vault.
- Kramer unlocks the vault with PIN or passphrase.
- Kramer can key in PIN or passphrase once and choose
  "don't ask again", so later starts auto-unlock saved secrets.
- Kramer can turn "don't ask again" off.
- **Threat model (decided 26 Dec 2026):** `"don't ask again"` is
  **convenience-only** — it prevents casual plaintext exposure in logs,
  configs, and screenshots, and does **not** protect against root, SSH,
  or SD-card access.
- No plain-text secrets. No secrets in logs, repository, fixtures,
  or screenshots.
- Saved profiles show source, host or account label, and username,
  never password or token.

### D10. Audio output route

- Status: closed, decided by Kramer.
- Direct ALSA output from CrateBridge.
- Enumerate ALSA cards at runtime, prefer the MPC audio card,
  candidate `hw:CARD=Audio,DEV=0`, query rate, format, channels,
  and period, use `S32_LE` and other reported formats, resample
  to the device rate, close ALSA before MPC restore.

### D12. One consolidated build and exit criteria

- Status: closed (updated 26 Dec 2026).
- Kramer: no small phases, waste of time and tokens.
- Gemini does launcher/startup add-in, UI, watchdog and MPC restore,
  `RemoteSource` core, core sources (Local, SMB2/3, AFP helper),
  browse and search, preview/warp, inspection, import/cache, Network
  Save/Load, kit builder, tests, packaging, and docs in one pass.
- Implementation order decided by Kramer: start with items 1–7, then
  items 8–9, with core sources included in item 3.
- Parse-check, wait Kramer confirmation, then whole scope.
- **Exit criteria (decided 26 Dec 2026):**
  1. Prove the consolidated build (Local, SMB2/3, AFP, UI, Warp, Kit
     Builder + test suite) on **host Linux first**.
  2. Pin and verify the target MPC cross-compile sysroot and
     `file32` / `file64` arch in `launcher.json` before claiming
     hardware-ready packaging.
  3. One consolidated hardware test plan and one hardware test run
     (noting MPC One G2 and Live III share the Gen 2 8-core ARM
     platform; see D6).

### D13. Local storage core source

- Status: closed (updated 26 Dec 2026).
- Drives: internal, SD, USB/external, NVMe if fitted/present.
- Same LVGL UI and browse/search/preview/import/cache/kit flow as SMB2/3.
- Behind `RemoteSource`. Browsing and preview do not mutate sources.
  No delete, rename, or move. Explicit Copy/Import destinations never
  overwrite existing files on clash; explicit Save/kit export writes
  only to the chosen destination.
- Removal/unmount, permissions, hidden/system folders, large
  folders, and symlinks must be handled safely and honestly.

### D14. Network Save/Load and source permissions

- Status: closed (updated 26 Dec 2026).
- Network mounts allow **Load and Save (with overwrite)**.
- Explicitly **no delete, no rename, and no move** for now.
- Explicit Copy/Import to a chosen local destination creates new
  destination files and must not mutate the source. Name clashes on
  Copy/Import use skip, or rename the incoming copy; never overwrite
  an existing file.

### D16. Expansion export scope

- Status: closed (26 Dec 2026).
- Export standalone `.xpm` drum kits + their sample folders only.
- Defer full MPC Expansion bundle packaging (`Expansion.xml`, artwork,
  preview clips, tags).

## Canonical design checklist

Authoritative rules for CrateBridge (this file is the single source of
truth; other docs link here instead of repeating these blocks):

- Implementation order: items 1–7, then items 8–9.
  1. Hybrid Launcher (`Launchers/CrateBridge/`), opt-in startup add-in,
     standalone takeover fallback, watchdog/restore, and packaging.
  2. `RemoteSource` core.
  3. Core sources: Local storage, SMB2/3 (`libsmb2`), AFP
     (`Netatalk/netatalk-client` GPL-2.0 helper). Cloud OAuth deferred.
  4. Audio preview, cache, and Warp (Rubber Band R3 default +
     Signalsmith Stretch; R3 pre-render + manual switch).
  5. MPC file inspection.
  6. Copy/Import and Network Save/Load (with overwrite; no rename/move).
  7. LVGL UI (+ optional local web UI / companion page for mount &
     credential config) and shared One G2 / Live III control map.
  8. Kit builder (standalone `.xpm` drum kits + sample folders only).
  9. Tests, docs, and packaging (host Linux first, then target sysroot
     and `file32`/`file64` verification).
- Audio preview: direct ALSA output, runtime card enumeration
  (candidate `hw:CARD=Audio,DEV=0`), query rate/format/channels/period
  (`S32_LE` and other reported formats), decode to stereo float,
  resample to device rate, close ALSA cleanly before MPC restore.
- Display and touch (standalone takeover): LVGL Linux DRM/evdev,
  enumerate `/dev/dri/card*` and `/dev/input/event*`, read panel mode,
  software rendering (no GPU/EGL), double buffering/page flip where
  supported, clean restore + watchdog restore. Report error evidence if
  DRM/KMS fails; no silent framework switch.
- Debug: key-only safe built-in SSH secondary debug; no credentials or
  tokens in logs, fixtures, repo, or screenshots.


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
   - **Target BPM/key:** read from saved `.xpj` project (manual override/fallback remembering last values).
   - **Sample original BPM/key:** file metadata first, filename second, detection third (with confidence shown), manual override always.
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

## Design Update — 28 December 2026 (Cold-Boot Auto-Restore Verified)

- **Status:** closed on hardware (MPC OS 3.11.0, commit `6524eb3`).
- **Decision:** Replace the unverified Device Script / scaffold cold-boot
  assumption with the verified **OpenMPC Addin Restore (1.3.0) `LD_PRELOAD`
  constructor** mechanism (`cb_restore.so` installed to
  `/data/mpc-addins/cratebridge/cb_restore.so`, mode `755`).
- **Why:** Plain SHA-256 `checksum=` entries in unsigned Lua Device Scripts
  (`cb_restore.ini` / `cb_restore.lua`) are skipped by MPC OS 3.11.0.
  Because `/run/systemd/system/` is `tmpfs` (wiped each reboot), OpenMPC
  Addin Restore regenerates `90-mpc-addins.conf` on cold boot, `cb_restore.so`
  guards on `MPC` and `/tmp/cratebridge-boot-restarted` to run
  `install-addin.sh` once and restart `acvs`, and `cratebridge.conf` sorts
  after `90-mpc-addins.conf` to hand off `LD_PRELOAD` to
  `libcratebridge_vfs.so` with no restart loop.
- **Preserved boundaries:** `/` (`dm-verity`, `ext4 ro`) and `/etc`
  (read-only overlay) remain untouched, and root `autorun.sh` stays free.

## Design Update — 30 December 2026 (Stem Separation Locked)

- **Status:** locked for implementation (only the physical G2 Q-Link Bank switch MIDI note remains open pending live capture).
- **Spec:** See [STEM-SEPARATION.md](STEM-SEPARATION.md) for the full design, UI layout, Q-Link banks, ONNX/DSP algorithms, staging, and baking pipeline.
- **Locked implementation choices:**
  1. **HTTPS model downloads:** Invoke system `curl` (`curl --fail --location -o <name>.onnx.part ...` with progress parsing and `Cancel`).
  2. **Exported WAV format:** **24-bit PCM** default (`<name>_<stem>.wav`).
  3. **Save / Save All collisions:** **Auto-suffix** (`<name>_<stem>_2.wav`, non-clobbering).
  4. **ONNX assets & runtime hosting:** Curated `.onnx` weights (pinned SHA-256) and `aarch64` glibc `2.39` `libonnxruntime.so` hosted on `Cosmo-K-444/CrateBridge` GitHub Releases.
