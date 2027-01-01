#include "local/local_source.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#if defined(__linux__)
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

#include "core/path_safety.hpp"

namespace cratebridge {

namespace fs = std::filesystem;

namespace {

bool is_system_folder_name(const std::string& name) {
  return name == "$RECYCLE.BIN" || name == "System Volume Information" ||
         name == ".Spotlight-V100" || name == ".Trashes" ||
         name == "lost+found" || name == ".fseventsd";
}

std::int64_t file_time_to_unix(const fs::file_time_type& ft) {
  using namespace std::chrono;
  auto sctp = time_point_cast<system_clock::duration>(
      ft - fs::file_time_type::clock::now() + system_clock::now());
  return duration_cast<seconds>(sctp.time_since_epoch()).count();
}

}  // namespace

LocalSource::LocalSource(std::string explicit_root, std::string label)
    : root_path_(std::move(explicit_root)), label_(std::move(label)) {}

std::vector<LocalDriveInfo> LocalSource::discover_drives(bool include_system) {
  std::vector<LocalDriveInfo> drives;
#if defined(__linux__)
  struct stat root_st{};
  const bool have_root_st = (::stat("/", &root_st) == 0);
  auto is_distinct_mount = [&](const char* p) -> bool {
    std::error_code ec;
    if (!fs::exists(p, ec) || !fs::is_directory(p, ec)) return false;
    struct stat st{};
    if (::stat(p, &st) != 0) return false;
    if (have_root_st && st.st_dev == root_st.st_dev) return false;
    return true;
  };
  std::set<std::string> seen_canon;
  auto add_candidate = [&](const std::string& label, const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || !fs::is_directory(path, ec)) return;
    fs::path canon = fs::weakly_canonical(path, ec);
    std::string key = ec ? path : canon.string();
    if (!seen_canon.insert(key).second) return;

    LocalDriveInfo info;
    info.label = label;
    info.mount_path = path;
    info.present = true;
    info.volume_id = (path == "/storage" || path == "/nvme")
                         ? std::string("user")
                         : ((path == "/synths") ? std::string("system") : label);
    struct statvfs vfs{};
    const bool ro_vfs = (::statvfs(path.c_str(), &vfs) == 0 && (vfs.f_flag & ST_RDONLY) != 0);
    const bool no_write = (::access(path.c_str(), W_OK | X_OK) != 0);
    info.read_only = ro_vfs || no_write;
    info.allow_tag_sidecar = !info.read_only && (path != "/media/CrateBridge");
    auto sp = fs::space(path, ec);
    if (!ec) {
      info.has_space_info = true;
      info.free_bytes = sp.available;
      info.total_bytes = sp.capacity;
    }
    drives.push_back(std::move(info));
  };

  // Scan dynamic MPC/Linux mount roots (/media/*, /mnt/*, and /storage).
  auto scan_parent = [&](const char* parent_path) {
    std::error_code ec;
    if (!fs::exists(parent_path, ec) || !fs::is_directory(parent_path, ec)) return;
    fs::directory_iterator it(parent_path, fs::directory_options::skip_permission_denied, ec);
    if (ec) return;
    fs::directory_iterator end;
    while (it != end) {
      std::error_code iec;
      const fs::path p = it->path();
      if (fs::is_directory(p, iec) && !iec) {
        std::string name = p.filename().string();
        if (!name.empty() && name[0] != '.' && name != "CrateBridge") {
          add_candidate(name, p.string());
        }
      }
      it.increment(iec);
      if (iec) break;
    }
  };
  scan_parent("/media");
  scan_parent("/mnt");
  if (is_distinct_mount("/nvme")) {
    add_candidate("User", "/nvme");
  }
  if (is_distinct_mount("/storage")) {
    add_candidate("User", "/storage");
  }
  if (include_system && is_distinct_mount("/synths")) {
    add_candidate("System", "/synths");
  }

