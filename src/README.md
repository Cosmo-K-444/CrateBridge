# Source layout

Scaffold only. No implementation yet.

- `core/` — app state, `RemoteSource` abstraction, source registry,
  capability flags, profiles, errors, settings.
- `smb/` — SMB2/3 backend behind `RemoteSource`.
- `afp/` — optional AFP backend, only after approval.
- Future source backends, such as Google Drive, get their own folder
  only after approval. Preview, inspection, import, and kit building
  must not import backend-specific types.
- `preview/` — streaming reader, decoders, player, waveform, cache.
- `mpc-files/` — MPC file inspection and dependency resolution.
- `ui/` — screens for browse, preview, inspect, import, settings.
- `platform/` — shell route, storage, audio output, credential store.

Core must not depend on UI shell or protocol backend details.

- `local/` — local storage backend (internal, SD, USB/external,
  NVMe if present) behind `RemoteSource`, read-only by default.
