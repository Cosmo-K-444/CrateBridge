#include "smb/smb_source.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <vector>
#if !defined(_WIN32)
#include <poll.h>
#include <unistd.h>
#endif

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

Error SmbSource::read_to_file(const Node& node, const std::string& local_dest_path,
                              std::uint64_t known_size) {
#if defined(_WIN32)
  (void)known_size;
  return download(node, local_dest_path, nullptr);
#else
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return norm.error;

  smb2fh* fh = smb2_open(ctx_, to_smb_path(norm.value).c_str(), O_RDONLY);
  if (!fh) {
    std::string err = format_errno_message(0, smb2_get_error(ctx_));
    return Error::make(ErrorCode::NotFound, err, true, label_, "read_to_file");
  }

  std::uint64_t total_size = (known_size > 0) ? known_size : node.size;
  if (total_size == 0) {
    struct smb2_stat_64 st{};
    if (smb2_fstat(ctx_, fh, &st) == 0 && st.smb2_size > 0) {
      total_size = static_cast<std::uint64_t>(st.smb2_size);
    }
  }

  int local_fd = ::open(local_dest_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (local_fd < 0) {
    int e = errno;
    smb2_close(ctx_, fh);
    return Error::make(ErrorCode::IoError,
                       std::string("Cannot open staging temp file: ") + std::strerror(e),
                       false, label_, "read_to_file");
  }

  if (total_size == 0) {
    ::close(local_fd);
    smb2_close(ctx_, fh);
    return Error::success();
  }

  const std::uint32_t max_read = smb2_get_max_read_size(ctx_);
  constexpr std::uint32_t kMinChunk = 64u * 1024u;
  constexpr std::uint32_t kMaxChunk = 1024u * 1024u;
  const std::uint32_t chunk_size =
      std::clamp((max_read == 0) ? kMinChunk : max_read, kMinChunk, kMaxChunk);
  constexpr std::size_t kMaxInFlight = 6;

  struct ReadSlot {
    bool active = false;
    std::uint64_t offset = 0;
    std::uint32_t requested = 0;
    std::uint32_t got = 0;
    bool completed = false;
    bool failed = false;
    bool eof = false;
    std::string err_msg;
    std::vector<std::uint8_t> buf;
    int local_fd = -1;
    std::size_t* in_flight = nullptr;
  };

  auto on_read_cb = [](struct smb2_context* smb2, int status,
                       void* /*command_data*/, void* cb_data) {
    auto* slot = static_cast<ReadSlot*>(cb_data);
    slot->completed = true;
    if (slot->in_flight && *slot->in_flight > 0) {
      --(*slot->in_flight);
    }
    if (status < 0) {
      slot->failed = true;
      slot->err_msg = format_errno_message(status, smb2 ? smb2_get_error(smb2) : nullptr);
      return;
    }
    if (status == 0) {
      slot->eof = true;
      slot->got = 0;
      return;
    }
    if (slot->local_fd < 0) {
      return;
    }
    const std::size_t to_write = static_cast<std::size_t>(status);
    std::size_t written = 0;
    while (written < to_write) {
      ssize_t w = ::pwrite(slot->local_fd,
                           slot->buf.data() + written,
                           to_write - written,
                           static_cast<off_t>(slot->offset + written));
      if (w < 0) {
        if (errno == EINTR) continue;
        slot->failed = true;
        slot->err_msg = std::string("pwrite failed: ") + std::strerror(errno);
        return;
      }
      written += static_cast<std::size_t>(w);
    }
    slot->got = static_cast<std::uint32_t>(status);
  };

  std::vector<ReadSlot> slots(kMaxInFlight);
  std::size_t in_flight = 0;
  for (auto& s : slots) {
    s.buf.resize(chunk_size);
    s.local_fd = local_fd;
    s.in_flight = &in_flight;
  }

  std::uint64_t next_offset = 0;
  bool any_error = false;
  bool saw_eof = false;
  std::string first_error;

  auto submit_slot = [&](ReadSlot& s, std::uint64_t off, std::uint32_t len) -> bool {
    s.active = true;
    s.completed = false;
    s.failed = false;
    s.eof = false;
    s.err_msg.clear();
    s.offset = off;
    s.requested = len;
    s.got = 0;
    ++in_flight;
    int rc = smb2_pread_async(ctx_, fh, s.buf.data(), len, off, on_read_cb, &s);
    if (rc < 0) {
      --in_flight;
      s.active = false;
      any_error = true;
      first_error = format_errno_message(rc, smb2_get_error(ctx_));
      return false;
    }
    return true;
  };

  while (!any_error) {
    // Reap completed slots; re-submit remainder on short reads.
    for (auto& s : slots) {
      if (!s.active || !s.completed) continue;
      if (s.failed) {
        any_error = true;
        first_error = s.err_msg.empty() ? "SMB async pread failed" : s.err_msg;
        s.active = false;
        break;
      }
      if (s.eof) {
        saw_eof = true;
        s.active = false;
        continue;
      }
      if (s.got < s.requested) {
        const std::uint64_t rem_off = s.offset + s.got;
        const std::uint32_t rem_len = s.requested - s.got;
        if (!submit_slot(s, rem_off, rem_len)) break;
        continue;
      }
      s.active = false;
    }
    if (any_error) break;

    // Refill pipeline up to kMaxInFlight.
    if (!saw_eof) {
      for (auto& s : slots) {
        if (s.active) continue;
        if (next_offset >= total_size) break;
        std::uint32_t len = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(total_size - next_offset, chunk_size));
        if (!submit_slot(s, next_offset, len)) break;
        next_offset += len;
      }
    }
    if (any_error) break;
    if (in_flight == 0) {
      if (next_offset >= total_size || saw_eof) break;
    }

    int smb_fd = static_cast<int>(smb2_get_fd(ctx_));
    if (smb_fd < 0) {
      any_error = true;
      first_error = "Invalid libsmb2 socket descriptor";
      break;
    }
    struct pollfd pfd{};
    pfd.fd = smb_fd;
    pfd.events = static_cast<short>(smb2_which_events(ctx_));
    int prc = ::poll(&pfd, 1, 15000);
    if (prc < 0) {
      if (errno == EINTR) continue;
      any_error = true;
      first_error = std::string("poll failed: ") + std::strerror(errno);
      break;
    }
    if (prc == 0) {
      any_error = true;
      first_error = "Timed out waiting for SMB read response";
      break;
    }
    if (smb2_service(ctx_, pfd.revents) < 0) {
      any_error = true;
      first_error = format_errno_message(0, smb2_get_error(ctx_));
      break;
    }
  }

  if (any_error) {
    for (auto& s : slots) {
      s.local_fd = -1;
    }
  }
  smb2_close(ctx_, fh);
  ::close(local_fd);

  if (any_error) {
    return Error::make(ErrorCode::IoError,
                       first_error.empty() ? "SMB async read failed" : first_error,
                       true, label_, "read_to_file");
  }
  return Error::success();
#endif
}

