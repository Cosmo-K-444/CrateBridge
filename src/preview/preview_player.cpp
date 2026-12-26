#include "preview/preview_player.hpp"

#include <algorithm>

#include "preview/audio_decoder.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/resampler.hpp"

namespace cratebridge {

PreviewPlayer::PreviewPlayer(PreviewCache& cache, AudioOutput& output)
    : cache_(cache), output_(output) {}

Error PreviewPlayer::load_and_prepare(RemoteSource& source, const Node& node,
                                      const WarpSettings& warp_settings,
                                      double manual_orig_bpm,
                                      const std::string& manual_orig_key,
                                      WarpStatusCallback status_cb) {
  stop();
  std::vector<std::uint8_t> raw;
  std::string raw_key = "raw:" + to_string(source.kind()) + ":" + node.id;
  if (!cache_.get(raw_key, raw)) {
    std::size_t to_read = static_cast<std::size_t>(
        node.size > 0 ? std::min<std::uint64_t>(node.size, 32ull * 1024ull * 1024ull)
                      : (32ull * 1024ull * 1024ull));
    auto r = source.read_range(node, 0, to_read);
    if (!r.ok()) return r.error;
    raw = std::move(r.value);
    cache_.put(raw_key, raw);
  }

  auto decoded = AudioDecoder::decode(raw, &meta_);
  if (!decoded.ok()) return decoded.error;

  SampleMusicalInfo sample_info = BpmKeyAnalyzer::analyze(
      node.name, meta_, decoded.value, manual_orig_bpm, manual_orig_key);

  WarpRequest req;
  req.bpm_warp_enabled = warp_settings.bpm_warp_enabled;
  req.pitch_warp_enabled = warp_settings.pitch_warp_enabled;
  req.engine = warp_engine_from_string(warp_settings.engine);
  req.sample_info = sample_info;
  req.target_bpm = warp_settings.target_bpm;
  req.target_key = warp_settings.target_key;

  auto warped = WarpEngine::process(decoded.value, req, &cache_, raw_key, status_cb);
  if (!warped.ok()) return warped.error;

  prepared_ = std::move(warped.value.audio);
  warp_readout_ = std::move(warped.value.readout);
  peaks_ = compute_waveform_peaks(prepared_, 128);
  position_sec_ = 0.0;
  return Error::success();
}

void PreviewPlayer::play() {
  if (prepared_.empty()) return;
  if (!output_.is_open()) {
    if (!output_.open_preferred().ok()) return;
  }
  auto dev = output_.active_device();
  StereoFloatBuffer out_buf = (prepared_.sample_rate != dev.sample_rate)
                                  ? resample_stereo(prepared_, dev.sample_rate)
                                  : prepared_;
  output_.write_stereo_float(out_buf, volume_);
  playing_ = true;
}

void PreviewPlayer::stop() { playing_ = false; }

void PreviewPlayer::seek(double position_sec) {
  position_sec_ = std::clamp(position_sec, 0.0, meta_.duration_sec);
}

void PreviewPlayer::set_loop(bool loop) { loop_ = loop; }
void PreviewPlayer::set_volume(float vol) { volume_ = std::clamp(vol, 0.0f, 1.0f); }

}  // namespace cratebridge
