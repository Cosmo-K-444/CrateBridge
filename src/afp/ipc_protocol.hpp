#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"

namespace cratebridge::afp_ipc {

// Unix domain socket framing between GPL-3.0 CrateBridge and the separate
// GPL-2.0 cratebridge-afp-helper (Netatalk/netatalk-client, libafpsl):
//   [4-byte big-endian JSON control length]
//   [JSON control payload UTF-8]
//   [4-byte big-endian raw binary payload length]
//   [raw binary payload bytes]
struct Frame {
  std::string json_control;
  std::vector<std::uint8_t> binary_data;
};

constexpr std::uint32_t kMaxControlBytes = 1u * 1024u * 1024u;
constexpr std::uint32_t kMaxBinaryBytes = 8u * 1024u * 1024u;

std::vector<std::uint8_t> encode_frame(const Frame& frame);
Result<Frame> decode_frame(const std::vector<std::uint8_t>& wire_bytes);

// Returns a default socket path under /tmp on Linux.
std::string default_socket_path();

// Exchanging one frame over a Unix domain socket. On non-Unix hosts returns
// ErrorCode::HelperUnavailable honestly.
Result<Frame> send_and_receive(const std::string& socket_path,
                               const Frame& request);

}  // namespace cratebridge::afp_ipc
