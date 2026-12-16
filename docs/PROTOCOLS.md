# Protocols and sources

Every browsing source is included in the consolidated build: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage. Filename stays `PROTOCOLS.md` for link stability.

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
2. mDNS discovery is included.
3. WS-Discovery is included.
4. If a discovery method is blocked on the MPC platform, report proven/documented/unknown/blocked evidence; manual entry still works and no browsing source is dropped.
5. Discovery results are suggestions, not trust decisions.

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

## AFP, required

- AFP is implemented in the consolidated build.
- Target AFP 3.x over TCP port 548, with guest/password authentication where offered and clear identity/security warnings.
- Modern macOS and NAS support is verified and reported as proven, documented, unknown, or blocked.
- AFP fits the same `RemoteSource` interface as every other source: list, stat, search, range-read, download, auth state, capabilities.

Licence notes:

- Netatalk Client material is GPL-2.0 related. Compatibility with this
  GPL-3.0 project must be checked exactly, including whether the
  licence is GPL-2.0-only or GPL-2.0-or-later, before any use.
- `afpfs-ng` is historical. Maintenance, security, and licence status
  must be verified before considering it.
- Do not copy AFP code into this repository without that check.

## Account and network sources, required

Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage are implemented in the consolidated build. Each needs licence/API evidence, safe auth, capability declaration, pagination, quota/rate-limit handling, offline/error states, and tests. All fit `RemoteSource`; none leaks source-specific types into preview, inspection, import, cache, or kit building.

Source auth and behaviour:

1. Google Drive, Dropbox, OneDrive: OAuth/device-code/companion sign-in, read-only scope first, token refresh/revoke, shared drives/folders/team spaces, shortcuts/links, provider search and range download where API permits.
2. WebDAV: HTTPS preferred, guest/basic/digest or provider token where supported, PROPFIND pagination/depth limits, range reads, clear insecure-HTTP warning.
3. SFTP: password and key authentication, host-key verification/change warning, private keys never logged or committed, range reads and resumable download where safe.
4. HTTP index: HTTP/HTTPS directory indexes and direct file URLs, guest/basic auth where offered, redirect/range/content-type handling, no assumption that every index is searchable.
5. S3-compatible storage: endpoint/region/bucket/prefix profiles, access-key or temporary/session credentials stored safely, signed range reads, pagination, shared/public buckets only with clear warning.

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
- Included in the same consolidated build as AFP and every other source.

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

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested first. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
