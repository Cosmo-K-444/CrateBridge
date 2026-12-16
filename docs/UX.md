# UX

## Shell reality

- MPC 3.11 launcher start is headless while MPC runs.
- First UI is web or companion UI on the local network.
- Mode menu shows only the launcher button. No browsing, progress,
  or error screen appears on the MPC from the launcher alone.
- Service health, version, source state, and last error must be
  visible in the web UI.
- Second launcher start behaviour must be plain: already running,
  restarted, or stopped, never silent confusion.
- Consolidated build UI is web UI. No plugin touchscreen UI in
  this build.
- No full-screen takeover in consolidated build. Any future
  takeover must warn about unsaved work
  before stopping MPC and must show how to return.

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

- MPC file summary first.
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
- Clash choices before overwrite.
- Completion summary with failures listed.

## Source and credential entry

- Source picker shows source kind and capability limits plainly.
- Actions a source cannot do are hidden or disabled with a reason.
- On-device entry must be usable with touch and hardware controls.
- Companion or web entry is allowed if typing is hard.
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
