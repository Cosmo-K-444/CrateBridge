#include "platform/drm_evdev.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <sstream>

#include "core/logger.hpp"

#if CRATEBRIDGE_HAVE_LIBDRM
#include <drm_fourcc.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#endif

#if defined(__linux__)
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

std::string to_string(DrmPixelFormat fmt) {
  switch (fmt) {
    case DrmPixelFormat::Xrgb8888: return "XRGB8888";
    case DrmPixelFormat::Xbgr8888: return "XBGR8888";
    case DrmPixelFormat::Rgb565: return "RGB565";
  }
  return "XRGB8888";
}

std::uint32_t bytes_per_pixel(DrmPixelFormat fmt) {
  return (fmt == DrmPixelFormat::Rgb565) ? 2u : 4u;
}

void convert_xrgb8888_pixel(std::uint32_t src_xrgb, DrmPixelFormat dst_fmt,
                            std::uint8_t* dst) {
  std::uint8_t r = static_cast<std::uint8_t>((src_xrgb >> 16) & 0xFFu);
  std::uint8_t g = static_cast<std::uint8_t>((src_xrgb >> 8) & 0xFFu);
  std::uint8_t b = static_cast<std::uint8_t>(src_xrgb & 0xFFu);

  switch (dst_fmt) {
    case DrmPixelFormat::Xrgb8888: {
      std::uint32_t v = (0xFFu << 24) | (static_cast<std::uint32_t>(r) << 16) |
                        (static_cast<std::uint32_t>(g) << 8) | b;
      std::memcpy(dst, &v, 4);
      break;
    }
    case DrmPixelFormat::Xbgr8888: {
      std::uint32_t v = (0xFFu << 24) | (static_cast<std::uint32_t>(b) << 16) |
                        (static_cast<std::uint32_t>(g) << 8) | r;
      std::memcpy(dst, &v, 4);
      break;
    }
    case DrmPixelFormat::Rgb565: {
      std::uint16_t v = static_cast<std::uint16_t>(((r & 0xF8u) << 8) |
                                                   ((g & 0xFCu) << 3) |
                                                   (b >> 3));
      std::memcpy(dst, &v, 2);
      break;
    }
  }
}

void map_logical_to_physical(std::uint32_t lx, std::uint32_t ly,
                             std::uint32_t phys_w, std::uint32_t phys_h,
                             bool rotate_90_ccw,
                             std::uint32_t& px, std::uint32_t& py) {
  if (!rotate_90_ccw) {
    px = lx;
    py = ly;
    return;
  }
  // 90-degree CCW (270-degree CW): logical landscape (phys_h x phys_w)
  // -> physical portrait (phys_w x phys_h) upright on MPC bezel.
  px = (phys_w > 0 && ly < phys_w) ? ly : (phys_w > 0 ? phys_w - 1u : 0u);
  py = (phys_h > 0 && lx < phys_h) ? (phys_h - 1u - lx) : 0u;
}

void map_touch_to_logical(int raw_x, int raw_y,
                          int min_x, int max_x, int min_y, int max_y,
                          std::uint32_t phys_w, std::uint32_t phys_h,
                          bool rotate_90_ccw,
                          int& out_x, int& out_y) {
  double span_x = static_cast<double>(std::max(1, max_x - min_x));
  double span_y = static_cast<double>(std::max(1, max_y - min_y));
  double nx = std::clamp((static_cast<double>(raw_x - min_x)) / span_x, 0.0, 1.0);
  double ny = std::clamp((static_cast<double>(raw_y - min_y)) / span_y, 0.0, 1.0);

  double px = nx * static_cast<double>(phys_w > 0 ? phys_w - 1u : 0u);
  double py = ny * static_cast<double>(phys_h > 0 ? phys_h - 1u : 0u);

  if (!rotate_90_ccw) {
    out_x = static_cast<int>(px + 0.5);
    out_y = static_cast<int>(py + 0.5);
  } else {
    // Inverse of 90-degree CCW (270-degree CW) map_logical_to_physical.
    out_x = static_cast<int>((static_cast<double>(phys_h > 0 ? phys_h - 1u : 0u) - py) + 0.5);
    out_y = static_cast<int>(px + 0.5);
  }
}

