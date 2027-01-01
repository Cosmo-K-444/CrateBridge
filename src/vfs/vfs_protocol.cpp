#include "vfs/vfs_protocol.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "core/path_safety.hpp"

namespace cratebridge::vfs {

namespace {

std::string normalize_slashes(std::string p) {
  std::replace(p.begin(), p.end(), '\\', '/');
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  return p;
}

std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

void write_u32_be(std::vector<std::uint8_t>& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

std::uint32_t read_u32_be(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
         static_cast<std::uint32_t>(p[3]);
}

}  // namespace

std::string clean_posix_path(std::string p) {
  std::replace(p.begin(), p.end(), '\\', '/');
  std::string collapsed;
  collapsed.reserve(p.size());
  bool prev_slash = false;
  for (char c : p) {
    if (c == '/') {
      if (!prev_slash) collapsed.push_back(c);
      prev_slash = true;
    } else {
      collapsed.push_back(c);
      prev_slash = false;
    }
  }
  while (collapsed.size() > 1 && collapsed.back() == '/') collapsed.pop_back();
  return collapsed;
}

bool is_vfs_path(const std::string& path, const std::string& vfs_root) {
  std::string norm_path = normalize_slashes(path);
  std::string norm_root = normalize_slashes(vfs_root);
  if (norm_root.empty() || norm_path.size() < norm_root.size()) return false;
  if (norm_path == norm_root) return true;
  if (norm_path.compare(0, norm_root.size(), norm_root) != 0) return false;
  return norm_path[norm_root.size()] == '/';
}

std::string vfs_root_basename(const NullablePathView& vfs_root) {
  if (vfs_root.is_null || vfs_root.value.empty()) return "";
  std::string norm_root = clean_posix_path(vfs_root.value);
  if (norm_root.empty() || norm_root == "/") return "";
  auto slash = norm_root.rfind('/');
  std::string base = (slash == std::string::npos) ? norm_root : norm_root.substr(slash + 1);
  if (base.empty() || base == "." || base == "..") return "";
  return base;
}

bool is_vfs_parent_dir_path(const NullablePathView& path,
                            const NullablePathView& vfs_root) {
  if (path.is_null || vfs_root.is_null || path.value.empty() || vfs_root.value.empty()) {
    return false;
  }
  std::string norm_root = clean_posix_path(vfs_root.value);
  if (norm_root.empty() || norm_root == "/") return false;
  auto slash = norm_root.rfind('/');
  if (slash == std::string::npos) return false;
  std::string base = norm_root.substr(slash + 1);
  if (base.empty() || base == "." || base == "..") return false;
  std::string parent = (slash == 0) ? "/" : norm_root.substr(0, slash);
  return clean_posix_path(path.value) == parent;
}

Result<std::string> strip_vfs_prefix(const std::string& path,
                                     const std::string& vfs_root) {
  if (!is_vfs_path(path, vfs_root)) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Path is outside CrateBridge VFS root"));
  }
  std::string norm_path = normalize_slashes(path);
  std::string norm_root = normalize_slashes(vfs_root);
  if (norm_path == norm_root) {
    return Result<std::string>::success("");
  }
  std::string rel = norm_path.substr(norm_root.size() + 1);
  return normalize_relative_path(rel);
}

bool is_disallowed_remote_op(const std::string& op) {
  std::string low = to_lower(op);
  return low == "rename" || low == "move" || low == "unlink" ||
         low == "delete" || low == "rmdir";
}

bool is_mpc_process_name(const std::string& cmdline_or_exe) {
  if (cmdline_or_exe.empty()) return false;
  // Take argv[0] (before first NUL or space) and its basename.
  std::string first = cmdline_or_exe;
  auto nul = first.find('\0');
  if (nul != std::string::npos) first = first.substr(0, nul);
  auto sp = first.find(' ');
  if (sp != std::string::npos) first = first.substr(0, sp);
  auto slash = first.find_last_of("/\\");
  std::string base = (slash == std::string::npos) ? first : first.substr(slash + 1);
  std::string low = to_lower(base);

  // Never hook CrateBridge binaries, shells, systemd, sshd, or helpers.
  if (low.find("cratebridge") != std::string::npos) return false;
  return low == "mpc" || low == "acvs" || low == "mpc-standalone";
}

bool is_synthetic_drive_object_path(const char* path) {
  if (!path) return false;
  std::size_t plen = std::strlen(kSyntheticDriveObjectPrefix);
  if (std::strcmp(path, kSyntheticDriveObjectPrefix) == 0) return true;
  if (std::strncmp(path, kSyntheticDriveObjectPrefix, plen) != 0) return false;
  if (path[plen] != '_' || path[plen + 1] == '\0') return false;
  for (const char* p = path + plen + 1; *p != '\0'; ++p) {
    if (!std::isdigit(static_cast<unsigned char>(*p))) return false;
  }
  return true;
}

bool is_edisksd_get_managed_objects_call(const char* dest, const char* path,
                                         const char* iface, const char* member) {
  if (!dest || !path || !iface || !member) return false;
  return std::strcmp(dest, kEdisksdBusName) == 0 &&
         std::strcmp(path, kEdisksdObjectRoot) == 0 &&
         std::strcmp(iface, kEdisksdObjectManagerIface) == 0 &&
         std::strcmp(member, "GetManagedObjects") == 0;
}

bool is_synthetic_drive_unmount_call(const char* dest, const char* path,
                                     const char* iface, const char* member) {
  if (!path || !iface || !member) return false;
  if (dest && std::strcmp(dest, kEdisksdBusName) != 0) return false;
  return is_synthetic_drive_object_path(path) &&
         std::strcmp(iface, kEdisksdFsIface) == 0 &&
         std::strcmp(member, "Unmount") == 0;
}

bool is_same_parent_dir(const std::string& rel_a, const std::string& rel_b) {
  auto parent_of = [](const std::string& p) -> std::string {
    auto s = p.rfind('/');
    return (s == std::string::npos) ? "" : p.substr(0, s);
  };
  return parent_of(rel_a) == parent_of(rel_b);
}

bool is_likely_temp_filename(const std::string& rel_path) {
  auto s = rel_path.rfind('/');
  std::string base = (s == std::string::npos) ? rel_path : rel_path.substr(s + 1);
  if (base.empty()) return false;
  std::string low = to_lower(base);
  if (low[0] == '.') return true;
  if (low.back() == '~') return true;
  if (low.find(".tmp") != std::string::npos) return true;
  if (low.find(".part") != std::string::npos) return true;
  return false;
}

std::string format_display_label(const std::string& label,
                                 const std::string& share,
                                 const std::string& subpath) {
  auto trim_slashes = [](std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    std::size_t start = 0;
    while (start < s.size() && s[start] == '/') ++start;
    std::size_t end = s.size();
    while (end > start && s[end - 1] == '/') --end;
    return s.substr(start, end - start);
  };

  std::string norm_share = trim_slashes(share);
  std::string norm_subpath = trim_slashes(subpath);
  if (!norm_share.empty()) {
    return norm_subpath.empty() ? norm_share : (norm_share + "/" + norm_subpath);
  }

  std::size_t pos = 0;
  bool valid_ip = true;
  for (int octet = 0; octet < 4; ++octet) {
    if (octet > 0) {
      if (pos >= label.size() || label[pos] != '.') { valid_ip = false; break; }
      ++pos;
    }
    int digits = 0;
    int val = 0;
    while (pos < label.size() && std::isdigit(static_cast<unsigned char>(label[pos]))) {
      val = val * 10 + (label[pos] - '0');
      ++digits;
      ++pos;
      if (digits > 3 || val > 255) { valid_ip = false; break; }
    }
    if (!valid_ip || digits == 0) { valid_ip = false; break; }
  }

  if (valid_ip && pos < label.size()) {
    auto is_sep = [](char c) {
      return c == '_' || c == '-' || c == ':' || c == ' ' || c == '\t';
    };
    if (is_sep(label[pos])) {
      while (pos < label.size() && is_sep(label[pos])) ++pos;
      if (pos < label.size()) return label.substr(pos);
    }
  }
  return label;
}

std::string format_mount_folder_name(const std::string& label,
                                     const std::string& share,
                                     const std::string& subpath) {
  std::string raw = format_display_label(label, share, subpath);
  std::string out;
  out.reserve(raw.size());
  bool prev_underscore = false;
  for (unsigned char ch : raw) {
    if (std::isalnum(ch) || ch == '-' || ch == '.' || ch == ' ') {
      out.push_back(static_cast<char>(ch));
      prev_underscore = false;
    } else if (!prev_underscore) {
      out.push_back('_');
      prev_underscore = true;
    }
  }
  while (!out.empty() && (out.front() == ' ' || out.front() == '.' || out.front() == '_')) {
    out.erase(out.begin());
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.' || out.back() == '_')) {
    out.pop_back();
  }
  if (out == "." || out == "..") return "";
  return out;
}

bool is_favorites_path(const std::string& norm_rel) {
  static constexpr std::size_t kLen = 9;  // strlen("Favorites")
  if (norm_rel == kFavoritesFolderName) return true;
  return norm_rel.size() > kLen &&
         norm_rel.compare(0, kLen, kFavoritesFolderName) == 0 &&
         norm_rel[kLen] == '/';
}

bool is_favorites_root_write_blocked(const std::string& norm_rel) {
  // Only block creating/modifying directly at the virtual Favorites/ root itself.
  // Flattened single-item file favorites (Favorites/<item>) resolve in daemon_main.cpp
  // so they remain overwritable while virtual Group folders still return EROFS.
  return norm_rel == kFavoritesFolderName;
}

bool should_expose_as_edisksd_drive(const std::string& folder_name) {
  // Expose Favorites as its own read-only edisksd Places row (distinct non-zero
  // dev_minor, ReadOnly=1) so MPC Browser > Places can reach it directly.
  return !folder_name.empty();
}

std::string extract_mount_folder(const std::string& norm_rel) {
  if (norm_rel.empty()) return "";
  auto slash = norm_rel.find('/');
  return (slash == std::string::npos) ? norm_rel : norm_rel.substr(0, slash);
}

bool is_mount_root_rel(const std::string& norm_rel) {
  return should_expose_as_edisksd_drive(norm_rel) &&
         norm_rel.find('/') == std::string::npos;
}

std::uint32_t compute_mount_minor(const std::string& folder_name) {
  if (!should_expose_as_edisksd_drive(folder_name)) return 0u;
  std::uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : folder_name) {
    h ^= static_cast<std::uint64_t>(c);
    h *= 1099511628211ULL;
  }
  return static_cast<std::uint32_t>((h % 65534u) + 1u);
}

