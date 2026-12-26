#include "preview/preview_cache.hpp"

namespace cratebridge {

PreviewCache::PreviewCache(std::uint64_t max_bytes) : max_bytes_(max_bytes) {}

void PreviewCache::set_max_bytes(std::uint64_t max_bytes) {
  max_bytes_ = max_bytes;
  evict_if_needed();
}

void PreviewCache::put(const std::string& key, std::vector<std::uint8_t> data) {
  if (data.size() > max_bytes_) {
    return;
  }
  auto it = index_.find(key);
  if (it != index_.end()) {
    used_bytes_ -= it->second->data.size();
    lru_.erase(it->second);
    index_.erase(it);
  }
  used_bytes_ += data.size();
  lru_.push_front(Entry{key, std::move(data)});
  index_[key] = lru_.begin();
  evict_if_needed();
}

bool PreviewCache::get(const std::string& key, std::vector<std::uint8_t>& out) {
  auto it = index_.find(key);
  if (it == index_.end()) return false;
  lru_.splice(lru_.begin(), lru_, it->second);
  out = it->second->data;
  return true;
}

bool PreviewCache::contains(const std::string& key) const {
  return index_.find(key) != index_.end();
}

void PreviewCache::clear() {
  lru_.clear();
  index_.clear();
  used_bytes_ = 0;
}

void PreviewCache::evict_if_needed() {
  while (used_bytes_ > max_bytes_ && !lru_.empty()) {
    auto last = std::prev(lru_.end());
    used_bytes_ -= last->data.size();
    index_.erase(last->key);
    lru_.pop_back();
  }
}

}  // namespace cratebridge
