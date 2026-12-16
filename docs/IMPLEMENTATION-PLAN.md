# Implementation plan

## One consolidated build, no small phases

Coding is one consolidated Gemini build scope in one pass.
Muse provides plan, requirements, review, then builds, packages,
and tests once consolidated. Kramer does one consolidated hardware
test run, not piecemeal rounds.

The list below is a scope inventory, not an implementation order.
Kramer decides implementation order. Technical dependencies may be
explained as dependencies only.
They are not separate Kramer approvals, builds, installs, or tests.
Nothing is claimed working until the consolidated test run proves it.

## Consolidated scope

1. Launcher, full-screen takeover app, and packaging
   - Re-read current official SDK launcher material.
     See [Official SDK](OFFICIAL-SDK.md).
   - `Launchers` folder, `launcher.json`, 70x70 `button.png` icon (launcher works without the icon), POSIX `sh` entry script.
   - Mode-menu appearance, rescan without restart, start, logging,
     read-only-drive log fallback, single-instance guard.
   - Save-work warning before takeover. MPC app stopped or
     suspended only by the documented route.
   - Full-screen UI owns the MPC touchscreen. Clean exit restores
     MPC. Supervisor or watchdog restores MPC after crash or hang.
     No stranded black screen.
   - Verify before UI coding: display resolution, framebuffer or
     DRM/KMS route, evdev touch input, rotation and refresh,
     pads, buttons, and encoder mapping where proven, and audio
     preview output route. Label unproven items unknown.
   - Network access and local storage write access proven or
     labelled unknown with fallback.
2. `RemoteSource` core
   - Interface, capability flags, auth states, source registry,
     errors, profiles, and fake second source for tests.
   - Browse, preview, inspection, import, and kit building depend
     only on this abstraction, never on SMB-specific types.
3. SMB2/3 client and local storage source
   - Library choice from licence, auth, signing, encryption, range
     reads, ARM64 build, and maintenance evidence.
   - Manual server entry, connection test, share and folder listing,
     sorting, filtering, search, saved profiles without plain-text
     passwords, clear errors, SMB1 refusal.
   - Discovery is included: manual entry, mDNS, and WS-Discovery.
     Blocked discovery methods are reported with evidence; manual
     entry always works.
4. Audio preview and cache
   - Range-read streaming reader.
   - Decoders for WAV, AIFF/AIF, FLAC, MP3, and OGG.
   - Play, stop, seek, loop, waveform peaks, cache, latency and
     network-drop handling.
5. MPC file inspection
   - File-type detection, metadata readers per
     [File types](FILE-TYPES.md), referenced-sample extraction,
     relative-path resolution, missing-file report, and
     referenced-audio preview links.
6. Import and copy
   - Destination picker, copy queue, progress, retry, clash
     handling, size verification, checksum when practical, and
     network-interruption recovery.
7. Full-screen takeover UI
   - Sources, browse, search, preview, inspection, import queue,
     kit builder, settings, health and error states, on the MPC
     touchscreen. Touch is primary input; hardware controls only where proven.
   - LVGL is the chosen framework. No planned fallback and no
     silent framework switch. If LVGL display or input backend
     cannot work, report evidence as unknown or blocked.
   - Gemini verifies framework licence, aarch64 static packaging,
     display backend, and input backend before coding the UI, and
     reports proven, documented-only, and unknown separately.
   - Web UI is not the main UI; secondary debug/admin web surface is decision needed from Kramer.
   - No plugin touchscreen UI.
8. Kit builder
   - Select samples from browse and preview.
   - Pad assignment, mute/choke groups, audition.
   - Save drum kit `.xpm` with copied samples in program data
     folder. Verify exact layout with fixtures and hardware.
   - References and licence notes:
     [Kit-builder references](KIT-BUILDER-REFERENCES.md).
