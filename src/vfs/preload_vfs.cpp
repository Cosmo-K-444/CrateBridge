#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <unordered_map>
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
  if (!fn) fn = ::dlvsym(RTLD_NEXT, name, "GLIBC_2.2.5");
  return fn;
}

using OpenFn = int (*)(const char*, int, ...);
using OpenatFn = int (*)(int, const char*, int, ...);
using CloseFn = int (*)(int);
using FopenFn = FILE* (*)(const char*, const char*);
using FreopenFn = FILE* (*)(const char*, const char*, FILE*);
using AccessFn = int (*)(const char*, int);
using FaccessatFn = int (*)(int, const char*, int, int);
using UnlinkFn = int (*)(const char*);
using RenameFn = int (*)(const char*, const char*);
using StatFn = int (*)(const char*, struct stat*);
using Stat64Fn = int (*)(const char*, struct stat64*);
using FstatatFn = int (*)(int, const char*, struct stat*, int);
using Fstatat64Fn = int (*)(int, const char*, struct stat64*, int);
using XstatFn = int (*)(int, const char*, struct stat*);
using Xstat64Fn = int (*)(int, const char*, struct stat64*);
using FxstatatFn = int (*)(int, int, const char*, struct stat*, int);
using Fxstatat64Fn = int (*)(int, int, const char*, struct stat64*, int);
#if defined(STATX_BASIC_STATS) && defined(SYS_statx)
using StatxFn = int (*)(int, const char*, int, unsigned int, struct statx*);
#endif
using RealpathFn = char* (*)(const char*, char*);
using ReadlinkFn = ssize_t (*)(const char*, char*, size_t);
using ReadlinkatFn = ssize_t (*)(int, const char*, char*, size_t);
using OpendirFn = DIR* (*)(const char*);
using ReaddirFn = struct dirent* (*)(DIR*);
using Readdir64Fn = struct dirent64* (*)(DIR*);
using ClosedirFn = int (*)(DIR*);
using RewinddirFn = void (*)(DIR*);
using SeekdirFn = void (*)(DIR*, long);
using TelldirFn = long (*)(DIR*);
using DirfdFn = int (*)(DIR*);

OpenFn real_open() { static auto fn = reinterpret_cast<OpenFn>(resolve_next("open")); return fn; }
OpenFn real_open64() { static auto fn = reinterpret_cast<OpenFn>(resolve_next("open64")); return fn; }
OpenatFn real_openat() { static auto fn = reinterpret_cast<OpenatFn>(resolve_next("openat")); return fn; }
OpenatFn real_openat64() { static auto fn = reinterpret_cast<OpenatFn>(resolve_next("openat64")); return fn; }
CloseFn real_close() { static auto fn = reinterpret_cast<CloseFn>(resolve_next("close")); return fn; }
FopenFn real_fopen() { static auto fn = reinterpret_cast<FopenFn>(resolve_next("fopen")); return fn; }
FopenFn real_fopen64() { static auto fn = reinterpret_cast<FopenFn>(resolve_next("fopen64")); return fn; }
FreopenFn real_freopen() { static auto fn = reinterpret_cast<FreopenFn>(resolve_next("freopen")); return fn; }
FreopenFn real_freopen64() { static auto fn = reinterpret_cast<FreopenFn>(resolve_next("freopen64")); return fn; }
AccessFn real_access() { static auto fn = reinterpret_cast<AccessFn>(resolve_next("access")); return fn; }
FaccessatFn real_faccessat() { static auto fn = reinterpret_cast<FaccessatFn>(resolve_next("faccessat")); return fn; }
FaccessatFn real_faccessat2() { static auto fn = reinterpret_cast<FaccessatFn>(resolve_next("faccessat2")); return fn; }
AccessFn real_eaccess() { static auto fn = reinterpret_cast<AccessFn>(resolve_next("eaccess")); return fn; }
UnlinkFn real_unlink() { static auto fn = reinterpret_cast<UnlinkFn>(resolve_next("unlink")); return fn; }
RenameFn real_rename() { static auto fn = reinterpret_cast<RenameFn>(resolve_next("rename")); return fn; }
StatFn real_stat() { static auto fn = reinterpret_cast<StatFn>(resolve_next("stat")); return fn; }
StatFn real_lstat() { static auto fn = reinterpret_cast<StatFn>(resolve_next("lstat")); return fn; }
Stat64Fn real_stat64() { static auto fn = reinterpret_cast<Stat64Fn>(resolve_next("stat64")); return fn; }
Stat64Fn real_lstat64() { static auto fn = reinterpret_cast<Stat64Fn>(resolve_next("lstat64")); return fn; }
FstatatFn real_fstatat() { static auto fn = reinterpret_cast<FstatatFn>(resolve_next("fstatat")); return fn; }
Fstatat64Fn real_fstatat64() { static auto fn = reinterpret_cast<Fstatat64Fn>(resolve_next("fstatat64")); return fn; }
XstatFn real_xstat() { static auto fn = reinterpret_cast<XstatFn>(resolve_next("__xstat")); return fn; }
Xstat64Fn real_xstat64() { static auto fn = reinterpret_cast<Xstat64Fn>(resolve_next("__xstat64")); return fn; }
XstatFn real_lxstat() { static auto fn = reinterpret_cast<XstatFn>(resolve_next("__lxstat")); return fn; }
Xstat64Fn real_lxstat64() { static auto fn = reinterpret_cast<Xstat64Fn>(resolve_next("__lxstat64")); return fn; }
FxstatatFn real_fxstatat() { static auto fn = reinterpret_cast<FxstatatFn>(resolve_next("__fxstatat")); return fn; }
Fxstatat64Fn real_fxstatat64() { static auto fn = reinterpret_cast<Fxstatat64Fn>(resolve_next("__fxstatat64")); return fn; }
#if defined(STATX_BASIC_STATS) && defined(SYS_statx)
StatxFn real_statx() { static auto fn = reinterpret_cast<StatxFn>(resolve_next("statx")); return fn; }
#endif
RealpathFn real_realpath() { static auto fn = reinterpret_cast<RealpathFn>(resolve_next("realpath")); return fn; }
ReadlinkFn real_readlink() { static auto fn = reinterpret_cast<ReadlinkFn>(resolve_next("readlink")); return fn; }
ReadlinkatFn real_readlinkat() { static auto fn = reinterpret_cast<ReadlinkatFn>(resolve_next("readlinkat")); return fn; }
OpendirFn real_opendir() { static auto fn = reinterpret_cast<OpendirFn>(resolve_next("opendir")); return fn; }
ReaddirFn real_readdir() { static auto fn = reinterpret_cast<ReaddirFn>(resolve_next("readdir")); return fn; }
Readdir64Fn real_readdir64() { static auto fn = reinterpret_cast<Readdir64Fn>(resolve_next("readdir64")); return fn; }
ClosedirFn real_closedir() { static auto fn = reinterpret_cast<ClosedirFn>(resolve_next("closedir")); return fn; }
RewinddirFn real_rewinddir() { static auto fn = reinterpret_cast<RewinddirFn>(resolve_next("rewinddir")); return fn; }
SeekdirFn real_seekdir() { static auto fn = reinterpret_cast<SeekdirFn>(resolve_next("seekdir")); return fn; }
TelldirFn real_telldir() { static auto fn = reinterpret_cast<TelldirFn>(resolve_next("telldir")); return fn; }
DirfdFn real_dirfd() { static auto fn = reinterpret_cast<DirfdFn>(resolve_next("dirfd")); return fn; }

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

