#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "core/app_state.hpp"
#include "core/logger.hpp"
#include "core/path_safety.hpp"
#include "vfs/staging_cache.hpp"
#include "vfs/vfs_protocol.hpp"

namespace {

volatile std::sig_atomic_t g_stop = 0;

void handle_term(int) { g_stop = 1; }

void apply_socket_timeouts(int fd, int timeout_ms) {
  struct timeval tv{};
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

bool read_exact(int fd, std::uint8_t* dst, std::size_t n) {
  std::size_t got = 0;
  while (got < n) {
    ssize_t r = ::recv(fd, dst + got, n - got, 0);
    if (r <= 0) return false;
    got += static_cast<std::size_t>(r);
  }
  return true;
}

bool write_all(int fd, const std::uint8_t* src, std::size_t n) {
  std::size_t sent = 0;
  while (sent < n) {
    ssize_t w = ::send(fd, src + sent, n - sent, MSG_NOSIGNAL);
    if (w <= 0) return false;
    sent += static_cast<std::size_t>(w);
  }
  return true;
}

bool recv_frame(int fd, cratebridge::vfs::VfsFrame& out) {
  std::uint8_t hdr[8];
  if (!read_exact(fd, hdr, sizeof(hdr))) return false;
  std::uint32_t jlen = (static_cast<std::uint32_t>(hdr[0]) << 24) |
                       (static_cast<std::uint32_t>(hdr[1]) << 16) |
                       (static_cast<std::uint32_t>(hdr[2]) << 8) |
                       static_cast<std::uint32_t>(hdr[3]);
  std::uint32_t blen = (static_cast<std::uint32_t>(hdr[4]) << 24) |
                       (static_cast<std::uint32_t>(hdr[5]) << 16) |
                       (static_cast<std::uint32_t>(hdr[6]) << 8) |
                       static_cast<std::uint32_t>(hdr[7]);
  if (jlen > cratebridge::vfs::kMaxVfsFrameBytes ||
      blen > cratebridge::vfs::kMaxVfsFrameBytes) {
    return false;
  }
  out.json_control.resize(jlen);
  if (jlen > 0 && !read_exact(fd, reinterpret_cast<std::uint8_t*>(out.json_control.data()), jlen)) {
    return false;
  }
  out.binary_data.resize(blen);
  if (blen > 0 && !read_exact(fd, out.binary_data.data(), blen)) {
    return false;
  }
  return true;
}

bool send_json(int fd, const nlohmann::json& j) {
  cratebridge::vfs::VfsFrame f{j.dump(), {}};
  auto wire = cratebridge::vfs::encode_vfs_frame(f);
  return write_all(fd, wire.data(), wire.size());
}

void block_nonessential_signals() {
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGPIPE);
  sigaddset(&mask, SIGHUP);
  sigaddset(&mask, SIGUSR1);
  sigaddset(&mask, SIGUSR2);
  ::sigprocmask(SIG_BLOCK, &mask, nullptr);
}

void handle_client(int client_fd,
                   const cratebridge::AppState& state,
                   cratebridge::vfs::StagingCache& cache) {
  apply_socket_timeouts(client_fd, cratebridge::vfs::kVfsSocketTimeoutMs);
  cratebridge::vfs::VfsFrame req;
  if (!recv_frame(client_fd, req)) return;

  auto j = nlohmann::json::parse(req.json_control, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    send_json(client_fd, {{"ok", false}, {"errno", EINVAL}, {"error", "invalid json"}});
    return;
  }
  std::string op = j.value("op", std::string{});
  std::string path = j.value("path", std::string{});

  // Explicitly refuse destructive remote operations (D14).
  if (cratebridge::vfs::is_disallowed_remote_op(op)) {
    send_json(client_fd, {{"ok", false}, {"errno", EROFS},
                          {"error", "rename/move/delete disabled on remote mounts"}});
    return;
  }

  if (op == "ping") {
    send_json(client_fd, {{"ok", true}, {"profiles", state.settings.profiles.size()}});
    return;
  }

  auto norm = cratebridge::normalize_relative_path(path);
  if (!norm.ok()) {
    send_json(client_fd, {{"ok", false}, {"errno", EINVAL}, {"error", norm.error.message}});
    return;
  }

  if (op == "stat" || op == "open") {
    if (norm.value.empty()) {
      send_json(client_fd, {{"ok", true}, {"is_dir", true}, {"size", 0}});
      return;
    }
    auto staged = cache.lookup(norm.value);
    if (staged.ok()) {
      send_json(client_fd, {{"ok", true}, {"staged_path", staged.value}, {"is_dir", false}});
      return;
    }
    // Option B scaffold: remote SMB2/3 + AFP fetch hook plugs in here once
    // verified on target hardware with manual LD_PRELOAD testing.
    send_json(client_fd, {{"ok", false}, {"errno", EIO},
                          {"error", "remote staging backend offline (scaffold)"}});
    return;
  }

  if (op == "list") {
    auto arr = nlohmann::json::array();
    if (norm.value.empty()) {
      for (const auto& p : state.settings.profiles) {
        arr.push_back({{"name", p.id}, {"is_dir", true}, {"label", p.label}});
      }
      send_json(client_fd, {{"ok", true}, {"entries", arr}});
      return;
    }
    send_json(client_fd, {{"ok", false}, {"errno", EIO},
                          {"error", "remote list backend offline (scaffold)"}});
    return;
  }

  if (op == "write_stage") {
    auto put_res = cache.put(norm.value, req.binary_data);
    if (!put_res.ok()) {
      send_json(client_fd, {{"ok", false}, {"errno", EIO}, {"error", put_res.error.message}});
      return;
    }
    send_json(client_fd, {{"ok", true}, {"staged_path", put_res.value}});
    return;
  }

  send_json(client_fd, {{"ok", false}, {"errno", ENOSYS}, {"error", "unsupported op"}});
}

}  // namespace

