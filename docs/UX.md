# UX

## Shell reality

- Decided: hybrid Launcher + one-time opt-in startup add-in
  (OpenMPC v3.0 style). The add-in lets CrateBridge run alongside
  `acvs`, open without stopping MPC or losing unsaved work, hook
  stock MPC Save/Load to add a 3rd **Network** option beside
  **Internal** and **External**, and leave root `autorun.sh` free for
  other mods.
- **Standalone fallback (if user skips the add-in):** the Launcher tap
  is the save-first commitment (**no fake pre-takeover Cancel popup**);
  `acvs` is stopped cleanly and restored on exit, crash, or watchdog
  timeout with no stranded black screen.
- Touch is the primary input. **Baseline control map (decided — shared
  MPC One G2 / Live III):** Data encoder (turn = scroll, push =
  open/select), cursor arrows & `+`/`-` (move selection / step
  folders), Play/Stop (audition/stop; `SHIFT` toggles Warp), Pads 1–16
  (audition first 16 visible files, or trigger assigned pads in Kit
  Builder), Q-Links 1–4 (Preview Volume, Seek/Start offset, Target BPM,
  Pitch shift semitones). See
  [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in).
- Service health, version, source state, and last error are visible
  in the UI, including after a restored crash.
- Second launcher start behaviour must be plain: already running,
  restarted, or stopped, never silent confusion, and never a
  second takeover attempt over a running CrateBridge.
- **Local web UI / companion page is allowed** for configuring mounts
  and credentials alongside the on-device LVGL UI. Secondary debug is
  built-in key-only SSH.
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
- R3 CPU underrun UI: brief `"Rendering Warp..."` indicator while
  pre-rendering/buffering to local cache, plus a one-tap manual switch
  to Signalsmith Stretch (no silent engine switch).
- Warp readout: original BPM/key, target BPM/key, stretch ratio,
  semitone shift, source/confidence (metadata → filename → detection →
  manual override; low-confidence stays unwarped until set manually),
  and manual override.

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
- Copy/Import clash choices: skip, or rename the incoming copy. Never
  overwrite an existing file.
- Network Save/Load allows **Load and Save (with overwrite)** on
  Network mounts; explicitly no delete, no rename, and no move.
- Completion summary with failures listed.

## Source and credential entry

- Source picker shows source kind and capability limits plainly.
- Actions a source cannot do are hidden or disabled with a reason.
- On-device entry must be usable with touch. Hardware controls
  help only where their mapping is decided.
- On-screen keyboard is required for on-device entry. A local web UI /
  companion page is also allowed for configuring mounts and credentials
  alongside the on-device UI. Secondary debug is built-in key-only SSH.
- Password field is masked. Vault `"don't ask again"` toggle is
  convenience-only (see [Decisions](DECISIONS.md#d9-credential-storage)).
- Test connection before save.
- Saved profile shows source, host or account label, and username,
  never password or token.
- Cloud OAuth sign-in flows are deferred to an expansion stage.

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
- No delete/move/rename buttons. Network mounts allow Load and Save
  (with overwrite).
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

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates).
