#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.hpp"

namespace cratebridge {

enum class DrmPixelFormat {
  Xrgb8888,
  Xbgr8888,
  Rgb565,
};

std::string to_string(DrmPixelFormat fmt);
std::uint32_t bytes_per_pixel(DrmPixelFormat fmt);

struct DisplayMode {
  std::string device_path;
  std::uint32_t width = 1280;          // Logical width exposed to LVGL
  std::uint32_t height = 800;          // Logical height exposed to LVGL
  std::uint32_t physical_width = 1280; // Physical CRTC scanout width
  std::uint32_t physical_height = 800; // Physical CRTC scanout height
  std::uint32_t refresh_hz = 60;
  std::uint32_t crtc_id = 0;
  std::uint32_t connector_id = 0;
  DrmPixelFormat format = DrmPixelFormat::Xrgb8888;
  bool rotated_90_cw = false;          // True when portrait panel rotated to landscape
  bool real_drm = false;
  std::string touch_device_path;
  std::string probe_summary;
};

struct TouchState {
  int x = 0;
  int y = 0;
  bool pressed = false;
  bool has_device = false;
};

// Pure queue/latch for evdev touch transitions so quick DOWN -> UP taps that
// complete between two LVGL polls are never swallowed (unit-testable).
struct TouchSample {
  int raw_x = 0;
  int raw_y = 0;
  bool pressed = false;
};

class TouchTapQueue {
 public:
  void push(int raw_x, int raw_y, bool pressed);
  // Returns the next state to report to LVGL; falls back to live state when empty.
  TouchSample pop_or(int live_x, int live_y, bool live_pressed);
  std::size_t pending_count() const { return queue_.size(); }
  void clear() { queue_.clear(); last_pressed_ = false; has_last_ = false; }

 private:
  std::deque<TouchSample> queue_;
  bool last_pressed_ = false;
  bool has_last_ = false;
  static constexpr std::size_t kMaxQueued = 32;
};

// Pure helpers (unit-testable on any host without real DRM/evdev hardware).
void convert_xrgb8888_pixel(std::uint32_t src_xrgb, DrmPixelFormat dst_fmt,
                            std::uint8_t* dst);
void map_logical_to_physical(std::uint32_t lx, std::uint32_t ly,
                             std::uint32_t phys_w, std::uint32_t phys_h,
                             bool rotate_90_cw,
                             std::uint32_t& px, std::uint32_t& py);
void map_touch_to_logical(int raw_x, int raw_y,
                          int min_x, int max_x, int min_y, int max_y,
                          std::uint32_t phys_w, std::uint32_t phys_h,
                          bool rotate_90_cw,
                          int& out_x, int& out_y);

// Linux DRM/KMS software-rendered dumb-buffer scanout + evdev multitouch (D6).
// Never silently falls back to headless when CRATEBRIDGE_HAVE_LIBDRM == 1.
class DrmEvdevBackend {
 public:
  DrmEvdevBackend() = default;
  ~DrmEvdevBackend();

  DrmEvdevBackend(const DrmEvdevBackend&) = delete;
  DrmEvdevBackend& operator=(const DrmEvdevBackend&) = delete;

  static std::vector<std::string> enumerate_drm_cards();
  static std::vector<std::string> enumerate_evdev_devices();

  Error initialize();
  // Explicit headless mode for --self-check or --headless (never silent).
  Error initialize_headless(std::uint32_t width = 1280, std::uint32_t height = 800,
                            const std::string& reason = "explicit headless");
  void shutdown();

  // Copies LVGL XRGB8888 rectangle [x1..x2, y1..y2] (inclusive) into DRM dumb FB.
  void flush_rect(int x1, int y1, int x2, int y2,
                  const std::uint32_t* src_xrgb, int src_stride_px);

  // Thread-safe capture of the upright logical framebuffer as packed RGB888.
  // Returns false when no active mapped DRM dumb buffer is present.
  bool capture_logical_rgb(std::vector<std::uint8_t>& out_rgb,
                           std::uint32_t& out_w,
                           std::uint32_t& out_h) const;

  // Non-blocking evdev touch poll (protocol B slot 0 or single-touch ABS_X/Y).
  void poll_touch(TouchState& out);

  bool is_real_hardware_backend() const { return mode_.real_drm; }
  bool is_active() const { return active_; }
  DisplayMode mode() const { return mode_; }
  const std::string& touch_device_path() const { return mode_.touch_device_path; }
  bool has_touch_device() const { return touch_fd_ >= 0; }

 private:
  void open_best_evdev_touch();
  void close_evdev_touch();

  bool active_ = false;
  DisplayMode mode_{};

  int drm_fd_ = -1;
  std::uint32_t fb_id_ = 0;
  std::uint32_t dumb_handle_ = 0;
  std::uint64_t dumb_size_ = 0;
  std::uint32_t dumb_pitch_ = 0;
  std::uint8_t* map_ptr_ = nullptr;
  mutable std::mutex fb_mutex_;
  void* saved_crtc_ = nullptr;  // drmModeCrtc* when CRATEBRIDGE_HAVE_LIBDRM == 1

  int touch_fd_ = -1;
  bool touch_is_mt_ = false;
  int touch_slot_ = 0;
  int touch_min_x_ = 0;
  int touch_max_x_ = 4095;
  int touch_min_y_ = 0;
  int touch_max_y_ = 4095;
  int touch_raw_x_ = 0;
  int touch_raw_y_ = 0;
  bool touch_pressed_ = false;
  TouchTapQueue touch_queue_;
};

}  // namespace cratebridge