namespace {

#if CRATEBRIDGE_HAVE_LIBDRM
std::uint32_t to_drm_fourcc(DrmPixelFormat fmt) {
  switch (fmt) {
    case DrmPixelFormat::Xrgb8888: return DRM_FORMAT_XRGB8888;
    case DrmPixelFormat::Xbgr8888: return DRM_FORMAT_XBGR8888;
    case DrmPixelFormat::Rgb565: return DRM_FORMAT_RGB565;
  }
  return DRM_FORMAT_XRGB8888;
}

bool fourcc_to_format(std::uint32_t fourcc, DrmPixelFormat& out) {
  if (fourcc == DRM_FORMAT_XRGB8888) { out = DrmPixelFormat::Xrgb8888; return true; }
  if (fourcc == DRM_FORMAT_XBGR8888) { out = DrmPixelFormat::Xbgr8888; return true; }
  if (fourcc == DRM_FORMAT_RGB565) { out = DrmPixelFormat::Rgb565; return true; }
  return false;
}

struct ChosenConnector {
  int fd = -1;
  std::string path;
  std::uint32_t connector_id = 0;
  std::uint32_t crtc_id = 0;
  drmModeModeInfo mode{};
  DrmPixelFormat preferred_fmt = DrmPixelFormat::Xrgb8888;
  bool lit_crtc = false;
};

std::uint32_t find_crtc_for_connector(int fd, drmModeRes* res, drmModeConnector* conn) {
  if (conn->encoder_id != 0) {
    drmModeEncoder* enc = drmModeGetEncoder(fd, conn->encoder_id);
    if (enc) {
      std::uint32_t cid = enc->crtc_id;
      drmModeFreeEncoder(enc);
      if (cid != 0) return cid;
    }
  }
  for (int e = 0; e < conn->count_encoders; ++e) {
    drmModeEncoder* enc = drmModeGetEncoder(fd, conn->encoders[e]);
    if (!enc) continue;
    for (int c = 0; c < res->count_crtcs; ++c) {
      if (enc->possible_crtcs & (1u << c)) {
        std::uint32_t cid = res->crtcs[c];
        drmModeFreeEncoder(enc);
        return cid;
      }
    }
    drmModeFreeEncoder(enc);
  }
  return 0;
}

bool probe_card_for_panel(const std::string& path, bool require_lit_crtc,
                          ChosenConnector& out, std::ostringstream& log_ss) {
  int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    log_ss << path << ": open failed (" << std::strerror(errno) << "); ";
    return false;
  }
  drmModeRes* res = drmModeGetResources(fd);
  if (!res) {
    log_ss << path << ": no KMS resources; ";
    ::close(fd);
    return false;
  }

  for (int i = 0; i < res->count_connectors; ++i) {
    drmModeConnector* conn = drmModeGetConnector(fd, res->connectors[i]);
    if (!conn) continue;
    if (conn->connection != DRM_MODE_CONNECTED || conn->count_modes == 0) {
      drmModeFreeConnector(conn);
      continue;
    }

    std::uint32_t crtc_id = find_crtc_for_connector(fd, res, conn);
    if (crtc_id == 0) {
      drmModeFreeConnector(conn);
      continue;
    }

    drmModeCrtc* crtc = drmModeGetCrtc(fd, crtc_id);
    bool is_lit = (crtc && crtc->mode_valid && crtc->buffer_id != 0);
    if (require_lit_crtc && !is_lit) {
      if (crtc) drmModeFreeCrtc(crtc);
      drmModeFreeConnector(conn);
      continue;
    }

    // Read existing FB pixel format and refuse tiled/compressed modifiers.
    DrmPixelFormat fmt = DrmPixelFormat::Xrgb8888;
    if (is_lit) {
#if defined(DRM_MODE_FB_MODIFIERS)
      drmModeFB2* fb2 = drmModeGetFB2(fd, crtc->buffer_id);
      if (fb2) {
        std::uint64_t mod = fb2->modifier;
        if (fb2->flags & DRM_MODE_FB_MODIFIERS) {
          if (mod != DRM_FORMAT_MOD_LINEAR && mod != DRM_FORMAT_MOD_INVALID) {
            log_ss << path << ": refusing non-linear modifier on fb " << crtc->buffer_id << "; ";
            drmModeFreeFB2(fb2);
            if (crtc) drmModeFreeCrtc(crtc);
            drmModeFreeConnector(conn);
            continue;
          }
        }
        DrmPixelFormat detected{};
        if (fourcc_to_format(fb2->pixel_format, detected)) {
          fmt = detected;
        }
        drmModeFreeFB2(fb2);
      }
#endif
    }

    out.fd = fd;
    out.path = path;
    out.connector_id = conn->connector_id;
    out.crtc_id = crtc_id;
    out.mode = (is_lit && crtc->mode_valid) ? crtc->mode : conn->modes[0];
    out.preferred_fmt = fmt;
    out.lit_crtc = is_lit;

    if (crtc) drmModeFreeCrtc(crtc);
    drmModeFreeConnector(conn);
    drmModeFreeResources(res);
    return true;
  }

