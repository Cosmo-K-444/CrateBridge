# UX

## Shell reality

- Decided: CrateBridge UI is a full-screen takeover app on the MPC
  touchscreen. This supersedes web or companion UI as main UI and
  plugin UI.
- MPC 3.11 launcher start is headless while MPC runs, so the
  launcher starts CrateBridge, the user is warned to save MPC work,
  MPC is stopped or suspended by the documented route, then
  CrateBridge owns the full screen.
- Save-work warning before takeover, every time the risk exists.
  The warning must say MPC will close or suspend, unsaved work may
  be lost, and how to cancel and return to MPC to save first.
- Clean exit is always visible on screen and restores MPC.
  Crash or hang is caught by a supervisor or watchdog, which
  restores MPC. No stranded black screen.
- Touch is the primary input. Pads, buttons, and encoder actions
  appear in help and labels only where proven on hardware.
- Service health, version, source state, and last error are visible
  in the takeover UI, including after a restored crash.
- Second launcher start behaviour must be plain: already running,
  restarted, or stopped, never silent confusion, and never a
  second takeover attempt over a running CrateBridge.
- Web UI is not the main UI; secondary debug/admin web surface is
  decision needed from Kramer. Normal use never needs a phone,
  tablet, or computer browser.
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

## Inspect

- MPC file summary.
- Referenced samples list.
- Found and missing counts.
- Tap a found sample to preview it.
- Copy file only, or copy with dependencies.
- Unknown fields labelled unknown.

## Import

- Destination picker.
- Queue list with per-file progress.
- Overall progress.
- Pause, cancel, and retry failed.
- Clash choices: skip, or rename the incoming copy. Never overwrite an existing file.
- Completion summary with failures listed.

## Source and credential entry

- Source picker shows source kind and capability limits plainly.
- Actions a source cannot do are hidden or disabled with a reason.
- On-device entry must be usable with touch. Hardware controls
  help only where their mapping is proven.
- On-screen keyboard is required. Secondary debug/admin web entry
  is decision needed from Kramer; normal entry is on the MPC screen.
- Password field is masked. Account sources use sign-in flow, never a
  password field in the app.
- Test connection or sign-in before save.
- Saved profile shows source, host or account label, and username,
  never password or token.
- Expired sign-in offers sign-in again, not a dead error screen.

## Errors

- Say what failed.
- Say what the user can check.
- Keep technical detail available but secondary.
- Never show passwords or tokens in error text.
- Quota and rate-limit errors say when to retry.
- Network drop during preview stops cleanly and offers retry.

Framework: LVGL, chosen. No planned fallback and no silent framework
switch. If LVGL display or input backend cannot work, report evidence
as unknown or blocked.

## Local storage UX

- Source picker lists Internal, SD Card, USB/External drives, and
  NVMe if fitted/present, each with present, absent, read-only, or
  unavailable state and free space when known.
- Same browse/search/preview/inspect/import/kit screens as SMB.
  Source badge stays visible so local vs SMB is never ambiguous.
- Read-only for every source: no delete/move/rename/overwrite-in-place buttons.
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

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
