# Decisions

## Scope authority

- Kramer decides what is included, excluded, or decision-needed.
- Kramer also decides implementation order. Muse and Gemini do
  not decide what is implemented first or later. Lists are scope
  inventories, not order. Technical dependencies may be explained
  as dependencies only. If an order decision is needed, mark it
  decision needed from Kramer.
  Muse and Gemini do not decide scope exclusions.
- Everything Kramer listed is included in the consolidated build:
  every browsing source, discovery, browse, search, preview,
  inspection, import/copy, cache, kit builder, LVGL full-screen
  takeover UI, restore/watchdog, tests, docs, and packaging.
- Nothing listed by Kramer may be labelled as a lesser scope item,
  dropped, or deferred by Muse or Gemini.
- Anything not yet decided by Kramer is marked
  "decision needed from Kramer" in the parse-check. Gemini asks;
  Gemini does not decide it alone.
- Current decision-needed item: whether a secondary debug/admin web
  surface is included. The main UI is the LVGL takeover UI either way.
- Decided by Kramer: every source is read-only. No delete, move,
  rename, or overwrite-in-place. Browsing and preview must not modify
  source files. Explicit copy/import to a chosen local destination is
  included; it must not mutate the source.

## Closed decisions

### D1. Project licence: GPL-3.0

- Status: closed.
- Decision: CrateBridge is licensed under GPL-3.0.
- `LICENSE` contains the official GPL-3.0 text.
- GPL library compatibility still needs exact verification per
  dependency. In particular:
  - Samba `libsmbclient` must be checked before use.
  - Netatalk Client GPL-2.0 material must be checked before use,
    including GPL-2.0-only versus GPL-2.0-or-later.
- Do not claim compatibility without checking exact licence text,
  version, and linking method.

### D2. Userspace client, no native mount assumption

- Status: closed.
- The app browses, previews, inspects, and copies.
- It must not assume the share appears as a native MPC drive.

### D3. All browsing sources in consolidated build

- Status: closed.
- Every source is implemented in the one consolidated build: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every source is read-only, decided by Kramer: no delete, move,
  rename, or overwrite-in-place. Import/copy destinations are explicit
  and copy/import must not mutate the source.
- Every listed source is included in the consolidated build. Provider/API/licence/platform blockers are reported with proven/documented/unknown/blocked evidence, never silently dropped.
- Preview, inspection, import, and kit building depend only on the
  `RemoteSource` abstraction, never on SMB-specific types.

### D4. SMB1 refused

- Status: closed.
- SMB1-only servers get a clear refusal message.

## Open decisions

### D5. Language and runtime

- Status: open.
- Gemini proposes in parse-check, from SMB library and launcher
  evidence. Kramer confirms before coding.

### D6. UI shell route

- Status: decided. Full-screen takeover app. Hardware proof still
  needed for display, input, audio, and restore routes.
- Kramer decision supersedes web or companion UI as main UI and plugin UI.
- Official SDK facts: [Official SDK](OFFICIAL-SDK.md).
- MPC 3.11 launcher is headless while MPC runs. It cannot show the
  browser on the MPC screen by itself.
- Route: launcher tile starts CrateBridge, save-work warning before
  takeover, MPC app stopped or suspended only by the documented
  route, CrateBridge owns the full MPC touchscreen.
- Clean exit restores MPC. Supervisor or watchdog restores MPC
  after crash or hang. No stranded black screen is acceptable.
  Restore must be idempotent and tested for exit, crash, and hang.
- Touch input required. Pads, buttons, and encoder mapping only
  where proven; unproven controls stay unknown.
- Verify before UI coding: display resolution, framebuffer or
  DRM/KMS route, evdev touch and controls, rotation, refresh,
  display recovery, and audio preview output route.
- Framework: LVGL, decided by Kramer. No planned fallback and
  no silent framework switch. Gemini verifies LVGL licence,
  aarch64 static packaging, display backend, and input backend.
  If LVGL cannot work, Gemini reports evidence as unknown or
  blocked for Kramer's decision. Proven, documented-only, and
  unknown stay separate.
- Web UI is not the main UI. Whether a secondary debug/admin web surface is included is decision needed from Kramer.
- No plugin touchscreen UI.

### D7. SMB library

- Status: open.
- Decide from licence, auth, signing, encryption, range reads,
  ARM64 build, and maintenance evidence.

### D8. AFP included

- Status: closed. AFP is implemented in the consolidated build.

### D11. All extra sources included

- Status: closed. Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage are implemented in the consolidated build.
- Account sources use safe OAuth/device-code/companion sign-in, read-only scopes, token storage/refresh/revoke, shared-drive/folder, shortcut, quota, and rate-limit handling.

### D9. Credential storage

- Status: open.
- Plain-text storage is not acceptable.
- Covers passwords and account tokens, including refresh and revoke.
- Mechanism depends on chosen shell route.

### D10. Audio output route

- Status: open.
- Preview route must be proven on hardware.
- Fallback is cache download plus local handoff, if available.

### D12. One consolidated build, no small phases

- Status: closed.
- Kramer: no small phases, waste of time and tokens.
- Gemini does launcher, full-screen takeover UI, watchdog and MPC
  restore, `RemoteSource` core, SMB client, browse and search,
  preview, inspection, import and cache, kit builder, tests,
  packaging, and docs in one pass. D6 takeover is inside the same
  consolidated build, not a separate phase.
- Lists are scope inventories, not implementation order. Kramer
  decides implementation order; technical dependencies are
  explained as dependencies only.
- Parse-check, wait Kramer confirmation, then whole scope.
- Muse builds, packages, and tests once consolidated.
- One consolidated hardware test plan and one hardware test run.

### D13. Local storage included source

- Decided: include local storage browsing in consolidated build.
- Drives: internal, SD, USB/external, NVMe if fitted/present.
- Same LVGL UI and browse/search/preview/import/cache/kit flow as SMB.
- Behind `RemoteSource`; read-only, decided by Kramer: no delete,
  move, rename, or overwrite-in-place. Explicit copy/import
  destinations; copy/import must not mutate the source.
- Removal/unmount, permissions, hidden/system folders, large
  folders, and symlinks must be handled safely and honestly.

### D14. Every source is read-only

- Status: closed, decided by Kramer.
- No delete, move, rename, overwrite-in-place, cleanup, or other
  source mutation for any source.
- Explicit copy/import to a chosen local destination is included.
  Copy/import creates new destination files and must not mutate the
  source. Name clashes use skip, or rename the incoming copy; never
  overwrite an existing file.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
