# Source layout

Scaffold only. No implementation yet.

- `core/` — app state, `RemoteSource` abstraction, source registry,
  capability flags, profiles, errors, settings.
- `smb/` — SMB2/3 backend behind `RemoteSource`.
- `afp/`, `google-drive/`, `dropbox/`, `onedrive/`, `webdav/`, `sftp/`, `http-index/`, `s3/` — included source backends. Preview, inspection, import, cache, and kit building must not import backend-specific types.
- `preview/` — streaming reader, decoders, player, waveform, cache.
- `mpc-files/` — MPC file inspection and dependency resolution.
- `ui/` — screens for browse, preview, inspect, import, settings.
- `platform/` — shell route, storage, audio output, credential store.

Core must not depend on UI shell or protocol backend details.

- `local/` — local storage backend (internal, SD, USB/external,
  NVMe if present) behind `RemoteSource`, read-only by default.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- None is optional, designed-for only, or deferred. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested first. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped, renamed optional, or claimed working.
