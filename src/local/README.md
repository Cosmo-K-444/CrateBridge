# src/local

Local storage backend behind `RemoteSource`.

- Drives: MPC internal storage, SD card, USB/external drives,
  NVMe if fitted/present.
- Same browse/search/preview/inspect/import/cache/kit flow as SMB.
- Read-only browsing/preview. Writes only as new files through
  explicit import/copy destination or kit save.
- No delete, move, rename, or overwrite-in-place in this build.
- Handle drive removal/unmount, permissions/read-only media,
  hidden/system folders, large folders, Unicode/long names,
  case clashes, and symlinks safely (no follow outside root,
  loops, broken links, `..` escape stopped by an error).
- Opaque source nodes only; raw filesystem paths do not leak to
  UI, preview, inspection, import, cache, or kit builder.
