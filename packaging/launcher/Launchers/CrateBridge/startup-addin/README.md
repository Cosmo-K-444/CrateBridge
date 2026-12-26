# CrateBridge One-Time Opt-In Startup Add-In Boundary

> **STATUS: MODEL / BOUNDARY SCAFFOLD.**
> This directory defines the clean OpenMPC v3.0-style opt-in startup add-in
> interface without copying any decompiled code, kernel/rootfs details, or
> DFOS code. Exact MPC OS 3.11 hook wiring must be verified on real hardware
> before enabling automatic installation.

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
