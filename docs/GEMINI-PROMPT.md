# Gemini prompt

Saved copy of the starting prompt. This file is not a new
instruction to restart.

- If you are already following this prompt, do not re-read this
  file as a new task.
- Do not repeat the parse-check.
- Continue your current step.
- Parse-check happens once at the start, then wait for Kramer
  confirmation, then code.

---

I want you to build CrateBridge in one consolidated pass. No small phases. Small phases waste my time and tokens.

Repository: https://github.com/Cosmo-K-444/CrateBridge

Scope and order authority:
1. I decide what is included, excluded, or decision-needed.
2. I decide implementation order.
3. Do not decide included or excluded scope.
4. Do not decide implementation order.
5. Everything I listed is included.
6. A design choice I have not decided is decision needed from me.
7. Muse researches design choices and recommends to me first.
8. I decide. You implement the decided design and parse-check it.
9. You do not choose a design route.

Implementation order I decided: start with items 1-7, then items 8-9. Item 10 from the earlier list is included into item 3, so all sources are in item 3 together.

1. Launcher, full-screen takeover app, and packaging.
2. RemoteSource core.
3. All sources together: local storage, SMB, AFP, Google Drive, Dropbox, and OneDrive.
4. Audio preview and cache.
5. MPC file inspection.
6. Import and copy.
7. Full-screen takeover UI.
8. Kit builder.
9. Tests, docs, and packaging.

Decided design:
1. Stack: C++17 native app, CMake, LVGL, libcurl for HTTP and cloud sources, native C libraries behind RemoteSource.
2. SMB library: libsmb2 behind RemoteSource.
3. Every source is read-only. No delete, move, rename, or overwrite-in-place. Explicit copy/import to a chosen local destination is included and must not mutate the source.
4. Saved secrets go in a libsodium encrypted vault. I unlock the vault with PIN or passphrase. I can key in PIN or passphrase once and choose "don't ask again", so later starts auto-unlock saved secrets. I can turn "don't ask again" off. No plain-text secrets. No secrets in logs, repository, fixtures, or screenshots.
5. Audio preview: direct ALSA output from CrateBridge. Enumerate ALSA cards at runtime. Prefer the MPC audio card, candidate hw:CARD=Audio,DEV=0. Query rate, format, channels, and period from the device. Use S32_LE and the other formats the device reports. Decode to stereo float, resample to the device rate, then convert to the device format. Play, stop, seek, loop, waveform peaks, and network buffering stay inside CrateBridge. Close ALSA before MPC restore on exit, crash, hang, and watchdog restore.
6. Display and touch:
   1. LVGL Linux DRM/evdev design. No separate proof phase.
   2. Enumerate /dev/dri/card* and /dev/input/event* at runtime.
   3. Read panel mode from DRM: width, height, refresh, connector, and plane.
   4. Software rendering. No GPU or EGL dependency.
   5. Double buffering and page flip where DRM allows it.
   6. Read touch through evdev, with calibration and axis handling matching the MPC touchscreen.
   7. Restore MPC cleanly on exit, crash, hang, and watchdog restore. No stranded black screen.
   8. The consolidated hardware test checks touch accuracy, scroll, keyboard entry, exit restore, and MPC screen after restore.
   9. If the DRM/KMS route fails on the exact unit, report error evidence for my decision. No silent framework switch.
7. Main UI is the LVGL full-screen takeover UI. Secondary debug is built-in SSH, key-only safe, with no password-auth assumption and no credentials or tokens in logs or repository.
8. Pads, buttons, and encoder mapping are decision needed from me.
9. Preview warp setting sources are decision needed from me. Muse recommendation is stated in the preview warp section; it is not decided.
10. Expansion export scope is decision needed from me.

What CrateBridge is:
1. An app for MPC standalone units, starting with my MPC One G2 on MPC OS 3.11.
2. It browses sound-file sources as a client. Every browsing source is included: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, and OneDrive.
3. Each source implements RemoteSource list, stat, search, range-read, download, auth state, and capabilities, using the same browse, preview, inspection, import/cache, and kit flow.
4. Account sources use OAuth, device-code, or companion sign-in with read-only scopes. Guest, password, or key authentication is used only where the protocol supports it. The app never asks for an account password where official sign-in exists.
5. Shared drives, shared folders, team spaces, shortcuts, links, quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial range-read failure map to plain retryable errors.
6. Discovery is included: manual entry, mDNS, and WS-Discovery. Manual entry always works.
7. It previews audio, inspects MPC file types, imports/copies selected files to explicit local destinations, and builds kits from browsed samples.
8. Browse, search, preview, inspection, import, and kit building depend only on RemoteSource, never on SMB-specific types.

