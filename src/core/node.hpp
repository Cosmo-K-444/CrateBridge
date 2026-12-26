#pragma once

#include <cstdint>
#include <string>

#include "core/types.hpp"

namespace cratebridge {

// Opaque reference to an entry on any RemoteSource.
// Never assumed to be a local filesystem path or an SMB path.
struct Node {
  std::string id;            // Stable source-local identifier (opaque)
  std::string name;          // Display name
  std::string parent_id;     // Opaque parent identifier
  NodeKind kind = NodeKind::Unknown;
  std::uint64_t size = 0;
  std::int64_t modified_unix = 0;
  bool hidden = false;
  bool system_entry = false;
  bool read_only = false;
  bool symlink_broken = false;
  bool symlink_escapes_root = false;
  bool symlink_loop = false;
};

struct NodeMetadata {
  Node node;
  std::uint64_t free_bytes = 0;
  std::uint64_t total_bytes = 0;
  bool has_space_info = false;
};

}  // namespace cratebridge
