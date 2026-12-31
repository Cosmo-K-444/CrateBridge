# CrateBridge Stem Separation — Design & Technical Specification

> **Status:** Locked design specification & codebase seam analysis against `origin/main` (`2877aea`).
> Documentation only — no implementation code is included yet.

---

## 1. Goals & Architectural Principles

CrateBridge Stem Separation lets MPC users isolate audio loops and samples (e.g., vocals, drums, bass, other/keys) directly inside the CrateBridge launcher—both standalone and in OpenMPC overlay mode over a running MPC session—and audition, trim, time-stretch/key-match, and export non-destructive stem WAV files without touching original sources or glitching live `acvs` audio.

Design invariants matching the rest of CrateBridge:
- **Zero source mutation:** Original source files (local, USB/SD, SMB/AFP, Favorites, Tags) are never modified, renamed, or deleted.
- **No `preload_vfs` coupling & zero EROFS changes:** Export writes only to user-selected writable destinations using staged `.part` writes, `fsync()`, and atomic `rename()`. Model management (`CrateBridge/models/`) is strictly scoped to `<writable drive>/CrateBridge/models/`.
- **Clean `UiScreen` + `AppServices` separation:** DSP separation, Signalsmith baking, WAV encoding, and HTTPS model downloads run off the LVGL UI thread with progress reporting and cancellation, leaving the 16 ms UI tick responsive (`OverlayBackend::note_ui_alive()` must never stall).
- **Audio-safe alongside `acvs`:** CPU thread counts are capped and inference runs in low-priority background workers (`nice(10)`) using chunked/windowed buffers so `acvs` real-time ALSA I/O (`44100 Hz`, `period_size=32`) and CrateBridge's `ShmAudioOutput` ring remain glitch-free.
- **No small inline help text:** All controls use crisp buttons, icons, and direct readouts matching CrateBridge's UI rules.

---

## 2. Locked Functional & UX Design

### 2.1 Entry Points & Navigation

1. **Left Sidebar Button (`Stems`):**
   - Add a **Stems** button in the `214 px` left panel alongside `Favorites` and `Tags` (`src/ui/app_ui.cpp:1197-1221`).
   - Add `UiScreen::Stems` to `enum class UiScreen` (`src/ui/app_ui.hpp:50-56`), or replace the dormant `UiScreen::KitBuilder` screen slot when wiring the center container stack (`src/ui/app_ui.cpp:1262-1275, 4041-4051`).
2. **Row Action Button (`Stems`) Across File Browsers:**
   - On the selected audio row (`is_audio_node(n)`), show a compact **Stems** button on the top row of `RowSlot` (`src/ui/app_ui.hpp:478-490`, `src/ui/app_ui.cpp:4435-4455, 4830-4842`) right beside the existing `#` tag picker and star buttons (shifting `slot.meta` left when active).
   - Works uniformly in Local Drives, SMB Mounts, Favorites, and Tags sample folders: tapping **Stems** opens the **Stems** screen with that sample pre-loaded.
3. **In-Screen Sample Selector Bar:**
   - Top header row inside the **Stems** panel showing:
     - Active sample filename + mount/drive badge (`Local: ...` or `[SMB] <label>`).
     - **Change** button opening CrateBridge's browser picker modal to pick any audio file without leaving the Stems context.
4. **Navigation Safety & Caller State Preservation:**
   - Entering **Stems** preserves the caller's full browser state (active view, mount, folder path, scroll position, selected row, and search/filter query) so returning restores the exact spot.
   - Entering/leaving **Stems**, opening **Change**, or switching source stops active preview immediately via `AppUi::stop_preview_for_navigation()` (`src/ui/app_ui.cpp:5786-5794`).
   - Leaving **Stems** or loading a new sample while unsaved separated stems are staged prompts a confirmation modal (`Discard & Continue` / `Stay`), matching the guard pattern used by `modal_exit_copy_guard_` (`src/ui/app_ui.cpp:2174-2222`).

### 2.2 Waveform, Markers & Control Strip

