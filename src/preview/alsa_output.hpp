#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"
#include <memory>

namespace cratebridge {

struct AudioDeviceInfo {
  std::string device_id;
  std::string card_name;
  std::uint32_t sample_rate = 44100;
  std::uint16_t channels = 2;
  std::string format;  // e.g. "S32_LE", "S16_LE"
  bool preferred_mpc = false;
};

// Pure perceptual gain, PCM conversion, and write-error helpers (unit-testable on any host).
float perceptual_gain(float slider_norm);
std::int32_t float_sample_to_s32(float sample, float linear_gain);
std::int16_t float_sample_to_s16(float sample, float linear_gain);
Error evaluate_alsa_write_result(long write_rc, int recover_rc, const char* recover_err_msg);

// Direct ALSA audio output abstraction (D10).
// On non-Linux hosts or without alsa-lib, uses explicit NullAudioOutput status.
class AudioOutput {
 public:
  virtual ~AudioOutput() = default;
  virtual bool is_real_hardware_backend() const = 0;
  virtual std::vector<AudioDeviceInfo> enumerate_devices() const = 0;
  virtual Error open_preferred() = 0;
  virtual Error write_stereo_float(const StereoFloatBuffer& buf, float volume) = 0;
  virtual void cancel_pending_write() {}
  virtual void flush_on_seek() {}
  virtual void stop_immediate() {}
  virtual void close() = 0;
  virtual bool is_open() const = 0;
  virtual AudioDeviceInfo active_device() const = 0;
};

std::unique_ptr<AudioOutput> create_audio_output();

}  // namespace cratebridge
