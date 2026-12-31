#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/app_state.hpp"
#include "preview/audio_buffer.hpp"
#include "preview/bpm_key_analyzer.hpp"

namespace cratebridge {

struct SeparatedStem {
  std::string id;     // "vocals", "inst", "drums", "bass", "other", "piano", "accompaniment"
  std::string label;  // "Vocals", "Inst", "Drums", "Bass", "Other", "Piano", "Accompaniment"
  StereoFloatBuffer audio;
};

struct SeparationOutput {
  std::vector<SeparatedStem> stems;
};

// Returns false if separation was cancelled by the user.
using StemProgressCallback = std::function<bool(float progress, const std::string& stage)>;

struct StemBakeSettings {
  WarpSettings warp{};
  double manual_pitch_semitones = 0.0;
  SampleMusicalInfo source_info{};
};

struct OnnxStemOptions {
  std::string quality = "fast";  // "fast" | "hq"
  int threads = 2;               // 1..4
};

}  // namespace cratebridge
