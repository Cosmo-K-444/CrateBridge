#pragma once

#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/error.hpp"

namespace cratebridge::vfs {

// Bounded local disk staging cache for Option B VFS daemon.
// Evicts least-recently-used local staged copies only; never mutates remote mounts.
class StagingCache {
 public:
  explicit StagingCache(std::string cache_dir,
                        std::uint64_t max_bytes = 128ull * 1024ull * 1024ull);

  using StreamWriterFn = std::function<Error(const std::string& temp_path)>;

  Result<std::string> put(const std::string& logical_key,
                          const std::vector<std::uint8_t>& data);
  // Write directly to a temporary .part file via writer (outside the cache mutex),
  // then atomically rename into the final staged path and update LRU accounting.
  Result<std::string> put_stream(const std::string& logical_key,
                                 std::uint64_t expected_size,
                                 const StreamWriterFn& writer);
  Result<std::string> lookup(const std::string& logical_key);
  void invalidate(const std::string& logical_key);
  std::uint64_t used_bytes() const;
  std::uint64_t max_bytes() const { return max_bytes_; }
  void clear();

 private:
  void evict_if_needed_locked(std::uint64_t incoming_bytes);
  std::string key_to_filename(const std::string& logical_key) const;

  std::string cache_dir_;
  std::uint64_t max_bytes_;
  mutable std::mutex mutex_;
  std::uint64_t used_bytes_ = 0;
  std::list<std::string> lru_;
  struct Entry {
    std::string file_path;
    std::uint64_t size = 0;
    std::list<std::string>::iterator it;
  };
  std::unordered_map<std::string, Entry> map_;
};

}  // namespace cratebridge::vfs
