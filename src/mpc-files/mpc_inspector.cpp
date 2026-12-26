#include "mpc-files/mpc_inspector.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <regex>

#include "core/path_safety.hpp"

namespace cratebridge {

std::string to_string(MpcFileKind kind) {
  switch (kind) {
    case MpcFileKind::Unknown: return "unknown";
    case MpcFileKind::Project: return "project";
    case MpcFileKind::Program: return "program";
    case MpcFileKind::Expansion: return "expansion";
    case MpcFileKind::Track: return "track";
    case MpcFileKind::Pattern: return "pattern";
    case MpcFileKind::Sequence: return "sequence";
    case MpcFileKind::Midi: return "midi";
    case MpcFileKind::Preset: return "preset";
  }
  return "unknown";
}

MpcFileKind detect_mpc_file_kind(const std::string& filename) {
  std::string ext = lowercase_extension(filename);
  if (ext == ".xpj") return MpcFileKind::Project;
  if (ext == ".xpm") return MpcFileKind::Program;
  if (ext == ".xpn") return MpcFileKind::Expansion;
  if (ext == ".xtd" || ext == ".xty") return MpcFileKind::Track;
  if (ext == ".mpcpattern") return MpcFileKind::Pattern;
  if (ext == ".sxq") return MpcFileKind::Sequence;
  if (ext == ".mid" || ext == ".midi") return MpcFileKind::Midi;
  if (ext == ".xpl") return MpcFileKind::Preset;
  return MpcFileKind::Unknown;
}

MpcInspection MpcInspector::parse_bytes(const std::string& filename,
                                        const std::vector<std::uint8_t>& bytes) {
  MpcInspection info;
  info.file_name = filename;
  info.kind = detect_mpc_file_kind(filename);

  std::string text(bytes.begin(), bytes.end());
  if (info.kind == MpcFileKind::Midi) {
    if (bytes.size() >= 14 && bytes[0] == 'M' && bytes[1] == 'T' &&
        bytes[2] == 'h' && bytes[3] == 'd') {
      int tracks = (bytes[10] << 8) | bytes[11];
      info.notes = "SMF MIDI tracks=" + std::to_string(tracks);
    } else {
      info.notes = "Unrecognized MIDI header";
    }
    return info;
  }

  // Try JSON-formatted MPC metadata first (modern .xpj or test fixture).
  auto j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_discarded() && j.is_object()) {
    info.title = j.value("name", std::string{});
    if (j.contains("bpm") && j["bpm"].is_number()) info.bpm = j["bpm"].get<double>();
    else if (j.contains("tempo") && j["tempo"].is_number()) info.bpm = j["tempo"].get<double>();
    info.key = j.value("key", std::string{});
    if (j.contains("samples") && j["samples"].is_array()) {
      for (const auto& s : j["samples"]) {
        if (s.is_string()) info.referenced_samples.push_back(s.get<std::string>());
      }
    }
    return info;
  }

  // XML-like .xpm / .xpj / .xpn extraction (SampleFile, SampleName, ProgramName, BPM).
  static const std::regex re_name(R"(<(?:ProgramName|ProjectName|Name)>([^<]+)</(?:ProgramName|ProjectName|Name)>)",
                                  std::regex::icase);
  static const std::regex re_bpm(R"(<(?:BPM|Tempo)>([0-9]+(?:\.[0-9]+)?)</(?:BPM|Tempo)>)",
                                 std::regex::icase);
  static const std::regex re_key(R"(<(?:Key|RootKey)>([A-G][#b]?m?)</(?:Key|RootKey)>)",
                                 std::regex::icase);
  static const std::regex re_sample(R"(<(?:SampleFile|SamplePath)>([^<]+)</(?:SampleFile|SamplePath)>)",
                                    std::regex::icase);
  std::smatch m;
  if (std::regex_search(text, m, re_name)) info.title = m[1].str();
  if (std::regex_search(text, m, re_bpm)) info.bpm = std::stod(m[1].str());
  if (std::regex_search(text, m, re_key)) info.key = m[1].str();

  auto begin = std::sregex_iterator(text.begin(), text.end(), re_sample);
  auto end = std::sregex_iterator();
  for (auto it = begin; it != end; ++it) {
    std::string ref = (*it)[1].str();
    if (!ref.empty() &&
        std::find(info.referenced_samples.begin(), info.referenced_samples.end(), ref) ==
            info.referenced_samples.end()) {
      info.referenced_samples.push_back(std::move(ref));
    }
  }
  return info;
}

Result<MpcInspection> MpcInspector::inspect(RemoteSource& source, const Node& node) {
  std::size_t max_bytes = static_cast<std::size_t>(
      node.size > 0 ? std::min<std::uint64_t>(node.size, 4ull * 1024ull * 1024ull)
                    : (4ull * 1024ull * 1024ull));
  auto data = source.read_range(node, 0, max_bytes);
  if (!data.ok()) return Result<MpcInspection>::failure(data.error);
  return Result<MpcInspection>::success(parse_bytes(node.name, data.value));
}

}  // namespace cratebridge
