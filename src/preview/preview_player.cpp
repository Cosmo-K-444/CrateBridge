#include "preview/preview_player.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>

#include "core/logger.hpp"
#include "preview/audio_decoder.hpp"
#include "preview/bpm_key_analyzer.hpp"
#include "preview/resampler.hpp"

#if CRATEBRIDGE_HAVE_SIGNALSMITH
#include <signalsmith-stretch.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

PreviewPlayer::PreviewPlayer(PreviewCache& cache, AudioOutput& output)
    : cache_(cache), output_(output) {}

double PreviewPlayer::position_ratio() const {
  if (meta_.duration_sec <= 0.0) return 0.0;
  return std::clamp(position_sec_.load() / meta_.duration_sec, 0.0, 1.0);
}

void PreviewPlayer::set_playback_region_ratios(double start_ratio, double end_ratio) {
  double s = std::clamp(start_ratio, 0.0, 1.0);
  double e = std::clamp(end_ratio, 0.0, 1.0);
  if (e <= s + 1e-4) {
    s = 0.0;
    e = 1.0;
  }
  region_start_ratio_.store(s);
  region_end_ratio_.store(e);
}

Error PreviewPlayer::load_memory_buffer(const std::string& node_id,
                                          StereoFloatBuffer buf,
                                          const SampleMusicalInfo& info,
                                          const WarpSettings& warp_settings,
                                          double manual_pitch_semitones) {
  if (buf.sample_rate == 0 || buf.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Empty audio buffer");
  }
  stop_requested_.store(false);
  playing_.store(false);
  seek_pending_.store(false);
  clear_playback_region();

  meta_ = AudioMetadata{};
  meta_.sample_rate = buf.sample_rate;
  meta_.channels = 2;
  meta_.bit_depth = 24;
  meta_.frame_count = buf.frames();
  meta_.duration_sec = static_cast<double>(buf.frames()) / static_cast<double>(buf.sample_rate);
  loaded_node_id_ = node_id;
  loaded_cache_key_ = "mem:" + node_id;
  raw_decoded_ = std::move(buf);
  prepared_ = StereoFloatBuffer{};
  sample_info_ = info;
  peaks_ = compute_waveform_peaks(raw_decoded_, 512);
  set_live_warp(warp_settings, manual_pitch_semitones);
  warp_readout_ = WarpReadout{};
  position_sec_.store(0.0);
  return Error::success();
}

void PreviewPlayer::set_live_warp(const WarpSettings& warp_settings,
                                  double manual_pitch_semitones) {
  {
    std::lock_guard<std::mutex> lock(live_mutex_);
    live_warp_ = warp_settings;
    live_manual_pitch_semitones_ = std::clamp(manual_pitch_semitones, -24.0, 24.0);
  }
  live_warp_gen_.fetch_add(1);
}

