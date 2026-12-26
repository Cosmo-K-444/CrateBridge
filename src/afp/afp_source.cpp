#include "afp/afp_source.hpp"

#include <fstream>
#include <nlohmann/json.hpp>

#include "afp/ipc_protocol.hpp"
#include "core/logger.hpp"
#include "core/path_safety.hpp"

namespace cratebridge {

namespace {
using json = nlohmann::json;

Error parse_helper_error(const json& resp) {
  if (resp.value("ok", false)) return Error::success();
  std::string msg = resp.value("error", std::string("AFP helper error"));
  std::string code = resp.value("code", std::string("io_error"));
  ErrorCode ec = ErrorCode::IoError;
  if (code == "not_found") ec = ErrorCode::NotFound;
  else if (code == "auth_failed") ec = ErrorCode::AuthFailed;
  else if (code == "permission_denied") ec = ErrorCode::PermissionDenied;
  else if (code == "already_exists") ec = ErrorCode::AlreadyExists;
  else if (code == "unsupported") ec = ErrorCode::Unsupported;
  else if (code == "unreachable") ec = ErrorCode::Unreachable;
  return Error::make(ec, msg, ec == ErrorCode::Unreachable, "afp", "ipc");
}
}  // namespace

AfpSource::AfpSource(std::string socket_path)
    : socket_path_(socket_path.empty() ? afp_ipc::default_socket_path()
                                       : std::move(socket_path)) {}

CapabilityFlags AfpSource::capabilities() const {
  return CapabilityFlags::Browse | CapabilityFlags::RangeRead |
         CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache |
         CapabilityFlags::SaveWithOverwrite;
}

Error AfpSource::connect(const SourceProfile& profile,
                         const ConnectionCredentials& creds) {
  label_ = profile.label.empty() ? (profile.host + "/" + profile.share) : profile.label;
  if (!creds.password.empty()) Logger::instance().register_secret(creds.password);

  json req{
      {"op", "connect"},
      {"host", profile.host},
      {"port", profile.port == 0 ? 548 : profile.port},
      {"volume", profile.share},
      {"username", creds.guest ? "" : creds.username},
      {"password", creds.guest ? "" : creds.password},
      {"guest", creds.guest},
  };
  auto res = afp_ipc::send_and_receive(socket_path_, {req.dump(), {}});
  if (!res.ok()) return res.error;
  json resp = json::parse(res.value.json_control, nullptr, false);
  if (resp.is_discarded()) {
    return Error::make(ErrorCode::ProtocolError, "Malformed JSON from AFP helper");
  }
  Error e = parse_helper_error(resp);
  if (e.ok()) auth_ = AuthState::Ready;
  return e;
}

void AfpSource::disconnect() {
  if (auth_ == AuthState::Ready) {
    json req{{"op", "disconnect"}};
    (void)afp_ipc::send_and_receive(socket_path_, {req.dump(), {}});
  }
  auth_ = AuthState::SignedOut;
}

Result<ListResult> AfpSource::list(const Node& node, const ListOptions& options) {
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<ListResult>::failure(norm.error);
  json req{
      {"op", "list"},
      {"path", norm.value},
      {"show_hidden", options.show_hidden},
      {"offset", options.offset},
      {"limit", options.limit},
  };
  auto res = afp_ipc::send_and_receive(socket_path_, {req.dump(), {}});
  if (!res.ok()) return Result<ListResult>::failure(res.error);
  json resp = json::parse(res.value.json_control, nullptr, false);
  if (resp.is_discarded()) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::ProtocolError, "Malformed JSON from AFP helper"));
  }
  Error e = parse_helper_error(resp);
  if (!e.ok()) return Result<ListResult>::failure(e);

  ListResult out;
  out.has_more = resp.value("has_more", false);
  if (resp.contains("entries") && resp["entries"].is_array()) {
    for (const auto& je : resp["entries"]) {
      Node n;
      n.id = je.value("id", std::string{});
      n.name = je.value("name", std::string{});
      n.parent_id = norm.value;
      n.kind = je.value("is_dir", false) ? NodeKind::Directory : NodeKind::File;
      n.size = je.value("size", static_cast<std::uint64_t>(0));
      n.modified_unix = je.value("mtime", static_cast<std::int64_t>(0));
      out.entries.push_back(std::move(n));
    }
  }
  return Result<ListResult>::success(std::move(out));
}

