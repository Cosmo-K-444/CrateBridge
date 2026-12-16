# src/ui

Full-screen takeover UI for the MPC touchscreen.

- LVGL is the chosen framework. No planned fallback and no
  silent framework switch. Verify LVGL licence, aarch64 static
  packaging, display backend, and input backend. If LVGL cannot
  work, report evidence as unknown or blocked.
- Touch is primary input. Pads, buttons, and encoder only where proven.
- Web UI is not the main UI; secondary debug/admin web surface is decision needed from Kramer.
- No plugin touchscreen UI.

See [Architecture](../../docs/ARCHITECTURE.md),
[UX](../../docs/UX.md), and [Decisions](../../docs/DECISIONS.md) D6.

Source picker and browse/search/preview/import/kit UI must treat local storage (internal, SD, USB/external, NVMe if present) included equally with SMB, read-only, explicit copy destinations, no delete/move/rename/overwrite-in-place UI.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