Error PreviewPlayer::load_and_prepare(RemoteSource& source, const Node& node,
                                      const WarpSettings& warp_settings,
                                      double manual_orig_bpm,
                                      const std::string& manual_orig_key,
                                      WarpStatusCallback status_cb,
                                      double manual_pitch_semitones) {
  stop_requested_.store(false);
  playing_.store(false);
  seek_pending_.store(false);
  clear_playback_region();

  // Stream remote/local audio via async pipelined read_to_file() to a temp file
  // (fast 6x pipelined smb2_pread_async on SMB), decode, and immediately unlink.
  std::error_code ec;
  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path tmp_path = fs::temp_directory_path(ec) /
                      ("cb_prev_" + std::to_string(stamp) + ".tmp");
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot resolve temp preview directory");
  }

  Error rf_err = source.read_to_file(node, tmp_path.string(), node.size);
  if (!rf_err.ok()) {
    fs::remove(tmp_path, ec);
    return rf_err;
  }
  if (stop_requested_.load()) {
    fs::remove(tmp_path, ec);
    return Error::make(ErrorCode::Cancelled, "Preview cancelled");
  }

  std::ifstream ifs(tmp_path, std::ios::binary);
  std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
  ifs.close();
  fs::remove(tmp_path, ec);

  if (raw.empty()) {
    return Error::make(ErrorCode::IoError, "Empty audio file");
  }
  if (stop_requested_.load()) {
    return Error::make(ErrorCode::Cancelled, "Preview cancelled");
  }

  auto decoded = AudioDecoder::decode(raw, &meta_);
  if (!decoded.ok()) return decoded.error;
  if (stop_requested_.load()) {
    return Error::make(ErrorCode::Cancelled, "Preview cancelled");
  }

  loaded_node_id_ = node.id;
  loaded_cache_key_ = "raw:" + to_string(source.kind()) + ":" + node.id;
  raw_decoded_ = std::move(decoded.value);
  sample_info_ = BpmKeyAnalyzer::analyze(
      node.name, meta_, raw_decoded_, manual_orig_bpm, manual_orig_key);
  peaks_ = compute_waveform_peaks(raw_decoded_, 512);
  set_live_warp(warp_settings, manual_pitch_semitones);

  // When Signalsmith is selected, real-time streaming runs inside play() directly
  // from raw_decoded_ (zero upfront render pause, zero-pause live BPM/Pitch updates).
  if (warp_engine_from_string(warp_settings.engine) == WarpEngineKind::Signalsmith) {
    LiveWarpParams lp = compute_live_warp_params(
        sample_info_, warp_settings.bpm_warp_enabled, warp_settings.pitch_warp_enabled,
        warp_settings.target_bpm, warp_settings.target_key, manual_pitch_semitones);
    prepared_ = StereoFloatBuffer{};
    warp_readout_ = WarpReadout{};
    warp_readout_.engine_used = "signalsmith";
    warp_readout_.orig_bpm = sample_info_.bpm;
    warp_readout_.target_bpm = warp_settings.target_bpm;
    warp_readout_.orig_key = sample_info_.key;
    warp_readout_.target_key = warp_settings.target_key;
    warp_readout_.bpm_source = sample_info_.bpm_source;
    warp_readout_.bpm_confidence = sample_info_.bpm_confidence;
    warp_readout_.key_source = sample_info_.key_source;
    warp_readout_.key_confidence = sample_info_.key_confidence;
    warp_readout_.time_ratio = lp.time_ratio;
    warp_readout_.semitone_shift = lp.semitone_shift;
    warp_readout_.warp_applied = lp.do_bpm || lp.do_pitch;
    warp_readout_.skipped_low_confidence =
        lp.skipped_low_confidence_bpm || lp.skipped_low_confidence_key;
    position_sec_.store(0.0);
    {
      char logbuf[256];
      const std::string base_name = fs::path(node.name).filename().string();
      std::snprintf(logbuf, sizeof(logbuf),
                    "file=%s key=%s src=%s conf=%.2f target=%s semi=%.2f",
                    base_name.empty() ? "(none)" : base_name.c_str(),
                    sample_info_.key.empty() ? "(none)" : sample_info_.key.c_str(),
                    to_string(sample_info_.key_source).c_str(),
                    static_cast<double>(sample_info_.key_confidence),
                    warp_settings.target_key.empty() ? "C" : warp_settings.target_key.c_str(),
                    lp.semitone_shift);
      Logger::instance().log(LogLevel::Info, "warp", logbuf);
    }
    return Error::success();
  }

  return rerender_from_loaded(warp_settings, manual_pitch_semitones, status_cb);
}

Error PreviewPlayer::rerender_from_loaded(const WarpSettings& warp_settings,
                                          double manual_pitch_semitones,
                                          WarpStatusCallback status_cb) {
  if (raw_decoded_.empty()) {
    return Error::make(ErrorCode::NotFound, "No loaded audio to warp");
  }
  set_live_warp(warp_settings, manual_pitch_semitones);

  WarpRequest req;
  req.bpm_warp_enabled = warp_settings.bpm_warp_enabled;
  req.pitch_warp_enabled = warp_settings.pitch_warp_enabled;
  req.engine = warp_engine_from_string(warp_settings.engine);
  req.sample_info = sample_info_;
  req.target_bpm = warp_settings.target_bpm;
  req.target_key = warp_settings.target_key;
  req.manual_pitch_semitones = manual_pitch_semitones;

  auto warped = WarpEngine::process(raw_decoded_, req, &cache_, loaded_cache_key_, status_cb);
  if (!warped.ok()) return warped.error;

  prepared_ = std::move(warped.value.audio);
  warp_readout_ = std::move(warped.value.readout);
  return Error::success();
}

