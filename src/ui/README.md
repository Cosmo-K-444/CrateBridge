# src/ui

Overlay-first LVGL UI for the MPC touchscreen, running alongside `acvs` via
`libcratebridge_dispswap.so` and `/run/cratebridge-page/shim.ready`.

- **Overlay-first:** Renders directly into the live MPC session without
  stopping `acvs` or losing unsaved work. Standalone full-screen DRM/evdev
  takeover remains available only as a guarded fallback
  (`CB_ALLOW_STANDALONE_FALLBACK=1`).
- **Inputs:** Touch is the primary input, paired with on-device MPC hardware
  navigation and preview controls.
- **Companion UI:** The on-device LVGL UI is primary; the 3-tab Web Companion
  (**Mounts**, **Tags**, **System**) at port `8765` provides browser-based
  configuration, tag management, and diagnostics. Key-only SSH remains
  secondary debug.
- **Library views:** Supports browsing local storage (internal, SD,
  USB/external drives, NVMe if fitted/present), SMB2/3, and AFP behind
  `RemoteSource`, plus a read-only Favorites view with `#`-prefixed virtual
  tag folders.
- **Tags and audio controls:** Plain user-defined searchable tags (left-panel
  Tags view, `#` row button, right-of-grid tag display, no starter presets)
  synced via `.cratebridge-tags.json`, plus Warp with a decoupled Key switch
  (`Warp OFF` disables Key, `Warp ON` + `Key OFF` keeps original key,
  `Warp ON` + `Key ON` transposes to C).
- **Safe file actions:** Explicit copy/import to chosen local destinations
  without mutating sources; Network mounts support Load, Save (with overwrite),
  Save As, and New Folder (no delete, rename, or move).

See [Architecture](../../docs/ARCHITECTURE.md),
[UX](../../docs/UX.md), and [Decisions](../../docs/DECISIONS.md).

## Source abstraction

- Core sources implement `RemoteSource` (list, stat, search, range-read,
  download, auth state, and capabilities) so browse, preview, MPC inspection,
  import/cache, and kit building share one UI flow.
- Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to a
  later expansion stage.
- Tokens, passwords, keys, and client secrets never enter the repository,
  fixtures, logs, crash reports, screenshots, or commit messages.
- Quota, rate limits, pagination, offline state, expired auth, permission
  denial, server sleep, and partial/range-read failures map to plain
  retryable errors.