  log_ss << path << ": no suitable connected panel (require_lit=" << require_lit_crtc << "); ";
  drmModeFreeResources(res);
  ::close(fd);
  return false;
}
#endif

#if defined(__linux__)
bool test_bit(int bit, const unsigned long* bits) {
  return (bits[bit / (8 * sizeof(unsigned long))] &
          (1UL << (bit % (8 * sizeof(unsigned long))))) != 0;
}
#endif

}  // namespace

DrmEvdevBackend::~DrmEvdevBackend() { shutdown(); }

std::vector<std::string> DrmEvdevBackend::enumerate_drm_cards() {
  std::vector<std::string> cards;
#if defined(__linux__)
  std::error_code ec;
  if (fs::exists("/dev/dri", ec)) {
    for (const auto& ent : fs::directory_iterator("/dev/dri", ec)) {
      std::string name = ent.path().filename().string();
      // Skip renderD* nodes; sort deterministically so card0 precedes card1.
      if (name.rfind("card", 0) == 0) {
        cards.push_back(ent.path().string());
      }
    }
  }
  std::sort(cards.begin(), cards.end());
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
      if (name.rfind("event", 0) == 0) {
        devs.push_back(ent.path().string());
      }
    }
  }
  std::sort(devs.begin(), devs.end());
#endif
  return devs;
}

void TouchTapQueue::push(int raw_x, int raw_y, bool pressed) {
  if (!has_last_ || pressed != last_pressed_) {
    if (queue_.size() >= kMaxQueued) {
      queue_.pop_front();
    }
    queue_.push_back(TouchSample{raw_x, raw_y, pressed});
    last_pressed_ = pressed;
    has_last_ = true;
  } else if (pressed && !queue_.empty()) {
    // Coalesce motion updates while pressed into the latest queued pressed sample.
    queue_.back().raw_x = raw_x;
    queue_.back().raw_y = raw_y;
  }
}

TouchSample TouchTapQueue::pop_or(int live_x, int live_y, bool live_pressed) {
  if (!queue_.empty()) {
    TouchSample s = queue_.front();
    queue_.pop_front();
    return s;
  }
  return TouchSample{live_x, live_y, live_pressed};
}

void DrmEvdevBackend::close_evdev_touch() {
#if defined(__linux__)
  if (touch_fd_ >= 0) {
    ::close(touch_fd_);
    touch_fd_ = -1;
  }
#else
  touch_fd_ = -1;
#endif
  mode_.touch_device_path.clear();
  touch_pressed_ = false;
  touch_queue_.clear();
}