const char* env_log_path() {
  static const char* p = []() -> const char* {
    const char* env = std::getenv("CRATEBRIDGE_VFS_LOG");
    return (env && env[0] != '\0') ? env : nullptr;
  }();
  return p;
}

bool fake_drive_enabled() {
  static const bool enabled = []() -> bool {
    const char* env = std::getenv("CRATEBRIDGE_FAKE_DRIVE");
    if (!env) return false;
    return std::strcmp(env, "1") == 0 || std::strcmp(env, "true") == 0;
  }();
  return enabled;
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
    CloseFn rc = real_close();
    if (rc) rc(fd);
    else ::close(fd);
    if (n <= 0) return false;
    return cratebridge::vfs::is_mpc_process_name(std::string(buf, static_cast<std::size_t>(n)));
  }();
  return enabled;
}

std::mutex g_log_mutex;
int g_log_fd = -1;

void vfs_log(const std::string& line) {
  const char* path = env_log_path();
  if (!path || path[0] == '\0') {
    return;
  }
  HookGuard guard;
  int saved_errno = errno;
  std::lock_guard<std::mutex> lock(g_log_mutex);
  if (g_log_fd < 0) {
    OpenFn ro = real_open();
    if (!ro) { errno = saved_errno; return; }
    g_log_fd = ro(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  }
  if (g_log_fd >= 0) {
    std::string msg = "[pid=" + std::to_string(static_cast<long>(::getpid())) + "] " + line + "\n";
    ssize_t written = 0;
    const std::size_t total = msg.size();
    while (static_cast<std::size_t>(written) < total) {
      ssize_t w = ::write(g_log_fd, msg.data() + written, total - static_cast<std::size_t>(written));
      if (w <= 0) break;
      written += w;
    }
  }
  errno = saved_errno;
}

static constexpr dev_t kSyntheticDev = 0x43425244;
static constexpr std::int64_t kFallbackTimestamp = 1704067200;  // 2024-01-01T00:00:00Z

std::uint64_t fnv1a_64(const std::string& s) {
  std::uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    h ^= static_cast<std::uint64_t>(c);
    h *= 1099511628211ULL;
  }
  return (h == 0) ? 1ULL : h;
}

ino64_t compute_virtual_ino(const std::string& norm_rel) {
  return static_cast<ino64_t>(fnv1a_64(norm_rel));
}

std::string join_rel(const std::string& base, const std::string& name) {
  if (base.empty()) return name;
  if (name.empty()) return base;
  return base + "/" + name;
}

std::string parent_rel(const std::string& norm_rel) {
  if (norm_rel.empty()) return "";
  auto slash = norm_rel.rfind('/');
  if (slash == std::string::npos) return "";
  return norm_rel.substr(0, slash);
}

std::string build_full_vfs_path(const std::string& norm_rel) {
  std::string root = vfs_root();
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  if (norm_rel.empty()) return root;
  return root + "/" + norm_rel;
}

std::string normalize_joined_rel(const std::string& base_rel, const std::string& sub_path) {
  std::string combined = base_rel.empty() ? sub_path : (base_rel + "/" + sub_path);
  std::vector<std::string> parts;
  std::size_t i = 0;
  while (i < combined.size()) {
    while (i < combined.size() && combined[i] == '/') ++i;
    if (i >= combined.size()) break;
    std::size_t j = i;
    while (j < combined.size() && combined[j] != '/') ++j;
    std::string seg = combined.substr(i, j - i);
    i = j;
    if (seg == ".") continue;
    if (seg == "..") {
      if (!parts.empty()) parts.pop_back();
      continue;
    }
    parts.push_back(std::move(seg));
  }
  std::string out;
  for (std::size_t k = 0; k < parts.size(); ++k) {
    if (k > 0) out.push_back('/');
    out += parts[k];
  }
  return out;
}

std::mutex g_dirfds_mutex;
std::map<int, std::string> g_dirfds;

void register_dirfd(int fd, const std::string& norm_rel) {
  if (fd < 0) return;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  g_dirfds[fd] = norm_rel;
}

void unregister_dirfd(int fd) {
  if (fd < 0) return;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  g_dirfds.erase(fd);
}

bool lookup_dirfd(int fd, std::string& out_norm_rel) {
  if (fd < 0) return false;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  auto it = g_dirfds.find(fd);
  if (it == g_dirfds.end()) return false;
  out_norm_rel = it->second;
  return true;
}

bool resolve_vfs_path_at(int dirfd, const char* pathname, std::string& out_full_path) {
  if (!pathname || pathname[0] == '\0') return false;
  if (pathname[0] == '/') {
    if (cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
      out_full_path = pathname;
      return true;
    }
    return false;
  }
  if (dirfd == AT_FDCWD) return false;
  std::string base_rel;
  if (!lookup_dirfd(dirfd, base_rel)) return false;
  std::string norm_rel = normalize_joined_rel(base_rel, pathname);
  out_full_path = build_full_vfs_path(norm_rel);
  return true;
}

int connect_daemon_bounded(int& out_errno, int io_timeout_ms) {
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
  if (fd < 0) { out_errno = EIO; return -1; }
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const char* sp = daemon_sock_path();
  if (std::strlen(sp) >= sizeof(addr.sun_path)) {
    CloseFn rc = real_close();
    if (rc) rc(fd); else ::close(fd);
    out_errno = EIO;
    return -1;
  }
  std::strncpy(addr.sun_path, sp, sizeof(addr.sun_path) - 1);

  int rc_conn = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
  if (rc_conn < 0 && errno != EINPROGRESS) {
    out_errno = (errno == EAGAIN || errno == ETIMEDOUT) ? ETIMEDOUT : EIO;
    CloseFn rc = real_close();
    if (rc) rc(fd); else ::close(fd);
    return -1;
  }
  if (rc_conn < 0) {
    struct pollfd pfd{fd, POLLOUT, 0};
    int prc = ::poll(&pfd, 1, cratebridge::vfs::kVfsSocketTimeoutMs);
    if (prc <= 0) {
      CloseFn rc = real_close();
      if (rc) rc(fd); else ::close(fd);
      out_errno = (prc == 0) ? ETIMEDOUT : EIO;
      return -1;
    }
    int so_err = 0;
    socklen_t len = sizeof(so_err);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) != 0 || so_err != 0) {
      CloseFn rc = real_close();
      if (rc) rc(fd); else ::close(fd);
      out_errno = EIO;
      return -1;
    }
  }

  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0) ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
  struct timeval tv{};
  tv.tv_sec = io_timeout_ms / 1000;
  tv.tv_usec = (io_timeout_ms % 1000) * 1000;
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

