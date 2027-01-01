# CrateBridge One-Time Opt-In Startup Add-In Boundary

> **STATUS: VERIFIED ON HARDWARE (MPC OS 3.11.0).**
> Cold-boot auto-restore via OpenMPC Addin Restore (1.3.0) and the
> 4-`.so` `LD_PRELOAD` chain in `90-mpc-addins.conf` has been tested live on
> hardware with a single `acvs` restart and no restart loop.

## Contract

1. **Leaves root `autorun.sh` free** for other mods and boot selectors.
2. Runs CrateBridge alongside `acvs` so opening CrateBridge does not stop
   MPC or lose unsaved work.
3. Exposes the 3rd **Network** option beside **Internal** and **External** in
   stock MPC Save/Load dialogs (Load, Save with overwrite, Save As, and New
   Folder; no delete, rename, or move).
4. Chains 4 separate `.so` add-ins via `LD_PRELOAD` in
   `/run/systemd/system/acvs.service.d/90-mpc-addins.conf`:
   - `cb_restore.so` (cold-boot auto-restore)
   - `libcratebridge_vfs.so` (Network VFS interception)
   - `libcratebridge_dispswap.so` (overlay display/input swap)
   - `libcratebridge_audio.so` (overlay audio preview mixing via `/run/cratebridge-page/audio.shm`)
5. Launcher overlay detection uses `dispswap_guard_active()` and the live
   `/run/cratebridge-page/shim.ready` handshake rather than a legacy active
   marker file. Standalone takeover is blocked by default unless
   `CB_ALLOW_STANDALONE_FALLBACK=1` is explicitly set while the guard is inactive.

## Cold-Boot Auto-Restore (MPC OS 3.11.0)

- **Filesystem constraints:** `/` is read-only `dm-verity` (`ext4 ro`),
  `/etc` is a read-only overlay, and `/run/systemd/system/` is `tmpfs`
  (wiped on every reboot). Neither `/` nor `/etc` nor root `autorun.sh` is
  modified.
- **Install / uninstall:** When `/data/mpc-addins` exists and is writable,
  `install-addin.sh` installs the add-in libraries into
  `/data/mpc-addins/cratebridge/` (mode `755`) and removes any legacy
  `boot.sh`. `uninstall-addin.sh` removes `/data/mpc-addins/cratebridge`
  alongside `/storage/MPC Documents/Devices/CrateBridge Restore`.
- **Discovery on cold boot:** OpenMPC Addin Restore (1.3.0) runs
  automatically on cold boot, discovers `cb_restore.so`, and writes
  `/run/systemd/system/acvs.service.d/90-mpc-addins.conf`.
- **Process guard:** Inside `cb_restore.so`, `__attribute__((constructor))`
  (`cb_restore_ctor`) checks `is_mpc_process()` (`/proc/self/exe` ends with
  `/MPC` or equals `MPC`, falling back to `/proc/self/comm`) so unrelated
  child processes return immediately with zero side effects.
- **Single-shot restore & handoff:** `cb_restore_check()` short-circuits
  immediately when `/tmp/cratebridge-boot-restarted` already exists. On the
  first boot pass it creates the marker, logs to `/tmp/cb-restore.log`, runs
  `install-addin.sh` to recreate systemd drop-ins/units (calling
  `unsetenv("LD_PRELOAD")` before `execvp` in child processes), runs
  `systemctl daemon-reload`, starts `cratebridge-daemon.service`, and
  triggers a single detached `systemctl restart acvs`.
- **Chained drop-in layout:** `90-mpc-addins.conf` loads all 4 `.so` libraries
  in order (`cb_restore.so`, `libcratebridge_vfs.so`,
  `libcratebridge_dispswap.so`, `libcratebridge_audio.so`), while
  `cratebridge.conf` supplies runtime environment variables
  (`CRATEBRIDGE_DBUS_DRIVE=1`, `CRATEBRIDGE_VFS_ROOT=/media/CrateBridge`, and
  `CRATEBRIDGE_ALLOW_SAVE=1`) without replacing the add-in chain.
- **Device Script auto-restore:** Installs OpenMPC's signed MIT
  `addin_restore.lua` (`checksum=dd21e94f...`, Copyright (c) 2026 sd88me —
  see `device-restore/NOTICE.openmpc-addin-restore.txt`), `addin_restore.ini`
  (copied from `.ini.txt` at install time to keep Chrome downloads happy), and
  `cb_restore.so` (installed as `addin_restore.so` exporting `addin_restore_check`)
  into `<content root>/MPC Documents/Devices/CrateBridge Restore/`, so cold boot
  restores without OpenMPC Addin Restore or `/etc` writes.
