#pragma once

#include <string>

#include "core/remote_source.hpp"

namespace cratebridge {

// GPL-3.0 client side of the AFP backend. Talks to the separate GPL-2.0
// cratebridge-afp-helper (Netatalk/netatalk-client, libafpsl) exclusively over
// a Unix domain socket (length-prefixed JSON control + raw binary data stream).
class AfpSource : public RemoteSource {
 public:
  explicit AfpSource(std::string socket_path = {});

  SourceKind kind() const override { return SourceKind::Afp; }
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
  std::string socket_path_;
  std::string label_ = "AFP Share";
  AuthState auth_ = AuthState::SignedOut;
};

}  // namespace cratebridge
