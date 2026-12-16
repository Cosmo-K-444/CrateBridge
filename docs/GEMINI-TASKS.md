# Gemini tasks

Gemini does the coding. Muse provides plan, requirements, review,
then builds, packages, and tests once consolidated.

## No small phases

One consolidated Gemini build scope in one pass. Do not split core
SMB, preview, inspection, import, full-screen takeover UI, or kit
builder into
separate phases, approvals, builds, or hardware test rounds.

Internal milestones are work order inside the same build only.

## First step: parse-check

Before coding, Gemini restates in plain English:

1. Whole consolidated scope.
2. Exclusions.
3. Open decisions and proposed defaults.
4. Deliverables.
5. Hardware unknowns and fallbacks.
6. Exact files planned.
7. Tests planned.

Wait for Kramer confirmation before implementation. After
confirmation, Gemini does the whole scope and returns one branch or
patch, with deviation and unknown list.

## Rules

- No guessing platform behaviour.
- Label unknown behaviour as unknown.
- Check licence before adding any dependency.
- This project is GPL-3.0. Verify GPL compatibility exactly.
- Samba `libsmbclient` compatibility must be verified before use.
- Netatalk Client GPL-2.0 compatibility must be verified before use.
- Do not claim compatibility without checking exact licence text.
- No credentials or account tokens in code, tests, logs, or fixtures.
- Preview, inspection, import, and kit-builder code must not import
  SMB-specific types. Use `RemoteSource` and capability flags only.
- No copyrighted samples or private projects as fixtures.
- UI is the full-screen takeover app on the MPC touchscreen.
  This supersedes web or companion UI first and plugin UI.
- Save-work warning before takeover. Stop or suspend MPC only by
  the documented route. Clean exit restores MPC. Supervisor or
  watchdog restores MPC after crash or hang. No stranded black
  screen.
- LVGL is the chosen framework. No planned fallback and no silent
  framework switch. Verify licence,
  aarch64 static packaging, display backend, and input backend
  before coding the UI. Report proven, documented-only, unknown.
- Verify display resolution, framebuffer or DRM/KMS, evdev touch,
  pads, buttons, and encoder mapping where proven, and audio
  preview output route. Unproven controls stay unknown.
- Web UI optional debug or admin only, if trivial. Not main UI.
- No plugin touchscreen UI.
- No native drive mount claims.
- AFP and extra cloud sources are designed-for only. Do not
  implement them unless Kramer separately says include that source.
- Tests are required across the whole scope.
- One review branch for the consolidated build.
- Branch or patch must list tests run, deviations, and unknowns.

## Consolidated build scope

1. Launcher, full-screen takeover app, supervisor or watchdog,
   MPC restore, and packaging, following
   [Official SDK](OFFICIAL-SDK.md) and current official SDK docs.
2. `RemoteSource` core, registry, capabilities, auth states,
   errors, profiles, fake second source.
3. SMB2/3 client and local storage source (internal, SD,
   USB/external, NVMe if present), browse, search, saved SMB
   profiles, clear errors, same preview/import/kit flow.
4. Audio preview, waveform, cache, network-drop handling.
5. MPC file inspection and missing-dependency report.
6. Import and copy queue with progress, retry, clash handling.
7. Full-screen takeover UI for sources, browse, search, preview,
   inspection, import, kit builder, settings, health, and errors.
   Touch first; hardware controls only where proven.
8. Kit builder: pad assignment, mute/choke groups, audition,
   `.xpm` save with copied samples.
9. Tests, docs, decision updates, install and removal instructions.
10. One consolidated hardware test plan for MPC One G2.

## Deliverables

1. One branch name and commit SHA, or one patch if push fails.
2. Diff summary by area.
3. Test results.
4. Deviation list: anything changed from these docs, and why.
5. Unknown list: proven, documented-only, and unknown kept separate.
6. Decision updates with reasons.
7. One consolidated hardware test plan.

Local storage is required in the consolidated build, first-class
with SMB. Implement it behind `RemoteSource`, read-only by default,
explicit copy destinations, no delete/move, and safe handling of
drive removal/unmount, permissions, hidden/system folders, large
folders, and symlinks. Do not treat local folder/USB as designed-for
only.