namespace {

Error map_smb_open_error(const std::string& err, bool overwrite,
                         const std::string& label, const std::string& op) {
  std::string upper = err;
  std::transform(upper.begin(), upper.end(), upper.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  if (!overwrite && (upper.find("EXISTS") != std::string::npos ||
                     upper.find("COLLISION") != std::string::npos)) {
    return Error::make(ErrorCode::AlreadyExists, "Remote file already exists", false, label, op);
  }
  if (upper.find("ACCESS_DENIED") != std::string::npos ||
      upper.find("PERMISSION") != std::string::npos ||
      upper.find("LOGON") != std::string::npos ||
      upper.find("READ_ONLY") != std::string::npos ||
      upper.find("WRITE_PROTECT") != std::string::npos) {
    return Error::make(ErrorCode::PermissionDenied, err, false, label, op);
  }
  if (upper.find("NOT_FOUND") != std::string::npos ||
      upper.find("NO SUCH") != std::string::npos ||
      upper.find("NO_SUCH") != std::string::npos ||
      upper.find("BAD_NETWORK") != std::string::npos ||
      upper.find("OBJECT_PATH") != std::string::npos ||
      upper.find("OBJECT_NAME") != std::string::npos) {
    return Error::make(ErrorCode::NotFound, err, false, label, op);
  }
  return Error::make(ErrorCode::IoError, err, true, label, op);
}

}  // namespace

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
    return map_smb_open_error(err, overwrite, label_, "upload_save");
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

Error SmbSource::upload_from_file(const Node& target_dir,
                                  const std::string& file_name,
                                  const std::string& local_src_path,
                                  bool overwrite) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto name_ok = validate_single_filename(file_name);
  if (!name_ok.ok()) return name_ok.error;
  auto dir_norm = normalize_relative_path(target_dir.id);
  if (!dir_norm.ok()) return dir_norm.error;

