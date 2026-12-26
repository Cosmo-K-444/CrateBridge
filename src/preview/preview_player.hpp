#pragma once

#include <atomic>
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
  static constexpr float kDefaultVolume = 0.28f;

  PreviewPlayer(PreviewCache& cache, AudioOutput& output);

  Error load_and_prepare(RemoteSource& source, const Node& node,
                         const WarpSettings& warp_settings,
                         double manual_orig_bpm = 0.0,
                         const std::string& manual_orig_key = {},
                         WarpStatusCallback status_cb = nullptr);

  void play();
  void stop();
  void clear_stop_request() { stop_requested_.store(false); }
  bool stop_requested() const { return stop_requested_.load(); }
  void seek(double position_sec);
  void set_loop(bool loop);
  void set_volume(float vol);

  bool is_playing() const { return playing_.load(); }
  bool is_looping() const { return loop_.load(); }
  double position_sec() const { return position_sec_.load(); }
  float volume() const { return volume_.load(); }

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
  std::atomic<bool> playing_{false};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> loop_{false};
  std::atomic<double> position_sec_{0.0};
  std::atomic<float> volume_{kDefaultVolume};
};

}  // namespace cratebridge
