#include "vfs/staging_cache.hpp"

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
}

}  // namespace cratebridge::vfs
