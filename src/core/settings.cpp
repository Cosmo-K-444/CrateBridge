#include "core/app_state.hpp"

#include <nlohmann/json.hpp>
#include <fstream>

#include "core/error.hpp"
#include "core/file_atomic.hpp"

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

std::string AppSettings::to_json_string() const {
  json j;
  j["show_hidden"] = show_hidden;
  j["show_system_drive"] = show_system_drive;
  j["follow_external_symlinks"] = follow_external_symlinks;
  j["cache_max_bytes"] = cache_max_bytes;
  j["web_companion_port"] = web_companion_port;
  j["web_companion_enabled"] = web_companion_enabled;
  j["web_allow_lan"] = web_allow_lan;
  j["vault_dont_ask_again"] = vault_dont_ask_again;
  j["preview_loop"] = preview_loop;
  j["preview_volume"] = std::clamp(preview_volume, 0.0f, 1.0f);
  j["update_notifications"] = update_notifications;
  j["auto_update"] = auto_update;
  j["stems_algorithm"] = stems_algorithm.empty() ? std::string("fast_dsp") : stems_algorithm;
  j["stems_quality"] = (stems_quality == "hq") ? "hq" : "fast";
  j["stems_onnx_threads"] = std::clamp(stems_onnx_threads, 1, 4);
  if (!stems_export_dir.empty()) {
    j["stems_export_dir"] = stems_export_dir;
  }
  if (!screenshot_dir.empty()) {
    j["screenshot_dir"] = screenshot_dir;
  }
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

  j["favorites"] = json::array();
  for (const auto& f : favorites) {
    j["favorites"].push_back({
        {"is_local", f.is_local},
        {"source_key", f.source_key},
        {"profile_id", f.profile_id},
        {"local_root", f.local_root},
        {"node_id", f.node_id},
        {"name", f.name},
        {"is_dir", f.is_dir},
    });
  }

  j["browse_spots"] = json::object();
  for (const auto& kv : browse_spots) {
    if (kv.first.empty()) continue;
    j["browse_spots"][kv.first] = {
        {"dir_id", kv.second.dir_id},
        {"selected_index", kv.second.selected_index},
        {"scroll_y", kv.second.scroll_y},
    };
  }

  j["sample_trims"] = json::object();
  std::size_t trim_written = 0;
  for (const auto& kv : sample_trims) {
    if (kv.first.empty()) continue;
    if (kv.second.start_ratio <= 0.0005f && kv.second.end_ratio >= 0.9995f) continue;
    j["sample_trims"][kv.first] = {
        {"s", std::clamp(kv.second.start_ratio, 0.0f, 1.0f)},
        {"e", std::clamp(kv.second.end_ratio, 0.0f, 1.0f)},
    };
    if (++trim_written >= 512) break;
  }

  return j.dump(2) + '\n';
}

Error AppSettings::save_to_file(const std::string& path) const {
  return atomic_write_text_file(path, to_json_string());
}

Result<AppSettings> AppSettings::load_from_file(const std::string& path) {
  std::ifstream ifs(path);
  if (!ifs) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::NotFound, "Settings file not found"));
  }
  std::string body((std::istreambuf_iterator<char>(ifs)),
                   std::istreambuf_iterator<char>());
  return from_json_string(body);
}

Result<AppSettings> AppSettings::from_json_string(const std::string& json_text) {
  json j;
  try {
    j = json::parse(json_text);
  } catch (const std::exception& ex) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::ProtocolError, std::string("Invalid settings JSON: ") + ex.what()));
  }
  if (!j.is_object()) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::ProtocolError, "Settings JSON must be an object"));
  }

  AppSettings s;
  s.show_hidden = j.value("show_hidden", false);
  s.show_system_drive = j.value("show_system_drive", false);
  s.follow_external_symlinks = j.value("follow_external_symlinks", false);
  s.cache_max_bytes = j.value("cache_max_bytes", s.cache_max_bytes);
  s.web_companion_port = j.value("web_companion_port", s.web_companion_port);
  s.web_companion_enabled = j.value("web_companion_enabled", true);
  s.web_allow_lan = j.value("web_allow_lan", false);
  s.vault_dont_ask_again = j.value("vault_dont_ask_again", false);
  s.preview_loop = j.value("preview_loop", false);
  s.preview_volume = std::clamp(j.value("preview_volume", 0.28f), 0.0f, 1.0f);
  s.update_notifications = j.value("update_notifications", true);
  s.auto_update = j.value("auto_update", false);
  s.stems_algorithm = j.value("stems_algorithm", std::string("fast_dsp"));
  if (s.stems_algorithm.empty()) s.stems_algorithm = "fast_dsp";
  s.stems_quality = (j.value("stems_quality", std::string("fast")) == "hq") ? "hq" : "fast";
  s.stems_onnx_threads = std::clamp(j.value("stems_onnx_threads", 2), 1, 4);
  s.stems_export_dir = j.value("stems_export_dir", std::string{});
  s.screenshot_dir = j.value("screenshot_dir", std::string{});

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
    if (s.warp.target_key.empty()) s.warp.target_key = "C";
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
  if (j.contains("favorites") && j["favorites"].is_array()) {
    for (const auto& jf : j["favorites"]) {
      FavoriteEntry f;
      f.is_local = jf.value("is_local", false);
      f.source_key = jf.value("source_key", std::string{});
      f.profile_id = jf.value("profile_id", std::string{});
      f.local_root = jf.value("local_root", std::string{});
      f.node_id = jf.value("node_id", std::string{});
      f.name = jf.value("name", std::string{});
      f.is_dir = jf.value("is_dir", false);
      if (!f.name.empty() && !f.source_key.empty()) {
        s.favorites.push_back(std::move(f));
      }
    }
  }
  if (j.contains("browse_spots") && j["browse_spots"].is_object()) {
    for (auto it = j["browse_spots"].begin(); it != j["browse_spots"].end(); ++it) {
      if (it.key().empty() || !it.value().is_object()) continue;
      BrowseSpot bs;
      bs.dir_id = it.value().value("dir_id", std::string{});
      bs.selected_index = it.value().value("selected_index", -1);
      bs.scroll_y = it.value().value("scroll_y", 0);
      s.browse_spots[it.key()] = std::move(bs);
    }
  }
  if (j.contains("sample_trims") && j["sample_trims"].is_object()) {
    for (auto it = j["sample_trims"].begin(); it != j["sample_trims"].end(); ++it) {
      if (it.key().empty() || !it.value().is_object()) continue;
      float sr = std::clamp(it.value().value("s", 0.0f), 0.0f, 1.0f);
      float er = std::clamp(it.value().value("e", 1.0f), 0.0f, 1.0f);
      if (er <= sr + 0.004f) continue;
      if (sr <= 0.0005f && er >= 0.9995f) continue;
      SampleTrimSpot st;
      st.start_ratio = sr;
      st.end_ratio = er;
      s.sample_trims[it.key()] = st;
      if (s.sample_trims.size() >= 512) break;
    }
  }
  return Result<AppSettings>::success(std::move(s));
}

}  // namespace cratebridge
