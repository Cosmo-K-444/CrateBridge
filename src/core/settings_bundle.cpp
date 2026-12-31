#include "core/settings_bundle.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "core/file_atomic.hpp"
#include "stems/wav_writer.hpp"

namespace cratebridge {
namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxBundleJsonBytes = 8u * 1024u * 1024u;
constexpr std::uint8_t kVaultMagic[8] = {'C', 'B', 'V', 'A', 'U', 'L', 'T', '1'};
constexpr std::size_t kMinVaultBytes = 8u + 16u + 24u + 16u;  // magic + salt + nonce + tag

std::string lowercase_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string base64_encode(const std::uint8_t* data, std::size_t len) {
  static constexpr char kB64[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2u) / 3u) * 4u);
  for (std::size_t i = 0; i < len; i += 3u) {
    std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16;
    if (i + 1u < len) v |= static_cast<std::uint32_t>(data[i + 1u]) << 8;
    if (i + 2u < len) v |= static_cast<std::uint32_t>(data[i + 2u]);
    out.push_back(kB64[(v >> 18) & 0x3Fu]);
    out.push_back(kB64[(v >> 12) & 0x3Fu]);
    out.push_back((i + 1u < len) ? kB64[(v >> 6) & 0x3Fu] : '=');
    out.push_back((i + 2u < len) ? kB64[v & 0x3Fu] : '=');
  }
  return out;
}

bool base64_decode(const std::string& in, std::vector<std::uint8_t>& out) {
  out.clear();
  if (in.empty() || (in.size() % 4u) != 0) return false;
  static const auto kRev = []() {
    std::array<int, 256> t{};
    t.fill(-1);
    const char* alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i) t[static_cast<unsigned char>(alpha[i])] = i;
    return t;
  }();
  for (std::size_t i = 0; i < in.size(); i += 4u) {
    int a = kRev[static_cast<unsigned char>(in[i])];
    int b = kRev[static_cast<unsigned char>(in[i + 1u])];
    int c = (in[i + 2u] == '=') ? -2 : kRev[static_cast<unsigned char>(in[i + 2u])];
    int d = (in[i + 3u] == '=') ? -2 : kRev[static_cast<unsigned char>(in[i + 3u])];
    if (a < 0 || b < 0 || c == -1 || d == -1) return false;
    if (c == -2 && d != -2) return false;
    if ((c == -2 || d == -2) && (i + 4u != in.size())) return false;
    std::uint32_t v = (static_cast<std::uint32_t>(a) << 18) |
                      (static_cast<std::uint32_t>(b) << 12) |
                      (static_cast<std::uint32_t>(c >= 0 ? c : 0) << 6) |
                      static_cast<std::uint32_t>(d >= 0 ? d : 0);
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    if (c >= 0) out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    if (d >= 0) out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
  }
  return true;
}

Error backup_existing_file(const std::string& path) {
  if (path.empty()) return Error::success();
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return Error::success();
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return Error::make(ErrorCode::IoError, "Failed reading file for .bak backup: " + path);
  std::string body((std::istreambuf_iterator<char>(ifs)),
                   std::istreambuf_iterator<char>());
  return atomic_write_text_file(path + ".bak", body);
}

bool looks_like_standalone_settings(const nlohmann::json& j) {
  if (!j.is_object()) return false;
  return j.contains("profiles") || j.contains("warp") || j.contains("favorites") ||
         j.contains("preview_volume") || j.contains("web_companion_port") ||
         j.contains("stems_algorithm") || j.contains("update_notifications");
}

}  // namespace

std::string normalize_custom_json_filename(const std::string& raw,
                                           const std::string& fallback_stem) {
  std::string trimmed = raw;
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) {
    trimmed.erase(trimmed.begin());
  }
  while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
    trimmed.pop_back();
  }
  if (trimmed.size() >= 5u &&
      lowercase_ascii(trimmed.substr(trimmed.size() - 5u)) == ".json") {
    trimmed.resize(trimmed.size() - 5u);
  }
  std::string stem = sanitize_stem_filename_part(trimmed);
  if (stem.empty()) stem = sanitize_stem_filename_part(fallback_stem);
  if (stem.empty()) stem = "cratebridge-backup";
  return stem + ".json";
}

