#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cratebridge {

// Returns true if bytes begin with standard gzip magic (1F 8B 08).
bool is_gzip_bytes(const std::vector<std::uint8_t>& bytes);

// Self-contained RFC 1951 / 1952 gzip (and optional ACVS wrapper) inflate helper.
// Caps output size to max_out_bytes to prevent decompression bombs.
// Returns true on success and writes inflated payload to out.
bool try_inflate_gzip(const std::vector<std::uint8_t>& input,
                      std::vector<std::uint8_t>& out,
                      std::size_t max_out_bytes = 8ull * 1024ull * 1024ull);

// Finds start of JSON/XML or gzip stream inside plain or ACVS-wrapped bytes.
std::size_t find_mpc_payload_offset(const std::vector<std::uint8_t>& bytes);

}  // namespace cratebridge
