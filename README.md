# CrateBridge

Userspace sample-library client for standalone MPC running overlay-first alongside `acvs`.

## Goal

- Let a standalone MPC unit browse sound-file sources as a client without kernel-level network mounts.
- Core sources: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB2/3 (`libsmb2`, no SMB1), and AFP via a separate GPL-2.0 helper process over a Unix domain socket. Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to a later expansion stage.
- Preview audio files in real time from inside the overlay UI.
- Inspect MPC file types, build standalone `.xpm` drum kits with sample folders, and copy/import selected files to local MPC storage without mutating sources.
- Support Network Save, Save As, and New Folder (with overwrite; no delete, rename, or move).
- Keep browse, preview, inspection, import, and kit building behind the common `RemoteSource` abstraction.

## Why this exists

- MPC OS 3.11 Network SMB File Share is server-side only: it shares MPC drives so a computer can browse them, rather than letting the MPC browse external shares.
- CrateBridge uses a hybrid Launcher plus an opt-in startup add-in (OpenMPC Addin Restore style) so it runs alongside `acvs` without stopping MPC or losing unsaved work, adds a **Network** option beside **Internal** and **External** in stock MPC Save/Load, and leaves root `autorun.sh` free for other mods.
- Standalone takeover remains available strictly as a guarded fallback when `CB_ALLOW_STANDALONE_FALLBACK=1` is set and the overlay add-in guard is inactive.

## Current features

- **4 chained `.so` add-ins (`90-mpc-addins.conf`):** `cb_restore.so` (cold-boot auto-restore), `libcratebridge_vfs.so` (VFS interception for Network Save/Load), `libcratebridge_dispswap.so` (overlay display/input swap and `shim.ready` handshake), and `libcratebridge_audio.so` (overlay audio mixer hook).
- **Real-time overlay audio preview:** `libcratebridge_audio.so` mixes CrateBridge preview audio into the live MPC output stream via the lock-free shared-memory ring buffer at `/run/cratebridge-page/audio.shm`.
- **Network VFS and Favorites:** Network Save, Save As, and New Folder support alongside a read-only Favorites view featuring `#`-prefixed virtual tag folders.
- **Warp and decoupled Key switch:** `Warp OFF` disables `Key`; `Warp ON` + `Key OFF` preserves original key; `Warp ON` + `Key ON` transposes to C.
- **Plain searchable tags and multi-MPC sync:** User-defined tags (no starter presets) with a left-panel Tags view, `#` row button, right-of-grid tag display, and `.cratebridge-tags.json` sync across SMB shares, writable USB/SD drives, and internal user storage.
- **3-tab Web Companion (`:8765`):** Browser-based companion page organized into **Mounts**, **Tags**, and **System** tabs alongside the on-device LVGL UI.
- **Encrypted credential vault:** Credentials are stored in a `libsodium`-encrypted vault.

## Licence

- CrateBridge is licensed under GPL-3.0. See [LICENSE](LICENSE).
- Dependency licence notices are included in packaging.
- SMB2/3 uses `libsmb2` behind `RemoteSource`.
- AFP uses `Netatalk/netatalk-client` (GPL-2.0) in a separate helper process calling `libafpsl` / `libafpclient` over a Unix domain socket.
