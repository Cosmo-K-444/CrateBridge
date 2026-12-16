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
- Start, stop, second start, crash, and immediate exit all produce
  correct log, status, and web UI health states. MPC silence is
  expected and must not hide failure from the user.
- Read-only launcher drive falls back for logging without crashing.
- Service survives MPC mode changes. Independent lifetime is tested,
  not assumed.
- No password or token in launcher logs or status files.

## Hardware gates

1. Browse real NAS from MPC hardware.
2. Preview audio through chosen output route.
3. Import to internal, SD, and USB storage.
4. Load imported files in normal MPC workflow.
5. Recover from Wi-Fi drop, NAS sleep, and wrong password.
6. Confirm no password or token appears in logs or screenshots.