std::uint64_t encode_linux_dev_t(std::uint32_t dev_major, std::uint32_t dev_minor) {
  return ((static_cast<std::uint64_t>(dev_minor) & 0xFFFFFF00ULL) << 12) |
         (static_cast<std::uint64_t>(dev_minor) & 0xFFULL) |
         ((static_cast<std::uint64_t>(dev_major) & 0xFFFULL) << 8) |
         ((static_cast<std::uint64_t>(dev_major) & 0xFFFFF000ULL) << 32);
}

std::string sanitize_favorites_segment(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char ch : raw) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == ' ') {
      out.push_back(static_cast<char>(ch));
    } else {
      out.push_back('_');
    }
  }
  while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  if (out == "." || out == "..") return "";
  return out;
}

std::string normalize_favorites_mount_label(const std::string& raw_label) {
  std::string clean = sanitize_favorites_segment(raw_label);
  std::string low = to_lower(clean);
  if (low == "storage" || low == "nvme") return "User";
  return clean;
}

std::string make_unique_favorites_name(const std::string& raw_name,
                                       const std::vector<std::string>& existing,
                                       bool preserve_ext) {
  std::string base = sanitize_favorites_segment(raw_name);
  if (base.empty()) base = "item";
  auto taken = [&](const std::string& candidate) {
    return std::find(existing.begin(), existing.end(), candidate) != existing.end();
  };
  if (!taken(base)) return base;

  std::string stem = base;
  std::string ext;
  if (preserve_ext) {
    auto dot = base.rfind('.');
    if (dot != std::string::npos && dot > 0) {
      stem = base.substr(0, dot);
      ext = base.substr(dot);
    }
  }
  for (std::size_t i = 2; i < 10000; ++i) {
    std::string candidate = stem + "_" + std::to_string(i) + ext;
    if (!taken(candidate)) return candidate;
  }
  return stem + "_copy" + ext;
}

