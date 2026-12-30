#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"

namespace cratebridge::vfs {

inline constexpr const char* kDefaultVfsRoot = "/tmp/cratebridge-vfs";
inline constexpr const char* kDefaultSocketPath = "/tmp/cratebridge-daemon.sock";
inline constexpr int kVfsSocketTimeoutMs = 2500;
inline constexpr int kVfsOpenTimeoutMs = 30000;
inline constexpr std::uint32_t kMaxVfsFrameBytes = 16u * 1024u * 1024u;

// Synthetic edisksd D-Bus object constants (Option A client-side interception).
inline constexpr const char* kEdisksdBusName = "io.github.inmusicdev.edisksd";
inline constexpr const char* kEdisksdObjectRoot = "/";
inline constexpr const char* kEdisksdObjectManagerIface = "org.freedesktop.DBus.ObjectManager";
inline constexpr const char* kEdisksdPropertiesIface = "org.freedesktop.DBus.Properties";
inline constexpr const char* kEdisksdBlockIface = "io.github.inmusicdev.edisksd.Block";
inline constexpr const char* kEdisksdFsIface = "io.github.inmusicdev.edisksd.Filesystem";
inline constexpr const char* kEdisksdBusyError = "io.github.inmusicdev.edisksd.Error.Busy";
inline constexpr const char* kSyntheticDriveObjectPath = "/io/github/inmusicdev/edisksd/dev/cratebridge";
inline constexpr const char* kSyntheticDriveObjectPrefix = "/io/github/inmusicdev/edisksd/dev/cratebridge";
inline constexpr const char* kSyntheticDriveLabel = "CrateBridge";
inline constexpr const char* kSyntheticDriveUuid = "CB00-0001";
inline constexpr const char* kSyntheticDriveFsType = "exfat";
inline constexpr const char* kSyntheticDriveSysPath = "/sys/devices/virtual/block/cratebridge";
inline constexpr const char* kSyntheticDriveDevNode = "/dev/cratebridge";
inline constexpr const char* kFavoritesFolderName = "Favorites";
inline constexpr std::uint32_t kSyntheticDevMajor = 240u;  // Linux local/experimental block major
inline constexpr int kSyntheticMountIdBase = 900;

struct VfsFrame {
  std::string json_control;
  std::vector<std::uint8_t> binary_data;
};

struct NullablePathView {
  std::string value;
  bool is_null = false;
  NullablePathView(std::nullptr_t) noexcept : is_null(true) {}
  NullablePathView(const char* s) : value(s ? s : ""), is_null(s == nullptr) {}
  NullablePathView(const std::string& s) : value(s), is_null(false) {}
};

// Pure helpers (unit-testable on Windows & Linux).
bool is_vfs_path(const std::string& path, const std::string& vfs_root = kDefaultVfsRoot);
std::string vfs_root_basename(const NullablePathView& vfs_root = kDefaultVfsRoot);
bool is_vfs_parent_dir_path(const NullablePathView& path,
                            const NullablePathView& vfs_root = kDefaultVfsRoot);
Result<std::string> strip_vfs_prefix(const std::string& path,
                                     const std::string& vfs_root = kDefaultVfsRoot);
bool is_disallowed_remote_op(const std::string& op);
bool is_mpc_process_name(const std::string& cmdline_or_exe);
bool is_synthetic_drive_object_path(const char* path);
bool is_edisksd_get_managed_objects_call(const char* dest, const char* path,
                                         const char* iface, const char* member);
bool is_synthetic_drive_unmount_call(const char* dest, const char* path,
                                     const char* iface, const char* member);
bool is_same_parent_dir(const std::string& rel_a, const std::string& rel_b);
bool is_likely_temp_filename(const std::string& rel_path);
std::string format_display_label(const std::string& label,
                                 const std::string& share = "",
                                 const std::string& subpath = "");
std::string format_mount_folder_name(const std::string& label,
                                     const std::string& share = "",
                                     const std::string& subpath = "");
bool is_favorites_path(const std::string& norm_rel);
bool is_favorites_root_write_blocked(const std::string& norm_rel);
bool should_expose_as_edisksd_drive(const std::string& folder_name);
std::string extract_mount_folder(const std::string& norm_rel);
bool is_mount_root_rel(const std::string& norm_rel);
std::uint32_t compute_mount_minor(const std::string& folder_name);
std::uint64_t encode_linux_dev_t(std::uint32_t dev_major, std::uint32_t dev_minor);
std::string sanitize_favorites_segment(const std::string& raw);
std::string normalize_favorites_mount_label(const std::string& raw_label);
std::string make_unique_favorites_name(const std::string& raw_name,
                                       const std::vector<std::string>& existing,
                                       bool preserve_ext = false);
std::string make_unique_favorites_tag_folder(const std::string& raw_tag,
                                             const std::vector<std::string>& existing);
bool is_mounts_table_path(const char* path);
bool is_mountinfo_path(const char* path);
std::string format_mtab_entry(const std::string& dev_node,
                              const std::string& mountpoint,
                              bool allow_save);
std::string format_mountinfo_entry(int mount_id,
                                   int parent_id,
                                   std::uint32_t dev_major,
                                   std::uint32_t dev_minor,
                                   const std::string& dev_node,
                                   const std::string& mountpoint,
                                   bool allow_save);

std::vector<std::uint8_t> encode_vfs_frame(const VfsFrame& frame);
Result<VfsFrame> decode_vfs_frame(const std::vector<std::uint8_t>& wire);

}  // namespace cratebridge::vfs