bool is_valid_cbvault_blob(const std::vector<std::uint8_t>& bytes) {
  return bytes.size() >= kMinVaultBytes &&
         std::memcmp(bytes.data(), kVaultMagic, sizeof(kVaultMagic)) == 0;
}

Result<std::string> export_settings_bundle_json(const AppSettings& settings,
                                                const TagStore& tags,
                                                const std::string& vault_path,
                                                bool include_vault) {
  auto sj = nlohmann::json::parse(settings.to_json_string(), nullptr, false);
  auto tj = nlohmann::json::parse(tags.export_bundle_json(), nullptr, false);
  if (sj.is_discarded() || tj.is_discarded()) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::ProtocolError, "Failed serializing settings or tags"));
  }

  nlohmann::json root;
  root["cratebridge_backup_version"] = 1;
  root["settings"] = std::move(sj);
  root["tags"] = std::move(tj);

  if (include_vault && !vault_path.empty()) {
    std::error_code ec;
    if (fs::is_regular_file(vault_path, ec)) {
      std::ifstream ifs(vault_path, std::ios::binary);
      if (!ifs) {
        return Result<std::string>::failure(
            Error::make(ErrorCode::IoError, "Cannot open vault file for export"));
      }
      std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(ifs)),
                                    std::istreambuf_iterator<char>());
      if (!is_valid_cbvault_blob(raw)) {
        return Result<std::string>::failure(
            Error::make(ErrorCode::ProtocolError, "Existing vault file failed CBVAULT1 header check"));
      }
      root["vault_cbv1_b64"] = base64_encode(raw.data(), raw.size());
    }
  }

  return Result<std::string>::success(root.dump(2) + '\n');
}

Result<SettingsBundle> parse_settings_bundle_json(const std::string& json_text) {
  if (json_text.size() > kMaxBundleJsonBytes) {
    return Result<SettingsBundle>::failure(
        Error::make(ErrorCode::ProtocolError, "Settings import file exceeds maximum size"));
  }
  auto j = nlohmann::json::parse(json_text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return Result<SettingsBundle>::failure(
        Error::make(ErrorCode::ProtocolError, "Invalid settings JSON file"));
  }

  SettingsBundle out;
  if (j.contains("settings") && j["settings"].is_object()) {
    const int bver = j.value("cratebridge_backup_version", 1);
    if (bver != 1) {
      return Result<SettingsBundle>::failure(
          Error::make(ErrorCode::Unsupported, "Unsupported settings backup version"));
    }
    auto sres = AppSettings::from_json_string(j["settings"].dump());
    if (!sres.ok()) return Result<SettingsBundle>::failure(sres.error);
    out.settings = std::move(sres.value);

    if (j.contains("tags")) {
      if (!j["tags"].is_object()) {
        return Result<SettingsBundle>::failure(
            Error::make(ErrorCode::ProtocolError, "Invalid tags object in backup bundle"));
      }
      auto tres = out.tags.import_bundle_json(j["tags"].dump());
      if (!tres.ok()) return Result<SettingsBundle>::failure(tres.error);
      out.has_tags = true;
    }

    if (j.contains("vault_cbv1_b64")) {
      if (!j["vault_cbv1_b64"].is_string()) {
        return Result<SettingsBundle>::failure(
            Error::make(ErrorCode::ProtocolError, "Invalid vault payload in backup bundle"));
      }
      std::vector<std::uint8_t> decoded;
      if (!base64_decode(j["vault_cbv1_b64"].get<std::string>(), decoded) ||
          !is_valid_cbvault_blob(decoded)) {
        return Result<SettingsBundle>::failure(
            Error::make(ErrorCode::ProtocolError, "Corrupt vault payload (expected CBVAULT1 header)"));
      }
      out.has_vault = true;
      out.vault_bytes = std::move(decoded);
    }
    return Result<SettingsBundle>::success(std::move(out));
  }

  if (!looks_like_standalone_settings(j)) {
    return Result<SettingsBundle>::failure(
        Error::make(ErrorCode::ProtocolError, "JSON is not a CrateBridge settings backup"));
  }
  auto sres = AppSettings::from_json_string(json_text);
  if (!sres.ok()) return Result<SettingsBundle>::failure(sres.error);
  out.settings = std::move(sres.value);
  return Result<SettingsBundle>::success(std::move(out));
}