std::string make_unique_favorites_tag_folder(const std::string& raw_tag,
                                             const std::vector<std::string>& existing) {
  std::string stripped = raw_tag;
  while (!stripped.empty() && (stripped.front() == '#' || stripped.front() == ' ')) {
    stripped.erase(stripped.begin());
  }
  std::string clean = sanitize_favorites_segment(stripped);
  if (clean.empty()) clean = "tag";
  std::string base = "#" + clean;
  auto taken = [&](const std::string& candidate) {
    return std::find(existing.begin(), existing.end(), candidate) != existing.end();
  };
  if (!taken(base)) return base;
  for (std::size_t i = 2; i < 10000; ++i) {
    std::string candidate = base + "_" + std::to_string(i);
    if (!taken(candidate)) return candidate;
  }
  return base + "_copy";
}

bool is_mounts_table_path(const char* path) {
  if (!path) return false;
  return std::strcmp(path, "/proc/mounts") == 0 ||
         std::strcmp(path, "/proc/self/mounts") == 0 ||
         std::strcmp(path, "/etc/mtab") == 0;
}

bool is_mountinfo_path(const char* path) {
  if (!path) return false;
  return std::strcmp(path, "/proc/self/mountinfo") == 0 ||
         std::strcmp(path, "/proc/mountinfo") == 0;
}

