# Protocols and sources

SMB and local storage are first-class sources. This document also records the boundary for
later sources so they can be added without redesign. Filename stays
`PROTOCOLS.md` for link stability.

## SMB, required

- SMB2 and SMB3 are required.
- SMB1 is refused by design.
- NTLM authentication is required.
- Guest access is allowed only when the server offers it.
- Signing is used when the chosen library supports it.
- Encryption is used when server and library support it.
- Range reads are required for preview and inspection.
- Share listing is desirable, manual share entry is mandatory.

Discovery:

1. Manual hostname or IP address always works.
2. mDNS discovery is evaluated later.
3. WS-Discovery is evaluated later.
4. Discovery results are suggestions, not trust decisions.

## SMB library evaluation

This project is GPL-3.0. GPL libraries may be compatible, but each
dependency still needs a written licence check before use.

Evaluate every candidate for:

- Licence and exact version.
- SMB2/3 dialect support.
- NTLM, signing, and encryption support.
- Range-read performance.
- ARM64 build support.
- Maintenance status.
- Static or dynamic linking impact.
- Source availability for shipped builds.

Notes:

- Samba `libsmbclient` is GPL-licensed. Compatibility with this
  GPL-3.0 project must be verified for the exact version and linking
  method before use. Do not assume it.
- A permissive SMB library is also acceptable if it meets the
  technical criteria.
- No library is chosen in this scaffold.

## AFP, designed-for only

- AFP is not implemented in the consolidated build unless Kramer
  separately says include it.
- Target would be AFP 3.x over TCP port 548.
- Modern macOS and NAS support must be re-checked before coding.
- AFP must fit the same `RemoteSource` interface as SMB.

Licence notes:

- Netatalk Client material is GPL-2.0 related. Compatibility with this
  GPL-3.0 project must be checked exactly, including whether the
  licence is GPL-2.0-only or GPL-2.0-or-later, before any use.
- `afpfs-ng` is historical. Maintenance, security, and licence status
  must be verified before considering it.
- Do not copy AFP code into this repository without that check.

## Future sources, designed-for only

Each candidate source needs a written decision, licence check, auth
design, and capability declaration before coding. All must fit
`RemoteSource`; none may leak source-specific types into preview,
inspection, import, or kit building.

Candidate sources:

1. Google Drive.
2. Dropbox.
3. OneDrive.
4. WebDAV.
5. SFTP.
6. HTTP index.
8. S3-compatible storage.

### Google Drive notes

- Sign-in: OAuth device flow or companion sign-in. The app never sees
  or stores the account password.
- API use: file listing and metadata for browse and search; file
  download with range requests for preview and inspection.
- Scope: least privilege first, read-only. Write scope only after a
  separate decision.
- Shared drives: list and browse when the account permits.
- Shortcuts: resolve to target metadata, or label unresolved.
- Google-native files: excluded from audio and MPC preview/import.
- Tokens: storage, refresh, expiry, and revoke designed before coding.
  No tokens in repo, fixtures, logs, crash reports, or screenshots.
- Quota and rate limits: map to common errors, back off, and tell the
  user plainly when to retry.
- Order against AFP: open decision. Both are after SMB core.

## Security rules

- No credential logging.
- No plain-text password storage.
- No SMB1 fallback.
- Clear warning for guest or unencrypted connections.
- SMB is LAN-first. Cloud sources use official sign-in and APIs only.
  Exposing the MPC itself to the public internet is out of scope.
- Account tokens get the same protection as passwords.
- Server identity changes should be surfaced to the user.

## Local storage, required

- Internal storage, SD card, USB/external drives, NVMe if
  fitted/present, behind the same `RemoteSource` interface.
- Read-only browse/search/preview/inspect by default; writes only
  via explicit import/copy destination or kit save.
- No delete/move/rename/overwrite-in-place in this build.
- Handle removal/unmount, permissions/read-only media, hidden and
  system folders, large folders, Unicode/long names, case clashes,
  and symlinks (no follow outside root, loops, broken links).
- Local source is not a network protocol and needs no credentials;
  do not expose raw filesystem paths to UI/preview/kit layers.
