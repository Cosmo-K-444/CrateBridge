#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/error.hpp"
#include "platform/display_backend.hpp"
#include "platform/dispswap_proto.h"

namespace cratebridge {

struct ForwardedMidiChunk {
  std::string port_id;
  std::vector<std::uint8_t> bytes;
};

// Out-of-process DisplayBackend rendering upright XRGB8888 dirty rects into
// /run/cratebridge-page/frame.raw for libcratebridge_dispswap.so inside MPC.
// Never opens /dev/dri/card* or /dev/input/event*.
class OverlayBackend final : public DisplayBackend {
 public:
  OverlayBackend() = default;
  ~OverlayBackend() override;

  OverlayBackend(const OverlayBackend&) = delete;
  OverlayBackend& operator=(const OverlayBackend&) = delete;

  // Initializes SHM framebuffer and AF_UNIX input.sock in dir (default /run/cratebridge-page).
  // On non-Linux hosts (or when use_memory_only=true), uses an in-memory backing
  // buffer so unit tests can exercise dirty-cell seq + capture_logical_rgb().
  Error initialize(const std::string& dir = CB_DS_DIR,
                   std::uint32_t default_width = 1280,
                   std::uint32_t default_height = 800,
                   bool use_memory_only = false);
  void shutdown() override;

  // Creates/touches <dir>/open when visible, unlinks <dir>/open immediately when hidden.
  void set_visible(bool visible);
  bool is_visible() const { return visible_; }
  void touch_keepalive();
  // Signals the keepalive thread that the main UI loop is still responsive.
  void note_ui_alive();

  void flush_rect(int x1, int y1, int x2, int y2,
                  const std::uint32_t* src_xrgb, int src_stride_px,
                  bool commit_frame = true) override;
  bool capture_logical_rgb(std::vector<std::uint8_t>& out_rgb,
                           std::uint32_t& out_w,
                           std::uint32_t& out_h) const override;
  void poll_touch(TouchState& out) override;

  // Drains MIDI packets forwarded by libcratebridge_dispswap.so over input.sock.
  std::vector<ForwardedMidiChunk> drain_midi_packets();
  // Returns true once if a screen-switch exit request was received from the shim.
  bool take_exit_request();
  // Sets desired Q-Link Bank LED (1 or 2) in shared memory for dispswap shim.
  void set_qlink_bank_led(int bank) override;

  // Direct read access to the shared-memory header (for tests/diagnostics).
  const CbDsHeader* header() const { return hdr_; }

  bool is_real_hardware_backend() const override { return active_ && !memory_only_; }
  bool is_active() const override { return active_; }
  DisplayMode mode() const override { return mode_; }
  const std::string& touch_device_path() const override { return mode_.touch_device_path; }
  bool has_touch_device() const override { return sock_fd_ >= 0; }

 private:
  void drain_input_socket();
  void wake_shim();
  void keepalive_loop();
  void touch_keepalive_file();
  bool parse_shim_ready(const std::string& path,
                        std::uint32_t& out_w,
                        std::uint32_t& out_h,
                        std::uint32_t& out_rot) const;

  bool active_ = false;
  bool visible_ = false;
  bool memory_only_ = false;
  std::atomic<bool> keepalive_stop_{false};
  std::atomic<bool> keepalive_visible_{false};
  std::atomic<std::int64_t> ui_alive_ms_{0};
  std::thread keepalive_thread_;
  std::string dir_;
  std::string frame_path_;
  std::string sock_path_;
  std::string open_path_;
  DisplayMode mode_{};

  int shm_fd_ = -1;
  std::size_t shm_size_ = 0;
  std::uint8_t* shm_ptr_ = nullptr;
  std::vector<std::uint8_t> mem_buf_;
  CbDsHeader* hdr_ = nullptr;
  std::uint32_t* pixels_ = nullptr;
  mutable std::mutex fb_mutex_;

  int sock_fd_ = -1;
  int touch_raw_x_ = 0;
  int touch_raw_y_ = 0;
  bool touch_pressed_ = false;
  TouchTapQueue touch_queue_;

  std::mutex input_mutex_;
  std::deque<ForwardedMidiChunk> pending_midi_;
  bool pending_exit_request_ = false;
  int desired_qlink_bank_ = 1;
};

}  // namespace cratebridge
