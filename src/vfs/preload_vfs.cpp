#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

#include "vfs/vfs_protocol.hpp"

namespace {

thread_local bool g_in_hook = false;

struct HookGuard {
  bool active = false;
  HookGuard() {
    if (!g_in_hook) {
      g_in_hook = true;
      active = true;
    }
  }
  ~HookGuard() {
    if (active) g_in_hook = false;
  }
};

void* resolve_next(const char* name) {
  void* fn = ::dlsym(RTLD_NEXT, name);
  if (!fn) fn = ::dlvsym(RTLD_NEXT, name, "GLIBC_2.34");
  if (!fn) fn = ::dlvsym(RTLD_NEXT, name, "GLIBC_2.17");
  return fn;
}

using OpenFn = int (*)(const char*, int, ...);
using OpenatFn = int (*)(int, const char*, int, ...);
using UnlinkFn = int (*)(const char*);
using RenameFn = int (*)(const char*, const char*);

OpenFn real_open() {
  static OpenFn fn = reinterpret_cast<OpenFn>(resolve_next("open"));
  return fn;
}
OpenFn real_open64() {
  static OpenFn fn = reinterpret_cast<OpenFn>(resolve_next("open64"));
  return fn;
}
OpenatFn real_openat() {
  static OpenatFn fn = reinterpret_cast<OpenatFn>(resolve_next("openat"));
  return fn;
}
UnlinkFn real_unlink() {
  static UnlinkFn fn = reinterpret_cast<UnlinkFn>(resolve_next("unlink"));
  return fn;
}
RenameFn real_rename() {
  static RenameFn fn = reinterpret_cast<RenameFn>(resolve_next("rename"));
  return fn;
}

const char* vfs_root() {
  static const char* root = []() -> const char* {
    const char* env = std::getenv("CRATEBRIDGE_VFS_ROOT");
    return (env && env[0] != '\0') ? env : cratebridge::vfs::kDefaultVfsRoot;
  }();
  return root;
}

const char* daemon_sock_path() {
  static const char* sock = []() -> const char* {
    const char* env = std::getenv("CRATEBRIDGE_DAEMON_SOCK");
    return (env && env[0] != '\0') ? env : cratebridge::vfs::kDefaultSocketPath;
  }();
  return sock;
}

// Strict exec guard: never activate inside shells, systemd, sshd, helpers,
// or CrateBridge itself.
bool hooks_enabled_for_process() {
  static const bool enabled = []() -> bool {
    HookGuard g;
    OpenFn ro = real_open();
    if (!ro) return false;
    int fd = ro("/proc/self/cmdline", O_RDONLY);
    if (fd < 0) return false;
    char buf[256]{};
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n <= 0) return false;
    return cratebridge::vfs::is_mpc_process_name(std::string(buf, static_cast<std::size_t>(n)));
  }();
  return enabled;
}

// Non-blocking connect + bounded poll timeout so a dead daemon never stalls MPC.
int connect_daemon_bounded(int& out_errno) {
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
  if (fd < 0) {
    out_errno = EIO;
    return -1;
  }
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const char* sp = daemon_sock_path();
  if (std::strlen(sp) >= sizeof(addr.sun_path)) {
    ::close(fd);
    out_errno = EIO;
    return -1;
  }
  std::strncpy(addr.sun_path, sp, sizeof(addr.sun_path) - 1);

  int rc = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
  if (rc < 0 && errno != EINPROGRESS) {
    out_errno = (errno == EAGAIN || errno == ETIMEDOUT) ? ETIMEDOUT : EIO;
    ::close(fd);
    return -1;
  }
  if (rc < 0) {
    struct pollfd pfd{fd, POLLOUT, 0};
    int prc = ::poll(&pfd, 1, cratebridge::vfs::kVfsSocketTimeoutMs);
    if (prc <= 0) {
      ::close(fd);
      out_errno = (prc == 0) ? ETIMEDOUT : EIO;
      return -1;
    }
    int so_err = 0;
    socklen_t len = sizeof(so_err);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) != 0 || so_err != 0) {
      ::close(fd);
      out_errno = EIO;
      return -1;
    }
  }

  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0) ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  struct timeval tv{};
  tv.tv_sec = cratebridge::vfs::kVfsSocketTimeoutMs / 1000;
  tv.tv_usec = (cratebridge::vfs::kVfsSocketTimeoutMs % 1000) * 1000;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  return fd;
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

