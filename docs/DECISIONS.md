# Decisions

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

### D3. SMB in consolidated build, other sources designed-for

- Status: closed.
- SMB2/3 is implemented in the one consolidated build.
- AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index,
  local folder or USB, and S3-compatible storage are designed-for
  behind `RemoteSource`, not implemented unless Kramer separately
  says include that source.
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

- Status: closed for consolidated build, hardware proof still needed.
- Official SDK facts: [Official SDK](OFFICIAL-SDK.md).
- MPC 3.11 launcher is headless while MPC runs. It cannot show the
  browser on the MPC screen by itself.
- Consolidated build route: launcher-started headless service plus
  web UI.
- No app-like plugin UI and no full-screen takeover in this build.
- Do not stop the MPC app or its services.

### D7. SMB library

- Status: open.
- Decide from licence, auth, signing, encryption, range reads,
  ARM64 build, and maintenance evidence.

### D8. AFP in or out

- Status: open.
- Designed-for only in consolidated build. Decide separately if
  Kramer later says include AFP.

### D11. Extra source order

- Status: open.
- Designed-for only in consolidated build. Decide separately if
  Kramer later says include an extra source.
- Google Drive needs OAuth flow, scope, token storage, shared-drive,
  shortcut, quota, and rate-limit design before coding.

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
- Gemini does launcher service, `RemoteSource` core, SMB client,
  browse and search, preview, inspection, import and cache, web UI,
  kit builder, tests, packaging, and docs in one pass.
- Internal milestones are work order only, not separate approvals,
  builds, installs, or hardware test rounds.
- Parse-check first, wait Kramer confirmation, then whole scope.
- Muse builds, packages, and tests once consolidated.
- One consolidated hardware test plan and one hardware test run.
