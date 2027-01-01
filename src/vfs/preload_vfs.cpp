#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <mntent.h>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#if defined(__linux__)
#include <sys/sysmacros.h>
#endif
#include <sys/time.h>
#include <sys/un.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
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
using FcloseFn = int (*)(FILE*);
using FsyncFn = int (*)(int);
using AccessFn = int (*)(const char*, int);
using FaccessatFn = int (*)(int, const char*, int, int);
using UnlinkFn = int (*)(const char*);
using UnlinkatFn = int (*)(int, const char*, int);
using RmdirFn = int (*)(const char*);
using MkdirFn = int (*)(const char*, mode_t);
using MkdiratFn = int (*)(int, const char*, mode_t);
using RenameFn = int (*)(const char*, const char*);
using StatFn = int (*)(const char*, struct stat*);
using Stat64Fn = int (*)(const char*, struct stat64*);
using FstatFn = int (*)(int, struct stat*);
using Fstat64Fn = int (*)(int, struct stat64*);
using FstatatFn = int (*)(int, const char*, struct stat*, int);
using Fstatat64Fn = int (*)(int, const char*, struct stat64*, int);
using XstatFn = int (*)(int, const char*, struct stat*);
using Xstat64Fn = int (*)(int, const char*, struct stat64*);
using FxstatFn = int (*)(int, int, struct stat*);
using Fxstat64Fn = int (*)(int, int, struct stat64*);
using FxstatatFn = int (*)(int, int, const char*, struct stat*, int);
using Fxstatat64Fn = int (*)(int, int, const char*, struct stat64*, int);
#if defined(STATX_BASIC_STATS) && defined(SYS_statx)
using StatxFn = int (*)(int, const char*, int, unsigned int, struct statx*);
#endif
using RealpathFn = char* (*)(const char*, char*);
using RealpathChkFn = char* (*)(const char*, char*, size_t);
using Open2Fn = int (*)(const char*, int);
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
using StatvfsFn = int (*)(const char*, struct statvfs*);
using Statvfs64Fn = int (*)(const char*, struct statvfs64*);
using StatfsFn = int (*)(const char*, struct statfs*);
using Statfs64Fn = int (*)(const char*, struct statfs64*);
using FstatvfsFn = int (*)(int, struct statvfs*);
using Fstatvfs64Fn = int (*)(int, struct statvfs64*);
using FstatfsFn = int (*)(int, struct statfs*);
using Fstatfs64Fn = int (*)(int, struct statfs64*);
using SetmntentFn = FILE* (*)(const char*, const char*);
using GetmntentFn = struct mntent* (*)(FILE*);
using GetmntentRFn = struct mntent* (*)(FILE*, struct mntent*, char*, int);
using EndmntentFn = int (*)(FILE*);

OpenFn real_open() { static auto fn = reinterpret_cast<OpenFn>(resolve_next("open")); return fn; }
OpenFn real_open64() { static auto fn = reinterpret_cast<OpenFn>(resolve_next("open64")); return fn; }
Open2Fn real_open_2() { static auto fn = reinterpret_cast<Open2Fn>(resolve_next("__open_2")); return fn; }
Open2Fn real_open64_2() { static auto fn = reinterpret_cast<Open2Fn>(resolve_next("__open64_2")); return fn; }
OpenatFn real_openat() { static auto fn = reinterpret_cast<OpenatFn>(resolve_next("openat")); return fn; }
OpenatFn real_openat64() { static auto fn = reinterpret_cast<OpenatFn>(resolve_next("openat64")); return fn; }
CloseFn real_close() { static auto fn = reinterpret_cast<CloseFn>(resolve_next("close")); return fn; }
FopenFn real_fopen() { static auto fn = reinterpret_cast<FopenFn>(resolve_next("fopen")); return fn; }
FopenFn real_fopen64() { static auto fn = reinterpret_cast<FopenFn>(resolve_next("fopen64")); return fn; }
FreopenFn real_freopen() { static auto fn = reinterpret_cast<FreopenFn>(resolve_next("freopen")); return fn; }
FreopenFn real_freopen64() { static auto fn = reinterpret_cast<FreopenFn>(resolve_next("freopen64")); return fn; }
FcloseFn real_fclose() { static auto fn = reinterpret_cast<FcloseFn>(resolve_next("fclose")); return fn; }
FsyncFn real_fsync() { static auto fn = reinterpret_cast<FsyncFn>(resolve_next("fsync")); return fn; }
FsyncFn real_fdatasync() { static auto fn = reinterpret_cast<FsyncFn>(resolve_next("fdatasync")); return fn; }
AccessFn real_access() { static auto fn = reinterpret_cast<AccessFn>(resolve_next("access")); return fn; }
FaccessatFn real_faccessat() { static auto fn = reinterpret_cast<FaccessatFn>(resolve_next("faccessat")); return fn; }
FaccessatFn real_faccessat2() { static auto fn = reinterpret_cast<FaccessatFn>(resolve_next("faccessat2")); return fn; }
AccessFn real_eaccess() { static auto fn = reinterpret_cast<AccessFn>(resolve_next("eaccess")); return fn; }
AccessFn real_euidaccess() { static auto fn = reinterpret_cast<AccessFn>(resolve_next("euidaccess")); return fn; }
UnlinkFn real_unlink() { static auto fn = reinterpret_cast<UnlinkFn>(resolve_next("unlink")); return fn; }
UnlinkatFn real_unlinkat() { static auto fn = reinterpret_cast<UnlinkatFn>(resolve_next("unlinkat")); return fn; }
RmdirFn real_rmdir() { static auto fn = reinterpret_cast<RmdirFn>(resolve_next("rmdir")); return fn; }
MkdirFn real_mkdir() { static auto fn = reinterpret_cast<MkdirFn>(resolve_next("mkdir")); return fn; }
MkdiratFn real_mkdirat() { static auto fn = reinterpret_cast<MkdiratFn>(resolve_next("mkdirat")); return fn; }
RenameFn real_rename() { static auto fn = reinterpret_cast<RenameFn>(resolve_next("rename")); return fn; }
StatFn real_stat() { static auto fn = reinterpret_cast<StatFn>(resolve_next("stat")); return fn; }
StatFn real_lstat() { static auto fn = reinterpret_cast<StatFn>(resolve_next("lstat")); return fn; }
Stat64Fn real_stat64() { static auto fn = reinterpret_cast<Stat64Fn>(resolve_next("stat64")); return fn; }
Stat64Fn real_lstat64() { static auto fn = reinterpret_cast<Stat64Fn>(resolve_next("lstat64")); return fn; }
FstatFn real_fstat() { static auto fn = reinterpret_cast<FstatFn>(resolve_next("fstat")); return fn; }
Fstat64Fn real_fstat64() { static auto fn = reinterpret_cast<Fstat64Fn>(resolve_next("fstat64")); return fn; }
FstatatFn real_fstatat() { static auto fn = reinterpret_cast<FstatatFn>(resolve_next("fstatat")); return fn; }
Fstatat64Fn real_fstatat64() { static auto fn = reinterpret_cast<Fstatat64Fn>(resolve_next("fstatat64")); return fn; }
XstatFn real_xstat() { static auto fn = reinterpret_cast<XstatFn>(resolve_next("__xstat")); return fn; }
Xstat64Fn real_xstat64() { static auto fn = reinterpret_cast<Xstat64Fn>(resolve_next("__xstat64")); return fn; }
XstatFn real_lxstat() { static auto fn = reinterpret_cast<XstatFn>(resolve_next("__lxstat")); return fn; }
Xstat64Fn real_lxstat64() { static auto fn = reinterpret_cast<Xstat64Fn>(resolve_next("__lxstat64")); return fn; }
FxstatFn real_fxstat() { static auto fn = reinterpret_cast<FxstatFn>(resolve_next("__fxstat")); return fn; }
Fxstat64Fn real_fxstat64() { static auto fn = reinterpret_cast<Fxstat64Fn>(resolve_next("__fxstat64")); return fn; }
FxstatatFn real_fxstatat() { static auto fn = reinterpret_cast<FxstatatFn>(resolve_next("__fxstatat")); return fn; }
Fxstatat64Fn real_fxstatat64() { static auto fn = reinterpret_cast<Fxstatat64Fn>(resolve_next("__fxstatat64")); return fn; }
#if defined(STATX_BASIC_STATS) && defined(SYS_statx)
StatxFn real_statx() { static auto fn = reinterpret_cast<StatxFn>(resolve_next("statx")); return fn; }
#endif
RealpathFn real_realpath() { static auto fn = reinterpret_cast<RealpathFn>(resolve_next("realpath")); return fn; }
RealpathChkFn real_realpath_chk() { static auto fn = reinterpret_cast<RealpathChkFn>(resolve_next("__realpath_chk")); return fn; }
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
StatvfsFn real_statvfs() { static auto fn = reinterpret_cast<StatvfsFn>(resolve_next("statvfs")); return fn; }
Statvfs64Fn real_statvfs64() { static auto fn = reinterpret_cast<Statvfs64Fn>(resolve_next("statvfs64")); return fn; }
StatfsFn real_statfs() { static auto fn = reinterpret_cast<StatfsFn>(resolve_next("statfs")); return fn; }
Statfs64Fn real_statfs64() { static auto fn = reinterpret_cast<Statfs64Fn>(resolve_next("statfs64")); return fn; }
FstatvfsFn real_fstatvfs() { static auto fn = reinterpret_cast<FstatvfsFn>(resolve_next("fstatvfs")); return fn; }
Fstatvfs64Fn real_fstatvfs64() { static auto fn = reinterpret_cast<Fstatvfs64Fn>(resolve_next("fstatvfs64")); return fn; }
FstatfsFn real_fstatfs() { static auto fn = reinterpret_cast<FstatfsFn>(resolve_next("fstatfs")); return fn; }
Fstatfs64Fn real_fstatfs64() { static auto fn = reinterpret_cast<Fstatfs64Fn>(resolve_next("fstatfs64")); return fn; }
SetmntentFn real_setmntent() { static auto fn = reinterpret_cast<SetmntentFn>(resolve_next("setmntent")); return fn; }
GetmntentFn real_getmntent() { static auto fn = reinterpret_cast<GetmntentFn>(resolve_next("getmntent")); return fn; }
GetmntentRFn real_getmntent_r() { static auto fn = reinterpret_cast<GetmntentRFn>(resolve_next("getmntent_r")); return fn; }
EndmntentFn real_endmntent() { static auto fn = reinterpret_cast<EndmntentFn>(resolve_next("endmntent")); return fn; }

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

bool dbus_drive_enabled() {
  static const bool enabled = []() -> bool {
    const char* env = std::getenv("CRATEBRIDGE_DBUS_DRIVE");
    if (!env) return false;
    return std::strcmp(env, "1") == 0 || std::strcmp(env, "true") == 0;
  }();
  return enabled;
}

