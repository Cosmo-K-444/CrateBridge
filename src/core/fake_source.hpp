#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/remote_source.hpp"

namespace cratebridge {

// In-memory RemoteSource test double used to verify browse, search, range-read,
// inspection, import, kit building, and Network Save (with overwrite; no rename
// or move) without any SMB or network dependency.
class FakeSource : public RemoteSource {
 public:
  explicit FakeSource(std::string label = "Fake Source");

  void add_directory(const std::string& path, bool hidden = false);
  void add_file(const std::string& path, std::vector<std::uint8_t> bytes,
                bool hidden = false);
  void set_fail_next(Error error);
  void set_connected_auth(AuthState state);
  void set_smb1_refused(bool refuse);

  SourceKind kind() const override { return SourceKind::Fake; }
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

 private:
  struct Entry {
    Node node;
    std::vector<std::uint8_t> data;
  };

  Error consume_injected_error();
  static std::string parent_of(const std::string& path);
  static std::string basename_of(const std::string& path);

  std::string label_;
  AuthState auth_ = AuthState::SignedOut;
  bool refuse_smb1_ = false;
  Error injected_error_{};
  std::map<std::string, Entry> entries_;
};

}  // namespace cratebridge
