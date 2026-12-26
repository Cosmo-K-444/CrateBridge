#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cratebridge {

struct AudioMetadata {
  std::string format;  // "WAV", "AIFF", "FLAC", "MP3", "OGG"
  std::uint32_t sample_rate = 0;
  std::uint16_t channels = 0;
  std::uint16_t bit_depth = 0;
  std::uint64_t frame_count = 0;
  double duration_sec = 0.0;
  bool has_bpm_tag = false;
  double bpm_tag = 0.0;
  bool has_key_tag = false;
  std::string key_tag;
};

struct StereoFloatBuffer {
  std::uint32_t sample_rate = 44100;
  std::vector<float> left;
  std::vector<float> right;

  std::size_t frames() const { return left.size(); }
  bool empty() const { return left.empty(); }
};

}  // namespace cratebridge
