# src/preview

Placeholder. See [Decisions](../../docs/DECISIONS.md#d15-preview-warp), [Architecture](../../docs/ARCHITECTURE.md), and [Gemini tasks](../../docs/GEMINI-TASKS.md).

Preview Warp design (26 Dec 2026):

- Separate BPM and Pitch toggles; UI label is `"Warp"`.
- Engines: **Rubber Band R3** (default) and **Signalsmith Stretch**.
  No SoundTouch, no Ableton/zplane code.
- **R3 CPU underrun behavior:** pre-render/buffer the R3 preview clip
  to local cache before playing (with a brief `"Rendering Warp..."`
  indicator) and show a one-tap manual switch to Signalsmith Stretch.
  No silent engine switching.
- **Setting sources (decided):**
  - Target BPM/key: read from saved `.xpj` project (manual
    override/fallback remembering last values).
  - Sample original BPM/key: file metadata first, filename second,
    detection third (with confidence shown), manual override always.
  - Low-confidence samples stay unwarped until original BPM/key is set
    manually (no silent wrong warp).
