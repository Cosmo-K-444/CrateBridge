#include "core/app_state.hpp"

#include <fstream>
#include <nlohmann/json.hpp>

#include "core/error.hpp"

namespace cratebridge {

namespace {
using json = nlohmann::json;

SourceKind kind_from_json(const std::string& s) {
  if (s == "smb") return SourceKind::Smb;
  if (s == "afp") return SourceKind::Afp;
  if (s == "fake") return SourceKind::Fake;
  return SourceKind::Local;
}
}  // namespace

Error AppSettings::save_to_file(const std::string& path) const {
  json j;
  j["show_hidden"] = show_hidden;
  j["follow_external_symlinks"] = follow_external_symlinks;
  j["cache_max_bytes"] = cache_max_bytes;
  j["web_companion_port"] = web_companion_port;
  j["web_companion_enabled"] = web_companion_enabled;
  j["web_allow_lan"] = web_allow_lan;
  j["vault_dont_ask_again"] = vault_dont_ask_again;
  j["warp"] = {
      {"bpm_warp_enabled", warp.bpm_warp_enabled},
      {"pitch_warp_enabled", warp.pitch_warp_enabled},
      {"engine", warp.engine},
      {"target_bpm", warp.target_bpm},
      {"target_key", warp.target_key},
      {"target_from_xpj", warp.target_from_xpj},
  };
  j["profiles"] = json::array();
  for (const auto& p : profiles) {
    // Passwords/secrets are NEVER persisted here (only opaque vault key).
    j["profiles"].push_back({
        {"id", p.id},
        {"kind", to_string(p.kind)},
        {"label", p.label},
        {"host", p.host},
        {"port", p.port},
        {"share", p.share},
        {"subpath", p.subpath},
        {"username", p.username},
        {"guest", p.guest},
        {"secret_vault_key", p.secret_vault_key},
        {"last_node_id", p.last_node_id},
        {"require_encryption", p.require_encryption},
    });
  }

  std::ofstream ofs(path);
  if (!ofs) {
    return Error::make(ErrorCode::IoError, "Cannot open settings file for writing");
  }
  ofs << j.dump(2) << '\n';
  return ofs.good() ? Error::success()
                    : Error::make(ErrorCode::IoError, "Failed writing settings file");
}

Result<AppSettings> AppSettings::load_from_file(const std::string& path) {
  std::ifstream ifs(path);
  if (!ifs) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::NotFound, "Settings file not found"));
  }
  json j;
  try {
    ifs >> j;
  } catch (const std::exception& ex) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::ProtocolError, std::string("Invalid settings JSON: ") + ex.what()));
  }

  AppSettings s;
  s.show_hidden = j.value("show_hidden", false);
  s.follow_external_symlinks = j.value("follow_external_symlinks", false);
  s.cache_max_bytes = j.value("cache_max_bytes", s.cache_max_bytes);
  s.web_companion_port = j.value("web_companion_port", s.web_companion_port);
  s.web_companion_enabled = j.value("web_companion_enabled", true);
  s.web_allow_lan = j.value("web_allow_lan", false);
  s.vault_dont_ask_again = j.value("vault_dont_ask_again", false);

  if (j.contains("warp") && j["warp"].is_object()) {
    const auto& w = j["warp"];
    s.warp.bpm_warp_enabled = w.value("bpm_warp_enabled", false);
    s.warp.pitch_warp_enabled = w.value("pitch_warp_enabled", false);
    s.warp.engine = w.value("engine", std::string("signalsmith"));
    if (s.warp.engine != "signalsmith") {
      // Silently migrate legacy "rubberband_r3" (removed) to Signalsmith Stretch.
      s.warp.engine = "signalsmith";
    }
    s.warp.target_bpm = w.value("target_bpm", 120.0);
    s.warp.target_key = w.value("target_key", std::string("C"));
    s.warp.target_from_xpj = w.value("target_from_xpj", false);
  }

  if (j.contains("profiles") && j["profiles"].is_array()) {
    for (const auto& jp : j["profiles"]) {
      SourceProfile p;
      p.id = jp.value("id", std::string{});
      p.kind = kind_from_json(jp.value("kind", std::string("local")));
      p.label = jp.value("label", std::string{});
      p.host = jp.value("host", std::string{});
      p.port = jp.value("port", static_cast<std::uint16_t>(0));
      p.share = jp.value("share", std::string{});
      p.subpath = jp.value("subpath", std::string{});
      p.username = jp.value("username", std::string{});
      p.guest = jp.value("guest", false);
      p.secret_vault_key = jp.value("secret_vault_key", std::string{});
      p.last_node_id = jp.value("last_node_id", std::string{});
      p.require_encryption = jp.value("require_encryption", false);
      s.profiles.push_back(std::move(p));
    }
  }
  return Result<AppSettings>::success(std::move(s));
}

}  // namespace cratebridge
