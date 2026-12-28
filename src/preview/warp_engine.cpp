#include "preview/warp_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <vector>

#if CRATEBRIDGE_HAVE_RUBBERBAND
#include <rubberband/RubberBandStretcher.h>
#endif

#if CRATEBRIDGE_HAVE_SIGNALSMITH
#include <signalsmith-stretch.h>
#endif

namespace cratebridge {

std::string to_string(WarpEngineKind kind) {
  switch (kind) {
    case WarpEngineKind::RubberBandR3: return "rubberband_r3";
    case WarpEngineKind::Signalsmith: return "signalsmith";
  }
  return "rubberband_r3";
}

WarpEngineKind warp_engine_from_string(const std::string& s) {
  if (s == "signalsmith") return WarpEngineKind::Signalsmith;
  return WarpEngineKind::RubberBandR3;
}

namespace {

std::vector<std::uint8_t> serialize_buffer(const StereoFloatBuffer& buf) {
  std::size_t n = buf.frames();
  std::vector<std::uint8_t> bytes(4 + n * 2 * sizeof(float));
  std::uint32_t sr = buf.sample_rate;
  std::memcpy(bytes.data(), &sr, 4);
  if (n > 0) {
    std::memcpy(bytes.data() + 4, buf.left.data(), n * sizeof(float));
    std::memcpy(bytes.data() + 4 + n * sizeof(float), buf.right.data(), n * sizeof(float));
  }
  return bytes;
}

bool deserialize_buffer(const std::vector<std::uint8_t>& bytes, StereoFloatBuffer& out) {
  if (bytes.size() < 4) return false;
  std::uint32_t sr = 0;
  std::memcpy(&sr, bytes.data(), 4);
  std::size_t payload = bytes.size() - 4;
  if (payload % (2 * sizeof(float)) != 0) return false;
  std::size_t n = payload / (2 * sizeof(float));
  out.sample_rate = sr;
  out.left.resize(n);
  out.right.resize(n);
  if (n > 0) {
    std::memcpy(out.left.data(), bytes.data() + 4, n * sizeof(float));
    std::memcpy(out.right.data(), bytes.data() + 4 + n * sizeof(float), n * sizeof(float));
  }
  return true;
}

Result<StereoFloatBuffer> run_rubberband_r3(const StereoFloatBuffer& input,
                                            double time_ratio,
                                            double semitones) {
#if CRATEBRIDGE_HAVE_RUBBERBAND
  using RubberBand::RubberBandStretcher;
  auto opts = RubberBandStretcher::OptionProcessOffline |
              RubberBandStretcher::OptionEngineFiner |
              RubberBandStretcher::OptionTransientsCrisp;
  RubberBandStretcher stretcher(input.sample_rate, 2, opts, time_ratio,
                                std::pow(2.0, semitones / 12.0));
  stretcher.setExpectedInputDuration(input.frames());

  const float* study_ptrs[2] = {input.left.data(), input.right.data()};
  stretcher.study(study_ptrs, input.frames(), true);

  const float* proc_ptrs[2] = {input.left.data(), input.right.data()};
  stretcher.process(proc_ptrs, input.frames(), true);

  StereoFloatBuffer out;
  out.sample_rate = input.sample_rate;
  std::size_t block = 1024;
  std::vector<float> tmp_l(block), tmp_r(block);
  float* out_ptrs[2] = {tmp_l.data(), tmp_r.data()};
  int avail = 0;
  while ((avail = stretcher.available()) > 0) {
    std::size_t take = std::min<std::size_t>(block, static_cast<std::size_t>(avail));
    std::size_t got = stretcher.retrieve(out_ptrs, take);
    if (got == 0) break;
    out.left.insert(out.left.end(), tmp_l.begin(), tmp_l.begin() + static_cast<std::ptrdiff_t>(got));
    out.right.insert(out.right.end(), tmp_r.begin(), tmp_r.begin() + static_cast<std::ptrdiff_t>(got));
  }
  return Result<StereoFloatBuffer>::success(std::move(out));
#else
  (void)input;
  (void)time_ratio;
  (void)semitones;
  return Result<StereoFloatBuffer>::failure(
      Error::make(ErrorCode::Unsupported, "Rubber Band R3 not compiled in"));
#endif
}

Result<StereoFloatBuffer> run_signalsmith(const StereoFloatBuffer& input,
                                          double time_ratio,
                                          double semitones) {
#if CRATEBRIDGE_HAVE_SIGNALSMITH
  signalsmith::stretch::SignalsmithStretch<float> stretch;
  stretch.presetDefault(2, static_cast<float>(input.sample_rate));
  stretch.setTransposeSemitones(static_cast<float>(semitones));

  std::size_t in_frames = input.frames();
  std::size_t out_frames = std::max<std::size_t>(
      1, static_cast<std::size_t>(std::llround(static_cast<double>(in_frames) * time_ratio)));

  StereoFloatBuffer out;
  out.sample_rate = input.sample_rate;
  out.left.resize(out_frames, 0.0f);
  out.right.resize(out_frames, 0.0f);

  const float* in_ptrs[2] = {input.left.data(), input.right.data()};
  float* out_ptrs[2] = {out.left.data(), out.right.data()};
  stretch.process(in_ptrs, static_cast<int>(in_frames), out_ptrs, static_cast<int>(out_frames));
  return Result<StereoFloatBuffer>::success(std::move(out));
#else
  (void)input;
  (void)time_ratio;
  (void)semitones;
  return Result<StereoFloatBuffer>::failure(
      Error::make(ErrorCode::Unsupported, "Signalsmith Stretch not compiled in"));
#endif
}

}  // namespace

LiveWarpParams compute_live_warp_params(const SampleMusicalInfo& sample_info,
                                        bool bpm_warp_enabled,
                                        bool pitch_warp_enabled,
                                        double target_bpm,
                                        const std::string& target_key,
                                        double manual_pitch_semitones) {
  LiveWarpParams p;
  bool do_bpm = bpm_warp_enabled;
  bool do_key_pitch = pitch_warp_enabled;
  const bool has_manual_pitch = (std::abs(manual_pitch_semitones) > 0.001);

  bool bpm_low = do_bpm &&
                 sample_info.bpm_source != ValueSource::ManualOverride &&
                 (sample_info.bpm <= 0.0 ||
                  sample_info.bpm_confidence < kLowConfidenceThreshold);
  bool key_low = do_key_pitch &&
                 sample_info.key_source != ValueSource::ManualOverride &&
                 (sample_info.key.empty() ||
                  sample_info.key_confidence < kLowConfidenceThreshold);
  if (bpm_low) {
    do_bpm = false;
    p.skipped_low_confidence_bpm = true;
  }
  if (key_low) {
    do_key_pitch = false;
    p.skipped_low_confidence_key = true;
  }

  if (do_bpm && sample_info.bpm > 0.0 && target_bpm > 0.0) {
    p.time_ratio = std::clamp(sample_info.bpm / target_bpm, 0.25, 4.0);
  }
  if (do_key_pitch && !sample_info.key.empty() && !target_key.empty()) {
    p.semitone_shift += BpmKeyAnalyzer::semitone_shift_between(sample_info.key, target_key);
  }
  if (has_manual_pitch) {
    p.semitone_shift += manual_pitch_semitones;
  }
  p.semitone_shift = std::clamp(p.semitone_shift, -24.0, 24.0);
  p.do_bpm = do_bpm;
  p.do_pitch = do_key_pitch || has_manual_pitch;
  return p;
}

Result<WarpResult> WarpEngine::process(const StereoFloatBuffer& input,
                                       const WarpRequest& req,
                                       PreviewCache* prerender_cache,
                                       const std::string& cache_key_prefix,
                                       WarpStatusCallback status_cb) {
  WarpResult res;
  auto& r = res.readout;
  r.engine_used = to_string(req.engine);
  r.orig_bpm = req.sample_info.bpm;
  r.target_bpm = req.target_bpm;
  r.orig_key = req.sample_info.key;
  r.target_key = req.target_key;
  r.bpm_source = req.sample_info.bpm_source;
  r.bpm_confidence = req.sample_info.bpm_confidence;
  r.key_source = req.sample_info.key_source;
  r.key_confidence = req.sample_info.key_confidence;

  LiveWarpParams lp = compute_live_warp_params(
      req.sample_info, req.bpm_warp_enabled, req.pitch_warp_enabled,
      req.target_bpm, req.target_key, req.manual_pitch_semitones);
  r.skipped_low_confidence = lp.skipped_low_confidence_bpm || lp.skipped_low_confidence_key;

  bool do_bpm = lp.do_bpm;
  bool do_pitch = lp.do_pitch;
  if (!do_bpm && !do_pitch) {
    res.audio = input;
    return Result<WarpResult>::success(std::move(res));
  }

  double time_ratio = lp.time_ratio;
  double semitones = lp.semitone_shift;

  r.time_ratio = time_ratio;
  r.semitone_shift = semitones;
  r.single_pass = (do_bpm && do_pitch);

  std::ostringstream key_ss;
  key_ss << cache_key_prefix << "|eng=" << r.engine_used
         << "|tr=" << time_ratio << "|st=" << semitones;
  std::string cache_key = key_ss.str();

  // Check pre-rendered cache first.
  if (prerender_cache && !cache_key_prefix.empty()) {
    std::vector<std::uint8_t> cached;
    if (prerender_cache->get(cache_key, cached) && deserialize_buffer(cached, res.audio)) {
      r.warp_applied = true;
      r.prerendered_to_cache = true;
      return Result<WarpResult>::success(std::move(res));
    }
  }

  // R3 CPU underrun behavior (D15): pre-render to local cache with brief
  // "Rendering Warp..." indicator and offer one-tap manual switch to Signalsmith.
  // Never silently switch engines.
  if (req.engine == WarpEngineKind::RubberBandR3 &&
      (req.simulate_r3_underrun || prerender_cache != nullptr)) {
    r.ui_indicator = "Rendering Warp...";
    if (status_cb) status_cb(r.ui_indicator);
    if (req.simulate_r3_underrun) {
      r.offer_manual_switch_to_signalsmith = true;
    }
  }

  // Single-pass warp invocation (no double processing when both BPM & Pitch enabled).
  Result<StereoFloatBuffer> warped = (req.engine == WarpEngineKind::RubberBandR3)
                                         ? run_rubberband_r3(input, time_ratio, semitones)
                                         : run_signalsmith(input, time_ratio, semitones);
  if (!warped.ok()) {
    return Result<WarpResult>::failure(warped.error);
  }

  res.audio = std::move(warped.value);
  r.warp_applied = true;
  if (prerender_cache && !cache_key_prefix.empty()) {
    prerender_cache->put(cache_key, serialize_buffer(res.audio));
    r.prerendered_to_cache = true;
  }
  return Result<WarpResult>::success(std::move(res));
}

}  // namespace cratebridge
