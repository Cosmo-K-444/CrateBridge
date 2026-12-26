#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"

namespace cratebridge {

struct DisplayMode {
  std::string device_path;
  std::uint32_t width = 1280;
  std::uint32_t height = 800;
  std::uint32_t refresh_hz = 60;
  bool real_drm = false;
};

// Linux DRM/KMS software-rendered double-buffered display + evdev input
// boundary (D6). Uses headless software framebuffer when CRATEBRIDGE_HAVE_LIBDRM == 0.
class DrmEvdevBackend {
 public:
  static std::vector<std::string> enumerate_drm_cards();
  static std::vector<std::string> enumerate_evdev_devices();

  Error initialize();
  void shutdown();

  bool is_real_hardware_backend() const { return mode_.real_drm; }
  bool is_active() const { return active_; }
  DisplayMode mode() const { return mode_; }

 private:
  bool active_ = false;
  DisplayMode mode_{};
};

}  // namespace cratebridge
