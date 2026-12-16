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

- Fake `RemoteSource` backend for UI and queue tests.
- Fake account source: expired sign-in, quota limit, shortcut target,
  shared-drive listing, Google-native file exclusion.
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

Later source matrix, only for approved sources: Google Drive account
with shared drive and shortcuts, plus any other approved source.
Record auth flow, scope, quota behaviour, and result. No real tokens
in test reports.

## Library scale tests

- Library over 250 GB.
- Folder with many thousands of files.
- Deep folder nesting.
- Long file names and Unicode names.
- Duplicate names in different folders.

## Preview targets

Targets to verify on hardware, not promises:

- Short sample preview starts within about one second on LAN.
- Seek in long audio does not download the whole file.
- Repeat preview uses cache.
- Preview stops cleanly on selection change.

## Launcher tests

- Launcher appears in mode menu extra pages with Enhancements and
  Launchers enabled.
- New or changed launcher appears after reopening mode menu, with
  no restart.
- `launcher.json` name, `file` or `file32`/`file64`, and optional
  70x70 `button.png` load correctly.
- Entry script works with `HOME` and `USER` unset, standard `PATH`,
  launcher folder as working directory, and `AZ0X_SCRIPT_SRCDIR` set.
- Start, second start, crash, hang, and immediate exit all produce
  correct log and status states, and MPC is restored every time.
  MPC silence is expected and must not hide failure from the user.
- Save-work warning appears before takeover, cancel returns to MPC
  untouched, and confirm takes over only by the documented route.
- Clean exit restores MPC. Forced crash restores MPC. Forced hang
  triggers watchdog restore. No stranded black screen in any case.
- Restore is idempotent: running it twice, and starting CrateBridge
  again after restore, both behave plainly.
- Display resolution, framebuffer or DRM/KMS route, rotation,
  refresh, evdev touch accuracy, and display recovery after exit
  and crash are recorded as proven, documented-only, or unknown.
- Pads, buttons, and encoder mapping tested one by one. Unproven
  controls are labelled unknown and not shown as working.
- LVGL licence, aarch64 static packaging, display backend, and
  input backend verified before UI coding. If LVGL cannot work,
  failure evidence is recorded and reported as unknown or blocked;
  no silent framework switch.
- Audio preview output with MPC stopped, volume behaviour, and
  clean audio release before MPC restarts.
- Read-only launcher drive falls back for logging without crashing.
- Service survives MPC mode changes. Independent lifetime is tested,
  not assumed.
- No password or token in launcher logs or status files.

## Hardware gates

1. Save-work warning, takeover, clean exit, and MPC restore.
2. Crash and hang recovery through watchdog, no black screen.
3. Browse real NAS from the MPC touchscreen.
4. Preview audio through the verified output route.
5. Import to internal, SD, and USB storage.
6. Exit to MPC and load imported files in normal MPC workflow.
7. Recover from Wi-Fi drop, NAS sleep, and wrong password.
8. Confirm no password or token appears in logs or screenshots.