bool daemon_rpc(const nlohmann::json& req, nlohmann::json& out_resp, int& out_errno,
                int io_timeout_ms = cratebridge::vfs::kVfsSocketTimeoutMs) {
  const std::string op = req.value("op", std::string{});
  const std::string path = req.value("path", std::string{});
  int fd = connect_daemon_bounded(out_errno, io_timeout_ms);
  if (fd < 0) {
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 stage=connect errno=" + std::to_string(out_errno));
    return false;
  }
  CloseFn rc = real_close();
  auto close_fd = [&](int f) { if (rc) rc(f); else ::close(f); };

  auto wire = cratebridge::vfs::encode_vfs_frame({req.dump(), {}});
  if (::send(fd, wire.data(), wire.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(wire.size())) {
    out_errno = (errno == EAGAIN || errno == EWOULDBLOCK) ? ETIMEDOUT : EIO;
    close_fd(fd);
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 stage=send errno=" + std::to_string(out_errno));
    return false;
  }
  std::uint8_t hdr[8];
  if (!read_exact(fd, hdr, sizeof(hdr))) {
    out_errno = (errno == EAGAIN || errno == EWOULDBLOCK) ? ETIMEDOUT : EIO;
    close_fd(fd);
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 stage=recv_hdr errno=" + std::to_string(out_errno));
    return false;
  }
  std::uint32_t jlen = (static_cast<std::uint32_t>(hdr[0]) << 24) |
                       (static_cast<std::uint32_t>(hdr[1]) << 16) |
                       (static_cast<std::uint32_t>(hdr[2]) << 8) |
                       static_cast<std::uint32_t>(hdr[3]);
  if (jlen == 0 || jlen > cratebridge::vfs::kMaxVfsFrameBytes) {
    close_fd(fd);
    out_errno = EIO;
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 stage=bad_len errno=" + std::to_string(out_errno));
    return false;
  }
  std::string body(jlen, '\0');
  if (!read_exact(fd, reinterpret_cast<std::uint8_t*>(body.data()), jlen)) {
    out_errno = (errno == EAGAIN || errno == EWOULDBLOCK) ? ETIMEDOUT : EIO;
    close_fd(fd);
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 stage=recv_body errno=" + std::to_string(out_errno));
    return false;
  }
  close_fd(fd);
  out_resp = nlohmann::json::parse(body, nullptr, false);
  if (out_resp.is_discarded() || !out_resp.value("ok", false)) {
    out_errno = out_resp.is_object() ? out_resp.value("errno", EIO) : EIO;
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 errno=" + std::to_string(out_errno));
    return false;
  }
  std::string extra;
  if (out_resp.contains("size")) {
    extra += " bytes=" + std::to_string(out_resp.value("size", static_cast<std::uint64_t>(0)));
  }
  if (out_resp.contains("entries") && out_resp["entries"].is_array()) {
    extra += " entries=" + std::to_string(out_resp["entries"].size());
  }
  if (out_resp.contains("is_dir")) {
    extra += std::string(" is_dir=") + (out_resp.value("is_dir", false) ? "1" : "0");
  }
  vfs_log("rpc op=" + op + " path=" + path + " ok=1 errno=0" + extra);
  return true;
}

struct StatInfo {
  bool is_dir = false;
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
};

struct MetaCacheEntry {
  bool exists = false;
  bool is_dir = false;
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
  std::chrono::steady_clock::time_point expires_at{};
};

constexpr auto kMetaCacheTtl = std::chrono::seconds(20);
constexpr auto kMetaNegativeTtl = std::chrono::seconds(4);
constexpr std::size_t kMetaCacheMaxEntries = 4096;

std::mutex g_meta_cache_mutex;
std::unordered_map<std::string, MetaCacheEntry> g_meta_cache;

void meta_cache_sweep_locked(std::chrono::steady_clock::time_point now) {
  if (g_meta_cache.size() < kMetaCacheMaxEntries) return;
  for (auto it = g_meta_cache.begin(); it != g_meta_cache.end();) {
    if (now >= it->second.expires_at) {
      it = g_meta_cache.erase(it);
    } else {
      ++it;
    }
  }
  while (g_meta_cache.size() >= kMetaCacheMaxEntries) {
    g_meta_cache.erase(g_meta_cache.begin());
  }
}

void meta_cache_put(const std::string& norm_rel, const StatInfo& info) {
  auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(g_meta_cache_mutex);
  if (g_meta_cache.find(norm_rel) == g_meta_cache.end()) {
    meta_cache_sweep_locked(now);
  }
  g_meta_cache[norm_rel] = MetaCacheEntry{
      true, info.is_dir, info.size, info.mtime, now + kMetaCacheTtl};
}

void meta_cache_put_missing(const std::string& norm_rel) {
  auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(g_meta_cache_mutex);
  if (g_meta_cache.find(norm_rel) == g_meta_cache.end()) {
    meta_cache_sweep_locked(now);
  }
  g_meta_cache[norm_rel] = MetaCacheEntry{
      false, false, 0, 0, now + kMetaNegativeTtl};
}

bool meta_cache_get(const std::string& norm_rel, bool& out_exists, StatInfo& out_info) {
  auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(g_meta_cache_mutex);
  auto it = g_meta_cache.find(norm_rel);
  if (it == g_meta_cache.end()) return false;
  if (now >= it->second.expires_at) {
    g_meta_cache.erase(it);
    return false;
  }
  out_exists = it->second.exists;
  if (out_exists) {
    out_info.is_dir = it->second.is_dir;
    out_info.size = it->second.size;
    out_info.mtime = it->second.mtime;
  }
  return true;
}

bool daemon_open_staged(const std::string& rel_path, std::string& out_staged,
                        bool& out_is_dir, int& out_errno) {
  nlohmann::json resp;
  if (!daemon_rpc({{"op", "open"}, {"path", rel_path}}, resp, out_errno,
                  cratebridge::vfs::kVfsOpenTimeoutMs)) {
    if (out_errno == ENOENT) meta_cache_put_missing(rel_path);
    return false;
  }
  out_is_dir = resp.value("is_dir", false);
  if (out_is_dir) {
    meta_cache_put(rel_path, StatInfo{true, 0, resp.value("mtime", static_cast<std::int64_t>(0))});
    out_staged.clear();
    return true;
  }
  out_staged = resp.value("staged_path", std::string{});
  if (out_staged.empty()) { out_errno = EIO; return false; }
  if (resp.contains("size")) {
    meta_cache_put(rel_path,
                   StatInfo{false,
                            resp.value("size", static_cast<std::uint64_t>(0)),
                            resp.value("mtime", static_cast<std::int64_t>(0))});
  }
  return true;
}

bool daemon_stat(const std::string& rel_path, StatInfo& out_info, int& out_errno) {
  nlohmann::json resp;
  if (!daemon_rpc({{"op", "stat"}, {"path", rel_path}}, resp, out_errno)) return false;
  out_info.is_dir = resp.value("is_dir", false);
  out_info.size = resp.value("size", static_cast<std::uint64_t>(0));
  out_info.mtime = resp.value("mtime", static_cast<std::int64_t>(0));
  return true;
}

bool cached_stat(const std::string& rel_path, StatInfo& out_info, int& out_errno) {
  bool exists = false;
  if (meta_cache_get(rel_path, exists, out_info)) {
    if (exists) return true;
    out_errno = ENOENT;
    return false;
  }
  if (!daemon_stat(rel_path, out_info, out_errno)) {
    if (out_errno == ENOENT) meta_cache_put_missing(rel_path);
    return false;
  }
  meta_cache_put(rel_path, out_info);
  return true;
}

time_t resolve_timestamp(std::int64_t mtime_sec) {
  return (mtime_sec > 0) ? static_cast<time_t>(mtime_sec) : static_cast<time_t>(kFallbackTimestamp);
}

void fill_stat_buf(struct stat* st, const std::string& norm_rel, const StatInfo& info) {
  std::memset(st, 0, sizeof(*st));
  st->st_dev = kSyntheticDev;
  st->st_ino = static_cast<ino_t>(compute_virtual_ino(norm_rel));
  st->st_mode = info.is_dir ? (S_IFDIR | 0555) : (S_IFREG | 0444);
  st->st_nlink = info.is_dir ? 2 : 1;
  st->st_size = static_cast<off_t>(info.size);
  st->st_blksize = 4096;
  st->st_blocks = static_cast<blkcnt_t>((info.size + 511) / 512);
  time_t ts = resolve_timestamp(info.mtime);
  st->st_atime = ts;
  st->st_mtime = ts;
  st->st_ctime = ts;
}

void fill_stat64_buf(struct stat64* st, const std::string& norm_rel, const StatInfo& info) {
  std::memset(st, 0, sizeof(*st));
  st->st_dev = kSyntheticDev;
  st->st_ino = compute_virtual_ino(norm_rel);
  st->st_mode = info.is_dir ? (S_IFDIR | 0555) : (S_IFREG | 0444);
  st->st_nlink = info.is_dir ? 2 : 1;
  st->st_size = static_cast<off64_t>(info.size);
  st->st_blksize = 4096;
  st->st_blocks = static_cast<blkcnt64_t>((info.size + 511) / 512);
  time_t ts = resolve_timestamp(info.mtime);
  st->st_atime = ts;
  st->st_mtime = ts;
  st->st_ctime = ts;
}

#if defined(STATX_BASIC_STATS) && defined(SYS_statx)
void fill_statx_buf(struct statx* stx, const std::string& norm_rel, const StatInfo& info) {
  std::memset(stx, 0, sizeof(*stx));
  stx->stx_mask = STATX_TYPE | STATX_MODE | STATX_NLINK | STATX_INO | STATX_SIZE |
                  STATX_BLOCKS | STATX_ATIME | STATX_MTIME | STATX_CTIME;
  stx->stx_blksize = 4096;
  stx->stx_nlink = info.is_dir ? 2 : 1;
  stx->stx_ino = static_cast<std::uint64_t>(compute_virtual_ino(norm_rel));
  stx->stx_mode = static_cast<std::uint16_t>(info.is_dir ? (S_IFDIR | 0555) : (S_IFREG | 0444));
  stx->stx_size = info.size;
  stx->stx_blocks = (info.size + 511) / 512;
  stx->stx_dev_major = static_cast<std::uint32_t>((kSyntheticDev >> 16) & 0xFFFFu);
  stx->stx_dev_minor = static_cast<std::uint32_t>(kSyntheticDev & 0xFFFFu);
  std::int64_t ts = static_cast<std::int64_t>(resolve_timestamp(info.mtime));
  stx->stx_atime.tv_sec = ts;
  stx->stx_mtime.tv_sec = ts;
  stx->stx_ctime.tv_sec = ts;
}
#endif

bool is_write_open_flags(int flags) {
  return (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
}

bool is_write_stdio_mode(const char* mode) {
  if (!mode) return false;
  return std::strchr(mode, 'w') != nullptr ||
         std::strchr(mode, 'a') != nullptr ||
         std::strchr(mode, '+') != nullptr;
}

int check_access_virtual(const std::string& full_path, int mode, const char* hook_name) {
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=22");
    errno = EINVAL;
    return -1;
  }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  if (mode == F_OK) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " mode=0 rc=0 errno=0");
    return 0;
  }
  if ((mode & W_OK) != 0 || ((mode & X_OK) != 0 && !info.is_dir)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path +
            " mode=" + std::to_string(mode) + " rc=-1 errno=13");
    errno = EACCES;
    return -1;
  }
  vfs_log(std::string("hook=") + hook_name + " path=" + full_path +
          " mode=" + std::to_string(mode) + " rc=0 errno=0");
  return 0;
}

