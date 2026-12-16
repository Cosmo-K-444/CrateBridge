# Implementation plan

## One consolidated build, no small phases

Coding is one consolidated Gemini build scope in one pass.
Muse provides plan, requirements, review, then builds, packages,
and tests once consolidated. Kramer does one consolidated hardware
test run, not piecemeal rounds.

Internal milestones below are work order inside the same build only.
They are not separate Kramer approvals, builds, installs, or tests.
Nothing is claimed working until the consolidated test run proves it.

## Consolidated scope

1. Launcher service and packaging
   - Re-read current official SDK launcher material.
     See [Official SDK](OFFICIAL-SDK.md).
   - `Launchers` folder, `launcher.json`, optional 70x70
     `button.png`, POSIX `sh` entry script.
   - Mode-menu appearance, rescan without restart, start, logging,
     read-only-drive log fallback, single-instance guard, stop path,
     silent-crash detection through status or web UI.
   - Network access, local storage write access, web UI
     reachability, and audio output route, proven or labelled
     unknown with fallback.
   - No full-screen takeover in this build. Do not stop the MPC app.
2. `RemoteSource` core
   - Interface, capability flags, auth states, source registry,
     errors, profiles, and fake second source for tests.
   - Browse, preview, inspection, import, and kit building depend
     only on this abstraction, never on SMB-specific types.
3. SMB2/3 client
   - Library choice from licence, auth, signing, encryption, range
     reads, ARM64 build, and maintenance evidence.
   - Manual server entry, connection test, share and folder listing,
     sorting, filtering, search, saved profiles without plain-text
     passwords, clear errors, SMB1 refusal.
   - Discovery evaluation included; include discovery only if it
     works without weakening the consolidated build.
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
7. Web UI
   - Sources, browse, search, preview, inspection, import queue,
     kit builder, settings, health and error states.
   - Vanilla HTML/CSS/JavaScript or a light framework such as
     Preact. No heavy runtime.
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

## Designed-for, not implemented in this build

AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index,
local folder or USB, and S3-compatible storage stay behind the
`RemoteSource` design. Do not implement them in the consolidated
build unless Kramer separately says include that source.

Google Drive design notes stay in [Protocols](PROTOCOLS.md):
OAuth device or companion flow, least-privilege read-only scope,
shared drives, shortcuts, Google-native exclusion, token storage,
refresh, revoke, quota, and rate limits.

## Risks

- Launcher is headless while MPC runs. No on-screen browsing from
  the launcher alone.
- Launcher crash is silent in MPC. Logging and health checks are
  required, not optional.
- Launcher runs with MPC app rights. Credential and log handling
  must match that risk.
- SMB library may be GPL, unmaintained, or weak on auth.
- Credential storage on device may be limited.
- Large folders may be slow without indexing.
- MPC file formats may expose less metadata than hoped.
- Referenced paths may be absolute, moved, or case-mismatched.
- Preview audio route may conflict with MPC playback.
- Kit `.xpm` layout may differ by MPC OS version.

## Unknowns to label, not guess

- Exact current launcher schema at build time. Re-check SDK.
- Service audio output beside MPC playback.
- Web UI address discovery on user networks.
- Best SMB library for ARM64 MPC builds.
- Credential storage mechanism.
- Waveform performance on very long files.
- Which MPC metadata fields are reliably readable.
- Exact kit program-data layout on MPC OS 3.11.

## Consolidated hardware verification

One run, in order:

1. Install launcher, enable enhancements, open mode menu.
2. Start CrateBridge, open web UI, check health and logs.
3. Connect to NAS share and computer share, browse and search.
4. Preview short and long audio, check waveform and cache.
5. Inspect MPC project, program, and expansion fixtures.
6. Import to internal, SD, and USB destinations.
7. Build and save a kit, load it in normal MPC workflow.
8. Recover from Wi-Fi drop and NAS sleep.
9. Stop and remove CrateBridge, confirm MPC returns to normal.
