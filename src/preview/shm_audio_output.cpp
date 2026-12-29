#include "preview/shm_audio_output.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <thread>

#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cratebridge {

ShmAudioOutput::ShmAudioOutput(std::string shm_path, bool use_memory_only)
    : shm_path_(std::move(shm_path)), memory_only_(use_memory_only) {
#if !defined(__linux__)
  memory_only_ = true;
#endif
}

ShmAudioOutput::~ShmAudioOutput() { shutdown_shm(); }

Error ShmAudioOutput::initialize_shm() {
  if (hdr_ != nullptr) return Error::success();

  const std::size_t total_bytes = cb_aud_shm_bytes();
  if (memory_only_) {
    mem_backing_.assign(total_bytes, 0u);
    auto* hdr = reinterpret_cast<CbAudioShmHeader*>(mem_backing_.data());
    hdr->magic = CB_AUD_MAGIC;
    hdr->abi_version = CB_AUD_ABI_VERSION;
    hdr->sample_rate = CB_AUD_SAMPLE_RATE;
    hdr->channels = CB_AUD_CHANNELS;
    hdr->ring_frames = CB_AUD_RING_FRAMES;
    hdr->frame_mask = CB_AUD_RING_MASK;
    hdr->data_offset = CB_AUD_DATA_OFFSET;
    hdr->producer_pid = 1u;
    hdr->overlay_visible = visible_.load() ? 1u : 0u;
    hdr->producer_hb_seq = 1u;
    shm_bytes_ = total_bytes;
    hdr_ = hdr;
    ring_ = cb_aud_ring_samples(hdr_);
    return Error::success();
  }

#if defined(__linux__)
  std::error_code ec;
  const std::filesystem::path p(shm_path_);
  if (p.has_parent_path()) {
    std::filesystem::create_directories(p.parent_path(), ec);
    ::chmod(p.parent_path().c_str(), 0755);
  }

  const std::string tmp_path = shm_path_ + ".tmp." + std::to_string(::getpid());
  int fd = ::open(tmp_path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) {
    return Error::make(ErrorCode::IoError,
                       std::string("open audio.shm.tmp failed: ") + std::strerror(errno));
  }
  if (::ftruncate(fd, static_cast<off_t>(total_bytes)) != 0) {
    const int err = errno;
    ::close(fd);
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError,
                       std::string("ftruncate audio.shm.tmp failed: ") + std::strerror(err));
  }

  void* map = ::mmap(nullptr, total_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (map == MAP_FAILED) {
    const int err = errno;
    ::close(fd);
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError,
                       std::string("mmap audio.shm.tmp failed: ") + std::strerror(err));
  }

  std::memset(map, 0, total_bytes);
  auto* hdr = reinterpret_cast<CbAudioShmHeader*>(map);
  hdr->magic = CB_AUD_MAGIC;
  hdr->abi_version = CB_AUD_ABI_VERSION;
  hdr->sample_rate = CB_AUD_SAMPLE_RATE;
  hdr->channels = CB_AUD_CHANNELS;
  hdr->ring_frames = CB_AUD_RING_FRAMES;
  hdr->frame_mask = CB_AUD_RING_MASK;
  hdr->data_offset = CB_AUD_DATA_OFFSET;
  hdr->producer_pid = static_cast<std::uint32_t>(::getpid());
  cb_aud_atomic_store_u32(&hdr->overlay_visible, visible_.load() ? 1u : 0u);
  cb_aud_atomic_store_u32(&hdr->producer_hb_seq, 1u);

  if (::rename(tmp_path.c_str(), shm_path_.c_str()) != 0) {
    const int err = errno;
    ::munmap(map, total_bytes);
    ::close(fd);
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError,
                       std::string("rename audio.shm failed: ") + std::strerror(err));
  }

  fd_ = fd;
  shm_bytes_ = total_bytes;
  shm_map_ = map;
  hdr_ = hdr;
  ring_ = cb_aud_ring_samples(hdr_);
  return Error::success();
