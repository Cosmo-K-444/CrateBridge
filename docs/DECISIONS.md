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

### D3. SMB first, other sources optional

- Status: closed.
- SMB2/3 is the required first source.
- AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index,
  local folder or USB, and S3-compatible storage are optional later
  sources. Each needs its own approval.
- Preview, inspection, import, and kit building depend only on the
  `RemoteSource` abstraction, never on SMB-specific types.

### D4. SMB1 refused

- Status: closed.
- SMB1-only servers get a clear refusal message.

## Open decisions

### D5. Language and runtime

- Status: open.
- Decide after platform spike and SMB library evaluation.

### D6. UI shell route

- Status: open, with recommended first route.
- Official SDK facts: [Official SDK](OFFICIAL-SDK.md).
- MPC 3.11 launcher is headless while MPC runs. It cannot show the
  browser on the MPC screen by itself.
- Recommended first: launcher-started headless service plus web or
  companion UI.
- Evaluate app-like plugin for on-device touchscreen UI as a spike.
- Full-screen takeover only as a later spike, with save-work warning
  and proven MPC restore.
- Final decision from hardware proof, not preference alone.

### D7. SMB library

- Status: open.
- Decide from licence, auth, signing, encryption, range reads,
  ARM64 build, and maintenance evidence.

### D8. AFP in or out

- Status: open.
- Decide after SMB works and AFP need is re-checked.

### D11. Extra source order

- Status: open.
- Decide whether Google Drive, AFP, or another source comes first
  after SMB core.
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
