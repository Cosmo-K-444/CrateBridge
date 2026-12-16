# src/ui

Full-screen takeover UI for the MPC touchscreen.

- LVGL Linux DRM/evdev design. No separate proof phase.
- No silent framework switch. If the DRM/KMS route fails, report
  error evidence for Kramer's decision.
- Touch is primary input. Pads, buttons, and encoder mapping are
  decision needed from Kramer.
- Web UI is not the main UI. Secondary debug is built-in SSH.
- No plugin touchscreen UI.

See [Architecture](../../docs/ARCHITECTURE.md),
[UX](../../docs/UX.md), and [Decisions](../../docs/DECISIONS.md) D6.

Source picker and browse/search/preview/import/kit UI must treat local storage (internal, SD, USB/external, NVMe if present) included equally with SMB, read-only, explicit copy destinations, no delete/move/rename/overwrite-in-place UI.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, account switching is explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route stops a source working, Gemini reports error evidence for Kramer's decision. A source with an error is never silently dropped or claimed working.
