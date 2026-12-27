#include "vfs/staging_cache.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "core/path_safety.hpp"

namespace cratebridge::vfs {

namespace fs = std::filesystem;

StagingCache::StagingCache(std::string cache_dir, std::uint64_t max_bytes)
    : cache_dir_(std::move(cache_dir)), max_bytes_(max_bytes) {}

std::string StagingCache::key_to_filename(const std::string& logical_key) const {
  std::uint64_t h = 1469598103934665603ull;
  for (unsigned char c : logical_key) {
    h ^= static_cast<std::uint64_t>(c);
    h *= 1099511628211ull;
  }
  std::ostringstream ss;
  ss << "stage_" << std::hex << std::setw(16) << std::setfill('0') << h << ".bin";
  return ss.str();
}

void StagingCache::evict_if_needed_locked(std::uint64_t incoming_bytes) {
  while (!lru_.empty() && used_bytes_ + incoming_bytes > max_bytes_) {
    const std::string victim_key = lru_.back();
    lru_.pop_back();
    auto it = map_.find(victim_key);
    if (it != map_.end()) {
      std::error_code ec;
      fs::remove(it->second.file_path, ec);
      used_bytes_ = (used_bytes_ >= it->second.size) ? (used_bytes_ - it->second.size) : 0;
      map_.erase(it);
    }
  }
}

Result<std::string> StagingCache::put(const std::string& logical_key,
                                      const std::vector<std::uint8_t>& data) {
  auto norm = normalize_relative_path(logical_key);
  if (!norm.ok()) return norm;
  if (data.size() > max_bytes_) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "File exceeds staging cache capacity"));
  }

  std::lock_guard<std::mutex> lock(mutex_);
  std::error_code ec;
  fs::create_directories(cache_dir_, ec);
  if (ec) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "Cannot create staging cache directory"));
  }

  auto existing = map_.find(norm.value);
  if (existing != map_.end()) {
    used_bytes_ = (used_bytes_ >= existing->second.size)
                      ? (used_bytes_ - existing->second.size)
                      : 0;
    lru_.erase(existing->second.it);
    map_.erase(existing);
  }

  evict_if_needed_locked(data.size());
  fs::path out_path = fs::path(cache_dir_) / key_to_filename(norm.value);
  std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
  if (!ofs) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "Cannot write staged file"));
  }
  if (!data.empty()) {
    ofs.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
  }
  if (!ofs.good()) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "Failed flushing staged file"));
  }

  lru_.push_front(norm.value);
  map_[norm.value] = Entry{out_path.string(), data.size(), lru_.begin()};
  used_bytes_ += data.size();
  return Result<std::string>::success(out_path.string());
}

Result<std::string> StagingCache::put_stream(const std::string& logical_key,
                                             std::uint64_t expected_size,
                                             const StreamWriterFn& writer) {
  auto norm = normalize_relative_path(logical_key);
  if (!norm.ok()) return norm;
  if (!writer) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Missing staging stream writer"));
  }
  if (expected_size > max_bytes_) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "File exceeds staging cache capacity"));
  }

  static std::atomic<std::uint64_t> s_part_seq{0};
  fs::path final_path;
  fs::path temp_path;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    fs::create_directories(cache_dir_, ec);
    if (ec) {
      return Result<std::string>::failure(
          Error::make(ErrorCode::IoError, "Cannot create staging cache directory"));
    }
    final_path = fs::path(cache_dir_) / key_to_filename(norm.value);
    const std::uint64_t seq = ++s_part_seq;
    temp_path = fs::path(final_path.string() + ".part." + std::to_string(seq));
  }

  Error werr = writer(temp_path.string());
  if (!werr.ok()) {
    std::error_code rm_ec;
    fs::remove(temp_path, rm_ec);
    return Result<std::string>::failure(std::move(werr));
  }

  std::error_code size_ec;
  const std::uint64_t actual_size =
      static_cast<std::uint64_t>(fs::file_size(temp_path, size_ec));
  if (size_ec) {
    std::error_code rm_ec;
    fs::remove(temp_path, rm_ec);
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "Cannot stat staged temp file"));
  }
  if (actual_size > max_bytes_) {
    std::error_code rm_ec;
    fs::remove(temp_path, rm_ec);
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "File exceeds staging cache capacity"));
  }

  std::lock_guard<std::mutex> lock(mutex_);
  auto existing = map_.find(norm.value);
  if (existing != map_.end()) {
    used_bytes_ = (used_bytes_ >= existing->second.size)
                      ? (used_bytes_ - existing->second.size)
                      : 0;
    lru_.erase(existing->second.it);
    map_.erase(existing);
  }

  evict_if_needed_locked(actual_size);
  std::error_code ren_ec;
  fs::rename(temp_path, final_path, ren_ec);
  if (ren_ec) {
    std::error_code rm_ec;
    fs::remove(temp_path, rm_ec);
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "Failed committing staged file"));
  }

  lru_.push_front(norm.value);
  map_[norm.value] = Entry{final_path.string(), actual_size, lru_.begin()};
  used_bytes_ += actual_size;
  return Result<std::string>::success(final_path.string());
}

Result<std::string> StagingCache::lookup(const std::string& logical_key) {
  auto norm = normalize_relative_path(logical_key);
  if (!norm.ok()) return norm;
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = map_.find(norm.value);
  if (it == map_.end()) {
    return Result<std::string>::failure(Error::make(ErrorCode::NotFound, "Not staged"));
  }
  std::error_code ec;
  if (!fs::exists(it->second.file_path, ec)) {
    used_bytes_ = (used_bytes_ >= it->second.size) ? (used_bytes_ - it->second.size) : 0;
    lru_.erase(it->second.it);
    map_.erase(it);
    return Result<std::string>::failure(Error::make(ErrorCode::NotFound, "Staged file missing"));
  }
  lru_.splice(lru_.begin(), lru_, it->second.it);
  return Result<std::string>::success(it->second.file_path);
}

void StagingCache::invalidate(const std::string& logical_key) {
  auto norm = normalize_relative_path(logical_key);
  if (!norm.ok()) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = map_.find(norm.value);
  if (it == map_.end()) return;
  std::error_code ec;
  fs::remove(it->second.file_path, ec);
  used_bytes_ = (used_bytes_ >= it->second.size) ? (used_bytes_ - it->second.size) : 0;
  lru_.erase(it->second.it);
  map_.erase(it);
}

std::uint64_t StagingCache::used_bytes() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return used_bytes_;
}

void StagingCache::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& kv : map_) {
    std::error_code ec;
    fs::remove(kv.second.file_path, ec);
  }
  map_.clear();
  lru_.clear();
  used_bytes_ = 0;

  // Sweep orphaned .part.<seq> or leftover stage_*.bin files in cache_dir_.
  std::error_code ec;
  if (!cache_dir_.empty() && fs::exists(cache_dir_, ec) && fs::is_directory(cache_dir_, ec)) {
    fs::directory_iterator it(cache_dir_, fs::directory_options::skip_permission_denied, ec);
    fs::directory_iterator end;
    while (!ec && it != end) {
      std::error_code iec;
      std::string fname = it->path().filename().string();
      if (fname.rfind("stage_", 0) == 0 && fname.find(".bin") != std::string::npos) {
        fs::remove(it->path(), iec);
      }
      it.increment(iec);
      if (iec) break;
    }
  }
}

}  // namespace cratebridge::vfs