int open_virtual_path(const std::string& full_path, int flags, mode_t mode,
                      const char* hook_name, bool use_open64) {
  if (is_write_open_flags(flags)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=22");
    errno = EINVAL;
    return -1;
  }
  std::string staged;
  bool is_dir = false;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, is_dir, err)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  OpenFn ro = use_open64 ? real_open64() : real_open();
  if (!ro) ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  if (is_dir) {
    int dir_flags = O_RDONLY | ((flags & O_CLOEXEC) ? O_CLOEXEC : 0);
    int fd = ro("/dev/null", dir_flags);
    if (fd >= 0) register_dirfd(fd, rel.value);
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " is_dir=1 rc=" +
            std::to_string(fd) + " errno=" + std::to_string(fd < 0 ? errno : 0));
    return fd;
  }
  int fd = (flags & O_CREAT) ? ro(staged.c_str(), flags, mode) : ro(staged.c_str(), flags);
  vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " staged=" + staged +
          " rc=" + std::to_string(fd) + " errno=" + std::to_string(fd < 0 ? errno : 0));
  return fd;
}

enum class MountFileKind {
  None,
  Mounts,
  Mountinfo,
};

std::string normalized_vfs_root() {
  std::string root = vfs_root();
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  return root;
}

bool media_mount_basename(std::string& out_name) {
  std::string root = normalized_vfs_root();
  static constexpr const char* kPrefix = "/media/";
  static constexpr std::size_t kPrefixLen = 7;
  if (root.size() <= kPrefixLen || root.compare(0, kPrefixLen, kPrefix) != 0) {
    return false;
  }
  std::string rest = root.substr(kPrefixLen);
  if (rest.empty() || rest.find('/') != std::string::npos) {
    return false;
  }
  out_name = std::move(rest);
  return true;
}

bool is_media_dir_path(const char* pathname) {
  if (!pathname) return false;
  return std::strcmp(pathname, "/media") == 0 || std::strcmp(pathname, "/media/") == 0;
}

std::string escape_mount_field(const std::string& path) {
  std::string out;
  out.reserve(path.size());
  for (char c : path) {
    if (c == ' ') {
      out += "\\040";
    } else if (c == '\t') {
      out += "\\011";
    } else if (c == '\n') {
      out += "\\012";
    } else if (c == '\\') {
      out += "\\134";
    } else {
      out.push_back(c);
    }
  }
  return out;
}

