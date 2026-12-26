# Official inMusic SDK notes

Source checked for planning: inMusic Software GitHub organisation,
`mpc-sdk` repository, SDK 1.0 describing MPC 3.11, commit
`980ef41d3d19547b367a73c7c39dd8f3e40522c0`, pushed 15 Dec 2026.

These notes summarise public SDK material for CrateBridge planning.
They are not a substitute for reading the SDK before coding.
Re-check the current SDK before the consolidated build, because
Launchers are a beta enhancement and details may change.

## Repository map

Organisation: <https://github.com/inmusic-software>

Relevant repositories:

1. `mpc-sdk` — main MPC SDK material for MPC 3.11, including
   Launchers and app-building guidance.
   <https://github.com/inmusic-software/mpc-sdk>
2. `mpc-plugin-builder-sdk` — building MPC plugins, as opposed to
   launcher apps.
   <https://github.com/inmusic-software/mpc-plugin-builder-sdk>
3. `mpc-remote-screen` — Remote Screen viewer material.
   <https://github.com/inmusic-software/mpc-remote-screen>
4. `mpc-remote-screen-sdk` — Remote Screen SDK material.
   <https://github.com/inmusic-software/mpc-remote-screen-sdk>
5. `mpc-virtual-monitor` — virtual monitor material.
   <https://github.com/inmusic-software/mpc-virtual-monitor>
6. `edisksd` — disk daemon material for embedded Linux.
   <https://github.com/inmusic-software/edisksd>
7. `az0x-open-source` — open-source component archive.
   <https://github.com/inmusic-software/az0x-open-source>

Planning rule:

- Use `mpc-sdk` for launcher apps.
- Use `mpc-plugin-builder-sdk` only for the plugin route.
- Do not mix plugin assumptions into launcher design, or launcher
  assumptions into plugin design.

## Launchers in MPC 3.11

Launchers are a beta enhancement in MPC 3.11 and later.

User setup:

1. Enable Enhancements must be on.
2. Launchers is ticked by default once Enhancements are enabled.
3. Launcher folders live in a `Launchers` folder on internal storage
   or an attached drive.
4. Launchers appear on extra pages in the mode menu.
5. The mode menu rescans launchers each time it opens.
6. Adding or changing a launcher does not need a restart.

Launcher folder format:

```text
Launchers/
  CrateBridge/
    launcher.json
    button.png        (70x70 icon; launcher works without it)
    run.sh            (example entry script)
    ... app files ...
```

`launcher.json` fields:

- `name` — display name shown in the mode menu.
- `file` — entry script or executable, for a single build.
- Or `file32` and `file64` — separate entries per architecture.
- `button.png` is only the launcher icon and should be 70x70 pixels; the launcher works without it.

Entry point guidance:

- A POSIX `sh` entry script is recommended.
- The script can start the real program and handle logging.
- Keep the entry script small and predictable.

## How a launcher runs

- The launcher runs as a script or executable in its own systemd unit.
- It runs with the same rights as the MPC app, effectively root.
- It has an independent lifetime from the MPC app.
- Current working directory is the launcher folder.
- `AZ0X_SCRIPT_SRCDIR` is set to the launcher source directory.
- `PATH` is the standard system path.
- `HOME` and `USER` are unset. Do not rely on them.
- Do not rely on shell profile files, aliases, or login environment.

Security consequence:

- Same-rights execution is powerful and risky.
- CrateBridge must treat its own code, config, credentials, and logs
  as sensitive.
- Never download and run untrusted code from a share or account source.
- Browsed files are data, never programs to execute.

## Screen, input, and progress limits

While the MPC app is running, a launcher gets:

- No window.
- No screen drawing.
- No touch or hardware-control input.
- No progress display.
- No way to draw over the MPC interface.

So a launcher by itself is a headless start button.
It cannot show the CrateBridge browser on the MPC screen while MPC
keeps running.

Workable UI routes:

1. Hybrid Launcher + one-time opt-in startup add-in (decided route).
   OpenMPC v3.0 style startup add-in lets CrateBridge run alongside
   `acvs`, open without stopping MPC or losing unsaved work, hook
   stock MPC Save/Load to add a 3rd **Network** option beside
   **Internal** and **External**, and leave root `autorun.sh` free for
   other mods. If the user skips the add-in, the Launcher runs
   standalone by stopping `acvs` (Launcher tap = save-first
   commitment, **no fake pre-takeover Cancel popup**), with a
   supervisor/watchdog restoring MPC cleanly on exit, crash, and hang.
2. Local web UI / companion page.
   **Allowed** (guard removed 26 Dec 2026) for configuring mounts and
   credentials alongside the on-device LVGL UI. Secondary debug remains
   built-in key-only SSH.
3. Log or file signalling.
   Launcher does a fixed job and writes status to a log or status file.
   Useful for diagnostics and restore status. Weak for browsing.
4. Plugin route.
   Superseded. No plugin touchscreen UI for CrateBridge.

## Silent failure rules

Launcher failure is quiet:

- If the program starts and then crashes, MPC shows no message.
- If it exits immediately, MPC shows no message.
- Starting a launcher more than once is possible.
- A read-only drive can prevent writing logs beside the launcher.

Design rules for CrateBridge:

1. Entry script logs start, version, arguments, and exit status to a
   file before doing real work.
2. If the launcher folder is read-only, fall back to another writable
   local location, then to no-log mode without crashing.
3. Single-instance guard: second start must detect the running
   takeover app and do nothing harmful. It must not stop MPC twice
   or strand MPC stopped.
4. Health check: takeover UI and status file must show version,
   start time, source state, last error, and last restore result.
5. Exit path: visible on-screen exit restores MPC. Supervisor or
   watchdog restores MPC after crash or hang. Restore idempotent.
6. Logs must never contain passwords or account tokens.

## CrateBridge route: decided

Hybrid Launcher + one-time opt-in startup add-in (see
[Decisions](DECISIONS.md#d6-ui-shell-route--hybrid-launcher--one-time-startup-add-in)):

1. Launcher tile (`Launchers/CrateBridge/`) opens CrateBridge;
   one-time opt-in startup add-in (OpenMPC v3.0 style) runs alongside
   `acvs`, leaves root `autorun.sh` free, and hooks stock MPC
   Save/Load to add a 3rd **Network** option beside **Internal** and
   **External**.
2. Standalone fallback (if add-in skipped): Launcher tap is the
   save-first commitment (**no fake pre-takeover Cancel popup**);
   `acvs` stops cleanly and is restored on exit, crash, or watchdog
   timeout with no stranded black screen.
3. CrateBridge LVGL UI on the MPC touchscreen handles browsing,
   preview/Warp, inspection, import queue, kit builder, settings,
   health, errors, and credential entry.
4. Standalone takeover uses LVGL Linux DRM/evdev (no separate proof
   phase, no silent framework switch).
5. Preview audio is direct ALSA output with runtime card enumeration,
   candidate `hw:CARD=Audio,DEV=0`, device query, resample, and clean
   ALSA close before MPC restore.
6. Local web UI / companion page is allowed for configuring mounts and
   credentials alongside the on-device UI. Secondary debug is built-in
   key-only SSH. No plugin touchscreen UI.
7. Target MPC cross-compile sysroot and `file32` / `file64` arch in
   `launcher.json` are pinned and verified after proving the
   consolidated build on host Linux first.

## Decision-needed items

The baseline control map, Preview Warp setting sources, and Expansion
export scope were closed on 26 Dec 2026. See
[Decisions](DECISIONS.md) for the single source of truth covering all
locked-in design decisions.