void PreviewPlayer::play_from_ratio(double ratio) {
  double r = std::clamp(ratio, 0.0, 1.0);
  position_sec_.store(r * meta_.duration_sec);
  seek_pending_.store(false);
  play();
}

void PreviewPlayer::play() {
  if (raw_decoded_.empty() && prepared_.empty()) {
    playing_.store(false);
    return;
  }
  if (stop_requested_.load()) {
    playing_.store(false);
    return;
  }
  if (audio_disabled_.load()) {
    // Overlay mode stays audio-silent while MPC owns real-time ALSA output.
    double dur_sec = meta_.duration_sec;
    if (dur_sec <= 0.0) {
      const StereoFloatBuffer& ref = raw_decoded_.empty() ? prepared_ : raw_decoded_;
      if (ref.sample_rate > 0 && !ref.empty()) {
        dur_sec = static_cast<double>(ref.frames()) / static_cast<double>(ref.sample_rate);
      }
    }
    play_silent_clock(dur_sec);
    return;
  }
  if (!output_.is_open()) {
    Error open_err = output_.open_preferred();
    {
      static std::mutex log_mu;
      static std::string last_open_err;
      std::lock_guard<std::mutex> lock(log_mu);
      const std::string cur = open_err.ok() ? std::string() : open_err.message;
      if (cur != last_open_err) {
        last_open_err = cur;
        if (!cur.empty()) {
          Logger::instance().log(LogLevel::Warn, "audio",
                                 "output open failed (silent fallback): " + cur);
        }
      }
    }
    if (!open_err.ok()) {
      // Keep visual playhead, seek, loop, and BPM readout responsive when audio
      // output is unavailable or busy (e.g., MPC holds exclusive ALSA device).
      double dur_sec = meta_.duration_sec;
      if (dur_sec <= 0.0) {
        const StereoFloatBuffer& ref = raw_decoded_.empty() ? prepared_ : raw_decoded_;
        if (ref.sample_rate > 0 && !ref.empty()) {
          dur_sec = static_cast<double>(ref.frames()) / static_cast<double>(ref.sample_rate);
        }
      }
      play_silent_clock(dur_sec);
      return;
    }
  }
  auto dev = output_.active_device();
  const std::uint32_t out_rate = (dev.sample_rate > 0)
                                     ? dev.sample_rate
                                     : (raw_decoded_.empty() ? prepared_.sample_rate
                                                             : raw_decoded_.sample_rate);

  WarpSettings ws;
  {
    std::lock_guard<std::mutex> lock(live_mutex_);
    ws = live_warp_;
  }
  if (warp_engine_from_string(ws.engine) == WarpEngineKind::Signalsmith &&
      !raw_decoded_.empty()) {
    StereoFloatBuffer raw_at_rate = (raw_decoded_.sample_rate != out_rate)
                                        ? resample_stereo(raw_decoded_, out_rate)
                                        : raw_decoded_;
    play_signalsmith_stream(raw_at_rate, out_rate);
    output_.close();
    return;
  }

  StereoFloatBuffer out_buf = (prepared_.sample_rate != out_rate)
                                  ? resample_stereo(prepared_, out_rate)
                                  : prepared_;
  play_prerendered_buffer(out_buf, out_rate);
  output_.close();
}

