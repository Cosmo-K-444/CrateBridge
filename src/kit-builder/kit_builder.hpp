#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "core/remote_source.hpp"
#include "preview/alsa_output.hpp"

namespace cratebridge {

struct PadAssignment {
  int pad_index = 0;        // 0..15 (A01..A16)
  Node sample_node;
  std::string sample_name;
  int mute_group = 0;       // 0 = off, 1..32 = mute/choke group
};

// Item 8: Kit Builder.
// Exports standalone .xpm drum kits + their _[ProgramData] sample folders ONLY.
// Full MPC Expansion bundle packaging (Expansion.xml, artwork, tags, preview clips)
// is explicitly deferred per docs/DECISIONS.md (D16).
class KitBuilder {
 public:
  explicit KitBuilder(std::string kit_name = "CrateBridgeKit");

  void set_kit_name(const std::string& name);
  const std::string& kit_name() const { return kit_name_; }

  Error assign_pad(int pad_index, const Node& sample_node, int mute_group = 0);
  Error set_mute_group(int pad_index, int mute_group);
  void clear_pad(int pad_index);
  const std::vector<PadAssignment>& pads() const { return pads_; }

  std::string render_xpm_xml(const std::string& program_data_subdir) const;

  // Exports standalone <kit_name>.xpm + <kit_name>_[ProgramData]/<samples>
  // strictly reading samples via RemoteSource.
  Error export_standalone_kit(RemoteSource& source,
                              const std::string& local_dest_dir) const;

  // Auditions an assigned pad via AudioOutput (fails cleanly if pad empty).
  Error audition_pad(int pad_index, RemoteSource& source, AudioOutput& output) const;

 private:
  std::string kit_name_;
  std::vector<PadAssignment> pads_;
};

}  // namespace cratebridge
