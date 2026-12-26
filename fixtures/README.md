# Fixtures

- Small generated files only.
- No copyrighted samples.
- No private projects.
- Origin and licence: every fixture listed below is synthesized by our
  own generator script / test harness and licensed under CrateBridge's
  GPL-3.0 licence (`LICENSE`).

## Generated Fixtures
- `fixtures/test_kick_120bpm_C.wav` — 1-second 44.1 kHz 16-bit stereo sine/decay kick synthesized by Python stdlib.
- `fixtures/test_snare_A.aiff` — 0.25-second 44.1 kHz 16-bit mono big-endian PCM AIFF synthesized by Python stdlib.
- `fixtures/sample_project.xpj` — Minimal JSON `.xpj` test fixture (`bpm: 132`, `key: "D"`).
- `fixtures/sample_kit.xpm` — Minimal XML `.xpm` test fixture referencing `test_kick_120bpm_C.wav` and one intentionally missing sample (`missing_hat.wav`).
