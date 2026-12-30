#pragma once

#include <cstddef>
#include <vector>

#include "preview/audio_buffer.hpp"

namespace cratebridge {

struct WaveformPeak {
  float min_val = 0.0f;
  float max_val = 0.0f;
};

std::vector<WaveformPeak> compute_waveform_peaks(const StereoFloatBuffer& buffer,
                                                 std::size_t bins);

std::vector<WaveformPeak> compute_waveform_peaks_range(const StereoFloatBuffer& buffer,
                                                       std::size_t start_frame,
                                                       std::size_t end_frame,
                                                       std::size_t bins);

}  // namespace cratebridge