MountFileKind classify_mount_file(const char* pathname) {
  if (!pathname || pathname[0] != '/') return MountFileKind::None;
  if (std::strcmp(pathname, "/proc/mounts") == 0 ||
      std::strcmp(pathname, "/etc/mtab") == 0) {
    return MountFileKind::Mounts;
  }
  if (std::strcmp(pathname, "/proc/self/mountinfo") == 0) {
    return MountFileKind::Mountinfo;
  }
  std::string pid_prefix = "/proc/" + std::to_string(static_cast<long>(::getpid())) + "/";
  if (std::strncmp(pathname, pid_prefix.c_str(), pid_prefix.size()) == 0) {
    const char* tail = pathname + pid_prefix.size();
    if (std::strcmp(tail, "mounts") == 0) return MountFileKind::Mounts;
    if (std::strcmp(tail, "mountinfo") == 0) return MountFileKind::Mountinfo;
  }
  return MountFileKind::None;
}

bool read_real_file_all(const char* pathname, std::string& out_content, int& out_errno) {
  OpenFn ro = real_open();
  if (!ro) { out_errno = EIO; return false; }
  int fd = ro(pathname, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    out_errno = errno;
    return false;
  }
  CloseFn rc = real_close();
  auto close_fd = [&](int f) { if (rc) rc(f); else ::close(f); };
  out_content.clear();
  char buf[4096];
  while (true) {
    ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n > 0) {
      out_content.append(buf, static_cast<std::size_t>(n));
    } else if (n == 0) {
      break;
    } else {
      if (errno == EINTR) continue;
      out_errno = errno;
      close_fd(fd);
      return false;
    }
  }
  close_fd(fd);
  return true;
}

std::string append_synthetic_mount_entry(const std::string& real_content, MountFileKind kind) {
  std::string escaped_mp = escape_mount_field(normalized_vfs_root());
  std::string result = real_content;

  bool already_present = false;
  long parent_id = 1;
  long high_mount_id = 9999;

  std::istringstream iss(real_content);
  std::string line;
  while (std::getline(iss, line)) {
    std::istringstream ls(line);
    std::vector<std::string> fields;
    std::string tok;
    while (ls >> tok) {
      fields.push_back(std::move(tok));
      if (fields.size() >= 6) break;
    }
    if (kind == MountFileKind::Mounts) {
      if (fields.size() >= 2 && fields[1] == escaped_mp) {
        already_present = true;
        break;
      }
    } else if (kind == MountFileKind::Mountinfo) {
      if (!fields.empty()) {
        char* endp = nullptr;
        long mid = std::strtol(fields[0].c_str(), &endp, 10);
        if (endp && *endp == '\0' && mid >= high_mount_id) {
          high_mount_id = mid + 1;
        }
        if (fields.size() >= 5) {
          if (fields[4] == escaped_mp) {
            already_present = true;
            break;
          }
          if (fields[4] == "/media" && endp && *endp == '\0') {
            parent_id = mid;
          }
        }
      }
    }
  }

  if (already_present) return result;
  if (!result.empty() && result.back() != '\n') result.push_back('\n');

  if (kind == MountFileKind::Mounts) {
    result += "cratebridge " + escaped_mp + " exfat ro,nosuid,nodev,noexec,relatime 0 0\n";
  } else if (kind == MountFileKind::Mountinfo) {
    result += std::to_string(high_mount_id) + " " + std::to_string(parent_id) +
              " 0:250 / " + escaped_mp +
              " ro,nosuid,nodev,noexec,relatime - exfat cratebridge ro\n";
  }
  return result;
}

int create_memfd_from_string(const std::string& data, int flags, int& out_errno) {
  int fd = -1;
#ifdef SYS_memfd_create
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001u
#endif
  unsigned int mfd_flags = (flags & O_CLOEXEC) ? MFD_CLOEXEC : 0u;
  fd = static_cast<int>(::syscall(SYS_memfd_create, "cratebridge-mounts", mfd_flags));
#endif
  if (fd < 0) {
    char tmpl[] = "/tmp/cratebridge-mounts-XXXXXX";
    fd = ::mkstemp(tmpl);
    if (fd < 0) {
      out_errno = errno;
      return -1;
    }
    UnlinkFn ru = real_unlink();
    if (ru) ru(tmpl);
    else ::unlink(tmpl);
    if (flags & O_CLOEXEC) {
      int fd_flags = ::fcntl(fd, F_GETFD, 0);
      if (fd_flags >= 0) ::fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
    }
  }
  std::size_t written = 0;
  while (written < data.size()) {
    ssize_t w = ::write(fd, data.data() + written, data.size() - written);
    if (w > 0) {
      written += static_cast<std::size_t>(w);
    } else if (w < 0 && errno == EINTR) {
      continue;
    } else {
      out_errno = (w < 0) ? errno : EIO;
      CloseFn rc = real_close();
      if (rc) rc(fd); else ::close(fd);
      return -1;
    }
  }
  if (::lseek(fd, 0, SEEK_SET) < 0) {
    out_errno = errno;
    CloseFn rc = real_close();
    if (rc) rc(fd); else ::close(fd);
    return -1;
  }
  return fd;
}

int open_fake_mount_file(const char* pathname, MountFileKind kind, int flags,
                         const char* hook_name) {
  std::string real_content;
  int err = EIO;
  if (!read_real_file_all(pathname, real_content, err)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + pathname +
            " fake_mount=1 rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  std::string combined = append_synthetic_mount_entry(real_content, kind);
  int fd = create_memfd_from_string(combined, flags, err);
  if (fd < 0) {
    vfs_log(std::string("hook=") + hook_name + " path=" + pathname +
            " fake_mount=1 rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  vfs_log(std::string("hook=") + hook_name + " path=" + pathname +
          " fake_mount=1 fd=" + std::to_string(fd));
  return fd;
}

FILE* fopen_fake_mount_file(const char* pathname, MountFileKind kind, const char* mode,
                            FILE* existing_stream, const char* hook_name) {
  int flags = (mode && std::strchr(mode, 'e') != nullptr) ? O_CLOEXEC : 0;
  int fd = open_fake_mount_file(pathname, kind, flags, hook_name);
  if (fd < 0) return nullptr;
  if (existing_stream) {
    ::fclose(existing_stream);
  }
  FILE* fp = ::fdopen(fd, (mode && mode[0] != '\0') ? mode : "r");
  if (!fp) {
    int saved_errno = errno;
    CloseFn rc = real_close();
    if (rc) rc(fd); else ::close(fd);
    errno = saved_errno;
    return nullptr;
  }
  return fp;
}

struct SyntheticDirEntry {
  std::string name;
  bool is_dir = false;
  unsigned char d_type = DT_UNKNOWN;
  ino64_t ino = 1;
};

struct SyntheticDir {
  std::string norm_rel;
  int fd = -1;
  std::vector<SyntheticDirEntry> entries;
  std::size_t index = 0;
  struct dirent cur{};
  struct dirent64 cur64{};
};

std::mutex g_dirs_mutex;
std::map<DIR*, SyntheticDir*> g_dirs;

SyntheticDir* lookup_synthetic_dir(DIR* dirp) {
  std::lock_guard<std::mutex> lock(g_dirs_mutex);
  auto it = g_dirs.find(dirp);
  return (it == g_dirs.end()) ? nullptr : it->second;
}

}  // namespace

extern "C" {

int close(int fd) {
  CloseFn rc = real_close();
  if (!rc) { errno = EIO; return -1; }
  if (!g_in_hook && fd >= 0) {
    unregister_dirfd(fd);
  }
  return rc(fd);
}

int open(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
  OpenFn ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }
  if (fake_drive_enabled() && !is_write_open_flags(flags)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return open_fake_mount_file(pathname, mkind, flags, "open");
    }
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }
  HookGuard guard;
  return open_virtual_path(pathname, flags, mode, "open", false);
}