1. **Full-Width Source Waveform:**
   - Custom LVGL `LV_EVENT_DRAW_MAIN` strip (same zero-canvas allocation pattern as `RowSlot::wave_strip` at `src/ui/app_ui.cpp:4521-4615`, scaled to taller interactive height ~`120-140 px`).
   - Displays decoded waveform peaks across the active zoom window `[view_start, view_end]` (default `[0.0, 1.0]`).
   - **Draggable `S` (Start) and `E` (End) markers:**
     - Enforces `0.0 <= S < E <= 1.0` with a minimum span (e.g., `>= 50 ms`).
     - Regions `[0, S)` and `(E, 1]` are visually shaded outside the active trim range.
     - Dragging inside `[S, E]` or tapping scrubs the playhead; horizontal pinch/scroll or Bank 2 Zoom centers on the most recently moved marker (`S` or `E`) or the current playhead.
     - Tracks `last_active_focus` (`StartMarker`, `EndMarker`, or `Playhead`) for Q-Link Bank 2 zoom anchoring.
2. **Playhead & Trim Loop Behavior:**
   - While previewing the source on the **Stems** screen:
     - Playback starts at or inside `[S, E]`.
     - When `Loop` is ON, playback wraps cleanly at `E` back to `S` (`[S, E]` loop clamp).
     - When `Loop` is OFF, playback stops at `E`.
3. **Control Strip Directly Below Waveform:**
   - Reuses CrateBridge's exact bottom/transport control semantics (zero `: ON` / `: OFF` text, color-coded active states):
     - **`Play`** (green `kColPlay`/`kColPlayHi`) / **`Stop`** (red `kColAccent`/`kColAccentHi`)
     - **`Loop`** toggle (crimson when ON, dark when OFF)
     - **`Warp`** toggle (crimson when ON, warm amber `kColWarn` on low-confidence BPM, dark when OFF)
     - **`Key to C`** toggle (crimson when ON, disabled & `LV_OPA_40` when `Warp` is OFF)
     - **Detected key readout** immediately right of **`Key to C`** (shows confident key via `AppUi::format_detected_key_readout()` or `"--"` when absent/low-confidence, `src/ui/app_ui.cpp:5802-5809`)
     - **`BPM`** & **`Pitch`** readouts / rotary arcs synced with global `state_.settings.warp` & `pitch_override_semitones_`
     - Compact **Bank 1 / Bank 2** pill toggle + **Separate** primary action button & algorithm selector dropdown.

### 2.3 Q-Link Bank 1 & Bank 2 Mapping

| Physical Knob | Q-Link Bank 1 (Transport / Warp) | Q-Link Bank 2 (Waveform / Trim) |
|---|---|---|
| **Q-Link 1** (CC 16) | `Seek` (inside `[S, E]`) | `Seek` (moves playhead; sets zoom anchor = Playhead) |
| **Q-Link 2** (CC 17) | `BPM` (locked when `Warp` OFF) | `S` Start Marker (clamped `< E`; sets zoom anchor = `S`) |
| **Q-Link 3** (CC 18) | `Pitch` (locked when `Warp` OFF) | `E` End Marker (clamped `> S`; sets zoom anchor = `E`) |
| **Q-Link 4** (CC 19) | `Vol` (global `preview_volume_`) | `Zoom In/Out` (CW = zoom in, CCW = zoom out around anchor) |

- When Q-Link Bank 2 is active and any Q-Link knob is touched (`Notes 84-87` on `hw:1,0,1`), the horizontal bottom-row Q-Link overlay shows Bank 2 labels/values (`SEEK`, `START`, `END`, `ZOOM`) instead of Bank 1 (`SEEK`, `BPM`, `PITCH`, `VOL`).
- **Screen-scoped activation:** Bank 2 is only selectable while `active_screen_ == UiScreen::Stems`; leaving `Stems` automatically resets active Q-Link bank to Bank 1 so Browse/Tags controls keep predictable `Seek`/`BPM`/`Pitch`/`Vol` behavior.

### 2.4 Separation Algorithms & On-Device Model Installation