void PreviewPlayer::play_silent_clock(double dur_sec) {
  if (dur_sec <= 0.0) {
    playing_.store(false);
    return;
  }
  using clock = std::chrono::steady_clock;
  playing_.store(true);
  do {
    const double reg_s = std::clamp(region_start_ratio_.load(), 0.0, 1.0) * dur_sec;
    const double reg_e_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0) * dur_sec;
    const double reg_e = (reg_e_raw > reg_s + 1e-4) ? reg_e_raw : dur_sec;
    double pos = std::clamp(position_sec_.load(), reg_s, reg_e);
    if (pos >= reg_e - 1e-4) pos = reg_s;
    position_sec_.store(pos);
    auto prev = clock::now();
    while (true) {
      const double cur_s = std::clamp(region_start_ratio_.load(), 0.0, 1.0) * dur_sec;
      const double cur_e_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0) * dur_sec;
      const double cur_e = (cur_e_raw > cur_s + 1e-4) ? cur_e_raw : dur_sec;
      if (pos >= cur_e) break;

      if (stop_requested_.load()) {
        playing_.store(false);
        return;
      }
      if (seek_pending_.exchange(false)) {
        pos = std::clamp(seek_target_sec_.load(), cur_s, cur_e);
        if (pos >= cur_e - 1e-4) pos = cur_s;
        position_sec_.store(pos);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
      if (stop_requested_.load()) {
        playing_.store(false);
        return;
      }
      auto now = clock::now();
      double elapsed = std::chrono::duration<double>(now - prev).count();
      prev = now;
      if (elapsed < 0.0) elapsed = 0.0;

      WarpSettings ws;
      double manual_semi = 0.0;
      {
        std::lock_guard<std::mutex> lock(live_mutex_);
        ws = live_warp_;
        manual_semi = live_manual_pitch_semitones_;
      }
      LiveWarpParams lp = compute_live_warp_params(
          sample_info_, ws.bpm_warp_enabled, ws.pitch_warp_enabled,
          ws.target_bpm, ws.target_key, manual_semi);
      const double ratio = std::clamp(lp.time_ratio, 0.25, 4.0);
      const double step = (lp.do_bpm || lp.do_pitch) ? (elapsed / ratio) : elapsed;
      const double nxt_e_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0) * dur_sec;
      const double nxt_e = (nxt_e_raw > cur_s + 1e-4) ? nxt_e_raw : dur_sec;
      pos = std::min(nxt_e, pos + step);
      position_sec_.store(pos);
    }
    const double wrap_s = std::clamp(region_start_ratio_.load(), 0.0, 1.0) * dur_sec;
    position_sec_.store(wrap_s);
  } while (loop_.load() && !stop_requested_.load());
  playing_.store(false);
}

