#include "preview/alsa_output.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

#if CRATEBRIDGE_HAVE_ALSA
#include <alsa/asoundlib.h>
#endif

namespace cratebridge {

float perceptual_gain(float slider_norm) {
  float v = std::clamp(slider_norm, 0.0f, 1.0f);
  return v * v;
}

std::int32_t float_sample_to_s32(float sample, float linear_gain) {
  double scaled = static_cast<double>(sample) * static_cast<double>(linear_gain) * 2147483647.0;
  scaled = std::clamp(scaled, -2147483648.0, 2147483647.0);
  return static_cast<std::int32_t>(scaled);
}

std::int16_t float_sample_to_s16(float sample, float linear_gain) {
  double scaled = static_cast<double>(sample) * static_cast<double>(linear_gain) * 32767.0;
  scaled = std::clamp(scaled, -32768.0, 32767.0);
  return static_cast<std::int16_t>(scaled);
}

Error evaluate_alsa_write_result(long write_rc, int recover_rc, const char* recover_err_msg) {
  if (write_rc >= 0) return Error::success();
  if (recover_rc >= 0) return Error::success();
  std::string detail = (recover_err_msg && recover_err_msg[0] != '\0')
                           ? std::string(recover_err_msg)
                           : ("code " + std::to_string(recover_rc));
  return Error::make(ErrorCode::IoError, "ALSA write recovery failed: " + detail);
}

namespace {

#if CRATEBRIDGE_HAVE_ALSA
class AlsaAudioOutput : public AudioOutput {
 public:
  ~AlsaAudioOutput() override { close(); }

  bool is_real_hardware_backend() const override { return true; }

  std::vector<AudioDeviceInfo> enumerate_devices() const override {
    std::vector<AudioDeviceInfo> out;
    int card = -1;
    while (snd_card_next(&card) >= 0 && card >= 0) {
      char* name = nullptr;
      std::string cname = "Card " + std::to_string(card);
      if (snd_card_get_name(card, &name) >= 0 && name) {
        cname = name;
        std::free(name);
      }
      AudioDeviceInfo info;
      info.card_name = cname;
      const bool is_acva3 = (cname.find("ACVA3") != std::string::npos);
      const bool is_audio = (cname.find("Audio") != std::string::npos);
      info.device_id = is_acva3
                           ? "plughw:CARD=ACVA3,DEV=0"
                           : (is_audio ? "hw:CARD=Audio,DEV=0"
                                       : ("plughw:" + std::to_string(card) + ",0"));
      info.preferred_mpc = (is_acva3 || is_audio);
      out.push_back(std::move(info));
    }
    return out;
  }

