# Implementation plan

Coding is planned as task packets for Gemini.
Muse provides plan, requirements, review, build, packaging, and hardware
test coordination. No phase is claimed working until tested.

## Phase 0: spikes and decisions

1. Re-read current official SDK launcher material.
   See [Official SDK](OFFICIAL-SDK.md).
2. Build a minimal launcher: `Launchers` folder, `launcher.json`,
   optional 70x70 `button.png`, POSIX `sh` entry script.
3. Prove mode-menu appearance, rescan without restart, start,
   logging, single-instance guard, stop path, and silent-crash
   detection through status or web UI.
4. Verify network access and local storage write access from the
   launcher-started service on real hardware.
5. Verify audio output route for preview.
6. Spike app-like plugin route for on-device touchscreen UI.
   Record network, file, helper, background, and audio limits.
7. Full-screen takeover is not a Phase 0 target. Later spike only,
   with save-work warning and MPC restore proof.
8. Evaluate SMB client libraries for licence, SMB2/3, auth, signing,
   encryption, range reads, and ARM64 build support.
9. Decide language and runtime.
10. Decide project licence before importing dependencies.

Exit gate: written decision records in [Decisions](DECISIONS.md).

## Phase 1: SMB browse core

1. Define the `RemoteSource` interface, capability flags, auth states,
   source registry, and a fake second source for tests.
2. Implement SMB backend behind that interface.
3. Manual server entry and connection test.
4. Folder listing, sorting, filtering, and errors.
5. Saved server profiles without plain-text passwords.

Exit gate: browse a real NAS share and a computer share. Fake-source
tests prove preview and import code paths carry no SMB types.

## Phase 2: audio preview

1. Range-read streaming reader.
2. Decoders for WAV, AIFF/AIF, FLAC, MP3, and OGG.
3. Preview player with play, stop, seek, and loop.
4. Waveform peaks and cache.
5. Latency and network-drop handling.

Exit gate: short and long files preview on hardware.

## Phase 3: MPC file inspection

1. File-type detection by extension and content check.
2. Metadata readers per type in [File types](FILE-TYPES.md).
3. Referenced-sample extraction.
4. Relative-path resolution and missing-file report.
5. Referenced-audio preview links.

Exit gate: fixture files produce correct, honest reports.

## Phase 4: import and copy

1. Destination picker.
2. Copy queue with progress and retry.
3. Clash handling.
4. Size verification, checksum when practical.
5. Optional folder sync rules, only after copy is proven.

Exit gate: large folder copy survives network interruption test.

## Phase 5: discovery and polish

1. mDNS and WS-Discovery evaluation.
2. Saved servers and recent folders.
3. Search index for large libraries.
4. Settings for cache size and preview behaviour.
5. Accessibility and readability pass.

Exit gate: 250 GB-class library browse and search test.

## Optional Phase 6: kit builder

1. Select samples from browse and preview.
2. Pad assignment, mute/choke groups, audition.
3. Save drum kit `.xpm` with copied samples in program data folder.
4. Verify exact layout with fixtures and hardware.
5. Optional expansion export after kit save is proven.
6. References and licence notes: [Kit-builder references](KIT-BUILDER-REFERENCES.md).

## Optional later phase: extra sources

Order against AFP is an open decision. Every source is after SMB core,
preview, inspection, and import are proven.

Candidate sources: Google Drive, Dropbox, OneDrive, WebDAV, SFTP,
HTTP index, local folder or USB, S3-compatible storage.

Google Drive packet, only if approved:

1. OAuth device flow or companion sign-in design.
2. Least-privilege read-only scope.
3. Browse and search through Drive API listing and metadata.
4. Range download for preview and inspection.
5. Shared drives, shortcuts, and Google-native file exclusion.
6. Token storage, refresh, expiry, revoke, quota, and rate limits.
7. Same browse, preview, import, and error tests as SMB, plus expired
   sign-in and quota tests.

Exit gate: written go or no-go decision before coding each source.

## Optional AFP phase

1. Re-check AFP need against current NAS and macOS support.
2. Evaluate client library licence and maintenance.
3. Prototype behind `RemoteSource` only if approved.
4. Same browse, preview, import, and error tests as SMB.

Exit gate: written go or no-go decision before coding.

## Risks

- Launcher is headless while MPC runs. No on-screen browsing from
  the launcher alone.
- Launcher crash is silent in MPC. Logging and health checks are
  required, not optional.
- Launcher runs with MPC app rights. Credential and log handling
  must match that risk.
- Plugin sandbox may limit network, files, background work, or audio.
- Full-screen takeover may lose unsaved work or fail to restore MPC.
- SMB library may be GPL, unmaintained, or weak on auth.
- Credential storage on device may be limited.
- Large folders may be slow without indexing.
- MPC file formats may expose less metadata than hoped.
- Referenced paths may be absolute, moved, or case-mismatched.
- Preview audio route may conflict with MPC playback.
- Cloud source sign-in may be awkward on device without companion flow.
- Cloud quota, rate limits, or API policy may limit preview speed.

## Unknowns to label, not guess

- Exact current launcher schema at build time. Re-check SDK.
- Service audio output beside MPC playback.
- Web UI address discovery on user networks.
- Exact app-like plugin file and network permissions.
- Full-screen takeover restore behaviour.
- Best SMB library for ARM64 MPC builds.
- Credential storage mechanism.
- Waveform performance on very long files.
- Which MPC metadata fields are reliably readable.
- Whether Google Drive or AFP comes first after SMB core.

## Hardware verification gates

1. Connect and browse on MPC One G2 class hardware.
2. Preview audio through the chosen route.
3. Copy to internal, SD, and USB destinations.
4. Recover from Wi-Fi drop and NAS sleep.
5. Confirm copied files load in normal MPC workflow.
