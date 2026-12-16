# Requirements

## Product statement

CrateBridge is a userspace sound-file source client for MPC standalone
units.

It lets the user browse an SMB share first, preview audio, inspect MPC
files, and copy selected material to local MPC storage, from a
full-screen takeover UI on the MPC touchscreen. The design must
leave room for other sources later, such as Google Drive, without
rewriting browse, preview, inspection, import, or kit building.

## Users

- MPC standalone owner with samples on a NAS, computer share, or later
  another supported source such as cloud storage.
- Large library user, including libraries over 250 GB.
- User who wants to audition before copying.
- User who wants to check a project or program before import.

## Functional requirements

### Sources and connection

1. SMB is the first source. Add a server by hostname or IP address,
   share name, username, and password.
2. Support guest access only when the server allows it.
3. Test connection before saving.
4. Save multiple source profiles.
5. Show clear errors for unreachable host, bad share, bad login, and
   expired account sign-in.
6. Never log passwords, tokens, or full credential material.
7. Every source declares its capabilities before use: browse,
   range-read, search, write, offline cache, and account auth.
8. UI hides or disables actions the selected source cannot do.
9. Preview, inspection, import, and kit building use only the common
   source abstraction. They must not depend on SMB types.

### Browsing

1. List shares, drives, or top-level folders when the source supports it.
2. Browse folders and files.
3. Show name, type, size, and modified date when available.
4. Sort by name, date, size, and type.
5. Filter by audio, MPC files, folders, or all files.
6. Search within the current folder.
7. Search indexed folders when an index exists.
8. Handle very large folders without freezing the UI.
9. Remember last folder per source profile.

### Audio preview

1. Preview WAV, AIFF/AIF, FLAC, MP3, and OGG files.
2. Provide play, stop, seek, and loop where practical.
3. Show duration, sample rate, channels, and bit depth when known.
4. Show waveform when peaks can be read or cached.
5. Start preview without downloading the whole file when possible.
6. Cache recently previewed files or peaks.
7. Stop preview cleanly when leaving the file or folder.
8. Report unsupported or damaged audio plainly.

### MPC file inspection

1. Inspect MPC project, program, expansion, track, pattern, sequence,
   MIDI, and preset files listed in [File types](FILE-TYPES.md).
2. Show metadata that can be read safely.
3. List referenced samples and related files.
4. Resolve relative paths against the inspected file location.
5. Report missing dependencies by name and expected path.
6. Preview referenced audio when it can be resolved in the source.
7. Never claim full project playback preview unless proven on hardware.

### Import and copy

1. Copy one file, several files, or a folder.
2. Choose destination on internal, SD, or USB storage.
3. Show queue, progress, speed, and remaining files.
4. Handle name clashes with skip, replace, or rename choices.
5. Retry failed files without restarting the whole queue.
6. Verify copied size, and checksum when practical.
7. Keep partial files clearly marked or remove them on failure.

### Kit builder, in consolidated build

1. Build a drum kit `.xpm` from browsed or previewed network samples.
2. Assign samples to pads.
3. Set mute or choke groups.
4. Audition pads before saving.
5. Copy samples into the program data folder beside the program.
6. Expansion export only if it fits the consolidated build
   without weakening kit save proof.
7. See [Kit-builder references](KIT-BUILDER-REFERENCES.md).

### Full-screen takeover UI

1. UI is a full-screen takeover app on the MPC touchscreen. This
   supersedes web or companion UI first and plugin UI.
2. Launcher starts CrateBridge. Save-work warning before takeover,
   with cancel back to MPC. MPC stopped or suspended only by the
   documented route.
3. Clean exit restores MPC. Supervisor or watchdog restores MPC
   after crash or hang. No stranded black screen. Restore is
   idempotent.
4. Touch input required for all normal use. Pads, buttons, and
   encoder mapping included only where proven; unproven controls
   stay unknown and are not labelled as working.
5. Display resolution, framebuffer or DRM/KMS route, evdev touch,
   rotation, refresh, and display recovery verified before UI
   coding claims are made.
6. Audio preview output route verified on hardware with MPC
   stopped, including clean release before MPC restarts.
7. Framework: LVGL, chosen. No planned fallback and no silent
   framework switch. If LVGL display or input backend cannot
   work, report evidence as unknown or blocked.
   Licence, aarch64 static packaging, display backend, and input
   backend verified before coding the UI. Proven, documented-only,
   and unknown reported separately.
8. Web UI optional debug or admin only, if trivial. Not main UI.
   Normal use never needs another device.
9. No plugin touchscreen UI.

### Designed-for sources, not in consolidated build

1. AFP is designed-for only, not implemented in the consolidated
   build unless Kramer separately says include it.
2. Google Drive is designed-for only, not implemented in the
   consolidated build unless Kramer separately says include it.
3. Other candidate sources: Dropbox, OneDrive, WebDAV, SFTP, HTTP
   index, local folder or USB, and S3-compatible storage.
4. Each source starts only after a written decision.
5. Each source must fit the same browsing, preview, inspection, import,
   and kit-builder model through the common abstraction.
6. Licence, account, quota, privacy, and maintenance risks must be
   recorded first.
7. Order of Google Drive against AFP is an open decision.

### Optional Google Drive

1. Sign-in uses OAuth device flow or companion sign-in. No password is
   typed into or stored by the app.
2. First scope is least privilege, read-only access.
3. Browse My Drive and shared drives when the account allows them.
4. Shortcuts resolve to their target or are labelled unresolved.
5. Google-native documents are excluded from audio and MPC preview.
6. Token storage, refresh, expiry, and revoke must be designed before
   coding. Tokens never appear in repo, logs, or screenshots.
7. Quota and rate-limit errors are shown plainly with retry guidance.

## Non-functional requirements

- Responsive UI during network reads.
- Takeover UI stays responsive during network reads, preview,
  import, and watchdog supervision.
- Bounded cache size with user-visible clear-cache action.
- Safe handling of network drops and server sleep.
- No plain-text password storage.
- No credential material in logs, crash reports, or screenshots.
- SMB works on home LAN first. Cloud sources, if added, use their
  official account sign-in and API rules; exposing the MPC itself to
  the public internet is out of scope.
- Clear unknown labels where platform behaviour is not proven.

## User stories

1. As a user, I connect to my NAS and browse my sample folders.
2. As a user, I tap a WAV file and hear it before copying.
3. As a user, I open a program file and see which samples it needs.
4. As a user, I copy a chosen kit folder to local storage.
5. As a user, I see exactly which referenced files are missing.
6. As a user, I reconnect after NAS sleep without retyping everything.
7. As a user, I later add Google Drive and preview samples there with
   the same browse and preview flow as SMB.

## Acceptance criteria

- SMB2/3 browse works against at least one NAS and one computer share.
- SMB1-only servers are refused with a clear message.
- Audio preview starts quickly on LAN for short samples.
- Long audio can seek without full download, or the limit is documented.
- MPC inspection reports metadata and dependencies honestly.
- Missing dependencies are listed, not hidden.
- Copy queue completes, reports failures, and can retry.
- Passwords and account tokens never appear in logs.
- A fake second source can drive browse, preview, and import tests
  without SMB code, proving the abstraction is real.
- Save-work warning, takeover, clean exit, crash restore, and hang
  watchdog restore all pass on MPC hardware with no black screen.
- Hardware limits are documented from tests, not guessed.
