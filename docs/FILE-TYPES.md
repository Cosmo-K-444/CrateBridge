# File types and preview meaning

Preview means inspect, summarise, and audition referenced audio where
possible. It does not automatically mean full playback inside this app.

## Audio files

| Type | Extensions | Preview |
| --- | --- | --- |
| WAV | `.wav` | Play, seek, waveform, format metadata |
| AIFF | `.aif`, `.aiff` | Play, seek, waveform, format metadata |
| FLAC | `.flac` | Play, seek, waveform, tags when present |
| MP3 | `.mp3` | Play, seek, tags when present |
| OGG Vorbis | `.ogg` | Play, seek, tags when present |

Audio types listed here are included; decoder and licence checks
are technical dependencies, not scope order decisions.
Do not claim support from extension alone; verify file content.

Audio metadata to show when available:

- Duration.
- Sample rate.
- Channels.
- Bit depth or bitrate.
- Tempo, key, or loop tags only when present in the file.
- File size and modified date from the share.

## MPC files

Extensions below are planning targets. Each reader must be verified
against real fixture files before support is claimed.

| Type | Extensions | Preview meaning |
| --- | --- | --- |
| Project | `.xpj` | Name, tempo, tracks, sequences, referenced samples, missing files |
| Program | `.xpm` | Pad or keygroup summary, referenced samples, missing files |
| Expansion | `.xpn` | Contents summary, programs, samples, install/import notes |
| Track | `.xtd`, `.xty` | Track summary, program links, referenced samples; verify |
| Pattern | `.mpcpattern` | Pattern summary, length, tempo links; verify |
| Sequence | `.sxq` | Sequence summary, length, tempo; verify |
| MIDI | `.mid`, `.midi` | Track count, tempo, length, note range |
| Preset | `.xpl` | Preset name and target type; verify |

## Dependency resolution

1. Read referenced sample paths from the MPC file.
2. Resolve relative paths from the MPC file folder.
3. Check each referenced file on the same share.
4. Report found, missing, and ambiguous matches separately.
5. Offer preview for found referenced audio.
6. Offer copy of the MPC file alone, or with found dependencies.

Rules:

- Never silently substitute a different sample.
- Case differences must be reported, not hidden.
- Absolute paths from another computer are shown as unresolved.
- Missing files do not block inspection or partial copy.

## Honest limits

- Project inspection is not project playback.
- Program inspection is not pad playback unless separately built.
- Expansion inspection is not installation.
- Unknown fields stay unknown.
- Damaged or newer-format files get a plain error.

Local storage note: the same audio and MPC file-type detection,
preview, referenced-sample resolution, missing-file reporting, and
kit-builder rules apply to files on internal, SD, USB/external, and
NVMe-if-present drives as to SMB files. Referenced paths resolve
relative to the containing folder/drive first; escaping symlink or
`..` resolution is blocked unless explicitly allowed by settings.

## All browsing sources included

- Consolidated build includes every browsing source: local storage (internal, SD, USB/external drives, NVMe if fitted/present), SMB, AFP, Google Drive, Dropbox, OneDrive, WebDAV, SFTP, HTTP index, and S3-compatible storage.
- Every listed source is included in the consolidated build. Each source implements `RemoteSource`: list, stat, search, range-read, download, auth state, and capabilities, then uses the same browse, preview, MPC inspection, import/cache, and kit-builder flow.
- Auth is source-appropriate and safe: OAuth, device-code, or companion sign-in for account sources; guest, password, or key authentication where the protocol supports it. Read-only scopes/permissions are requested. The app never asks for an account password where official sign-in exists.
- Tokens, passwords, keys, and client secrets never enter the repository, fixtures, logs, crash reports, screenshots, or commit messages. Storage, refresh, expiry, revoke/sign-out, and account switching are explicit. Saved profiles show only safe labels.
- Shared drives, shared folders, team spaces, shortcuts/links, and provider-specific roots are browsed when the account permits; unresolved links are labelled, never silently substituted.
- Quota, rate limits, pagination, offline state, expired auth, permission denial, server sleep, and partial/range-read failure map to plain retryable errors with backoff where appropriate. Search limits and unsupported server-side search are declared through capabilities, with local indexed/cached search used where safe.
- If a provider API, licence, account approval, or platform route blocks a source, Gemini reports proven, documented, unknown, and blocked evidence for that source. A blocked source is never silently dropped or claimed working.
