<p align="center">
  <img src="assets/banner.svg" alt="CrateBridge" width="100%" />
</p>

# CrateBridge

**Overlay-first userspace sample-library client and on-device stem separation for standalone MPC.**

<p align="center">
  <a href="LICENSE"><img alt="License: GPL-3.0" src="https://img.shields.io/badge/License-GPL--3.0-e11d48?style=flat-square" /></a>
  <img alt="Platform: MPC One | ARM64" src="https://img.shields.io/badge/Platform-MPC%20One%20%7C%20ARM64-262932?style=flat-square" />
  <a href="https://github.com/Cosmo-K-444/CrateBridge/actions/workflows/linux-build.yml"><img alt="CI" src="https://github.com/Cosmo-K-444/CrateBridge/actions/workflows/linux-build.yml/badge.svg?style=flat-square" /></a>
  <a href="https://github.com/Cosmo-K-444/CrateBridge/releases/tag/models-v1"><img alt="Stem Models: models-v1" src="https://img.shields.io/badge/Stem%20Models-models--v1-c62f36?style=flat-square" /></a>
</p>

<p align="center">
  <a href="#why-cratebridge">Why CrateBridge</a> ·
  <a href="#features">Features</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#stem-separation">Stem Separation</a> ·
  <a href="#web-companion">Web Companion</a> ·
  <a href="#documentation">Documentation</a> ·
  <a href="#license">License</a>
</p>

## Why CrateBridge

MPC OS 3.11 Network SMB File Share is server-side only: it exposes MPC drives to a computer, rather than letting a standalone MPC browse external shares.

CrateBridge runs overlay-first alongside `acvs` using a hybrid Launcher plus opt-in startup add-ins (OpenMPC Addin Restore style):

- No kernel-level network mounts required — all browsing, preview, inspection, import, and kit building sit behind the common `RemoteSource` abstraction.
- Leaves `/` and `/etc` untouched and keeps root `autorun.sh` free for other mods.
- Runs alongside `acvs` without stopping MPC or losing unsaved work.
- Adds a **Network** option beside **Internal** and **External** in stock MPC Save/Load dialogs (Save, Save As, and New Folder with overwrite; no delete, rename, or move).

## Features

| Area | Capabilities |
| --- | --- |
| **Sample Sources** | Local storage (Internal, SD, USB/external drives, NVMe if fitted), **SMB2/3** (`libsmb2`, no SMB1), and **AFP** via an isolated GPL-2.0 helper process over a Unix domain socket. Cloud OAuth sources (Google Drive, Dropbox, OneDrive) are deferred to a later expansion stage. |
| **Overlay Audio & Controls** | Real-time preview mixed into the live MPC output stream via the lock-free shared-memory ring buffer at `/run/cratebridge-page/audio.shm`, 512-bin async waveforms with drag-to-pan zoom, and Q-Link Bank 1/2 hardware LED sync. |
| **Save / Warp / Key to C** | `<name>_new.wav` export with per-sample `S`/`E` markers, writable destination picker, and decoupled **Warp** / **Key to C** switches (`Warp OFF` disables `Key`; `Warp ON` + `Key OFF` preserves original key; `Warp ON` + `Key ON` transposes to C). |
| **Favorites & `#` Tags** | Flat read-only Favorites view with `#`-prefixed virtual tag folders, user-defined plain searchable tags (no starter presets), left-panel Tags view, `#` row button, right-of-grid tag display, and `.cratebridge-tags.json` sync across SMB shares, writable USB/SD drives, and internal user storage. |
| **Kit Builder & Inspector** | Inspect MPC file types, build standalone `.xpm` drum kits with sample folders, and copy/import selected files to local MPC storage without mutating source shares. |
| **Security** | Remote credentials are stored in a `libsodium`-encrypted vault. |

## Architecture

Four chained `.so` add-ins (`90-mpc-addins.conf`) run directly inside the live MPC process alongside the CrateBridge overlay stack:

```mermaid
flowchart TB
  ACVS["acvs (MPC Standalone)"]

  subgraph ADDINS["Chained .so Add-Ins (90-mpc-addins.conf)"]
    direction LR
    R["cb_restore.so<br/>(cold-boot restore)"]
    V["libcratebridge_vfs.so<br/>(Network VFS hook)"]
    D["libcratebridge_dispswap.so<br/>(display/input swap + shim.ready)"]
    A["libcratebridge_audio.so<br/>(overlay audio mixer hook)"]
    R --> V --> D --> A
  end

  ACVS <--> ADDINS

  SHM["/run/cratebridge-page/audio.shm<br/>(lock-free ring buffer)"]
  UI["CrateBridge Overlay UI<br/>(LVGL)"]
  DAEMON["cratebridge-daemon"]
  WEB["Web Companion (:8765)<br/>Mounts · Tags · System"]

  subgraph BACKENDS["Sources, Storage & Inference"]
    direction LR
    SMB["SMB2/3 (libsmb2)<br/>& Local Drives"]
    AFP["AFP Helper<br/>(GPL-2.0, Unix socket)"]
    VAULT["libsodium<br/>Credential Vault"]
    ONNX["ONNX Runtime<br/>Stem Separation"]
  end

  A <--> SHM
  SHM <--> UI
  D <--> UI
  V <--> DAEMON
  UI <--> DAEMON
  DAEMON <--> WEB
  DAEMON <--> SMB
  DAEMON <--> AFP
  DAEMON <--> VAULT
  DAEMON <--> ONNX
```

> **Fallback mode:** Standalone takeover remains available strictly as a guarded fallback when `CB_ALLOW_STANDALONE_FALLBACK=1` is set and the overlay add-in guard is inactive.

## Stem Separation

Pre-built, open-source ONNX Runtime and stem-separation model weights are distributed separately from git via the [`models-v1` release](https://github.com/Cosmo-K-444/CrateBridge/releases/tag/models-v1) and tracked dynamically through [`models/manifest.json`](models/manifest.json) (see [ADR 0001 — Dynamic Model Manifest](docs/adr/0001-dynamic-model-manifest.md)).

- **Runtime:** `libonnxruntime.so` (ONNX Runtime v1.32.0, `aarch64` Linux)
- **Available models:** `2stem`, `htdemucs`, `htdemucs_ft`, `spleeter_2stems`, `spleeter_4stems` (4 split files: vocals, drums, bass, other), and `spleeter_5stems`

## Web Companion

CrateBridge serves a browser-based companion UI on port **`:8765`** with three top-level tabs (**Mounts**, **Tags**, and **System**) alongside drive browsing:

- Manage remote **Mounts**, credentials, and vault lock state.
- Browse and organize **Tags** synced via `.cratebridge-tags.json`.
- Monitor **System** status and browse device screenshots.
- Drag-and-drop multi-file management plus single-file and **ZIP** downloads (`Download ZIP`).

## Documentation

- [Architecture](docs/ARCHITECTURE.md) — overlay runtime, add-in chaining, and daemon design
- [Protocols](docs/PROTOCOLS.md) — SMB2/3, AFP helper IPC, and `RemoteSource` contract
- [File Types](docs/FILE-TYPES.md) — MPC file inspection and `.xpm` handling
- [Stem Separation](docs/STEM-SEPARATION.md) — on-device ONNX inference pipeline and model notes
- [ADR 0001: Dynamic Model Manifest](docs/adr/0001-dynamic-model-manifest.md) — manifest-driven model downloads and verification
- [Glossary](GLOSSARY.md) — domain terminology used across the repo
- [UX](docs/UX.md) — on-device LVGL layout and hardware control conventions
- [Decisions](docs/DECISIONS.md) — recorded design decisions
- [Test Plan](docs/TEST-PLAN.md) — verification checks and hardware test matrix
- [SD Web Installer](web-installer/index.html) — browser-based SD setup page

## License

- CrateBridge is licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE).
- Dependency license notices are included in packaging (`packaging/LICENSES/`).
- SMB2/3 support uses `libsmb2` behind `RemoteSource`.
- AFP support uses `Netatalk/netatalk-client` (**GPL-2.0**) in a separate helper process calling `libafpsl` / `libafpclient` over a Unix domain socket.