9. Tests, docs, packaging
   - Unit and fixture tests, fake-source tests, redaction tests.
   - Updated docs and decision records.
   - Install, stop, remove, and recovery instructions.
   - One consolidated hardware test plan: exact steps in order,
     expected screen, sound, and file results, pass, fail, and
     unknown outcomes, and how to stop and remove CrateBridge.

## All sources implemented in this build

AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage are implemented behind `RemoteSource`, together with local storage and SMB. Every source is included; blockers require proven/documented/unknown/blocked evidence.

Google Drive design notes stay in [Protocols](PROTOCOLS.md):
OAuth device or companion flow, least-privilege read-only scope,
shared drives, shortcuts, Google-native exclusion, token storage,
refresh, revoke, quota, and rate limits.

## Risks

- Launcher is headless while MPC runs, so takeover must stop or
  suspend MPC by the documented route before CrateBridge can draw.
- Takeover risks unsaved MPC work, stranded black screen, and
  failed MPC restore. Save-work warning, watchdog, idempotent
  restore, and crash recovery are required.
- Launcher crash is silent in MPC. Logging, supervisor, and health
  checks are required.
- Launcher runs with MPC app rights. Credential and log handling
  must match that risk.
- SMB library may be GPL, unmaintained, or weak on auth.
- Credential storage on device may be limited.
- Large folders may be slow without indexing.
- MPC file formats may expose less metadata than hoped.
- Referenced paths may be absolute, moved, or case-mismatched.
- Preview audio route after MPC stops may fail, conflict, or not
  release cleanly before MPC restarts.
- Kit `.xpm` layout may differ by MPC OS version.

## Unknowns to label, not guess

- Exact current launcher schema at build time. Re-check SDK.
- Documented MPC stop or suspend route, save-work warning surface,
  and clean restore after exit, crash, hang, and power loss.
- Display resolution, framebuffer or DRM/KMS route, evdev touch,
  rotation, refresh, and display recovery.
- Pads, buttons, and encoder mapping in takeover. Unknown until
  proven; do not claim unproven controls.
- Audio preview output route with MPC stopped, and clean release
  before MPC restarts.
- LVGL licence, aarch64 static packaging, display and input
  backends. If LVGL cannot work, evidence is reported as unknown
  or blocked; no silent framework switch.
- Best SMB library for ARM64 MPC builds.
- Credential storage mechanism.
- Waveform performance on very long files.
- Which MPC metadata fields are reliably readable.
- Exact kit program-data layout on MPC OS 3.11.

## Consolidated hardware verification

One run, in order:

1. Install launcher, enable enhancements, open mode menu.
2. Save MPC work, start CrateBridge, check save-work warning,
   takeover screen, touch input, health, and logs.
3. Exit CrateBridge, confirm MPC restores cleanly. Start again,
   force crash and hang cases in the test plan, confirm watchdog
   restores MPC with no stranded black screen.
4. Connect to NAS share and computer share, browse and search.
5. Preview short and long audio, check waveform, cache, and sound.
6. Inspect MPC project, program, and expansion fixtures.
7. Import/copy to explicit internal, SD, USB/external, and
   NVMe-if-present destinations; local-to-local and SMB-to-local.
8. Build and save a kit, exit to MPC, load it in normal workflow.
9. Recover from Wi-Fi drop and NAS sleep.
10. Exit, remove CrateBridge, confirm MPC returns to normal.

Local storage work inside the same consolidated build:

1. Drive discovery/state for internal, SD, USB/external, NVMe if
   fitted/present; absent/read-only/unmounted states.
2. `RemoteSource` local backend: list/stat/search/range-read/
   download-copy, capabilities, opaque nodes, no path leakage.
3. Read-only browse/preview for every source; explicit destination picker;
   no delete/move/rename/overwrite-in-place.
4. Removal/unmount, permissions, hidden/system folders, large
   folder paging/indexing, symlink loop/escape, path canonicalisation.
5. Same LVGL browse/search/preview/inspect/import/cache/kit flow as
   SMB, including kit samples sourced from local drives.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
