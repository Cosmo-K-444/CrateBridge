# Gemini tasks

Gemini does the coding. Muse provides plan, requirements, review,
build, packaging, and hardware test coordination.

## First step: parse-check

Before coding, Gemini restates in plain English:

1. Scope.
2. Exclusions.
3. Open decisions.
4. Deliverables.
5. Hardware unknowns.

Wait for confirmation before implementation.

## Rules for every task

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
- Tests are required for each task packet.
- Small branch per task packet.
- Pull request or patch must list tests run and unknowns left.

## Task packets, in order

### Task 1: platform spike

- Read [Official SDK](OFFICIAL-SDK.md) and current SDK launcher docs.
- Build minimal launcher folder with `launcher.json`, optional 70x70
  `button.png`, and POSIX `sh` entry script.
- Prove mode-menu listing, rescan without restart, service start,
  logging, read-only-drive log fallback, single-instance guard,
  stop path, and silent-crash detection.
- Prove network, storage write, web UI reachability, and audio
  output, or report limits plainly.
- Spike app-like plugin limits separately. Do not mix plugin and
  launcher assumptions.
- No full-screen takeover in this task.
- Deliverable: spike report and decision updates.

### Task 2: SMB library evaluation

- Compare candidate libraries.
- Record licence, dialect, auth, signing, encryption, range reads,
  ARM64 build, and maintenance.
- Deliverable: recommendation with evidence.

### Task 3: RemoteSource core

- Implement interface, capability flags, auth states, source registry,
  errors, profiles, and fake backend.
- Add a fake second source with different capabilities, for example
  search without write, to prove the abstraction.
- Unit tests for nodes, capabilities, errors, and redaction.
- Deliverable: core module and tests.

### Task 4: SMB browse

- Connect, list shares where possible, browse folders.
- Manual host and share entry.
- Deliverable: browse flow against real test share.

### Task 5: audio preview

- Streaming reader, decoders, player, waveform, cache.
- Deliverable: preview on hardware with latency notes.

### Task 6: MPC inspection

- Readers for file types in [File types](FILE-TYPES.md).
- Dependency resolution and missing report.
- Deliverable: fixture-backed inspection reports.

### Task 7: import queue

- Destination picker, queue, progress, retry, clash handling.
- Deliverable: copy tests including interruption.

### Task 8: discovery and polish

- mDNS and WS-Discovery evaluation.
- Search index, saved servers, settings.
- Deliverable: large-library test report.

### Optional Task 9: extra source evaluation

- Candidates: Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP
  index, local folder or USB, S3-compatible storage, AFP.
- Need, support, licence, auth, quota, and maintenance check first.
- Google Drive packet must cover OAuth device or companion flow,
  least-privilege read-only scope, shared drives, shortcuts,
  Google-native exclusion, token refresh and revoke, quota and rate
  limits.
- Code only after written approval for that source.
- Deliverable: go or no-go report before implementation.