bool allow_save_enabled() {
  static const bool enabled = []() -> bool {
    const char* env = std::getenv("CRATEBRIDGE_ALLOW_SAVE");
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
std::size_t g_log_bytes = 0;
static constexpr std::size_t kMaxVfsLogBytes = 2u * 1024u * 1024u;

void vfs_log(const std::string& line) {
  const char* path = env_log_path();
  if (!path || path[0] == '\0') {
    return;
  }
  HookGuard guard;
  int saved_errno = errno;
  std::lock_guard<std::mutex> lock(g_log_mutex);
  if (g_log_bytes >= kMaxVfsLogBytes) {
    errno = saved_errno;
    return;
  }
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
    if (written > 0) g_log_bytes += static_cast<std::size_t>(written);
  }
  errno = saved_errno;
}

bool is_media_diag_path(const char* pathname) {
  return env_log_path() != nullptr && pathname != nullptr &&
         std::strncmp(pathname, "/media/", 7) == 0 &&
         !cratebridge::vfs::is_vfs_path(pathname, vfs_root());
}

static constexpr std::int64_t kFallbackTimestamp = 1704067200;  // 2024-01-01T00:00:00Z

std::mutex g_mount_dev_mutex;
std::unordered_map<std::string, std::uint32_t> g_mount_minors;
std::unordered_set<std::uint32_t> g_used_minors;

std::uint32_t minor_for_mount_folder(const std::string& folder_name) {
  if (!cratebridge::vfs::should_expose_as_edisksd_drive(folder_name)) return 0u;
  std::lock_guard<std::mutex> lock(g_mount_dev_mutex);
  auto it = g_mount_minors.find(folder_name);
  if (it != g_mount_minors.end()) return it->second;
  std::uint32_t m = cratebridge::vfs::compute_mount_minor(folder_name);
  while (g_used_minors.count(m) > 0) {
    m = (m % 65534u) + 1u;
  }
  g_mount_minors[folder_name] = m;
  g_used_minors.insert(m);
  return m;
}

dev_t dev_for_mount_folder(const std::string& folder_name) {
  const std::uint32_t min = minor_for_mount_folder(folder_name);
  return static_cast<dev_t>(
      cratebridge::vfs::encode_linux_dev_t(cratebridge::vfs::kSyntheticDevMajor, min));
}

std::uint32_t minor_for_rel(const std::string& norm_rel) {
  return minor_for_mount_folder(cratebridge::vfs::extract_mount_folder(norm_rel));
}

dev_t dev_for_rel(const std::string& norm_rel) {
  return dev_for_mount_folder(cratebridge::vfs::extract_mount_folder(norm_rel));
}

int mount_id_for_rel(const std::string& norm_rel) {
  return cratebridge::vfs::kSyntheticMountIdBase + static_cast<int>(minor_for_rel(norm_rel));
}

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
std::unordered_set<int> g_parent_dirfds;

void register_dirfd(int fd, const std::string& norm_rel) {
  if (fd < 0) return;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  g_parent_dirfds.erase(fd);
  g_dirfds[fd] = norm_rel;
}

void register_parent_dirfd(int fd) {
  if (fd < 0) return;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  g_dirfds.erase(fd);
  g_parent_dirfds.insert(fd);
}

void unregister_dirfd(int fd) {
  if (fd < 0) return;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  g_dirfds.erase(fd);
  g_parent_dirfds.erase(fd);
}

bool lookup_dirfd(int fd, std::string& out_norm_rel) {
  if (fd < 0) return false;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  auto it = g_dirfds.find(fd);
  if (it == g_dirfds.end()) return false;
  out_norm_rel = it->second;
  return true;
}

bool lookup_parent_dirfd(int fd) {
  if (fd < 0) return false;
  std::lock_guard<std::mutex> lock(g_dirfds_mutex);
  return g_parent_dirfds.count(fd) > 0;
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
  if (lookup_dirfd(dirfd, base_rel)) {
    std::string norm_rel = normalize_joined_rel(base_rel, pathname);
    out_full_path = build_full_vfs_path(norm_rel);
    return true;
  }
  if (lookup_parent_dirfd(dirfd)) {
    const std::string base = cratebridge::vfs::vfs_root_basename(vfs_root());
    const std::string sub_norm = normalize_joined_rel("", pathname);
    if (!base.empty() &&
        (sub_norm == base ||
         (sub_norm.size() > base.size() && sub_norm.compare(0, base.size(), base) == 0 &&
          sub_norm[base.size()] == '/'))) {
      const std::string rel = (sub_norm == base) ? "" : sub_norm.substr(base.size() + 1);
      out_full_path = build_full_vfs_path(rel);
      return true;
    }
  }
  return false;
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

void sync_favorites_gen(const nlohmann::json& resp);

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
    sync_favorites_gen(out_resp);
    out_errno = out_resp.is_object() ? out_resp.value("errno", EIO) : EIO;
    vfs_log("rpc op=" + op + " path=" + path + " ok=0 errno=" + std::to_string(out_errno));
    return false;
  }
  sync_favorites_gen(out_resp);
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

void meta_cache_erase(const std::string& norm_rel) {
  std::lock_guard<std::mutex> lock(g_meta_cache_mutex);
  g_meta_cache.erase(norm_rel);
}

void meta_cache_clear() {
  std::lock_guard<std::mutex> lock(g_meta_cache_mutex);
  g_meta_cache.clear();
}

void meta_cache_clear_favorites() {
  std::lock_guard<std::mutex> lock(g_meta_cache_mutex);
  for (auto it = g_meta_cache.begin(); it != g_meta_cache.end();) {
    if (cratebridge::vfs::is_favorites_path(it->first)) {
      it = g_meta_cache.erase(it);
    } else {
      ++it;
    }
  }
}

std::atomic<std::uint64_t> g_last_favorites_gen{0};

void sync_favorites_gen(const nlohmann::json& resp) {
  if (!resp.is_object() || !resp.contains("favorites_gen")) return;
  std::uint64_t gen = resp.value("favorites_gen", static_cast<std::uint64_t>(0));
  if (gen == 0) return;
  std::uint64_t prev = g_last_favorites_gen.exchange(gen);
  if (prev != 0 && prev != gen) {
    meta_cache_clear_favorites();
    vfs_log("favorites_gen changed " + std::to_string(prev) + " -> " +
            std::to_string(gen) + " (invalidated Favorites cache)");
  }
}

void daemon_eject() {
  meta_cache_clear();
  nlohmann::json resp;
  int err = 0;
  daemon_rpc({{"op", "eject"}}, resp, err, cratebridge::vfs::kVfsSocketTimeoutMs);
  vfs_log("eject rpc ok=" + std::string(err == 0 ? "1" : "0") + " errno=" + std::to_string(err));
}

struct WriteFdInfo {
  std::string rel_path;
  std::string temp_path;
  bool is_temp_file = false;
};

struct SessionTempInfo {
  std::string temp_path;
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
};

std::mutex g_write_mutex;
std::unordered_map<int, WriteFdInfo> g_write_fds;
std::unordered_map<FILE*, WriteFdInfo> g_write_fps;
std::unordered_map<std::string, SessionTempInfo> g_session_temps;
std::atomic<std::uint64_t> g_write_seq{0};

std::uint32_t dev_major_of(dev_t dev) {
#if defined(__linux__)
  return static_cast<std::uint32_t>(major(dev));
#else
  return static_cast<std::uint32_t>((dev >> 8) & 0xFFFu);
#endif
}

std::uint32_t dev_minor_of(dev_t dev) {
#if defined(__linux__)
  return static_cast<std::uint32_t>(minor(dev));
#else
  return static_cast<std::uint32_t>((dev & 0xFFu) | ((dev >> 12) & 0xFFF00u));
#endif
}

unsigned long synthetic_stat_flags() {
  unsigned long f = allow_save_enabled() ? 0ul : static_cast<unsigned long>(ST_RDONLY);
#ifdef ST_NOSUID
  f |= static_cast<unsigned long>(ST_NOSUID);
#endif
#ifdef ST_NODEV
  f |= static_cast<unsigned long>(ST_NODEV);
#endif
#ifdef ST_NOEXEC
  f |= static_cast<unsigned long>(ST_NOEXEC);
#endif
#ifdef ST_RELATIME
  f |= static_cast<unsigned long>(ST_RELATIME);
#endif
  return f;
}

std::string format_stat_brief(dev_t dev, mode_t mode) {
  char buf[64]{};
  std::snprintf(buf, sizeof(buf), " st_dev=%u:%u st_mode=0%o",
                static_cast<unsigned>(dev_major_of(dev)),
                static_cast<unsigned>(dev_minor_of(dev)),
                static_cast<unsigned>(mode));
  return buf;
}

template <typename T>
void fill_synthetic_statvfs(T* buf, dev_t dev) {
  std::memset(buf, 0, sizeof(*buf));
  buf->f_bsize = 4096;
  buf->f_frsize = 4096;
  buf->f_blocks = 26214400;  // 100 GiB (107374182400ULL) / 4096
  buf->f_bfree = 20971520;
  buf->f_bavail = 20971520;
  buf->f_files = 1000000;
  buf->f_ffree = 900000;
  buf->f_favail = 900000;
  buf->f_fsid = static_cast<decltype(buf->f_fsid)>(dev);
  buf->f_namemax = 255;
  buf->f_flag = synthetic_stat_flags();
}

template <typename T>
void fill_synthetic_statfs(T* buf, dev_t dev) {
  std::memset(buf, 0, sizeof(*buf));
  buf->f_type = 0x2011BAB0;  // exFAT
  buf->f_bsize = 4096;
  buf->f_frsize = 4096;
  buf->f_blocks = 26214400;  // 100 GiB (107374182400ULL) / 4096
  buf->f_bfree = 20971520;
  buf->f_bavail = 20971520;
  buf->f_files = 1000000;
  buf->f_ffree = 900000;
  const std::uint64_t fsid64 = static_cast<std::uint64_t>(dev);
  buf->f_fsid.__val[0] = static_cast<int>(fsid64 & 0xFFFFFFFFULL);
  buf->f_fsid.__val[1] = static_cast<int>((fsid64 >> 32) & 0xFFFFFFFFULL);
  buf->f_namelen = 255;
  buf->f_flags = static_cast<decltype(buf->f_flags)>(synthetic_stat_flags());
}

bool lookup_session_temp_path(const std::string& rel_path, std::string& out_temp_path) {
  std::lock_guard<std::mutex> lock(g_write_mutex);
  auto it = g_session_temps.find(rel_path);
  if (it == g_session_temps.end()) return false;
  out_temp_path = it->second.temp_path;
  return true;
}

bool lookup_session_temp_stat(const std::string& rel_path, StatInfo& out_info) {
  std::string temp_path;
  if (!lookup_session_temp_path(rel_path, temp_path)) return false;
  StatFn rs = real_stat();
  if (!rs) return false;
  struct stat st{};
  if (rs(temp_path.c_str(), &st) != 0) return false;
  out_info.is_dir = false;
  out_info.size = static_cast<std::uint64_t>(st.st_size);
  out_info.mtime = static_cast<std::int64_t>(st.st_mtime);
  return true;
}

void record_session_temp(const std::string& rel_path, const std::string& temp_path) {
  std::uint64_t sz = 0;
  std::int64_t mt = static_cast<std::int64_t>(std::time(nullptr));
  if (StatFn rs = real_stat()) {
    struct stat st{};
    if (rs(temp_path.c_str(), &st) == 0) {
      sz = static_cast<std::uint64_t>(st.st_size);
      mt = static_cast<std::int64_t>(st.st_mtime);
    }
  }
  std::lock_guard<std::mutex> lock(g_write_mutex);
  g_session_temps[rel_path] = SessionTempInfo{temp_path, sz, mt};
}

bool daemon_upload_file(const std::string& rel_path, const std::string& local_path,
                        bool overwrite, bool remove_local, int& out_errno) {
  nlohmann::json resp;
  if (!daemon_rpc({{"op", "upload_file"},
                   {"path", rel_path},
                   {"local_path", local_path},
                   {"overwrite", overwrite},
                   {"remove_local", remove_local}},
                  resp, out_errno, cratebridge::vfs::kVfsOpenTimeoutMs)) {
    return false;
  }
  std::uint64_t fsz = resp.value("size", static_cast<std::uint64_t>(0));
  std::int64_t mt = resp.value("mtime", static_cast<std::int64_t>(std::time(nullptr)));
  meta_cache_put(rel_path, StatInfo{false, fsz, mt});
  return true;
}

std::string make_local_write_temp_path() {
  std::uint64_t seq = ++g_write_seq;
  return "/tmp/cratebridge-write-" + std::to_string(static_cast<long>(::getpid())) +
         "-" + std::to_string(seq) + ".tmp";
}

bool copy_file_fd(int src_fd, int dst_fd) {
  unsigned char buf[65536];
  while (true) {
    ssize_t r = ::read(src_fd, buf, sizeof(buf));
    if (r == 0) return true;
    if (r < 0) return false;
    ssize_t off = 0;
    while (off < r) {
      ssize_t w = ::write(dst_fd, buf + off, static_cast<std::size_t>(r - off));
      if (w <= 0) return false;
      off += w;
    }
  }
}

bool cached_stat(const std::string& rel_path, StatInfo& out_info, int& out_errno);
bool daemon_open_staged(const std::string& rel_path, std::string& out_staged,
                        bool& out_is_dir, int& out_errno);

int create_local_write_file(const std::string& rel_path, bool need_seed, bool exclusive_create,
                            std::string& out_temp_path, int& out_errno) {
  OpenFn ro = real_open();
  CloseFn rc = real_close();
  UnlinkFn ru = real_unlink();
  if (!ro) { out_errno = EIO; return -1; }

  if (exclusive_create) {
    StatInfo existing_info;
    int st_err = 0;
    if (cached_stat(rel_path, existing_info, st_err)) {
      out_errno = EEXIST;
      return -1;
    }
  }

  std::string temp_path = make_local_write_temp_path();
  int dst_fd = ro(temp_path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (dst_fd < 0) {
    out_errno = errno;
    return -1;
  }

  if (need_seed) {
    std::string seed_path;
    if (!lookup_session_temp_path(rel_path, seed_path)) {
      bool is_dir = false;
      int st_err = 0;
      if (daemon_open_staged(rel_path, seed_path, is_dir, st_err)) {
        if (is_dir) {
          if (rc) rc(dst_fd); else ::close(dst_fd);
          if (ru) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
          out_errno = EISDIR;
          return -1;
        }
      } else if (st_err != ENOENT) {
        if (rc) rc(dst_fd); else ::close(dst_fd);
        if (ru) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
        out_errno = st_err;
        return -1;
      } else {
        seed_path.clear();
      }
    }
    if (!seed_path.empty()) {
      int src_fd = ro(seed_path.c_str(), O_RDONLY | O_CLOEXEC);
      if (src_fd >= 0) {
        bool ok = copy_file_fd(src_fd, dst_fd);
        if (rc) rc(src_fd); else ::close(src_fd);
        if (!ok) {
          if (rc) rc(dst_fd); else ::close(dst_fd);
          if (ru) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
          out_errno = EIO;
          return -1;
        }
        ::lseek(dst_fd, 0, SEEK_SET);
      }
    }
  }

  out_temp_path = std::move(temp_path);
  return dst_fd;
}

void finish_write_entry(const WriteFdInfo& info, int& out_err) {
  out_err = 0;
  if (info.is_temp_file) {
    record_session_temp(info.rel_path, info.temp_path);
    vfs_log("write_temp_ready path=" + info.rel_path + " temp=" + info.temp_path);
    return;
  }
  int err = EIO;
  if (!daemon_upload_file(info.rel_path, info.temp_path, true, true, err)) {
    out_err = err;
    UnlinkFn ru = real_unlink();
    if (ru) ru(info.temp_path.c_str()); else ::unlink(info.temp_path.c_str());
    vfs_log("write_upload_failed path=" + info.rel_path + " errno=" + std::to_string(err));
  } else {
    vfs_log("write_upload_ok path=" + info.rel_path);
  }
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
  if (lookup_session_temp_stat(rel_path, out_info)) {
    return true;
  }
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
  const bool rw = allow_save_enabled();
  std::memset(st, 0, sizeof(*st));
  st->st_dev = dev_for_rel(norm_rel);
  st->st_ino = static_cast<ino_t>(compute_virtual_ino(norm_rel));
  st->st_mode = info.is_dir ? (S_IFDIR | (rw ? 0755 : 0555))
                            : (S_IFREG | (rw ? 0644 : 0444));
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
  const bool rw = allow_save_enabled();
  std::memset(st, 0, sizeof(*st));
  st->st_dev = dev_for_rel(norm_rel);
  st->st_ino = compute_virtual_ino(norm_rel);
  st->st_mode = info.is_dir ? (S_IFDIR | (rw ? 0755 : 0555))
                            : (S_IFREG | (rw ? 0644 : 0444));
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
  const bool rw = allow_save_enabled();
  const dev_t dev = dev_for_rel(norm_rel);
  std::memset(stx, 0, sizeof(*stx));
  stx->stx_mask = STATX_TYPE | STATX_MODE | STATX_NLINK | STATX_UID | STATX_GID |
                  STATX_INO | STATX_SIZE | STATX_BLOCKS |
                  STATX_ATIME | STATX_MTIME | STATX_CTIME;
  stx->stx_blksize = 4096;
  stx->stx_nlink = info.is_dir ? 2 : 1;
  stx->stx_uid = 0;
  stx->stx_gid = 0;
  stx->stx_ino = static_cast<std::uint64_t>(compute_virtual_ino(norm_rel));
  stx->stx_mode = static_cast<std::uint16_t>(
      info.is_dir ? (S_IFDIR | (rw ? 0755 : 0555))
                  : (S_IFREG | (rw ? 0644 : 0444)));
  stx->stx_size = info.size;
  stx->stx_blocks = (info.size + 511) / 512;
  stx->stx_dev_major = dev_major_of(dev);
  stx->stx_dev_minor = dev_minor_of(dev);
#ifdef STATX_MNT_ID
  stx->stx_mask |= STATX_MNT_ID;
  stx->stx_mnt_id = static_cast<std::uint64_t>(mount_id_for_rel(norm_rel));
#endif
#ifdef STATX_ATTR_MOUNT_ROOT
  if (info.is_dir && cratebridge::vfs::is_mount_root_rel(norm_rel)) {
    stx->stx_attributes_mask |= STATX_ATTR_MOUNT_ROOT;
    stx->stx_attributes |= STATX_ATTR_MOUNT_ROOT;
  }
#endif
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
  const bool root_ro = rel.value.empty() ||
                       cratebridge::vfs::is_favorites_root_write_blocked(rel.value);
  if (((mode & W_OK) != 0 && (!allow_save_enabled() || root_ro)) ||
      ((mode & X_OK) != 0 && !info.is_dir)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path +
            " mode=" + std::to_string(mode) +
            " allow_save=" + (allow_save_enabled() ? "1" : "0") +
            (root_ro ? " root_ro=1" : "") + " rc=-1 errno=13");
    errno = EACCES;
    return -1;
  }
  vfs_log(std::string("hook=") + hook_name + " path=" + full_path +
          " mode=" + std::to_string(mode) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0") + " rc=0 errno=0");
  return 0;
}

int open_virtual_path(const std::string& full_path, int flags, mode_t mode,
                      const char* hook_name, bool use_open64) {
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=22");
    errno = EINVAL;
    return -1;
  }
  if (is_write_open_flags(flags)) {
    if (!allow_save_enabled() || cratebridge::vfs::is_favorites_root_write_blocked(rel.value)) {
      vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=30(EROFS)");
      errno = EROFS;
      return -1;
    }
    const bool need_seed = ((flags & O_TRUNC) == 0);
    const bool excl = ((flags & O_CREAT) != 0 && (flags & O_EXCL) != 0);
    std::string temp_path;
    int err = EIO;
    int fd = create_local_write_file(rel.value, need_seed, excl, temp_path, err);
    if (fd < 0) {
      vfs_log(std::string("hook=") + hook_name + " write_open path=" + full_path +
              " rc=-1 errno=" + std::to_string(err));
      errno = err;
      return -1;
    }
    if (flags & O_APPEND) {
      ::lseek(fd, 0, SEEK_END);
    }
    const bool is_temp = cratebridge::vfs::is_likely_temp_filename(rel.value);
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      g_write_fds[fd] = WriteFdInfo{rel.value, temp_path, is_temp};
    }
    vfs_log(std::string("hook=") + hook_name + " write_open path=" + full_path +
            " temp=" + temp_path + " is_temp=" + (is_temp ? "1" : "0") +
            " fd=" + std::to_string(fd));
    return fd;
  }
  OpenFn ro = use_open64 ? real_open64() : real_open();
  if (!ro) ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  std::string local_temp;
  if (lookup_session_temp_path(rel.value, local_temp)) {
    int fd = ro(local_temp.c_str(), flags);
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " session_temp=" + local_temp +
            " rc=" + std::to_string(fd));
    return fd;
  }
  std::string staged;
  bool is_dir = false;
  int err = EIO;
  if (!daemon_open_staged(rel.value, staged, is_dir, err)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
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

std::string normalized_vfs_root() {
  std::string root = vfs_root();
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  return root;
}

// ---------- Option A: client-side D-Bus interception (dlopen/dlsym, zero extra deps) ----------
// Never touches edisksd.service or real removable drives.
// Gated behind CRATEBRIDGE_DBUS_DRIVE=1 and hooks_enabled_for_process().

namespace dbus_hook {

enum class PendingKind : std::uint8_t {
  None = 0,
  GetManagedObjects = 1,
  SyntheticUnmount = 2,
};

std::mutex g_pending_mutex;
std::unordered_map<void*, PendingKind> g_pending_calls;
std::unordered_map<void*, void*> g_pending_request_msgs;

void remember_pending(void* pending, PendingKind kind, void* req_msg) {
  std::lock_guard<std::mutex> lock(g_pending_mutex);
  g_pending_calls[pending] = kind;
  if (req_msg) g_pending_request_msgs[pending] = req_msg;
}

PendingKind take_pending(void* pending, void** out_req_msg) {
  std::lock_guard<std::mutex> lock(g_pending_mutex);
  auto it = g_pending_calls.find(pending);
  if (it == g_pending_calls.end()) return PendingKind::None;
  PendingKind k = it->second;
  g_pending_calls.erase(it);
  if (out_req_msg) {
    auto mit = g_pending_request_msgs.find(pending);
    if (mit != g_pending_request_msgs.end()) {
      *out_req_msg = mit->second;
      g_pending_request_msgs.erase(mit);
    } else {
      *out_req_msg = nullptr;
    }
  }
  return k;
}

// ---- libdbus-1 dynamic bindings ----
struct alignas(void*) DbusIterBuf {
  unsigned char data[128]{};
};

struct LibDbusApi {
  bool loaded = false;
  void* lib = nullptr;
  int (*send_with_reply)(void*, void*, void**, int) = nullptr;
  void* (*send_with_reply_and_block)(void*, void*, int, void*) = nullptr;
  void* (*steal_reply)(void*) = nullptr;
  const char* (*msg_get_dest)(void*) = nullptr;
  const char* (*msg_get_path)(void*) = nullptr;
  const char* (*msg_get_iface)(void*) = nullptr;
  const char* (*msg_get_member)(void*) = nullptr;
  int (*msg_get_type)(void*) = nullptr;
  const char* (*msg_get_sender)(void*) = nullptr;
  std::uint32_t (*msg_get_reply_serial)(void*) = nullptr;
  void* (*msg_new)(int) = nullptr;
  void* (*msg_new_method_return)(void*) = nullptr;
  int (*msg_set_reply_serial)(void*, std::uint32_t) = nullptr;
  int (*msg_set_sender)(void*, const char*) = nullptr;
  int (*msg_set_dest)(void*, const char*) = nullptr;
  void* (*msg_ref)(void*) = nullptr;
  void (*msg_unref)(void*) = nullptr;
  int (*iter_init)(void*, DbusIterBuf*) = nullptr;
  void (*iter_init_append)(void*, DbusIterBuf*) = nullptr;
  int (*iter_get_arg_type)(DbusIterBuf*) = nullptr;
  void (*iter_get_basic)(DbusIterBuf*, void*) = nullptr;
  char* (*iter_get_signature)(DbusIterBuf*) = nullptr;
  void (*iter_recurse)(DbusIterBuf*, DbusIterBuf*) = nullptr;
  int (*iter_next)(DbusIterBuf*) = nullptr;
  int (*iter_open_container)(DbusIterBuf*, int, const char*, DbusIterBuf*) = nullptr;
  int (*iter_close_container)(DbusIterBuf*, DbusIterBuf*) = nullptr;
  int (*iter_append_basic)(DbusIterBuf*, int, const void*) = nullptr;
  int (*iter_append_fixed_array)(DbusIterBuf*, int, const void*, int) = nullptr;
  void (*dbus_free_fn)(void*) = nullptr;
  void (*set_error)(void*, const char*, const char*, ...) = nullptr;
};

template <typename T>
void load_sym(void* lib, const char* name, T& out, bool prefer_next = false) {
  void* p = prefer_next ? ::dlsym(RTLD_NEXT, name) : nullptr;
  if (!p && lib) p = ::dlsym(lib, name);
  if (!p && !prefer_next) p = ::dlsym(RTLD_NEXT, name);
  out = reinterpret_cast<T>(p);
}

LibDbusApi& dbus_api() {
  static LibDbusApi api = []() {
    LibDbusApi a;
    a.lib = ::dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_NOLOAD);
    if (!a.lib) a.lib = ::dlopen("libdbus-1.so.3", RTLD_LAZY);
    load_sym(a.lib, "dbus_connection_send_with_reply", a.send_with_reply, true);
    load_sym(a.lib, "dbus_connection_send_with_reply_and_block", a.send_with_reply_and_block, true);
    load_sym(a.lib, "dbus_pending_call_steal_reply", a.steal_reply, true);
    load_sym(a.lib, "dbus_message_get_destination", a.msg_get_dest);
    load_sym(a.lib, "dbus_message_get_path", a.msg_get_path);
    load_sym(a.lib, "dbus_message_get_interface", a.msg_get_iface);
    load_sym(a.lib, "dbus_message_get_member", a.msg_get_member);
    load_sym(a.lib, "dbus_message_get_type", a.msg_get_type);
    load_sym(a.lib, "dbus_message_get_sender", a.msg_get_sender);
    load_sym(a.lib, "dbus_message_get_reply_serial", a.msg_get_reply_serial);
    load_sym(a.lib, "dbus_message_new", a.msg_new);
    load_sym(a.lib, "dbus_message_new_method_return", a.msg_new_method_return);
    load_sym(a.lib, "dbus_message_set_reply_serial", a.msg_set_reply_serial);
    load_sym(a.lib, "dbus_message_set_sender", a.msg_set_sender);
    load_sym(a.lib, "dbus_message_set_destination", a.msg_set_dest);
    load_sym(a.lib, "dbus_message_ref", a.msg_ref);
    load_sym(a.lib, "dbus_message_unref", a.msg_unref);
    load_sym(a.lib, "dbus_message_iter_init", a.iter_init);
    load_sym(a.lib, "dbus_message_iter_init_append", a.iter_init_append);
    load_sym(a.lib, "dbus_message_iter_get_arg_type", a.iter_get_arg_type);
    load_sym(a.lib, "dbus_message_iter_get_basic", a.iter_get_basic);
    load_sym(a.lib, "dbus_message_iter_get_signature", a.iter_get_signature);
    load_sym(a.lib, "dbus_message_iter_recurse", a.iter_recurse);
    load_sym(a.lib, "dbus_message_iter_next", a.iter_next);
    load_sym(a.lib, "dbus_message_iter_open_container", a.iter_open_container);
    load_sym(a.lib, "dbus_message_iter_close_container", a.iter_close_container);
    load_sym(a.lib, "dbus_message_iter_append_basic", a.iter_append_basic);
    load_sym(a.lib, "dbus_message_iter_append_fixed_array", a.iter_append_fixed_array);
    load_sym(a.lib, "dbus_free", a.dbus_free_fn);
    load_sym(a.lib, "dbus_set_error", a.set_error);
    a.loaded = (a.iter_init && a.iter_init_append && a.iter_get_arg_type &&
                a.iter_get_basic && a.iter_get_signature && a.iter_recurse &&
                a.iter_next && a.iter_open_container && a.iter_close_container &&
                a.iter_append_basic && a.iter_append_fixed_array && a.dbus_free_fn &&
                a.msg_unref);
    return a;
  }();
  return api;
}

bool dbus_copy_value(LibDbusApi& a, DbusIterBuf* in, DbusIterBuf* out) {
  int t = a.iter_get_arg_type(in);
  if (t == 0) return true;
  if (t == 'a' || t == 'v' || t == 'e' || t == 'r') {
    char* full_sig = (t == 'a') ? a.iter_get_signature(in) : nullptr;
    DbusIterBuf sub_in{};
    a.iter_recurse(in, &sub_in);
    const char* contained_sig = nullptr;
    char* var_sig = nullptr;
    if (t == 'a') {
      contained_sig = (full_sig && full_sig[0] == 'a') ? (full_sig + 1) : "y";
    } else if (t == 'v') {
      var_sig = a.iter_get_signature(&sub_in);
      contained_sig = var_sig;
    }
    DbusIterBuf sub_out{};
    bool ok = (a.iter_open_container(out, t, contained_sig, &sub_out) != 0);
    if (ok) {
      while (a.iter_get_arg_type(&sub_in) != 0) {
        if (!dbus_copy_value(a, &sub_in, &sub_out)) { ok = false; break; }
        a.iter_next(&sub_in);
      }
      if (!a.iter_close_container(out, &sub_out)) ok = false;
    }
    if (full_sig) a.dbus_free_fn(full_sig);
    if (var_sig) a.dbus_free_fn(var_sig);
    return ok;
  }
  std::uint64_t val = 0;
  a.iter_get_basic(in, &val);
  return a.iter_append_basic(out, t, &val) != 0;
}

bool dbus_append_prop_variant_string(LibDbusApi& a, DbusIterBuf* props_arr,
                                     const char* key, const char* val) {
  DbusIterBuf ent{}, var{};
  if (!a.iter_open_container(props_arr, 'e', nullptr, &ent)) return false;
  bool ok = a.iter_append_basic(&ent, 's', &key) &&
            a.iter_open_container(&ent, 'v', "s", &var) &&
            a.iter_append_basic(&var, 's', &val) &&
            a.iter_close_container(&ent, &var);
  if (!a.iter_close_container(props_arr, &ent)) ok = false;
  return ok;
}

bool dbus_append_prop_variant_bool(LibDbusApi& a, DbusIterBuf* props_arr,
                                   const char* key, std::uint32_t val) {
  DbusIterBuf ent{}, var{};
  if (!a.iter_open_container(props_arr, 'e', nullptr, &ent)) return false;
  bool ok = a.iter_append_basic(&ent, 's', &key) &&
            a.iter_open_container(&ent, 'v', "b", &var) &&
            a.iter_append_basic(&var, 'b', &val) &&
            a.iter_close_container(&ent, &var);
  if (!a.iter_close_container(props_arr, &ent)) ok = false;
  return ok;
}

bool dbus_append_prop_variant_u64(LibDbusApi& a, DbusIterBuf* props_arr,
                                  const char* key, std::uint64_t val) {
  DbusIterBuf ent{}, var{};
  if (!a.iter_open_container(props_arr, 'e', nullptr, &ent)) return false;
  bool ok = a.iter_append_basic(&ent, 's', &key) &&
            a.iter_open_container(&ent, 'v', "t", &var) &&
            a.iter_append_basic(&var, 't', &val) &&
            a.iter_close_container(&ent, &var);
  if (!a.iter_close_container(props_arr, &ent)) ok = false;
  return ok;
}

bool dbus_append_prop_variant_ay(LibDbusApi& a, DbusIterBuf* props_arr,
                                 const char* key, const std::string& bytes_nul) {
  DbusIterBuf ent{}, var{}, arr{};
  if (!a.iter_open_container(props_arr, 'e', nullptr, &ent)) return false;
  const char* ptr = bytes_nul.c_str();
  int len = static_cast<int>(bytes_nul.size() + 1);
  bool ok = a.iter_append_basic(&ent, 's', &key) &&
            a.iter_open_container(&ent, 'v', "ay", &var) &&
            a.iter_open_container(&var, 'a', "y", &arr) &&
            a.iter_append_fixed_array(&arr, 'y', &ptr, len) &&
            a.iter_close_container(&var, &arr) &&
            a.iter_close_container(&ent, &var);
  if (!a.iter_close_container(props_arr, &ent)) ok = false;
  return ok;
}

bool dbus_append_prop_variant_aay(LibDbusApi& a, DbusIterBuf* props_arr,
                                  const char* key, const std::vector<std::string>& items) {
  DbusIterBuf ent{}, var{}, arr{};
  if (!a.iter_open_container(props_arr, 'e', nullptr, &ent)) return false;
  bool ok = a.iter_append_basic(&ent, 's', &key) &&
            a.iter_open_container(&ent, 'v', "aay", &var) &&
            a.iter_open_container(&var, 'a', "ay", &arr);
  for (const auto& s : items) {
    if (!ok) break;
    DbusIterBuf inner{};
    const char* ptr = s.c_str();
    int len = static_cast<int>(s.size() + 1);
    ok = a.iter_open_container(&arr, 'a', "y", &inner) &&
         a.iter_append_fixed_array(&inner, 'y', &ptr, len) &&
         a.iter_close_container(&arr, &inner);
  }
  if (!a.iter_close_container(&var, &arr)) ok = false;
  if (!a.iter_close_container(&ent, &var)) ok = false;
  if (!a.iter_close_container(props_arr, &ent)) ok = false;
  return ok;
}

struct MountDescriptor {
  std::string obj_path;
  std::string sys_path;
  std::string dev_node;
  std::string label;
  std::string uuid;
  std::string mountpoint;
  std::uint32_t dev_major = cratebridge::vfs::kSyntheticDevMajor;
  std::uint32_t dev_minor = 0;
  std::uint64_t dev_number = 0;
  bool is_ro = false;
};

std::string format_synthetic_uuid(std::size_t index) {
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "CB00-%04X", static_cast<unsigned>(index & 0xFFFFu));
  return buf;
}