void PreviewPlayer::play_prerendered_buffer(const StereoFloatBuffer& out_buf,
                                            std::uint32_t out_rate) {
  const std::size_t total_frames = out_buf.frames();
  if (total_frames == 0) {
    playing_.store(false);
    return;
  }

  constexpr std::size_t kChunkFrames = 512;
  const std::size_t edge_fade_frames =
      std::min<std::size_t>(total_frames / 8, (static_cast<std::size_t>(out_rate) * 3u) / 1000u);
  const double dur_sec = (meta_.duration_sec > 0.0)
                             ? meta_.duration_sec
                             : (static_cast<double>(total_frames) / out_rate);
  playing_.store(true);
  do {
    const double reg_sr = std::clamp(region_start_ratio_.load(), 0.0, 1.0);
    const double reg_er_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0);
    const double reg_er = (reg_er_raw > reg_sr + 1e-4) ? reg_er_raw : 1.0;
    const std::size_t s_frame =
        std::min(total_frames - 1, static_cast<std::size_t>(reg_sr * static_cast<double>(total_frames)));
    const std::size_t e_frame =
        std::clamp(static_cast<std::size_t>(std::ceil(reg_er * static_cast<double>(total_frames))),
                   s_frame + 1, total_frames);

    double ratio = (dur_sec > 0.0) ? std::clamp(position_sec_.load() / dur_sec, reg_sr, reg_er) : reg_sr;
    std::size_t offset = static_cast<std::size_t>(ratio * static_cast<double>(total_frames));
    offset = std::clamp(offset, s_frame, e_frame);
    if (offset >= e_frame) offset = s_frame;

    StereoFloatBuffer chunk;
    chunk.sample_rate = out_rate;
    while (true) {
      const double cur_sr = std::clamp(region_start_ratio_.load(), 0.0, 1.0);
      const double cur_er_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0);
      const double cur_er = (cur_er_raw > cur_sr + 1e-4) ? cur_er_raw : 1.0;
      const std::size_t cur_s_frame =
          std::min(total_frames - 1, static_cast<std::size_t>(cur_sr * static_cast<double>(total_frames)));
      const std::size_t cur_e_frame =
          std::clamp(static_cast<std::size_t>(std::ceil(cur_er * static_cast<double>(total_frames))),
                     cur_s_frame + 1, total_frames);
      if (offset >= cur_e_frame) break;

      if (stop_requested_.load()) {
        output_.stop_immediate();
        playing_.store(false);
        return;
      }
      if (seek_pending_.exchange(false)) {
        output_.flush_on_seek();
        double target = std::clamp(seek_target_sec_.load(), cur_sr * dur_sec, cur_er * dur_sec);
        double sr = (dur_sec > 0.0) ? (target / dur_sec) : cur_sr;
        offset = std::clamp(static_cast<std::size_t>(sr * static_cast<double>(total_frames)),
                            cur_s_frame, cur_e_frame - 1);
        position_sec_.store(target);
      }
      const std::size_t n = std::min<std::size_t>(kChunkFrames, cur_e_frame - offset);
      chunk.left.assign(out_buf.left.begin() + static_cast<std::ptrdiff_t>(offset),
                        out_buf.left.begin() + static_cast<std::ptrdiff_t>(offset + n));
      chunk.right.assign(out_buf.right.begin() + static_cast<std::ptrdiff_t>(offset),
                         out_buf.right.begin() + static_cast<std::ptrdiff_t>(offset + n));
      if (edge_fade_frames > 0 && (cur_s_frame > 0 || cur_e_frame < total_frames)) {
        for (std::size_t i = 0; i < n; ++i) {
          std::size_t f = offset + i;
          float g = 1.0f;
          if (f - cur_s_frame < edge_fade_frames) {
            g = std::min(g, static_cast<float>((f - cur_s_frame) + 1) /
                                static_cast<float>(edge_fade_frames + 1));
          }
          if (cur_e_frame - 1 - f < edge_fade_frames) {
            g = std::min(g, static_cast<float>((cur_e_frame - f)) /
                                static_cast<float>(edge_fade_frames + 1));
          }
          chunk.left[i] *= g;
          chunk.right[i] *= g;
        }
      }
      const float gain = perceptual_gain(volume_.load());
      if (!output_.write_stereo_float(chunk, gain).ok()) {
        if (stop_requested_.load()) output_.stop_immediate();
        playing_.store(false);
        return;
      }
      offset += n;
      position_sec_.store((static_cast<double>(offset) / static_cast<double>(total_frames)) * dur_sec);
    }
    const double wrap_sr = std::clamp(region_start_ratio_.load(), 0.0, 1.0);
    position_sec_.store(wrap_sr * dur_sec);
  } while (loop_.load() && !stop_requested_.load());

  playing_.store(false);
}