  // Also check legacy fixed MPC paths (deduplicated via canonical path).
  struct Candidate { const char* label; const char* path; };
  const Candidate legacy[] = {
      {"User", "/media/az01-internal"},
      {"SD Card", "/media/az01-sd"},
      {"USB / External", "/media/az01-usb"},
      {"NVMe", "/media/az01-nvme"},
  };
  for (const auto& c : legacy) {
    if (is_distinct_mount(c.path)) {
      add_candidate(c.label, c.path);
    }
  }
#else
  LocalDriveInfo host;
  host.label = "Host Current Directory";
  std::error_code ec;
  host.mount_path = fs::current_path(ec).string();
  host.present = !ec && !host.mount_path.empty();
  if (host.present) {
    auto sp = fs::space(host.mount_path, ec);
    if (!ec) {
      host.has_space_info = true;
      host.free_bytes = sp.available;
      host.total_bytes = sp.capacity;
    }
  }
  drives.push_back(std::move(host));
#endif
  return drives;
}

CapabilityFlags LocalSource::capabilities() const {
  return CapabilityFlags::Browse | CapabilityFlags::RangeRead |
         CapabilityFlags::SearchLocalIndex | CapabilityFlags::OfflineCache;
}

Error LocalSource::connect(const SourceProfile& profile,
                           const ConnectionCredentials&) {
  std::string target = root_path_.empty() ? profile.share : root_path_;
  if (!profile.label.empty() && root_path_.empty()) label_ = profile.label;
  if (target.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Local source root path is empty");
  }
  std::error_code ec;
  if (!fs::exists(target, ec) || !fs::is_directory(target, ec)) {
    return Error::make(ErrorCode::NotFound, "Local drive/folder not present");
  }
  fs::path canon = fs::weakly_canonical(target, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Cannot canonicalize local root path");
  }
  root_path_ = target;
  canonical_root_ = canon.string();
  auth_ = AuthState::Ready;
  return Error::success();
}

void LocalSource::disconnect() { auth_ = AuthState::SignedOut; }

Result<std::string> LocalSource::resolve_node_path(const Node& node) const {
  if (auth_ != AuthState::Ready || canonical_root_.empty()) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::AuthFailed, "Local source not connected"));
  }
  auto norm = normalize_relative_path(node.id);
  if (!norm.ok()) return norm;
  fs::path full = norm.value.empty() ? fs::path(canonical_root_)
                                     : (fs::path(canonical_root_) / fs::path(norm.value));
  std::error_code ec;
  fs::path canon = fs::weakly_canonical(full, ec);
  if (ec) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::IoError, "Cannot resolve local path"));
  }
  if (!is_within_root(canonical_root_, canon.string())) {
    if (!follow_external_symlinks_) {
      return Result<std::string>::failure(
          Error::make(ErrorCode::InvalidPath, "Path escapes selected drive root"));
    }
  }
  return Result<std::string>::success(canon.string());
}

