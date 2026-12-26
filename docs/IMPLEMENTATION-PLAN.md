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

1. Hybrid Launcher, one-time opt-in startup add-in, and packaging
   - Re-read current official SDK launcher material.
     See [Official SDK](OFFICIAL-SDK.md).
   - `Launchers/CrateBridge/`, `launcher.json`, 70x70 `button.png`
     icon (launcher works without the icon), POSIX `sh` entry script.
   - One-time opt-in startup add-in (OpenMPC v3.0 style): runs
     alongside `acvs`, opens CrateBridge without stopping MPC or
     losing unsaved work, hooks stock MPC Save/Load to add a 3rd
     **Network** option beside **Internal** and **External**, and
     leaves root `autorun.sh` free for other mods.
   - Standalone fallback (if user skips the add-in): Launcher tap is
     the save-first commitment (**no fake pre-takeover Cancel popup**);
     `acvs` stops cleanly and restores on exit, crash, or watchdog
     timeout with no stranded black screen.
   - LVGL Linux DRM/evdev design for standalone takeover. No separate
     proof phase. Enumerate `/dev/dri/card*` and `/dev/input/event*`,
     read panel mode from DRM, software rendering, double buffering
     and page flip, evdev touch calibration and axis handling.
   - Baseline control map locked in (shared MPC One G2 / Live III;
     touchscreen primary). See
     [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in).
2. `RemoteSource` core
   - Interface, capability flags, auth states, source registry,
     errors, profiles, and fake second source for tests.
   - Browse, preview, inspection, import, and kit building depend
     only on this abstraction, never on SMB-specific types.
3. Core sources together: local storage, SMB2/3, and AFP helper
   - SMB library is `libsmb2` behind `RemoteSource` (SMB1 refused).
   - AFP uses `Netatalk/netatalk-client` (GPL-2.0) separate helper
     calling `libafpsl` / `libafpclient` over a Unix domain socket
     (length-prefixed JSON control + raw binary data stream).
   - Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred
     to an expansion stage.
   - Stack is C++17, CMake, LVGL, native C libraries behind
     `RemoteSource` (`libcurl` not required for core build).
   - Manual server entry, connection test, share and folder listing,
     sorting, filtering, search, saved profiles without plain-text
     passwords, clear errors, SMB1 refusal.
   - Discovery is included: manual entry, mDNS, and WS-Discovery.
     Manual entry always works. Discovery errors are reported with
     error evidence for Kramer's decision.
4. Audio preview, Warp, and cache
   - Range-read streaming reader.
   - Decoders for WAV, AIFF/AIF, FLAC, MP3, and OGG.
   - Play, stop, seek, loop, waveform peaks, cache, latency and
     network-drop handling.
   - Warp: Rubber Band R3 (default) + Signalsmith Stretch; R3
     pre-renders to local cache (`"Rendering Warp..."` indicator)
     with one-tap manual switch to Signalsmith Stretch; `.xpj` target +
     metadata → filename → detection (confidence) → manual override;
     low-confidence samples stay unwarped.
5. MPC file inspection
   - File-type detection, metadata readers per
     [File types](FILE-TYPES.md), referenced-sample extraction,
     relative-path resolution, missing-file report, and
     referenced-audio preview links.
6. Import, copy, and Network Save/Load
   - Destination picker, copy queue, progress, retry, clash
     handling (skip or rename-incoming for Copy/Import), size check,
     checksum when practical, and network-interruption recovery.
   - Network mounts allow Load and Save (with overwrite); explicitly
     no delete, no rename, and no move for now.
7. LVGL UI (+ optional local web UI / companion page)
   - Sources, browse, search, preview/Warp, inspection, import queue,
     kit builder, settings, health and error states, on the MPC
     touchscreen. Touch is primary input; shared One G2 / Live III
     baseline control map is locked in (see
     [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in)).
   - LVGL Linux DRM/evdev design for standalone takeover. No silent
     framework switch. If DRM/KMS fails, report error evidence for
     Kramer's decision.
   - Dependency licence notices are included in packaging.
   - Local web UI / companion page is allowed for configuring mounts
     and credentials alongside the on-device UI. Secondary debug is
     built-in key-only SSH.
   - No plugin touchscreen UI.
8. Kit builder
   - Select samples from browse and preview.
   - Pad assignment, mute/choke groups, audition.
   - Save standalone `.xpm` drum kit + sample folder only (defer full
     MPC Expansion bundle packaging: `Expansion.xml`, artwork, preview
     clips, tags).
   - References and licence notes:
     [Kit-builder references](KIT-BUILDER-REFERENCES.md).
9. Tests, docs, packaging, and exit criteria
   - Unit and fixture tests, fake-source tests, redaction tests.
   - Updated docs and decision records.
   - Install, stop, remove, and recovery instructions.
   - **Build exit criteria:** prove the full consolidated build (Local,
     SMB2/3, AFP, UI, Warp, Kit Builder, tests) on **host Linux
     first**, then pin and verify the target MPC cross-compile sysroot
     and `file32` / `file64` arch in `launcher.json` before claiming
     hardware-ready packaging.
   - Hardware platform note: MPC One G2 (4 GB RAM, 64 GB) and MPC Live
     III (8 GB RAM, 128 GB + SATA bay, MPCe pads, 16 step buttons,
     touch strip) share the Gen 2 8-core ARM platform.

## Core vs deferred sources

Core sources implemented behind `RemoteSource`: Local storage, SMB2/3
(`libsmb2`), and AFP (`Netatalk/netatalk-client` GPL-2.0 helper via
Unix domain socket). Cloud OAuth sources (Google Drive, Dropbox,
OneDrive) are deferred to an expansion stage; see
[Decisions](DECISIONS.md#d11-cloud-oauth-sources-deferred).

## Decision-needed items

- Exact kit program-data layout details not decided by Kramer
  (verified with fixtures and in the consolidated hardware test).
- MPC metadata fields not decided by Kramer are left blank in UI.

Muse researches each item and recommends to Kramer first. Kramer
decides. Gemini implements the decided design and parse-checks it.

## Consolidated hardware test

One run, in order:

1. Install launcher and opt-in startup add-in, enable enhancements,
   open mode menu.
2. Confirm startup add-in runs alongside `acvs` (3rd **Network**
   option in stock MPC Save/Load, `autorun.sh` free) and test
   standalone Launcher fallback (save-first commitment, no fake Cancel
   popup), touch input, baseline controls, health, logs, and optional
   local web UI mount/credential page.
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
3. No delete/rename/move; explicit Copy/Import destination picker
   (never overwrite existing file on clash); Network Save/Load allows
   overwrite.
4. Removal/unmount, permissions, hidden/system folders, large
   folder paging/indexing, symlink loop/escape, path canonicalisation.
5. Same LVGL browse/search/preview/inspect/import/cache/kit flow as
   SMB, including kit samples sourced from local drives.

## Decided design

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates).
