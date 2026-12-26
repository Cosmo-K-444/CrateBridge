#include "smb/smb_source.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>

#include <smb2/smb2.h>
#include <smb2/libsmb2.h>

#include "core/logger.hpp"
#include "core/path_safety.hpp"

namespace cratebridge {

namespace {

std::string to_smb_path(const std::string& normalized) {
  std::string p = normalized;
  std::replace(p.begin(), p.end(), '/', '\\');
  return p;
}

}  // namespace

SmbSource::~SmbSource() { disconnect(); }

bool SmbSource::is_smb1_error_message(const std::string& msg) {
  std::string lower = msg;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lower.find("smb1") != std::string::npos ||
         lower.find("dialect") != std::string::npos ||
         lower.find("nt lm 0.12") != std::string::npos ||
         lower.find("protocol not supported") != std::string::npos;
}

std::string SmbSource::format_errno_message(int rc, const char* libsmb2_msg) {
  std::string raw = (libsmb2_msg && libsmb2_msg[0] != '\0') ? std::string(libsmb2_msg) : std::string{};
  int errnum = 0;
  if (rc < 0) {
    errnum = -rc;
  } else {
    const std::string prefix = "Unknown error -";
    std::size_t pos = raw.find(prefix);
    if (pos != std::string::npos) {
      std::size_t start = pos + prefix.size();
      std::size_t end = start;
      while (end < raw.size() && std::isdigit(static_cast<unsigned char>(raw[end]))) {
        ++end;
      }
      if (end > start) {
        errnum = std::atoi(raw.substr(start, end - start).c_str());
      }
    }
  }
  bool is_unknown_neg = (raw.find("Unknown error -") != std::string::npos) || raw.empty();
  if (errnum > 0 && is_unknown_neg) {
    const char* s = std::strerror(errnum);
    if (s && s[0] != '\0') {
      return std::string(s) + " (" + std::to_string(errnum) + ")";
    }
    return "errno " + std::to_string(errnum);
  }
  return raw.empty() ? ("SMB error " + std::to_string(rc)) : raw;
}

CapabilityFlags SmbSource::capabilities() const {
  return CapabilityFlags::Browse | CapabilityFlags::RangeRead |
         CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache |
         CapabilityFlags::SaveWithOverwrite | CapabilityFlags::ShareDiscovery;
}

Error SmbSource::connect(const SourceProfile& profile,
                         const ConnectionCredentials& creds) {
  disconnect();
  if (profile.host.empty() || profile.share.empty()) {
    return Error::make(ErrorCode::InvalidPath, "SMB host and share are required");
  }
  label_ = profile.label.empty() ? (profile.host + "/" + profile.share) : profile.label;
  share_ = profile.share;

  ctx_ = smb2_init_context();
  if (!ctx_) {
    return Error::make(ErrorCode::IoError, "Failed to initialize libsmb2 context");
  }

  smb2_set_security_mode(ctx_, SMB2_NEGOTIATE_SIGNING_ENABLED);
  if (profile.require_encryption) {
    smb2_set_seal(ctx_, 1);
  }
  if (!creds.guest) {
    smb2_set_user(ctx_, creds.username.c_str());
    smb2_set_password(ctx_, creds.password.c_str());
    Logger::instance().register_secret(creds.password);
  } else {
    smb2_set_user(ctx_, "guest");
    smb2_set_password(ctx_, "");
  }

  auth_ = AuthState::SigningIn;
  const char* user_arg = creds.guest ? "guest" : creds.username.c_str();
  int rc = smb2_connect_share(ctx_, profile.host.c_str(), profile.share.c_str(), user_arg);
  if (rc < 0) {
    std::string err = format_errno_message(rc, smb2_get_error(ctx_));
    Logger::instance().log(LogLevel::Error, "smb",
                           "connect failed host=" + profile.host + " share=" + profile.share +
                               " err=" + err);
    disconnect();
    if (is_smb1_error_message(err)) {
      return Error::make(ErrorCode::Smb1Refused,
                         "SMB1-only server refused. CrateBridge requires SMB2/3.");
    }
    return Error::make(ErrorCode::Unreachable, err, true, label_, "connect");
  }

  auth_ = AuthState::Ready;
  Logger::instance().log(LogLevel::Info, "smb",
                         "connected SMB2/3 host=" + profile.host + " share=" + profile.share);
  return Error::success();
}

void SmbSource::disconnect() {
  if (ctx_) {
    smb2_disconnect_share(ctx_);
    smb2_destroy_context(ctx_);
    ctx_ = nullptr;
  }
  auth_ = AuthState::SignedOut;
}

Result<ListResult> SmbSource::list(const Node& node, const ListOptions& options) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::AuthFailed, "SMB source not connected"));
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<ListResult>::failure(norm.error);

  smb2dir* dir = smb2_opendir(ctx_, to_smb_path(norm.value).c_str());
  if (!dir) {
    std::string err = format_errno_message(0, smb2_get_error(ctx_));
    return Result<ListResult>::failure(
        Error::make(ErrorCode::IoError, err, true, label_, "list"));
  }

  std::vector<Node> all;
  smb2dirent* ent = nullptr;
  while ((ent = smb2_readdir(ctx_, dir)) != nullptr) {
    std::string name = ent->name ? ent->name : "";
    if (name.empty() || name == "." || name == "..") continue;
    bool hidden = name[0] == '.';
    if (hidden && !options.show_hidden) continue;

    Node n;
    n.name = name;
    n.parent_id = norm.value;
    n.id = norm.value.empty() ? name : (norm.value + "/" + name);
    n.hidden = hidden;
    n.kind = (ent->st.smb2_type == SMB2_TYPE_DIRECTORY) ? NodeKind::Directory : NodeKind::File;
    n.size = ent->st.smb2_size;
    n.modified_unix = static_cast<std::int64_t>(ent->st.smb2_mtime);
    all.push_back(std::move(n));
  }
  smb2_closedir(ctx_, dir);

  ListResult res;
  std::size_t start = std::min(options.offset, all.size());
  std::size_t end = std::min(start + options.limit, all.size());
  res.entries.assign(all.begin() + static_cast<std::ptrdiff_t>(start),
                     all.begin() + static_cast<std::ptrdiff_t>(end));
  res.has_more = end < all.size();
  return Result<ListResult>::success(std::move(res));
}

