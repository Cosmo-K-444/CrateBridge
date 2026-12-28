# CrateBridge One-Time Opt-In Startup Add-In Boundary

> **STATUS: VERIFIED ON HARDWARE (MPC OS 3.11.0, commit `6524eb3`).**
> Cold-boot auto-restore via OpenMPC Addin Restore (1.3.0) and the
> `cb_restore.so` `LD_PRELOAD` constructor has been tested live on hardware
> with a single `acvs` restart and no restart loop.

## Contract

1. **Leaves root `autorun.sh` free** for other mods and boot selectors.
2. Runs CrateBridge alongside `acvs` so opening CrateBridge does not stop
   MPC or lose unsaved work.
3. Exposes the 3rd **Network** option beside **Internal** and **External** in
   stock MPC Save/Load dialogs (with Load and Save including overwrite;
   explicitly no delete, rename, or move).
4. Sets `/tmp/cratebridge-addin.active` while active so `run.sh` launches
   CrateBridge in overlay mode instead of stopping `acvs`.
5. If the user skips installing this add-in, `Launchers/CrateBridge/run.sh`
   still works standalone by stopping `acvs` (Launcher tap = save-first
   commitment, no fake pre-takeover Cancel popup).

## Verified Cold-Boot Auto-Restore (MPC OS 3.11.0)

- **Filesystem constraints:** `/` is read-only `dm-verity` (`ext4 ro`),
  `/etc` is a read-only overlay, and `/run/systemd/system/` is `tmpfs`
  (wiped on every reboot). Neither `/` nor `/etc` nor root `autorun.sh` is
  modified.
- **Install / uninstall:** When `/data/mpc-addins` exists and is writable,
  `install-addin.sh` installs `cb_restore.so` to
  `/data/mpc-addins/cratebridge/cb_restore.so` (mode `755`) and removes any
  legacy `boot.sh`. `uninstall-addin.sh` removes
  `/data/mpc-addins/cratebridge` alongside
  `/storage/MPC Documents/Devices/CrateBridge Restore`.
- **Discovery on cold boot:** OpenMPC Addin Restore (1.3.0) runs
  automatically on cold boot, discovers `cb_restore.so`, and writes
  `/run/systemd/system/acvs.service.d/90-mpc-addins.conf` with
  `LD_PRELOAD=/data/mpc-addins/cratebridge/cb_restore.so`.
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
- **Alphabetical drop-in replacement:** Because `cratebridge.conf` sorts
  alphabetically after `90-mpc-addins.conf`, the restarted `MPC` process
  replaces `cb_restore.so` with `libcratebridge_vfs.so` and runs with
  `CRATEBRIDGE_DBUS_DRIVE=1`, `CRATEBRIDGE_VFS_ROOT=/media/CrateBridge`, and
  `CRATEBRIDGE_ALLOW_SAVE=1`.
- **Device Script note:** Plain SHA-256 `checksum=` entries in unsigned Lua
  Device Scripts (`cb_restore.ini` / `cb_restore.lua`) are skipped by
  MPC OS 3.11.0 (Akai requires its own private checksum), so auto-restore
  does not rely on Device Script execution.
