# Gemini tasks

Prompt text: [Gemini prompt](GEMINI-PROMPT.md).

Gemini does the coding. Muse provides plan, requirements, review,
then builds, packages, and tests once consolidated.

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

## No small phases

One consolidated Gemini build scope in one pass. Do not split core
SMB, preview, inspection, import, full-screen takeover UI, or kit
builder into
separate phases, approvals, builds, or hardware test rounds.

Implementation order decided by Kramer: start with items 1-7, then
items 8-9. All sources are in item 3 together. Technical
dependencies are explained as dependencies only.

## Parse-check

Before coding, Gemini restates in plain English:

1. Whole consolidated scope.
2. Exclusions.
3. Decision-needed items. Do not propose a design route; Muse
   researches and recommends to Kramer first, Kramer decides.
4. Deliverables.
5. Decision-needed items, with no design route chosen by Gemini.
6. Exact files planned.
7. Tests planned.

Wait for Kramer confirmation before implementation. After
confirmation, Gemini does the whole scope and returns one branch or
patch, with deviation and Decision-needed list.

## Rules

- No guessing platform behaviour.
- Mark behaviour not decided by Kramer as decision needed from Kramer.
- This project is GPL-3.0. Include dependency licence notices in
  packaging.
- SMB library is `libsmb2` behind `RemoteSource` (SMB1 refused).
- AFP uses `Netatalk/netatalk-client` (GPL-2.0) separate helper
  calling `libafpsl` / `libafpclient` over a Unix domain socket (see
  [Decisions](DECISIONS.md#d8-afp-included--pinned-upstream-and-ipc)).
- No credentials or account tokens in code, tests, logs, or fixtures.
- Preview, inspection, import, and kit-builder code must not import
  SMB-specific types. Use `RemoteSource` and capability flags only.
- No copyrighted samples or private projects as fixtures.
- UI uses the hybrid Launcher + one-time opt-in startup add-in
  (OpenMPC v3.0 style, leaves `autorun.sh` free, adds 3rd **Network**
  option in stock MPC Save/Load). Standalone fallback stops `acvs` on
  Launcher tap (save-first commitment, **no fake pre-takeover Cancel
  popup**), with clean exit and watchdog restore.
- LVGL Linux DRM/evdev design for standalone takeover. No separate
  proof phase. No silent framework switch. Dependency licence notices
  are included in packaging.
- Direct ALSA audio output with runtime card enumeration and clean
  ALSA close before MPC restore.
- Baseline control map is locked in (shared MPC One G2 / Live III;
  touchscreen primary). See
  [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in).
- Local web UI / companion page is allowed for configuring mounts and
  credentials alongside the on-device LVGL UI. Secondary debug is
  built-in key-only SSH.
- No plugin touchscreen UI.
- No OS/kernel native drive mount claims.
- Core sources: Local storage, SMB2/3, and AFP helper. Cloud OAuth
  sources (Google Drive, Dropbox, OneDrive) are deferred to an
  expansion stage. Never silently drop a core source; report errors
  with evidence for Kramer's decision.
- Tests are required across the whole scope.
- One review branch for the consolidated build.
- Branch or patch must list tests run, deviations, and decision-needed items.

## Consolidated build scope

1. Hybrid Launcher (`Launchers/CrateBridge/`), one-time opt-in startup
   add-in (OpenMPC v3.0 style, leaves `autorun.sh` free, adds 3rd
   **Network** option beside **Internal** and **External** in stock MPC
   Save/Load), standalone takeover fallback (no fake Cancel popup),
   supervisor/watchdog, MPC restore, and packaging, following
   [Official SDK](OFFICIAL-SDK.md).
2. `RemoteSource` core, registry, capabilities, auth states,
   errors, profiles, fake second source.
3. Core source backends: local internal/SD/USB/external/NVMe-if-present,
   SMB2/3 (`libsmb2`, SMB1 refused), and AFP
   (`Netatalk/netatalk-client` GPL-2.0 helper via Unix domain socket);
   cloud OAuth sources deferred to an expansion stage.
4. Audio preview, waveform, Warp (Rubber Band R3 default + Signalsmith
   Stretch; R3 pre-render with `"Rendering Warp..."` + one-tap manual
   switch; `.xpj` target + metadata → filename → detection → manual
   override; low-confidence unwarped), cache, network-drop handling.
5. MPC file inspection and missing-dependency report.
6. Copy/Import queue with progress, retry, clash handling (skip or
   rename-incoming), and Network Load/Save (with overwrite; no rename
   or move).
7. LVGL UI (+ optional local web UI / companion page for mount and
   credential config) for sources, browse, search, preview, inspection,
   import, kit builder, settings, health, and errors. Touch is primary;
   shared One G2 / Live III baseline control map locked in.
8. Kit builder: pad assignment, mute/choke groups, audition, standalone
   `.xpm` drum kits + sample folders only (full MPC Expansion bundles
   deferred).
9. Tests, docs, decision updates, install and removal instructions.
   Exit criteria: prove consolidated build + tests on **host Linux
   first**, then pin/verify target MPC cross-compile sysroot and
   `file32`/`file64` arch in `launcher.json` before hardware-ready
   packaging (noting One G2 / Live III share Gen 2 8-core ARM platform).

## AFP and preview warp specifics

See [Decisions](DECISIONS.md) for the full pinned rules:

- **AFP (`D8`):** `Netatalk/netatalk-client` (GPL-2.0) in a separate
  helper process calling `libafpsl` / `libafpclient` C API directly,
  over a Unix domain socket (length-prefixed JSON control + raw binary
  data stream). Ship GPL-2.0 notices + corresponding source/offer.
- **Preview Warp (`D15`):** Rubber Band R3 (default) + Signalsmith
  Stretch, separate BPM/Pitch toggles, UI label `"Warp"`, R3
  pre-render (`"Rendering Warp..."`) + one-tap manual switch, `.xpj`
  target + metadata → filename → detection (confidence) → manual
  override, low-confidence stays unwarped.

## Deliverables

1. One branch name and commit SHA, or one patch if push fails.
2. Diff summary by area.
3. Test results.
4. Deviation list: anything changed from these docs, and why.
5. Decision-needed list.
6. Decision updates with reasons.
7. One consolidated hardware test plan.

Local storage is a core source in the consolidated build, included
equally with SMB2/3 and AFP. Implement it behind `RemoteSource`, with
no delete/move/rename, explicit Copy/Import destinations that do not
mutate the source (Network mounts allow Load and Save with overwrite),
and safe handling of drive removal/unmount, permissions, hidden/system
folders, large folders, and symlinks.

## Decided design

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates).
