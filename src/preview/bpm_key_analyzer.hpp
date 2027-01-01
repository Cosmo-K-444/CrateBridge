#pragma once

#include <string>

#include "preview/audio_buffer.hpp"

namespace cratebridge {

enum class ValueSource {
  Unknown,
  Metadata,
  Filename,
  Detection,
  ManualOverride,
};

std::string to_string(ValueSource s);

struct SampleMusicalInfo {
  double bpm = 0.0;
  float bpm_confidence = 0.0f;  // 0.0..1.0
  ValueSource bpm_source = ValueSource::Unknown;

  std::string key;              // e.g. "C", "F#", "Am"
  float key_confidence = 0.0f;  // 0.0..1.0
  ValueSource key_source = ValueSource::Unknown;
};

constexpr float kLowConfidenceThreshold = 0.50f;

// Resolves sample original BPM/key strictly in D15 priority order:
//   1. File metadata
//   2. Filename pattern
//   3. Lightweight onset/autocorrelation detection (with confidence score)
//   4. Manual override always wins
class BpmKeyAnalyzer {
 public:
  static SampleMusicalInfo analyze(const std::string& filename,
                                   const AudioMetadata& meta,
                                   const StereoFloatBuffer& audio,
                                   double manual_bpm = 0.0,
                                   const std::string& manual_key = {});

  static int key_to_semitone(const std::string& key);
  static double semitone_shift_between(const std::string& orig_key,
                                       const std::string& target_key);
  static std::string transpose_key_name(const std::string& orig_key, double semitones);
  static bool parse_key_from_filename(const std::string& filename, std::string& out_key);
};

}  // namespace cratebridge
