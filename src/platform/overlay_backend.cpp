#include "platform/overlay_backend.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(__linux__)
#include <fcntl.h>
#include <linux/futex.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

OverlayBackend::~OverlayBackend() { shutdown(); }

bool OverlayBackend::parse_shim_ready(const std::string& path,
                                      std::uint32_t& out_w,
                                      std::uint32_t& out_h,
                                      std::uint32_t& out_rot) const {
  std::ifstream ifs(path);
  if (!ifs) return false;
  bool saw_abi = false;
  std::uint32_t phys_w = 0;
  std::uint32_t phys_h = 0;
  std::uint32_t rot = 0;
  std::string line;
  while (std::getline(ifs, line)) {
    if (line.rfind("abi=", 0) == 0) {
      if (std::strtoul(line.c_str() + 4, nullptr, 10) == CB_DS_ABI_VERSION) {
        saw_abi = true;
      }
    } else if (line.rfind("w=", 0) == 0) {
      phys_w = static_cast<std::uint32_t>(std::strtoul(line.c_str() + 2, nullptr, 10));
    } else if (line.rfind("h=", 0) == 0) {
      phys_h = static_cast<std::uint32_t>(std::strtoul(line.c_str() + 2, nullptr, 10));
    } else if (line.rfind("rot=", 0) == 0) {
      rot = cb_ds_norm_rotation(
          static_cast<std::uint32_t>(std::strtoul(line.c_str() + 4, nullptr, 10)));
    }
  }
  if (!saw_abi || phys_w == 0 || phys_h == 0) return false;
  out_rot = rot;
  if (rot == 90u || rot == 270u) {
    out_w = phys_h;
    out_h = phys_w;
  } else {
    out_w = phys_w;
    out_h = phys_h;
  }
  return true;
}