void DrmEvdevBackend::open_best_evdev_touch() {
  close_evdev_touch();
#if defined(__linux__)
  auto devs = enumerate_evdev_devices();
  int best_score = -1;
  int best_fd = -1;
  std::string best_path;
  bool best_mt = false;
  int best_min_x = 0, best_max_x = 4095, best_min_y = 0, best_max_y = 4095;

  for (const auto& path : devs) {
    int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;

    char name[256]{};
    ::ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    std::string lower_name(name);
    std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // Skip virtual mouse nodes.
    if (lower_name.find("mouse") != std::string::npos ||
        lower_name.find("virtual") != std::string::npos) {
      ::close(fd);
      continue;
    }

    unsigned long ev_bits[(EV_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))]{};
    unsigned long abs_bits[(ABS_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))]{};
    unsigned long key_bits[(KEY_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))]{};
    unsigned long prop_bits[(INPUT_PROP_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))]{};
    ::ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits);
    if (!test_bit(EV_ABS, ev_bits) || !test_bit(EV_KEY, ev_bits)) {
      ::close(fd);
      continue;
    }
    ::ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits);
    ::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits);
    ::ioctl(fd, EVIOCGPROP(sizeof(prop_bits)), prop_bits);

    bool has_btn_touch = test_bit(BTN_TOUCH, key_bits);
    bool has_mt = test_bit(ABS_MT_POSITION_X, abs_bits) && test_bit(ABS_MT_POSITION_Y, abs_bits);
    bool has_st = test_bit(ABS_X, abs_bits) && test_bit(ABS_Y, abs_bits);
    if (!has_btn_touch || (!has_mt && !has_st)) {
      ::close(fd);
      continue;
    }

    int score = (has_mt ? 10 : 5) + (test_bit(INPUT_PROP_DIRECT, prop_bits) ? 20 : 0);
    if (score > best_score) {
      struct input_absinfo ax{}, ay{};
      int x_code = has_mt ? ABS_MT_POSITION_X : ABS_X;
      int y_code = has_mt ? ABS_MT_POSITION_Y : ABS_Y;
      ::ioctl(fd, EVIOCGABS(x_code), &ax);
      ::ioctl(fd, EVIOCGABS(y_code), &ay);

      if (best_fd >= 0) ::close(best_fd);
      best_score = score;
      best_fd = fd;
      best_path = path;
      best_mt = has_mt;
      best_min_x = ax.minimum;
      best_max_x = (ax.maximum > ax.minimum) ? ax.maximum : 4095;
      best_min_y = ay.minimum;
      best_max_y = (ay.maximum > ay.minimum) ? ay.maximum : 4095;
    } else {
      ::close(fd);
    }
  }

  if (best_fd >= 0) {
    touch_fd_ = best_fd;
    touch_is_mt_ = best_mt;
    touch_min_x_ = best_min_x;
    touch_max_x_ = best_max_x;
    touch_min_y_ = best_min_y;
    touch_max_y_ = best_max_y;
    mode_.touch_device_path = best_path;
    Logger::instance().log(
        LogLevel::Info, "evdev",
        "touch=" + best_path + (best_mt ? " (MT-B)" : " (ST)") +
            " x=[" + std::to_string(best_min_x) + "," + std::to_string(best_max_x) + "]" +
            " y=[" + std::to_string(best_min_y) + "," + std::to_string(best_max_y) + "]");
  } else {
    Logger::instance().log(LogLevel::Warn, "evdev", "no multitouch/touchscreen evdev node found");
  }
#endif
}

Error DrmEvdevBackend::initialize_headless(std::uint32_t width, std::uint32_t height,
                                           const std::string& reason) {
  shutdown();
  mode_.device_path = "headless-framebuffer";
  mode_.width = width;
  mode_.height = height;
  mode_.physical_width = width;
  mode_.physical_height = height;
  mode_.refresh_hz = 60;
  mode_.format = DrmPixelFormat::Xrgb8888;
  mode_.rotated_90_cw = false;
  mode_.real_drm = false;
  mode_.probe_summary = reason;
  active_ = true;
  Logger::instance().log(LogLevel::Info, "drm", "explicit headless mode: " + reason);
  return Error::success();
}

