#include "stems/dsp_separator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <vector>

namespace cratebridge {

namespace {

constexpr double kPi = 3.14159265358979323846;

void fft_radix2(std::vector<std::complex<float>>& a, bool inverse) {
  const std::size_t n = a.size();
  for (std::size_t i = 1, j = 0; i < n; ++i) {
    std::size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (std::size_t len = 2; len <= n; len <<= 1) {
    const double ang = 2.0 * kPi / static_cast<double>(len) * (inverse ? 1.0 : -1.0);
    const std::complex<float> wlen(static_cast<float>(std::cos(ang)),
                                   static_cast<float>(std::sin(ang)));
    for (std::size_t i = 0; i < n; i += len) {
      std::complex<float> w(1.0f, 0.0f);
      const std::size_t half = len >> 1;
      for (std::size_t j = 0; j < half; ++j) {
        const std::complex<float> u = a[i + j];
        const std::complex<float> v = a[i + j + half] * w;
        a[i + j] = u + v;
        a[i + j + half] = u - v;
        w *= wlen;
      }
    }
  }
  if (inverse) {
    const float inv_n = 1.0f / static_cast<float>(n);
    for (auto& x : a) x *= inv_n;
  }
}

float median_of_vec(std::vector<float>& vals) {
  if (vals.empty()) return 0.0f;
  const std::size_t mid = vals.size() / 2;
  std::nth_element(vals.begin(), vals.begin() + static_cast<std::ptrdiff_t>(mid), vals.end());
  return vals[mid];
}

}  // namespace

Result<SeparationOutput> separate_fast_dsp(const StereoFloatBuffer& input,
                                           StemProgressCallback progress) {
  if (input.empty() || input.sample_rate == 0) {
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::InvalidPath, "Cannot separate empty audio buffer"));
  }
  if (progress && !progress(0.02f, "Analyzing spectrum")) {
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::Cancelled, "Separation cancelled"));
  }

  constexpr std::size_t kFft = 2048;
  constexpr std::size_t kHop = 512;
  constexpr std::size_t kBins = kFft / 2 + 1;

  const std::size_t in_frames = input.frames();
  const std::size_t pad_head = kFft / 2;
  const std::size_t padded_total = pad_head + in_frames + kFft;

  std::vector<float> win(kFft, 0.0f);
  for (std::size_t i = 0; i < kFft; ++i) {
    const double s = std::sin(kPi * (static_cast<double>(i) + 0.5) / static_cast<double>(kFft));
    win[i] = static_cast<float>(s);  // Sine window: WOLA sum of squares = 2.0 (at 4x overlap).
  }

  std::vector<float> in_l(padded_total, 0.0f);
  std::vector<float> in_r(padded_total, 0.0f);
  std::copy(input.left.begin(), input.left.end(), in_l.begin() + static_cast<std::ptrdiff_t>(pad_head));
  std::copy(input.right.begin(), input.right.end(), in_r.begin() + static_cast<std::ptrdiff_t>(pad_head));

  std::vector<std::size_t> starts;
  for (std::size_t s = 0; s + kFft <= padded_total; s += kHop) {
    starts.push_back(s);
  }
  const std::size_t num_frames = starts.size();
  if (num_frames == 0) {
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::IoError, "Audio buffer too short for STFT separation"));
  }

  std::vector<std::complex<float>> spec_l(num_frames * kBins);
  std::vector<std::complex<float>> spec_r(num_frames * kBins);
  std::vector<float> mid_mag(num_frames * kBins, 0.0f);
  std::vector<float> side_mag(num_frames * kBins, 0.0f);

  std::vector<std::complex<float>> fft_l(kFft);
  std::vector<std::complex<float>> fft_r(kFft);

  for (std::size_t t = 0; t < num_frames; ++t) {
    if ((t & 7u) == 0u && progress &&
        !progress(0.05f + 0.35f * static_cast<float>(t) / static_cast<float>(num_frames),
                  "Computing STFT")) {
      return Result<SeparationOutput>::failure(
          Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }
    const std::size_t st = starts[t];
    for (std::size_t n = 0; n < kFft; ++n) {
      fft_l[n] = std::complex<float>(in_l[st + n] * win[n], 0.0f);
      fft_r[n] = std::complex<float>(in_r[st + n] * win[n], 0.0f);
    }
    fft_radix2(fft_l, false);
    fft_radix2(fft_r, false);

    for (std::size_t b = 0; b < kBins; ++b) {
      spec_l[t * kBins + b] = fft_l[b];
      spec_r[t * kBins + b] = fft_r[b];
      const std::complex<float> m = 0.5f * (fft_l[b] + fft_r[b]);
      const std::complex<float> sd = 0.5f * (fft_l[b] - fft_r[b]);
      mid_mag[t * kBins + b] = std::abs(m);
      side_mag[t * kBins + b] = std::abs(sd);
    }
  }

  // Frequency weighting: attenuate sub-bass (<160 Hz) and air (>9.5 kHz) from Vocals mask
  // so kick/bass fundamentals stay firmly inside Inst.
  const double bin_hz = static_cast<double>(input.sample_rate) / static_cast<double>(kFft);
  std::vector<float> vocal_band(kBins, 1.0f);
  for (std::size_t b = 0; b < kBins; ++b) {
    const double hz = static_cast<double>(b) * bin_hz;
    if (hz < 110.0) {
      vocal_band[b] = 0.05f;
    } else if (hz < 220.0) {
      vocal_band[b] = static_cast<float>(0.05 + 0.95 * (hz - 110.0) / 110.0);
    } else if (hz > 11000.0) {
      vocal_band[b] = 0.25f;
    } else if (hz > 7500.0) {
      vocal_band[b] = static_cast<float>(1.0 - 0.75 * (hz - 7500.0) / 3500.0);
    }
  }

  // HPSS median filtering on Mid magnitude + Mid/Side center soft mask.
  constexpr int kTimeRad = 4;  // 9-frame temporal median -> harmonic component
  constexpr int kFreqRad = 4;  // 9-bin frequency median -> percussive component
  std::vector<float> scratch;
  scratch.reserve(16);

  std::vector<float> voc_l_acc(padded_total, 0.0f);
  std::vector<float> voc_r_acc(padded_total, 0.0f);
  std::vector<float> win_sq_acc(padded_total, 0.0f);

  for (std::size_t t = 0; t < num_frames; ++t) {
    if ((t & 7u) == 0u && progress &&
        !progress(0.42f + 0.53f * static_cast<float>(t) / static_cast<float>(num_frames),
                  "Separating stems (Fast DSP)")) {
      return Result<SeparationOutput>::failure(
          Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }

    std::fill(fft_l.begin(), fft_l.end(), std::complex<float>(0.0f, 0.0f));
    std::fill(fft_r.begin(), fft_r.end(), std::complex<float>(0.0f, 0.0f));

    for (std::size_t b = 0; b < kBins; ++b) {
      const float m_val = mid_mag[t * kBins + b];
      const float s_val = side_mag[t * kBins + b];

      // Temporal median -> harmonic estimate
      scratch.clear();
      const int t_lo = std::max(0, static_cast<int>(t) - kTimeRad);
      const int t_hi = std::min(static_cast<int>(num_frames) - 1, static_cast<int>(t) + kTimeRad);
      for (int tt = t_lo; tt <= t_hi; ++tt) {
        scratch.push_back(mid_mag[static_cast<std::size_t>(tt) * kBins + b]);
      }
      const float harm = median_of_vec(scratch);

      // Frequency median -> percussive estimate
      scratch.clear();
      const int b_lo = std::max(0, static_cast<int>(b) - kFreqRad);
      const int b_hi = std::min(static_cast<int>(kBins) - 1, static_cast<int>(b) + kFreqRad);
      for (int bb = b_lo; bb <= b_hi; ++bb) {
        scratch.push_back(mid_mag[t * kBins + static_cast<std::size_t>(bb)]);
      }
      const float perc = median_of_vec(scratch);

      const float h2 = harm * harm;
      const float p2 = perc * perc;
      const float hpss_mask = (h2 + p2 > 1e-12f) ? (h2 / (h2 + p2)) : 0.5f;

      const float m2 = m_val * m_val;
      const float s2 = s_val * s_val;
      const float center_mask = (m2 + 1.4f * s2 > 1e-12f) ? (m2 / (m2 + 1.4f * s2)) : 0.5f;

      const float v_mask = std::clamp(hpss_mask * center_mask * vocal_band[b], 0.0f, 1.0f);
      const std::complex<float> vl = spec_l[t * kBins + b] * v_mask;
      const std::complex<float> vr = spec_r[t * kBins + b] * v_mask;
      fft_l[b] = vl;
      fft_r[b] = vr;
      if (b > 0 && b < kBins - 1) {
        fft_l[kFft - b] = std::conj(vl);
        fft_r[kFft - b] = std::conj(vr);
      }
    }

    fft_radix2(fft_l, true);
    fft_radix2(fft_r, true);

    const std::size_t st = starts[t];
    for (std::size_t n = 0; n < kFft; ++n) {
      voc_l_acc[st + n] += fft_l[n].real() * win[n];
      voc_r_acc[st + n] += fft_r[n].real() * win[n];
      win_sq_acc[st + n] += win[n] * win[n];
    }
  }

  SeparatedStem vocals;
  vocals.id = "vocals";
  vocals.label = "Vocals";
  vocals.audio.sample_rate = input.sample_rate;
  vocals.audio.left.resize(in_frames, 0.0f);
  vocals.audio.right.resize(in_frames, 0.0f);

  SeparatedStem inst;
  inst.id = "inst";
  inst.label = "Inst";
  inst.audio.sample_rate = input.sample_rate;
  inst.audio.left.resize(in_frames, 0.0f);
  inst.audio.right.resize(in_frames, 0.0f);

  for (std::size_t i = 0; i < in_frames; ++i) {
    const std::size_t p = pad_head + i;
    const float denom = std::max(1e-4f, win_sq_acc[p]);
    const float vl = std::clamp(voc_l_acc[p] / denom, -1.0f, 1.0f);
    const float vr = std::clamp(voc_r_acc[p] / denom, -1.0f, 1.0f);
    vocals.audio.left[i] = vl;
    vocals.audio.right[i] = vr;
    // Exact complement keeps Vocals + Inst summing back cleanly to the trimmed source.
    inst.audio.left[i] = std::clamp(input.left[i] - vl, -1.0f, 1.0f);
    inst.audio.right[i] = std::clamp(input.right[i] - vr, -1.0f, 1.0f);
  }

  if (progress) progress(1.0f, "Separation complete");

  SeparationOutput out;
  out.stems.push_back(std::move(vocals));
  out.stems.push_back(std::move(inst));
  return Result<SeparationOutput>::success(std::move(out));
}

}  // namespace cratebridge
