# Test plan

## Unit tests

- Path handling and relative dependency resolution.
- File-type detection.
- Error mapping.
- Cache limits and expiry.
- Copy queue state changes.
- Credential and token redaction in logs.
- Capability-flag behaviour: hidden or disabled unsupported actions.
- Fake second source driving browse, preview, and import without SMB.

## Fixtures

- Small generated audio files.
- Small MPC fixture files created for this project.
- No copyrighted samples.
- No private projects.
- Fixture origin and licence noted in `fixtures/README.md`.

## Fake server tests

- Fake `RemoteSource` backend for UI, queue, and Network Save (with
  overwrite; no rename/move) tests.
- Cloud OAuth account fake tests (expired sign-in, quota, shortcut,
  Google-native exclusion) are deferred with cloud sources.
- Slow listing.
- Auth failure.
- Missing share.
- Network drop during preview.
- Network drop during copy.
- Very large folder listing.

## Real server matrix

Test against as many as practical:

1. Synology NAS.
2. QNAP NAS.
3. TrueNAS.
4. Windows share.
5. macOS share.
6. Linux Samba share.

Record server version, SMB dialect, auth type, and result.

Core-source matrix covers Local storage, SMB2/3 (`libsmb2`, no SMB1),
and AFP (`Netatalk/netatalk-client` GPL-2.0 helper). Cloud OAuth
account sources (Google Drive, Dropbox, OneDrive) are deferred to an
expansion stage.

## Library scale tests

- Library over 250 GB.
- Folder with many thousands of files.
- Deep folder nesting.
- Long file names and Unicode names.
- Duplicate names in different folders.

## Preview targets

Targets to check on hardware, not promises:

- Short sample preview starts within about one second on LAN.
- Seek in long audio does not download the whole file.
- Repeat preview uses cache.
- Preview stops cleanly on selection change.
- Warp: BPM toggle and pitch toggle act separately; engine
  choice switches Rubber Band R3 and Signalsmith Stretch;
  default engine is Rubber Band R3.
- Warp readout and manual override match the values used; `.xpj`
  target BPM/key fallback remembers last values; original BPM/key
  checks metadata → filename → detection (with confidence) → manual
  override; low-confidence samples stay unwarped until set manually.
- Warp R3 CPU underrun: pre-render/buffer clip to local cache before
  playing with `"Rendering Warp..."` indicator, and one-tap manual
  switch to Signalsmith Stretch (no silent engine switch).
- AFP helper: `Netatalk/netatalk-client` (GPL-2.0) separate process
  calling `libafpsl` / `libafpclient` C API over Unix domain socket
  (length-prefixed JSON control + raw binary data stream); licence
  notices and corresponding source offer/source in package.

## Launcher tests

- Launcher appears in mode menu extra pages with Enhancements and
  Launchers enabled.
- New or changed launcher appears after reopening mode menu, with
  no restart.
- `launcher.json` name, `file` or `file32`/`file64`, and the 70x70 `button.png` icon load correctly; launcher also works without the icon.
- Entry script works with `HOME` and `USER` unset, standard `PATH`,
  launcher folder as working directory, and `AZ0X_SCRIPT_SRCDIR` set.
- Start, second start, crash, hang, and immediate exit all produce
  correct log and status states, and MPC is restored every time.
  MPC silence is expected and must not hide failure from the user.
- One-time opt-in startup add-in (OpenMPC v3.0 style) runs alongside
  `acvs`, opens CrateBridge without stopping MPC or losing unsaved
  work, hooks stock MPC Save/Load to add a 3rd **Network** option
  beside **Internal** and **External**, and leaves root `autorun.sh`
  free for other mods.
- Standalone fallback (if user skips the add-in): Launcher tap is the
  save-first commitment (**no fake pre-takeover Cancel popup**); `acvs`
  stops cleanly and restores on exit, crash, or watchdog timeout with
  no stranded black screen.
- Restore is idempotent: running it twice, and starting CrateBridge
  again after restore, both behave plainly.
- LVGL Linux DRM/evdev design for standalone takeover. No separate
  proof phase.
- Consolidated test checks touch accuracy, scroll, keyboard entry,
  local web UI / companion page mount & credential config, exit
  restore, and MPC screen after restore.
- Baseline control map (shared MPC One G2 / Live III; touchscreen
  primary): Data encoder, cursor arrows & `+`/`-`, Play/Stop (`SHIFT`
  toggles Warp), Pads 1–16, Q-Links 1–4. See
  [Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in).
- Build exit criteria: prove the consolidated build + test suite on
  **host Linux first**, then pin/verify target MPC cross-compile
  sysroot and `file32`/`file64` arch in `launcher.json` before
  hardware-ready packaging.
- If the DRM/KMS route fails, report error evidence for Kramer's
  decision. No silent framework switch.
- Audio preview output with MPC stopped, volume behaviour, and
  clean audio release before MPC restarts.
- Read-only launcher drive falls back for logging without crashing.
- Service survives MPC mode changes. Independent lifetime is tested,
  not assumed.
- No password or token in launcher logs or status files.

## Hardware gates

1. Startup add-in alongside `acvs` (3rd **Network** option in stock
   MPC Save/Load, `autorun.sh` free) and standalone fallback (Launcher
   tap save-first commitment, no fake Cancel popup, clean exit + restore).
2. Crash and hang recovery through watchdog, no black screen.
3. Browse real NAS from the MPC touchscreen.
4. Preview audio (and Warp) through the checked output route.
5. Copy/Import SMB-to-local and local-to-local to explicit internal,
   SD, USB/external, and NVMe-if-present destinations; Network Load and
   Save (with overwrite; no rename or move).
6. Exit to MPC and load imported/saved files in normal MPC workflow.
7. Recover from Wi-Fi drop, NAS sleep, and wrong password.
8. Confirm no password or token appears in logs or screenshots, and
   verify vault `"don't ask again"` toggle is documented as
   convenience-only.

## Local storage tests

1. Source picker: internal, SD, USB/external, NVMe if present;
   absent drive state; read-only drive state; free space if known.
2. Browse/search/sort/filter/preview/inspect/kit-build from each
   present local drive, same flow as SMB.
3. Source permissions check: browse/search/preview/inspect/kit audition
   do not modify source files; no delete/move/rename UI exists;
   Network mounts allow Load and Save (with overwrite); Copy/Import
   never overwrites existing destination files on clash.
4. Explicit destination: same-drive copy, cross-drive copy,
   SMB-to-local, destination inside source folder, name clash,
   case-only clash, insufficient space.
5. Drive removal/unmount during browse, preview, search/index,
   import, and kit save; reinsertion and retry; partial copy is
   marked incomplete, never success.
6. Permissions: unreadable folder/file, read-only media, skipped
   search count, clear error, no crash.
7. Hidden/system folders: hidden by default, show-hidden setting,
   system folder labelling/destination protection.
8. Large folder/library: paging, cancelable index/search, bounded
   memory, UI responsive, cache invalidation after drive change.
9. Symlinks: internal link, escaping link, loop, broken link;
   default no-follow outside root; path `..` escape refused.
10. Unicode, long names, duplicate names, deep nesting.

## Decided design

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates).
