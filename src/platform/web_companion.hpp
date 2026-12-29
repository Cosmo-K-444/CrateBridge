#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "core/app_state.hpp"
#include "core/error.hpp"
#include "platform/vault.hpp"

namespace cratebridge {

struct WebApiResponse {
  int status = 200;
  std::string json;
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
// for configuring mounts and credentials alongside the on-device LVGL UI (D6).
// Never leaks saved passwords or tokens in API responses or HTML.
class WebCompanionServer {
 public:
  WebCompanionServer(AppState& state, CredentialVault& vault);
  ~WebCompanionServer();

  void set_callbacks(WebCallbacks callbacks);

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

  static std::string render_html_page(const AppState& state);
  static std::string build_safe_status_json(const AppState& state,
                                            const CredentialVault& vault);

  // Thread-safe JSON route handlers (also directly unit-testable without sockets).
  WebApiResponse handle_create_profile(const std::string& body);
  WebApiResponse handle_update_profile(const std::string& id, const std::string& body);
  WebApiResponse handle_delete_profile(const std::string& id);
  WebApiResponse handle_duplicate_profile(const std::string& id);
  WebApiResponse handle_connect_profile(const std::string& id);
  WebApiResponse handle_disconnect_profile(const std::string& id);
  WebApiResponse handle_vault_unlock(const std::string& body);
  WebApiResponse handle_vault_lock();
  WebApiResponse handle_tags_export();
  WebApiResponse handle_tags_import(const std::string& body);

 private:
  AppState& state_;
  CredentialVault& vault_;
  WebCallbacks callbacks_;
  mutable std::mutex state_mutex_;
  std::atomic<bool> running_{false};
  std::uint16_t port_ = 0;
  std::string bind_host_ = "127.0.0.1";
  std::thread thread_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace cratebridge
