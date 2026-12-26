#include "preview/xpj_target_reader.hpp"

#include <nlohmann/json.hpp>
#include <regex>

namespace cratebridge {

TargetMusicalSettings read_target_from_xpj_text(
    const std::string& xpj_text, const WarpSettings& remembered_fallback) {
  TargetMusicalSettings out;
  out.bpm = (remembered_fallback.target_bpm > 0.0) ? remembered_fallback.target_bpm : 120.0;
  out.key = remembered_fallback.target_key.empty() ? "C" : remembered_fallback.target_key;
  out.from_xpj = false;

  if (xpj_text.empty()) return out;

  // Try JSON-formatted .xpj first (modern MPC 3.x / fixture format).
  auto j = nlohmann::json::parse(xpj_text, nullptr, false);
  if (!j.is_discarded() && j.is_object()) {
    bool found = false;
    if (j.contains("bpm") && j["bpm"].is_number() && j["bpm"].get<double>() > 0.0) {
      out.bpm = j["bpm"].get<double>();
      found = true;
    } else if (j.contains("tempo") && j["tempo"].is_number() && j["tempo"].get<double>() > 0.0) {
      out.bpm = j["tempo"].get<double>();
      found = true;
    }
    if (j.contains("key") && j["key"].is_string() && !j["key"].get<std::string>().empty()) {
      out.key = j["key"].get<std::string>();
      found = true;
    }
    if (found) {
      out.from_xpj = true;
      return out;
    }
  }

  // Fallback XML/tag scan for legacy XML-like project fixtures.
  static const std::regex re_bpm(R"(<(?:BPM|Tempo)>([0-9]+(?:\.[0-9]+)?)</(?:BPM|Tempo)>)",
                                 std::regex::icase);
  static const std::regex re_key(R"(<(?:Key|RootKey)>([A-G][#b]?m?)</(?:Key|RootKey)>)",
                                 std::regex::icase);
  std::smatch m;
  bool found = false;
  if (std::regex_search(xpj_text, m, re_bpm)) {
    double v = std::stod(m[1].str());
    if (v > 0.0 && v < 400.0) {
      out.bpm = v;
      found = true;
    }
  }
  if (std::regex_search(xpj_text, m, re_key)) {
    out.key = m[1].str();
    found = true;
  }
  out.from_xpj = found;
  return out;
}

}  // namespace cratebridge