std::vector<MountDescriptor> query_daemon_mounts() {
  std::vector<MountDescriptor> out;
  nlohmann::json resp;
  int err = 0;
  if (daemon_rpc({{"op", "list"}, {"path", ""}}, resp, err, 1500) &&
      resp.contains("entries") && resp["entries"].is_array()) {
    std::string root = normalized_vfs_root();
    for (const auto& item : resp["entries"]) {
      if (!item.is_object()) continue;
      std::string folder = item.value("name", std::string{});
      // Expose Favorites as a read-only edisksd row (ReadOnly=1, unique non-zero minor).
      if (!cratebridge::vfs::should_expose_as_edisksd_drive(folder)) continue;
      std::string label = item.value("label", std::string{});
      std::string share = item.value("share", std::string{});
      std::string subpath = item.value("subpath", std::string{});
      std::string display_label = cratebridge::vfs::format_display_label(label, share, subpath);
      if (display_label.empty()) display_label = folder;
      const std::uint32_t dmin = minor_for_mount_folder(folder);
      const std::uint64_t dnum = cratebridge::vfs::encode_linux_dev_t(
          cratebridge::vfs::kSyntheticDevMajor, dmin);
      std::string idx_str = std::to_string(dmin);
      MountDescriptor md;
      md.obj_path = std::string(cratebridge::vfs::kSyntheticDriveObjectPrefix) + "_" + idx_str;
      md.sys_path = std::string(cratebridge::vfs::kSyntheticDriveSysPath) + "_" + idx_str;
      md.dev_node = std::string(cratebridge::vfs::kSyntheticDriveDevNode) + "_" + idx_str;
      md.label = display_label;
      md.uuid = format_synthetic_uuid(dmin);
      md.mountpoint = join_rel(root, folder);
      md.dev_major = cratebridge::vfs::kSyntheticDevMajor;
      md.dev_minor = dmin;
      md.dev_number = dnum;
      // Advertise Favorites as RW so MPC enables saves inside favorited folders;
      // Favorites/ root & #<Tag> virtual paths still stay EROFS in daemon.
      md.is_ro = false;
      out.push_back(std::move(md));
    }
  }
  if (out.empty()) {
    MountDescriptor fallback;
    fallback.obj_path = cratebridge::vfs::kSyntheticDriveObjectPath;
    fallback.sys_path = cratebridge::vfs::kSyntheticDriveSysPath;
    fallback.dev_node = cratebridge::vfs::kSyntheticDriveDevNode;
    fallback.label = cratebridge::vfs::kSyntheticDriveLabel;
    fallback.uuid = cratebridge::vfs::kSyntheticDriveUuid;
    fallback.mountpoint = normalized_vfs_root();
    fallback.dev_major = cratebridge::vfs::kSyntheticDevMajor;
    fallback.dev_minor = 0u;
    fallback.dev_number = cratebridge::vfs::encode_linux_dev_t(
        cratebridge::vfs::kSyntheticDevMajor, 0u);
    out.push_back(std::move(fallback));
  }
  return out;
}

