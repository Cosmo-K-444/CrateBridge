#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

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

// Pure queue/latch for evdev or IPC touch transitions so quick DOWN -> UP taps
// that complete between two LVGL polls are never swallowed (unit-testable).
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

// Abstract display + touch backend implemented by DrmEvdevBackend (standalone
// scanout takeover) and OverlayBackend (SHM dirty-cell client over MPC).
class DisplayBackend {
 public:
  virtual ~DisplayBackend() = default;

  virtual void shutdown() = 0;

  // Copies LVGL XRGB8888 rectangle [x1..x2, y1..y2] (inclusive).
  // When commit_frame is true (final area/band of a frame), publishes frame completion.
  virtual void flush_rect(int x1, int y1, int x2, int y2,
                          const std::uint32_t* src_xrgb, int src_stride_px,
                          bool commit_frame = true) = 0;

  // Thread-safe capture of the upright logical framebuffer as packed RGB888.
  virtual bool capture_logical_rgb(std::vector<std::uint8_t>& out_rgb,
                                   std::uint32_t& out_w,
                                   std::uint32_t& out_h) const = 0;

  // Non-blocking touch poll in upright logical coordinates.
  virtual void poll_touch(TouchState& out) = 0;

  virtual bool is_real_hardware_backend() const = 0;
  virtual bool is_active() const = 0;
  virtual DisplayMode mode() const = 0;
  virtual const std::string& touch_device_path() const = 0;
  virtual bool has_touch_device() const = 0;
  virtual void set_qlink_bank_led(int bank) { (void)bank; }
};

}  // namespace cratebridge
