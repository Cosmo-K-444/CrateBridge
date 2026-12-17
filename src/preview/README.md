# src/preview

Placeholder. See docs/ARCHITECTURE.md and docs/GEMINI-TASKS.md.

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