  std::error_code ec;
  std::uint64_t expected_size = std::filesystem::file_size(local_src_path, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot stat staged file for upload");
  }

  std::ifstream ifs(local_src_path, std::ios::binary);
  if (!ifs) {
    return Error::make(ErrorCode::IoError, "Cannot open staged file for upload");
  }

  std::string rel = dir_norm.value.empty() ? file_name : (dir_norm.value + "/" + file_name);
  std::string smb_path = to_smb_path(rel);

  struct smb2_stat_64 existing_st{};
  bool target_exists = (smb2_stat(ctx_, smb_path.c_str(), &existing_st) == 0);
  if (target_exists && !overwrite) {
    return Error::make(ErrorCode::AlreadyExists, "Remote file already exists",
                       false, label_, "upload_from_file");
  }

  // APPROVED EXCEPTION: scoped .cb_tmp temp file write + size verify + rename
  // strictly for CrateBridge's own .cb_tmp temp files (and cleanup of failed
  // .cb_tmp files only). Never deletes or renames non-.cb_tmp remote files.
  auto is_cb_tmp = [](const std::string& p) {
    static constexpr const char* kSuffix = ".cb_tmp";
    static constexpr std::size_t kLen = 7;
    return p.size() >= kLen && p.compare(p.size() - kLen, kLen, kSuffix) == 0;
  };
  auto cleanup_cb_tmp = [&](const std::string& tmp_p) {
    if (is_cb_tmp(tmp_p)) {
      smb2_unlink(ctx_, tmp_p.c_str());
    }
  };
  auto stream_to_handle = [&](smb2fh* fh, std::ifstream& stream) -> Error {
    std::vector<std::uint8_t> buf(65536);
    std::uint64_t offset = 0;
    stream.clear();
    stream.seekg(0, std::ios::beg);
    while (stream) {
      stream.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
      std::streamsize got = stream.gcount();
      if (got <= 0) break;
      std::size_t sent = 0;
      while (sent < static_cast<std::size_t>(got)) {
        int n = smb2_pwrite(ctx_, fh, buf.data() + sent,
                            static_cast<std::uint32_t>(got - sent),
                            offset + sent);
        if (n <= 0) {
          std::string err = format_errno_message(n, smb2_get_error(ctx_));
          return Error::make(ErrorCode::IoError, "SMB pwrite failed: " + err,
                             true, label_, "upload_from_file");
        }
        sent += static_cast<std::size_t>(n);
      }
      offset += static_cast<std::uint64_t>(got);
    }
    struct smb2_stat_64 st{};
    if (smb2_fstat(ctx_, fh, &st) == 0 && st.smb2_size != expected_size) {
      return Error::make(ErrorCode::IoError, "SMB upload size mismatch",
                         true, label_, "upload_from_file");
    }
    return Error::success();
  };

  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  std::string tmp_smb_path = smb_path + "." + std::to_string(stamp) + ".cb_tmp";
  smb2fh* tmp_fh = smb2_open(ctx_, tmp_smb_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
  if (!tmp_fh) {
    std::string err = format_errno_message(0, smb2_get_error(ctx_));
    return map_smb_open_error(err, overwrite, label_, "upload_from_file");
  }

  Error werr = stream_to_handle(tmp_fh, ifs);
  smb2_close(ctx_, tmp_fh);
  if (!werr.ok()) {
    cleanup_cb_tmp(tmp_smb_path);
    return werr;
  }

  int ren_rc = is_cb_tmp(tmp_smb_path)
                   ? smb2_rename(ctx_, tmp_smb_path.c_str(), smb_path.c_str())
                   : -EINVAL;
  if (ren_rc == 0) {
    return Error::success();
  }

  std::string ren_err = format_errno_message(ren_rc, smb2_get_error(ctx_));
  std::string ren_upper = ren_err;
  std::transform(ren_upper.begin(), ren_upper.end(), ren_upper.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  bool collision = (ren_rc == -EEXIST) ||
                   (ren_upper.find("EXISTS") != std::string::npos) ||
                   (ren_upper.find("COLLISION") != std::string::npos);
  if (overwrite && target_exists && collision) {
    // libsmb2's smb2_rename sets replace_if_exist=0; after .cb_tmp succeeded and
    // verified size, stream directly into the existing target without deleting it.
    smb2fh* dst_fh = smb2_open(ctx_, smb_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
    if (!dst_fh) {
      cleanup_cb_tmp(tmp_smb_path);
      std::string err = format_errno_message(0, smb2_get_error(ctx_));
      return map_smb_open_error(err, overwrite, label_, "upload_from_file");
    }
    Error ow_err = stream_to_handle(dst_fh, ifs);
    smb2_close(ctx_, dst_fh);
    cleanup_cb_tmp(tmp_smb_path);
    return ow_err;
  }

  cleanup_cb_tmp(tmp_smb_path);
  return Error::make(ErrorCode::IoError, "SMB finalize rename failed: " + ren_err,
                     true, label_, "upload_from_file");
}

Error SmbSource::create_directory(const Node& parent_dir, const std::string& dir_name) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto name_ok = validate_single_filename(dir_name);
  if (!name_ok.ok()) return name_ok.error;
  auto dir_norm = normalize_relative_path(parent_dir.id);
  if (!dir_norm.ok()) return dir_norm.error;

  std::string rel = dir_norm.value.empty() ? dir_name : (dir_norm.value + "/" + dir_name);
  std::string smb_path = to_smb_path(rel);
  int rc = smb2_mkdir(ctx_, smb_path.c_str());
  if (rc < 0) {
    std::string err = format_errno_message(rc, smb2_get_error(ctx_));
    std::string upper = err;
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (upper.find("EXISTS") != std::string::npos ||
        upper.find("COLLISION") != std::string::npos) {
      return Error::success();
    }
    return map_smb_open_error(err, false, label_, "create_directory");
  }
  return Error::success();
}

Error SmbSource::unlink_file(const Node& node) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok() || norm.value.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Invalid SMB unlink target");
  }
  int rc = smb2_unlink(ctx_, to_smb_path(norm.value).c_str());
  if (rc < 0) {
    if (rc == -ENOENT) return Error::make(ErrorCode::NotFound, "Remote file not found");
    std::string err = format_errno_message(rc, smb2_get_error(ctx_));
    return map_smb_open_error(err, true, label_, "unlink_file");
  }
  return Error::success();
}