Error OverlayBackend::initialize(const std::string& dir,
                                 std::uint32_t default_width,
                                 std::uint32_t default_height,
                                 bool use_memory_only) {
  shutdown();

  dir_ = dir.empty() ? std::string(CB_DS_DIR) : dir;
  frame_path_ = dir_ + "/" + CB_DS_FRAME_FILE;
  sock_path_ = dir_ + "/" + CB_DS_SOCK_FILE;
  open_path_ = dir_ + "/" + CB_DS_OPEN_FILE;

  std::uint32_t log_w = default_width > 0 ? default_width : 1280u;
  std::uint32_t log_h = default_height > 0 ? default_height : 800u;
  std::uint32_t rot = 0u;
  parse_shim_ready(dir_ + "/" + CB_DS_READY_FILE, log_w, log_h, rot);

  const std::uint32_t phys_w = (rot == 90u || rot == 270u) ? log_h : log_w;
  const std::uint32_t phys_h = (rot == 90u || rot == 270u) ? log_w : log_h;
  const std::size_t total_bytes = cb_ds_frame_bytes(log_w, log_h);

  memory_only_ = use_memory_only;
#if !defined(__linux__)
  memory_only_ = true;
#endif

  if (memory_only_) {
    mem_buf_.assign(total_bytes, 0);
    shm_ptr_ = mem_buf_.data();
    shm_size_ = total_bytes;
  } else {
#if defined(__linux__)
    std::error_code ec;
    fs::create_directories(dir_, ec);
    int fd = ::open(frame_path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) {
      return Error::make(ErrorCode::IoError,
                         "OverlayBackend failed to open frame.raw: " +
                             std::string(std::strerror(errno)));
    }
    if (::ftruncate(fd, static_cast<off_t>(total_bytes)) != 0) {
      int e = errno;
      ::close(fd);
      return Error::make(ErrorCode::IoError,
                         "OverlayBackend ftruncate failed: " + std::string(std::strerror(e)));
    }
    void* mapped = ::mmap(nullptr, total_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
      int e = errno;
      ::close(fd);
      return Error::make(ErrorCode::IoError,
                         "OverlayBackend mmap failed: " + std::string(std::strerror(e)));
    }
    shm_fd_ = fd;
    shm_size_ = total_bytes;
    shm_ptr_ = static_cast<std::uint8_t*>(mapped);
    std::memset(shm_ptr_, 0, total_bytes);

    // Bind non-blocking AF_UNIX SOCK_DGRAM input.sock for touch + MIDI + exit requests.
    ::unlink(sock_path_.c_str());
    int sfd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (sfd >= 0) {
      int rcvbuf = 262144;
      (void)::setsockopt(sfd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
      struct sockaddr_un addr{};
      addr.sun_family = AF_UNIX;
      if (sock_path_.size() < sizeof(addr.sun_path)) {
        std::strncpy(addr.sun_path, sock_path_.c_str(), sizeof(addr.sun_path) - 1);
        if (::bind(sfd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
          ::chmod(sock_path_.c_str(), 0600);
          sock_fd_ = sfd;
        } else {
          ::close(sfd);
        }
      } else {
        ::close(sfd);
      }
    }
#endif
  }

  hdr_ = reinterpret_cast<CbDsHeader*>(shm_ptr_);
  pixels_ = reinterpret_cast<std::uint32_t*>(shm_ptr_ + CB_DS_PIXEL_OFFSET);
  hdr_->magic = CB_DS_MAGIC;
  hdr_->abi_version = CB_DS_ABI_VERSION;
  hdr_->width = log_w;
  hdr_->height = log_h;
  hdr_->stride_px = log_w;
  hdr_->rotation = rot;
  hdr_->cell_w = CB_DS_CELL_W;
  hdr_->cell_h = CB_DS_CELL_H;
  hdr_->grid_cols = std::min<std::uint32_t>(
      CB_DS_MAX_COLS, (log_w + CB_DS_CELL_W - 1u) / CB_DS_CELL_W);
  hdr_->grid_rows = std::min<std::uint32_t>(
      CB_DS_MAX_ROWS, (log_h + CB_DS_CELL_H - 1u) / CB_DS_CELL_H);
  hdr_->pixel_offset = CB_DS_PIXEL_OFFSET;
  hdr_->frame_seq = 0u;
#if defined(__linux__)
  hdr_->client_pid = static_cast<std::uint32_t>(::getpid());
#else
  hdr_->client_pid = 0u;
#endif

  mode_.device_path = memory_only_ ? "overlay-memory" : frame_path_;
  mode_.width = log_w;
  mode_.height = log_h;
  mode_.physical_width = phys_w;
  mode_.physical_height = phys_h;
  mode_.refresh_hz = 60;
  mode_.format = DrmPixelFormat::Xrgb8888;
  mode_.rotated_90_cw = (rot == 270u);
  mode_.real_drm = !memory_only_;
  mode_.touch_device_path = (sock_fd_ >= 0) ? sock_path_ : "";
  mode_.probe_summary = "OpenMPC-style SHM overlay rot=" + std::to_string(rot);
  active_ = true;
  visible_ = false;
  keepalive_visible_.store(false);
  note_ui_alive();
  touch_queue_.clear();
#if defined(__linux__)
  if (!memory_only_) {
    keepalive_stop_.store(false);
    keepalive_thread_ = std::thread([this]() { keepalive_loop(); });
  }
#endif
  return Error::success();
}

void OverlayBackend::note_ui_alive() {
  using namespace std::chrono;
  const auto ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
  ui_alive_ms_.store(ms);
}

void OverlayBackend::touch_keepalive_file() {
#if defined(__linux__)
  if (memory_only_ || open_path_.empty()) return;
  int fd = ::open(open_path_.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
  if (fd >= 0) {
    (void)::futimens(fd, nullptr);
    ::close(fd);
  }
#endif
}

void OverlayBackend::keepalive_loop() {
  using namespace std::chrono;
  auto last_touch = steady_clock::now() - milliseconds(500);
  while (!keepalive_stop_.load()) {
    if (keepalive_visible_.load()) {
      const auto now = steady_clock::now();
      const auto now_ms = duration_cast<milliseconds>(now.time_since_epoch()).count();
      const auto alive_age_ms = now_ms - ui_alive_ms_.load();
      // Keep <dir>/open fresh during brief 2-3 s LVGL/render bursts, while
      // still releasing MPC's framebuffer if the UI loop genuinely hangs (>5 s).
      if (alive_age_ms < 5000 &&
          duration_cast<milliseconds>(now - last_touch).count() >= 500) {
        touch_keepalive_file();
        last_touch = now;
      }
    }
    std::this_thread::sleep_for(milliseconds(100));
  }
}

void OverlayBackend::set_visible(bool visible) {
  visible_ = visible;
  keepalive_visible_.store(visible);
  if (visible) note_ui_alive();
  if (memory_only_ || open_path_.empty()) {
    if (visible && hdr_) cb_ds_mark_all_dirty(hdr_);
    return;
  }
#if defined(__linux__)
  if (visible) {
    touch_keepalive_file();
    if (hdr_) {
      std::lock_guard<std::mutex> lock(fb_mutex_);
      cb_ds_mark_all_dirty(hdr_);
      hdr_->qlink_bank_led = static_cast<std::uint32_t>(std::clamp(desired_qlink_bank_, 1, 3));
      cb_ds_atomic_inc_u32(&hdr_->qlink_bank_seq);
      cb_ds_atomic_inc_u32(&hdr_->frame_seq);
    }
    wake_shim();
  } else {
    ::unlink(open_path_.c_str());
    touch_queue_.clear();
    touch_pressed_ = false;
  }
#endif
}

void OverlayBackend::touch_keepalive() {
  if (!visible_ || memory_only_ || open_path_.empty()) return;
  note_ui_alive();
  touch_keepalive_file();
}

void OverlayBackend::wake_shim() {
#if defined(__linux__)
  if (hdr_ && !memory_only_) {
    ::syscall(SYS_futex, &hdr_->frame_seq, FUTEX_WAKE, 1, nullptr, nullptr, 0);
  }
#endif
}

void OverlayBackend::flush_rect(int x1, int y1, int x2, int y2,
                                const std::uint32_t* src_xrgb,
                                int src_stride_px,
                                bool commit_frame) {
  std::lock_guard<std::mutex> lock(fb_mutex_);
  if (!active_ || !hdr_ || !pixels_ || !src_xrgb) return;
  int lx_min = std::max(0, x1);
  int ly_min = std::max(0, y1);
  int lx_max = std::min(static_cast<int>(hdr_->width) - 1, x2);
  int ly_max = std::min(static_cast<int>(hdr_->height) - 1, y2);
  if (lx_min <= lx_max && ly_min <= ly_max) {
    const std::size_t copy_px = static_cast<std::size_t>(lx_max - lx_min + 1);
    for (int ly = ly_min; ly <= ly_max; ++ly) {
      const std::uint32_t* src = src_xrgb + (ly - y1) * src_stride_px + (lx_min - x1);
      std::uint32_t* dst = pixels_ + static_cast<std::size_t>(ly) * hdr_->stride_px + lx_min;
      std::memcpy(dst, src, copy_px * sizeof(std::uint32_t));
    }
    cb_ds_mark_dirty(hdr_, lx_min, ly_min, lx_max, ly_max);
  }
  if (commit_frame) {
    cb_ds_atomic_inc_u32(&hdr_->frame_seq);
    wake_shim();
  }
}

bool OverlayBackend::capture_logical_rgb(std::vector<std::uint8_t>& out_rgb,
                                         std::uint32_t& out_w,
                                         std::uint32_t& out_h) const {
  std::lock_guard<std::mutex> lock(fb_mutex_);
  if (!active_ || !hdr_ || !pixels_ || hdr_->width == 0 || hdr_->height == 0) {
    return false;
  }
  out_w = hdr_->width;
  out_h = hdr_->height;
  out_rgb.resize(static_cast<std::size_t>(out_w) * out_h * 3u);
  for (std::uint32_t y = 0; y < out_h; ++y) {
    const std::uint32_t* row = pixels_ + static_cast<std::size_t>(y) * hdr_->stride_px;
    std::uint8_t* dst = out_rgb.data() + static_cast<std::size_t>(y) * out_w * 3u;
    for (std::uint32_t x = 0; x < out_w; ++x) {
      std::uint32_t px = row[x];
      dst[x * 3u] = static_cast<std::uint8_t>((px >> 16) & 0xFFu);      // R
      dst[x * 3u + 1u] = static_cast<std::uint8_t>((px >> 8) & 0xFFu);  // G
      dst[x * 3u + 2u] = static_cast<std::uint8_t>(px & 0xFFu);         // B
    }
  }
  return true;
}

void OverlayBackend::drain_input_socket() {
#if defined(__linux__)
  if (sock_fd_ < 0) return;
  CbDsInputPacket pkt{};
  for (;;) {
    ssize_t n = ::recv(sock_fd_, &pkt, sizeof(pkt), 0);
    if (n != static_cast<ssize_t>(sizeof(pkt))) break;
    if (pkt.magic != CB_DS_MAGIC) continue;
    if (pkt.kind == CB_DS_MSG_TOUCH) {
      touch_raw_x_ = static_cast<int>(pkt.a);
      touch_raw_y_ = static_cast<int>(pkt.b);
      touch_pressed_ = (pkt.c != 0u);
      touch_queue_.push(touch_raw_x_, touch_raw_y_, touch_pressed_);
    } else if (pkt.kind == CB_DS_MSG_MIDI && pkt.a > 0u && pkt.a <= sizeof(pkt.data)) {
      ForwardedMidiChunk chunk;
      chunk.port_id = (pkt.b == 1u) ? "private" : "public";
      chunk.bytes.assign(pkt.data, pkt.data + pkt.a);
      std::lock_guard<std::mutex> lock(input_mutex_);
      if (!pending_midi_.empty() &&
          pending_midi_.back().port_id == chunk.port_id &&
          pending_midi_.back().bytes.size() + chunk.bytes.size() <= 256u) {
        pending_midi_.back().bytes.insert(pending_midi_.back().bytes.end(),
                                          chunk.bytes.begin(), chunk.bytes.end());
      } else if (pending_midi_.size() < 2048u) {
        pending_midi_.push_back(std::move(chunk));
      }
    } else if (pkt.kind == CB_DS_MSG_EXIT_REQUEST) {
      std::lock_guard<std::mutex> lock(input_mutex_);
      pending_exit_request_ = true;
    }
  }
#endif
}

void OverlayBackend::poll_touch(TouchState& out) {
  drain_input_socket();
  TouchSample s = touch_queue_.pop_or(touch_raw_x_, touch_raw_y_, touch_pressed_);
  out.has_device = (sock_fd_ >= 0);
  out.pressed = s.pressed;
  out.x = std::clamp(s.raw_x, 0, static_cast<int>(mode_.width > 0 ? mode_.width - 1u : 0u));
  out.y = std::clamp(s.raw_y, 0, static_cast<int>(mode_.height > 0 ? mode_.height - 1u : 0u));
}

std::vector<ForwardedMidiChunk> OverlayBackend::drain_midi_packets() {
  drain_input_socket();
  std::vector<ForwardedMidiChunk> out;
  std::lock_guard<std::mutex> lock(input_mutex_);
  while (!pending_midi_.empty()) {
    out.push_back(std::move(pending_midi_.front()));
    pending_midi_.pop_front();
  }
  return out;
}

bool OverlayBackend::take_exit_request() {
  drain_input_socket();
  std::lock_guard<std::mutex> lock(input_mutex_);
  bool r = pending_exit_request_;
  pending_exit_request_ = false;
  return r;
}

void OverlayBackend::set_qlink_bank_led(int bank) {
  desired_qlink_bank_ = std::clamp(bank, 1, 3);
  if (!hdr_) return;
  std::lock_guard<std::mutex> lock(fb_mutex_);
  hdr_->qlink_bank_led = static_cast<std::uint32_t>(desired_qlink_bank_);
  cb_ds_atomic_inc_u32(&hdr_->qlink_bank_seq);
}

void OverlayBackend::shutdown() {
  keepalive_visible_.store(false);
  keepalive_stop_.store(true);
  if (keepalive_thread_.joinable()) {
    keepalive_thread_.join();
  }
  std::lock_guard<std::mutex> lock(fb_mutex_);
  visible_ = false;
#if defined(__linux__)
  if (!memory_only_ && !open_path_.empty()) {
    ::unlink(open_path_.c_str());
  }
  if (sock_fd_ >= 0) {
    ::close(sock_fd_);
    sock_fd_ = -1;
  }
  if (!memory_only_ && !sock_path_.empty()) {
    ::unlink(sock_path_.c_str());
  }
  if (!memory_only_ && shm_ptr_ && shm_size_ > 0) {
    ::munmap(shm_ptr_, shm_size_);
  }
  if (shm_fd_ >= 0) {
    ::close(shm_fd_);
    shm_fd_ = -1;
  }
#endif
  shm_ptr_ = nullptr;
  shm_size_ = 0;
  mem_buf_.clear();
  hdr_ = nullptr;
  pixels_ = nullptr;
  active_ = false;
  touch_queue_.clear();
  std::lock_guard<std::mutex> ilock(input_mutex_);
  pending_midi_.clear();
  pending_exit_request_ = false;
}

}  // namespace cratebridge
