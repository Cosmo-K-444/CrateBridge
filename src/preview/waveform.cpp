#include "preview/waveform.hpp"

#include <algorithm>
#include <cmath>

namespace cratebridge {

std::vector<WaveformPeak> compute_waveform_peaks(const StereoFloatBuffer& buffer,
                                                 std::size_t bins) {
  std::vector<WaveformPeak> peaks;
  if (bins == 0 || buffer.empty()) return peaks;

  peaks.resize(bins);
  const std::size_t total = buffer.frames();
  for (std::size_t b = 0; b < bins; ++b) {
    std::size_t start = (b * total) / bins;
    std::size_t end = std::max(start + 1, ((b + 1) * total) / bins);
    end = std::min(end, total);
    float mn = 1.0f;
    float mx = -1.0f;
    for (std::size_t i = start; i < end; ++i) {
      float m = 0.5f * (buffer.left[i] + buffer.right[i]);
      mn = std::min(mn, m);
      mx = std::max(mx, m);
    }
    peaks[b] = {mn, mx};
  }
  return peaks;
}

}  // namespace cratebridge
