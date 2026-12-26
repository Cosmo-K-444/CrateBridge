#pragma once

#include "core/error.hpp"
#include "core/remote_source.hpp"
#include "mpc-files/mpc_types.hpp"

namespace cratebridge {

// Inspects MPC files strictly through RemoteSource (never SMB-specific types).
class MpcInspector {
 public:
  static Result<MpcInspection> inspect(RemoteSource& source, const Node& node);
  static MpcInspection parse_bytes(const std::string& filename,
                                   const std::vector<std::uint8_t>& bytes);
};

}  // namespace cratebridge