#else
  return Error::make(ErrorCode::Unsupported, "SHM audio requires Linux or memory mode");
#endif
}

void ShmAudioOutput::shutdown_shm() {
  stop_immediate();
  if (hdr_) {
    cb_aud_atomic_store_u32(&hdr_->overlay_visible, 0u);
    cb_aud_atomic_store_u32(&hdr_->stream_active, 0u);
    if (cb_aud_atomic_load_u32(&hdr_->consumer_active) != 0u && !memory_only_) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
  open_.store(false);
  hdr_ = nullptr;
  ring_ = nullptr;

#if defined(__linux__)
  if (!memory_only_) {
    if (!shm_path_.empty()) {
      ::unlink(shm_path_.c_str());
    }
    if (shm_map_ && shm_bytes_ > 0) {
      ::munmap(shm_map_, shm_bytes_);
      shm_map_ = nullptr;
    }
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }
#endif
  mem_backing_.clear();
  shm_bytes_ = 0;
}

void ShmAudioOutput::set_overlay_visible(bool visible) {
  visible_.store(visible);
  if (!hdr_) return;
  cb_aud_atomic_store_u32(&hdr_->overlay_visible, visible ? 1u : 0u);
  if (visible) {
    beat_heartbeat();
  } else {
    request_flush_and_wait(false);
  }
}

void ShmAudioOutput::beat_heartbeat() {
  if (!hdr_) return;
  cb_aud_atomic_inc_u32(&hdr_->producer_hb_seq);
}

bool ShmAudioOutput::is_real_hardware_backend() const {
  return hdr_ != nullptr && !memory_only_;
}

std::vector<AudioDeviceInfo> ShmAudioOutput::enumerate_devices() const {
  return {{shm_path_, "Overlay SHM (ACVA3 mix)", CB_AUD_SAMPLE_RATE, CB_AUD_CHANNELS, "S32_LE", true}};
}

Error ShmAudioOutput::open_preferred() {
  Error err = initialize_shm();
  if (!err.ok()) return err;
  if (!hdr_) return Error::make(ErrorCode::IoError, "SHM audio header uninitialized");

  beat_heartbeat();
  if (cb_aud_atomic_load_u32(&hdr_->consumer_active) == 0u) {
    return Error::make(ErrorCode::IoError, "Overlay audio consumer inactive");
  }

  cancel_requested_.store(false);
  cb_aud_atomic_store_u32(&hdr_->overlay_visible, visible_.load() ? 1u : 0u);
  cb_aud_atomic_store_u32(&hdr_->stream_active, 1u);
  beat_heartbeat();

  active_ = {shm_path_, "Overlay SHM (ACVA3 mix)", CB_AUD_SAMPLE_RATE, CB_AUD_CHANNELS, "S32_LE", true};
  open_.store(true);
  return Error::success();
}

Error ShmAudioOutput::write_stereo_float(const StereoFloatBuffer& buf, float volume) {
  if (!open_.load() || !hdr_ || !ring_) {
    return Error::make(ErrorCode::IoError, "SHM audio output not open");
  }
  const float vol = std::clamp(volume, 0.0f, 1.0f);
  const std::size_t total_frames = buf.frames();
  if (total_frames == 0) return Error::success();

  std::size_t offset = 0;
  std::uint32_t last_r = cb_aud_atomic_load_u32(&hdr_->read_idx);
  auto last_progress = std::chrono::steady_clock::now();

  while (offset < total_frames) {
    if (cancel_requested_.load()) {
      return Error::make(ErrorCode::Cancelled, "Overlay audio write cancelled");
    }
    beat_heartbeat();
    if (cb_aud_atomic_load_u32(&hdr_->consumer_active) == 0u) {
      open_.store(false);
      return Error::make(ErrorCode::IoError, "Overlay audio consumer disconnected");
    }

    const std::uint32_t w = cb_aud_atomic_load_u32(&hdr_->write_idx);
    const std::uint32_t r = cb_aud_atomic_load_u32(&hdr_->read_idx);
    if (r != last_r) {
      last_r = r;
      last_progress = std::chrono::steady_clock::now();
    }

    const std::uint32_t used = cb_aud_ring_used(w, r);
    const std::uint32_t free_frames = cb_aud_ring_free(w, r);
    const bool below_target = used <= CB_AUD_TARGET_FILL_FRAMES;
    if (below_target && free_frames > 0u) {
      const std::size_t want = std::min<std::size_t>(
          {total_frames - offset, static_cast<std::size_t>(free_frames), 512u});
      for (std::size_t i = 0; i < want; ++i) {
        const std::uint32_t idx = (w + static_cast<std::uint32_t>(i)) & CB_AUD_RING_MASK;
        ring_[static_cast<std::size_t>(idx) * 2u] =
            float_sample_to_s32(buf.left[offset + i], vol);
        ring_[static_cast<std::size_t>(idx) * 2u + 1u] =
            float_sample_to_s32(buf.right[offset + i], vol);
      }
      cb_aud_atomic_store_u32(&hdr_->write_idx, w + static_cast<std::uint32_t>(want));
      offset += want;
      last_progress = std::chrono::steady_clock::now();
      continue;
    }

    const auto stalled_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - last_progress).count();
    if (stalled_ms > 250) {
      open_.store(false);
      return Error::make(ErrorCode::IoError, "Overlay audio consumer stalled");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return Error::success();
}

void ShmAudioOutput::cancel_pending_write() {
  cancel_requested_.store(true);
}

void ShmAudioOutput::request_flush_and_wait(bool reactivate_stream) {
  if (!hdr_) return;
  std::lock_guard<std::mutex> lock(flush_mu_);
  cb_aud_atomic_store_u32(&hdr_->stream_active, 0u);
  const std::uint32_t req = cb_aud_atomic_inc_u32(&hdr_->flush_req_gen);
  if (cb_aud_atomic_load_u32(&hdr_->consumer_active) != 0u && !memory_only_) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(10);
    while (cb_aud_atomic_load_u32(&hdr_->flush_ack_gen) != req &&
           std::chrono::steady_clock::now() < deadline) {
      if (cb_aud_atomic_load_u32(&hdr_->consumer_active) == 0u) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  if (reactivate_stream && open_.load() && !cancel_requested_.load()) {
    cb_aud_atomic_store_u32(&hdr_->stream_active, 1u);
  }
}

void ShmAudioOutput::flush_on_seek() {
  request_flush_and_wait(true);
}

void ShmAudioOutput::stop_immediate() {
  cancel_requested_.store(true);
  request_flush_and_wait(false);
}

void ShmAudioOutput::close() {
  if (!open_.load()) return;
  if (hdr_) {
    if (!cancel_requested_.load() &&
        cb_aud_atomic_load_u32(&hdr_->consumer_active) != 0u && !memory_only_) {
      // Allow remaining <35 ms queued tail to play cleanly on natural track end.
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(45);
      while (!cancel_requested_.load() && std::chrono::steady_clock::now() < deadline) {
        beat_heartbeat();
        const std::uint32_t w = cb_aud_atomic_load_u32(&hdr_->write_idx);
        const std::uint32_t r = cb_aud_atomic_load_u32(&hdr_->read_idx);
        if (cb_aud_ring_used(w, r) == 0u) break;
        if (cb_aud_atomic_load_u32(&hdr_->consumer_active) == 0u) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    cb_aud_atomic_store_u32(&hdr_->stream_active, 0u);
  }
  open_.store(false);
}

bool ShmAudioOutput::is_open() const { return open_.load(); }
AudioDeviceInfo ShmAudioOutput::active_device() const { return active_; }

}  // namespace cratebridge
