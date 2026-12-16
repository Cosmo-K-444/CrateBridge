# CrateBridge

Planning and scaffold repository. This is not a working app yet.

## Goal

- Let an MPC standalone unit browse sound-file sources as a client.
- First source: SMB2/3, for NAS and computer shares.
- Later sources may include AFP, Google Drive, Dropbox, OneDrive,
  WebDAV, SFTP, HTTP index, local folder or USB, and S3-compatible
  storage, each only after its own decision.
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
  A launcher is headless while MPC runs, so first route is
  launcher-started service plus web or companion UI.
- The app must not assume the network drive appears as a native MPC drive.

## Non-goals

- No native drive mount in the stock MPC Browser.
- No streaming project playback from NAS as if files were local.
- No SMB1 support.
- No bypassing paid content, licences, or device protections.
- No storing or logging user passwords in plain text.

## Planned shape

1. Browse a source: server, share or account, folders, and files.
2. Search and filter large sample libraries.
3. Preview audio with transport controls and waveform.
4. Inspect MPC projects, programs, expansions, and related files.
5. Report referenced samples and missing dependencies.
6. Import selected files or folders to a chosen local destination.
7. Keep a small cache so repeat preview and browsing stay fast.

## Roadmap

1. Phase 0: requirements, architecture, library evaluation, spikes.
2. Phase 1: SMB browse, manual server entry, basic file list.
3. Phase 2: audio preview and cache.
4. Phase 3: MPC file inspection and dependency report.
5. Phase 4: import, copy queue, progress, retry.
6. Phase 5: discovery, saved servers, polish.
7. Optional Phase 6: kit builder from browsed samples.
8. Optional later phase: extra sources such as Google Drive, Dropbox,
   OneDrive, WebDAV, SFTP, HTTP index, local folder or USB, and
   S3-compatible storage. Order against AFP is an open decision.
9. Optional AFP backend evaluation and, only if approved, build.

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
- Coding tasks are defined for later implementation.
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