bool dbus_append_synthetic_object(LibDbusApi& a, DbusIterBuf* root_arr,
                                  const MountDescriptor& md) {
  const char* obj_path = md.obj_path.c_str();
  DbusIterBuf obj_ent{}, ifaces_arr{};
  if (!a.iter_open_container(root_arr, 'e', nullptr, &obj_ent)) return false;
  if (!a.iter_append_basic(&obj_ent, 'o', &obj_path)) {
    a.iter_close_container(root_arr, &obj_ent);
    return false;
  }
  if (!a.iter_open_container(&obj_ent, 'a', "{sa{sv}}", &ifaces_arr)) {
    a.iter_close_container(root_arr, &obj_ent);
    return false;
  }

  // 1. org.freedesktop.DBus.Properties (empty dict)
  {
    const char* iface = cratebridge::vfs::kEdisksdPropertiesIface;
    DbusIterBuf ie{}, props{};
    if (!a.iter_open_container(&ifaces_arr, 'e', nullptr, &ie) ||
        !a.iter_append_basic(&ie, 's', &iface) ||
        !a.iter_open_container(&ie, 'a', "{sv}", &props) ||
        !a.iter_close_container(&ie, &props) ||
        !a.iter_close_container(&ifaces_arr, &ie)) {
      return false;
    }
  }

  // 2. io.github.inmusicdev.edisksd.Block
  {
    const char* iface = cratebridge::vfs::kEdisksdBlockIface;
    DbusIterBuf ie{}, props{};
    if (!a.iter_open_container(&ifaces_arr, 'e', nullptr, &ie) ||
        !a.iter_append_basic(&ie, 's', &iface) ||
        !a.iter_open_container(&ie, 'a', "{sv}", &props)) {
      return false;
    }
    const std::uint32_t ro_flag = (md.is_ro || !allow_save_enabled()) ? 1u : 0u;
    bool ok = dbus_append_prop_variant_ay(a, &props, "SysPath", md.sys_path) &&
              dbus_append_prop_variant_ay(a, &props, "Device", md.dev_node) &&
              dbus_append_prop_variant_aay(a, &props, "DeviceLinks", {}) &&
              dbus_append_prop_variant_u64(a, &props, "DeviceNumber", md.dev_number) &&
              dbus_append_prop_variant_bool(a, &props, "HintIgnore", 0) &&
              dbus_append_prop_variant_string(a, &props, "Media", "") &&
              dbus_append_prop_variant_bool(a, &props, "ReadOnly", ro_flag) &&
              dbus_append_prop_variant_bool(a, &props, "Removable", 1) &&
              dbus_append_prop_variant_u64(a, &props, "Size", 107374182400ULL) &&
              dbus_append_prop_variant_string(a, &props, "ConnectionBus", "usb");
    if (!a.iter_close_container(&ie, &props)) ok = false;
    if (!a.iter_close_container(&ifaces_arr, &ie)) ok = false;
    if (!ok) return false;
  }

  // 3. io.github.inmusicdev.edisksd.Filesystem
  {
    const char* iface = cratebridge::vfs::kEdisksdFsIface;
    DbusIterBuf ie{}, props{};
    if (!a.iter_open_container(&ifaces_arr, 'e', nullptr, &ie) ||
        !a.iter_append_basic(&ie, 's', &iface) ||
        !a.iter_open_container(&ie, 'a', "{sv}", &props)) {
      return false;
    }
    bool ok = dbus_append_prop_variant_string(a, &props, "Type",
                                              cratebridge::vfs::kSyntheticDriveFsType) &&
              dbus_append_prop_variant_string(a, &props, "Label", md.label.c_str()) &&
              dbus_append_prop_variant_string(a, &props, "UUID", md.uuid.c_str()) &&
              dbus_append_prop_variant_aay(a, &props, "Mountpoints", {md.mountpoint});
    if (!a.iter_close_container(&ie, &props)) ok = false;
    if (!a.iter_close_container(&ifaces_arr, &ie)) ok = false;
    if (!ok) return false;
  }

  const int ro_log = (md.is_ro || !allow_save_enabled()) ? 1 : 0;
  vfs_log("edisksd_obj lib=libdbus-1 mp=" + md.mountpoint +
          " dev=" + std::to_string(md.dev_major) + ":" + std::to_string(md.dev_minor) +
          " dev_num=" + std::to_string(md.dev_number) +
          " bus=usb ro=" + std::to_string(ro_log) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  bool ok = a.iter_close_container(&obj_ent, &ifaces_arr) != 0;
  if (!a.iter_close_container(root_arr, &obj_ent)) ok = false;
  return ok;
}

void* dbus_rewrite_managed_objects_reply(void* req_msg, void* orig_reply) {
  auto& a = dbus_api();
  if (!a.loaded || !orig_reply) return orig_reply;
  if (a.msg_get_type && a.msg_get_type(orig_reply) != 2 /* METHOD_RETURN */) {
    return orig_reply;
  }
  DbusIterBuf in_root{};
  if (!a.iter_init(orig_reply, &in_root) || a.iter_get_arg_type(&in_root) != 'a') {
    return orig_reply;
  }

  void* out_msg = nullptr;
  if (req_msg && a.msg_new_method_return) {
    out_msg = a.msg_new_method_return(req_msg);
  } else if (a.msg_new && a.msg_set_reply_serial && a.msg_get_reply_serial) {
    out_msg = a.msg_new(2 /* METHOD_RETURN */);
    if (out_msg) {
      a.msg_set_reply_serial(out_msg, a.msg_get_reply_serial(orig_reply));
      if (a.msg_set_sender && a.msg_get_sender) {
        const char* s = a.msg_get_sender(orig_reply);
        if (s) a.msg_set_sender(out_msg, s);
      }
      if (a.msg_set_dest && a.msg_get_dest) {
        const char* d = a.msg_get_dest(orig_reply);
        if (d) a.msg_set_dest(out_msg, d);
      }
    }
  }
  if (!out_msg) return orig_reply;

  DbusIterBuf out_root{}, out_arr{}, in_arr{};
  a.iter_init_append(out_msg, &out_root);
  if (!a.iter_open_container(&out_root, 'a', "{oa{sa{sv}}}", &out_arr)) {
    a.msg_unref(out_msg);
    return orig_reply;
  }

  std::unordered_set<std::string> existing_paths;
  a.iter_recurse(&in_root, &in_arr);
  while (a.iter_get_arg_type(&in_arr) != 0) {
    if (a.iter_get_arg_type(&in_arr) == 'e') {
      DbusIterBuf entry_peek{};
      a.iter_recurse(&in_arr, &entry_peek);
      if (a.iter_get_arg_type(&entry_peek) == 'o') {
        const char* p = nullptr;
        a.iter_get_basic(&entry_peek, &p);
        if (p) existing_paths.emplace(p);
      }
    }
    if (!dbus_copy_value(a, &in_arr, &out_arr)) {
      a.iter_close_container(&out_root, &out_arr);
      a.msg_unref(out_msg);
      return orig_reply;
    }
    a.iter_next(&in_arr);
  }

  auto mounts = query_daemon_mounts();
  for (const auto& md : mounts) {
    if (existing_paths.count(md.obj_path) > 0) continue;
    if (!dbus_append_synthetic_object(a, &out_arr, md)) {
      a.iter_close_container(&out_root, &out_arr);
      a.msg_unref(out_msg);
      return orig_reply;
    }
  }
  if (!a.iter_close_container(&out_root, &out_arr)) {
    a.msg_unref(out_msg);
    return orig_reply;
  }

  a.msg_unref(orig_reply);
  return out_msg;
}

// ---- sd-bus (libsystemd.so.0) dynamic bindings ----
struct SdBusApi {
  bool loaded = false;
  void* lib = nullptr;
  int (*call)(void*, void*, std::uint64_t, void*, void**) = nullptr;
  int (*call_methodv)(void*, const char*, const char*, const char*, const char*,
                      void*, void**, const char*, va_list) = nullptr;
  const char* (*msg_get_dest)(void*) = nullptr;
  const char* (*msg_get_path)(void*) = nullptr;
  const char* (*msg_get_iface)(void*) = nullptr;
  const char* (*msg_get_member)(void*) = nullptr;
  int (*msg_new_method_call)(void*, void**, const char*, const char*, const char*, const char*) = nullptr;
  int (*msg_new_method_return)(void*, void**) = nullptr;
  int (*msg_open_container)(void*, char, const char*) = nullptr;
  int (*msg_close_container)(void*) = nullptr;
  int (*msg_enter_container)(void*, char, const char*) = nullptr;
  int (*msg_exit_container)(void*) = nullptr;
  int (*msg_copy)(void*, void*, int) = nullptr;
  int (*msg_rewind)(void*, int) = nullptr;
  int (*msg_seal)(void*, std::uint64_t, std::uint64_t) = nullptr;
  int (*msg_append_basic)(void*, char, const void*) = nullptr;
  int (*msg_append_array)(void*, char, const void*, std::size_t) = nullptr;
  int (*msg_peek_type)(void*, char*, const char**) = nullptr;
  void* (*msg_unref)(void*) = nullptr;
  int (*error_set)(void*, const char*, const char*) = nullptr;
};

SdBusApi& sdbus_api() {
  static SdBusApi api = []() {
    SdBusApi a;
    a.lib = ::dlopen("libsystemd.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!a.lib) a.lib = ::dlopen("libsystemd.so.0", RTLD_LAZY);
    load_sym(a.lib, "sd_bus_call", a.call, true);
    load_sym(a.lib, "sd_bus_call_methodv", a.call_methodv, true);
    load_sym(a.lib, "sd_bus_message_get_destination", a.msg_get_dest);
    load_sym(a.lib, "sd_bus_message_get_path", a.msg_get_path);
    load_sym(a.lib, "sd_bus_message_get_interface", a.msg_get_iface);
    load_sym(a.lib, "sd_bus_message_get_member", a.msg_get_member);
    load_sym(a.lib, "sd_bus_message_new_method_call", a.msg_new_method_call);
    load_sym(a.lib, "sd_bus_message_new_method_return", a.msg_new_method_return);
    load_sym(a.lib, "sd_bus_message_open_container", a.msg_open_container);
    load_sym(a.lib, "sd_bus_message_close_container", a.msg_close_container);
    load_sym(a.lib, "sd_bus_message_enter_container", a.msg_enter_container);
    load_sym(a.lib, "sd_bus_message_exit_container", a.msg_exit_container);
    load_sym(a.lib, "sd_bus_message_copy", a.msg_copy);
    load_sym(a.lib, "sd_bus_message_rewind", a.msg_rewind);
    load_sym(a.lib, "sd_bus_message_seal", a.msg_seal);
    load_sym(a.lib, "sd_bus_message_append_basic", a.msg_append_basic);
    load_sym(a.lib, "sd_bus_message_append_array", a.msg_append_array);
    load_sym(a.lib, "sd_bus_message_peek_type", a.msg_peek_type);
    load_sym(a.lib, "sd_bus_message_unref", a.msg_unref);
    load_sym(a.lib, "sd_bus_error_set", a.error_set);
    a.loaded = (a.msg_new_method_return && a.msg_open_container && a.msg_close_container &&
                a.msg_enter_container && a.msg_exit_container && a.msg_copy &&
                a.msg_rewind && a.msg_seal && a.msg_append_basic && a.msg_append_array &&
                a.msg_peek_type && a.msg_unref);
    return a;
  }();
  return api;
}

bool sdbus_append_prop_s(SdBusApi& a, void* m, const char* k, const char* v) {
  return a.msg_open_container(m, 'e', "sv") >= 0 &&
         a.msg_append_basic(m, 's', k) >= 0 &&
         a.msg_open_container(m, 'v', "s") >= 0 &&
         a.msg_append_basic(m, 's', v) >= 0 &&
         a.msg_close_container(m) >= 0 &&
         a.msg_close_container(m) >= 0;
}

bool sdbus_append_prop_b(SdBusApi& a, void* m, const char* k, int v) {
  return a.msg_open_container(m, 'e', "sv") >= 0 &&
         a.msg_append_basic(m, 's', k) >= 0 &&
         a.msg_open_container(m, 'v', "b") >= 0 &&
         a.msg_append_basic(m, 'b', &v) >= 0 &&
         a.msg_close_container(m) >= 0 &&
         a.msg_close_container(m) >= 0;
}

bool sdbus_append_prop_t(SdBusApi& a, void* m, const char* k, std::uint64_t v) {
  return a.msg_open_container(m, 'e', "sv") >= 0 &&
         a.msg_append_basic(m, 's', k) >= 0 &&
         a.msg_open_container(m, 'v', "t") >= 0 &&
         a.msg_append_basic(m, 't', &v) >= 0 &&
         a.msg_close_container(m) >= 0 &&
         a.msg_close_container(m) >= 0;
}

bool sdbus_append_prop_ay(SdBusApi& a, void* m, const char* k, const std::string& s) {
  return a.msg_open_container(m, 'e', "sv") >= 0 &&
         a.msg_append_basic(m, 's', k) >= 0 &&
         a.msg_open_container(m, 'v', "ay") >= 0 &&
         a.msg_append_array(m, 'y', s.c_str(), s.size() + 1) >= 0 &&
         a.msg_close_container(m) >= 0 &&
         a.msg_close_container(m) >= 0;
}

bool sdbus_append_prop_aay(SdBusApi& a, void* m, const char* k,
                           const std::vector<std::string>& items) {
  if (a.msg_open_container(m, 'e', "sv") < 0 ||
      a.msg_append_basic(m, 's', k) < 0 ||
      a.msg_open_container(m, 'v', "aay") < 0 ||
      a.msg_open_container(m, 'a', "ay") < 0) {
    return false;
  }
  for (const auto& s : items) {
    if (a.msg_append_array(m, 'y', s.c_str(), s.size() + 1) < 0) return false;
  }
  return a.msg_close_container(m) >= 0 &&
         a.msg_close_container(m) >= 0 &&
         a.msg_close_container(m) >= 0;
}

bool sdbus_append_synthetic_object(SdBusApi& a, void* dst, const MountDescriptor& md) {
  if (a.msg_open_container(dst, 'e', "oa{sa{sv}}") < 0 ||
      a.msg_append_basic(dst, 'o', md.obj_path.c_str()) < 0 ||
      a.msg_open_container(dst, 'a', "{sa{sv}}") < 0) {
    return false;
  }
  // Properties (empty)
  if (a.msg_open_container(dst, 'e', "sa{sv}") < 0 ||
      a.msg_append_basic(dst, 's', cratebridge::vfs::kEdisksdPropertiesIface) < 0 ||
      a.msg_open_container(dst, 'a', "{sv}") < 0 ||
      a.msg_close_container(dst) < 0 ||
      a.msg_close_container(dst) < 0) {
    return false;
  }
  // Block
  const int ro_flag = (md.is_ro || !allow_save_enabled()) ? 1 : 0;
  if (a.msg_open_container(dst, 'e', "sa{sv}") < 0 ||
      a.msg_append_basic(dst, 's', cratebridge::vfs::kEdisksdBlockIface) < 0 ||
      a.msg_open_container(dst, 'a', "{sv}") < 0 ||
      !sdbus_append_prop_ay(a, dst, "SysPath", md.sys_path) ||
      !sdbus_append_prop_ay(a, dst, "Device", md.dev_node) ||
      !sdbus_append_prop_aay(a, dst, "DeviceLinks", {}) ||
      !sdbus_append_prop_t(a, dst, "DeviceNumber", md.dev_number) ||
      !sdbus_append_prop_b(a, dst, "HintIgnore", 0) ||
      !sdbus_append_prop_s(a, dst, "Media", "") ||
      !sdbus_append_prop_b(a, dst, "ReadOnly", ro_flag) ||
      !sdbus_append_prop_b(a, dst, "Removable", 1) ||
      !sdbus_append_prop_t(a, dst, "Size", 107374182400ULL) ||
      !sdbus_append_prop_s(a, dst, "ConnectionBus", "usb") ||
      a.msg_close_container(dst) < 0 ||
      a.msg_close_container(dst) < 0) {
    return false;
  }
  // Filesystem
  if (a.msg_open_container(dst, 'e', "sa{sv}") < 0 ||
      a.msg_append_basic(dst, 's', cratebridge::vfs::kEdisksdFsIface) < 0 ||
      a.msg_open_container(dst, 'a', "{sv}") < 0 ||
      !sdbus_append_prop_s(a, dst, "Type", cratebridge::vfs::kSyntheticDriveFsType) ||
      !sdbus_append_prop_s(a, dst, "Label", md.label.c_str()) ||
      !sdbus_append_prop_s(a, dst, "UUID", md.uuid.c_str()) ||
      !sdbus_append_prop_aay(a, dst, "Mountpoints", {md.mountpoint}) ||
      a.msg_close_container(dst) < 0 ||
      a.msg_close_container(dst) < 0) {
    return false;
  }
  vfs_log("edisksd_obj lib=sd-bus mp=" + md.mountpoint +
          " dev=" + std::to_string(md.dev_major) + ":" + std::to_string(md.dev_minor) +
          " dev_num=" + std::to_string(md.dev_number) +
          " bus=usb ro=" + std::to_string(ro_flag) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return a.msg_close_container(dst) >= 0 && a.msg_close_container(dst) >= 0;
}

bool sdbus_rewrite_managed_objects_reply(void* req_msg, void** reply_io) {
  auto& a = sdbus_api();
  if (!a.loaded || !reply_io || !*reply_io) return false;
  void* orig = *reply_io;
  if (a.msg_rewind(orig, 1) < 0) return false;
  if (a.msg_enter_container(orig, 'a', "{oa{sa{sv}}}") < 0) return false;

  void* dst = nullptr;
  if (a.msg_new_method_return(req_msg, &dst) < 0 || !dst) return false;
  if (a.msg_open_container(dst, 'a', "{oa{sa{sv}}}") < 0) {
    a.msg_unref(dst);
    return false;
  }
  while (true) {
    char type = 0;
    const char* contents = nullptr;
    int prc = a.msg_peek_type(orig, &type, &contents);
    if (prc <= 0) break;
    if (a.msg_copy(dst, orig, 0) < 0) {
      a.msg_unref(dst);
      return false;
    }
  }
  a.msg_exit_container(orig);
  auto mounts = query_daemon_mounts();
  for (const auto& md : mounts) {
    if (!sdbus_append_synthetic_object(a, dst, md)) {
      a.msg_unref(dst);
      return false;
    }
  }
  if (a.msg_close_container(dst) < 0 ||
      a.msg_seal(dst, 1, 0) < 0 ||
      a.msg_rewind(dst, 1) < 0) {
    a.msg_unref(dst);
    return false;
  }
  a.msg_unref(orig);
  *reply_io = dst;
  return true;
}

}  // namespace dbus_hook

// ---- Synthetic /proc/mounts & getmntent helpers ----
struct SyntheticMntEnt {
  std::string fsname;
  std::string dir;
  std::string type;
  std::string opts;
  std::uint32_t dev_major = cratebridge::vfs::kSyntheticDevMajor;
  std::uint32_t dev_minor = 0;
  bool is_rw = false;
};

struct SyntheticMntState {
  std::vector<SyntheticMntEnt> extras;
  std::size_t index = 0;
  struct mntent cur{};
};

std::mutex g_mntent_mutex;
std::unordered_map<FILE*, SyntheticMntState> g_mntent_files;
std::atomic<std::uint64_t> g_mounts_seq{0};

std::vector<SyntheticMntEnt> build_synthetic_mnt_entries() {
  std::vector<SyntheticMntEnt> out;
  auto mounts = dbus_hook::query_daemon_mounts();
  const std::string rw_opts =
      "rw,nosuid,nodev,noexec,relatime,nosymfollow,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro";
  const std::string ro_opts =
      "ro,nosuid,nodev,noexec,relatime,nosymfollow,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro";
  const bool allow_save = allow_save_enabled();
  out.reserve(mounts.size());
  for (const auto& md : mounts) {
    const bool is_rw = allow_save && !md.is_ro;
    out.push_back(SyntheticMntEnt{
        md.dev_node,
        md.mountpoint,
        cratebridge::vfs::kSyntheticDriveFsType,
        is_rw ? rw_opts : ro_opts,
        md.dev_major,
        md.dev_minor,
        is_rw,
    });
  }
  return out;
}

int open_synthetic_mounts_fd(const char* orig_path, int flags, bool is_mountinfo) {
  OpenFn ro = real_open();
  CloseFn rc = real_close();
  UnlinkFn ru = real_unlink();
  if (!ro) return -1;

  int real_fd = ro(orig_path, O_RDONLY | O_CLOEXEC);
  if (real_fd < 0) return -1;

  std::string content;
  char buf[4096];
  while (true) {
    ssize_t r = ::read(real_fd, buf, sizeof(buf));
    if (r <= 0) break;
    content.append(buf, static_cast<std::size_t>(r));
  }
  if (rc) rc(real_fd); else ::close(real_fd);
  if (!content.empty() && content.back() != '\n') content.push_back('\n');

  auto extras = build_synthetic_mnt_entries();
  for (const auto& e : extras) {
    if (content.find(" " + e.dir + " ") != std::string::npos) continue;
    if (is_mountinfo) {
      const int mount_id = cratebridge::vfs::kSyntheticMountIdBase + static_cast<int>(e.dev_minor);
      content += cratebridge::vfs::format_mountinfo_entry(
          mount_id, 1, e.dev_major, e.dev_minor, e.fsname, e.dir, e.is_rw);
    } else {
      content += cratebridge::vfs::format_mtab_entry(e.fsname, e.dir, e.is_rw);
    }
  }

  int fd = -1;
#if defined(SYS_memfd_create)
  fd = static_cast<int>(::syscall(SYS_memfd_create, is_mountinfo ? "cb_mountinfo" : "cb_mounts", 0));
#endif
  if (fd < 0) {
    std::uint64_t seq = ++g_mounts_seq;
    std::string tmp = "/tmp/cratebridge-mounts-" + std::to_string(static_cast<long>(::getpid())) +
                      "-" + std::to_string(seq) + ".tmp";
    fd = ro(tmp.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
      if (ru) ru(tmp.c_str()); else ::unlink(tmp.c_str());
    }
  }
  if (fd < 0) return -1;

  std::size_t written = 0;
  while (written < content.size()) {
    ssize_t w = ::write(fd, content.data() + written, content.size() - written);
    if (w <= 0) break;
    written += static_cast<std::size_t>(w);
  }
  ::lseek(fd, 0, SEEK_SET);
  if (flags & O_CLOEXEC) {
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  }
  vfs_log(std::string("hook=open_synthetic_mounts path=") + (orig_path ? orig_path : "") +
          " mountinfo=" + (is_mountinfo ? "1" : "0") +
          " extras=" + std::to_string(extras.size()) +
          " rc=" + std::to_string(fd));
  return fd;
}

FILE* open_synthetic_mounts_fp(const char* orig_path, const char* mode, bool is_mountinfo) {
  int fd = open_synthetic_mounts_fd(orig_path, O_RDONLY | O_CLOEXEC, is_mountinfo);
  if (fd < 0) return nullptr;
  FILE* fp = ::fdopen(fd, (mode && mode[0] != '\0') ? mode : "r");
  if (!fp) {
    CloseFn rc = real_close();
    if (rc) rc(fd); else ::close(fd);
    return nullptr;
  }
  return fp;
}

bool lookup_tracked_fd_stat(int fd, std::string& out_rel, bool& out_is_dir) {
  if (fd < 0) return false;
  if (lookup_dirfd(fd, out_rel)) {
    out_is_dir = true;
    return true;
  }
  std::lock_guard<std::mutex> lock(g_write_mutex);
  auto it = g_write_fds.find(fd);
  if (it != g_write_fds.end()) {
    out_rel = it->second.rel_path;
    out_is_dir = false;
    return true;
  }
  return false;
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

int open_two_impl(const char* pathname, int flags, bool use_open64, const char* hook_name) {
  Open2Fn ro2 = use_open64 ? real_open64_2() : real_open_2();
  OpenFn ro = use_open64 ? real_open64() : real_open();
  if (!ro2 && !ro) { errno = EIO; return -1; }
  auto call_real = [&](const char* p, int f) -> int {
    return ro2 ? ro2(p, f) : ro(p, f);
  };
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return call_real(pathname, flags);
  }
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_open_flags(flags)) {
    HookGuard guard;
    int sfd = open_synthetic_mounts_fd(pathname, flags, is_minfo);
    if (sfd >= 0) return sfd;
    return call_real(pathname, flags);
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return call_real(pathname, flags);
  }
  HookGuard guard;
  return open_virtual_path(pathname, flags, 0, hook_name, use_open64);
}

char* realpath_virtual(const char* path, char* resolved_path,
                       bool check_len, size_t resolvedlen,
                       const char* hook_name) {
  auto rel = cratebridge::vfs::strip_vfs_prefix(path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  StatInfo info;
  int err = EIO;
  if (!cached_stat(rel.value, info, err)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + path +
            " rc=null errno=" + std::to_string(err));
    errno = err;
    return nullptr;
  }
  std::string canon = build_full_vfs_path(rel.value);
  if (canon.size() >= PATH_MAX ||
      (check_len && resolved_path && resolvedlen < canon.size() + 1)) {
    errno = ENAMETOOLONG;
    return nullptr;
  }
  char* dst = resolved_path;
  if (!dst) {
    dst = static_cast<char*>(std::malloc(canon.size() + 1));
    if (!dst) { errno = ENOMEM; return nullptr; }
  }
  std::memcpy(dst, canon.c_str(), canon.size() + 1);
  vfs_log(std::string("hook=") + hook_name + " path=" + path + " canon=" + canon + " rc=ok errno=0");
  return dst;
}

DIR* open_vfs_parent_dir(const char* name, OpendirFn ro) {
  DIR* real_dir = ro(name);
  if (!real_dir) return nullptr;
  auto* sd = new SyntheticDir();
  sd->norm_rel = "";
  if (OpenFn real_o = real_open()) {
    sd->fd = real_o(name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (sd->fd >= 0) register_parent_dirfd(sd->fd);
  }
  const std::string base = cratebridge::vfs::vfs_root_basename(vfs_root());
  bool saw_vfs_root = false;
  auto push_parent_entry = [&](const char* d_name, unsigned char d_type, ino64_t d_ino) {
    std::string ename = d_name ? d_name : "";
    if (!base.empty() && ename == base) {
      saw_vfs_root = true;
      sd->entries.push_back({ename, true, DT_DIR, compute_virtual_ino("")});
    } else {
      sd->entries.push_back({ename, d_type == DT_DIR, d_type, d_ino});
    }
  };
  Readdir64Fn rr64 = real_readdir64();
  if (rr64) {
    while (struct dirent64* ent = rr64(real_dir)) {
      push_parent_entry(ent->d_name, ent->d_type, ent->d_ino);
    }
  } else if (ReaddirFn rr = real_readdir()) {
    while (struct dirent* ent = rr(real_dir)) {
      push_parent_entry(ent->d_name, ent->d_type, static_cast<ino64_t>(ent->d_ino));
    }
  }
  ClosedirFn rcd = real_closedir();
  if (rcd) rcd(real_dir); else ::closedir(real_dir);
  if (!base.empty() && !saw_vfs_root) {
    sd->entries.push_back({base, true, DT_DIR, compute_virtual_ino("")});
  }
  DIR* handle = reinterpret_cast<DIR*>(sd);
  {
    std::lock_guard<std::mutex> lock(g_dirs_mutex);
    g_dirs[handle] = sd;
  }
  vfs_log(std::string("diag=opendir path=") + name +
          " injected=" + base +
          " added=" + (saw_vfs_root ? "0" : "1") +
          " entries=" + std::to_string(sd->entries.size()) +
          " fd=" + std::to_string(sd->fd));
  return handle;
}

}  // namespace

extern "C" {
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

int close(int fd) {
  CloseFn rc = real_close();
  if (!rc) { errno = EIO; return -1; }
  if (!g_in_hook && fd >= 0) {
    unregister_dirfd(fd);
    WriteFdInfo winfo;
    bool is_write = false;
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      auto it = g_write_fds.find(fd);
      if (it != g_write_fds.end()) {
        winfo = std::move(it->second);
        g_write_fds.erase(it);
        is_write = true;
      }
    }
    if (is_write) {
      HookGuard guard;
      int crc = rc(fd);
      int uerr = 0;
      finish_write_entry(winfo, uerr);
      if (uerr != 0) {
        errno = uerr;
        return -1;
      }
      return crc;
    }
  }
  return rc(fd);
}

int fclose(FILE* stream) {
  FcloseFn rfc = real_fclose();
  if (!rfc) { errno = EIO; return EOF; }
  if (!g_in_hook && stream) {
    {
      std::lock_guard<std::mutex> lock(g_mntent_mutex);
      g_mntent_files.erase(stream);
    }
    WriteFdInfo winfo;
    bool is_write = false;
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      auto it = g_write_fps.find(stream);
      if (it != g_write_fps.end()) {
        winfo = std::move(it->second);
        g_write_fps.erase(it);
        is_write = true;
      }
    }
    if (is_write) {
      HookGuard guard;
      std::fflush(stream);
      int crc = rfc(stream);
      int uerr = 0;
      finish_write_entry(winfo, uerr);
      if (uerr != 0) {
        errno = uerr;
        return EOF;
      }
      return crc;
    }
  }
  return rfc(stream);
}

