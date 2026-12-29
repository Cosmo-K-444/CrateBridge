#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "platform/audio_shm_proto.h"
#include "preview/alsa_output.hpp"

namespace cratebridge {

// Producer-side AudioOutput writing S32_LE 44100 Hz stereo PCM into
// /run/cratebridge-page/audio.shm for mixing inside MPC by libcratebridge_audio.so.
// Never opens ALSA hardware directly.
class ShmAudioOutput final : public AudioOutput {
 public:
  explicit ShmAudioOutput(std::string shm_path = CB_AUD_SHM_PATH,
                          bool use_memory_only = false);
  ~ShmAudioOutput() override;

  ShmAudioOutput(const ShmAudioOutput&) = delete;
  ShmAudioOutput& operator=(const ShmAudioOutput&) = delete;

  // Pre-creates and maps audio.shm atomically (.tmp.<pid> + rename) so the MPC
  // watcher maps it before the user presses Play. Safe to call repeatedly.
  Error initialize_shm();
  void shutdown_shm();

  void set_overlay_visible(bool visible);
  void beat_heartbeat();

  bool is_real_hardware_backend() const override;
  std::vector<AudioDeviceInfo> enumerate_devices() const override;
  Error open_preferred() override;
  Error write_stereo_float(const StereoFloatBuffer& buf, float volume) override;
  void cancel_pending_write() override;
  void flush_on_seek() override;
  void stop_immediate() override;
  void close() override;
  bool is_open() const override;
  AudioDeviceInfo active_device() const override;

  CbAudioShmHeader* header() { return hdr_; }
  const CbAudioShmHeader* header() const { return hdr_; }
  std::int32_t* ring_samples() { return ring_; }

 private:
  void request_flush_and_wait(bool reactivate_stream);

  std::string shm_path_;
  bool memory_only_ = false;
#if defined(__linux__)
  int fd_ = -1;
  void* shm_map_ = nullptr;
#endif
  std::size_t shm_bytes_ = 0;
  std::vector<std::uint8_t> mem_backing_;
  CbAudioShmHeader* hdr_ = nullptr;
  std::int32_t* ring_ = nullptr;

  std::atomic<bool> open_{false};
  std::atomic<bool> visible_{true};
  std::atomic<bool> cancel_requested_{false};
  std::mutex flush_mu_;
  AudioDeviceInfo active_{};
};

}  // namespace cratebridge
