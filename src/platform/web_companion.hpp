#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "core/app_state.hpp"
#include "core/error.hpp"
#include "platform/vault.hpp"

namespace cratebridge {

// Lightweight local HTTP web companion page served directly from CrateBridge
// for configuring mounts and credentials alongside the on-device LVGL UI (D6).
// Never leaks saved passwords or tokens in API responses.
class WebCompanionServer {
 public:
  WebCompanionServer(AppState& state, CredentialVault& vault);
  ~WebCompanionServer();

  Error start(const std::string& bind_host, std::uint16_t port);
  void stop();
  bool is_running() const { return running_.load(); }
  std::uint16_t port() const { return port_; }

  static std::string render_html_page(const AppState& state);
  static std::string build_safe_status_json(const AppState& state,
                                            const CredentialVault& vault);

 private:
  AppState& state_;
  CredentialVault& vault_;
  std::atomic<bool> running_{false};
  std::uint16_t port_ = 0;
  std::thread thread_;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace cratebridge
