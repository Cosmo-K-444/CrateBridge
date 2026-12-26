# CrateBridge

Planning and scaffold repository. This is not a working app yet.

## Goal

- Let an MPC standalone unit browse sound-file sources as a client.
- Core sources: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB2/3 (`libsmb2`, no SMB1), and AFP (separate GPL-2.0 helper). Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to an expansion stage.
- Preview audio files from the source inside the app.
- Inspect MPC file types from the source inside the app.
- Copy/Import selected files to local MPC storage, and Load/Save (with overwrite; no rename or move) on Network mounts.
- Browse, preview, inspection, import, and kit building depend only on
  a common source abstraction, never on SMB-specific types.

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
  plus a local web UI / companion page allowed for configuring mounts
  and credentials alongside the on-device UI. Secondary debug is
  built-in key-only SSH.
- Decided by Kramer: Network mounts allow Load and Save (with
  overwrite). Explicitly no delete, no rename, and no move for now.
  Browsing and preview must not modify source files. Explicit
  Copy/Import to a chosen local destination is included; it must not
  mutate the source.

## Why this exists

- MPC OS 3.11 Network SMB File Share is server-side.
  It shares MPC drives so a computer can browse them.
- No stock SMB client browsing was found in public MPC OS 3.11 material.
- No SMB client app was found in the OpenMPC catalog at planning time.
- This project therefore plans a userspace client app.
- Official SDK notes: [Official SDK](docs/OFFICIAL-SDK.md).
  MPC 3.11 Launchers can start apps, not only plugins.
  CrateBridge uses a hybrid Launcher + one-time opt-in startup add-in
  (OpenMPC v3.0 style): the add-in lets CrateBridge run alongside
  `acvs`, open without stopping MPC or losing unsaved work, and hook
  stock MPC Save/Load to add a 3rd **Network** option beside
  **Internal** and **External**, leaving root `autorun.sh` free for
  other mods. If the user skips the add-in, the Launcher still works
  standalone by stopping `acvs` (save-first commitment, no fake
  pre-takeover Cancel popup), and exit or crash restores MPC cleanly.
- The app must not assume the network drive appears as an OS/kernel
  native MPC drive.

## Non-goals

- No OS/kernel native drive mount assumption (the Network option in
  stock MPC Save/Load is added via the opt-in startup add-in hook,
  leaving `autorun.sh` free).
- No streaming project playback from NAS as if files were local.
- No SMB1 support.
- No bypassing paid content, licences, or device protections.
- No storing or logging user passwords in plain text.

## Planned shape

1. Browse any core source, then folders and files. Network mounts allow
   Load and Save (with overwrite); explicitly no delete, rename, or
   move for now.
2. Search and filter large sample libraries.
3. Preview audio with transport controls, waveform, and Warp.
4. Inspect MPC projects, programs, expansions, and related files.
5. Report referenced samples and missing dependencies.
6. Copy/Import selected files or folders to a chosen local destination,
   and Load/Save (with overwrite; no rename or move) on Network mounts.
7. Keep a small cache so repeat preview and browsing stay fast.

## Build approach: one consolidated build

No small phases. One consolidated Gemini build scope in one pass.

Implementation order decided by Kramer: start with items 1-7, then
items 8-9. Core sources are in item 3 together.

1. Hybrid Launcher, one-time opt-in startup add-in, standalone
   takeover fallback, and packaging.
2. `RemoteSource` core.
3. Core sources together: local storage, SMB2/3 (`libsmb2`), and AFP
   (`Netatalk/netatalk-client` GPL-2.0 helper). Cloud OAuth deferred.
4. Audio preview, Warp, and cache.
5. MPC file inspection.
6. Copy/Import and Network Save/Load (with overwrite; no rename/move).
7. LVGL UI (plus optional local web UI / companion page for mount and
   credential configuration) and shared One G2 / Live III control map.
8. Kit builder (standalone `.xpm` drum kits + sample folders only;
   full MPC Expansion bundles deferred).
9. Tests, docs, and packaging (prove consolidated build on host Linux
   first, then pin/verify target MPC cross-compile sysroot and
   `file32`/`file64` arch).

Muse and Gemini do not decide included or excluded scope or implementation
order. A design choice not decided by Kramer is marked decision
needed from Kramer. Muse researches and recommends to Kramer first.
Gemini implements the decided design and parse-checks it.

## Documents

- [Requirements](docs/REQUIREMENTS.md)
- [Implementation plan](docs/IMPLEMENTATION-PLAN.md)
- [Architecture](docs/ARCHITECTURE.md)
- [File types](docs/FILE-TYPES.md)
- [Protocols](docs/PROTOCOLS.md)
- [UX](docs/UX.md)
- [Test plan](docs/TEST-PLAN.md)
- [Gemini tasks](docs/GEMINI-TASKS.md)
- [Gemini prompt](docs/GEMINI-PROMPT.md)
- [Decisions](docs/DECISIONS.md)
- [Kit-builder references](docs/KIT-BUILDER-REFERENCES.md)
- [Official SDK](docs/OFFICIAL-SDK.md)

## Status

- Scaffold only.
- No app implementation in this repository yet.
- One consolidated coding scope is defined for Gemini.
- Decided design is in the Decided design section below.

## Licence

- CrateBridge is licensed under GPL-3.0.
- See [LICENSE](LICENSE).
- Dependency licence notices are included in packaging.
- SMB library is `libsmb2` behind `RemoteSource`.
- AFP uses `Netatalk/netatalk-client` (GPL-2.0) in a separate helper
  process calling `libafpsl` / `libafpclient` over a Unix domain socket.
- See [Decisions](docs/DECISIONS.md) (single source of truth).

## Decided design

All locked-in design decisions—including the 26 Dec 2026 updates—live
in [Decisions](docs/DECISIONS.md) as the single source of truth. Key
highlights:

- **Hybrid Launcher + opt-in startup add-in** (OpenMPC v3.0 style,
  leaves `autorun.sh` free, adds 3rd **Network** option beside
  **Internal** and **External** in stock MPC Save/Load). Standalone
  fallback stops `acvs` (save-first commitment, no fake pre-takeover
  Cancel popup).
- **Local web UI / companion page allowed** alongside the on-device
  LVGL UI; key-only SSH remains secondary debug.
- **Core sources:** Local storage, SMB2/3 (`libsmb2`, no SMB1), and
  AFP (`Netatalk/netatalk-client` GPL-2.0 helper via Unix domain
  socket). **Cloud OAuth sources deferred** to an expansion stage.
- **Permissions:** Network mounts allow Load and Save (with overwrite);
  no delete, rename, or move. Copy/Import uses skip or rename-incoming
  and does not mutate sources.
- **Warp preview:** Rubber Band R3 (default) + Signalsmith Stretch;
  pre-renders R3 clip to cache (`"Rendering Warp..."`) with one-tap
  manual switch; `.xpj` target + metadata → filename → detection →
  manual override; low-confidence samples stay unwarped.
- **Kit export & build exit criteria:** standalone `.xpm` drum kits +
  sample folders only (full Expansion bundles deferred). Prove the
  consolidated build on host Linux first, then pin/verify target MPC
  cross-compile sysroot and `file32`/`file64` arch (MPC One G2 and
  Live III share the Gen 2 8-core ARM platform).
- **Credential vault:** libsodium encrypted vault; `"don't ask again"`
  is documented as convenience-only (see [Decisions](docs/DECISIONS.md#d9-credential-storage)).