Result<NodeMetadata> SmbSource::stat(const Node& node) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Result<NodeMetadata>::failure(
        Error::make(ErrorCode::AuthFailed, "SMB source not connected"));
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<NodeMetadata>::failure(norm.error);

  struct smb2_stat_64 st{};
  int src_rc = smb2_stat(ctx_, to_smb_path(norm.value).c_str(), &st);
  if (src_rc < 0) {
    std::string err = format_errno_message(src_rc, smb2_get_error(ctx_));
    return Result<NodeMetadata>::failure(
        Error::make(ErrorCode::NotFound, err, false, label_, "stat"));
  }
  NodeMetadata meta;
  meta.node = node;
  meta.node.kind = (st.smb2_type == SMB2_TYPE_DIRECTORY) ? NodeKind::Directory : NodeKind::File;
  meta.node.size = st.smb2_size;
  meta.node.modified_unix = static_cast<std::int64_t>(st.smb2_mtime);
  return Result<NodeMetadata>::success(std::move(meta));
}

Result<std::vector<Node>> SmbSource::search(const std::string& query,
                                            const Node& scope,
                                            std::size_t max_results) {
  // Bounded local listing search within scope (server-side search not used).
  auto res = list(scope, ListOptions{false, 0, max_results});
  if (!res.ok()) return Result<std::vector<Node>>::failure(res.error);
  std::string q = query;
  std::transform(q.begin(), q.end(), q.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::vector<Node> matches;
  for (const auto& n : res.value.entries) {
    std::string lower = n.name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (q.empty() || lower.find(q) != std::string::npos) {
      matches.push_back(n);
      if (matches.size() >= max_results) break;
    }
  }
  return Result<std::vector<Node>>::success(std::move(matches));
}

Result<std::vector<std::uint8_t>> SmbSource::read_range(
    const Node& node, std::uint64_t offset, std::size_t length) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Result<std::vector<std::uint8_t>>::failure(
        Error::make(ErrorCode::AuthFailed, "SMB source not connected"));
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return Result<std::vector<std::uint8_t>>::failure(norm.error);

  smb2fh* fh = smb2_open(ctx_, to_smb_path(norm.value).c_str(), O_RDONLY);
  if (!fh) {
    std::string err = format_errno_message(0, smb2_get_error(ctx_));
    return Result<std::vector<std::uint8_t>>::failure(
        Error::make(ErrorCode::NotFound, err, true, label_, "read_range"));
  }

  std::vector<std::uint8_t> out(length);
  std::size_t total_read = 0;
  while (total_read < length) {
    std::uint32_t chunk = static_cast<std::uint32_t>(
        std::min<std::size_t>(length - total_read, 65536));
    int n = smb2_pread(ctx_, fh, out.data() + total_read, chunk,
                       offset + total_read);
    if (n < 0) {
      smb2_close(ctx_, fh);
      return Result<std::vector<std::uint8_t>>::failure(
          Error::make(ErrorCode::IoError, "SMB pread failed", true, label_, "read_range"));
    }
    if (n == 0) break;
    total_read += static_cast<std::size_t>(n);
  }
  smb2_close(ctx_, fh);
  out.resize(total_read);
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Error SmbSource::download(const Node& node, const std::string& local_dest_path,
                          ProgressCallback progress) {
  auto meta = stat(node);
  if (!meta.ok()) return meta.error;
  std::ofstream ofs(local_dest_path, std::ios::binary | std::ios::trunc);
  if (!ofs) return Error::make(ErrorCode::IoError, "Cannot open destination file");

  std::uint64_t offset = 0;
  const std::size_t kChunk = 65536;
  while (offset < meta.value.node.size) {
    auto r = read_range(node, offset, kChunk);
    if (!r.ok()) return r.error;
    if (r.value.empty()) break;
    ofs.write(reinterpret_cast<const char*>(r.value.data()),
              static_cast<std::streamsize>(r.value.size()));
    if (!ofs) return Error::make(ErrorCode::IoError, "Failed writing destination");
    offset += r.value.size();
    if (progress && !progress(ProgressInfo{offset, meta.value.node.size, node.name})) {
      return Error::make(ErrorCode::Cancelled, "Download cancelled");
    }
  }
  return Error::success();
}

Error SmbSource::upload_save(const Node& target_dir,
                             const std::string& file_name,
                             const std::vector<std::uint8_t>& data,
                             bool overwrite, ProgressCallback progress) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto name_ok = validate_single_filename(file_name);
  if (!name_ok.ok()) return name_ok.error;
  auto dir_norm = normalize_relative_path(target_dir.id);
  if (!dir_norm.ok()) return dir_norm.error;

  std::string rel = dir_norm.value.empty() ? file_name : (dir_norm.value + "/" + file_name);
  std::string smb_path = to_smb_path(rel);

  int flags = O_WRONLY | O_CREAT | (overwrite ? O_TRUNC : O_EXCL);
  smb2fh* fh = smb2_open(ctx_, smb_path.c_str(), flags);
  if (!fh) {
    std::string err = format_errno_message(0, smb2_get_error(ctx_));
    if (!overwrite && err.find("EXISTS") != std::string::npos) {
      return Error::make(ErrorCode::AlreadyExists, "Remote file already exists");
    }
    return Error::make(ErrorCode::PermissionDenied, err, false, label_, "upload_save");
  }

  std::uint64_t written = 0;
  while (written < data.size()) {
    std::uint32_t chunk = static_cast<std::uint32_t>(
        std::min<std::size_t>(data.size() - written, 65536));
    int n = smb2_pwrite(ctx_, fh, data.data() + written, chunk, written);
    if (n <= 0) {
      smb2_close(ctx_, fh);
      return Error::make(ErrorCode::IoError, "SMB pwrite failed", true, label_, "upload_save");
    }
    written += static_cast<std::uint64_t>(n);
    if (progress && !progress(ProgressInfo{written, data.size(), file_name})) {
      smb2_close(ctx_, fh);
      return Error::make(ErrorCode::Cancelled, "Save cancelled");
    }
  }
  smb2_close(ctx_, fh);
  return Error::success();
}

}  // namespace cratebridge
