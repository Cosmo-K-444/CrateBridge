#pragma once

#include <algorithm>
#include <cstdint>
#include <fstream>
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

  // Stream a file directly to a local destination path (e.g. a staging temp file).
  // Default implementation uses bounded chunked read_range() so non-SMB sources
  // keep compiling and working unchanged.
  virtual Error read_to_file(const Node& node, const std::string& local_dest_path,
                             std::uint64_t known_size = 0) {
    const std::uint64_t total = (known_size > 0) ? known_size : node.size;
    if (total == 0) {
      return download(node, local_dest_path, nullptr);
    }
    std::ofstream ofs(local_dest_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
      return Error::make(ErrorCode::IoError, "Cannot open destination file");
    }
    std::uint64_t offset = 0;
    constexpr std::size_t kChunk = 65536;
    while (offset < total) {
      std::size_t want = static_cast<std::size_t>(
          std::min<std::uint64_t>(total - offset, kChunk));
      auto r = read_range(node, offset, want);
      if (!r.ok()) return r.error;
      if (r.value.empty()) break;
      ofs.write(reinterpret_cast<const char*>(r.value.data()),
                static_cast<std::streamsize>(r.value.size()));
      if (!ofs) {
        return Error::make(ErrorCode::IoError, "Failed writing destination");
      }
      offset += r.value.size();
    }
    return Error::success();
  }

  // Network Save (with overwrite). Explicitly NO rename, move, or delete (D14).
  virtual Error upload_save(const Node& target_dir,
                            const std::string& file_name,
                            const std::vector<std::uint8_t>& data,
                            bool overwrite,
                            ProgressCallback progress = nullptr) = 0;

  // Stream a local temp file directly to a remote destination (bypasses in-memory
  // frame caps). Default falls back to unsupported unless overridden by backend.
  virtual Error upload_from_file(const Node& target_dir,
                                 const std::string& file_name,
                                 const std::string& local_src_path,
                                 bool overwrite) {
    (void)target_dir;
    (void)file_name;
    (void)local_src_path;
    (void)overwrite;
    return Error::make(ErrorCode::Unsupported, "Streaming upload unsupported on this source");
  }

  // Create a directory on remote mount (used for opt-in project saves).
  virtual Error create_directory(const Node& parent_dir,
                                 const std::string& dir_name) {
    (void)parent_dir;
    (void)dir_name;
    return Error::make(ErrorCode::Unsupported, "Directory creation unsupported on this source");
  }

  // Scoped file/directory mutations used solely for MPC VFS overwrite/cleanup
  // inside writable mounts and favorited folders.
  virtual Error unlink_file(const Node& node) {
    (void)node;
    return Error::make(ErrorCode::Unsupported, "Unlink unsupported on this source");
  }
  virtual Error remove_directory(const Node& node) {
    (void)node;
    return Error::make(ErrorCode::Unsupported, "Rmdir unsupported on this source");
  }
  virtual Error rename_path(const Node& old_node, const std::string& new_rel_path) {
    (void)old_node;
    (void)new_rel_path;
    return Error::make(ErrorCode::Unsupported, "Rename unsupported on this source");
  }
};

}  // namespace cratebridge
