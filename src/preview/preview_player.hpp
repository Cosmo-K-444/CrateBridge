#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/app_state.hpp"
#include "core/error.hpp"
#include "core/remote_source.hpp"
#include "preview/alsa_output.hpp"
#include "preview/audio_buffer.hpp"
#include "preview/preview_cache.hpp"
#include "preview/warp_engine.hpp"
#include "preview/waveform.hpp"

namespace cratebridge {

class PreviewPlayer {
 public:
  PreviewPlayer(PreviewCache& cache, AudioOutput& output);

  Error load_and_prepare(RemoteSource& source, const Node& node,
                         const WarpSettings& warp_settings,
                         double manual_orig_bpm = 0.0,
                         const std::string& manual_orig_key = {},
                         WarpStatusCallback status_cb = nullptr);

  void play();
  void stop();
  void seek(double position_sec);
  void set_loop(bool loop);
  void set_volume(float vol);

  bool is_playing() const { return playing_; }
  bool is_looping() const { return loop_; }
  double position_sec() const { return position_sec_; }
  float volume() const { return volume_; }

  const AudioMetadata& metadata() const { return meta_; }
  const WarpReadout& warp_readout() const { return warp_readout_; }
  const std::vector<WaveformPeak>& waveform() const { return peaks_; }
  const StereoFloatBuffer& prepared_audio() const { return prepared_; }

 private:
  PreviewCache& cache_;
  AudioOutput& output_;
  AudioMetadata meta_{};
  WarpReadout warp_readout_{};
  std::vector<WaveformPeak> peaks_;
  StereoFloatBuffer prepared_{};
  bool playing_ = false;
  bool loop_ = false;
  double position_sec_ = 0.0;
  float volume_ = 0.8f;
};

}  // namespace cratebridge
