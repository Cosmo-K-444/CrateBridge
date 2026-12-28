#include "mpc-files/mpc_inspector.hpp"

#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>
#include <regex>

#include "core/path_safety.hpp"
#include "mpc-files/gzip_inflate.hpp"

namespace cratebridge {

namespace {

bool is_audio_ref_string(const std::string& s) {
  if (s.empty() || s.size() > 512) return false;
  std::string ext = lowercase_extension(s);
  return ext == ".wav" || ext == ".aif" || ext == ".aiff" ||
         ext == ".flac" || ext == ".mp3" || ext == ".ogg";
}

void push_unique_ref(std::vector<std::string>& refs, const std::string& ref) {
  if (ref.empty()) return;
  if (std::find(refs.begin(), refs.end(), ref) == refs.end()) {
    refs.push_back(ref);
  }
}

void extract_from_json_recursive(const nlohmann::json& j, MpcInspection& info) {
  if (j.is_object()) {
    if (info.title.empty()) {
      for (const char* k : {"name", "projectName", "programName", "title"}) {
        if (j.contains(k) && j[k].is_string() && !j[k].get<std::string>().empty()) {
          info.title = j[k].get<std::string>();
          break;
        }
      }
    }
    if (info.bpm <= 0.0) {
      for (const char* k : {"masterTempo", "bpm", "tempo"}) {
        if (j.contains(k) && j[k].is_number()) {
          double v = j[k].get<double>();
          if (v >= 20.0 && v <= 400.0) {
            info.bpm = v;
            break;
          }
        }
      }
    }
    if (info.key.empty()) {
      for (const char* k : {"key", "rootKey", "scaleKey"}) {
        if (j.contains(k) && j[k].is_string() && !j[k].get<std::string>().empty()) {
          info.key = j[k].get<std::string>();
          break;
        }
      }
    }
    if (j.contains("samples") && j["samples"].is_array()) {
      for (const auto& s : j["samples"]) {
        if (s.is_string()) {
          push_unique_ref(info.referenced_samples, s.get<std::string>());
        } else if (s.is_object()) {
          for (const char* pk : {"path", "file", "filePath", "samplePath", "sampleFile", "name"}) {
            if (s.contains(pk) && s[pk].is_string()) {
              std::string val = s[pk].get<std::string>();
              if (is_audio_ref_string(val) || std::string(pk) != "name") {
                push_unique_ref(info.referenced_samples, val);
                break;
              }
            }
          }
        }
      }
    }
    for (auto it = j.begin(); it != j.end(); ++it) {
      const std::string& key = it.key();
      if (it->is_string() &&
          (key == "sampleFile" || key == "samplePath" || key == "filePath" ||
           (key == "path" && is_audio_ref_string(it->get<std::string>())))) {
        push_unique_ref(info.referenced_samples, it->get<std::string>());
      } else if (it->is_object() || it->is_array()) {
        extract_from_json_recursive(*it, info);
      }
    }
  } else if (j.is_array()) {
    for (const auto& el : j) {
      if (el.is_object() || el.is_array()) {
        extract_from_json_recursive(el, info);
      }
    }
  }
}

}  // namespace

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

  std::vector<std::uint8_t> inflated;
  std::string text;
  if (try_inflate_gzip(bytes, inflated)) {
    text.assign(inflated.begin(), inflated.end());
  } else {
    std::size_t off = find_mpc_payload_offset(bytes);
    text.assign(bytes.begin() + static_cast<std::ptrdiff_t>(off), bytes.end());
  }

  // Try JSON-formatted MPC metadata (flat or nested modern .xpj).
  auto j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_discarded() && j.is_object()) {
    extract_from_json_recursive(j, info);
    return info;
  }

  // XML-like .xpm / .xpj / .xpn extraction (SampleFile, SamplePath, ProgramName, BPM).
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
    push_unique_ref(info.referenced_samples, (*it)[1].str());
  }
  return info;
}

Result<MpcInspection> MpcInspector::inspect(RemoteSource& source, const Node& node) {
  std::size_t max_bytes = static_cast<std::size_t>(
      node.size > 0 ? std::min<std::uint64_t>(node.size, 8ull * 1024ull * 1024ull)
                    : (8ull * 1024ull * 1024ull));
  auto data = source.read_range(node, 0, max_bytes);
  if (!data.ok()) return Result<MpcInspection>::failure(data.error);
  return Result<MpcInspection>::success(parse_bytes(node.name, data.value));
}

}  // namespace cratebridge
