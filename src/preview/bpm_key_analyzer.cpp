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

std::string BpmKeyAnalyzer::transpose_key_name(const std::string& orig_key,
                                               double semitones) {
  if (orig_key.empty()) return "";
  const int semi = static_cast<int>(std::llround(semitones));
  if (semi == 0) return orig_key;
  const int pc = key_to_semitone(orig_key);
  if (pc < 0) return "";
  std::size_t pos = 1;
  if (pos < orig_key.size() && (orig_key[pos] == '#' || orig_key[pos] == 'b' || orig_key[pos] == 'B')) {
    ++pos;
  }
  while (pos < orig_key.size() && orig_key[pos] == ' ') ++pos;
  std::string tail;
  for (; pos < orig_key.size(); ++pos) {
    tail.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(orig_key[pos]))));
  }
  const bool is_minor = (!tail.empty() && tail[0] == 'm' && tail.rfind("maj", 0) != 0);
  const int new_pc = ((pc + semi) % 12 + 12) % 12;
  static const char* const kKeyNames[12] = {
      "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return std::string(kKeyNames[new_pc]) + (is_minor ? "m" : "");
}

namespace {

bool parse_bpm_from_filename(const std::string& name, double& out_bpm) {
  static const std::regex re_bpm(
      R"((?:^|[^0-9])((?:[4-9][0-9]|1[0-9]{2}|2[0-1][0-9]|220)(?:\.\d{1,2})?)\s*bpm(?:[^a-zA-Z]|$))",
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

}  // namespace

bool BpmKeyAnalyzer::parse_key_from_filename(const std::string& name, std::string& out_key) {
  out_key.clear();
  std::string stem = name;
  auto slash = stem.find_last_of("/\\");
  if (slash != std::string::npos) stem = stem.substr(slash + 1);
  auto dot = stem.find_last_of('.');
  if (dot != std::string::npos && dot > 0) stem = stem.substr(0, dot);

  bool has_upper = false;
  bool has_lower = false;
  for (unsigned char ch : stem) {
    if (std::isupper(ch)) has_upper = true;
    else if (std::islower(ch)) has_lower = true;
  }
  const bool is_all_caps = has_upper && !has_lower;

  // Priority 1: explicit key token right after "<digits>[_- ]*BPM[_- ]+".
  static const std::regex re_post_bpm(
      R"([0-9]+(?:\.[0-9]+)?[ \t_-]*[Bb][Pp][Mm][ \t_-]+([A-Ga-g])([#b]?)(?:[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m|M)(?:[79])?)?(?=[_\-\s.)\]]|$))");
  std::smatch bpm_m;
  if (std::regex_search(stem, bpm_m, re_post_bpm)) {
    std::string norm;
    norm.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(bpm_m[1].str()[0]))));
    if (bpm_m[2].matched && !bpm_m[2].str().empty()) {
      norm.push_back(bpm_m[2].str()[0]);
    }
    std::string suf = bpm_m[3].matched ? bpm_m[3].str() : std::string{};
    std::string suf_low = suf;
    std::transform(suf_low.begin(), suf_low.end(), suf_low.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (suf_low == "m" || suf_low == "min" || suf_low == "minor") {
      norm.push_back('m');
    }
    out_key = std::move(norm);
    return true;
  }

  // Priority 2: general separated key tokens (ALL-CAPS stems also map <NOTE>M to minor).
  static const std::regex re_key(
      R"((?:^|[_\-\s(\[])(([A-G])([#b]?)(?:[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m|M)(?:[79])?)?|([a-g])(?:([#b])(?:[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m)(?:[79])?)?|[ \t]*([Mm][Aa][Jj](?:[Oo][Rr])?|[Mm][Ii][Nn](?:[Oo][Rr])?|m)(?:[79])?))(?:(?=[_\-\s.)\]])|$))");