int open64(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
  OpenFn ro = real_open64();
  if (!ro) ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }
  if (fake_drive_enabled() && !is_write_open_flags(flags)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return open_fake_mount_file(pathname, mkind, flags, "open64");
    }
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }
  HookGuard guard;
  return open_virtual_path(pathname, flags, mode, "open64", true);
}

int openat(int dirfd, const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
  OpenatFn ro = real_openat();
  if (!ro) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return (flags & O_CREAT) ? ro(dirfd, pathname, flags, mode) : ro(dirfd, pathname, flags);
  }
  if (fake_drive_enabled() && !is_write_open_flags(flags)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return open_fake_mount_file(pathname, mkind, flags, "openat");
    }
  }
  if (!resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return (flags & O_CREAT) ? ro(dirfd, pathname, flags, mode) : ro(dirfd, pathname, flags);
  }
  HookGuard guard;
  return open_virtual_path(full_path, flags, mode, "openat", false);
}

int openat64(int dirfd, const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
  OpenatFn ro = real_openat64();
  if (!ro) ro = real_openat();
  if (!ro) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return (flags & O_CREAT) ? ro(dirfd, pathname, flags, mode) : ro(dirfd, pathname, flags);
  }
  if (fake_drive_enabled() && !is_write_open_flags(flags)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return open_fake_mount_file(pathname, mkind, flags, "openat64");
    }
  }
  if (!resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return (flags & O_CREAT) ? ro(dirfd, pathname, flags, mode) : ro(dirfd, pathname, flags);
  }
  HookGuard guard;
  return open_virtual_path(full_path, flags, mode, "openat64", true);
}

FILE* fopen(const char* pathname, const char* mode) {
  FopenFn rf = real_fopen();
  if (!rf) { errno = EIO; return nullptr; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return rf(pathname, mode);
  }
  if (fake_drive_enabled() && !is_write_stdio_mode(mode)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return fopen_fake_mount_file(pathname, mkind, mode, nullptr, "fopen");
    }
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode);
  }
  HookGuard guard;
  if (is_write_stdio_mode(mode)) {
    vfs_log(std::string("hook=fopen path=") + pathname + " mode=" + (mode ? mode : "") + " rc=null errno=30(EROFS)");
    errno = EROFS;
    return nullptr;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  std::string staged;
  bool is_dir = false;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, is_dir, err)) {
    vfs_log(std::string("hook=fopen path=") + pathname + " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  if (is_dir) { errno = EISDIR; return nullptr; }
  FILE* fp = rf(staged.c_str(), mode);
  vfs_log(std::string("hook=fopen path=") + pathname + " staged=" + staged +
          " rc=" + (fp ? "ok" : "null") + " errno=" + std::to_string(fp ? 0 : errno));
  return fp;
}

FILE* fopen64(const char* pathname, const char* mode) {
  FopenFn rf = real_fopen64();
  if (!rf) rf = real_fopen();
  if (!rf) { errno = EIO; return nullptr; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return rf(pathname, mode);
  }
  if (fake_drive_enabled() && !is_write_stdio_mode(mode)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return fopen_fake_mount_file(pathname, mkind, mode, nullptr, "fopen64");
    }
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode);
  }
  HookGuard guard;
  if (is_write_stdio_mode(mode)) {
    vfs_log(std::string("hook=fopen64 path=") + pathname + " mode=" + (mode ? mode : "") + " rc=null errno=30(EROFS)");
    errno = EROFS;
    return nullptr;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  std::string staged;
  bool is_dir = false;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, is_dir, err)) {
    vfs_log(std::string("hook=fopen64 path=") + pathname + " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  if (is_dir) { errno = EISDIR; return nullptr; }
  FILE* fp = rf(staged.c_str(), mode);
  vfs_log(std::string("hook=fopen64 path=") + pathname + " staged=" + staged +
          " rc=" + (fp ? "ok" : "null") + " errno=" + std::to_string(fp ? 0 : errno));
  return fp;
}

FILE* freopen(const char* pathname, const char* mode, FILE* stream) {
  FreopenFn rf = real_freopen();
  if (!rf) { errno = EIO; return nullptr; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return rf(pathname, mode, stream);
  }
  if (fake_drive_enabled() && !is_write_stdio_mode(mode)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return fopen_fake_mount_file(pathname, mkind, mode, stream, "freopen");
    }
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode, stream);
  }
  HookGuard guard;
  if (is_write_stdio_mode(mode)) {
    vfs_log(std::string("hook=freopen path=") + pathname + " rc=null errno=30(EROFS)");
    errno = EROFS;
    return nullptr;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  std::string staged;
  bool is_dir = false;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, is_dir, err)) {
    vfs_log(std::string("hook=freopen path=") + pathname + " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  if (is_dir) { errno = EISDIR; return nullptr; }
  FILE* fp = rf(staged.c_str(), mode, stream);
  vfs_log(std::string("hook=freopen path=") + pathname + " staged=" + staged +
          " rc=" + (fp ? "ok" : "null") + " errno=" + std::to_string(fp ? 0 : errno));
  return fp;
}

FILE* freopen64(const char* pathname, const char* mode, FILE* stream) {
  FreopenFn rf = real_freopen64();
  if (!rf) rf = real_freopen();
  if (!rf) { errno = EIO; return nullptr; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return rf(pathname, mode, stream);
  }
  if (fake_drive_enabled() && !is_write_stdio_mode(mode)) {
    MountFileKind mkind = classify_mount_file(pathname);
    if (mkind != MountFileKind::None) {
      HookGuard guard;
      return fopen_fake_mount_file(pathname, mkind, mode, stream, "freopen64");
    }
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode, stream);
  }
  HookGuard guard;
  if (is_write_stdio_mode(mode)) {
    vfs_log(std::string("hook=freopen64 path=") + pathname + " rc=null errno=30(EROFS)");
    errno = EROFS;
    return nullptr;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  std::string staged;
  bool is_dir = false;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, is_dir, err)) {
    vfs_log(std::string("hook=freopen64 path=") + pathname + " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  if (is_dir) { errno = EISDIR; return nullptr; }
  FILE* fp = rf(staged.c_str(), mode, stream);
  vfs_log(std::string("hook=freopen64 path=") + pathname + " staged=" + staged +
          " rc=" + (fp ? "ok" : "null") + " errno=" + std::to_string(fp ? 0 : errno));
  return fp;
}

int access(const char* pathname, int mode) noexcept {
  AccessFn ra = real_access();
  if (!ra) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return ra(pathname, mode);
  }
  HookGuard guard;
  return check_access_virtual(pathname, mode, "access");
}

