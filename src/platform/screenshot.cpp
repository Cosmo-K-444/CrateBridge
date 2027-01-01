#include "platform/screenshot.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>

#include "core/logger.hpp"
#include "platform/display_backend.hpp"

#if CRATEBRIDGE_HAVE_STB_VORBIS
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

std::string resolve_default_screenshots_dir(const std::vector<LocalDriveInfo>& drives) {
  for (const auto& d : drives) {
    if (!d.present || d.read_only || d.mount_path.empty()) continue;
    if (d.volume_id == "user" || d.mount_path == "/nvme" ||
        d.mount_path == "/storage" || d.label == "User" || d.label == "Internal") {
      return (fs::path(d.mount_path) / "CrateBridge" / "screenshots").string();
    }
  }
  for (const auto& d : drives) {
    if (!d.present || d.read_only || d.mount_path.empty()) continue;
    return (fs::path(d.mount_path) / "CrateBridge" / "screenshots").string();
  }
  return "/tmp/cratebridge-screenshots";
}

std::string resolve_default_screenshots_dir() {
  return resolve_default_screenshots_dir(LocalSource::discover_drives());
}

std::string make_screenshot_filename() {
  auto now = std::chrono::system_clock::now();
  std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[64];
  std::strftime(buf, sizeof(buf), "shot-%Y%m%d-%H%M%S.png", &tm);
  return std::string(buf);
}

Error save_rgb_png(const std::string& path,
                   const std::vector<std::uint8_t>& rgb,
                   std::uint32_t width,
                   std::uint32_t height) {
  if (width == 0 || height == 0 ||
      rgb.size() != static_cast<std::size_t>(width) * height * 3u) {
    return Error::make(ErrorCode::InvalidPath, "Invalid RGB888 screenshot buffer");
  }
#if CRATEBRIDGE_HAVE_STB_VORBIS
  int ok = stbi_write_png(path.c_str(),
                          static_cast<int>(width),
                          static_cast<int>(height),
                          3,
                          rgb.data(),
                          static_cast<int>(width * 3u));
  if (!ok) {
    return Error::make(ErrorCode::IoError, "stbi_write_png failed for " + path);
  }
  return Error::success();
#else
  (void)path;
  return Error::make(ErrorCode::Unsupported, "stb_image_write.h unavailable on this build");
#endif
}

Result<std::string> capture_drm_screenshot(const DisplayBackend& display,
                                           const std::string& preferred_dir) {
  std::vector<std::uint8_t> rgb;
  std::uint32_t w = 0;
  std::uint32_t h = 0;
  if (!display.capture_logical_rgb(rgb, w, h)) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::Unsupported,
                    "No active logical framebuffer available for screenshot"));
  }

  std::string fname = make_screenshot_filename();
  std::vector<std::string> candidates;
  if (!preferred_dir.empty()) candidates.push_back(preferred_dir);
  candidates.push_back("/tmp/cratebridge-screenshots");

  Error last_err = Error::make(ErrorCode::IoError, "No writable screenshot directory");
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    std::error_code ec;
    fs::create_directories(candidates[i], ec);
    if (ec) {
      last_err = Error::make(ErrorCode::IoError,
                             "Cannot create screenshot dir " + candidates[i]);
      continue;
    }
    fs::path out_path = fs::path(candidates[i]) / fname;
    Error we = save_rgb_png(out_path.string(), rgb, w, h);
    if (we.ok()) {
      if (i > 0) {
        Logger::instance().log(LogLevel::Warn, "screenshot",
                               "preferred dir unwritable; fell back to " + out_path.string());
      } else {
        Logger::instance().log(LogLevel::Info, "screenshot",
                               "saved " + out_path.string());
      }
      return Result<std::string>::success(out_path.string());
    }
    last_err = we;
  }
  return Result<std::string>::failure(last_err);
}

}  // namespace cratebridge
