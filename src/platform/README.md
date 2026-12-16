# src/platform

Launcher, supervisor, watchdog, MPC stop or suspend, display and
input backends, audio output, and MPC restore.

- Save-work warning before takeover.
- MPC stopped or suspended only by the documented route.
- Clean exit, crash, and hang all restore MPC. No black screen.
- LVGL Linux DRM/evdev design. No separate proof phase.
- Direct ALSA audio output with runtime card enumeration and clean
  ALSA close before MPC restore.
- Pads, buttons, and encoder mapping are decision needed from
  Kramer.

See [Official SDK](../../docs/OFFICIAL-SDK.md) and
[Architecture](../../docs/ARCHITECTURE.md).

UI framework: LVGL, chosen. Platform work checks LVGL display and
input backends. No silent framework switch; failure is reported as
decision needed from Kramer with evidence.

Platform layer reports local drives (internal, SD, USB/external, NVMe if fitted/present), present/absent/read-only/unmounted state, removal events where available, free space, and safe path canonicalisation. Drive routes not decided by Kramer are marked decision needed from Kramer.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, account switching is explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route stops a source working, Gemini reports error evidence for Kramer's decision. A source with an error is never silently dropped or claimed working.
