#include "preview/xpj_target_reader.hpp"

#include <nlohmann/json.hpp>
#include <regex>
#include <vector>

#include "mpc-files/gzip_inflate.hpp"

namespace cratebridge {

namespace {
void find_tempo_key_recursive(const nlohmann::json& j, double& bpm, std::string& key, bool& found) {
  if (j.is_object()) {
    if (!found || bpm <= 0.0) {
      for (const char* k : {"masterTempo", "bpm", "tempo"}) {
        if (j.contains(k) && j[k].is_number()) {
          double v = j[k].get<double>();
          if (v >= 20.0 && v <= 400.0) {
            bpm = v;
            found = true;
            break;
          }
        }
      }
    }
    if (key.empty()) {
      for (const char* k : {"key", "rootKey", "scaleKey"}) {
        if (j.contains(k) && j[k].is_string() && !j[k].get<std::string>().empty()) {
          key = j[k].get<std::string>();
          found = true;
          break;
        }
      }
    }
    for (auto it = j.begin(); it != j.end(); ++it) {
      if (it->is_object() || it->is_array()) {
        find_tempo_key_recursive(*it, bpm, key, found);
      }
    }
  } else if (j.is_array()) {
    for (const auto& el : j) {
      if (el.is_object() || el.is_array()) {
        find_tempo_key_recursive(el, bpm, key, found);
      }
    }
  }
}
}  // namespace

TargetMusicalSettings read_target_from_xpj_text(
    const std::string& xpj_text, const WarpSettings& remembered_fallback) {
  TargetMusicalSettings out;
  out.bpm = (remembered_fallback.target_bpm > 0.0) ? remembered_fallback.target_bpm : 120.0;
  out.key = remembered_fallback.target_key.empty() ? "C" : remembered_fallback.target_key;
  out.from_xpj = false;

  if (xpj_text.empty()) return out;

  std::vector<std::uint8_t> raw(xpj_text.begin(), xpj_text.end());
  std::vector<std::uint8_t> inflated;
  std::string decoded_text;
  if (try_inflate_gzip(raw, inflated)) {
    decoded_text.assign(inflated.begin(), inflated.end());
  } else {
    std::size_t off = find_mpc_payload_offset(raw);
    decoded_text.assign(raw.begin() + static_cast<std::ptrdiff_t>(off), raw.end());
  }

  // Try JSON-formatted .xpj first (flat or nested modern MPC 3.x format).
  auto j = nlohmann::json::parse(decoded_text, nullptr, false);
  if (!j.is_discarded() && j.is_object()) {
    bool found = false;
    double bpm = out.bpm;
    std::string key;
    find_tempo_key_recursive(j, bpm, key, found);
    if (found) {
      out.bpm = bpm;
      if (!key.empty()) out.key = key;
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
  if (std::regex_search(decoded_text, m, re_bpm)) {
    double v = std::stod(m[1].str());
    if (v > 0.0 && v < 400.0) {
      out.bpm = v;
      found = true;
    }
  }
  if (std::regex_search(decoded_text, m, re_key)) {
    out.key = m[1].str();
    found = true;
  }
  out.from_xpj = found;
  return out;
}

}  // namespace cratebridge
