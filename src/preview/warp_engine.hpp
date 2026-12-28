#pragma once

#include <functional>
#include <string>

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/preview_cache.hpp"

namespace cratebridge {

enum class WarpEngineKind {
  RubberBandR3,  // Default
  Signalsmith,   // Secondary manual option
};

std::string to_string(WarpEngineKind kind);
WarpEngineKind warp_engine_from_string(const std::string& s);

struct WarpRequest {
  bool bpm_warp_enabled = false;
  bool pitch_warp_enabled = false;
  WarpEngineKind engine = WarpEngineKind::RubberBandR3;
  SampleMusicalInfo sample_info;
  double target_bpm = 120.0;
  std::string target_key = "C";
  double manual_pitch_semitones = 0.0;
  bool simulate_r3_underrun = false;  // Used by unit tests for underrun path
};

struct LiveWarpParams {
  double time_ratio = 1.0;
  double semitone_shift = 0.0;
  bool do_bpm = false;
  bool do_pitch = false;
  bool skipped_low_confidence_bpm = false;
  bool skipped_low_confidence_key = false;
};

LiveWarpParams compute_live_warp_params(const SampleMusicalInfo& sample_info,
                                        bool bpm_warp_enabled,
                                        bool pitch_warp_enabled,
                                        double target_bpm,
                                        const std::string& target_key,
                                        double manual_pitch_semitones);

struct WarpReadout {
  bool warp_applied = false;
  bool single_pass = false;
  bool skipped_low_confidence = false;
  bool prerendered_to_cache = false;
  bool offer_manual_switch_to_signalsmith = false;
  std::string ui_indicator;  // e.g. "Rendering Warp..."
  std::string engine_used;
  double time_ratio = 1.0;
  double semitone_shift = 0.0;
  double orig_bpm = 0.0;
  double target_bpm = 120.0;
  std::string orig_key;
  std::string target_key;
  ValueSource bpm_source = ValueSource::Unknown;
  float bpm_confidence = 0.0f;
  ValueSource key_source = ValueSource::Unknown;
  float key_confidence = 0.0f;
};

struct WarpResult {
  StereoFloatBuffer audio;
  WarpReadout readout;
};

using WarpStatusCallback = std::function<void(const std::string& status_text)>;

// Unified Warp processor (UI label: "Warp"). Never silently switches engines.
class WarpEngine {
 public:
  static Result<WarpResult> process(const StereoFloatBuffer& input,
                                    const WarpRequest& req,
                                    PreviewCache* prerender_cache = nullptr,
                                    const std::string& cache_key_prefix = {},
                                    WarpStatusCallback status_cb = nullptr);
};

}  // namespace cratebridge
