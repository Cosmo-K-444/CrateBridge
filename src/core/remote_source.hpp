#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/capabilities.hpp"
#include "core/error.hpp"
#include "core/node.hpp"
#include "core/profile.hpp"
#include "core/types.hpp"

namespace cratebridge {

struct ListOptions {
  bool show_hidden = false;
  std::size_t offset = 0;
  std::size_t limit = 500;
};

struct ListResult {
  std::vector<Node> entries;
  bool has_more = false;
  std::size_t skipped_unreadable = 0;
};

// Common abstraction for all core sources (Local, SMB2/3, AFP helper, Fake).
// No delete, rename, or move methods exist in this build (D14).
class RemoteSource {
 public:
  virtual ~RemoteSource() = default;

  virtual SourceKind kind() const = 0;
  virtual std::string display_name() const = 0;
  virtual CapabilityFlags capabilities() const = 0;
  virtual AuthState auth_state() const = 0;

  virtual Error connect(const SourceProfile& profile,
                        const ConnectionCredentials& creds) = 0;
  virtual void disconnect() = 0;

  virtual Result<ListResult> list(const Node& node,
                                  const ListOptions& options = {}) = 0;
  virtual Result<NodeMetadata> stat(const Node& node) = 0;
  virtual Result<std::vector<Node>> search(const std::string& query,
                                           const Node& scope,
                                           std::size_t max_results = 200) = 0;
  virtual Result<std::vector<std::uint8_t>> read_range(
      const Node& node, std::uint64_t offset, std::size_t length) = 0;
  virtual Error download(const Node& node, const std::string& local_dest_path,
                         ProgressCallback progress = nullptr) = 0;

  // Network Save (with overwrite). Explicitly NO rename, move, or delete (D14).
  virtual Error upload_save(const Node& target_dir,
                            const std::string& file_name,
                            const std::vector<std::uint8_t>& data,
                            bool overwrite,
                            ProgressCallback progress = nullptr) = 0;
};

}  // namespace cratebridge