1. **Algorithms Available in Selector:**
   - **Fast DSP (2-Stem):** Built-in pure C++ offline separator combining **Mid/Side cancellation** (center/vocal vs stereo/side extraction) with **HPSS (Harmonic-Percussive Source Separation)** via STFT median filtering. Produces `Vocals` / `Inst` (or `Harmonic` / `Percussive` preset). Requires zero downloads, zero ONNX Runtime, and finishes in `< 2 s` on typical loops.
   - **ONNX Models** (optional, stored externally on writable user storage):
     - `2stem.onnx` — Lightweight 2-stem (`Vocals`, `Inst`)
     - `htdemucs.onnx` — Hybrid Transformer Demucs 4-stem (`Drums`, `Bass`, `Other`, `Vocals`)
     - `htdemucs_ft.onnx` — Fine-tuned 4-stem (`Drums`, `Bass`, `Other`, `Vocals`)
     - `spleeter_2stems.onnx` — 2-stem (`Vocals`, `Accompaniment`)
     - `spleeter_4stems.onnx` — 4-stem (`Vocals`, `Drums`, `Bass`, `Other`)
     - `spleeter_5stems.onnx` — 5-stem (`Vocals`, `Drums`, `Bass`, `Piano`, `Other`)
   - **Future mode:** LAN/PC companion worker offload behind the exact same `StemSeparator` interface (`local_dsp`, `local_onnx`, `lan_worker`).
2. **Model Directory & Discovery:**
   - Models live exclusively in `<writable drive>/CrateBridge/models/` (never committed into git and never bundled into `Launchers/CrateBridge/` ZIP releases).
   - Discovered dynamically via `LocalSource::discover_drives()` (`src/local/local_source.cpp:36-114`), checking every drive with `!d.read_only` (internal `/storage`, writable SD, writable USB). Offline USB/SD copies placed into `CrateBridge/models/` are detected automatically on rescan / panel open.
3. **In-Launcher Model Manager & HTTPS Downloader:**
   - Accessible from a **Models** panel/modal and shown inline whenever the user selects an ONNX model that is not yet installed.
   - **Download flow (atomic & SHA-256 verified):**
     1. Tapping **Download** fetches the pinned release asset URL over HTTPS from `Cosmo-K-444/CrateBridge` GitHub Releases.
     2. Streams bytes to `<writable drive>/CrateBridge/models/<name>.onnx.part` (pre-checking free space via `LocalDriveInfo::free_bytes`).
     3. Reports live progress (`pct` + `MB / MB`) to the UI bar and honors immediate **Cancel** (unlinks `.part`).
     4. Computes streaming **SHA-256** and verifies against the compiled-in pinned digest for that model; on mismatch, unlinks `.part` and reports verification error.
     5. Calls `fflush` / `fsync()` (matching `src/transfer/transfer_queue.cpp:19-39`) and atomically `rename()`s `.part` -> `<name>.onnx`.
     6. Marks model **Installed** (with disk size + **Delete** button) and enables **Separate** immediately.
   - **Delete scoping:** **Delete** removes only regular `.onnx` / `.part` files inside `<writable drive>/CrateBridge/models/` (`validate_single_filename()` + `is_within_root()` in `src/core/path_safety.hpp`).

### 2.5 Separation & Baking Pipeline

Exact processing stages run on the background separation worker:

```text
[1] Decode source once (or reuse decoded StereoFloatBuffer if still in RAM)
       │
       ▼
[2] Trim raw PCM strictly to [S, E] frame range
       │
       ▼
[3] Resample trimmed buffer (if needed) to model/target rate (e.g., 44100 Hz)
       │
       ▼
[4] Separate stems (Fast DSP C++ OR chunked ONNX Runtime inference)
       │   -> produces N StereoFloatBuffer stems at trimmed length
       ▼
[5] Bake Warp settings per stem (if Warp ON or manual Pitch != 0):
       │   apply SignalsmithStretch offline via WarpEngine / run_signalsmith()
       │   using active BPM ratio, Key to C transpose, and Pitch override
       ▼
[6] Normalize stage gain / clip guard, compute 128-bin WaveformPeak[] per stem,
    stage WAV/PCM outputs under /tmp/cratebridge-stems/<session>/ (RAM + temp)
```

