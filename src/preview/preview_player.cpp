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
  stop_requested_.store(false);
  playing_.store(false);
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
  if (stop_requested_.load()) {
    return Error::make(ErrorCode::Cancelled, "Preview cancelled");
  }

  auto decoded = AudioDecoder::decode(raw, &meta_);
  if (!decoded.ok()) return decoded.error;
  if (stop_requested_.load()) {
    return Error::make(ErrorCode::Cancelled, "Preview cancelled");
  }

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
  position_sec_.store(0.0);
  return Error::success();
}

void PreviewPlayer::play() {
  if (prepared_.empty() || stop_requested_.load()) {
    playing_.store(false);
    return;
  }
  if (!output_.is_open()) {
    if (!output_.open_preferred().ok()) {
      playing_.store(false);
      return;
    }
  }
  auto dev = output_.active_device();
  const std::uint32_t out_rate = (dev.sample_rate > 0) ? dev.sample_rate : prepared_.sample_rate;
  StereoFloatBuffer out_buf = (prepared_.sample_rate != out_rate)
                                  ? resample_stereo(prepared_, out_rate)
                                  : prepared_;
  const std::size_t total_frames = out_buf.frames();
  if (total_frames == 0) {
    playing_.store(false);
    return;
  }

  // Stream in small chunks so live Vol slider changes and Stop apply within ~23 ms.
  constexpr std::size_t kChunkFrames = 1024;
  playing_.store(true);
  do {
    std::size_t offset = static_cast<std::size_t>(
        std::clamp(position_sec_.load(), 0.0, static_cast<double>(total_frames) / out_rate) * out_rate);
    if (offset >= total_frames) offset = 0;

    StereoFloatBuffer chunk;
    chunk.sample_rate = out_rate;
    while (offset < total_frames) {
      if (stop_requested_.load()) {
        output_.stop_immediate();
        playing_.store(false);
        return;
      }
      const std::size_t n = std::min<std::size_t>(kChunkFrames, total_frames - offset);
      chunk.left.assign(out_buf.left.begin() + static_cast<std::ptrdiff_t>(offset),
                        out_buf.left.begin() + static_cast<std::ptrdiff_t>(offset + n));
      chunk.right.assign(out_buf.right.begin() + static_cast<std::ptrdiff_t>(offset),
                         out_buf.right.begin() + static_cast<std::ptrdiff_t>(offset + n));
      const float gain = perceptual_gain(volume_.load());
      if (!output_.write_stereo_float(chunk, gain).ok()) {
        playing_.store(false);
        return;
      }
      offset += n;
      position_sec_.store(static_cast<double>(offset) / static_cast<double>(out_rate));
    }
    position_sec_.store(0.0);
  } while (loop_.load() && !stop_requested_.load());

  playing_.store(false);
}

void PreviewPlayer::stop() {
  stop_requested_.store(true);
  playing_.store(false);
}

void PreviewPlayer::seek(double position_sec) {
  position_sec_.store(std::clamp(position_sec, 0.0, meta_.duration_sec));
}

void PreviewPlayer::set_loop(bool loop) { loop_.store(loop); }
void PreviewPlayer::set_volume(float vol) { volume_.store(std::clamp(vol, 0.0f, 1.0f)); }

}  // namespace cratebridge
