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
- Decided by Kramer: main UI is the LVGL full-screen takeover UI.
  Secondary debug is built-in SSH, not a web debug/admin surface.
- Decided by Kramer: every source is read-only. No delete, move,
  rename, or overwrite-in-place. Browsing and preview must not modify
  source files. Explicit copy/import to a chosen local destination is
  included; it must not mutate the source.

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
- SMB library is `libsmb2` behind `RemoteSource`.
- AFP uses the decided Netatalk Client GPL-2.0 separate-helper design.
- No credentials or account tokens in code, tests, logs, or fixtures.
- Preview, inspection, import, and kit-builder code must not import
  SMB-specific types. Use `RemoteSource` and capability flags only.
- No copyrighted samples or private projects as fixtures.
- UI is the full-screen takeover app on the MPC touchscreen.
  This supersedes web or companion UI as main UI and plugin UI.
- Save-work warning before takeover. Stop or suspend MPC only by
  the documented route. Clean exit restores MPC. Supervisor or
  watchdog restores MPC after crash or hang. No stranded black
  screen.
- LVGL Linux DRM/evdev design. No separate proof phase.
- No silent framework switch. Dependency licence notices are
  included in packaging.
- LVGL Linux DRM/evdev design. No separate proof phase.
- Direct ALSA audio output with runtime card enumeration and clean
  ALSA close before MPC restore.
- Pads, buttons, and encoder mapping are decision needed from
  Kramer.
- Web UI is not the main UI. Secondary debug is built-in SSH.
- No plugin touchscreen UI.
- No native drive mount claims.
- AFP, Google Drive, Dropbox, and OneDrive are included. Never omit or defer a listed source; report source errors with evidence for Kramer's decision.
- Tests are required across the whole scope.
- One review branch for the consolidated build.
- Branch or patch must list tests run, deviations, and decision-needed items.

## Consolidated build scope

1. Launcher, full-screen takeover app, supervisor or watchdog,
   MPC restore, and packaging, following
   [Official SDK](OFFICIAL-SDK.md) and current official SDK docs.
2. `RemoteSource` core, registry, capabilities, auth states,
   errors, profiles, fake second source.
3. Every source backend: local internal/SD/USB/external/NVMe-if-present, SMB2/3, AFP, Google Drive, Dropbox, OneDrive; browse, search, safe auth/profiles, clear errors, same preview/import/cache/kit flow.
4. Audio preview, waveform, cache, network-drop handling.
5. MPC file inspection and missing-dependency report.
6. Import and copy queue with progress, retry, clash handling.
7. Full-screen takeover UI for sources, browse, search, preview,
   inspection, import, kit builder, settings, health, and errors.
   Touch is primary input. Pads, buttons, and encoder mapping are
   decision needed from Kramer.
8. Kit builder: pad assignment, mute/choke groups, audition,
   `.xpm` save with copied samples.
9. Tests, docs, decision updates, install and removal instructions.
One consolidated hardware test plan for MPC One G2 is part of
item 9.

## AFP and preview warp specifics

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

## Deliverables

1. One branch name and commit SHA, or one patch if push fails.
2. Diff summary by area.
3. Test results.
4. Deviation list: anything changed from these docs, and why.
5. Decision-needed list.
6. Decision updates with reasons.
7. One consolidated hardware test plan.

Local storage is required in the consolidated build, included equally
with SMB. Implement it behind `RemoteSource`, read-only with no
delete, move, rename, or overwrite-in-place, explicit copy/import
destinations that do not mutate the source, and safe handling of
drive removal/unmount, permissions, hidden/system folders, large
folders, and symlinks.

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
