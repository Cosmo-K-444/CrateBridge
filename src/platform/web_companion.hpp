#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/app_state.hpp"
#include "core/error.hpp"
#include "local/local_source.hpp"
#include "platform/vault.hpp"

namespace cratebridge {

struct WebApiResponse {
  int status = 200;
  std::string json;
};

struct WebBinaryResponse {
  int status = 200;
  std::string content_type = "application/octet-stream";
  std::string filename;
  std::string disk_path;
  std::uint64_t file_size = 0;
  std::string body;
};

// Callbacks executed from HTTP handler threads.
// Implementations MUST NOT touch LVGL widgets directly; enqueue onto the UI thread.
struct WebCallbacks {
  std::function<void()> on_profiles_changed;
  std::function<void(const std::string& profile_id)> on_connect_profile;
  std::function<void()> on_disconnect_profile;
  std::function<void(const std::string& profile_id)> on_disconnect_profile_id;
  std::function<void()> on_vault_changed;
  std::function<void()> on_tags_changed;
};

// Lightweight local HTTP web companion page served directly from CrateBridge
// for configuring mounts, credentials, tags, and local drive browsing alongside the UI.
// Never leaks saved passwords or tokens in API responses or HTML.
class WebCompanionServer {
 public:
  using PeerTagsFetcher =
      std::function<Result<std::string>(const std::string& host, std::uint16_t port)>;
  using DrivesDiscoverer = std::function<std::vector<LocalDriveInfo>()>;

  WebCompanionServer(AppState& state, CredentialVault& vault);
  ~WebCompanionServer();

  void set_callbacks(WebCallbacks callbacks);
  void set_peer_fetcher(PeerTagsFetcher fetcher);
  void set_drive_discoverer(DrivesDiscoverer discoverer);

  Error start(const std::string& bind_host, std::uint16_t port);
  void stop();
  bool is_running() const { return running_.load(); }
  std::uint16_t port() const { return port_; }
  std::string bind_host() const { return bind_host_; }

  // Dynamically detects the device LAN IPv4 address via getifaddrs() on Linux.
  // Returns "127.0.0.1" when no non-loopback IPv4 is available.
  static std::string detect_lan_ipv4();
  static std::string format_url(bool lan_enabled, std::uint16_t port);

  // Shared exact-duplicate check for both LVGL UI and Web Companion API.
  static bool is_duplicate_profile(const std::vector<SourceProfile>& profiles,
                                   const SourceProfile& candidate,
                                   const std::string& exclude_id = {});

  static std::string html_escape(const std::string& raw);
  static bool is_same_origin_headers(const std::string& host_hdr,
                                     const std::string& origin_hdr,
                                     const std::string& referer_hdr,
                                     const std::string& sec_fetch_site_hdr);

  static std::string render_html_page(const AppState& state);
  static std::string build_safe_status_json(const AppState& state,
                                            const CredentialVault& vault);

  // Thread-safe JSON / drive handlers (directly unit-testable without sockets).
  WebApiResponse handle_create_profile(const std::string& body);
  WebApiResponse handle_update_profile(const std::string& id, const std::string& body);
  WebApiResponse handle_delete_profile(const std::string& id);
  WebApiResponse handle_duplicate_profile(const std::string& id);
  WebApiResponse handle_connect_profile(const std::string& id);
  WebApiResponse handle_disconnect_profile(const std::string& id);
  WebApiResponse handle_vault_unlock(const std::string& body);
  WebApiResponse handle_vault_lock();
  WebApiResponse handle_tags_list();
  WebApiResponse handle_tags_create(const std::string& body);
  WebApiResponse handle_tags_rename(const std::string& body);
  WebApiResponse handle_tags_delete(const std::string& body);
  WebApiResponse handle_tags_export();
  WebApiResponse handle_tags_import(const std::string& body);
  WebApiResponse handle_tags_sync_peer(const std::string& body);
  WebApiResponse handle_list_drives();
  WebApiResponse handle_browse_drive(const std::string& drive_id, const std::string& rel_path);
  WebBinaryResponse handle_download_drive_file(const std::string& drive_id,
                                               const std::string& rel_path);
  WebBinaryResponse handle_download_drive_zip(const std::string& drive_id,
                                              const std::vector<std::string>& rel_paths);
  WebApiResponse handle_upload_drive_file(const std::string& drive_id,
                                          const std::string& rel_dir,
                                          const std::string& filename,
                                          const std::string& data,
                                          bool overwrite = false);
  WebApiResponse handle_move_drive_items(const std::string& body);
  WebApiResponse handle_delete_drive_items(const std::string& body);

 private:
  struct DriveEntry {
    std::string id;
    LocalDriveInfo info;
  };

  std::string copy_tags_path_locked() const;
  std::string resolve_screenshots_dir() const;
  std::vector<DriveEntry> current_drives() const;
  bool find_drive_by_id(const std::string& drive_id, LocalDriveInfo& out_drive) const;

  AppState& state_;
  CredentialVault& vault_;
  WebCallbacks callbacks_;
  PeerTagsFetcher peer_fetcher_;
  DrivesDiscoverer drive_discoverer_;
  mutable std::mutex state_mutex_;
  std::atomic<bool> running_{false};
  std::uint16_t port_ = 0;
  std::string bind_host_ = "127.0.0.1";
  std::thread thread_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace cratebridge
