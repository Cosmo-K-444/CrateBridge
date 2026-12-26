#include "platform/web_companion.hpp"

#include <nlohmann/json.hpp>

#if CRATEBRIDGE_HAVE_HTTPLIB
#include <httplib.h>
#endif

namespace cratebridge {

struct WebCompanionServer::Impl {
#if CRATEBRIDGE_HAVE_HTTPLIB
  httplib::Server server;
#endif
};

WebCompanionServer::WebCompanionServer(AppState& state, CredentialVault& vault)
    : state_(state), vault_(vault), impl_(std::make_unique<Impl>()) {}

WebCompanionServer::~WebCompanionServer() { stop(); }

std::string WebCompanionServer::build_safe_status_json(
    const AppState& state, const CredentialVault& vault) {
  nlohmann::json j;
  j["version"] = state.health.version;
  j["mode"] = (state.health.mode == RunMode::OverlayAddIn) ? "overlay_addin"
                                                           : "standalone_takeover";
  j["vault_unlocked"] = vault.is_unlocked();
  j["vault_dont_ask_again"] = vault.is_dont_ask_again_enabled();
  j["vault_threat_model"] = CredentialVault::kThreatModelNotice;
  j["profiles"] = nlohmann::json::array();
  for (const auto& p : state.settings.profiles) {
    // Strictly non-secret fields only.
    j["profiles"].push_back({
        {"id", p.id},
        {"kind", to_string(p.kind)},
        {"label", p.label},
        {"host", p.host},
        {"port", p.port},
        {"share", p.share},
        {"username", p.username},
        {"guest", p.guest},
    });
  }
  return j.dump(2);
}

std::string WebCompanionServer::render_html_page(const AppState& state) {
  std::string html =
      "<!doctype html><html><head><meta charset='utf-8'>"
      "<title>CrateBridge Mount &amp; Credential Config</title>"
      "<style>body{font-family:sans-serif;background:#14181f;color:#e6edf3;padding:24px;}"
      ".card{background:#1c222c;padding:16px;border-radius:8px;margin-bottom:16px;}"
      ".warn{color:#f0b429;font-size:0.9em;}</style></head><body>"
      "<h1>CrateBridge Companion Config</h1>"
      "<div class='card'><p>Version: " + state.health.version + "</p>"
      "<p class='warn'>" + std::string(CredentialVault::kThreatModelNotice) + "</p>"
      "<p>Core sources: Local storage, SMB2/3 (no SMB1), AFP helper. "
      "Cloud OAuth sources are deferred.</p>"
      "<p>Network permissions: Load &amp; Save (with overwrite). "
      "No rename, move, or delete.</p></div>"
      "<div class='card'><h2>API</h2>"
      "<ul><li>GET /api/status (safe, non-secret labels only)</li>"
      "<li>POST /api/profiles (add mount profile)</li>"
      "<li>POST /api/vault/unlock (unlock with PIN/passphrase)</li></ul></div>"
      "</body></html>";
  return html;
}

Error WebCompanionServer::start(const std::string& bind_host, std::uint16_t port) {
#if !CRATEBRIDGE_HAVE_HTTPLIB
  (void)bind_host;
  (void)port;
  return Error::make(ErrorCode::Unsupported, "Built without cpp-httplib");
#else
  if (running_.load()) return Error::success();

  impl_->server.Get("/", [this](const httplib::Request&, httplib::Response& res) {
    res.set_content(render_html_page(state_), "text/html; charset=utf-8");
  });

  impl_->server.Get("/api/status", [this](const httplib::Request&, httplib::Response& res) {
    res.set_content(build_safe_status_json(state_, vault_), "application/json");
  });

  impl_->server.Post("/api/profiles", [this](const httplib::Request& req, httplib::Response& res) {
    auto j = nlohmann::json::parse(req.body, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
      res.status = 400;
      res.set_content(R"({"ok":false,"error":"invalid json"})", "application/json");
      return;
    }
    SourceProfile p;
    p.id = j.value("id", "profile-" + std::to_string(state_.settings.profiles.size() + 1));
    std::string kind = j.value("kind", std::string("smb"));
    p.kind = (kind == "afp") ? SourceKind::Afp : (kind == "local" ? SourceKind::Local : SourceKind::Smb);
    p.label = j.value("label", std::string{});
    p.host = j.value("host", std::string{});
    p.port = j.value("port", static_cast<std::uint16_t>(0));
    p.share = j.value("share", std::string{});
    p.username = j.value("username", std::string{});
    p.guest = j.value("guest", false);
    if (j.contains("password") && j["password"].is_string() && vault_.is_unlocked()) {
      p.secret_vault_key = "cred:" + p.id;
      vault_.set_secret(p.secret_vault_key, j["password"].get<std::string>());
    }
    state_.settings.profiles.push_back(std::move(p));
    res.set_content(R"({"ok":true})", "application/json");
  });

  impl_->server.Post("/api/vault/unlock", [this](const httplib::Request& req, httplib::Response& res) {
    auto j = nlohmann::json::parse(req.body, nullptr, false);
    if (j.is_discarded() || !j.contains("passphrase") || !j["passphrase"].is_string()) {
      res.status = 400;
      res.set_content(R"({"ok":false,"error":"passphrase required"})", "application/json");
      return;
    }
    Error e = vault_.create_or_unlock(j["passphrase"].get<std::string>());
    if (!e.ok()) {
      res.status = 401;
      res.set_content(nlohmann::json{{"ok", false}, {"error", e.message}}.dump(), "application/json");
      return;
    }
    res.set_content(R"({"ok":true})", "application/json");
  });

  int bound = (port == 0) ? impl_->server.bind_to_any_port(bind_host.c_str())
                          : (impl_->server.bind_to_port(bind_host.c_str(), port) ? port : -1);
  if (bound <= 0) {
    return Error::make(ErrorCode::IoError, "Failed to bind web companion server");
  }
  port_ = static_cast<std::uint16_t>(bound);
  running_.store(true);
  thread_ = std::thread([this] {
    impl_->server.listen_after_bind();
    running_.store(false);
  });
  return Error::success();
#endif
}

void WebCompanionServer::stop() {
#if CRATEBRIDGE_HAVE_HTTPLIB
  if (running_.load()) {
    impl_->server.stop();
  }
#endif
  if (thread_.joinable()) {
    thread_.join();
  }
  running_.store(false);
}

}  // namespace cratebridge