Result<ListResult> LocalSource::list(const Node& node, const ListOptions& options) {
  auto resolved = resolve_node_path(node);
  if (!resolved.ok()) return Result<ListResult>::failure(resolved.error);

  std::error_code ec;
  if (!fs::exists(resolved.value, ec)) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::DeviceRemoved, "Drive or folder no longer present", true));
  }
  if (!fs::is_directory(resolved.value, ec)) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::InvalidPath, "Node is not a directory"));
  }

  ListResult res;
  std::vector<Node> all;
  fs::directory_iterator it(resolved.value, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    return Result<ListResult>::failure(
        Error::make(ErrorCode::PermissionDenied, "Cannot read local directory"));
  }

  std::string base_id = normalize_relative_path(node.id).value;
  for (const auto& entry : it) {
    std::error_code eec;
    std::string name = entry.path().filename().string();
    bool hidden = !name.empty() && name[0] == '.';
    if (hidden && !options.show_hidden) continue;

    Node n;
    n.name = name;
    n.parent_id = base_id;
    n.id = base_id.empty() ? name : (base_id + "/" + name);
    n.hidden = hidden;
    n.system_entry = is_system_folder_name(name);

    auto status = entry.symlink_status(eec);
    if (eec) {
      ++res.skipped_unreadable;
      continue;
    }

    if (fs::is_symlink(status)) {
      n.kind = NodeKind::Symlink;
      fs::path target = fs::read_symlink(entry.path(), eec);
      if (eec) {
        n.symlink_broken = true;
      } else {
        fs::path resolved_link = fs::weakly_canonical(
            target.is_absolute() ? target : (entry.path().parent_path() / target), eec);
        if (eec || !fs::exists(resolved_link, eec)) {
          n.symlink_broken = true;
        } else if (!is_within_root(canonical_root_, resolved_link.string())) {
          n.symlink_escapes_root = true;
        }
      }
    } else if (fs::is_directory(status)) {
      n.kind = NodeKind::Directory;
    } else if (fs::is_regular_file(status)) {
      n.kind = NodeKind::File;
      n.size = entry.file_size(eec);
      if (eec) n.size = 0;
    } else {
      n.kind = NodeKind::Unknown;
    }

    auto lwt = entry.last_write_time(eec);
    if (!eec) n.modified_unix = file_time_to_unix(lwt);
    all.push_back(std::move(n));
  }

  std::sort(all.begin(), all.end(), [](const Node& a, const Node& b) {
    bool a_dir = (a.kind == NodeKind::Directory);
    bool b_dir = (b.kind == NodeKind::Directory);
    if (a_dir != b_dir) return a_dir > b_dir;
    return a.name < b.name;
  });

  std::size_t start = std::min(options.offset, all.size());
  std::size_t end = std::min(start + options.limit, all.size());
  res.entries.assign(all.begin() + static_cast<std::ptrdiff_t>(start),
                     all.begin() + static_cast<std::ptrdiff_t>(end));
  res.has_more = end < all.size();
  return Result<ListResult>::success(std::move(res));
}

Result<NodeMetadata> LocalSource::stat(const Node& node) {
  auto resolved = resolve_node_path(node);
  if (!resolved.ok()) return Result<NodeMetadata>::failure(resolved.error);
  std::error_code ec;
  if (!fs::exists(resolved.value, ec)) {
    return Result<NodeMetadata>::failure(
        Error::make(ErrorCode::NotFound, "Local entry not found"));
  }
  NodeMetadata meta;
  meta.node = node;
  if (fs::is_directory(resolved.value, ec)) {
    meta.node.kind = node.id.empty() ? NodeKind::Root : NodeKind::Directory;
  } else if (fs::is_regular_file(resolved.value, ec)) {
    meta.node.kind = NodeKind::File;
    meta.node.size = fs::file_size(resolved.value, ec);
  }
  auto sp = fs::space(resolved.value, ec);
  if (!ec) {
    meta.has_space_info = true;
    meta.free_bytes = sp.available;
    meta.total_bytes = sp.capacity;
  }
  return Result<NodeMetadata>::success(std::move(meta));
}

Result<std::vector<Node>> LocalSource::search(const std::string& query,
                                              const Node& scope,
                                              std::size_t max_results) {
  auto resolved = resolve_node_path(scope);
  if (!resolved.ok()) return Result<std::vector<Node>>::failure(resolved.error);

  std::string q = query;
  std::transform(q.begin(), q.end(), q.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  std::vector<Node> out;
  std::error_code ec;
  fs::recursive_directory_iterator it(
      resolved.value, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    return Result<std::vector<Node>>::failure(
        Error::make(ErrorCode::PermissionDenied, "Cannot search local directory"));
  }

  fs::path root_p(canonical_root_);
  for (fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
    if (ec) {
      ec.clear();
      continue;
    }
    std::string name = it->path().filename().string();
    if (!name.empty() && name[0] == '.') continue;
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (q.empty() || lower.find(q) != std::string::npos) {
      Node n;
      n.name = name;
      std::error_code rec;
      fs::path rel = fs::relative(it->path(), root_p, rec);
      if (rec) continue;
      n.id = rel.generic_string();
      n.parent_id = rel.parent_path().generic_string();
      n.kind = it->is_directory(rec) ? NodeKind::Directory : NodeKind::File;
      if (n.kind == NodeKind::File) n.size = it->file_size(rec);
      out.push_back(std::move(n));
      if (out.size() >= max_results) break;
    }
  }
  return Result<std::vector<Node>>::success(std::move(out));
}

Result<std::vector<std::uint8_t>> LocalSource::read_range(
    const Node& node, std::uint64_t offset, std::size_t length) {
  auto resolved = resolve_node_path(node);
  if (!resolved.ok()) return Result<std::vector<std::uint8_t>>::failure(resolved.error);
  std::ifstream ifs(resolved.value, std::ios::binary);
  if (!ifs) {
    return Result<std::vector<std::uint8_t>>::failure(
        Error::make(ErrorCode::NotFound, "Cannot open local file for reading"));
  }
  ifs.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  if (!ifs) {
    return Result<std::vector<std::uint8_t>>::success({});
  }
  std::vector<std::uint8_t> buf(length);
  ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(length));
  std::streamsize got = ifs.gcount();
  if (got < 0) got = 0;
  buf.resize(static_cast<std::size_t>(got));
  return Result<std::vector<std::uint8_t>>::success(std::move(buf));
}

