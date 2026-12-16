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

Later audio types are added only after decoder and licence checks.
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
