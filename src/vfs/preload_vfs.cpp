#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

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
using StatFn = int (*)(const char*, struct stat*);
using Stat64Fn = int (*)(const char*, struct stat64*);
using FstatatFn = int (*)(int, const char*, struct stat*, int);
using OpendirFn = DIR* (*)(const char*);
using ReaddirFn = struct dirent* (*)(DIR*);
using Readdir64Fn = struct dirent64* (*)(DIR*);
using ClosedirFn = int (*)(DIR*);

OpenFn real_open() { static auto fn = reinterpret_cast<OpenFn>(resolve_next("open")); return fn; }
OpenFn real_open64() { static auto fn = reinterpret_cast<OpenFn>(resolve_next("open64")); return fn; }
OpenatFn real_openat() { static auto fn = reinterpret_cast<OpenatFn>(resolve_next("openat")); return fn; }
UnlinkFn real_unlink() { static auto fn = reinterpret_cast<UnlinkFn>(resolve_next("unlink")); return fn; }
RenameFn real_rename() { static auto fn = reinterpret_cast<RenameFn>(resolve_next("rename")); return fn; }
StatFn real_stat() { static auto fn = reinterpret_cast<StatFn>(resolve_next("stat")); return fn; }
StatFn real_lstat() { static auto fn = reinterpret_cast<StatFn>(resolve_next("lstat")); return fn; }
Stat64Fn real_stat64() { static auto fn = reinterpret_cast<Stat64Fn>(resolve_next("stat64")); return fn; }
Stat64Fn real_lstat64() { static auto fn = reinterpret_cast<Stat64Fn>(resolve_next("lstat64")); return fn; }
FstatatFn real_fstatat() { static auto fn = reinterpret_cast<FstatatFn>(resolve_next("fstatat")); return fn; }
OpendirFn real_opendir() { static auto fn = reinterpret_cast<OpendirFn>(resolve_next("opendir")); return fn; }
ReaddirFn real_readdir() { static auto fn = reinterpret_cast<ReaddirFn>(resolve_next("readdir")); return fn; }
Readdir64Fn real_readdir64() { static auto fn = reinterpret_cast<Readdir64Fn>(resolve_next("readdir64")); return fn; }
ClosedirFn real_closedir() { static auto fn = reinterpret_cast<ClosedirFn>(resolve_next("closedir")); return fn; }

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