  Error open_preferred() override {
    close();
    auto devs = enumerate_devices();
    std::string target = "hw:CARD=Audio,DEV=0";
    if (!devs.empty()) {
      auto it = std::find_if(devs.begin(), devs.end(),
                             [](const AudioDeviceInfo& d) { return d.preferred_mpc; });
      target = (it != devs.end()) ? it->device_id : devs.front().device_id;
    }

    int rc = snd_pcm_open(&handle_, target.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
    if (rc < 0) {
      handle_ = nullptr;
      return Error::make(ErrorCode::IoError, std::string("ALSA open failed: ") + snd_strerror(rc));
    }

    snd_pcm_hw_params_t* hw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(handle_, hw);
    snd_pcm_hw_params_set_access(handle_, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_format_t fmt = SND_PCM_FORMAT_S32_LE;
    if (snd_pcm_hw_params_test_format(handle_, hw, SND_PCM_FORMAT_S32_LE) != 0) {
      fmt = SND_PCM_FORMAT_S16_LE;
    }
    snd_pcm_hw_params_set_format(handle_, hw, fmt);
    unsigned int rate = 44100;
    snd_pcm_hw_params_set_rate_near(handle_, hw, &rate, nullptr);
    unsigned int ch = 2;
    snd_pcm_hw_params_set_channels_near(handle_, hw, &ch);
    // Explicit low-latency real-time streaming buffer tuning (512-frame period, 4 periods).
    snd_pcm_uframes_t period_frames = 512;
    snd_pcm_hw_params_set_period_size_near(handle_, hw, &period_frames, nullptr);
    snd_pcm_uframes_t buffer_frames = period_frames * 4;
    snd_pcm_hw_params_set_buffer_size_near(handle_, hw, &buffer_frames);
    rc = snd_pcm_hw_params(handle_, hw);
    if (rc < 0) {
      close();
      return Error::make(ErrorCode::IoError, std::string("ALSA hw_params failed: ") + snd_strerror(rc));
    }

    active_.device_id = target;
    active_.sample_rate = rate;
    active_.channels = static_cast<std::uint16_t>(ch);
    active_.format = (fmt == SND_PCM_FORMAT_S32_LE) ? "S32_LE" : "S16_LE";
    active_.preferred_mpc = (target == "plughw:CARD=ACVA3,DEV=0" || target == "hw:CARD=Audio,DEV=0");
    return Error::success();
  }

  Error write_stereo_float(const StereoFloatBuffer& buf, float volume) override {
    if (!handle_) return Error::make(ErrorCode::IoError, "ALSA device not open");
    float vol = std::clamp(volume, 0.0f, 1.0f);
    if (active_.format == "S32_LE") {
      std::vector<std::int32_t> inter(buf.frames() * 2);
      for (std::size_t i = 0; i < buf.frames(); ++i) {
        inter[i * 2] = float_sample_to_s32(buf.left[i], vol);
        inter[i * 2 + 1] = float_sample_to_s32(buf.right[i], vol);
      }
      snd_pcm_sframes_t w = snd_pcm_writei(handle_, inter.data(), buf.frames());
      if (w < 0) {
        int rec = snd_pcm_recover(handle_, static_cast<int>(w), 1);
        Error err = evaluate_alsa_write_result(
            static_cast<long>(w), rec, rec < 0 ? snd_strerror(rec) : "");
        if (!err.ok()) return err;
      }
    } else {
      std::vector<std::int16_t> inter(buf.frames() * 2);
      for (std::size_t i = 0; i < buf.frames(); ++i) {
        inter[i * 2] = float_sample_to_s16(buf.left[i], vol);
        inter[i * 2 + 1] = float_sample_to_s16(buf.right[i], vol);
      }
      snd_pcm_sframes_t w = snd_pcm_writei(handle_, inter.data(), buf.frames());
      if (w < 0) {
        int rec = snd_pcm_recover(handle_, static_cast<int>(w), 1);
        Error err = evaluate_alsa_write_result(
            static_cast<long>(w), rec, rec < 0 ? snd_strerror(rec) : "");
        if (!err.ok()) return err;
      }
    }
    return Error::success();
  }

  void stop_immediate() override {
    if (handle_) {
      snd_pcm_drop(handle_);
      snd_pcm_prepare(handle_);
    }
  }

  void close() override {
    if (handle_) {
      snd_pcm_close(handle_);
      handle_ = nullptr;
    }
  }

  bool is_open() const override { return handle_ != nullptr; }
  AudioDeviceInfo active_device() const override { return active_; }

 private:
  snd_pcm_t* handle_ = nullptr;
  AudioDeviceInfo active_{};
};
#endif

// Explicit non-hardware backend used when CRATEBRIDGE_HAVE_ALSA == 0
// (e.g., Windows host build). Never claims to output real MPC audio.
class NullAudioOutput : public AudioOutput {
 public:
  bool is_real_hardware_backend() const override { return false; }

  std::vector<AudioDeviceInfo> enumerate_devices() const override {
    return {{"null", "NullAudioOutput (no ALSA on host)", 44100, 2, "F32_LE", false}};
  }

  Error open_preferred() override {
    open_ = true;
    active_ = {"null", "NullAudioOutput (no ALSA on host)", 44100, 2, "F32_LE", false};
    return Error::success();
  }

  Error write_stereo_float(const StereoFloatBuffer& buf, float) override {
    if (!open_) return Error::make(ErrorCode::IoError, "NullAudioOutput not open");
    (void)buf;
    return Error::success();
  }

  void close() override { open_ = false; }
  bool is_open() const override { return open_; }
  AudioDeviceInfo active_device() const override { return active_; }

 private:
  bool open_ = false;
  AudioDeviceInfo active_{};
};

}  // namespace

std::unique_ptr<AudioOutput> create_audio_output() {
#if CRATEBRIDGE_HAVE_ALSA
  return std::make_unique<AlsaAudioOutput>();
#else
  return std::make_unique<NullAudioOutput>();
#endif
}

}  // namespace cratebridge