int fsync(int fd) {
  FsyncFn rfs = real_fsync();
  if (!rfs) { errno = EIO; return -1; }
  int rc = rfs(fd);
  if (rc == 0 && !g_in_hook && fd >= 0) {
    WriteFdInfo winfo;
    bool is_write = false;
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      auto it = g_write_fds.find(fd);
      if (it != g_write_fds.end()) {
        winfo = it->second;
        is_write = true;
      }
    }
    if (is_write && !winfo.is_temp_file) {
      HookGuard guard;
      int uerr = EIO;
      if (!daemon_upload_file(winfo.rel_path, winfo.temp_path, true, false, uerr)) {
        errno = uerr;
        return -1;
      }
    }
  }
  return rc;
}

int fdatasync(int fd) {
  FsyncFn rfs = real_fdatasync();
  if (!rfs) rfs = real_fsync();
  if (!rfs) { errno = EIO; return -1; }
  int rc = rfs(fd);
  if (rc == 0 && !g_in_hook && fd >= 0) {
    WriteFdInfo winfo;
    bool is_write = false;
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      auto it = g_write_fds.find(fd);
      if (it != g_write_fds.end()) {
        winfo = it->second;
        is_write = true;
      }
    }
    if (is_write && !winfo.is_temp_file) {
      HookGuard guard;
      int uerr = EIO;
      if (!daemon_upload_file(winfo.rel_path, winfo.temp_path, true, false, uerr)) {
        errno = uerr;
        return -1;
      }
    }
  }
  return rc;
}

