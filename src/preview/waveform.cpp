#include "preview/waveform.hpp"

#include <algorithm>
#include <cmath>

namespace cratebridge {

std::vector<WaveformPeak> compute_waveform_peaks_range(const StereoFloatBuffer& buffer,
                                                       std::size_t start_frame,
                                                       std::size_t end_frame,
                                                       std::size_t bins) {
  std::vector<WaveformPeak> peaks;
  if (bins == 0 || buffer.empty()) return peaks;

  const std::size_t total = buffer.frames();
  const std::size_t lo = std::min(start_frame, total);
  const std::size_t hi = std::min(std::max(end_frame, lo), total);
  const std::size_t span = hi - lo;
  if (span == 0) return peaks;

  peaks.resize(bins);
  for (std::size_t b = 0; b < bins; ++b) {
    std::size_t start = lo + (b * span) / bins;
    std::size_t end = lo + std::max<std::size_t>((b * span) / bins + 1, ((b + 1) * span) / bins);
    end = std::min(end, hi);
    if (start >= hi) start = hi - 1;
    if (end <= start) end = std::min(hi, start + 1);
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

std::vector<WaveformPeak> compute_waveform_peaks(const StereoFloatBuffer& buffer,
                                                 std::size_t bins) {
  return compute_waveform_peaks_range(buffer, 0, buffer.frames(), bins);
}

}  // namespace cratebridge
