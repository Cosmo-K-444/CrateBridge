#pragma once

#include <cstdint>

#include "preview/audio_buffer.hpp"

namespace cratebridge {

// Linear stereo resampler used when source sample rate differs from ALSA device rate.
StereoFloatBuffer resample_stereo(const StereoFloatBuffer& input,
                                  std::uint32_t target_sample_rate);

}  // namespace cratebridge
