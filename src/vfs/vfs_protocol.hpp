#pragma once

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

struct VfsFrame {
  std::string json_control;
  std::vector<std::uint8_t> binary_data;
};

// Pure helpers (unit-testable on Windows & Linux).
bool is_vfs_path(const std::string& path, const std::string& vfs_root = kDefaultVfsRoot);
Result<std::string> strip_vfs_prefix(const std::string& path,
                                     const std::string& vfs_root = kDefaultVfsRoot);
bool is_disallowed_remote_op(const std::string& op);
bool is_mpc_process_name(const std::string& cmdline_or_exe);

std::vector<std::uint8_t> encode_vfs_frame(const VfsFrame& frame);
Result<VfsFrame> decode_vfs_frame(const std::vector<std::uint8_t>& wire);

}  // namespace cratebridge::vfs
