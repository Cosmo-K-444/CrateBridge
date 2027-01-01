#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "core/profile.hpp"
#include "core/tag_store.hpp"

namespace cratebridge {

enum class RunMode {
  OverlayAddIn,       // Opt-in startup add-in alongside acvs
  StandaloneTakeover, // Standalone Launcher fallback (acvs stopped)
  HostTest,
};

struct WarpSettings {
  bool bpm_warp_enabled = false;
  bool pitch_warp_enabled = false;
  std::string engine = "signalsmith";  // Signalsmith Stretch only
  double target_bpm = 120.0;
  std::string target_key = "C";
  bool target_from_xpj = false;
};

struct FavoriteEntry {
  bool is_local = false;
  std::string source_key;
  std::string profile_id;
  std::string local_root;
  std::string node_id;
  std::string name;
  bool is_dir = false;
};

struct BrowseSpot {
  std::string dir_id;
  int selected_index = -1;
  int scroll_y = 0;
};

struct SampleTrimSpot {
  float start_ratio = 0.0f;
  float end_ratio = 1.0f;
};

struct AppSettings {
  bool show_hidden = false;
  bool show_system_drive = false;
  bool follow_external_symlinks = false;
  std::uint64_t cache_max_bytes = 256ull * 1024ull * 1024ull;
  std::uint16_t web_companion_port = 8765;
  bool web_companion_enabled = true;
  bool web_allow_lan = false;
  bool vault_dont_ask_again = false;  // Convenience-only (D9)
  bool preview_loop = false;
  float preview_volume = 0.28f;
  bool update_notifications = true;
  bool auto_update = false;
  std::string screenshot_dir;
  std::string stems_algorithm = "fast_dsp";
  std::string stems_quality = "fast";  // "fast" (25% overlap) | "hq" (50% overlap, 2 shifts)
  int stems_onnx_threads = 2;          // 1..4 ORT intra-op threads
  std::string stems_export_dir;
  WarpSettings warp;
  std::vector<SourceProfile> profiles;
  std::vector<FavoriteEntry> favorites;
  std::map<std::string, BrowseSpot> browse_spots;
  std::map<std::string, SampleTrimSpot> sample_trims;

  std::string to_json_string() const;
  static Result<AppSettings> from_json_string(const std::string& json_text);
  Error save_to_file(const std::string& path) const;
  static Result<AppSettings> load_from_file(const std::string& path);
};

struct HealthStatus {
#ifdef CRATEBRIDGE_VERSION
  std::string version = CRATEBRIDGE_VERSION;
#else
  std::string version = "0.1.0";
#endif
  RunMode mode = RunMode::StandaloneTakeover;
  std::string start_time_utc;
  std::string active_source_label;
  std::string connected_profile_id;
  std::vector<std::string> connected_profile_ids;
  std::string last_error;
  std::string last_restore_result;
  bool alsa_open = false;
  bool drm_active = false;
  bool afp_helper_connected = false;
  std::vector<std::string> connection_history;

  bool is_profile_connected(const std::string& id) const {
    if (id.empty()) return false;
    if (std::find(connected_profile_ids.begin(), connected_profile_ids.end(), id) !=
        connected_profile_ids.end()) {
      return true;
    }
    return connected_profile_id == id;
  }

  void mark_profile_connected(const std::string& id) {
    if (id.empty()) return;
    if (std::find(connected_profile_ids.begin(), connected_profile_ids.end(), id) ==
        connected_profile_ids.end()) {
      connected_profile_ids.push_back(id);
    }
    connected_profile_id = id;
  }

  void mark_profile_disconnected(const std::string& id) {
    connected_profile_ids.erase(
        std::remove(connected_profile_ids.begin(), connected_profile_ids.end(), id),
        connected_profile_ids.end());
    if (connected_profile_id == id) {
      connected_profile_id =
          connected_profile_ids.empty() ? std::string{} : connected_profile_ids.back();
    }
  }

  void record_connection_event(const std::string& entry) {
    connection_history.push_back(entry);
    if (connection_history.size() > 32) {
      connection_history.erase(connection_history.begin());
    }
  }
};

struct AppState {
  AppSettings settings;
  HealthStatus health;
  TagStore tags;
  std::shared_ptr<std::mutex> tags_mutex = std::make_shared<std::mutex>();
  std::shared_ptr<std::mutex> settings_mutex = std::make_shared<std::mutex>();
  std::string settings_path;
  std::string launcher_dir;
  std::string tags_path;
  std::string vault_path;
  std::string current_node_id;
  std::string status_banner;
};

}  // namespace cratebridge