void PreviewPlayer::play_signalsmith_stream(const StereoFloatBuffer& raw_at_rate,
                                            std::uint32_t out_rate) {
  const std::size_t total_frames = raw_at_rate.frames();
  if (total_frames == 0) {
    playing_.store(false);
    return;
  }

#if CRATEBRIDGE_HAVE_SIGNALSMITH
  signalsmith::stretch::SignalsmithStretch<float> stretch;
  stretch.presetDefault(2, static_cast<float>(out_rate));

  constexpr std::size_t kOutChunk = 512;
  const std::size_t edge_fade_frames =
      std::min<std::size_t>(total_frames / 8, (static_cast<std::size_t>(out_rate) * 3u) / 1000u);
  const double dur_sec = static_cast<double>(total_frames) / static_cast<double>(out_rate);

  StereoFloatBuffer out_chunk;
  out_chunk.sample_rate = out_rate;
  out_chunk.left.resize(kOutChunk, 0.0f);
  out_chunk.right.resize(kOutChunk, 0.0f);

  std::vector<float> in_l;
  std::vector<float> in_r;

  playing_.store(true);
  do {
    const double reg_sr = std::clamp(region_start_ratio_.load(), 0.0, 1.0);
    const double reg_er_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0);
    const double reg_er = (reg_er_raw > reg_sr + 1e-4) ? reg_er_raw : 1.0;
    const double s_sec = reg_sr * dur_sec;
    const double e_sec = reg_er * dur_sec;

    double start_sec = std::clamp(position_sec_.load(), s_sec, e_sec);
    double in_pos = start_sec * static_cast<double>(out_rate);
    if (in_pos >= e_sec * static_cast<double>(out_rate) - 1.0) {
      in_pos = s_sec * static_cast<double>(out_rate);
    }
    stretch.reset();
    double last_semi = 9999.0;
    bool was_bypass = true;

    while (true) {
      const double cur_sr = std::clamp(region_start_ratio_.load(), 0.0, 1.0);
      const double cur_er_raw = std::clamp(region_end_ratio_.load(), 0.0, 1.0);
      const double cur_er = (cur_er_raw > cur_sr + 1e-4) ? cur_er_raw : 1.0;
      const std::size_t cur_s_frame =
          std::min(total_frames - 1, static_cast<std::size_t>(cur_sr * static_cast<double>(total_frames)));
      const std::size_t cur_e_frame =
          std::clamp(static_cast<std::size_t>(std::ceil(cur_er * static_cast<double>(total_frames))),
                     cur_s_frame + 1, total_frames);
      if (static_cast<std::size_t>(std::floor(in_pos)) >= cur_e_frame) break;

      if (stop_requested_.load()) {
        output_.stop_immediate();
        playing_.store(false);
        return;
      }
      if (seek_pending_.exchange(false)) {
        output_.flush_on_seek();
        double target = std::clamp(seek_target_sec_.load(), cur_sr * dur_sec, cur_er * dur_sec);
        in_pos = target * static_cast<double>(out_rate);
        if (static_cast<std::size_t>(std::floor(in_pos)) >= cur_e_frame) {
          in_pos = static_cast<double>(cur_s_frame);
        }
        stretch.reset();
        last_semi = 9999.0;
        was_bypass = true;
        position_sec_.store(target);
      }

      WarpSettings ws;
      double manual_semi = 0.0;
      {
        std::lock_guard<std::mutex> lock(live_mutex_);
        ws = live_warp_;
        manual_semi = live_manual_pitch_semitones_;
      }
      LiveWarpParams lp = compute_live_warp_params(
          sample_info_, ws.bpm_warp_enabled, ws.pitch_warp_enabled,
          ws.target_bpm, ws.target_key, manual_semi);

      const double ratio = std::clamp(lp.time_ratio, 0.25, 4.0);
      const double semi = lp.semitone_shift;
      const bool bypass = (!lp.do_bpm && !lp.do_pitch) ||
                          (std::abs(ratio - 1.0) < 0.001 && std::abs(semi) < 0.001);

      if (bypass) {
        std::size_t idx = std::max(cur_s_frame, static_cast<std::size_t>(std::floor(in_pos)));
        std::size_t n = std::min<std::size_t>(kOutChunk, cur_e_frame - idx);
        out_chunk.left.assign(raw_at_rate.left.begin() + static_cast<std::ptrdiff_t>(idx),
                              raw_at_rate.left.begin() + static_cast<std::ptrdiff_t>(idx + n));
        out_chunk.right.assign(raw_at_rate.right.begin() + static_cast<std::ptrdiff_t>(idx),
                               raw_at_rate.right.begin() + static_cast<std::ptrdiff_t>(idx + n));
        if (edge_fade_frames > 0 && (cur_s_frame > 0 || cur_e_frame < total_frames)) {
          for (std::size_t i = 0; i < n; ++i) {
            std::size_t f = idx + i;
            float g = 1.0f;
            if (f - cur_s_frame < edge_fade_frames) {
              g = std::min(g, static_cast<float>((f - cur_s_frame) + 1) /
                                  static_cast<float>(edge_fade_frames + 1));
            }
            if (cur_e_frame - 1 - f < edge_fade_frames) {
              g = std::min(g, static_cast<float>(cur_e_frame - f) /
                                  static_cast<float>(edge_fade_frames + 1));
            }
            out_chunk.left[i] *= g;
            out_chunk.right[i] *= g;
          }
        }
        const float gain = perceptual_gain(volume_.load());
        if (!output_.write_stereo_float(out_chunk, gain).ok()) {
          if (stop_requested_.load()) output_.stop_immediate();
          playing_.store(false);
          return;
        }
        in_pos = static_cast<double>(idx + n);
      } else {
        if (was_bypass) {
          stretch.reset();
          last_semi = 9999.0;
        }
        if (std::abs(semi - last_semi) > 0.001) {
          stretch.setTransposeSemitones(static_cast<float>(semi));
          last_semi = semi;
        }
        // Fractional phase accumulator prevents cumulative tempo drift on non-integer ratios.
        const double next_in_pos = in_pos + static_cast<double>(kOutChunk) / ratio;
        const std::size_t idx = std::max(cur_s_frame, static_cast<std::size_t>(std::floor(in_pos)));
        const std::size_t next_idx = static_cast<std::size_t>(std::floor(next_in_pos));
        const int in_frames = std::max(1, static_cast<int>(next_idx - idx));
        in_l.assign(static_cast<std::size_t>(in_frames), 0.0f);
        in_r.assign(static_cast<std::size_t>(in_frames), 0.0f);
        std::size_t avail = (idx < cur_e_frame) ? (cur_e_frame - idx) : 0;
        std::size_t copy_n = std::min<std::size_t>(avail, static_cast<std::size_t>(in_frames));
        for (std::size_t i = 0; i < copy_n; ++i) {
          float g = 1.0f;
          if (edge_fade_frames > 0 && (cur_s_frame > 0 || cur_e_frame < total_frames)) {
            std::size_t f = idx + i;
            if (f - cur_s_frame < edge_fade_frames) {
              g = std::min(g, static_cast<float>((f - cur_s_frame) + 1) /
                                  static_cast<float>(edge_fade_frames + 1));
            }
            if (cur_e_frame - 1 - f < edge_fade_frames) {
              g = std::min(g, static_cast<float>(cur_e_frame - f) /
                                  static_cast<float>(edge_fade_frames + 1));
            }
          }
          in_l[i] = raw_at_rate.left[idx + i] * g;
          in_r[i] = raw_at_rate.right[idx + i] * g;
        }
        out_chunk.left.assign(kOutChunk, 0.0f);
        out_chunk.right.assign(kOutChunk, 0.0f);
        const float* in_ptrs[2] = {in_l.data(), in_r.data()};
        float* out_ptrs[2] = {out_chunk.left.data(), out_chunk.right.data()};
        stretch.process(in_ptrs, in_frames, out_ptrs, static_cast<int>(kOutChunk));

        const float gain = perceptual_gain(volume_.load());
        if (!output_.write_stereo_float(out_chunk, gain).ok()) {
          if (stop_requested_.load()) output_.stop_immediate();
          playing_.store(false);
          return;
        }
        in_pos = next_in_pos;
      }
      was_bypass = bypass;

      position_sec_.store(std::min(static_cast<double>(cur_e_frame) / static_cast<double>(out_rate),
                                   in_pos / static_cast<double>(out_rate)));
    }
    const double wrap_sr = std::clamp(region_start_ratio_.load(), 0.0, 1.0);
    position_sec_.store(wrap_sr * dur_sec);
  } while (loop_.load() && !stop_requested_.load());

  playing_.store(false);
#else
  play_prerendered_buffer(raw_at_rate, out_rate);
#endif
}

void PreviewPlayer::release_loaded_audio() {
  stop_requested_.store(true);
  playing_.store(false);
  clear_playback_region();
  raw_decoded_ = StereoFloatBuffer{};
  prepared_ = StereoFloatBuffer{};
  peaks_.clear();
  loaded_node_id_.clear();
  loaded_cache_key_.clear();
  meta_ = AudioMetadata{};
  position_sec_.store(0.0);
  seek_pending_.store(false);
}

void PreviewPlayer::stop() {
  stop_requested_.store(true);
  playing_.store(false);
  output_.cancel_pending_write();
}

void PreviewPlayer::seek(double position_sec) {
  double clamped = std::clamp(position_sec, 0.0, meta_.duration_sec);
  position_sec_.store(clamped);
  seek_target_sec_.store(clamped);
  seek_pending_.store(true);
}

void PreviewPlayer::set_loop(bool loop) { loop_.store(loop); }
void PreviewPlayer::set_volume(float vol) { volume_.store(std::clamp(vol, 0.0f, 1.0f)); }

}  // namespace cratebridge