Result<NodeMetadata> AfpSource::stat(const Node& node) {
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<NodeMetadata>::failure(norm.error);
  json req{{"op", "stat"}, {"path", norm.value}};
  auto res = afp_ipc::send_and_receive(socket_path_, {req.dump(), {}});
  if (!res.ok()) return Result<NodeMetadata>::failure(res.error);
  json resp = json::parse(res.value.json_control, nullptr, false);
  if (resp.is_discarded()) {
    return Result<NodeMetadata>::failure(
        Error::make(ErrorCode::ProtocolError, "Malformed JSON from AFP helper"));
  }
  Error e = parse_helper_error(resp);
  if (!e.ok()) return Result<NodeMetadata>::failure(e);

  NodeMetadata m;
  m.node = node;
  m.node.kind = resp.value("is_dir", false) ? NodeKind::Directory : NodeKind::File;
  m.node.size = resp.value("size", static_cast<std::uint64_t>(0));
  m.node.modified_unix = resp.value("mtime", static_cast<std::int64_t>(0));
  return Result<NodeMetadata>::success(std::move(m));
}

Result<std::vector<Node>> AfpSource::search(const std::string& query,
                                            const Node& scope,
                                            std::size_t max_results) {
  auto listed = list(scope, ListOptions{false, 0, max_results});
  if (!listed.ok()) return Result<std::vector<Node>>::failure(listed.error);
  std::vector<Node> out;
  for (const auto& n : listed.value.entries) {
    if (query.empty() || n.name.find(query) != std::string::npos) {
      out.push_back(n);
      if (out.size() >= max_results) break;
    }
  }
  return Result<std::vector<Node>>::success(std::move(out));
}

Result<std::vector<std::uint8_t>> AfpSource::read_range(
    const Node& node, std::uint64_t offset, std::size_t length) {
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<std::vector<std::uint8_t>>::failure(norm.error);
  json req{{"op", "read_range"}, {"path", norm.value}, {"offset", offset}, {"length", length}};
  auto res = afp_ipc::send_and_receive(socket_path_, {req.dump(), {}});
  if (!res.ok()) return Result<std::vector<std::uint8_t>>::failure(res.error);
  json resp = json::parse(res.value.json_control, nullptr, false);
  if (resp.is_discarded()) {
    return Result<std::vector<std::uint8_t>>::failure(
        Error::make(ErrorCode::ProtocolError, "Malformed JSON from AFP helper"));
  }
  Error e = parse_helper_error(resp);
  if (!e.ok()) return Result<std::vector<std::uint8_t>>::failure(e);
  return Result<std::vector<std::uint8_t>>::success(std::move(res.value.binary_data));
}

Error AfpSource::download(const Node& node, const std::string& local_dest_path,
                          ProgressCallback progress) {
  auto meta = stat(node);
  if (!meta.ok()) return meta.error;
  std::ofstream ofs(local_dest_path, std::ios::binary | std::ios::trunc);
  if (!ofs) return Error::make(ErrorCode::IoError, "Cannot open destination file");
  std::uint64_t off = 0;
  const std::size_t kChunk = 65536;
  while (off < meta.value.node.size) {
    auto r = read_range(node, off, kChunk);
    if (!r.ok()) return r.error;
    if (r.value.empty()) break;
    ofs.write(reinterpret_cast<const char*>(r.value.data()),
              static_cast<std::streamsize>(r.value.size()));
    off += r.value.size();
    if (progress && !progress(ProgressInfo{off, meta.value.node.size, node.name})) {
      return Error::make(ErrorCode::Cancelled, "AFP download cancelled");
    }
  }
  return ofs.good() ? Error::success()
                    : Error::make(ErrorCode::IoError, "Write failed");
}

Error AfpSource::upload_save(const Node& target_dir,
                             const std::string& file_name,
                             const std::vector<std::uint8_t>& data,
                             bool overwrite, ProgressCallback progress) {
  auto name_ok = validate_single_filename(file_name);
  if (!name_ok.ok()) return name_ok.error;
  auto dir_norm = normalize_relative_path(target_dir.id);
  if (!dir_norm.ok()) return dir_norm.error;
  std::string rel = dir_norm.value.empty() ? file_name : (dir_norm.value + "/" + file_name);
  json req{
      {"op", "write_save"},
      {"path", rel},
      {"overwrite", overwrite},
  };
  auto res = afp_ipc::send_and_receive(socket_path_, {req.dump(), data});
  if (!res.ok()) return res.error;
  json resp = json::parse(res.value.json_control, nullptr, false);
  if (resp.is_discarded()) {
    return Error::make(ErrorCode::ProtocolError, "Malformed JSON from AFP helper");
  }
  Error e = parse_helper_error(resp);
  if (e.ok() && progress) {
    progress(ProgressInfo{data.size(), data.size(), file_name});
  }
  return e;
}

}  // namespace cratebridge