  int best_score = 0;
  std::string best_key;
  for (std::sregex_iterator it(stem.begin(), stem.end(), re_key), end; it != end; ++it) {
    const std::smatch& m = *it;
    char root_ch = '\0';
    char acc_ch = '\0';
    std::string qual;
    if (m[2].matched) {
      root_ch = m[2].str()[0];
      if (m[3].matched && !m[3].str().empty()) acc_ch = m[3].str()[0];
      if (m[4].matched) qual = m[4].str();
      // Ignore mixed-case "<NOTE>M" unless the stem is ALL-CAPS (avoids FM/AM non-key tokens).
      if (qual == "M" && !is_all_caps) {
        qual.clear();
      }
    } else if (m[5].matched) {
      root_ch = m[5].str()[0];
      if (m[6].matched && !m[6].str().empty()) acc_ch = m[6].str()[0];
      if (m[7].matched) qual = m[7].str();
      else if (m[8].matched) qual = m[8].str();
    } else {
      continue;
    }

    int score = 1;
    if (acc_ch != '\0' && !qual.empty()) score = 3;
    else if (acc_ch != '\0' || !qual.empty()) score = 2;

    std::string norm;
    norm.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(root_ch))));
    if (acc_ch == '#' || acc_ch == 'b') norm.push_back(acc_ch);
    std::string suf = qual;
    std::transform(suf.begin(), suf.end(), suf.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (suf == "m" || suf == "min" || suf == "minor") {
      norm.push_back('m');
    }

    // Prefer more explicit key tokens over bare leading letters (e.g. "E-Piano_F#m_120" -> "F#m").
    if (score >= best_score) {
      best_score = score;
      best_key = std::move(norm);
    }
  }
  if (best_key.empty()) return false;
  out_key = std::move(best_key);
  return true;
}

