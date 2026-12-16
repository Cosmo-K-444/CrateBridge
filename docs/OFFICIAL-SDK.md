# Official inMusic SDK notes

Source checked for planning: inMusic Software GitHub organisation,
`mpc-sdk` repository, SDK 1.0 describing MPC 3.11, commit
`980ef41d3d19547b367a73c7c39dd8f3e40522c0`, pushed 15 Dec 2026.

These notes summarise public SDK material for CrateBridge planning.
They are not a substitute for reading the SDK before coding.
Re-check the current SDK before each implementation phase, because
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
    button.png        (optional, 70x70)
    run.sh            (example entry script)
    ... app files ...
```

`launcher.json` fields:

- `name` — display name shown in the mode menu.
- `file` — entry script or executable, for a single build.
- Or `file32` and `file64` — separate entries per architecture.
- `button.png` is optional and should be 70x70 pixels.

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

1. Headless service plus web or companion UI.
   Launcher starts the service. User browses, previews, and imports
   from a phone, tablet, or computer browser on the local network.
   MPC screen stays in normal MPC use.
2. Log or file signalling.
   Launcher does a fixed job and writes status to a log or status file.
   Useful for sync jobs and diagnostics. Weak for browsing.
3. Full-screen takeover.
   Stop the MPC app service (`acvs`), then run a full-screen program
   with screen and controls free. High risk: must restore MPC cleanly,
   must warn about unsaved work, and must prove recovery after crash,
   power loss, and user exit. Later spike only.
4. Plugin route.
   App-like plugin with touchscreen UI inside MPC, built with the
   plugin SDK. Different packaging, limits, and review needs.
   Evaluate separately for on-device browsing.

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
   service and either do nothing, report through the web UI, or stop
   and restart cleanly. Decide and test the behaviour.
4. Health check: web UI or status file must show service version,
   start time, source state, and last error.
5. Stop path: user must have a clear way to stop the service.
6. Logs must never contain passwords or account tokens.

## CrateBridge route recommendation

Recommended first route:

1. Launcher starts a headless CrateBridge service.
2. Service serves a local web UI for browsing, preview control,
   inspection, import queue, settings, and credential entry.
3. Preview audio route is proven separately on hardware. If direct
   audio output from the service is not clean, preview falls back to
   cache download plus local handoff where available.
4. Import copies files to local MPC storage for normal MPC use.

Evaluate in parallel, as a spike only:

- App-like plugin for on-device touchscreen browsing and preview.
- Plugin limits for network, files, helper programs, audio, and
  background work decide whether it can replace or complement the
  web UI.

Later spike only, not first release:

- Full-screen takeover after stopping the MPC app service.
- Entry gate: save-work warning, clean exit, crash recovery, and
  MPC restore proven on hardware before any user-facing build.

## Unknowns to verify before coding

- Exact current `launcher.json` schema in the SDK at build time.
- Whether service audio output can coexist cleanly with MPC playback.
- Best local address discovery for the web UI on user networks.
- Credential storage mechanism suitable for same-rights execution.
- Plugin route limits for network, storage, and preview audio.
- Full-screen takeover restore behaviour. Unknown until spiked.