namespace {
std::string escape_mount_field(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == ' ') out += "\\040";
    else if (c == '\t') out += "\\011";
    else if (c == '\n') out += "\\012";
    else if (c == '\\') out += "\\134";
    else out.push_back(c);
  }
  return out;
}
}  // namespace

std::string format_mtab_entry(const std::string& dev_node,
                              const std::string& mountpoint,
                              bool allow_save) {
  const char* rw = allow_save ? "rw" : "ro";
  return escape_mount_field(dev_node) + " " + escape_mount_field(mountpoint) + " exfat " +
         rw + ",nosuid,nodev,noexec,relatime,nosymfollow,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro 0 0\n";
}

std::string format_mountinfo_entry(int mount_id,
                                   int parent_id,
                                   std::uint32_t dev_major,
                                   std::uint32_t dev_minor,
                                   const std::string& dev_node,
                                   const std::string& mountpoint,
                                   bool allow_save) {
  const char* rw = allow_save ? "rw" : "ro";
  return std::to_string(mount_id) + " " +
         std::to_string(parent_id) + " " +
         std::to_string(dev_major) + ":" + std::to_string(dev_minor) +
         " / " + escape_mount_field(mountpoint) + " " +
         rw + ",nosuid,nodev,noexec,relatime,nosymfollow - exfat " +
         escape_mount_field(dev_node) + " " +
         rw + ",fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro\n";
}

std::vector<std::uint8_t> encode_vfs_frame(const VfsFrame& frame) {
  std::vector<std::uint8_t> out;
  out.reserve(8 + frame.json_control.size() + frame.binary_data.size());
  write_u32_be(out, static_cast<std::uint32_t>(frame.json_control.size()));
  write_u32_be(out, static_cast<std::uint32_t>(frame.binary_data.size()));
  out.insert(out.end(), frame.json_control.begin(), frame.json_control.end());
  out.insert(out.end(), frame.binary_data.begin(), frame.binary_data.end());
  return out;
}

Result<VfsFrame> decode_vfs_frame(const std::vector<std::uint8_t>& wire) {
  if (wire.size() < 8) {
    return Result<VfsFrame>::failure(
        Error::make(ErrorCode::ProtocolError, "Truncated VFS frame header"));
  }
  std::uint32_t json_len = read_u32_be(wire.data());
  std::uint32_t bin_len = read_u32_be(wire.data() + 4);
  if (json_len > kMaxVfsFrameBytes || bin_len > kMaxVfsFrameBytes ||
      static_cast<std::uint64_t>(json_len) + bin_len + 8u > wire.size()) {
    return Result<VfsFrame>::failure(
        Error::make(ErrorCode::ProtocolError, "Invalid or truncated VFS frame payload"));
  }
  VfsFrame f;
  f.json_control.assign(reinterpret_cast<const char*>(wire.data() + 8), json_len);
  f.binary_data.assign(wire.begin() + 8 + json_len,
                       wire.begin() + 8 + json_len + bin_len);
  return Result<VfsFrame>::success(std::move(f));
}

}  // namespace cratebridge::vfs
