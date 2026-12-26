#include "preview/bpm_key_analyzer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <regex>

namespace cratebridge {

std::string to_string(ValueSource s) {
  switch (s) {
    case ValueSource::Unknown: return "unknown";
    case ValueSource::Metadata: return "metadata";
    case ValueSource::Filename: return "filename";
    case ValueSource::Detection: return "detection";
    case ValueSource::ManualOverride: return "manual";
  }
  return "unknown";
}

int BpmKeyAnalyzer::key_to_semitone(const std::string& key) {
  if (key.empty()) return -1;
  char note = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
  int base = -1;
  switch (note) {
    case 'C': base = 0; break;
    case 'D': base = 2; break;
    case 'E': base = 4; break;
    case 'F': base = 5; break;
    case 'G': base = 7; break;
    case 'A': base = 9; break;
    case 'B': base = 11; break;
    default: return -1;
  }
  if (key.size() >= 2) {
    if (key[1] == '#') base = (base + 1) % 12;
    else if (key[1] == 'b' || key[1] == 'B') base = (base + 11) % 12;
  }
  return base;
}

double BpmKeyAnalyzer::semitone_shift_between(const std::string& orig_key,
                                              const std::string& target_key) {
  int a = key_to_semitone(orig_key);
  int b = key_to_semitone(target_key);
  if (a < 0 || b < 0) return 0.0;
  int diff = b - a;
  if (diff > 6) diff -= 12;
  if (diff < -6) diff += 12;
  return static_cast<double>(diff);
}

namespace {

bool parse_bpm_from_filename(const std::string& name, double& out_bpm) {
  static const std::regex re_bpm(R"((?:^|[^0-9])([4-9][0-9]|1[0-9]{2}|200)(?:\.\d{1,2})?\s*bpm(?:[^a-zA-Z]|$))",
                                 std::regex::icase);
  static const std::regex re_sep(R"([_\-\s]([6-9][0-9]|1[0-8][0-9])[_\-\s])");
  std::smatch m;
  if (std::regex_search(name, m, re_bpm)) {
    out_bpm = std::stod(m[1].str());
    return out_bpm >= 40.0 && out_bpm <= 220.0;
  }
  if (std::regex_search(name, m, re_sep)) {
    out_bpm = std::stod(m[1].str());
    return out_bpm >= 60.0 && out_bpm <= 190.0;
  }
  return false;
}

bool parse_key_from_filename(const std::string& name, std::string& out_key) {
  static const std::regex re_key(R"([_\-\s]([A-G][#b]?m?)(?:[_\-\s.]|$))");
  std::smatch m;
  if (std::regex_search(name, m, re_key)) {
    out_key = m[1].str();
    return true;
  }
  return false;
}

// Simple energy-envelope autocorrelation BPM estimator. Reports low confidence
// on short one-shots so low-confidence samples stay unwarped by default.
void detect_bpm_simple(const StereoFloatBuffer& audio, double& out_bpm, float& out_conf) {
  out_bpm = 0.0;
  out_conf = 0.0f;
  if (audio.empty() || audio.sample_rate == 0) return;
  double duration = static_cast<double>(audio.frames()) / static_cast<double>(audio.sample_rate);
  if (duration < 1.5) return;

  const std::size_t hop = std::max<std::size_t>(1, audio.sample_rate / 100);  // ~10 ms
  std::size_t env_len = audio.frames() / hop;
  if (env_len < 120) return;
  std::vector<float> env(env_len, 0.0f);
  for (std::size_t i = 0; i < env_len; ++i) {
    float acc = 0.0f;
    for (std::size_t j = 0; j < hop; ++j) {
      std::size_t idx = i * hop + j;
      float s = 0.5f * (audio.left[idx] + audio.right[idx]);
      acc += s * s;
    }
    env[i] = std::sqrt(acc / static_cast<float>(hop));
  }
  // Onset-like positive delta.
  for (std::size_t i = env_len - 1; i >= 1; --i) {
    env[i] = std::max(0.0f, env[i] - env[i - 1]);
  }
  env[0] = 0.0f;

  // Search 70..180 BPM.
  double best_score = 0.0;
  double total_score = 0.0;
  double best_bpm = 0.0;
  int count = 0;
  for (int bpm = 70; bpm <= 180; ++bpm) {
    std::size_t lag = static_cast<std::size_t>(std::llround(6000.0 / bpm));
    if (lag >= env_len / 2) continue;
    double corr = 0.0;
    for (std::size_t i = 0; i + lag < env_len; ++i) {
      corr += static_cast<double>(env[i]) * static_cast<double>(env[i + lag]);
    }
    total_score += corr;
    ++count;
    if (corr > best_score) {
      best_score = corr;
      best_bpm = static_cast<double>(bpm);
    }
  }
  if (count > 0 && total_score > 0.0) {
    double mean = total_score / count;
    double ratio = best_score / mean;
    out_bpm = best_bpm;
    out_conf = static_cast<float>(std::clamp((ratio - 1.2) / 2.5, 0.0, 0.90));
  }
}

}  // namespace

SampleMusicalInfo BpmKeyAnalyzer::analyze(const std::string& filename,
                                          const AudioMetadata& meta,
                                          const StereoFloatBuffer& audio,
                                          double manual_bpm,
                                          const std::string& manual_key) {
  SampleMusicalInfo info;

  // BPM priority: Manual > Metadata > Filename > Detection.
  if (manual_bpm > 0.0) {
    info.bpm = manual_bpm;
    info.bpm_confidence = 1.0f;
    info.bpm_source = ValueSource::ManualOverride;
  } else if (meta.has_bpm_tag && meta.bpm_tag > 0.0) {
    info.bpm = meta.bpm_tag;
    info.bpm_confidence = 0.95f;
    info.bpm_source = ValueSource::Metadata;
  } else if (double fn_bpm = 0.0; parse_bpm_from_filename(filename, fn_bpm)) {
    info.bpm = fn_bpm;
    info.bpm_confidence = 0.80f;
    info.bpm_source = ValueSource::Filename;
  } else {
    detect_bpm_simple(audio, info.bpm, info.bpm_confidence);
    if (info.bpm > 0.0) info.bpm_source = ValueSource::Detection;
  }

  // Key priority: Manual > Metadata > Filename.
  if (!manual_key.empty()) {
    info.key = manual_key;
    info.key_confidence = 1.0f;
    info.key_source = ValueSource::ManualOverride;
  } else if (meta.has_key_tag && !meta.key_tag.empty()) {
    info.key = meta.key_tag;
    info.key_confidence = 0.95f;
    info.key_source = ValueSource::Metadata;
  } else if (std::string fn_key; parse_key_from_filename(filename, fn_key)) {
    info.key = fn_key;
    info.key_confidence = 0.75f;
    info.key_source = ValueSource::Filename;
  }

  return info;
}

}  // namespace cratebridge
