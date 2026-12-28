#include "preview/warp_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <vector>

#if CRATEBRIDGE_HAVE_SIGNALSMITH
#include <signalsmith-stretch.h>
#endif

namespace cratebridge {

std::string to_string(WarpEngineKind kind) {
  (void)kind;
  return "signalsmith";
}

WarpEngineKind warp_engine_from_string(const std::string& s) {
  (void)s;
  return WarpEngineKind::Signalsmith;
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
  if (!bpm_warp_enabled) {
    // Locked rule: BPM & Pitch are tied to Warp — both bypass when Warp is OFF.
    return p;
  }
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

  // Single-pass warp invocation via Signalsmith Stretch.
  (void)status_cb;
  Result<StereoFloatBuffer> warped = run_signalsmith(input, time_ratio, semitones);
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
