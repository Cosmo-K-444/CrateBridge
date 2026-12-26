#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace cratebridge {

enum class SourceKind {
  Local,
  Smb,
  Afp,
  Fake,
};

std::string to_string(SourceKind kind);

enum class NodeKind {
  Unknown,
  Root,
  Directory,
  File,
  Symlink,
};

enum class AuthState {
  SignedOut,
  SigningIn,
  Ready,
  Expired,
};

std::string to_string(AuthState state);

struct ProgressInfo {
  std::uint64_t bytes_done = 0;
  std::uint64_t bytes_total = 0;
  std::string message;
};

using ProgressCallback = std::function<bool(const ProgressInfo&)>;

}  // namespace cratebridge
