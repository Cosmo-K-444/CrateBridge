#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "local/local_source.hpp"
#include "preview/audio_buffer.hpp"
#include "preview/audio_decoder.hpp"
#include "preview/waveform.hpp"
#include "stems/model_manager.hpp"
#include "stems/stem_types.hpp"

namespace cratebridge {

enum class StemsZoomAnchor {
  Playhead = 0,
  StartMarker = 1,
  EndMarker = 2,
};

struct StagedStem {
  std::string id;
  std::string label;
  std::string raw_cache_path;   // Pre-warp unbaked 32-bit float cache on disk
  StereoFloatBuffer baked;      // Warped + key-matched + gain-guarded stereo audio
  AudioMetadata baked_meta;
  std::vector<WaveformPeak> peaks;
  float playhead_ratio = 0.0f;
  float start_ratio = 0.0f;
  float end_ratio = 1.0f;
  float view_start = 0.0f;
  float view_end = 1.0f;
  StemsZoomAnchor zoom_anchor = StemsZoomAnchor::Playhead;
  bool discarded = false;
  bool saved = false;
  std::string last_saved_path;
};

struct StemSessionResult {
  std::string session_dir;
  std::string algorithm_id;
  std::vector<StagedStem> stems;
};

class StemPipeline {
 public:
  // Extracts [start_ratio, end_ratio] from input and applies a short linear
  // edge micro-fade (default 3 ms) at both ends to prevent click transients.
  static Result<StereoFloatBuffer> trim_stereo_range(const StereoFloatBuffer& input,
                                                     double start_ratio,
                                                     double end_ratio,
                                                     double edge_fade_sec = 0.003);

  // Writes and reads compact binary 32-bit stereo float cache files so raw
  // unwarped stems survive without re-running separation when Warp/BPM/Pitch change.
  static Error write_raw_stem_cache(const std::string& path, const StereoFloatBuffer& buf);
  static Result<StereoFloatBuffer> read_raw_stem_cache(const std::string& path);

  // Applies non-destructive clip-safe SignalsmithStretch baking using original
  // source SampleMusicalInfo + user Warp/BPM/Key/Pitch settings.
  static Result<StereoFloatBuffer> bake_stem_audio(const StereoFloatBuffer& raw_stem,
                                                   const StemBakeSettings& settings,
                                                   float clip_ceiling = 0.99f);

  // Resolves temporary staging root (<writable>/CrateBridge/tmp-stems or OS tmp)
  // and sweeps stale session directories created by previous runs.
  static std::string choose_temp_root(
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());
  static void sweep_stale_temp_dirs(
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());
  static void cleanup_session_dir(const std::string& session_dir);

  // Full separation pipeline: Trim [S, E] (3 ms fade) -> Separate -> Cache Raw -> Bake.
  static Result<StemSessionResult> run_separation(
      const StereoFloatBuffer& source_audio,
      double start_ratio,
      double end_ratio,
      const StemModelSpec& spec,
      const std::string& model_path,
      const StemBakeSettings& bake_settings,
      const std::string& temp_root,
      StemProgressCallback progress = nullptr,
      const OnnxStemOptions& onnx_options = {});

  // Re-bakes already-separated staged stems from raw disk cache on parameter changes
  // without re-running DSP/ONNX separation.
  static Error rebake_staged(std::vector<StagedStem>& stems,
                             const StemBakeSettings& bake_settings,
                             StemProgressCallback progress = nullptr);
};

}  // namespace cratebridge