Read these repository documents:
1. README.md
2. docs/OFFICIAL-SDK.md
3. docs/REQUIREMENTS.md
4. docs/ARCHITECTURE.md
5. docs/IMPLEMENTATION-PLAN.md
6. docs/DECISIONS.md
7. docs/GEMINI-TASKS.md
8. docs/TEST-PLAN.md
9. docs/UX.md
10. docs/PROTOCOLS.md
11. docs/FILE-TYPES.md
12. docs/KIT-BUILDER-REFERENCES.md

Parse-check, before any coding:
Give me a parse-check in plain English covering:
1. The whole consolidated scope.
2. Exclusions.
3. Decision-needed items, with no design route chosen by you.
4. Deliverables.
5. Exact files you plan to add or change.
6. Tests you plan to run.
Then stop and wait for my confirmation. Do not code before I confirm the parse-check.

After I confirm, do the whole scope in my decided order:
1. Launcher, supervisor, watchdog, MPC restore, and packaging: launcher.json, 70x70 button.png icon, POSIX sh entry script, logging, alternate log location, single-instance guard, save-work warning before takeover, documented MPC stop or suspend route, clean exit restore, crash and hang watchdog restore, idempotent restore, health signal. No stranded black screen.
2. RemoteSource core: interface, capability flags, auth states, source registry, errors, profiles, fake second source for tests.
3. All sources together: local storage, SMB with libsmb2, AFP, Google Drive, Dropbox, and OneDrive. Manual server entry, share and folder browse, search, sorting, filtering, saved profiles with secrets in the decided credential vault, clear errors, SMB1-only refusal, discovery by manual entry, mDNS, and WS-Discovery. Every source is read-only. Explicit import/copy destinations do not mutate the source. Safe drive removal and unmount, permissions, hidden and system folders, large-folder paging and cancelable indexing, symlink loop, broken link, and escape handling with no follow outside root by default.
4. Audio preview and cache: range-read streaming, WAV, AIFF/AIF, FLAC, MP3, and OGG decoders, direct ALSA output as decided above, play, stop, seek, loop, waveform peaks, cache, latency and network-drop handling.
5. MPC file inspection: file-type detection by content, metadata, referenced-sample extraction, relative-path resolution, missing-file report, referenced-audio preview links. Fields not read are left blank.
6. Import and copy: explicit destination picker for internal, SD, USB/external, and NVMe if present, queue, progress, retry, clash and case-clash handling, same-drive and cross-drive copy, destination-inside-source warning, insufficient-space handling, size check, checksum check when practical, network and drive-removal interruption recovery with partial copies marked incomplete. Never overwrite an existing file.
7. Full-screen takeover UI on the MPC touchscreen: sources, browse, search, preview, inspection, import queue, kit builder, settings, health, and error states. Touch is primary input. LVGL Linux DRM/evdev design as decided above. On-screen keyboard is required. Password fields are masked. Saved profiles show source, host or account label, and username, never password or token.
8. Kit builder: select samples from browse and preview, pad assignment, mute and choke groups, audition, save drum kit .xpm with copied samples in the program data folder.
9. Tests across the whole scope, updated docs and decision records, install, stop, remove, and recovery instructions, and one consolidated hardware test plan for my MPC One G2 with exact steps in order and expected screen, sound, and file results.

Hard exclusions:
1. Every listed browsing source is included. Every source is read-only.
2. No web or companion UI as the main UI, and no plugin touchscreen UI.
3. No undocumented MPC kill route as the normal path.
4. No takeover without save-work warning.
5. No build that can strand me on a black screen without watchdog restore.
6. No native drive mount claims. Stock MPC OS 3.11 SMB is server-side; CrateBridge is a userspace client.
7. No credentials, passwords, or account tokens in code, tests, logs, fixtures, screenshots, or commit messages.
8. No copyrighted samples or private projects as fixtures.
9. Keep the repository clean: only conclusions, code, tests, and plans that belong in a public project. Nothing private goes in.

Rules:
1. Implement the decided design. Mark a design choice I have not decided as decision needed from me.
2. This project is GPL-3.0. Include dependency licence notices in packaging.
3. One review branch for the whole consolidated build, named gemini-cratebridge-consolidated. Do not push to main.
4. Tests are required across the whole scope. List every test you ran and its result.
5. If you cannot push the branch, deliver one patch instead, with diff summary, test results, deviation list, decision-needed items, and the consolidated hardware test plan.
6. If a source errors, report error evidence for my decision. Never silently drop a listed source or claim it working.

Deliverables when done:
1. One branch name and commit SHA, or one patch if push fails.
2. Diff summary by area.
3. Test results.
4. Deviation list: anything changed from the repository docs, and why.
5. Decision-needed list.
6. Decision updates for docs/DECISIONS.md, with reasons.
7. The one consolidated hardware test plan.

Start with the parse-check only, then wait for my confirmation.

AFP and preview warp specifics:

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