- **Why Trim -> Separate -> Bake:**
  - Trimming `[S, E]` *before* separation cuts ONNX memory and compute time proportionally (e.g., extracting a 4-bar 8 s loop from a 3 min track reduces ML runtime by ~22x and avoids OOM on 4 GB hardware).
  - Running separation on the **unwarped** `[S, E]` audio preserves pristine transient & phase fidelity for STFT/Demucs models before applying `SignalsmithStretch` phase-vocoder stretching and pitch shifting cleanly to each isolated stem.
  - Because `WarpEngine::process()` (`src/preview/warp_engine.cpp:54-81, 128-199`) runs Signalsmith Stretch in a single pass for combined time ratio + semitone shift (`r.single_pass = do_bpm && do_pitch`), baking each stem requires no duplicate pass.

### 2.6 Staged Stem List & Non-Destructive Export

1. **Output Stack:**
   - Vertically scrollable list of generated stem rows.
   - Each stem row renders:
     - Stem badge (`Vocals`, `Drums`, `Bass`, `Other`, etc.)
     - Aligned 128-bin mini-waveform (`LV_EVENT_DRAW_MAIN` with live playhead when playing)
     - **Play / Stop** button (mutually exclusive: playing any stem stops source preview or any previously active stem)
     - **Save** button (writes single stem)
     - **Discard** reversible toggle (dims row, excludes from **Save All**, remains playable/restorable; staged files are deleted only when closing **Stems**, loading a new sample, or re-separating)
