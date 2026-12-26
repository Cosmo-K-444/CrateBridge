#pragma once

#include <string>
#include <vector>

namespace cratebridge {

enum class MpcFileKind {
  Unknown,
  Project,    // .xpj
  Program,    // .xpm
  Expansion,  // .xpn
  Track,      // .xtd, .xty
  Pattern,    // .mpcpattern
  Sequence,   // .sxq
  Midi,       // .mid, .midi
  Preset,     // .xpl
};

std::string to_string(MpcFileKind kind);
MpcFileKind detect_mpc_file_kind(const std::string& filename);

struct MpcInspection {
  MpcFileKind kind = MpcFileKind::Unknown;
  std::string file_name;
  std::string title;
  double bpm = 0.0;
  std::string key;
  std::vector<std::string> referenced_samples;
  std::string notes;
};

}  // namespace cratebridge