Error apply_settings_bundle_to_disk(const SettingsBundle& bundle,
                                    const std::string& settings_path,
                                    const std::string& tags_path,
                                    const std::string& vault_path) {
  if (auto e = backup_existing_file(settings_path); !e.ok()) return e;
  if (bundle.has_tags) {
    if (auto e = backup_existing_file(tags_path); !e.ok()) return e;
  }
  if (bundle.has_vault && !vault_path.empty()) {
    if (auto e = backup_existing_file(vault_path); !e.ok()) return e;
  }

  if (!settings_path.empty()) {
    if (auto e = atomic_write_text_file(settings_path, bundle.settings.to_json_string()); !e.ok()) {
      return e;
    }
  }
  if (bundle.has_tags && !tags_path.empty()) {
    if (auto e = atomic_write_text_file(tags_path, bundle.tags.export_bundle_json()); !e.ok()) {
      return e;
    }
  }
  if (bundle.has_vault && !vault_path.empty()) {
    if (!is_valid_cbvault_blob(bundle.vault_bytes)) {
      return Error::make(ErrorCode::ProtocolError, "Invalid CBVAULT1 bytes");
    }
    std::string raw(reinterpret_cast<const char*>(bundle.vault_bytes.data()),
                    bundle.vault_bytes.size());
    if (auto e = atomic_write_text_file(vault_path, raw); !e.ok()) return e;
  }
  return Error::success();
}

bool rescue_preserved_launcher_data(const std::string& target_dir,
                                    const std::vector<std::string>& candidate_dirs) {
  if (target_dir.empty()) return false;
  std::error_code ec;
  fs::path tgt(target_dir);
  if (fs::is_regular_file(tgt / "cratebridge.vault", ec)) {
    return false;
  }
  if (fs::is_regular_file(tgt / "cratebridge-settings.json", ec)) {
    auto cur_s = AppSettings::load_from_file((tgt / "cratebridge-settings.json").string());
    if (cur_s.ok() && !cur_s.value.profiles.empty()) {
      return false;
    }
  }

  fs::path tgt_canon = fs::weakly_canonical(tgt, ec);
  if (ec) tgt_canon = tgt;

  fs::path best_dir;
  fs::file_time_type best_mtime{};
  bool have_best = false;
  for (const auto& cand_str : candidate_dirs) {
    if (cand_str.empty()) continue;
    fs::path cand(cand_str);
    if (!fs::is_directory(cand, ec)) continue;
    fs::path cand_canon = fs::weakly_canonical(cand, ec);
    if (ec) cand_canon = cand;
    if (cand_canon == tgt_canon) continue;

    bool has_vault = fs::is_regular_file(cand / "cratebridge.vault", ec);
    bool has_profiles = false;
    if (!has_vault && fs::is_regular_file(cand / "cratebridge-settings.json", ec)) {
      auto cs = AppSettings::load_from_file((cand / "cratebridge-settings.json").string());
      has_profiles = cs.ok() && !cs.value.profiles.empty();
    }
    if (!has_vault && !has_profiles) continue;

    fs::file_time_type mt{};
    if (has_vault) {
      mt = fs::last_write_time(cand / "cratebridge.vault", ec);
    } else {
      mt = fs::last_write_time(cand / "cratebridge-settings.json", ec);
    }
    if (!have_best || (!ec && mt > best_mtime)) {
      best_dir = cand;
      best_mtime = mt;
      have_best = true;
    }
  }
  if (!have_best) return false;

  bool copied_any = false;
  for (const char* fname : {
           "cratebridge-settings.json",
           "cratebridge-tags.json",
           "cratebridge.vault",
           "cratebridge.autounlock",
       }) {
    fs::path src_f = best_dir / fname;
    if (!fs::is_regular_file(src_f, ec)) continue;
    std::ifstream ifs(src_f, std::ios::binary);
    if (!ifs) continue;
    std::string body((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
    fs::path dst_f = tgt / fname;
    if (fs::is_regular_file(dst_f, ec)) {
      if (!backup_existing_file(dst_f.string()).ok()) continue;
    }
    if (atomic_write_text_file(dst_f.string(), body).ok()) {
      copied_any = true;
    }
  }
  return copied_any;
}

}  // namespace cratebridge
