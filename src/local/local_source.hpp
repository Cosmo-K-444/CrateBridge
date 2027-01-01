#pragma once

#include <string>
#include <vector>

#include "core/remote_source.hpp"

namespace cratebridge {

struct LocalDriveInfo {
  std::string label;
  std::string mount_path;
  std::string volume_id;
  bool present = false;
  bool read_only = false;
  bool allow_tag_sidecar = false;
  bool has_space_info = false;
  std::uint64_t free_bytes = 0;
  std::uint64_t total_bytes = 0;
};

// Local storage backend (internal, SD, USB/external, NVMe if fitted/present)
// behind RemoteSource. No delete, rename, or move methods exist.
class LocalSource : public RemoteSource {
 public:
  LocalSource() = default;
  explicit LocalSource(std::string explicit_root, std::string label = "Local Storage");

  static std::vector<LocalDriveInfo> discover_drives(bool include_system = false);

  SourceKind kind() const override { return SourceKind::Local; }
  std::string display_name() const override { return label_; }
  CapabilityFlags capabilities() const override;
  AuthState auth_state() const override { return auth_; }

  Error connect(const SourceProfile& profile,
                const ConnectionCredentials& creds) override;
  void disconnect() override;

  Result<ListResult> list(const Node& node,
                          const ListOptions& options = {}) override;
  Result<NodeMetadata> stat(const Node& node) override;
  Result<std::vector<Node>> search(const std::string& query,
                                   const Node& scope,
                                   std::size_t max_results = 200) override;
  Result<std::vector<std::uint8_t>> read_range(
      const Node& node, std::uint64_t offset, std::size_t length) override;
  Error download(const Node& node, const std::string& local_dest_path,
                 ProgressCallback progress = nullptr) override;
  Error upload_save(const Node& target_dir, const std::string& file_name,
                    const std::vector<std::uint8_t>& data, bool overwrite,
                    ProgressCallback progress = nullptr) override;
  Error create_directory(const Node& parent_dir, const std::string& dir_name) override;

 private:
  Result<std::string> resolve_node_path(const Node& node) const;

  std::string root_path_;
  std::string canonical_root_;
  std::string label_ = "Local Storage";
  AuthState auth_ = AuthState::SignedOut;
  bool follow_external_symlinks_ = false;
};

}  // namespace cratebridge
