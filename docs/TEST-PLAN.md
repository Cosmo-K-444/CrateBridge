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

Included-source matrix for every source: Google Drive account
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
- `launcher.json` name, `file` or `file32`/`file64`, and the 70x70 `button.png` icon load correctly; launcher also works without the icon.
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
5. Import/copy SMB-to-local and local-to-local to explicit
   internal, SD, USB/external, and NVMe-if-present destinations.
6. Exit to MPC and load imported files in normal MPC workflow.
7. Recover from Wi-Fi drop, NAS sleep, and wrong password.
8. Confirm no password or token appears in logs or screenshots.

## Local storage tests

1. Source picker: internal, SD, USB/external, NVMe if present;
   absent drive state; read-only drive state; free space if known.
2. Browse/search/sort/filter/preview/inspect/kit-build from each
   present local drive, same flow as SMB.
3. Read-only proof: browse/search/preview/inspect/kit audition do
   not modify source files; no delete/move/rename UI exists.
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
   default no-follow outside root; path `..` escape blocked.
10. Unicode, long names, duplicate names, deep nesting.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested first. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
