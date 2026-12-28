#include "mpc-files/dependency_resolver.hpp"

#include <algorithm>
#include <cctype>

#include "core/path_safety.hpp"

namespace cratebridge {

namespace {
std::string to_lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}
}  // namespace

DependencyReport DependencyResolver::resolve(RemoteSource& source,
                                             const Node& mpc_file_node,
                                             const MpcInspection& inspection) {
  DependencyReport report;
  const std::string base_dir = mpc_file_node.parent_id;

  // Also check <ProjectName>_[ProjectData]/ for .xpj project sample folders.
  std::string proj_data_dir;
  if (inspection.kind == MpcFileKind::Project && !mpc_file_node.name.empty()) {
    std::string stem = mpc_file_node.name;
    auto dot = stem.find_last_of('.');
    if (dot != std::string::npos) stem = stem.substr(0, dot);
    std::string cand = stem + "_[ProjectData]";
    proj_data_dir = base_dir.empty() ? cand : (base_dir + "/" + cand);
  }

  for (const auto& ref : inspection.referenced_samples) {
    ResolvedDependency item;
    item.reference = ref;

    // Absolute paths from another computer are reported unresolved (FILE-TYPES.md).
    if (!ref.empty() && (ref[0] == '/' || ref[0] == '\\' ||
                         (ref.size() >= 2 && std::isalpha(static_cast<unsigned char>(ref[0])) &&
                          ref[1] == ':'))) {
      item.status = DependencyStatus::UnresolvedAbsolute;
      item.note = "Absolute path from another system";
      ++report.issue_count;
      report.items.push_back(std::move(item));
      continue;
    }

    auto joined = join_safe_path(base_dir, ref);
    if (!joined.ok()) {
      item.status = DependencyStatus::EscapedPathRefused;
      item.note = joined.error.message;
      ++report.issue_count;
      report.items.push_back(std::move(item));
      continue;
    }

    Node probe;
    probe.id = joined.value;
    auto st = source.stat(probe);
    if (st.ok() && st.value.node.kind == NodeKind::File) {
      item.status = DependencyStatus::Found;
      item.resolved_node = st.value.node;
      ++report.found_count;
      report.items.push_back(std::move(item));
      continue;
    }

    // Fallback check inside <ProjectName>_[ProjectData]/ if present.
    if (!proj_data_dir.empty()) {
      auto pd_joined = join_safe_path(proj_data_dir, ref);
      if (pd_joined.ok()) {
        Node pd_probe;
        pd_probe.id = pd_joined.value;
        auto pd_st = source.stat(pd_probe);
        if (pd_st.ok() && pd_st.value.node.kind == NodeKind::File) {
          item.status = DependencyStatus::Found;
          item.resolved_node = pd_st.value.node;
          ++report.found_count;
          report.items.push_back(std::move(item));
          continue;
        }
      }
    }

    // Check containing directory for case-only mismatch without silently hiding it.
    std::string dir_id;
    std::string file_part = joined.value;
    auto slash = joined.value.find_last_of('/');
    if (slash != std::string::npos) {
      dir_id = joined.value.substr(0, slash);
      file_part = joined.value.substr(slash + 1);
    }
    Node dir_node;
    dir_node.id = dir_id;
    auto listed = source.list(dir_node, ListOptions{true, 0, 1000});
    if (listed.ok()) {
      std::string want_lower = to_lower(file_part);
      std::vector<Node> matches;
      for (const auto& e : listed.value.entries) {
        if (e.kind == NodeKind::File && to_lower(e.name) == want_lower) {
          matches.push_back(e);
        }
      }
      if (matches.size() == 1) {
        item.status = DependencyStatus::CaseMismatch;
        item.resolved_node = matches.front();
        item.note = "Case mismatch: found '" + matches.front().name + "'";
        ++report.issue_count;
        report.items.push_back(std::move(item));
        continue;
      }
      if (matches.size() > 1) {
        item.status = DependencyStatus::Ambiguous;
        item.note = "Multiple case-folding matches";
        ++report.issue_count;
        report.items.push_back(std::move(item));
        continue;
      }
    }

    item.status = DependencyStatus::Missing;
    item.note = "Not found at " + joined.value;
    ++report.missing_count;
    report.items.push_back(std::move(item));
  }
  return report;
}

}  // namespace cratebridge
