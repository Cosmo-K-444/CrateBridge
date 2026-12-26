#include "preview/resampler.hpp"

#include <algorithm>
#include <cmath>

namespace cratebridge {

StereoFloatBuffer resample_stereo(const StereoFloatBuffer& input,
                                  std::uint32_t target_sample_rate) {
  if (input.empty() || input.sample_rate == 0 || target_sample_rate == 0 ||
      input.sample_rate == target_sample_rate) {
    StereoFloatBuffer copy = input;
    if (target_sample_rate > 0) copy.sample_rate = target_sample_rate;
    return copy;
  }

  double ratio = static_cast<double>(target_sample_rate) /
                 static_cast<double>(input.sample_rate);
  std::size_t out_frames = std::max<std::size_t>(
      1, static_cast<std::size_t>(std::llround(static_cast<double>(input.frames()) * ratio)));

  StereoFloatBuffer out;
  out.sample_rate = target_sample_rate;
  out.left.resize(out_frames);
  out.right.resize(out_frames);

  double inv_ratio = 1.0 / ratio;
  std::size_t last = input.frames() - 1;
  for (std::size_t i = 0; i < out_frames; ++i) {
    double pos = static_cast<double>(i) * inv_ratio;
    std::size_t idx = std::min<std::size_t>(static_cast<std::size_t>(pos), last);
    std::size_t next = std::min<std::size_t>(idx + 1, last);
    float frac = static_cast<float>(pos - static_cast<double>(idx));
    out.left[i] = input.left[idx] + (input.left[next] - input.left[idx]) * frac;
    out.right[i] = input.right[idx] + (input.right[next] - input.right[idx]) * frac;
  }
  return out;
}

}  // namespace cratebridge