namespace {

// Lightweight harmonic chromagram key estimator for tonal audio without key tags.
// Gates strictly on duration >= 0.35 s, tonal chroma concentration, and Krumhansl
// template correlation so percussive/atonal one-shots remain low-confidence skipped.
void detect_key_chroma(const StereoFloatBuffer& audio, std::string& out_key, float& out_conf) {
  out_key.clear();
  out_conf = 0.0f;
  if (audio.empty() || audio.sample_rate == 0) return;
  const double duration = static_cast<double>(audio.frames()) / static_cast<double>(audio.sample_rate);
  if (duration < 0.35) return;

  const std::size_t stride = std::max<std::size_t>(1, audio.sample_rate / 11025);
  const double eff_sr = static_cast<double>(audio.sample_rate) / static_cast<double>(stride);
  if (eff_sr < 4000.0) return;

  const std::size_t max_in = std::min<std::size_t>(audio.frames(), audio.sample_rate * 12u);
  std::vector<float> mono;
  mono.reserve(max_in / stride + 1);
  // Anti-alias boxcar average across each stride window before decimation.
  const float inv_2stride = 0.5f / static_cast<float>(stride);
  for (std::size_t i = 0; i + stride <= max_in; i += stride) {
    float acc = 0.0f;
    for (std::size_t k = 0; k < stride; ++k) {
      acc += audio.left[i + k] + audio.right[i + k];
    }
    mono.push_back(acc * inv_2stride);
  }
  if (mono.size() < 2048) return;

  constexpr int kMinMidi = 40;  // E2 (~82.4 Hz) .. B5 (~987.8 Hz) resolved with win=8192
  constexpr int kMaxMidi = 83;
  constexpr int kNumBins = kMaxMidi - kMinMidi + 1;
  double coeff[kNumBins]{};
  for (int b = 0; b < kNumBins; ++b) {
    const double freq = 440.0 * std::pow(2.0, (static_cast<double>(kMinMidi + b) - 69.0) / 12.0);
    const double w = (2.0 * 3.14159265358979323846 * freq) / eff_sr;
    coeff[b] = 2.0 * std::cos(w);
  }

  const std::size_t win = std::min<std::size_t>(8192, mono.size());
  std::size_t hop = std::max<std::size_t>(1, win / 2);
  if (mono.size() > win) {
    const std::size_t span = mono.size() - win;
    const std::size_t est_frames = span / hop + 1;
    if (est_frames > 28) {
      hop = std::max<std::size_t>(hop, span / 27);
    } else if (est_frames < 4) {
      hop = std::max<std::size_t>(512, span / 3);
    }
  }
  std::vector<double> hann(win, 0.0);
  for (std::size_t n = 0; n < win; ++n) {
    hann[n] = 0.5 * (1.0 - std::cos((2.0 * 3.14159265358979323846 * static_cast<double>(n)) /
                                    static_cast<double>(win - 1)));
  }

  double chroma[12]{};
  double total_energy = 0.0;
  int voiced_frames = 0;
  for (std::size_t start = 0; start + win <= mono.size(); start += hop) {
    double sum_sq = 0.0;
    for (std::size_t n = 0; n < win; ++n) {
      double s = static_cast<double>(mono[start + n]);
      sum_sq += s * s;
    }
    const double rms = std::sqrt(sum_sq / static_cast<double>(win));
    if (rms < 0.005) continue;
    ++voiced_frames;

    double frame_bins[kNumBins]{};
    double frame_sum = 0.0;
    for (int b = 0; b < kNumBins; ++b) {
      const double c = coeff[b];
      double q0 = 0.0;
      double q1 = 0.0;
      double q2 = 0.0;
      for (std::size_t n = 0; n < win; ++n) {
        q0 = c * q1 - q2 + static_cast<double>(mono[start + n]) * hann[n];
        q2 = q1;
        q1 = q0;
      }
      double pwr = q1 * q1 + q2 * q2 - q1 * q2 * c;
      if (pwr < 0.0) pwr = 0.0;
      double mag = std::sqrt(pwr);
      frame_bins[b] = mag;
      frame_sum += mag;
    }
    if (frame_sum > 1e-9) {
      for (int b = 0; b < kNumBins; ++b) {
        const double wnorm = frame_bins[b] / frame_sum;
        chroma[(kMinMidi + b) % 12] += wnorm;
        total_energy += wnorm;
      }
    }
  }
  if (voiced_frames == 0 || total_energy <= 1e-6) return;

  double max_c = 0.0;
  int pc_bins[12]{};
  for (int b = 0; b < kNumBins; ++b) ++pc_bins[(kMinMidi + b) % 12];
  total_energy = 0.0;
  for (int pc = 0; pc < 12; ++pc) {
    if (pc_bins[pc] > 0) chroma[pc] /= static_cast<double>(pc_bins[pc]);
    total_energy += chroma[pc];
    if (chroma[pc] > max_c) max_c = chroma[pc];
  }
  const double mean_c = total_energy / 12.0;
  const double peak_ratio = (mean_c > 0.0) ? (max_c / mean_c) : 0.0;
  if (peak_ratio < 1.50) return;  // Flat/noisy spectrum (atonal drum or noise).

  static const double kMajProf[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09,
                                      2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
  static const double kMinProf[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53,
                                      2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
  static const char* const kKeyNames[12] = {
      "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

  auto pearson = [&](const double prof[12], int shift) -> double {
    double mx = 0.0;
    double my = 0.0;
    for (int i = 0; i < 12; ++i) {
      mx += chroma[(i + shift) % 12];
      my += prof[i];
    }
    mx /= 12.0;
    my /= 12.0;
    double num = 0.0;
    double dx2 = 0.0;
    double dy2 = 0.0;
    for (int i = 0; i < 12; ++i) {
      double dx = chroma[(i + shift) % 12] - mx;
      double dy = prof[i] - my;
      num += dx * dy;
      dx2 += dx * dx;
      dy2 += dy * dy;
    }
    double den = std::sqrt(dx2 * dy2);
    return (den > 1e-12) ? (num / den) : 0.0;
  };

  int best_pc = 0;
  bool best_minor = false;
  double best_r = -1.0;
  double second_r = -1.0;
  for (int pc = 0; pc < 12; ++pc) {
    double r_maj = pearson(kMajProf, pc);
    double r_min = pearson(kMinProf, pc);
    for (int m = 0; m < 2; ++m) {
      double r = (m == 0) ? r_maj : r_min;
      if (r > best_r) {
        if ((pc != best_pc || (m == 1) != best_minor) && best_r > second_r) {
          second_r = best_r;
        }
        best_r = r;
        best_pc = pc;
        best_minor = (m == 1);
      } else if (pc != best_pc && r > second_r) {
        second_r = r;
      }
    }
  }

  if (best_r < 0.55) return;
  const double margin = std::max(0.0, best_r - std::max(0.0, second_r));
  float conf = static_cast<float>(std::clamp(
      0.50 + 0.36 * (best_r - 0.45) + 0.25 * margin +
          0.04 * std::min(3.5, peak_ratio - 1.25),
      0.0, 0.90));
  if (conf < 0.50f) return;
  out_key = std::string(kKeyNames[best_pc]) + (best_minor ? "m" : "");
  out_conf = conf;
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

  // Key priority: Manual > Metadata > Filename > Audio Chroma Detection.
  if (!manual_key.empty()) {
    info.key = manual_key;
    info.key_confidence = 1.0f;
    info.key_source = ValueSource::ManualOverride;
  } else if (meta.has_key_tag && !meta.key_tag.empty()) {
    info.key = meta.key_tag;
    info.key_confidence = 0.95f;
    info.key_source = ValueSource::Metadata;
  } else if (std::string fn_key; BpmKeyAnalyzer::parse_key_from_filename(filename, fn_key)) {
    info.key = fn_key;
    info.key_confidence = 0.75f;
    info.key_source = ValueSource::Filename;
  } else {
    detect_key_chroma(audio, info.key, info.key_confidence);
    if (!info.key.empty()) info.key_source = ValueSource::Detection;
  }

  return info;
}

}  // namespace cratebridge