int open(const char* pathname, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = static_cast<mode_t>(va_arg(ap, int)); va_end(ap); }
  OpenFn ro = real_open();
  if (!ro) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process()) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_open_flags(flags)) {
    HookGuard guard;
    int sfd = open_synthetic_mounts_fd(pathname, flags, is_minfo);
    if (sfd >= 0) return sfd;
    return ro(pathname, flags);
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
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_open_flags(flags)) {
    HookGuard guard;
    int sfd = open_synthetic_mounts_fd(pathname, flags, is_minfo);
    if (sfd >= 0) return sfd;
    return ro(pathname, flags);
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return (flags & O_CREAT) ? ro(pathname, flags, mode) : ro(pathname, flags);
  }
  HookGuard guard;
  return open_virtual_path(pathname, flags, mode, "open64", true);
}

int __open_2(const char* pathname, int flags) {
  return open_two_impl(pathname, flags, false, "__open_2");
}

int __open64_2(const char* pathname, int flags) {
  return open_two_impl(pathname, flags, true, "__open64_2");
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
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_open_flags(flags)) {
    HookGuard guard;
    int sfd = open_synthetic_mounts_fd(pathname, flags, is_minfo);
    if (sfd >= 0) return sfd;
    return ro(dirfd, pathname, flags);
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
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_open_flags(flags)) {
    HookGuard guard;
    int sfd = open_synthetic_mounts_fd(pathname, flags, is_minfo);
    if (sfd >= 0) return sfd;
    return ro(dirfd, pathname, flags);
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
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_stdio_mode(mode)) {
    HookGuard guard;
    FILE* sfp = open_synthetic_mounts_fp(pathname, mode, is_minfo);
    if (sfp) return sfp;
    return rf(pathname, mode);
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  if (is_write_stdio_mode(mode)) {
    if (!allow_save_enabled() || cratebridge::vfs::is_favorites_root_write_blocked(rel.value)) {
      vfs_log(std::string("hook=fopen path=") + pathname + " mode=" + (mode ? mode : "") + " rc=null errno=30(EROFS)");
      errno = EROFS;
      return nullptr;
    }
    const bool need_seed = (mode && (std::strchr(mode, 'w') == nullptr));
    const bool excl = (mode && std::strchr(mode, 'x') != nullptr);
    std::string temp_path;
    int err = EIO;
    int fd = create_local_write_file(rel.value, need_seed, excl, temp_path, err);
    if (fd < 0) {
      errno = err;
      return nullptr;
    }
    if (CloseFn rcls = real_close()) rcls(fd); else ::close(fd);
    FILE* fp = rf(temp_path.c_str(), mode);
    if (!fp) {
      if (UnlinkFn ru = real_unlink()) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
      return nullptr;
    }
    bool is_temp = cratebridge::vfs::is_likely_temp_filename(rel.value);
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      g_write_fps[fp] = WriteFdInfo{rel.value, temp_path, is_temp};
    }
    vfs_log(std::string("hook=fopen write_open path=") + pathname + " temp=" + temp_path +
            " is_temp=" + (is_temp ? "1" : "0"));
    return fp;
  }
  std::string local_temp;
  if (lookup_session_temp_path(rel.value, local_temp)) {
    return rf(local_temp.c_str(), mode);
  }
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
  const bool is_mnt = cratebridge::vfs::is_mounts_table_path(pathname);
  const bool is_minfo = cratebridge::vfs::is_mountinfo_path(pathname);
  if ((is_mnt || is_minfo) && !is_write_stdio_mode(mode)) {
    HookGuard guard;
    FILE* sfp = open_synthetic_mounts_fp(pathname, mode, is_minfo);
    if (sfp) return sfp;
    return rf(pathname, mode);
  }
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  if (is_write_stdio_mode(mode)) {
    if (!allow_save_enabled() || cratebridge::vfs::is_favorites_root_write_blocked(rel.value)) {
      vfs_log(std::string("hook=fopen64 path=") + pathname + " mode=" + (mode ? mode : "") + " rc=null errno=30(EROFS)");
      errno = EROFS;
      return nullptr;
    }
    const bool need_seed = (mode && (std::strchr(mode, 'w') == nullptr));
    const bool excl = (mode && std::strchr(mode, 'x') != nullptr);
    std::string temp_path;
    int err = EIO;
    int fd = create_local_write_file(rel.value, need_seed, excl, temp_path, err);
    if (fd < 0) {
      errno = err;
      return nullptr;
    }
    if (CloseFn rcls = real_close()) rcls(fd); else ::close(fd);
    FILE* fp = rf(temp_path.c_str(), mode);
    if (!fp) {
      if (UnlinkFn ru = real_unlink()) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
      return nullptr;
    }
    bool is_temp = cratebridge::vfs::is_likely_temp_filename(rel.value);
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      g_write_fps[fp] = WriteFdInfo{rel.value, temp_path, is_temp};
    }
    vfs_log(std::string("hook=fopen64 write_open path=") + pathname + " temp=" + temp_path +
            " is_temp=" + (is_temp ? "1" : "0"));
    return fp;
  }
  std::string local_temp;
  if (lookup_session_temp_path(rel.value, local_temp)) {
    return rf(local_temp.c_str(), mode);
  }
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
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode, stream);
  }
  HookGuard guard;
  if (stream) {
    std::lock_guard<std::mutex> lock(g_write_mutex);
    g_write_fps.erase(stream);
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  if (is_write_stdio_mode(mode)) {
    if (!allow_save_enabled()) {
      vfs_log(std::string("hook=freopen path=") + pathname + " rc=null errno=30(EROFS)");
      errno = EROFS;
      return nullptr;
    }
    const bool need_seed = (mode && (std::strchr(mode, 'w') == nullptr));
    const bool excl = (mode && std::strchr(mode, 'x') != nullptr);
    std::string temp_path;
    int err = EIO;
    int fd = create_local_write_file(rel.value, need_seed, excl, temp_path, err);
    if (fd < 0) {
      errno = err;
      return nullptr;
    }
    if (CloseFn rcls = real_close()) rcls(fd); else ::close(fd);
    FILE* fp = rf(temp_path.c_str(), mode, stream);
    if (!fp) {
      if (UnlinkFn ru = real_unlink()) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
      return nullptr;
    }
    bool is_temp = cratebridge::vfs::is_likely_temp_filename(rel.value);
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      g_write_fps[fp] = WriteFdInfo{rel.value, temp_path, is_temp};
    }
    return fp;
  }
  std::string local_temp;
  if (lookup_session_temp_path(rel.value, local_temp)) {
    return rf(local_temp.c_str(), mode, stream);
  }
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
  if (!cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rf(pathname, mode, stream);
  }
  HookGuard guard;
  if (stream) {
    std::lock_guard<std::mutex> lock(g_write_mutex);
    g_write_fps.erase(stream);
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return nullptr; }
  if (is_write_stdio_mode(mode)) {
    if (!allow_save_enabled()) {
      vfs_log(std::string("hook=freopen64 path=") + pathname + " rc=null errno=30(EROFS)");
      errno = EROFS;
      return nullptr;
    }
    const bool need_seed = (mode && (std::strchr(mode, 'w') == nullptr));
    const bool excl = (mode && std::strchr(mode, 'x') != nullptr);
    std::string temp_path;
    int err = EIO;
    int fd = create_local_write_file(rel.value, need_seed, excl, temp_path, err);
    if (fd < 0) {
      errno = err;
      return nullptr;
    }
    if (CloseFn rcls = real_close()) rcls(fd); else ::close(fd);
    FILE* fp = rf(temp_path.c_str(), mode, stream);
    if (!fp) {
      if (UnlinkFn ru = real_unlink()) ru(temp_path.c_str()); else ::unlink(temp_path.c_str());
      return nullptr;
    }
    bool is_temp = cratebridge::vfs::is_likely_temp_filename(rel.value);
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      g_write_fps[fp] = WriteFdInfo{rel.value, temp_path, is_temp};
    }
    return fp;
  }
  std::string local_temp;
  if (lookup_session_temp_path(rel.value, local_temp)) {
    return rf(local_temp.c_str(), mode, stream);
  }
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
    int rc = ra(pathname, mode);
    if (is_media_diag_path(pathname)) {
      int e = (rc == 0) ? 0 : errno;
      vfs_log(std::string("diag=access path=") + pathname +
              " mode=" + std::to_string(mode) +
              " rc=" + std::to_string(rc) + " errno=" + std::to_string(e));
      errno = e;
    }
    return rc;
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