Error DrmEvdevBackend::initialize() {
  shutdown();
#if CRATEBRIDGE_HAVE_LIBDRM
  auto cards = enumerate_drm_cards();
  if (cards.empty()) {
    return Error::make(ErrorCode::NotFound, "No /dev/dri/card* device found");
  }

  std::ostringstream log_ss;
  ChosenConnector chosen;
  bool found = false;
  // Pass 1: prefer a connector attached to an already lit CRTC.
  for (const auto& card : cards) {
    if (probe_card_for_panel(card, true, chosen, log_ss)) {
      found = true;
      break;
    }
  }
  // Pass 2: accept any connected panel with modes.
  if (!found) {
    for (const auto& card : cards) {
      if (probe_card_for_panel(card, false, chosen, log_ss)) {
        found = true;
        break;
      }
    }
  }
  if (!found) {
    mode_.probe_summary = log_ss.str();
    return Error::make(ErrorCode::NotFound,
                       "No usable DRM panel found. Probed: " + log_ss.str());
  }

  // Try preferred pixel format first, then fallback linear formats explicitly.
  DrmPixelFormat candidates[3] = {
      chosen.preferred_fmt,
      (chosen.preferred_fmt == DrmPixelFormat::Xrgb8888) ? DrmPixelFormat::Xbgr8888
                                                         : DrmPixelFormat::Xrgb8888,
      DrmPixelFormat::Rgb565,
  };

  bool fb_ok = false;
  DrmPixelFormat chosen_fmt = DrmPixelFormat::Xrgb8888;
  for (DrmPixelFormat fmt : candidates) {
    std::uint32_t bpp = bytes_per_pixel(fmt) * 8u;
    struct drm_mode_create_dumb creq{};
    creq.width = chosen.mode.hdisplay;
    creq.height = chosen.mode.vdisplay;
    creq.bpp = bpp;
    if (drmIoctl(chosen.fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
      log_ss << "CREATE_DUMB(" << to_string(fmt) << ") failed: " << std::strerror(errno) << "; ";
      continue;
    }

    std::uint32_t fb_id = 0;
    std::uint32_t handles[4] = {creq.handle, 0, 0, 0};
    std::uint32_t pitches[4] = {creq.pitch, 0, 0, 0};
    std::uint32_t offsets[4] = {0, 0, 0, 0};
    int rc = drmModeAddFB2(chosen.fd, creq.width, creq.height, to_drm_fourcc(fmt),
                           handles, pitches, offsets, &fb_id, 0);
    if (rc != 0 && fmt == DrmPixelFormat::Xrgb8888) {
      rc = drmModeAddFB(chosen.fd, creq.width, creq.height, 24, 32,
                        creq.pitch, creq.handle, &fb_id);
    }
    if (rc != 0) {
      log_ss << "AddFB(" << to_string(fmt) << ") failed: " << std::strerror(errno) << "; ";
      struct drm_mode_destroy_dumb dreq{};
      dreq.handle = creq.handle;
      drmIoctl(chosen.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
      continue;
    }

    struct drm_mode_map_dumb mreq{};
    mreq.handle = creq.handle;
    if (drmIoctl(chosen.fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
      log_ss << "MAP_DUMB failed: " << std::strerror(errno) << "; ";
      drmModeRmFB(chosen.fd, fb_id);
      struct drm_mode_destroy_dumb dreq{};
      dreq.handle = creq.handle;
      drmIoctl(chosen.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
      continue;
    }

    void* map = ::mmap(nullptr, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                       chosen.fd, mreq.offset);
    if (map == MAP_FAILED) {
      log_ss << "mmap failed: " << std::strerror(errno) << "; ";
      drmModeRmFB(chosen.fd, fb_id);
      struct drm_mode_destroy_dumb dreq{};
      dreq.handle = creq.handle;
      drmIoctl(chosen.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
      continue;
    }

    std::memset(map, 0, creq.size);
    drm_fd_ = chosen.fd;
    fb_id_ = fb_id;
    dumb_handle_ = creq.handle;
    dumb_size_ = creq.size;
    dumb_pitch_ = creq.pitch;
    map_ptr_ = static_cast<std::uint8_t*>(map);
    chosen_fmt = fmt;
    fb_ok = true;
    break;
  }

  if (!fb_ok) {
    ::close(chosen.fd);
    return Error::make(ErrorCode::IoError,
                       "Failed creating DRM dumb framebuffer. Detail: " + log_ss.str());
  }

  drmModeCrtc* prev = drmModeGetCrtc(drm_fd_, chosen.crtc_id);
  saved_crtc_ = prev;

  int set_rc = drmModeSetCrtc(drm_fd_, chosen.crtc_id, fb_id_, 0, 0,
                              &chosen.connector_id, 1, &chosen.mode);
  if (set_rc != 0) {
    std::string err = "drmModeSetCrtc failed: " + std::string(std::strerror(errno));
    shutdown();
    return Error::make(ErrorCode::IoError, err);
  }

  mode_.device_path = chosen.path;
  mode_.physical_width = chosen.mode.hdisplay;
  mode_.physical_height = chosen.mode.vdisplay;
  mode_.rotated_90_cw = (mode_.physical_width < mode_.physical_height);
  mode_.width = mode_.rotated_90_cw ? mode_.physical_height : mode_.physical_width;
  mode_.height = mode_.rotated_90_cw ? mode_.physical_width : mode_.physical_height;
  mode_.refresh_hz = chosen.mode.vrefresh;
  mode_.crtc_id = chosen.crtc_id;
  mode_.connector_id = chosen.connector_id;
  mode_.format = chosen_fmt;
  mode_.real_drm = true;
  mode_.probe_summary = log_ss.str();
  active_ = true;

  Logger::instance().log(
      LogLevel::Info, "drm",
      "active card=" + mode_.device_path +
          " lit=" + (chosen.lit_crtc ? "yes" : "no") +
          " phys=" + std::to_string(mode_.physical_width) + "x" + std::to_string(mode_.physical_height) +
          " logical=" + std::to_string(mode_.width) + "x" + std::to_string(mode_.height) +
          " rot90=" + (mode_.rotated_90_cw ? "yes" : "no") +
          " fmt=" + to_string(mode_.format));

  open_best_evdev_touch();
  return Error::success();
#else
  return initialize_headless(1280, 800, "CRATEBRIDGE_HAVE_LIBDRM=0 on this host");
#endif
}

void DrmEvdevBackend::flush_rect(int x1, int y1, int x2, int y2,
                                 const std::uint32_t* src_xrgb,
                                 int src_stride_px,
                                 bool commit_frame) {
  (void)commit_frame;
  std::lock_guard<std::mutex> lock(fb_mutex_);
  if (!active_ || !map_ptr_ || !src_xrgb) return;
  std::uint32_t bpp = bytes_per_pixel(mode_.format);
  int lx_min = std::max(0, x1);
  int ly_min = std::max(0, y1);
  int lx_max = std::min(static_cast<int>(mode_.width) - 1, x2);
  int ly_max = std::min(static_cast<int>(mode_.height) - 1, y2);

  for (int ly = ly_min; ly <= ly_max; ++ly) {
    const std::uint32_t* row = src_xrgb + (ly - y1) * src_stride_px;
    for (int lx = lx_min; lx <= lx_max; ++lx) {
      std::uint32_t px = 0, py = 0;
      map_logical_to_physical(static_cast<std::uint32_t>(lx),
                              static_cast<std::uint32_t>(ly),
                              mode_.physical_width, mode_.physical_height,
                              mode_.rotated_90_cw, px, py);
      std::size_t off = static_cast<std::size_t>(py) * dumb_pitch_ +
                        static_cast<std::size_t>(px) * bpp;
      if (off + bpp <= dumb_size_) {
        convert_xrgb8888_pixel(row[lx - x1], mode_.format, map_ptr_ + off);
      }
    }
  }
}

bool DrmEvdevBackend::capture_logical_rgb(std::vector<std::uint8_t>& out_rgb,
                                          std::uint32_t& out_w,
                                          std::uint32_t& out_h) const {
  std::lock_guard<std::mutex> lock(fb_mutex_);
  if (!active_ || !map_ptr_ || !mode_.real_drm ||
      mode_.width == 0 || mode_.height == 0) {
    return false;
  }
  out_w = mode_.width;
  out_h = mode_.height;
  out_rgb.resize(static_cast<std::size_t>(out_w) * out_h * 3u);
  std::uint32_t bpp = bytes_per_pixel(mode_.format);

  for (std::uint32_t ly = 0; ly < out_h; ++ly) {
    for (std::uint32_t lx = 0; lx < out_w; ++lx) {
      std::uint32_t px = 0, py = 0;
      map_logical_to_physical(lx, ly, mode_.physical_width, mode_.physical_height,
                              mode_.rotated_90_cw, px, py);
      std::size_t off = static_cast<std::size_t>(py) * dumb_pitch_ +
                        static_cast<std::size_t>(px) * bpp;
      std::size_t dst_off = (static_cast<std::size_t>(ly) * out_w + lx) * 3u;
      if (off + bpp > dumb_size_) {
        out_rgb[dst_off] = out_rgb[dst_off + 1] = out_rgb[dst_off + 2] = 0;
        continue;
      }
      const std::uint8_t* src = map_ptr_ + off;
      if (mode_.format == DrmPixelFormat::Xrgb8888) {
        out_rgb[dst_off] = src[2];      // R
        out_rgb[dst_off + 1] = src[1];  // G
        out_rgb[dst_off + 2] = src[0];  // B
      } else if (mode_.format == DrmPixelFormat::Xbgr8888) {
        out_rgb[dst_off] = src[0];      // R
        out_rgb[dst_off + 1] = src[1];  // G
        out_rgb[dst_off + 2] = src[2];  // B
      } else {
        std::uint16_t v = static_cast<std::uint16_t>(src[0] | (src[1] << 8));
        out_rgb[dst_off] = static_cast<std::uint8_t>(((v >> 11) & 0x1Fu) * 255u / 31u);
        out_rgb[dst_off + 1] = static_cast<std::uint8_t>(((v >> 5) & 0x3Fu) * 255u / 63u);
        out_rgb[dst_off + 2] = static_cast<std::uint8_t>((v & 0x1Fu) * 255u / 31u);
      }
    }
  }
  return true;
}

void DrmEvdevBackend::poll_touch(TouchState& out) {
#if defined(__linux__)
  if (touch_fd_ >= 0) {
    struct input_event ev{};
    bool pending_sync = false;
    while (::read(touch_fd_, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
      if (ev.type == EV_ABS) {
        if (touch_is_mt_) {
          if (ev.code == ABS_MT_SLOT) {
            touch_slot_ = ev.value;
          } else if (touch_slot_ == 0) {
            if (ev.code == ABS_MT_POSITION_X) { touch_raw_x_ = ev.value; pending_sync = true; }
            else if (ev.code == ABS_MT_POSITION_Y) { touch_raw_y_ = ev.value; pending_sync = true; }
            else if (ev.code == ABS_MT_TRACKING_ID) {
              touch_pressed_ = (ev.value >= 0);
              pending_sync = true;
            }
          }
        } else {
          if (ev.code == ABS_X) { touch_raw_x_ = ev.value; pending_sync = true; }
          else if (ev.code == ABS_Y) { touch_raw_y_ = ev.value; pending_sync = true; }
        }
      } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
        touch_pressed_ = (ev.value != 0);
        pending_sync = true;
      } else if (ev.type == EV_SYN && ev.code == SYN_REPORT && pending_sync) {
        // Latch each EV_SYN-delimited state transition so a quick DOWN -> UP
        // tap completing inside a single 16 ms frame is delivered across polls.
        touch_queue_.push(touch_raw_x_, touch_raw_y_, touch_pressed_);
        pending_sync = false;
      }
    }
    if (pending_sync) {
      touch_queue_.push(touch_raw_x_, touch_raw_y_, touch_pressed_);
    }
  }
#endif
  TouchSample s = touch_queue_.pop_or(touch_raw_x_, touch_raw_y_, touch_pressed_);
  out.has_device = (touch_fd_ >= 0);
  out.pressed = s.pressed;
  map_touch_to_logical(s.raw_x, s.raw_y,
                       touch_min_x_, touch_max_x_,
                       touch_min_y_, touch_max_y_,
                       mode_.physical_width, mode_.physical_height,
                       mode_.rotated_90_cw, out.x, out.y);
}

void DrmEvdevBackend::shutdown() {
  std::lock_guard<std::mutex> lock(fb_mutex_);
  close_evdev_touch();
#if CRATEBRIDGE_HAVE_LIBDRM
  if (drm_fd_ >= 0) {
    if (saved_crtc_) {
      auto* prev = static_cast<drmModeCrtc*>(saved_crtc_);
      if (prev->buffer_id != 0) {
        std::uint32_t conn_id = mode_.connector_id;
        drmModeSetCrtc(drm_fd_, prev->crtc_id, prev->buffer_id,
                       prev->x, prev->y, &conn_id, 1, &prev->mode);
      }
      drmModeFreeCrtc(prev);
      saved_crtc_ = nullptr;
    }
    if (map_ptr_ && dumb_size_ > 0) {
      ::munmap(map_ptr_, dumb_size_);
      map_ptr_ = nullptr;
    }
    if (fb_id_ != 0) {
      drmModeRmFB(drm_fd_, fb_id_);
      fb_id_ = 0;
    }
    if (dumb_handle_ != 0) {
      struct drm_mode_destroy_dumb dreq{};
      dreq.handle = dumb_handle_;
      drmIoctl(drm_fd_, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
      dumb_handle_ = 0;
    }
    ::close(drm_fd_);
    drm_fd_ = -1;
  }
#endif
  dumb_size_ = 0;
  dumb_pitch_ = 0;
  active_ = false;
}

}  // namespace cratebridge
