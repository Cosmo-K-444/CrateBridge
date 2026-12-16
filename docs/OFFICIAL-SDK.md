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

- Use `mpc-sdk` first for launcher apps.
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

1. Full-screen takeover. Decided CrateBridge UI.
   Launcher starts CrateBridge, save-work warning is shown, MPC app
   service (`acvs`) is stopped or suspended by the documented
   route, then CrateBridge runs full-screen with screen and
   controls free. High risk, inside the consolidated build: must
   restore MPC cleanly on exit, crash, and hang through a
   supervisor or watchdog, must warn about unsaved work, and must
   never strand the user on a black screen.
2. Headless service plus web or companion UI.
   Superseded as the main UI. Secondary debug/admin web surface is
   decision needed from Kramer. Normal CrateBridge use is on the
   MPC touchscreen.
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

Full-screen takeover app, in the one consolidated build:

1. Launcher tile starts CrateBridge supervisor.
2. Save-work warning before takeover, with cancel back to MPC.
3. MPC app stopped or suspended only by the documented route.
4. CrateBridge full-screen UI on the MPC touchscreen: browsing,
   preview control, inspection, import queue, kit builder,
   settings, health, errors, credential entry.
5. Framework: LVGL, chosen. No planned fallback and no silent
   framework switch. If LVGL cannot work, report unknown or
   blocked with evidence.
   Licence, aarch64 static packaging, display backend, and input
   backend verified before UI coding.
6. Clean exit restores MPC. Crash or hang watchdog restores MPC.
   No stranded black screen.
7. Preview audio route proven on hardware with MPC stopped, with
   clean release before MPC restarts. If direct audio output is
   not clean, label it unknown with an honest fallback; do not
   claim preview works.
8. Import copies files to local MPC storage for normal MPC use
   after exit back to MPC.

Not the CrateBridge UI:

- Web or companion UI as main UI. Secondary debug/admin web surface is decision needed from Kramer.
- Plugin touchscreen UI.

## Unknowns to verify before coding

- Exact current `launcher.json` schema in the SDK at build time.
- Documented MPC stop or suspend route, save-work warning surface,
  and restore behaviour after exit, crash, hang, and power loss.
- Display resolution, framebuffer or DRM/KMS route, evdev touch,
  rotation, refresh, and display recovery.
- Pads, buttons, and encoder mapping in takeover. Unknown until
  proven on hardware.
- Audio preview output route with MPC stopped, and clean release
  before MPC restarts.
- LVGL licence, aarch64 static packaging, display and input
  backends. If LVGL cannot work, report unknown or blocked with
  evidence; no silent framework switch.
- Credential storage mechanism suitable for same-rights execution.
