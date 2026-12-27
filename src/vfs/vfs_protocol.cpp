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

bool is_vfs_path(const std::string& path, const std::string& vfs_root) {
  std::string norm_path = normalize_slashes(path);
  std::string norm_root = normalize_slashes(vfs_root);
  if (norm_root.empty() || norm_path.size() < norm_root.size()) return false;
  if (norm_path == norm_root) return true;
  if (norm_path.compare(0, norm_root.size(), norm_root) != 0) return false;
  return norm_path[norm_root.size()] == '/';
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