int main(int argc, char** argv) {
  std::string sock_path = cratebridge::vfs::kDefaultSocketPath;
  std::string settings_path = "/tmp/cratebridge-settings.json";
  std::string cache_dir = "/tmp/cratebridge-vfs-cache";

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--socket" && i + 1 < argc) sock_path = argv[++i];
    else if (a == "--settings" && i + 1 < argc) settings_path = argv[++i];
    else if (a == "--cache-dir" && i + 1 < argc) cache_dir = argv[++i];
  }

  // Always run below MPC audio priority (nice 10) and mask non-essential signals.
  if (::nice(10) == -1 && errno != 0) {
    cratebridge::Logger::instance().log(cratebridge::LogLevel::Warn, "vfs-daemon",
                                        "nice(10) did not adjust priority");
  }
  block_nonessential_signals();
  std::signal(SIGINT, handle_term);
  std::signal(SIGTERM, handle_term);

  cratebridge::AppState state;
  state.settings_path = settings_path;
  auto loaded = cratebridge::AppSettings::load_from_file(settings_path);
  if (loaded.ok()) {
    state.settings = std::move(loaded.value);
  }
  cratebridge::vfs::StagingCache cache(cache_dir);

  ::unlink(sock_path.c_str());
  int srv_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (srv_fd < 0) {
    std::cerr << "cratebridge-daemon: socket() failed: " << std::strerror(errno) << "\n";
    return 1;
  }

  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (sock_path.size() >= sizeof(addr.sun_path)) {
    std::cerr << "cratebridge-daemon: socket path too long\n";
    ::close(srv_fd);
    return 1;
  }
  std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);

  if (::bind(srv_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    std::cerr << "cratebridge-daemon: bind() failed: " << std::strerror(errno) << "\n";
    ::close(srv_fd);
    return 1;
  }
  ::chmod(sock_path.c_str(), 0600);
  if (::listen(srv_fd, 8) != 0) {
    std::cerr << "cratebridge-daemon: listen() failed: " << std::strerror(errno) << "\n";
    ::close(srv_fd);
    ::unlink(sock_path.c_str());
    return 1;
  }

  // Short accept timeout so SIGTERM exits promptly.
  apply_socket_timeouts(srv_fd, 500);
  std::cout << "cratebridge-daemon listening on " << sock_path
            << " profiles=" << state.settings.profiles.size() << "\n";

  while (!g_stop) {
    int cfd = ::accept(srv_fd, nullptr, nullptr);
    if (cfd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
      break;
    }
    handle_client(cfd, state, cache);
    ::close(cfd);
  }

  ::close(srv_fd);
  ::unlink(sock_path.c_str());
  return 0;
}
