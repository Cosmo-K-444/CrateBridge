#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "platform/display_backend.hpp"

namespace cratebridge {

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
class DrmEvdevBackend final : public DisplayBackend {
 public:
  DrmEvdevBackend() = default;
  ~DrmEvdevBackend() override;

  DrmEvdevBackend(const DrmEvdevBackend&) = delete;
  DrmEvdevBackend& operator=(const DrmEvdevBackend&) = delete;

  static std::vector<std::string> enumerate_drm_cards();
  static std::vector<std::string> enumerate_evdev_devices();

  Error initialize();
  // Explicit headless mode for --self-check or --headless (never silent).
  Error initialize_headless(std::uint32_t width = 1280, std::uint32_t height = 800,
                            const std::string& reason = "explicit headless");
  void shutdown() override;

  // Copies LVGL XRGB8888 rectangle [x1..x2, y1..y2] (inclusive) into DRM dumb FB.
  void flush_rect(int x1, int y1, int x2, int y2,
                  const std::uint32_t* src_xrgb, int src_stride_px,
                  bool commit_frame = true) override;

  // Thread-safe capture of the upright logical framebuffer as packed RGB888.
  // Returns false when no active mapped DRM dumb buffer is present.
  bool capture_logical_rgb(std::vector<std::uint8_t>& out_rgb,
                           std::uint32_t& out_w,
                           std::uint32_t& out_h) const override;

  // Non-blocking evdev touch poll (protocol B slot 0 or single-touch ABS_X/Y).
  void poll_touch(TouchState& out) override;

  bool is_real_hardware_backend() const override { return mode_.real_drm; }
  bool is_active() const override { return active_; }
  DisplayMode mode() const override { return mode_; }
  const std::string& touch_device_path() const override { return mode_.touch_device_path; }
  bool has_touch_device() const override { return touch_fd_ >= 0; }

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
