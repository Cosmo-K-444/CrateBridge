#pragma once

#include <string>
#include <vector>

#include "core/remote_source.hpp"
#include "mpc-files/mpc_types.hpp"

namespace cratebridge {

enum class DependencyStatus {
  Found,
  Missing,
  Ambiguous,
  CaseMismatch,
  UnresolvedAbsolute,
  EscapedPathRefused,
};

struct ResolvedDependency {
  std::string reference;
  DependencyStatus status = DependencyStatus::Missing;
  Node resolved_node;
  std::string note;
};

struct DependencyReport {
  std::vector<ResolvedDependency> items;
  std::size_t found_count = 0;
  std::size_t missing_count = 0;
  std::size_t issue_count = 0;
};

// Resolves referenced samples strictly through RemoteSource.
// Never silently substitutes a different sample.
class DependencyResolver {
 public:
  static DependencyReport resolve(RemoteSource& source,
                                  const Node& mpc_file_node,
                                  const MpcInspection& inspection);
};

}  // namespace cratebridge
