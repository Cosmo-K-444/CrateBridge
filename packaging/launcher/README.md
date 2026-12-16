# packaging/launcher

Placeholder for MPC 3.11 launcher packaging.
See [Official SDK](../../docs/OFFICIAL-SDK.md) first.

Planned layout:

```text
Launchers/
  CrateBridge/
    launcher.json
    button.png        (70x70 icon; launcher works without it)
    run.sh            (POSIX sh entry script)
    ... supervisor, watchdog, restore, and app files ...
```

Rules:

- `launcher.json` carries `name` plus `file`, or `file32` and
  `file64` for separate architecture entries.
- Mode menu rescans launchers on open. No restart needed for changes.
- Launcher is headless while MPC runs. It starts the supervisor,
  which warns about unsaved work, stops or suspends MPC only by
  the documented route, then runs the full-screen takeover UI.
- Entry script logs before real work, handles read-only drive
  fallback, enforces single instance, and arms the watchdog.
- Clean exit restores MPC. Crash or hang watchdog restores MPC.
  Restore is idempotent. No stranded black screen.
- LVGL is the chosen framework. No planned fallback and no
  silent framework switch. Framework
  licence, aarch64 static packaging, display and input backends
  verified before UI coding.
- `HOME` and `USER` are unset. Use explicit paths and
  `AZ0X_SCRIPT_SRCDIR`.
- Crash is silent in MPC. Watchdog restore, status file, logs, and
  next-start health display must make failure visible.
- No credentials or tokens in logs, status, or package files.

Package must not assume a fixed local drive letter/path. Discover internal, SD, USB/external, and NVMe-if-present at runtime; handle absent/read-only/unmounted drives and log fallback without writing to a removed drive.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested first. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