int faccessat(int dirfd, const char* pathname, int mode, int flags) noexcept {
  FaccessatFn rf = real_faccessat();
  if (!rf) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rf(dirfd, pathname, mode, flags);
  }
  HookGuard guard;
  return check_access_virtual(full_path, mode, "faccessat");
}

int faccessat2(int dirfd, const char* pathname, int mode, int flags) noexcept {
  FaccessatFn rf = real_faccessat2();
  if (!rf) rf = real_faccessat();
  if (!rf) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rf(dirfd, pathname, mode, flags);
  }
  HookGuard guard;
  return check_access_virtual(full_path, mode, "faccessat2");
}

int eaccess(const char* pathname, int mode) noexcept {
  AccessFn re = real_eaccess();
  if (!re) re = real_access();
  if (!re) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return re(pathname, mode);
  }
  HookGuard guard;
  return check_access_virtual(pathname, mode, "eaccess");
}

int stat(const char* pathname, struct stat* statbuf) noexcept {
  StatFn rs = real_stat();
  if (!rs) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rs(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=stat path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat_buf(statbuf, rel.value, info);
  vfs_log(std::string("hook=stat path=") + pathname + " rc=0 errno=0");
  return 0;
}

int lstat(const char* pathname, struct stat* statbuf) noexcept {
  StatFn rl = real_lstat();
  if (!rl) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rl(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=lstat path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat_buf(statbuf, rel.value, info);
  vfs_log(std::string("hook=lstat path=") + pathname + " rc=0 errno=0");
  return 0;
}

int stat64(const char* pathname, struct stat64* statbuf) noexcept {
  Stat64Fn rs = real_stat64();
  if (!rs) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rs(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=stat64 path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat64_buf(statbuf, rel.value, info);
  vfs_log(std::string("hook=stat64 path=") + pathname + " rc=0 errno=0");
  return 0;
}

int lstat64(const char* pathname, struct stat64* statbuf) noexcept {
  Stat64Fn rl = real_lstat64();
  if (!rl) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rl(pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=lstat64 path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat64_buf(statbuf, rel.value, info);
  vfs_log(std::string("hook=lstat64 path=") + pathname + " rc=0 errno=0");
  return 0;
}

int fstatat(int dirfd, const char* pathname, struct stat* statbuf, int flags) noexcept {
  FstatatFn rf = real_fstatat();
  if (!rf) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rf(dirfd, pathname, statbuf, flags);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log("hook=fstatat path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat_buf(statbuf, rel.value, info);
  vfs_log("hook=fstatat path=" + full_path + " rc=0 errno=0");
  return 0;
}

int fstatat64(int dirfd, const char* pathname, struct stat64* statbuf, int flags) noexcept {
  Fstatat64Fn rf = real_fstatat64();
  if (!rf) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rf(dirfd, pathname, statbuf, flags);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log("hook=fstatat64 path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat64_buf(statbuf, rel.value, info);
  vfs_log("hook=fstatat64 path=" + full_path + " rc=0 errno=0");
  return 0;
}

#if defined(STATX_BASIC_STATS) && defined(SYS_statx)
int statx(int dirfd, const char* pathname, int flags, unsigned int mask,
          struct statx* statxbuf) noexcept {
  StatxFn rs = real_statx();
  if (!rs) { errno = ENOSYS; return -1; }
  std::string full_path;
  if (!pathname || !statxbuf || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rs(dirfd, pathname, flags, mask, statxbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log("hook=statx path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_statx_buf(statxbuf, rel.value, info);
  vfs_log("hook=statx path=" + full_path + " rc=0 errno=0");
  return 0;
}
#endif

int __xstat(int ver, const char* pathname, struct stat* statbuf) noexcept {
  XstatFn rx = real_xstat();
  if (!rx) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rx(ver, pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=__xstat path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat_buf(statbuf, rel.value, info);
  return 0;
}

int __xstat64(int ver, const char* pathname, struct stat64* statbuf) noexcept {
  Xstat64Fn rx = real_xstat64();
  if (!rx) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rx(ver, pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=__xstat64 path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat64_buf(statbuf, rel.value, info);
  return 0;
}

int __lxstat(int ver, const char* pathname, struct stat* statbuf) noexcept {
  XstatFn rx = real_lxstat();
  if (!rx) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rx(ver, pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=__lxstat path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat_buf(statbuf, rel.value, info);
  return 0;
}

int __lxstat64(int ver, const char* pathname, struct stat64* statbuf) noexcept {
  Xstat64Fn rx = real_lxstat64();
  if (!rx) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rx(ver, pathname, statbuf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=__lxstat64 path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat64_buf(statbuf, rel.value, info);
  return 0;
}

int __fxstatat(int ver, int dirfd, const char* pathname, struct stat* statbuf, int flags) noexcept {
  FxstatatFn rf = real_fxstatat();
  if (!rf) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rf(ver, dirfd, pathname, statbuf, flags);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log("hook=__fxstatat path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat_buf(statbuf, rel.value, info);
  return 0;
}

int __fxstatat64(int ver, int dirfd, const char* pathname, struct stat64* statbuf, int flags) noexcept {
  Fxstatat64Fn rf = real_fxstatat64();
  if (!rf) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rf(ver, dirfd, pathname, statbuf, flags);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log("hook=__fxstatat64 path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  fill_stat64_buf(statbuf, rel.value, info);
  return 0;
}

char* realpath(const char* path, char* resolved_path) noexcept {
  RealpathFn rr = real_realpath();
  if (!rr) { errno = EIO; return nullptr; }
  if (!path || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(path, vfs_root())) {
    return rr(path, resolved_path);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=realpath path=") + path + " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  std::string canon = build_full_vfs_path(rel.value);
  if (canon.size() >= PATH_MAX) {
    errno = ENAMETOOLONG;
    return nullptr;
  }
  char* dst = resolved_path;
  if (!dst) {
    dst = static_cast<char*>(std::malloc(canon.size() + 1));
    if (!dst) { errno = ENOMEM; return nullptr; }
  }
  std::memcpy(dst, canon.c_str(), canon.size() + 1);
  vfs_log(std::string("hook=realpath path=") + path + " canon=" + canon + " rc=ok errno=0");
  return dst;
}

ssize_t readlink(const char* pathname, char* buf, size_t bufsiz) noexcept {
  ReadlinkFn rr = real_readlink();
  if (!rr) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rr(pathname, buf, bufsiz);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  bool exists = false;
  if (meta_cache_get(rel.value, exists, info) && !exists) {
    vfs_log(std::string("hook=readlink path=") + pathname + " rc=-1 errno=2(ENOENT)");
    errno = ENOENT;
    return -1;
  }
  vfs_log(std::string("hook=readlink path=") + pathname + " rc=-1 errno=22(EINVAL)");
  errno = EINVAL;
  return -1;
}

ssize_t readlinkat(int dirfd, const char* pathname, char* buf, size_t bufsiz) noexcept {
  ReadlinkatFn rr = real_readlinkat();
  if (!rr) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rr(dirfd, pathname, buf, bufsiz);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  StatInfo info;
  bool exists = false;
  if (meta_cache_get(rel.value, exists, info) && !exists) {
    vfs_log("hook=readlinkat path=" + full_path + " rc=-1 errno=2(ENOENT)");
    errno = ENOENT;
    return -1;
  }
  vfs_log("hook=readlinkat path=" + full_path + " rc=-1 errno=22(EINVAL)");
  errno = EINVAL;
  return -1;
}

DIR* opendir(const char* name) {
  OpendirFn ro = real_opendir();
  if (!ro) { errno = EIO; return nullptr; }
  if (!name || g_in_hook || !hooks_enabled_for_process()) {
    return ro(name);
  }
  if (fake_drive_enabled() && is_media_dir_path(name)) {
    std::string inject_name;
    if (media_mount_basename(inject_name)) {
      HookGuard guard;
      DIR* real_d = ro(name);
      if (!real_d) return nullptr;
      auto* sd = new SyntheticDir();
      if (OpenFn real_o = real_open()) {
        sd->fd = real_o("/media", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
      }
      bool seen = false;
      if (ReaddirFn rr = real_readdir()) {
        while (struct dirent* ent = rr(real_d)) {
          std::string ename(ent->d_name);
          if (ename == inject_name) seen = true;
          sd->entries.push_back({ename, ent->d_type == DT_DIR, ent->d_type,
                                 static_cast<ino64_t>(ent->d_ino)});
        }
      }
      if (ClosedirFn rc_d = real_closedir()) rc_d(real_d);
      if (!seen) {
        sd->entries.push_back({inject_name, true, DT_DIR, compute_virtual_ino("")});
      }
      DIR* handle = reinterpret_cast<DIR*>(sd);
      std::lock_guard<std::mutex> lock(g_dirs_mutex);
      g_dirs[handle] = sd;
      vfs_log(std::string("hook=opendir path=") + name + " fake_media=1 injected=" +
              (seen ? "0" : "1") + " entries=" + std::to_string(sd->entries.size()));
      return handle;
    }
  }
  if (!cratebridge::vfs::is_vfs_path(name, vfs_root())) {
    return ro(name);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(name, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  nlohmann::json resp;
  int err = EIO;
  if (!daemon_rpc({{"op", "list"}, {"path", rel.value}}, resp, err)) {
    vfs_log(std::string("hook=opendir path=") + name + " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  auto* sd = new SyntheticDir();
  sd->norm_rel = rel.value;
  if (OpenFn real_o = real_open()) {
    sd->fd = real_o("/dev/null", O_RDONLY | O_CLOEXEC);
    if (sd->fd >= 0) register_dirfd(sd->fd, sd->norm_rel);
  }
  sd->entries.push_back({".", true, DT_DIR, compute_virtual_ino(sd->norm_rel)});
  sd->entries.push_back({"..", true, DT_DIR, compute_virtual_ino(parent_rel(sd->norm_rel))});
  if (resp.contains("entries") && resp["entries"].is_array()) {
    for (const auto& item : resp["entries"]) {
      if (!item.is_object()) continue;
      std::string ename = item.value("name", std::string{});
      if (ename.empty()) continue;
      bool is_d = item.value("is_dir", false);
      std::uint64_t esize = is_d ? 0 : item.value("size", static_cast<std::uint64_t>(0));
      std::int64_t emtime = item.value("mtime", static_cast<std::int64_t>(0));
      std::string child_rel = join_rel(sd->norm_rel, ename);
      meta_cache_put(child_rel, StatInfo{is_d, esize, emtime});
      sd->entries.push_back({ename, is_d, static_cast<unsigned char>(is_d ? DT_DIR : DT_REG), compute_virtual_ino(child_rel)});
    }
  }
  DIR* handle = reinterpret_cast<DIR*>(sd);
  std::lock_guard<std::mutex> lock(g_dirs_mutex);
  g_dirs[handle] = sd;
  vfs_log(std::string("hook=opendir path=") + name + " entries=" + std::to_string(sd->entries.size()) +
          " fd=" + std::to_string(sd->fd));
  return handle;
}

struct dirent* readdir(DIR* dirp) {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      if (sd->index >= sd->entries.size()) return nullptr;
      const auto& e = sd->entries[sd->index++];
      std::memset(&sd->cur, 0, sizeof(sd->cur));
      sd->cur.d_ino = static_cast<ino_t>(e.ino);
      sd->cur.d_type = e.d_type;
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
      sd->cur64.d_ino = e.ino;
      sd->cur64.d_type = e.d_type;
      std::strncpy(sd->cur64.d_name, e.name.c_str(), sizeof(sd->cur64.d_name) - 1);
      return &sd->cur64;
    }
  }
  Readdir64Fn rr = real_readdir64();
  if (!rr) { errno = EIO; return nullptr; }
  return rr(dirp);
}

void rewinddir(DIR* dirp) noexcept {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      sd->index = 0;
      return;
    }
  }
  RewinddirFn rr = real_rewinddir();
  if (rr) rr(dirp);
}

void seekdir(DIR* dirp, long loc) noexcept {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      if (loc <= 0) {
        sd->index = 0;
      } else if (static_cast<std::size_t>(loc) >= sd->entries.size()) {
        sd->index = sd->entries.size();
      } else {
        sd->index = static_cast<std::size_t>(loc);
      }
      return;
    }
  }
  SeekdirFn rs = real_seekdir();
  if (rs) rs(dirp, loc);
}

long telldir(DIR* dirp) noexcept {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      return static_cast<long>(sd->index);
    }
  }
  TelldirFn rt = real_telldir();
  if (!rt) { errno = EIO; return -1; }
  return rt(dirp);
}

int dirfd(DIR* dirp) noexcept {
  if (dirp && !g_in_hook) {
    if (SyntheticDir* sd = lookup_synthetic_dir(dirp)) {
      return sd->fd;
    }
  }
  DirfdFn rd = real_dirfd();
  if (!rd) { errno = EIO; return -1; }
  return rd(dirp);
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
      if (sd->fd >= 0) {
        unregister_dirfd(sd->fd);
        CloseFn rc = real_close();
        if (rc) rc(sd->fd); else ::close(sd->fd);
      }
      delete sd;
      return 0;
    }
  }
  ClosedirFn rc = real_closedir();
  if (!rc) { errno = EIO; return -1; }
  return rc(dirp);
}

int unlink(const char* pathname) noexcept {
  UnlinkFn ru = real_unlink();
  if (!ru) { errno = EIO; return -1; }
  if (pathname && !g_in_hook && hooks_enabled_for_process() &&
      cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    vfs_log(std::string("hook=unlink path=") + pathname + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  return ru(pathname);
}

int rename(const char* oldpath, const char* newpath) noexcept {
  RenameFn rr = real_rename();
  if (!rr) { errno = EIO; return -1; }
  if (!g_in_hook && hooks_enabled_for_process() &&
      ((oldpath && cratebridge::vfs::is_vfs_path(oldpath, vfs_root())) ||
       (newpath && cratebridge::vfs::is_vfs_path(newpath, vfs_root())))) {
    vfs_log(std::string("hook=rename old=") + (oldpath ? oldpath : "") +
            " new=" + (newpath ? newpath : "") + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  return rr(oldpath, newpath);
}

}  // extern "C"
