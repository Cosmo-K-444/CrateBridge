#pragma once

#include <string>

#include "core/types.hpp"

namespace cratebridge {

// Non-secret profile metadata safe for display, persistence, and logs.
// Passwords/secrets live ONLY in the libsodium encrypted vault (src/platform/vault.hpp).
struct SourceProfile {
  std::string id;
  SourceKind kind = SourceKind::Local;
  std::string label;     // Friendly label (e.g. "Studio NAS")
  std::string host;      // Hostname or IP (empty for local)
  std::uint16_t port = 0;
  std::string share;     // Bare share/volume name (never include subfolder)
  std::string subpath;   // Optional relative folder/subpath entered after connect
  std::string username;  // Never password or token
  bool guest = false;
  std::string secret_vault_key;  // Opaque lookup key into encrypted vault
  std::string last_node_id;
  bool require_encryption = false;
};

struct ConnectionCredentials {
  std::string username;
  std::string password;  // Never logged or serialized to plain-text profiles
  bool guest = false;
};

}  // namespace cratebridge
