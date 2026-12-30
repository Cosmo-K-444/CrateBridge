#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "local/local_source.hpp"

namespace cratebridge {

class DisplayBackend;

// Resolves the default writable screenshots directory on Internal User storage
// (<writable User drive>/CrateBridge/screenshots), falling back to the first
// writable local drive's CrateBridge/screenshots, then /tmp/cratebridge-screenshots.
std::string resolve_default_screenshots_dir(const std::vector<LocalDriveInfo>& drives);
std::string resolve_default_screenshots_dir();

// Saves a tightly packed RGB888 buffer to a PNG file using stb_image_write.h.
Error save_rgb_png(const std::string& path,
                   const std::vector<std::uint8_t>& rgb,
                   std::uint32_t width,
                   std::uint32_t height);

// Returns a vfat-safe filename: shot-YYYYMMDD-HHMMSS.png (no colons).
std::string make_screenshot_filename();

// Captures the upright logical framebuffer from DisplayBackend (standalone DRM
// or OverlayBackend SHM) and writes a PNG to <preferred_dir>/shot-<timestamp>.png
// (explicitly falling back to /tmp/cratebridge-screenshots/ if unwritable).
// Returns the exact saved path in Result<std::string>::value.
Result<std::string> capture_drm_screenshot(const DisplayBackend& display,
                                           const std::string& preferred_dir);

}  // namespace cratebridge
