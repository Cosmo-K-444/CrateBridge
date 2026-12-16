# Gemini tasks

Gemini does the coding. Muse provides plan, requirements, review,
then builds, packages, and tests once consolidated.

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

## No small phases

One consolidated Gemini build scope in one pass. Do not split core
SMB, preview, inspection, import, full-screen takeover UI, or kit
builder into
separate phases, approvals, builds, or hardware test rounds.

The list is a scope inventory, not an implementation order.
Kramer decides implementation order. Technical dependencies may be
explained as dependencies only.

## Parse-check

Before coding, Gemini restates in plain English:

1. Whole consolidated scope.
2. Exclusions.
3. Open decisions and proposed defaults.
4. Deliverables.
5. Hardware unknowns and fallbacks.
6. Exact files planned.
7. Tests planned.

Wait for Kramer confirmation before implementation. After
confirmation, Gemini does the whole scope and returns one branch or
patch, with deviation and unknown list.

## Rules

- No guessing platform behaviour.
- Label unknown behaviour as unknown.
- Check licence before adding any dependency.
- This project is GPL-3.0. Verify GPL compatibility exactly.
- Samba `libsmbclient` compatibility must be verified before use.
- Netatalk Client GPL-2.0 compatibility must be verified before use.
- Do not claim compatibility without checking exact licence text.
- No credentials or account tokens in code, tests, logs, or fixtures.
- Preview, inspection, import, and kit-builder code must not import
  SMB-specific types. Use `RemoteSource` and capability flags only.
- No copyrighted samples or private projects as fixtures.
- UI is the full-screen takeover app on the MPC touchscreen.
  This supersedes web or companion UI as main UI and plugin UI.
- Save-work warning before takeover. Stop or suspend MPC only by
  the documented route. Clean exit restores MPC. Supervisor or
  watchdog restores MPC after crash or hang. No stranded black
  screen.
- LVGL is the chosen framework. No planned fallback and no silent
  framework switch. Verify licence,
  aarch64 static packaging, display backend, and input backend
  before coding the UI. Report proven, documented-only, unknown.
- Verify display resolution, framebuffer or DRM/KMS, evdev touch,
  pads, buttons, and encoder mapping where proven, and audio
  preview output route. Unproven controls stay unknown.
- Web UI is not the main UI. Whether a secondary debug/admin web surface is included is decision needed from Kramer; ask in parse-check.
- No plugin touchscreen UI.
- No native drive mount claims.
- AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage are included. Never omit or defer a listed source; report blockers with evidence.
- Tests are required across the whole scope.
- One review branch for the consolidated build.
- Branch or patch must list tests run, deviations, and unknowns.

## Consolidated build scope

1. Launcher, full-screen takeover app, supervisor or watchdog,
   MPC restore, and packaging, following
   [Official SDK](OFFICIAL-SDK.md) and current official SDK docs.
2. `RemoteSource` core, registry, capabilities, auth states,
   errors, profiles, fake second source.
3. Every source backend: local internal/SD/USB/external/NVMe-if-present, SMB2/3, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, S3-compatible storage; browse, search, safe auth/profiles, clear errors, same preview/import/cache/kit flow.
4. Audio preview, waveform, cache, network-drop handling.
5. MPC file inspection and missing-dependency report.
6. Import and copy queue with progress, retry, clash handling.
7. Full-screen takeover UI for sources, browse, search, preview,
   inspection, import, kit builder, settings, health, and errors.
   Touch is primary input; hardware controls only where proven.
8. Kit builder: pad assignment, mute/choke groups, audition,
   `.xpm` save with copied samples.
9. Tests, docs, decision updates, install and removal instructions.
10. One consolidated hardware test plan for MPC One G2.

## Deliverables

1. One branch name and commit SHA, or one patch if push fails.
2. Diff summary by area.
3. Test results.
4. Deviation list: anything changed from these docs, and why.
5. Unknown list: proven, documented-only, and unknown kept separate.
6. Decision updates with reasons.
7. One consolidated hardware test plan.

Local storage is required in the consolidated build, included equally
with SMB. Implement it behind `RemoteSource`, read-only with no
delete, move, rename, or overwrite-in-place, explicit copy/import
destinations that do not mutate the source, and safe handling of
drive removal/unmount, permissions, hidden/system folders, large
folders, and symlinks.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
