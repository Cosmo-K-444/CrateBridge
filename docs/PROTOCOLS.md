# Protocols and sources

Core browsing sources in the consolidated build: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB2/3 (`libsmb2`, no SMB1), and AFP (`Netatalk/netatalk-client` GPL-2.0 helper). Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to an expansion stage. Filename stays `PROTOCOLS.md` for link stability.

## SMB, required

- SMB2 and SMB3 are required.
- SMB1 is refused by design.
- NTLM authentication is required.
- Guest access is allowed only when the server offers it.
- Signing and encryption are required behaviour with `libsmb2`.
- Range reads are required for preview and inspection.
- Share listing and manual share entry are required behaviour.
- Load and Save (with overwrite) supported; explicitly no delete, no rename, and no move for now.

Discovery:

1. Manual hostname or IP address always works.
2. mDNS discovery is included.
3. WS-Discovery is included.
4. If a discovery method errors on the MPC platform, report error evidence for Kramer's decision; manual entry still works and no browsing source is dropped.
5. Discovery results are suggestions, not trust decisions.

## SMB library

- SMB library is `libsmb2` behind `RemoteSource`, decided by Kramer.
- Guest and password login are required behaviour.
- Share and folder listing, stat, range reads, download, and Load/Save
  (with overwrite; no rename or move) are required behaviour.
- Signing and encryption are required behaviour.
- SMB1-only servers get a clear refusal message.
- Dependency licence notices are included in packaging.

## AFP, required

- AFP is implemented in the consolidated build.
- Target AFP 3.x over TCP port 548, with guest/password authentication where offered and clear identity/security warnings.
- Modern macOS and NAS AFP behaviour is reported in the
  consolidated hardware test results.
- AFP fits the same `RemoteSource` interface as every other source: list, stat, search, range-read, download, Load/Save (with overwrite; no rename or move), auth state, capabilities.

Licence and helper design (full rules in [Decisions](DECISIONS.md#d8-afp-included--pinned-upstream-and-ipc)):

- Upstream: **`Netatalk/netatalk-client`** (GPL-2.0).
- Separate helper process calling the **`libafpsl` / `libafpclient`**
  C API directly (no linking or copying into the GPL-3.0 CrateBridge
  binary).
- IPC: **Unix domain socket** with length-prefixed JSON control
  messages and raw binary data streaming for reads/writes.
- Package ships GPL-2.0 licence notices and corresponding source/offer
  for the helper.

## Cloud OAuth sources (deferred)

Google Drive, Dropbox, and OneDrive (plus OAuth/device-code sign-in)
are **deferred to an expansion stage** and out of scope for the
current consolidated build. See
[Decisions](DECISIONS.md#d11-cloud-oauth-sources-deferred).

## Security rules

- No credential logging.
- No plain-text password storage.
- No SMB1 support.
- Clear warning for guest or unencrypted connections.
- SMB and AFP are LAN sources. Exposing the MPC itself to the public
  internet is out of scope. (Cloud OAuth sources are deferred.)
- Account tokens get the same protection as passwords.
- Server identity changes should be surfaced to the user.

## Local storage, required

- Internal storage, SD card, USB/external drives, NVMe if
  fitted/present, behind the same `RemoteSource` interface.
- Browsing/search/preview/inspect do not mutate sources; writes occur
  only as new files via explicit Copy/Import destination, kit save
  (standalone `.xpm` + sample folder), or Network Save (with overwrite).
- No delete, rename, or move in this build.
- Handle removal/unmount, permissions/read-only media, hidden and
  system folders, large folders, Unicode/long names, case clashes,
  and symlinks (no follow outside root, loops, broken links).
- Local source is not a network protocol and needs no credentials;
  do not expose raw filesystem paths to UI/preview/kit layers.

## Decided design

See [Decisions](DECISIONS.md) for the single source of truth covering
all locked-in design decisions (including the 26 Dec 2026 updates).