Error LocalSource::download(const Node& node, const std::string& local_dest_path,
                            ProgressCallback progress) {
  auto resolved = resolve_node_path(node);
  if (!resolved.ok()) return resolved.error;
  std::ifstream ifs(resolved.value, std::ios::binary);
  if (!ifs) return Error::make(ErrorCode::NotFound, "Source file missing");
  std::ofstream ofs(local_dest_path, std::ios::binary | std::ios::trunc);
  if (!ofs) return Error::make(ErrorCode::IoError, "Cannot open destination file");

  std::error_code ec;
  std::uint64_t total = fs::file_size(resolved.value, ec);
  std::uint64_t done = 0;
  char buf[65536];
  while (ifs) {
    ifs.read(buf, sizeof(buf));
    std::streamsize got = ifs.gcount();
    if (got <= 0) break;
    ofs.write(buf, got);
    if (!ofs) return Error::make(ErrorCode::IoError, "Write failed during copy");
    done += static_cast<std::uint64_t>(got);
    if (progress && !progress(ProgressInfo{done, total, node.name})) {
      return Error::make(ErrorCode::Cancelled, "Copy cancelled");
    }
  }
  return Error::success();
}

Error LocalSource::upload_save(const Node&, const std::string&,
                               const std::vector<std::uint8_t>&, bool,
                               ProgressCallback) {
  // LocalSource browse/import does not mutate source files; explicit Copy/Import
  // writes to destination via TransferQueue. Network Save is on SMB/AFP mounts.
  return Error::make(ErrorCode::Unsupported,
                     "Save-in-place is disabled on LocalSource; use Copy/Import to explicit destination");
}

Error LocalSource::create_directory(const Node& parent_dir, const std::string& dir_name) {
  if (auth_ != AuthState::Ready || canonical_root_.empty()) {
    return Error::make(ErrorCode::AuthFailed, "Local source not connected");
  }
  auto valid = validate_directory_name(dir_name);
  if (!valid.ok()) return valid.error;

  auto resolved = resolve_node_path(parent_dir);
  if (!resolved.ok()) return resolved.error;

  std::error_code ec;
  if (!fs::is_directory(resolved.value, ec)) {
    return Error::make(ErrorCode::NotFound, "Destination folder no longer present");
  }
  const fs::path target = fs::path(resolved.value) / valid.value;
  if (fs::exists(target, ec)) {
    return Error::make(ErrorCode::AlreadyExists, "Folder already exists");
  }
  if (!fs::create_directory(target, ec)) {
    if (ec == std::errc::file_exists) {
      return Error::make(ErrorCode::AlreadyExists, "Folder already exists");
    }
    if (ec == std::errc::permission_denied || ec == std::errc::read_only_file_system) {
      return Error::make(ErrorCode::PermissionDenied, "Destination is read-only");
    }
    return Error::make(ErrorCode::IoError,
                       ec ? ("Create folder failed: " + ec.message()) : "Create folder failed");
  }
  return Error::success();
}

}  // namespace cratebridge
