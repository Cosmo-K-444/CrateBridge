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

1. Full-screen takeover. Decided CrateBridge UI.
   Launcher starts CrateBridge, save-work warning is shown, MPC app
   service (`acvs`) is stopped or suspended by the documented
   route, then CrateBridge runs full-screen with screen and
   controls free. High risk, inside the consolidated build: must
   restore MPC cleanly on exit, crash, and hang through a
   supervisor or watchdog, must warn about unsaved work, and must
   never strand the user on a black screen.
2. Headless service plus web or companion UI.
   Superseded as the main UI. Secondary debug is built-in SSH.
   Normal CrateBridge use is on the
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
5. Framework: LVGL.
   LVGL Linux DRM/evdev design. No separate proof phase.
   No silent framework switch. If the DRM/KMS route
   fails, report error evidence for Kramer's decision.
6. Clean exit restores MPC. Crash or hang watchdog restores MPC.
   No stranded black screen.
7. Preview audio is direct ALSA output with runtime card
   enumeration, candidate `hw:CARD=Audio,DEV=0`, device query,
   resample, and clean ALSA close before MPC restore.
8. Import copies files to local MPC storage for normal MPC use
   after exit back to MPC.

Not the CrateBridge UI:

- Web or companion UI as main UI. Secondary debug is built-in SSH.
- Plugin touchscreen UI.

## Decision-needed items

- Pads, buttons, and encoder mapping in takeover.
- Preview warp setting sources.
- Expansion export scope.

Muse researches each item and recommends to Kramer first. Kramer
decides. Gemini implements the decided design and parse-checks it.

## Decided design

Kramer decided this design. Muse researches design choices and
recommends to Kramer first. Kramer decides. Gemini implements the
decided design and parse-checks it. Gemini does not choose a design
route. A design choice not decided by Kramer is marked decision
needed from Kramer.

Implementation order decided by Kramer: start with items 1-7, then
items 8-9. Item 10 from the earlier list is included into item 3, so
all sources are in item 3 together.

1. Launcher, full-screen takeover app, and packaging.
2. `RemoteSource` core.
3. All sources together: local storage, SMB, AFP, Google Drive,
   Dropbox, and OneDrive.
4. Audio preview and cache.
5. MPC file inspection.
6. Import and copy.
7. Full-screen takeover UI.
8. Kit builder.
9. Tests, docs, and packaging.

Stack decided by Kramer:

- C++17 native app.
- CMake.
- LVGL.
- libcurl for HTTP and cloud sources.
- Native C libraries behind `RemoteSource`.
- SMB library: `libsmb2` behind `RemoteSource`.

Sources and credentials:

- Every source is read-only.
- No delete, move, rename, or overwrite-in-place.
- Explicit copy/import to a chosen local destination is included.
- Saved secrets go in a libsodium encrypted vault.
- Kramer unlocks the vault with PIN or passphrase.
- Kramer can key in PIN or passphrase once and choose
  "don't ask again", so later starts auto-unlock saved secrets.
- Kramer can turn "don't ask again" off.
- No plain-text secrets.
- No secrets in logs, repository, fixtures, or screenshots.
- Saved profiles show source, host or account label, and username,
  never password or token.

Audio preview:

- Direct ALSA output from CrateBridge.
- Enumerate ALSA cards at runtime.
- Prefer the MPC audio card, candidate `hw:CARD=Audio,DEV=0`.
- Query rate, format, channels, and period from the device.
- Use `S32_LE` and the other formats the device reports.
- Decode to stereo float, resample to the device rate, then convert
  to the device format.
- Play, stop, seek, loop, waveform peaks, and network buffering stay
  inside CrateBridge.
- Close ALSA before MPC restore on exit, crash, hang, and watchdog
  restore.
- The consolidated hardware test checks the exact MPC One G2 result:
  preview sound, volume behaviour, exit restore, and MPC sound after
  restore.

Display and touch:

1. LVGL Linux DRM/evdev design. No separate proof phase.
2. Enumerate `/dev/dri/card*` and `/dev/input/event*` at runtime.
3. Read panel mode from DRM: width, height, refresh, connector,
   and plane.
4. Software rendering. No GPU or EGL dependency.
5. Double buffering and page flip where DRM allows it.
6. Read touch through evdev, with calibration and axis handling
   matching the MPC touchscreen.
7. Restore MPC cleanly on exit, crash, hang, and watchdog restore.
   No stranded black screen.
8. The consolidated hardware test checks touch accuracy, scroll,
   keyboard entry, exit restore, and MPC screen after restore.
9. If the DRM/KMS route fails on the exact unit, report error
   evidence for Kramer's decision. No silent framework switch.

Debug:

- Main UI is the LVGL full-screen takeover UI.
- Secondary debug is built-in SSH.
- SSH debug is key-only safe.
- No password-auth assumption.
- No credentials or tokens in logs or repository.

AFP design, decided by Kramer:

- Treat Netatalk Client as GPL-2.0.
- Do not link Netatalk Client code into the GPL-3.0 CrateBridge
  binary. Do not copy Netatalk Client code into CrateBridge source.
- AFP runs in a separate helper process using Netatalk Client.
- CrateBridge talks to the AFP helper through defined local IPC.
  The helper sits behind `RemoteSource`, with the same browse,
  search, preview, MPC inspection, import/cache, and kit-builder
  flow as every other source.
- Package ships GPL-2.0 licence notices for the helper and the
  corresponding source offer/source for the helper.
- Gemini must not decide the licence, guess or-later status,
  switch AFP library, or drop AFP.
- If the helper route cannot build or run, Gemini reports error
  evidence for Kramer's decision.

Preview warp, decided by Kramer:

- Preview engine warps BPM and pitch to match current MPC
  settings.
- BPM warp has its own on/off toggle. Pitch warp has its own
  on/off toggle. The toggles are separate.
- Warp style is the Ableton-style Complex Pro job: polyphonic
  time-stretch and pitch shift with transient preservation.
  No Ableton code and no zplane elastique code. UI label is
  "Warp", not "Complex Pro".
- Warp engines included: Rubber Band R3 and Signalsmith Stretch.
  UI has an engine choice option. Default engine is Rubber Band
  R3. SoundTouch is not included.
- BPM warp on: time-stretch from original BPM to target BPM,
  pitch preserved unless pitch warp is also on.
- Pitch warp on: pitch-shift from original key/root to target
  key/root, tempo preserved unless BPM warp is also on.
- Both on: one warp process with time ratio and pitch shift
  together, no double processing.
- Preview shows original BPM/key, target BPM/key, stretch ratio,
  semitone shift, and source/confidence of BPM/key values.
- Manual override for original BPM, original key/root, target
  BPM, and target key/root.

Preview warp setting sources: decision needed from Kramer.
Muse recommendation only, not decided:

- Target BPM/key: read the saved current MPC project `.xpj`
  after the save-first warning; manual entry fallback in
  CrateBridge, remembering last values.
- Sample original BPM/key: file metadata first, filename second,
  detection third with confidence shown, manual override always.
- Low-confidence sample: warp stays off for that sample until
  Kramer sets original BPM/key. No silent wrong warp.
- Gemini must not guess the setting-source route.
