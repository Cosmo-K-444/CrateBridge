# src/platform

Launcher, overlay integration, daemon lifecycle, watchdog, display/input and
audio backends, Web Companion, and guarded standalone takeover fallback.

- **Overlay-first platform:** Runs alongside `acvs` using the 4 chained `.so`
  add-ins in `/run/systemd/system/acvs.service.d/90-mpc-addins.conf`
  (`cb_restore.so`, `libcratebridge_vfs.so`, `libcratebridge_dispswap.so`,
  `libcratebridge_audio.so`).
- **Overlay guard and handshake:** `run.sh` checks `dispswap_guard_active()`
  and `/run/cratebridge-page/shim.ready` so it launches in overlay mode
  instead of stopping `acvs`. Standalone takeover is gated behind
  `CB_ALLOW_STANDALONE_FALLBACK=1` when the guard is inactive; clean exit,
  crash, and hang restore MPC cleanly with no black screen.
- **Audio backends:** In overlay mode, preview audio is mixed into the live
  MPC output via `libcratebridge_audio.so` and the lock-free SPSC ring buffer
  at `/run/cratebridge-page/audio.shm`. Standalone fallback uses direct ALSA
  output with runtime card enumeration and clean ALSA close before restoring
  MPC.
- **Local storage discovery:** Reports internal, SD, USB/external, and NVMe
  (if fitted/present) drives with present/absent/read-only/unmounted state,
  free space, and safe path canonicalisation.
- **Web Companion (`:8765`):** Serves the 3-tab companion interface
  (**Mounts**, **Tags**, **System**) and manages the `libsodium`-encrypted
  credential vault.

See [Official SDK](../../docs/OFFICIAL-SDK.md) and
[Architecture](../../docs/ARCHITECTURE.md).

## Source abstraction

- Core sources (local storage, SMB2/3 via `libsmb2`, and AFP via the separate
  GPL-2.0 helper process over a Unix domain socket) implement `RemoteSource`
  behind one platform interface.
- Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to a
  later expansion stage.
- Tokens, passwords, keys, and client secrets never enter the repository,
  fixtures, logs, crash reports, screenshots, or commit messages.