int euidaccess(const char* pathname, int mode) noexcept {
  AccessFn re = real_euidaccess();
  if (!re) re = real_eaccess();
  if (!re) re = real_access();
  if (!re) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    int rc = re(pathname, mode);
    if (is_media_diag_path(pathname)) {
      int e = (rc == 0) ? 0 : errno;
      vfs_log(std::string("diag=euidaccess path=") + pathname +
              " mode=" + std::to_string(mode) +
              " rc=" + std::to_string(rc) + " errno=" + std::to_string(e));
      errno = e;
    }
    return rc;
  }
  HookGuard guard;
  return check_access_virtual(pathname, mode, "euidaccess");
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
  vfs_log(std::string("hook=stat path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
  return 0;
}

int lstat(const char* pathname, struct stat* statbuf) noexcept {
  StatFn rl = real_lstat();
  if (!rl) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    int rc = rl(pathname, statbuf);
    if (is_media_diag_path(pathname)) {
      int e = (rc == 0) ? 0 : errno;
      vfs_log(std::string("diag=lstat path=") + pathname +
              " rc=" + std::to_string(rc) + " errno=" + std::to_string(e) +
              ((rc == 0 && statbuf) ? format_stat_brief(statbuf->st_dev, statbuf->st_mode) : ""));
      errno = e;
    }
    return rc;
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
  vfs_log(std::string("hook=lstat path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
  return 0;
}

int stat64(const char* pathname, struct stat64* statbuf) noexcept {
  Stat64Fn rs = real_stat64();
  if (!rs) { errno = EIO; return -1; }
  if (!pathname || !statbuf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    int rc = rs(pathname, statbuf);
    if (is_media_diag_path(pathname)) {
      int e = (rc == 0) ? 0 : errno;
      vfs_log(std::string("diag=stat64 path=") + pathname +
              " rc=" + std::to_string(rc) + " errno=" + std::to_string(e) +
              ((rc == 0 && statbuf) ? format_stat_brief(statbuf->st_dev, statbuf->st_mode) : ""));
      errno = e;
    }
    return rc;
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
  vfs_log(std::string("hook=stat64 path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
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
  vfs_log(std::string("hook=lstat64 path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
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
  char stx_brief[64]{};
  std::snprintf(stx_brief, sizeof(stx_brief), " st_dev=%u:%u st_mode=0%o",
                static_cast<unsigned>(statxbuf->stx_dev_major),
                static_cast<unsigned>(statxbuf->stx_dev_minor),
                static_cast<unsigned>(statxbuf->stx_mode));
  vfs_log("hook=statx path=" + full_path + " rc=0 errno=0" + stx_brief);
  return 0;
}
#endif

int fstat(int fd, struct stat* statbuf) noexcept {
  FstatFn rf = real_fstat();
  if (!rf) { errno = EIO; return -1; }
  if (!statbuf || g_in_hook || !hooks_enabled_for_process()) {
    return rf(fd, statbuf);
  }
  std::string rel;
  bool is_dir = false;
  if (!lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rf(fd, statbuf);
  }
  HookGuard guard;
  if (is_dir) {
    StatInfo info{true, 0, static_cast<std::int64_t>(std::time(nullptr))};
    fill_stat_buf(statbuf, rel, info);
    vfs_log("hook=fstat fd=" + std::to_string(fd) + " is_dir=1 rc=0");
    return 0;
  }
  int rc = rf(fd, statbuf);
  if (rc == 0) {
    const bool rw = allow_save_enabled();
    statbuf->st_dev = dev_for_rel(rel);
    statbuf->st_ino = static_cast<ino_t>(compute_virtual_ino(rel));
    statbuf->st_mode = S_IFREG | (rw ? 0644 : 0444);
    vfs_log("hook=fstat fd=" + std::to_string(fd) + " is_dir=0 rc=0" +
            format_stat_brief(statbuf->st_dev, statbuf->st_mode));
  }
  return rc;
}

int fstat64(int fd, struct stat64* statbuf) noexcept {
  Fstat64Fn rf = real_fstat64();
  if (!rf) { errno = EIO; return -1; }
  if (!statbuf || g_in_hook || !hooks_enabled_for_process()) {
    return rf(fd, statbuf);
  }
  std::string rel;
  bool is_dir = false;
  if (!lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rf(fd, statbuf);
  }
  HookGuard guard;
  if (is_dir) {
    StatInfo info{true, 0, static_cast<std::int64_t>(std::time(nullptr))};
    fill_stat64_buf(statbuf, rel, info);
    vfs_log("hook=fstat64 fd=" + std::to_string(fd) + " is_dir=1 rc=0" +
            format_stat_brief(statbuf->st_dev, statbuf->st_mode));
    return 0;
  }
  int rc = rf(fd, statbuf);
  if (rc == 0) {
    const bool rw = allow_save_enabled();
    statbuf->st_dev = dev_for_rel(rel);
    statbuf->st_ino = compute_virtual_ino(rel);
    statbuf->st_mode = S_IFREG | (rw ? 0644 : 0444);
    vfs_log("hook=fstat64 fd=" + std::to_string(fd) + " is_dir=0 rc=0" +
            format_stat_brief(statbuf->st_dev, statbuf->st_mode));
  }
  return rc;
}

int __fxstat(int ver, int fd, struct stat* statbuf) noexcept {
  FxstatFn rf = real_fxstat();
  if (!rf) { errno = EIO; return -1; }
  if (!statbuf || g_in_hook || !hooks_enabled_for_process()) {
    return rf(ver, fd, statbuf);
  }
  std::string rel;
  bool is_dir = false;
  if (!lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rf(ver, fd, statbuf);
  }
  HookGuard guard;
  if (is_dir) {
    StatInfo info{true, 0, static_cast<std::int64_t>(std::time(nullptr))};
    fill_stat_buf(statbuf, rel, info);
    return 0;
  }
  int rc = rf(ver, fd, statbuf);
  if (rc == 0) {
    const bool rw = allow_save_enabled();
    statbuf->st_dev = dev_for_rel(rel);
    statbuf->st_ino = static_cast<ino_t>(compute_virtual_ino(rel));
    statbuf->st_mode = S_IFREG | (rw ? 0644 : 0444);
  }
  return rc;
}

int __fxstat64(int ver, int fd, struct stat64* statbuf) noexcept {
  Fxstat64Fn rf = real_fxstat64();
  if (!rf) { errno = EIO; return -1; }
  if (!statbuf || g_in_hook || !hooks_enabled_for_process()) {
    return rf(ver, fd, statbuf);
  }
  std::string rel;
  bool is_dir = false;
  if (!lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rf(ver, fd, statbuf);
  }
  HookGuard guard;
  if (is_dir) {
    StatInfo info{true, 0, static_cast<std::int64_t>(std::time(nullptr))};
    fill_stat64_buf(statbuf, rel, info);
    return 0;
  }
  int rc = rf(ver, fd, statbuf);
  if (rc == 0) {
    const bool rw = allow_save_enabled();
    statbuf->st_dev = dev_for_rel(rel);
    statbuf->st_ino = compute_virtual_ino(rel);
    statbuf->st_mode = S_IFREG | (rw ? 0644 : 0444);
  }
  return rc;
}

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
  vfs_log(std::string("hook=__xstat path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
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
  vfs_log(std::string("hook=__xstat64 path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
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
  vfs_log(std::string("hook=__lxstat path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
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
  vfs_log(std::string("hook=__lxstat64 path=") + pathname + " rc=0 errno=0" +
          format_stat_brief(statbuf->st_dev, statbuf->st_mode));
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
  return realpath_virtual(path, resolved_path, false, 0, "realpath");
}

char* __realpath_chk(const char* path, char* resolved_path, size_t resolvedlen) noexcept {
  RealpathChkFn rrc = real_realpath_chk();
  RealpathFn rr = real_realpath();
  if (!rrc && !rr) { errno = EIO; return nullptr; }
  if (!path || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(path, vfs_root())) {
    return rrc ? rrc(path, resolved_path, resolvedlen) : rr(path, resolved_path);
  }
  HookGuard guard;
  return realpath_virtual(path, resolved_path, true, resolvedlen, "__realpath_chk");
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
  if (!cratebridge::vfs::is_vfs_path(name, vfs_root())) {
    if (cratebridge::vfs::is_vfs_parent_dir_path(name, vfs_root())) {
      HookGuard guard;
      return open_vfs_parent_dir(name, ro);
    }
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

int mkdir(const char* pathname, mode_t mode) noexcept {
  MkdirFn rm = real_mkdir();
  if (!rm) { errno = EIO; return -1; }
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    return rm(pathname, mode);
  }
  HookGuard guard;
  if (!allow_save_enabled()) {
    vfs_log(std::string("hook=mkdir path=") + pathname + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(pathname, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  if (cratebridge::vfs::is_favorites_root_write_blocked(rel.value)) {
    errno = EROFS;
    return -1;
  }
  nlohmann::json resp;
  int err = EIO;
  if (!daemon_rpc({{"op", "mkdir"}, {"path", rel.value}}, resp, err)) {
    vfs_log(std::string("hook=mkdir path=") + pathname + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  meta_cache_put(rel.value, StatInfo{true, 0, static_cast<std::int64_t>(std::time(nullptr))});
  vfs_log(std::string("hook=mkdir path=") + pathname + " rc=0");
  return 0;
}

int mkdirat(int dirfd, const char* pathname, mode_t mode) noexcept {
  MkdiratFn rm = real_mkdirat();
  if (!rm) { errno = EIO; return -1; }
  std::string full_path;
  if (!pathname || g_in_hook || !hooks_enabled_for_process() ||
      !resolve_vfs_path_at(dirfd, pathname, full_path)) {
    return rm(dirfd, pathname, mode);
  }
  HookGuard guard;
  if (!allow_save_enabled()) {
    vfs_log("hook=mkdirat path=" + full_path + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) { errno = EINVAL; return -1; }
  if (cratebridge::vfs::is_favorites_root_write_blocked(rel.value)) {
    errno = EROFS;
    return -1;
  }
  nlohmann::json resp;
  int err = EIO;
  if (!daemon_rpc({{"op", "mkdir"}, {"path", rel.value}}, resp, err)) {
    vfs_log("hook=mkdirat path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  meta_cache_put(rel.value, StatInfo{true, 0, static_cast<std::int64_t>(std::time(nullptr))});
  vfs_log("hook=mkdirat path=" + full_path + " rc=0");
  return 0;
}

int remove_virtual_path(const std::string& full_path, bool is_rmdir, const char* hook_name) {
  if (!allow_save_enabled()) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  auto rel = cratebridge::vfs::strip_vfs_prefix(full_path, vfs_root());
  if (!rel.ok()) {
    errno = EINVAL;
    return -1;
  }
  if (rel.value.empty() || cratebridge::vfs::is_favorites_root_write_blocked(rel.value)) {
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=30(EROFS)");
    errno = EROFS;
    return -1;
  }
  bool dropped_temp = false;
  if (!is_rmdir) {
    SessionTempInfo tinfo;
    {
      std::lock_guard<std::mutex> lock(g_write_mutex);
      auto it = g_session_temps.find(rel.value);
      if (it != g_session_temps.end()) {
        tinfo = std::move(it->second);
        g_session_temps.erase(it);
        dropped_temp = true;
      }
    }
    if (dropped_temp && !tinfo.temp_path.empty()) {
      UnlinkFn ru = real_unlink();
      if (ru) ru(tinfo.temp_path.c_str());
    }
  }
  nlohmann::json resp;
  int err = EIO;
  const char* op_name = is_rmdir ? "rmdir" : "unlink";
  if (!daemon_rpc({{"op", op_name}, {"path", rel.value}}, resp, err)) {
    if (dropped_temp && err == ENOENT) {
      meta_cache_erase(rel.value);
      vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=0 temp_only=1");
      return 0;
    }
    vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=-1 errno=" + std::to_string(err));
    errno = err;
    return -1;
  }
  meta_cache_erase(rel.value);
  vfs_log(std::string("hook=") + hook_name + " path=" + full_path + " rc=0");
  return 0;
}

int unlink(const char* pathname) noexcept {
  UnlinkFn ru = real_unlink();
  if (!ru) { errno = EIO; return -1; }
  if (pathname && !g_in_hook && hooks_enabled_for_process() &&
      cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    HookGuard guard;
    return remove_virtual_path(pathname, false, "unlink");
  }
  return ru(pathname);
}

int unlinkat(int dirfd, const char* pathname, int flags) noexcept {
  UnlinkatFn ru = real_unlinkat();
  if (!ru) { errno = EIO; return -1; }
  std::string full_path;
  if (pathname && !g_in_hook && hooks_enabled_for_process() &&
      resolve_vfs_path_at(dirfd, pathname, full_path)) {
    HookGuard guard;
    return remove_virtual_path(full_path, (flags & AT_REMOVEDIR) != 0, "unlinkat");
  }
  return ru(dirfd, pathname, flags);
}

int rmdir(const char* pathname) noexcept {
  RmdirFn rr = real_rmdir();
  if (!rr) { errno = EIO; return -1; }
  if (pathname && !g_in_hook && hooks_enabled_for_process() &&
      cratebridge::vfs::is_vfs_path(pathname, vfs_root())) {
    HookGuard guard;
    return remove_virtual_path(pathname, true, "rmdir");
  }
  return rr(pathname);
}

int rename(const char* oldpath, const char* newpath) noexcept {
  RenameFn rr = real_rename();
  if (!rr) { errno = EIO; return -1; }
  if (!g_in_hook && hooks_enabled_for_process() &&
      ((oldpath && cratebridge::vfs::is_vfs_path(oldpath, vfs_root())) ||
       (newpath && cratebridge::vfs::is_vfs_path(newpath, vfs_root())))) {
    HookGuard guard;
    if (!allow_save_enabled()) {
      vfs_log(std::string("hook=rename old=") + (oldpath ? oldpath : "") +
              " new=" + (newpath ? newpath : "") + " rc=-1 errno=30(EROFS)");
      errno = EROFS;
      return -1;
    }
    if (!oldpath || !newpath ||
        !cratebridge::vfs::is_vfs_path(oldpath, vfs_root()) ||
        !cratebridge::vfs::is_vfs_path(newpath, vfs_root())) {
      errno = EXDEV;
      return -1;
    }
    auto old_rel = cratebridge::vfs::strip_vfs_prefix(oldpath, vfs_root());
    auto new_rel = cratebridge::vfs::strip_vfs_prefix(newpath, vfs_root());
    if (!old_rel.ok() || !new_rel.ok()) {
      errno = EINVAL;
      return -1;
    }
    if (cratebridge::vfs::is_same_parent_dir(old_rel.value, new_rel.value)) {
      SessionTempInfo tinfo;
      bool found_temp = false;
      {
        std::lock_guard<std::mutex> lock(g_write_mutex);
        auto it = g_session_temps.find(old_rel.value);
        if (it != g_session_temps.end()) {
          tinfo = std::move(it->second);
          g_session_temps.erase(it);
          found_temp = true;
        }
      }
      if (found_temp) {
        int err = EIO;
        if (!daemon_upload_file(new_rel.value, tinfo.temp_path, true, true, err)) {
          std::lock_guard<std::mutex> lock(g_write_mutex);
          g_session_temps[old_rel.value] = std::move(tinfo);
          vfs_log(std::string("hook=rename temp_commit_failed old=") + oldpath +
                  " new=" + newpath + " errno=" + std::to_string(err));
          errno = err;
          return -1;
        }
        meta_cache_erase(old_rel.value);
        meta_cache_erase(new_rel.value);
        vfs_log(std::string("hook=rename temp_commit_ok old=") + oldpath + " new=" + newpath);
        return 0;
      }
    }
    if (old_rel.value.empty() || new_rel.value.empty() ||
        cratebridge::vfs::is_favorites_root_write_blocked(old_rel.value) ||
        cratebridge::vfs::is_favorites_root_write_blocked(new_rel.value)) {
      vfs_log(std::string("hook=rename old=") + oldpath + " new=" + newpath + " rc=-1 errno=30(EROFS)");
      errno = EROFS;
      return -1;
    }
    nlohmann::json resp;
    int err = EIO;
    if (!daemon_rpc({{"op", "rename"}, {"path", old_rel.value}, {"new_path", new_rel.value}},
                    resp, err)) {
      vfs_log(std::string("hook=rename old=") + oldpath + " new=" + newpath +
              " rc=-1 errno=" + std::to_string(err));
      errno = err;
      return -1;
    }
    meta_cache_erase(old_rel.value);
    meta_cache_erase(new_rel.value);
    vfs_log(std::string("hook=rename old=") + oldpath + " new=" + newpath + " rc=0");
    return 0;
  }
  return rr(oldpath, newpath);
}

#undef statvfs
int statvfs(const char* path, struct statvfs* buf) noexcept {
  StatvfsFn rs = real_statvfs();
  if (!rs) { errno = EIO; return -1; }
  if (!path || !buf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(path, vfs_root())) {
    int rc = rs(path, buf);
    if (is_media_diag_path(path)) {
      int e = (rc == 0) ? 0 : errno;
      std::string extra = (rc == 0 && buf)
          ? (" f_flag=" + std::to_string(buf->f_flag) +
             " f_fsid=" + std::to_string(buf->f_fsid) +
             " f_bsize=" + std::to_string(buf->f_bsize))
          : "";
      vfs_log(std::string("diag=statvfs path=") + path +
              " rc=" + std::to_string(rc) + " errno=" + std::to_string(e) + extra);
      errno = e;
    }
    return rc;
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(path, vfs_root());
  const dev_t dev = dev_for_rel(rel.ok() ? rel.value : "");
  fill_synthetic_statvfs(buf, dev);
  vfs_log(std::string("hook=statvfs path=") + path + " rc=0 f_flag=" +
          std::to_string(buf->f_flag) + " f_fsid=" + std::to_string(buf->f_fsid) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef statvfs64
int statvfs64(const char* path, struct statvfs64* buf) noexcept {
  Statvfs64Fn rs = real_statvfs64();
  if (!rs) { errno = EIO; return -1; }
  if (!path || !buf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(path, vfs_root())) {
    return rs(path, buf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(path, vfs_root());
  const dev_t dev = dev_for_rel(rel.ok() ? rel.value : "");
  fill_synthetic_statvfs(buf, dev);
  vfs_log(std::string("hook=statvfs64 path=") + path + " rc=0 f_flag=" +
          std::to_string(buf->f_flag) + " f_fsid=" + std::to_string(buf->f_fsid) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef statfs
int statfs(const char* path, struct statfs* buf) noexcept {
  StatfsFn rs = real_statfs();
  if (!rs) { errno = EIO; return -1; }
  if (!path || !buf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(path, vfs_root())) {
    int rc = rs(path, buf);
    if (is_media_diag_path(path)) {
      int e = (rc == 0) ? 0 : errno;
      std::string extra = (rc == 0 && buf)
          ? (" f_type=" + std::to_string(static_cast<unsigned long>(buf->f_type)) +
             " f_flags=" + std::to_string(buf->f_flags) +
             " f_fsid=" + std::to_string(buf->f_fsid.__val[0]) + ":" +
             std::to_string(buf->f_fsid.__val[1]))
          : "";
      vfs_log(std::string("diag=statfs path=") + path +
              " rc=" + std::to_string(rc) + " errno=" + std::to_string(e) + extra);
      errno = e;
    }
    return rc;
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(path, vfs_root());
  const dev_t dev = dev_for_rel(rel.ok() ? rel.value : "");
  fill_synthetic_statfs(buf, dev);
  vfs_log(std::string("hook=statfs path=") + path + " rc=0 f_flags=" +
          std::to_string(buf->f_flags) + " f_fsid=" +
          std::to_string(buf->f_fsid.__val[0]) + ":" + std::to_string(buf->f_fsid.__val[1]) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef statfs64
int statfs64(const char* path, struct statfs64* buf) noexcept {
  Statfs64Fn rs = real_statfs64();
  if (!rs) { errno = EIO; return -1; }
  if (!path || !buf || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_vfs_path(path, vfs_root())) {
    return rs(path, buf);
  }
  HookGuard guard;
  auto rel = cratebridge::vfs::strip_vfs_prefix(path, vfs_root());
  const dev_t dev = dev_for_rel(rel.ok() ? rel.value : "");
  fill_synthetic_statfs(buf, dev);
  vfs_log(std::string("hook=statfs64 path=") + path + " rc=0 f_flags=" +
          std::to_string(buf->f_flags) + " f_fsid=" +
          std::to_string(buf->f_fsid.__val[0]) + ":" + std::to_string(buf->f_fsid.__val[1]) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef fstatvfs
int fstatvfs(int fd, struct statvfs* buf) noexcept {
  FstatvfsFn rs = real_fstatvfs();
  if (!rs) { errno = EIO; return -1; }
  std::string rel;
  bool is_dir = false;
  if (!buf || g_in_hook || !hooks_enabled_for_process() || !lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rs(fd, buf);
  }
  HookGuard guard;
  fill_synthetic_statvfs(buf, dev_for_rel(rel));
  vfs_log("hook=fstatvfs fd=" + std::to_string(fd) + " rc=0 f_flag=" +
          std::to_string(buf->f_flag) + " f_fsid=" + std::to_string(buf->f_fsid) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef fstatvfs64
int fstatvfs64(int fd, struct statvfs64* buf) noexcept {
  Fstatvfs64Fn rs = real_fstatvfs64();
  if (!rs) { errno = EIO; return -1; }
  std::string rel;
  bool is_dir = false;
  if (!buf || g_in_hook || !hooks_enabled_for_process() || !lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rs(fd, buf);
  }
  HookGuard guard;
  fill_synthetic_statvfs(buf, dev_for_rel(rel));
  vfs_log("hook=fstatvfs64 fd=" + std::to_string(fd) + " rc=0 f_flag=" +
          std::to_string(buf->f_flag) + " f_fsid=" + std::to_string(buf->f_fsid) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef fstatfs
int fstatfs(int fd, struct statfs* buf) noexcept {
  FstatfsFn rs = real_fstatfs();
  if (!rs) { errno = EIO; return -1; }
  std::string rel;
  bool is_dir = false;
  if (!buf || g_in_hook || !hooks_enabled_for_process() || !lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rs(fd, buf);
  }
  HookGuard guard;
  fill_synthetic_statfs(buf, dev_for_rel(rel));
  vfs_log("hook=fstatfs fd=" + std::to_string(fd) + " rc=0 f_flags=" +
          std::to_string(buf->f_flags) + " f_fsid=" +
          std::to_string(buf->f_fsid.__val[0]) + ":" + std::to_string(buf->f_fsid.__val[1]) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

#undef fstatfs64
int fstatfs64(int fd, struct statfs64* buf) noexcept {
  Fstatfs64Fn rs = real_fstatfs64();
  if (!rs) { errno = EIO; return -1; }
  std::string rel;
  bool is_dir = false;
  if (!buf || g_in_hook || !hooks_enabled_for_process() || !lookup_tracked_fd_stat(fd, rel, is_dir)) {
    return rs(fd, buf);
  }
  HookGuard guard;
  fill_synthetic_statfs(buf, dev_for_rel(rel));
  vfs_log("hook=fstatfs64 fd=" + std::to_string(fd) + " rc=0 f_flags=" +
          std::to_string(buf->f_flags) + " f_fsid=" +
          std::to_string(buf->f_fsid.__val[0]) + ":" + std::to_string(buf->f_fsid.__val[1]) +
          " allow_save=" + (allow_save_enabled() ? "1" : "0"));
  return 0;
}

// ---------- setmntent / getmntent / getmntent_r / endmntent hooks ----------
FILE* setmntent(const char* filename, const char* type) {
  SetmntentFn rs = real_setmntent();
  if (!rs) { errno = EIO; return nullptr; }
  if (!filename || g_in_hook || !hooks_enabled_for_process() ||
      !cratebridge::vfs::is_mounts_table_path(filename)) {
    return rs(filename, type);
  }
  HookGuard guard;
  FILE* fp = rs(filename, type);
  if (!fp) {
    vfs_log(std::string("hook=setmntent path=") + filename + " rc=null errno=" + std::to_string(errno));
    return nullptr;
  }
  SyntheticMntState st;
  st.extras = build_synthetic_mnt_entries();
  st.index = 0;
  const std::size_t extra_count = st.extras.size();
  {
    std::lock_guard<std::mutex> lock(g_mntent_mutex);
    g_mntent_files[fp] = std::move(st);
  }
  vfs_log(std::string("hook=setmntent path=") + filename +
          " extras=" + std::to_string(extra_count) + " rc=ok");
  return fp;
}

struct mntent* getmntent(FILE* stream) {
  GetmntentFn rg = real_getmntent();
  if (!rg) { errno = EIO; return nullptr; }
  if (!stream || g_in_hook || !hooks_enabled_for_process()) {
    return rg(stream);
  }
  struct mntent* real_ent = rg(stream);
  if (real_ent) return real_ent;

  std::lock_guard<std::mutex> lock(g_mntent_mutex);
  auto it = g_mntent_files.find(stream);
  if (it == g_mntent_files.end()) return nullptr;
  if (it->second.index >= it->second.extras.size()) return nullptr;
  const SyntheticMntEnt& e = it->second.extras[it->second.index++];
  it->second.cur.mnt_fsname = const_cast<char*>(e.fsname.c_str());
  it->second.cur.mnt_dir = const_cast<char*>(e.dir.c_str());
  it->second.cur.mnt_type = const_cast<char*>(e.type.c_str());
  it->second.cur.mnt_opts = const_cast<char*>(e.opts.c_str());
  it->second.cur.mnt_freq = 0;
  it->second.cur.mnt_passno = 0;
  return &it->second.cur;
}

struct mntent* getmntent_r(FILE* stream, struct mntent* mntbuf,
                           char* buf, int buflen) {
  GetmntentRFn rg = real_getmntent_r();
  if (!rg) { errno = EIO; return nullptr; }
  if (!stream || !mntbuf || !buf || buflen <= 0 || g_in_hook || !hooks_enabled_for_process()) {
    return rg(stream, mntbuf, buf, buflen);
  }
  struct mntent* real_ent = rg(stream, mntbuf, buf, buflen);
  if (real_ent) return real_ent;

  std::lock_guard<std::mutex> lock(g_mntent_mutex);
  auto it = g_mntent_files.find(stream);
  if (it == g_mntent_files.end()) return nullptr;
  if (it->second.index >= it->second.extras.size()) return nullptr;
  const SyntheticMntEnt& e = it->second.extras[it->second.index++];
  std::size_t need = e.fsname.size() + 1 + e.dir.size() + 1 +
                     e.type.size() + 1 + e.opts.size() + 1;
  if (need > static_cast<std::size_t>(buflen)) {
    errno = ERANGE;
    return nullptr;
  }
  char* p = buf;
  auto put = [&](const std::string& s) -> char* {
    char* start = p;
    std::memcpy(p, s.c_str(), s.size() + 1);
    p += s.size() + 1;
    return start;
  };
  mntbuf->mnt_fsname = put(e.fsname);
  mntbuf->mnt_dir = put(e.dir);
  mntbuf->mnt_type = put(e.type);
  mntbuf->mnt_opts = put(e.opts);
  mntbuf->mnt_freq = 0;
  mntbuf->mnt_passno = 0;
  return mntbuf;
}

int endmntent(FILE* stream) {
  EndmntentFn re = real_endmntent();
  if (!re) { errno = EIO; return 0; }
  if (stream && !g_in_hook) {
    std::lock_guard<std::mutex> lock(g_mntent_mutex);
    g_mntent_files.erase(stream);
  }
  return re(stream);
}

// ---------- Option A: libdbus-1 & sd-bus (libsystemd) LD_PRELOAD hooks ----------

int dbus_connection_send_with_reply(void* conn, void* msg, void** pending_ret,
                                    int timeout_ms) {
  auto& a = dbus_hook::dbus_api();
  if (!a.send_with_reply) { errno = EIO; return 0; }
  if (g_in_hook || !hooks_enabled_for_process() || !dbus_drive_enabled() || !msg) {
    return a.send_with_reply(conn, msg, pending_ret, timeout_ms);
  }
  HookGuard guard;
  const char* dest = a.msg_get_dest ? a.msg_get_dest(msg) : nullptr;
  const char* path = a.msg_get_path ? a.msg_get_path(msg) : nullptr;
  const char* iface = a.msg_get_iface ? a.msg_get_iface(msg) : nullptr;
  const char* member = a.msg_get_member ? a.msg_get_member(msg) : nullptr;

  if (cratebridge::vfs::is_synthetic_drive_unmount_call(dest, path, iface, member)) {
    daemon_eject();
    if (pending_ret) *pending_ret = nullptr;
    vfs_log("hook=dbus_send_with_reply Unmount synthetic=1 lib=libdbus-1 rc=blocked");
    return 0;
  }

  int rc = a.send_with_reply(conn, msg, pending_ret, timeout_ms);
  if (rc && pending_ret && *pending_ret &&
      cratebridge::vfs::is_edisksd_get_managed_objects_call(dest, path, iface, member)) {
    void* ref_msg = a.msg_ref ? a.msg_ref(msg) : nullptr;
    dbus_hook::remember_pending(*pending_ret, dbus_hook::PendingKind::GetManagedObjects, ref_msg);
    vfs_log("hook=dbus_send_with_reply GetManagedObjects queued=1 lib=libdbus-1");
  }
  return rc;
}

void* dbus_connection_send_with_reply_and_block(void* conn, void* msg,
                                                int timeout_ms, void* error) {
  auto& a = dbus_hook::dbus_api();
  if (!a.send_with_reply_and_block) { errno = EIO; return nullptr; }
  if (g_in_hook || !hooks_enabled_for_process() || !dbus_drive_enabled() || !msg) {
    return a.send_with_reply_and_block(conn, msg, timeout_ms, error);
  }
  HookGuard guard;
  const char* dest = a.msg_get_dest ? a.msg_get_dest(msg) : nullptr;
  const char* path = a.msg_get_path ? a.msg_get_path(msg) : nullptr;
  const char* iface = a.msg_get_iface ? a.msg_get_iface(msg) : nullptr;
  const char* member = a.msg_get_member ? a.msg_get_member(msg) : nullptr;

  if (cratebridge::vfs::is_synthetic_drive_unmount_call(dest, path, iface, member)) {
    daemon_eject();
    if (error && a.set_error) {
      a.set_error(error, cratebridge::vfs::kEdisksdBusyError, "CrateBridge cache cleared (soft eject)");
    }
    vfs_log("hook=dbus_send_with_reply_and_block Unmount synthetic=1 lib=libdbus-1 rc=EBUSY");
    return nullptr;
  }

  void* reply = a.send_with_reply_and_block(conn, msg, timeout_ms, error);
  if (reply && cratebridge::vfs::is_edisksd_get_managed_objects_call(dest, path, iface, member)) {
    void* rewritten = dbus_hook::dbus_rewrite_managed_objects_reply(msg, reply);
    vfs_log(std::string("hook=dbus_send_with_reply_and_block GetManagedObjects injected=") +
            (rewritten != reply ? "1" : "0") + " lib=libdbus-1");
    return rewritten;
  }
  return reply;
}

void* dbus_pending_call_steal_reply(void* pending) {
  auto& a = dbus_hook::dbus_api();
  if (!a.steal_reply) return nullptr;
  void* reply = a.steal_reply(pending);
  if (!reply || g_in_hook || !hooks_enabled_for_process() || !dbus_drive_enabled()) {
    return reply;
  }
  HookGuard guard;
  void* req_msg = nullptr;
  auto kind = dbus_hook::take_pending(pending, &req_msg);
  if (kind == dbus_hook::PendingKind::GetManagedObjects) {
    void* rewritten = dbus_hook::dbus_rewrite_managed_objects_reply(req_msg, reply);
    vfs_log(std::string("hook=dbus_pending_call_steal_reply GetManagedObjects injected=") +
            (rewritten != reply ? "1" : "0") + " lib=libdbus-1");
    if (req_msg && a.msg_unref) a.msg_unref(req_msg);
    return rewritten;
  }
  if (req_msg && a.msg_unref) a.msg_unref(req_msg);
  return reply;
}

int sd_bus_call(void* bus, void* m, std::uint64_t usec, void* ret_error, void** reply) {
  auto& a = dbus_hook::sdbus_api();
  if (!a.call) return -EIO;
  if (g_in_hook || !hooks_enabled_for_process() || !dbus_drive_enabled() || !m) {
    return a.call(bus, m, usec, ret_error, reply);
  }
  HookGuard guard;
  const char* dest = a.msg_get_dest ? a.msg_get_dest(m) : nullptr;
  const char* path = a.msg_get_path ? a.msg_get_path(m) : nullptr;
  const char* iface = a.msg_get_iface ? a.msg_get_iface(m) : nullptr;
  const char* member = a.msg_get_member ? a.msg_get_member(m) : nullptr;

  if (cratebridge::vfs::is_synthetic_drive_unmount_call(dest, path, iface, member)) {
    daemon_eject();
    if (ret_error && a.error_set) {
      a.error_set(ret_error, cratebridge::vfs::kEdisksdBusyError, "CrateBridge cache cleared (soft eject)");
    }
    vfs_log("hook=sd_bus_call Unmount synthetic=1 lib=libsystemd rc=EBUSY");
    return -EBUSY;
  }

  int rc = a.call(bus, m, usec, ret_error, reply);
  if (rc >= 0 && reply && *reply &&
      cratebridge::vfs::is_edisksd_get_managed_objects_call(dest, path, iface, member)) {
    bool ok = dbus_hook::sdbus_rewrite_managed_objects_reply(m, reply);
    vfs_log(std::string("hook=sd_bus_call GetManagedObjects injected=") +
            (ok ? "1" : "0") + " lib=libsystemd");
  }
  return rc;
}

int sd_bus_call_methodv(void* bus, const char* destination, const char* path,
                        const char* interface, const char* member,
                        void* ret_error, void** reply, const char* types, va_list ap) {
  auto& a = dbus_hook::sdbus_api();
  if (!a.call_methodv) return -EIO;
  if (g_in_hook || !hooks_enabled_for_process() || !dbus_drive_enabled()) {
    return a.call_methodv(bus, destination, path, interface, member, ret_error, reply, types, ap);
  }
  HookGuard guard;
  if (cratebridge::vfs::is_synthetic_drive_unmount_call(destination, path, interface, member)) {
    daemon_eject();
    if (ret_error && a.error_set) {
      a.error_set(ret_error, cratebridge::vfs::kEdisksdBusyError, "CrateBridge cache cleared (soft eject)");
    }
    vfs_log("hook=sd_bus_call_methodv Unmount synthetic=1 lib=libsystemd rc=EBUSY");
    return -EBUSY;
  }

  if (a.call && a.msg_new_method_call && (!types || types[0] == '\0') &&
      cratebridge::vfs::is_edisksd_get_managed_objects_call(destination, path, interface, member)) {
    void* req = nullptr;
    if (a.msg_new_method_call(bus, &req, destination, path, interface, member) >= 0 && req) {
      int rc = a.call(bus, req, 0, ret_error, reply);
      if (rc >= 0 && reply && *reply) {
        bool ok = dbus_hook::sdbus_rewrite_managed_objects_reply(req, reply);
        vfs_log(std::string("hook=sd_bus_call_methodv GetManagedObjects injected=") +
                (ok ? "1" : "0") + " lib=libsystemd");
      }
      a.msg_unref(req);
      return rc;
    }
  }
  return a.call_methodv(bus, destination, path, interface, member, ret_error, reply, types, ap);
}

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif
}  // extern "C"
