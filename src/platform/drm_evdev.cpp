#include "platform/drm_evdev.hpp"

#include <filesystem>

#if CRATEBRIDGE_HAVE_LIBDRM
#include <fcntl.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

std::vector<std::string> DrmEvdevBackend::enumerate_drm_cards() {
  std::vector<std::string> cards;
#if defined(__linux__)
  std::error_code ec;
  if (fs::exists("/dev/dri", ec)) {
    for (const auto& ent : fs::directory_iterator("/dev/dri", ec)) {
      std::string name = ent.path().filename().string();
      if (name.rfind("card", 0) == 0) cards.push_back(ent.path().string());
    }
  }
#endif
  return cards;
}

std::vector<std::string> DrmEvdevBackend::enumerate_evdev_devices() {
  std::vector<std::string> devs;
#if defined(__linux__)
  std::error_code ec;
  if (fs::exists("/dev/input", ec)) {
    for (const auto& ent : fs::directory_iterator("/dev/input", ec)) {
      std::string name = ent.path().filename().string();
      if (name.rfind("event", 0) == 0) devs.push_back(ent.path().string());
    }
  }
#endif
  return devs;
}

Error DrmEvdevBackend::initialize() {
#if CRATEBRIDGE_HAVE_LIBDRM
  auto cards = enumerate_drm_cards();
  if (cards.empty()) {
    return Error::make(ErrorCode::NotFound, "No /dev/dri/card* device found");
  }
  int fd = ::open(cards.front().c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    return Error::make(ErrorCode::PermissionDenied, "Failed to open DRM card " + cards.front());
  }
  drmModeRes* res = drmModeGetResources(fd);
  if (!res) {
    ::close(fd);
    return Error::make(ErrorCode::IoError, "drmModeGetResources failed");
  }
  for (int i = 0; i < res->count_connectors; ++i) {
    drmModeConnector* conn = drmModeGetConnector(fd, res->connectors[i]);
    if (conn && conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
      mode_.device_path = cards.front();
      mode_.width = conn->modes[0].hdisplay;
      mode_.height = conn->modes[0].vdisplay;
      mode_.refresh_hz = conn->modes[0].vrefresh;
      mode_.real_drm = true;
      active_ = true;
      drmModeFreeConnector(conn);
      break;
    }
    if (conn) drmModeFreeConnector(conn);
  }
  drmModeFreeResources(res);
  ::close(fd);
  return active_ ? Error::success()
                 : Error::make(ErrorCode::NotFound, "No connected DRM panel found");
#else
  mode_.device_path = "headless-framebuffer";
  mode_.width = 1280;
  mode_.height = 800;
  mode_.refresh_hz = 60;
  mode_.real_drm = false;
  active_ = true;
  return Error::success();
#endif
}

void DrmEvdevBackend::shutdown() { active_ = false; }

}  // namespace cratebridge
