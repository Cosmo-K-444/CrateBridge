#pragma once

#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace cratebridge {

// Bounded LRU preview & pre-rendered Warp clip cache.
class PreviewCache {
 public:
  explicit PreviewCache(std::uint64_t max_bytes = 64ull * 1024ull * 1024ull);

  void set_max_bytes(std::uint64_t max_bytes);
  std::uint64_t max_bytes() const { return max_bytes_; }
  std::uint64_t used_bytes() const { return used_bytes_; }

  void put(const std::string& key, std::vector<std::uint8_t> data);
  bool get(const std::string& key, std::vector<std::uint8_t>& out);
  bool contains(const std::string& key) const;
  void clear();

 private:
  void evict_if_needed();

  struct Entry {
    std::string key;
    std::vector<std::uint8_t> data;
  };

  std::uint64_t max_bytes_;
  std::uint64_t used_bytes_ = 0;
  std::list<Entry> lru_;
  std::unordered_map<std::string, std::list<Entry>::iterator> index_;
};

}  // namespace cratebridge