int connect_daemon_bounded(int& out_errno) {
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
  if (fd < 0) { out_errno = EIO; return -1; }
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const char* sp = daemon_sock_path();
  if (std::strlen(sp) >= sizeof(addr.sun_path)) { ::close(fd); out_errno = EIO; return -1; }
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

bool daemon_rpc(const nlohmann::json& req, nlohmann::json& out_resp, int& out_errno) {
  int fd = connect_daemon_bounded(out_errno);
  if (fd < 0) return false;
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
  out_resp = nlohmann::json::parse(body, nullptr, false);
  if (out_resp.is_discarded() || !out_resp.value("ok", false)) {
    out_errno = out_resp.is_object() ? out_resp.value("errno", EIO) : EIO;
    return false;
  }
  return true;
}

bool daemon_open_staged(const std::string& rel_path, std::string& out_staged, int& out_errno) {
  nlohmann::json resp;
  if (!daemon_rpc({{"op", "open"}, {"path", rel_path}}, resp, out_errno)) return false;
  out_staged = resp.value("staged_path", std::string{});
  if (out_staged.empty()) { out_errno = EIO; return false; }
  return true;
}

bool daemon_stat(const std::string& rel_path, bool& out_is_dir, std::uint64_t& out_size, int& out_errno) {
  nlohmann::json resp;
  if (!daemon_rpc({{"op", "stat"}, {"path", rel_path}}, resp, out_errno)) return false;
  out_is_dir = resp.value("is_dir", false);
  out_size = resp.value("size", static_cast<std::uint64_t>(0));
  return true;
}

void fill_stat_buf(struct stat* st, bool is_dir, std::uint64_t size) {
  std::memset(st, 0, sizeof(*st));
  st->st_mode = is_dir ? (S_IFDIR | 0555) : (S_IFREG | 0444);
  st->st_nlink = is_dir ? 2 : 1;
  st->st_size = static_cast<off_t>(size);
  st->st_blksize = 4096;
  st->st_blocks = static_cast<blkcnt_t>((size + 511) / 512);
}

void fill_stat64_buf(struct stat64* st, bool is_dir, std::uint64_t size) {
  std::memset(st, 0, sizeof(*st));
  st->st_mode = is_dir ? (S_IFDIR | 0555) : (S_IFREG | 0444);
  st->st_nlink = is_dir ? 2 : 1;
  st->st_size = static_cast<off64_t>(size);
  st->st_blksize = 4096;
  st->st_blocks = static_cast<blkcnt64_t>((size + 511) / 512);
}

struct SyntheticDirEntry {
  std::string name;
  bool is_dir = false;
};

struct SyntheticDir {
  std::vector<SyntheticDirEntry> entries;
  std::size_t index = 0;
  struct dirent cur{};
  struct dirent64 cur64{};
};

std::mutex g_dirs_mutex;
std::map<DIR*, SyntheticDir*> g_dirs;

bool is_synthetic_dir(DIR* dirp) {
  std::lock_guard<std::mutex> lock(g_dirs_mutex);
  return g_dirs.find(dirp) != g_dirs.end();
}

SyntheticDir* lookup_synthetic_dir(DIR* dirp) {
  std::lock_guard<std::mutex> lock(g_dirs_mutex);
  auto it = g_dirs.find(dirp);
  return (it == g_dirs.end()) ? nullptr : it->second;
}

}  // namespace

