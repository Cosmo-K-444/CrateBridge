#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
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
                         WarpStatusCallback status_cb = nullptr,
                         double manual_pitch_semitones = 0.0);

  // Re-prepares metadata/warp readout from the already-decoded raw buffer.
  Error rerender_from_loaded(const WarpSettings& warp_settings,
                             double manual_pitch_semitones,
                             WarpStatusCallback status_cb = nullptr);

  // Loads a pre-decoded/baked in-memory buffer directly (e.g. Stems solo audition).
  Error load_memory_buffer(const std::string& node_id, StereoFloatBuffer buf,
                           const SampleMusicalInfo& info,
                           const WarpSettings& warp_settings,
                           double manual_pitch_semitones = 0.0);

  // Updates live warp parameters atomically (applied immediately in Signalsmith stream).
  void set_live_warp(const WarpSettings& warp_settings, double manual_pitch_semitones);

  // Restricts playback & loop wrap to [start_ratio, end_ratio] within [0, 1].
  void set_playback_region_ratios(double start_ratio, double end_ratio);
  void clear_playback_region() { set_playback_region_ratios(0.0, 1.0); }
  std::pair<double, double> playback_region_ratios() const {
    return {region_start_ratio_.load(), region_end_ratio_.load()};
  }

  void play();
  void play_from_ratio(double ratio);
  void stop();
  void clear_stop_request() { stop_requested_.store(false); }
  bool stop_requested() const { return stop_requested_.load(); }
  void seek(double position_sec);
  void set_loop(bool loop);
  void set_volume(float vol);

  bool is_playing() const { return playing_.load(); }
  bool is_looping() const { return loop_.load(); }
  double position_sec() const { return position_sec_.load(); }
  double position_ratio() const;
  float volume() const { return volume_.load(); }
  std::string loaded_node_id() const { return loaded_node_id_; }
  void clear_loaded_node() { loaded_node_id_.clear(); position_sec_.store(0.0); }
  void release_loaded_audio();
  void set_audio_disabled(bool disabled) { audio_disabled_.store(disabled); }
  bool is_audio_disabled() const { return audio_disabled_.load(); }
  bool has_loaded_audio() const { return !raw_decoded_.empty(); }

  const AudioMetadata& metadata() const { return meta_; }
  const WarpReadout& warp_readout() const { return warp_readout_; }
  const SampleMusicalInfo& sample_info() const { return sample_info_; }
  const std::vector<WaveformPeak>& waveform() const { return peaks_; }
  const StereoFloatBuffer& raw_decoded() const { return raw_decoded_; }
  const StereoFloatBuffer& prepared_audio() const { return prepared_; }

 private:
  void play_signalsmith_stream(const StereoFloatBuffer& raw_at_rate, std::uint32_t out_rate);
  void play_prerendered_buffer(const StereoFloatBuffer& out_buf, std::uint32_t out_rate);
  void play_silent_clock(double dur_sec);

  PreviewCache& cache_;
  AudioOutput& output_;
  AudioMetadata meta_{};
  SampleMusicalInfo sample_info_{};
  WarpReadout warp_readout_{};
  std::vector<WaveformPeak> peaks_;
  std::string loaded_node_id_;
  std::string loaded_cache_key_;
  StereoFloatBuffer raw_decoded_{};
  StereoFloatBuffer prepared_{};

  std::mutex live_mutex_;
  WarpSettings live_warp_{};
  double live_manual_pitch_semitones_ = 0.0;
  std::atomic<std::uint64_t> live_warp_gen_{0};

  std::atomic<bool> playing_{false};
  std::atomic<bool> audio_disabled_{false};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> loop_{false};
  std::atomic<bool> seek_pending_{false};
  std::atomic<double> seek_target_sec_{0.0};
  std::atomic<double> position_sec_{0.0};
  std::atomic<double> region_start_ratio_{0.0};
  std::atomic<double> region_end_ratio_{1.0};
  std::atomic<float> volume_{kDefaultVolume};
};

}  // namespace cratebridge
