#pragma once

#include <cstdint>

namespace cratebridge {

enum class CapabilityFlags : std::uint32_t {
  None = 0,
  Browse = 1u << 0,
  RangeRead = 1u << 1,
  SearchServer = 1u << 2,
  SearchLocalIndex = 1u << 3,
  OfflineCache = 1u << 4,
  SaveWithOverwrite = 1u << 5,  // Network Load/Save with overwrite (D14)
  ShareDiscovery = 1u << 6,
  // Explicitly NOT supported in this build (D14):
  //   Delete, Rename, Move
};

inline CapabilityFlags operator|(CapabilityFlags a, CapabilityFlags b) {
  return static_cast<CapabilityFlags>(
      static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

inline CapabilityFlags operator&(CapabilityFlags a, CapabilityFlags b) {
  return static_cast<CapabilityFlags>(
      static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
}

inline bool has_capability(CapabilityFlags flags, CapabilityFlags test) {
  return (static_cast<std::uint32_t>(flags) &
          static_cast<std::uint32_t>(test)) != 0;
}

}  // namespace cratebridge