Error SmbSource::remove_directory(const Node& node) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok() || norm.value.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Invalid SMB rmdir target");
  }
  int rc = smb2_rmdir(ctx_, to_smb_path(norm.value).c_str());
  if (rc < 0) {
    if (rc == -ENOENT) return Error::make(ErrorCode::NotFound, "Remote directory not found");
    std::string err = format_errno_message(rc, smb2_get_error(ctx_));
    return map_smb_open_error(err, true, label_, "remove_directory");
  }
  return Error::success();
}

Error SmbSource::rename_path(const Node& old_node, const std::string& new_rel_path) {
  if (!ctx_ || auth_ != AuthState::Ready) {
    return Error::make(ErrorCode::AuthFailed, "SMB source not connected");
  }
  auto old_norm = normalize_relative_path(old_node.id);
  auto new_norm = normalize_relative_path(new_rel_path);
  if (!old_norm.ok() || old_norm.value.empty() || !new_norm.ok() || new_norm.value.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Invalid SMB rename path");
  }
  const std::string old_smb = to_smb_path(old_norm.value);
  const std::string new_smb = to_smb_path(new_norm.value);
  int rc = smb2_rename(ctx_, old_smb.c_str(), new_smb.c_str());
  if (rc == 0) return Error::success();
  if (rc == -ENOENT) return Error::make(ErrorCode::NotFound, "Rename source not found");

  std::string err = format_errno_message(rc, smb2_get_error(ctx_));
  std::string upper = err;
  std::transform(upper.begin(), upper.end(), upper.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  const bool collision = (rc == -EEXIST) ||
                         (upper.find("EXISTS") != std::string::npos) ||
                         (upper.find("COLLISION") != std::string::npos);
  if (collision) {
    // Match POSIX rename overwrite semantics when destination is an existing non-dir file.
    struct smb2_stat_64 st{};
    if (smb2_stat(ctx_, new_smb.c_str(), &st) == 0 && st.smb2_type != SMB2_TYPE_DIRECTORY) {
      if (smb2_unlink(ctx_, new_smb.c_str()) == 0) {
        int rc2 = smb2_rename(ctx_, old_smb.c_str(), new_smb.c_str());
        if (rc2 == 0) return Error::success();
        err = format_errno_message(rc2, smb2_get_error(ctx_));
      }
    }
  }
  return map_smb_open_error(err, true, label_, "rename_path");
}

}  // namespace cratebridge
