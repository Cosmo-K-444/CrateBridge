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
  return std::strcmp(path, kSyntheticDriveObjectPath) == 0 &&
         std::strcmp(iface, kEdisksdFsIface) == 0 &&
         std::strcmp(member, "Unmount") == 0;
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
