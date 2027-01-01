#pragma once

#include <string>

#include "core/remote_source.hpp"

struct smb2_context;

namespace cratebridge {

// SMB2/3 client backend backed by libsmb2 (LGPL-2.1).
// SMB1 is refused by design (D4).
// Supports Load and Save (with overwrite); explicitly NO delete, rename, or move (D14).
class SmbSource : public RemoteSource {
 public:
  SmbSource() = default;
  ~SmbSource() override;

  SmbSource(const SmbSource&) = delete;
  SmbSource& operator=(const SmbSource&) = delete;

  SourceKind kind() const override { return SourceKind::Smb; }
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
  Error read_to_file(const Node& node, const std::string& local_dest_path,
                     std::uint64_t known_size = 0) override;
  Error upload_save(const Node& target_dir, const std::string& file_name,
                    const std::vector<std::uint8_t>& data, bool overwrite,
                    ProgressCallback progress = nullptr) override;
  Error upload_from_file(const Node& target_dir, const std::string& file_name,
                         const std::string& local_src_path, bool overwrite) override;
  Error create_directory(const Node& parent_dir, const std::string& dir_name) override;
  Error unlink_file(const Node& node) override;
  Error remove_directory(const Node& node) override;
  Error rename_path(const Node& old_node, const std::string& new_rel_path) override;

  static bool is_smb1_error_message(const std::string& msg);
  static std::string format_errno_message(int rc, const char* libsmb2_msg = nullptr);

 private:
  smb2_context* ctx_ = nullptr;
  std::string label_ = "SMB2/3";
  std::string share_;
  AuthState auth_ = AuthState::SignedOut;
};

}  // namespace cratebridge
