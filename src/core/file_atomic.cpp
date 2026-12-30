#include "core/file_atomic.hpp"

#include <atomic>
#include <cerrno>
#include <filesystem>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace cratebridge {

namespace {
std::atomic<std::uint64_t> g_atomic_tmp_seq{0};
}  // namespace

Error atomic_write_text_file(const std::string& path, const std::string& payload) {
  if (path.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Empty destination path");
  }
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path target_path(path);
  if (target_path.has_parent_path() && !target_path.parent_path().empty()) {
    fs::create_directories(target_path.parent_path(), ec);
  }

#ifdef _WIN32
  const std::uint64_t seq = g_atomic_tmp_seq.fetch_add(1, std::memory_order_relaxed) + 1u;
  const std::string tmp_path =
      path + ".tmp." + std::to_string(_getpid()) + "." + std::to_string(seq);
  int fd = ::_open(tmp_path.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY,
                   _S_IREAD | _S_IWRITE);
  if (fd < 0) {
    return Error::make(ErrorCode::IoError, "Cannot open temp file for writing");
  }
  const char* p = payload.data();
  std::size_t rem = payload.size();
  while (rem > 0) {
    unsigned int chunk = rem > 0x40000000u ? 0x40000000u : static_cast<unsigned int>(rem);
    int w = ::_write(fd, p, chunk);
    if (w <= 0) {
      ::_close(fd);
      ::_unlink(tmp_path.c_str());
      return Error::make(ErrorCode::IoError, "Failed writing temp file");
    }
    p += w;
    rem -= static_cast<std::size_t>(w);
  }
  if (::_commit(fd) != 0) {
    ::_close(fd);
    ::_unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed flushing temp file");
  }
  if (::_close(fd) != 0) {
    ::_unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed closing temp file");
  }
  if (!MoveFileExA(tmp_path.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    ::_unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed replacing file atomically");
  }
  return Error::success();
#else
  const std::uint64_t seq = g_atomic_tmp_seq.fetch_add(1, std::memory_order_relaxed) + 1u;
  const std::string tmp_path = path + ".tmp." + std::to_string(static_cast<long>(::getpid())) +
                               "." + std::to_string(seq);
  int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    return Error::make(ErrorCode::IoError, "Cannot open temp file for writing");
  }
  const char* p = payload.data();
  std::size_t rem = payload.size();
  while (rem > 0) {
    ssize_t w = ::write(fd, p, rem);
    if (w < 0) {
      if (errno == EINTR) continue;
      ::close(fd);
      ::unlink(tmp_path.c_str());
      return Error::make(ErrorCode::IoError, "Failed writing temp file");
    }
    p += w;
    rem -= static_cast<std::size_t>(w);
  }
  if (::fsync(fd) != 0) {
    ::close(fd);
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed fsyncing temp file");
  }
  if (::close(fd) != 0) {
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed closing temp file");
  }
  if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed replacing file atomically");
  }
  // Best-effort directory fsync for rename durability (ignore on filesystems like vfat).
  if (target_path.has_parent_path() && !target_path.parent_path().empty()) {
    int dfd = ::open(target_path.parent_path().c_str(), O_RDONLY);
    if (dfd >= 0) {
      (void)::fsync(dfd);
      ::close(dfd);
    }
  }
  return Error::success();
#endif
}

}  // namespace cratebridge