bool daemon_open_staged(const std::string& rel_path, std::string& out_staged, int& out_errno) {
  int fd = connect_daemon_bounded(out_errno);
  if (fd < 0) return false;

  nlohmann::json req{{"op", "open"}, {"path", rel_path}};
  auto wire = cratebridge::vfs::encode_vfs_frame({req.dump(), {}});
  if (::send(fd, wire.data(), wire.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(wire.size())) {
    ::close(fd);
    out_errno = (errno == EAGAIN || errno == EWOULDBLOCK) ? ETIMEDOUT : EIO;
    return false;
  }

  std::uint8_t hdr[8];
  if (!read_exact(fd, hdr, sizeof(hdr))) {
    ::close(fd);
    out_errno = (errno == EAGAIN || errno == EWOULDBLOCK) ? ETIMEDOUT : EIO;
    return false;
  }
  std::uint32_t jlen = (static_cast<std::uint32_t>(hdr[0]) << 24) |
                       (static_cast<std::uint32_t>(hdr[1]) << 16) |
                       (static_cast<std::uint32_t>(hdr[2]) << 8) |
                       static_cast<std::uint32_t>(hdr[3]);
  if (jlen == 0 || jlen > cratebridge::vfs::kMaxVfsFrameBytes) {
    ::close(fd);
    out_errno = EIO;
    return false;
  }
  std::string body(jlen, '\0');
  if (!read_exact(fd, reinterpret_cast<std::uint8_t*>(body.data()), jlen)) {
    ::close(fd);
    out_errno = (errno == EAGAIN || errno == EWOULDBLOCK) ? ETIMEDOUT : EIO;
    return false;
  }
  ::close(fd);

  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.value("ok", false)) {
    out_errno = j.is_object() ? j.value("errno", EIO) : EIO;
    return false;
  }
  out_staged = j.value("staged_path", std::string{});
  if (out_staged.empty()) {
    out_errno = EIO;
    return false;
  }
  return true;
}

}  // namespace

extern "C" {

int open(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = static_cast<mode_t>(va_arg(ap, int));
    va_end(ap);
  }
  OpenFn ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }

  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  std::string staged;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, err)) {
    errno = err;
    return -1;
  }
  return (flags & O_CREAT) ? ro(staged.c_str(), flags, mode) : ro(staged.c_str(), flags);
}

int open64(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = static_cast<mode_t>(va_arg(ap, int));
    va_end(ap);
  }
  OpenFn ro = real_open64();
  if (!ro) ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }

  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  std::string staged;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, err)) {
    errno = err;
    return -1;
  }
  return (flags & O_CREAT) ? ro(staged.c_str(), flags, mode) : ro(staged.c_str(), flags);
}

int openat(int dirfd, const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = static_cast<mode_t>(va_arg(ap, int));
    va_end(ap);
  }
  OpenatFn ro = real_openat();
  if (!ro) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return (flags & O_CREAT) ? ro(dirfd, pathname, flags, mode) : ro(dirfd, pathname, flags);
  }

  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  std::string staged;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, err)) {
    errno = err;
    return -1;
  }
  return (flags & O_CREAT) ? ro(AT_FDCWD, staged.c_str(), flags, mode)
                           : ro(AT_FDCWD, staged.c_str(), flags);
}

int unlink(const char* pathname) {
  UnlinkFn ru = real_unlink();
  if (!ru) { errno = EIO; return -1; }
  if (pathname && !g_in_hook && hooks_enabled_for_process() &&
      cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    errno = EROFS;  // Remote delete explicitly refused.
    return -1;
  }
  return ru(pathname);
}

int rename(const char* oldpath, const char* newpath) {
  RenameFn rr = real_rename();
  if (!rr) { errno = EIO; return -1; }
  if (!g_in_hook && hooks_enabled_for_process() &&
      ((oldpath && cratebridge::vfs::is_vfs_path(oldpath, vfs_root())) ||
       (newpath && cratebridge::vfs::is_vfs_path(newpath, vfs_root())))) {
    errno = EROFS;  // Remote rename/move explicitly refused.
    return -1;
  }
  return rr(oldpath, newpath);
}

}  // extern "C"