2. **Export (`Save` / `Save All`):**
   - Footer **Save All** writes all remaining staged stems `<orig_stem_name>_<stem_label>.wav` into a user-chosen writable destination folder (reusing CrateBridge's folder picker `modal_copy_dest_` supporting writable Local/USB/SD drives and connected writable SMB profiles).
   - **Collision handling:** Default safe non-overwriting behavior (`_2`, `_3`, ... or skip per user selection — matches `TransferQueue::compute_unique_name()` safety philosophy at `src/transfer/transfer_queue.cpp:41-53`).
   - **Atomic write:** Uses `.part` + `fsync()` + `rename()` for local targets (`LocalDriveInfo`) and `TransferQueue::copy_local_to_remote` / `upload_from_file()` for SMB mounts (`src/smb/smb_source.cpp`).

---

## 3. Verified Codebase Seams & Integration Map

All file paths and line numbers below were verified directly against `2877aea`.

### 3.1 UI & Control Surface (`src/ui/`, `src/platform/`, `cb_dispswap.c`)

| Area | Verified File & Lines | Integration Notes |
|---|---|---|
| Screen enum & services | [src/ui/app_ui.hpp](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.hpp#L38-L57) | `AppServices` injects engines cleanly; `UiScreen` currently has `{Browse, KitBuilder, MountsVault, WebCompanion, Diagnostics}`. `KitBuilder` has no center panel wired in `app_ui.cpp`, so adding `UiScreen::Stems` (and `panel_stems_`) integrates directly into `switch_center_panel()` (`src/ui/app_ui.cpp:4041-4051`). |
| Left sidebar slot | [src/ui/app_ui.cpp](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L1187-L1254) | `side` is a `214 px` scrollable `LV_FLEX_FLOW_COLUMN` container with `52 px` icon/text buttons (`Favorites`, `Tags`, `side_drives_box_`, `side_mounts_box_`, `Mounts / Vault`, `Web Companion`, `Diagnostics`). Adding `side_btn_stems_` sits cleanly right below `side_btn_tags_`. |
| Selected sample row action | [src/ui/app_ui.cpp](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L4420-L4465), [L4820-L4848](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L4820-L4848) | Inside `RowSlot`, `nl` is at `x=34..490`, `tlbl` (`#tags`) at `x=498..722`, `meta` at `RIGHT -70`, `tag_b` (`30x30`) at `RIGHT -34`, `star_b` (`34x34`) at `RIGHT +4`. On selected audio rows (`is_aud && is_sel`), a compact `Stems` button (`~64x30`) can sit at `RIGHT -72` with `meta` shifted left to `RIGHT -142`. |
| Transport / bottom bar controls | [src/ui/app_ui.cpp](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L1835-L2040), [L4060-L4185](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L4060-L4185) | `Play`/`Stop`, `Loop`, `Warp`, `BPM`, `Pitch`, `Vol`, `Key to C`, and `detected_key_label_` already sync via `update_transport_labels()` and `AppUi::format_detected_key_readout()` (`L5802-L5809`). |
| Waveform rendering & drag | [src/ui/app_ui.cpp](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L4521-L4700) | `RowSlot::wave_strip` uses `LV_EVENT_DRAW_MAIN` + `LV_EVENT_PRESSED/PRESSING/RELEASED` for horizontal scrub vs scroll discrimination with zero `lv_canvas` RAM overhead. The **Stems** full-width waveform reuses this exact pattern, adding `S` / `E` handle hitboxes, masked trim overlays, and zoomed peak slices. |
| Q-Link MIDI interception & overlay | [src/platform/dispswap_midi.h](file:///e:/Antigravity/CrateBridge/src/platform/dispswap_midi.h#L204-L216), [src/platform/rawmidi_input.cpp](file:///e:/Antigravity/CrateBridge/src/platform/rawmidi_input.cpp#L400-L435), [src/ui/app_ui.cpp](file:///e:/Antigravity/CrateBridge/src/ui/app_ui.cpp#L6693-L6766) | CC 16-19 (`hw:1,0,1` `Private` signed two's-complement ticks) and capacitive touch Notes 84-87 are already stripped/forwarded cleanly by `cb_dispswap.c`. **Verified gap:** No Q-Link Bank-switch physical button note is mapped yet in `ControlMap` ([control_map.hpp](file:///e:/Antigravity/CrateBridge/src/platform/control_map.hpp#L10-L45)); see Section 6. |

### 3.2 Audio Decode, Preview & Signalsmith Bake (`src/preview/`)

| Component | Verified File & Lines | Integration Notes |
|---|---|---|
| Decode & metadata | [src/preview/audio_decoder.cpp](file:///e:/Antigravity/CrateBridge/src/preview/audio_decoder.cpp#L429-L581) | `AudioDecoder::decode()` outputs `StereoFloatBuffer` (`float` left/right + `sample_rate`) and `AudioMetadata` (`WAV`, `AIFF`, `FLAC`, `MP3`, `OGG`). `raw_decoded_` in `PreviewPlayer` is kept in RAM while a file is loaded (`src/preview/preview_player.hpp:85`). |
| Preview playback & trim `[S, E]` | [src/preview/preview_player.hpp](file:///e:/Antigravity/CrateBridge/src/preview/preview_player.hpp#L45-L61), [src/preview/preview_player.cpp](file:///e:/Antigravity/CrateBridge/src/preview/preview_player.cpp#L351-L470) | **Gap to extend:** `PreviewPlayer` currently plays `[0.0, dur_sec]` and wraps `loop_` back to `0.0` (`L463`). Adding atomic loop/playback bounds (`loop_start_sec_`, `loop_end_sec_`) clamped inside `play_signalsmith_stream()` (`L369-L465`), `play_prerendered_buffer()`, and `play_silent_clock()` (`L243-L281`) lets **Stems** preview honor `[S, E]` identically in standalone and overlay `ShmAudioOutput` modes. Also add a helper to play an in-memory staged stem `StereoFloatBuffer` directly without re-decoding from disk. |
| Offline Signalsmith bake | [src/preview/warp_engine.cpp](file:///e:/Antigravity/CrateBridge/src/preview/warp_engine.cpp#L54-L81, L128-L200) | `run_signalsmith(input, time_ratio, semitones)` + `compute_live_warp_params()` (`L85-L126`) already provide single-pass offline stretching + pitch shifting on any `StereoFloatBuffer`. **One caveat for stems:** `compute_live_warp_params()` evaluates `sample_info` confidence; when **Stems** runs, `sample_info` MUST come from the **original source track**, not from an isolated drum/bass stem whose BPM/key would detect differently! |
| Resampling & waveform peaks | [src/preview/resampler.hpp](file:///e:/Antigravity/CrateBridge/src/preview/resampler.hpp), [src/preview/waveform.cpp](file:///e:/Antigravity/CrateBridge/src/preview/waveform.cpp#L8-L31) | `resample_stereo()` converts sample rates; `compute_waveform_peaks(buf, 128)` generates mini-waveforms. For zoomable full-width waveforms (`1280 - 214 - 24 ≈ 1042 px`), add a sub-range helper `compute_waveform_peaks_range(buf, start_frame, end_frame, bins)` so zooming in reveals true sample-level envelope detail without holding thousands of redundant bins. |
| WAV export encoder | Missing (`audio_decoder.cpp` only decodes) | Currently no WAV writer exists in `src/`. Add a small standalone RIFF/WAVE writer supporting `16-bit PCM` / `24-bit PCM` / `32-bit float` stereo output writing to `<dest>.part` -> `fsync()` -> `rename()`. |

### 3.3 Storage, Drive Discovery, Staging & Atomic Writes (`src/local/`, `src/core/`, `src/transfer/`)

| Seam | Verified File & Lines | Integration Notes |
|---|---|---|
| Writable drive discovery | [src/local/local_source.cpp](file:///e:/Antigravity/CrateBridge/src/local/local_source.cpp#L36-L114) | `LocalSource::discover_drives()` enumerates `/storage` (`User`) + `/media/*` + `/mnt/*` (excluding `/media/CrateBridge`), sets `read_only = ro_vfs || access(W_OK \| X_OK) != 0`, and populates `free_bytes` & `total_bytes`. Ideal for scanning `<drive.mount_path>/CrateBridge/models/` on all writable drives and picking default model install target. |
| Safe filenames & path bounds | [src/core/path_safety.hpp](file:///e:/Antigravity/CrateBridge/src/core/path_safety.hpp#L10-L24) | `validate_single_filename()`, `join_safe_path()`, and `is_within_root()` already prevent traversal escapes for model names and `<name>_<stem>.wav`. |
| Atomic write / collision | [src/transfer/transfer_queue.cpp](file:///e:/Antigravity/CrateBridge/src/transfer/transfer_queue.cpp#L19-L53, L102-L129) | Reuse `fsync_file_path()` + `.part` -> `rename()` for model downloads and local stem exports, and `compute_unique_name()` (`_2`/`_3` variant for stems) + `RemoteSource::upload_save()` / `upload_from_file()` for SMB saves. |
| HTTPS transport & SHA-256 | [cmake/Dependencies.cmake](file:///e:/Antigravity/CrateBridge/cmake/Dependencies.cmake#L27-L60), [CMakeLists.txt](file:///e:/Antigravity/CrateBridge/CMakeLists.txt#L93-L147) | `libsodium` IS linked statically (`crypto_hash_sha256` available when `CRATEBRIDGE_HAVE_LIBSODIUM=1`, with optional tiny standalone SHA-256 fallback if `CRATEBRIDGE_ENABLE_SODIUM=OFF`). **Important gap:** `cpp-httplib` in `Dependencies.cmake:50-60` has **no OpenSSL (`CPPHTTPLIB_OPENSSL_SUPPORT`)** configured, so an HTTPS download path (`libcurl` / OpenSSL or spawning system `curl --fail --location` on Linux targets) must be explicitly wired; see Section 6. |

### 3.4 Worker Architecture (`src/ui/app_ui.cpp`)

- `AppUi` currently owns **one** `worker_thread_` (`src/ui/app_ui.hpp:468-473`, `src/ui/app_ui.cpp:604-691`) running both `high_prio_jobs_` (playback loading, browse listing, copy queue) and `peak_jobs_`.
- Stem separation (even Fast DSP, and especially ONNX inference taking 5–60 s) **must NOT block `worker_thread_`**, otherwise directory browsing, peak caching, copy queue jobs, and audio loading stall completely until separation finishes.
- **Design rule:** Run separation and model downloads on dedicated `stem_worker_thread_` / `model_dl_thread_` threads (each with explicit `std::atomic<bool> cancel_requested_` joined cleanly in `AppUi::shutdown()`), posting completion/progress deltas to `AppUi::post_ui_update()`.

---

## 4. Gen 2 ARM Hardware Constraints (`aarch64`, glibc 2.39, Live `acvs`)

1. **Coexistence with `acvs` Real-Time Audio & Display Overlay:**
   - In overlay mode (`src/main.cpp:138-145`), CrateBridge runs at `nice(10)` alongside `MPC`/`acvs`, which owns exclusive hardware playback at `44100 Hz`, `S32_LE`, `period_size=32` (`~0.73 ms`).
   - Meanwhile `cb_dispswap.c` keeps `CB_DS_FRESH_S=3s` timeout on `/run/cratebridge-page/open`, backed by `OverlayBackend::keepalive_loop()` (`src/platform/overlay_backend.cpp:200-218`), which stops touching `open` only if the UI loop stalls `> 5 s`.
   - **Constraints enforced by these limits:**
     - **Hard cap ONNX Runtime threads:** Configure `Ort::SessionOptions` with `SetIntraOpNumThreads(2)` (or `1` on 4-core when `acvs` is live, configurable), `SetInterOpNumThreads(1)`, `SetExecutionMode(ORT_SEQUENTIAL)`, and `SetThreadSpinning` / `allow_spinning = 0` so ORT worker pools never busy-spin against `acvs`'s 0.73 ms audio period!
     - Never block the LVGL main loop during separation/decoding/download.
2. **4 GB Shared RAM Budget (`ControlMap::mpc_one_g2_profile()`, `src/platform/control_map.cpp:74`):**
   - `acvs` holds the user's active MPC project + loaded samples in the same 4 GB pool (`cratebridge` already trimmed `prepared_` duplication in `preview_player.cpp:102-135`).
   - Loading a full 4-stem `htdemucs.onnx` session + running a long file in one tensor can easily spike `500 MB–1.2 GB+` and trigger the Linux OOM killer against `acvs`!
   - **Mandatory mitigations:**
     - **Trim `[S, E]` first:** Shorten input before inference.
     - **Chunked/Windowed ONNX execution with overlap-add:** Split longer `[S, E]` regions into bounded chunks (e.g., `~6–8 s` windows with `1–1.5 s` overlap-add crossfade, matching Demucs's native segment design) instead of arbitrary-length tensors; reject or chunk inputs beyond safe peak duration/size.
     - **Release model `Ort::Session` memory:** Release intermediate tensors immediately after separation completes and optionally unload idle `Ort::Session` when leaving **Stems** (`release_idle_preview_memory()` pattern at `src/ui/app_ui.cpp:6346-6355`).
3. **Packaging & Build Integration (`CMakeLists.txt`, `.github/workflows/linux-build.yml`):**
   - Keep `libonnxruntime.so` optional via `CRATEBRIDGE_ENABLE_ONNXRUNTIME` / runtime `dlopen("libonnxruntime.so")`, OR stage prebuilt `aarch64` glibc 2.39 `libonnxruntime.so` inside `Launchers/CrateBridge/lib/` (resolved via `$ORIGIN/lib` rpath set in `linux-build.yml:105` and copied by `run.sh:91-110`).
   - **Fast DSP must always work** even when `libonnxruntime.so` is disabled or absent (e.g., Windows/minimal host builds).
   - **Hardware measurements needed before finalizing default thread count & chunk size:**
     - CPU core count, RAM headroom with an average MPC project loaded, inference latency per chunk on G2 ARM cores, and whether `acvs` experiences any XRUNs under `intra_op=1` vs `intra_op=2` (`niceness=10` / `SCHED_OTHER`).

---

## 5. Phased Implementation Plan

1. **Phase 1 — Core Audio Seams (`Fast DSP` + `WAV Writer` + `[S, E]` Loop Preview + Offline Bake)**
   - Add `src/stems/` (`stem_separator.hpp`, `dsp_separator.cpp`, `wav_writer.hpp/.cpp`) with unit tests (`tests/test_main.cpp`).
   - Add `compute_waveform_peaks_range()` to `src/preview/waveform.{hpp,cpp}`.
   - Extend `PreviewPlayer` with `[loop_start_sec, loop_end_sec]` trim bounds + in-memory buffer playback helper (for playing individual staged stems cleanly).
   - Wire single/multi-stem Signalsmith offline bake reusing `WarpEngine::process()` / `run_signalsmith()`.
2. **Phase 2 — Launcher `Stems` Screen, Sidebar, Row Entry & Bank 2 Q-Links**
   - Add `UiScreen::Stems` + `side_btn_stems_` + selected-row **Stems** button across Browse/Favorites/Tags.
   - Build interactive waveform (`S`/`E` markers, shaded outside trim, zoom window, touch scrub) + control strip (`Play`/`Stop`, `Loop`, `Warp`, `Key to C`, key readout, `BPM`, `Pitch`).
   - Wire Q-Link Bank 1 / Bank 2 switching (touch pill + hardware MIDI if captured) and horizontal bottom-row Q-Link overlay rendering for Bank 2.
   - Build scrollable stem rows (`Play`, `Save`, `Discard`) + footer `Save All`, collision handling, destination picker reuse, and unsaved-stems exit/navigation confirmation guard.
3. **Phase 3 — Model Manager & Verified HTTPS Downloader (`CrateBridge/models/`)**
   - Scan writable `LocalSource::discover_drives()` entries for `CrateBridge/models/*.onnx`.
   - Build **Models** panel (`Download` with progress/cancel, `.onnx.part` -> SHA-256 verification -> `fsync()` + `rename()`, `Installed` + size + `Delete`, automatic rescan).
4. **Phase 4 — Chunked ONNX Runtime Backend (`src/stems/onnx_separator.cpp`) & Hardware Verification**
   - Wire `CRATEBRIDGE_ENABLE_ONNXRUNTIME` (`dlopen` or `$ORIGIN/lib` shared library) with `intra_op <= 2`, `allow_spinning = 0`, and overlap-add windowed inference.
   - Benchmark RAM, latency, and `acvs` audio stability on G2 hardware; tune default chunk duration and thread cap.
5. **Phase 5 — Future Expansion (Optional LAN/PC Offload)**
   - Add remote worker client behind the same `StemSeparator` interface (connecting over existing LAN companion trust/HTTP or dedicated endpoint) so multi-minute tracks can run `htdemucs_ft` on a desktop GPU without touching MPC RAM.

---

## 6. Risks, Trade-Offs & Open Questions

### Key Risks & Trade-Offs
- **ONNX Runtime footprint vs binary size:** Statically linking ORT bloats `cratebridge` binary and requires C++ ABI alignment; loading `libonnxruntime.so` dynamically from `Launchers/CrateBridge/lib/` keeps Fast DSP builds zero-dependency while allowing drop-in ONNX on `aarch64` Linux.
- **Model tensor compatibility:** Different ONNX exports (Demucs vs Spleeter vs custom 2-stem) expect different input tensor shapes/domains (time-domain stereo `(1, 2, T)` vs STFT magnitude/complex spectrogram `(B, C, F, T)`). Each supported model ID in the registry needs an explicit pre/post-processing adapter (`WaveformAdapter` vs `SpectrogramAdapter`) pinned alongside its asset URL and SHA-256.
- **Long track RAM/time:** Even with `[S, E]` trim, leaving `S=0, E=end` on a 5-minute track requires windowed overlap-add chunking and early-cancel checks between chunks.

### Locked Decisions (30 December 2026)
1. **HTTPS model download TLS stack:** Invoke system `curl` (`curl --fail --location -o <name>.onnx.part ...` with progress parsing and `Cancel` support — zero OpenSSL build dependency in CMake).
2. **Exported WAV sample format default:** **24-bit PCM** (`<name>_<stem>.wav`, preserving source sample rate and channel count).
3. **Save / Save All collision default:** **Auto-suffix** (`<name>_<stem>_2.wav`, non-clobbering).
4. **ONNX assets & runtime hosting:** Host curated `.onnx` weights (pinned SHA-256s) and the `aarch64` glibc `2.39` `libonnxruntime.so` shared library on `Cosmo-K-444/CrateBridge` GitHub Releases (never committed to git or bundled in the base launcher ZIP).

### Open Question (Pending Live Capture)
1. **Q-Link Bank switch hardware note on G2:** Physical MPC One G2 button note (e.g., `Q-Link` button on `hw:1,0,1`) to map to the Bank 1 / Bank 2 toggle alongside the on-screen Bank toggle pill, once captured via `Diagnostics -> MIDI Monitor`.

## Related Documents

- [Glossary](../GLOSSARY.md) — Canonical domain vocabulary for the Model Catalog, Model Entries, Model Files, Adapters, Runtime Library, and Installed Models.
- [ADR 0001: Dynamic Model Manifest](adr/0001-dynamic-model-manifest.md) — Accepted architecture decision covering manifest hosting, compatibility gating, multi-file atomic downloads, non-destructive updates, offline caching, and the URL trust boundary.
- [Model Manifest (`models/manifest.json`)](../models/manifest.json) — Schema v1 catalog pinning all 10 verified MIT release assets on `models-v1`.
