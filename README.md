# CrateBridge

Planning and scaffold repository. This is not a working app yet.

## Goal

- Let an MPC standalone unit browse sound-file sources as a client.
- First-class sources: SMB2/3 for NAS/computer shares, and local
  storage: MPC internal storage, SD card, USB/external drives,
  and NVMe if fitted/present.
- Later sources may include AFP, Google Drive, Dropbox, OneDrive,
  WebDAV, SFTP, HTTP index, and S3-compatible storage, each only
  after its own decision.
- Preview audio files from the source inside the app.
- Inspect MPC file types from the source inside the app.
- Copy or sync selected files to local MPC storage for normal use.
- Browse, preview, inspection, import, and kit building depend only on
  a common source abstraction, never on SMB-specific types.

## Why this exists

- MPC OS 3.11 Network SMB File Share is server-side.
  It shares MPC drives so a computer can browse them.
- No stock SMB client browsing was found in public MPC OS 3.11 material.
- No SMB client app was found in the OpenMPC catalog at planning time.
- This project therefore plans a userspace client app.
- Official SDK notes: [Official SDK](docs/OFFICIAL-SDK.md).
  MPC 3.11 Launchers can start apps, not only plugins.
  A launcher is headless while MPC runs, so CrateBridge UI is a
  full-screen takeover app on the MPC touchscreen: the launcher
  starts it, the MPC app is stopped or suspended by the documented
  route, and exit or crash restores MPC cleanly.
- The app must not assume the network drive appears as a native MPC drive.

## Non-goals

- No native drive mount in the stock MPC Browser.
- No streaming project playback from NAS as if files were local.
- No SMB1 support.
- No bypassing paid content, licences, or device protections.
- No storing or logging user passwords in plain text.

## Planned shape

1. Browse a source: SMB server/share, local drive, or later
   account source; then folders and files. Local browsing is
   read-only by default; delete/move is not in this build.
2. Search and filter large sample libraries.
3. Preview audio with transport controls and waveform.
4. Inspect MPC projects, programs, expansions, and related files.
5. Report referenced samples and missing dependencies.
6. Import selected files or folders to a chosen local destination.
7. Keep a small cache so repeat preview and browsing stay fast.

## Build approach: one consolidated build

No small phases. One consolidated Gemini build scope in one pass:

1. Launcher-started full-screen takeover app and packaging, with
   save-work warning, clean exit, crash watchdog, and MPC restore.
2. `RemoteSource` core with capability flags and fake-source tests.
3. SMB2/3 client plus local storage source (internal, SD,
   USB/external, NVMe if present): browse, search, preview,
   import/copy, kit building through the same flow.
4. Audio preview, waveform, cache, and MPC file inspection.
5. Import and copy queue to local MPC storage.
6. Full-screen touchscreen UI for browse, search, preview,
   inspection, import, and kits. LVGL is the chosen
   framework.
7. Kit builder from browsed samples.
8. Tests, docs, and one consolidated hardware test plan.

Internal milestones are work order inside the same build only.
They are not separate approvals, builds, or test rounds.
AFP and extra cloud sources are designed-for behind `RemoteSource`,
not implemented in the consolidated build unless separately approved.

## Documents

- [Requirements](docs/REQUIREMENTS.md)
- [Implementation plan](docs/IMPLEMENTATION-PLAN.md)
- [Architecture](docs/ARCHITECTURE.md)
- [File types](docs/FILE-TYPES.md)
- [Protocols](docs/PROTOCOLS.md)
- [UX](docs/UX.md)
- [Test plan](docs/TEST-PLAN.md)
- [Gemini tasks](docs/GEMINI-TASKS.md)
- [Decisions](docs/DECISIONS.md)
- [Kit-builder references](docs/KIT-BUILDER-REFERENCES.md)
- [Official SDK](docs/OFFICIAL-SDK.md)

## Status

- Scaffold only.
- No app implementation in this repository yet.
- One consolidated coding scope is defined for Gemini.
- Hardware behaviour must be verified before claims are made.

## Licence

- CrateBridge is licensed under GPL-3.0.
- See [LICENSE](LICENSE).
- GPL library compatibility still needs exact verification per
  dependency before use.
- Samba `libsmbclient` and Netatalk Client GPL-2.0 material must be
  checked for exact licence version and linking method first.
- Do not claim compatibility without that verification.
- See [Decisions](docs/DECISIONS.md).