extern "C" {

int open(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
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
  if (!daemon_open_staged(rel.value, staged, err)) { errno = err; return -1; }
  return (flags & O_CREAT) ? ro(staged.c_str(), flags, mode) : ro(staged.c_str(), flags);
}

int open64(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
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
  if (!daemon_open_staged(rel.value, staged, err)) { errno = err; return -1; }
  return (flags & O_CREAT) ? ro(staged.c_str(), flags, mode) : ro(staged.c_str(), flags);
}

int openat(int dirfd, const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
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
  if (!daemon_open_staged(rel.value, staged, err)) { errno = err; return -1; }
  return (flags & O_CREAT) ? ro(AT_FDCWD, staged.c_str(), flags, mode)
                           : ro(AT_FDCWD, staged.c_str(), flags);
}

int stat(const char* pathname, struct stat* statbuf) {
  StatFn rs = real_stat();
  if (!rs) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rs(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  bool is_dir = false;
  std::uint64_t size = 0;
  int err = EIO;
  if (!daemon_stat(rel.value, is_dir, size, err)) { errno = err; return -1; }
  fill_stat_buf(statbuf, is_dir, size);
  return 0;
}

int lstat(const char* pathname, struct stat* statbuf) {
  StatFn rl = real_lstat();
  if (!rl) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rl(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  bool is_dir = false;
  std::uint64_t size = 0;
  int err = EIO;
  if (!daemon_stat(rel.value, is_dir, size, err)) { errno = err; return -1; }
  fill_stat_buf(statbuf, is_dir, size);
  return 0;
}

int stat64(const char* pathname, struct stat64* statbuf) {
  Stat64Fn rs = real_stat64();
  if (!rs) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rs(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  bool is_dir = false;
  std::uint64_t size = 0;
  int err = EIO;
  if (!daemon_stat(rel.value, is_dir, size, err)) { errno = err; return -1; }
  fill_stat64_buf(statbuf, is_dir, size);
  return 0;
}

int lstat64(const char* pathname, struct stat64* statbuf) {
  Stat64Fn rl = real_lstat64();
  if (!rl) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rl(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  bool is_dir = false;
  std::uint64_t size = 0;
  int err = EIO;
  if (!daemon_stat(rel.value, is_dir, size, err)) { errno = err; return -1; }
  fill_stat64_buf(statbuf, is_dir, size);
  return 0;
}

int fstatat(int dirfd, const char* pathname, struct stat* statbuf, int flags) {
  FstatatFn rf = real_fstatat();
  if (!rf) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(dirfd, pathname, statbuf, flags);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  bool is_dir = false;
  std::uint64_t size = 0;
  int err = EIO;
  if (!daemon_stat(rel.value, is_dir, size, err)) { errno = err; return -1; }
  fill_stat_buf(statbuf, is_dir, size);
  return 0;
}

DIR* opendir(const char* name) {
  OpendirFn ro = real_opendir();
  if (!ro) { errno = EIO; return nullptr; }
  if (!name || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(name, vfs_root())) {
    return ro(name);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(name, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  nlohmann::json resp;
  int err = EIO;
  if (!daemon_rpc({{"op", "list"}, {"path", rel.value}}, resp, err)) {
    errno = err;
    return nullptr;
  }
  auto* sd = new SyntheticDir();
  sd->entries.push_back({".", true});
  sd->entries.push_back({"..", true});
  if (resp.contains("entries") && resp["entries"].is_array()) {
    for (const auto& item : resp["entries"]) {
      if (!item.is_object()) continue;
      std::string ename = item.value("name", std::string{});
      if (ename.empty()) continue;
      sd->entries.push_back({ename, item.value("is_dir", false)});
    }
  }
  DIR* handle = reinterpret_cast<DIR*>(sd);
  std::lock_guard<std::mutex> lock(g_dirs_mutex);
  g_dirs[handle] = sd;
  return handle;
}

struct dirent* readdir(DIR* dirp) {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      if (sd->index >= sd->entries.size()) return nullptr;
      const auto& e = sd->entries[sd->index++];
      std::memset(&sd->cur, 0, sizeof(sd->cur));
      sd->cur.d_ino = static_cast<ino_t>(sd->index);
      sd->cur.d_type = e.is_dir ? DT_DIR : DT_REG;
      std::strncpy(sd->cur.d_name, e.name.c_str(), sizeof(sd->cur.d_name) - 1);
      return &sd->cur;
    }
  }
  ReaddirFn rr = real_readdir();
  if (!rr) { errno = EIO; return nullptr; }
  return rr(dirp);
}

struct dirent64* readdir64(DIR* dirp) {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      if (sd->index >= sd->entries.size()) return nullptr;
      const auto& e = sd->entries[sd->index++];
      std::memset(&sd->cur64, 0, sizeof(sd->cur64));
      sd->cur64.d_ino = static_cast<ino64_t>(sd->index);
      sd->cur64.d_type = e.is_dir ? DT_DIR : DT_REG;
      std::strncpy(sd->cur64.d_name, e.name.c_str(), sizeof(sd->cur64.d_name) - 1);
      return &sd->cur64;
    }
  }
  Readdir64Fn rr = real_readdir64();
  if (!rr) { errno = EIO; return nullptr; }
  return rr(dirp);
}

int closedir(DIR* dirp) {
  if (dirp && !g_in_hook) {
    SyntheticDir* sd = nullptr;
    {
      std::lock_guard<std::mutex> lock(g_dirs_mutex);
      auto it = g_dirs.find(dirp);
      if (it != g_dirs.end()) {
        sd = it->second;
        g_dirs.erase(it);
      }
    }
    if (sd) {
      delete sd;
      return 0;
    }
  }
  ClosedirFn rc = real_closedir();
  if (!rc) { errno = EIO; return -1; }
  return rc(dirp);
}

int unlink(const char* pathname) {
  UnlinkFn ru = real_unlink();
  if (!ru) { errno = EIO; return -1; }
  if (pathname && !g_in_hook && hooks_enabled_for_process() &&
      cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    errno = EROFS;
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
    errno = EROFS;
    return -1;
  }
  return rr(oldpath, newpath);
}

}  // extern "C"
