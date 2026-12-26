#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"

namespace cratebridge {

// Decodes WAV, AIFF/AIF, FLAC, MP3, and OGG bytes into stereo float PCM.
// Format is detected from content magic bytes first, never extension alone.
class AudioDecoder {
 public:
  static std::string detect_format(const std::vector<std::uint8_t>& bytes);
  static Result<StereoFloatBuffer> decode(
      const std::vector<std::uint8_t>& bytes, AudioMetadata* out_meta = nullptr);
};

}  // namespace cratebridge
