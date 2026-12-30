#include "platform/web_companion.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include "core/file_atomic.hpp"
#include "core/path_safety.hpp"

#if defined(__linux__) || defined(__unix__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <unistd.h>
#else
#include <process.h>
#endif

#if CRATEBRIDGE_HAVE_HTTPLIB
#include <httplib.h>
#endif

namespace cratebridge {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxWebUploadBytes = 64ull * 1024ull * 1024ull;

// Embedded 500x42 RGBA PNG rendered from src/ui/wingman_display_44.c ("CRATEBRIDGE" in #E11D48).
inline constexpr const char* kLogoPngBase64 =
    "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";

std::string trim_copy(const std::string& s) {
  std::size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  std::size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string to_lower_copy(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string normalize_subpath(std::string s) {
  std::replace(s.begin(), s.end(), '\\', '/');
  while (!s.empty() && s.front() == '/') s.erase(s.begin());
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s;
}

std::string extract_url_authority(const std::string& raw_url, bool* out_is_https = nullptr) {
  std::string s = to_lower_copy(trim_copy(raw_url));
  if (out_is_https) *out_is_https = false;
  if (s.rfind("https://", 0) == 0) {
    s = s.substr(8);
    if (out_is_https) *out_is_https = true;
  } else if (s.rfind("http://", 0) == 0) {
    s = s.substr(7);
  } else {
    return {};
  }
  auto cut = s.find_first_of("/?#");
  if (cut != std::string::npos) s.resize(cut);
  if (s.empty() || s.find('@') != std::string::npos) return {};
  return s;
}

std::string normalize_host_port(std::string auth, bool default_https) {
  auth = to_lower_copy(trim_copy(auth));
  if (auth.empty()) return {};
  const std::string suffix = default_https ? ":443" : ":80";
  if (auth.size() > suffix.size() &&
      auth.compare(auth.size() - suffix.size(), suffix.size(), suffix) == 0) {
    auth.resize(auth.size() - suffix.size());
  }
  return auth;
}

std::uint16_t effective_port(std::uint16_t port) {
  return (port == 0) ? 445 : port;
}

bool is_valid_peer_host(const std::string& host) {
  if (host.empty() || host.size() > 253) return false;
  if (host.find("..") != std::string::npos) return false;
  for (unsigned char ch : host) {
    if (std::isalnum(ch) || ch == '.' || ch == '-' || ch == ':' || ch == '_') {
      continue;
    }
    return false;
  }
  return true;
}

bool is_reserved_windows_name(const std::string& name) {
  std::string base = name;
  auto dot = base.find('.');
  if (dot != std::string::npos) base.resize(dot);
  base = to_lower_copy(base);
  if (base == "con" || base == "prn" || base == "aux" || base == "nul") return true;
  if (base.size() == 4 &&
      (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) &&
      base[3] >= '1' && base[3] <= '9') {
    return true;
  }
  return false;
}

Result<std::string> validate_upload_filename(const std::string& raw) {
  std::string s = trim_copy(raw);
  if (s.empty() || s.front() == '.' || s.size() > 240) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Invalid upload filename"));
  }
  for (unsigned char ch : s) {
    if (ch < 0x20 || ch == 0x7F || ch == ':' || ch == '*' || ch == '?' ||
        ch == '"' || ch == '<' || ch == '>' || ch == '|') {
      return Result<std::string>::failure(
          Error::make(ErrorCode::InvalidPath, "Filename contains invalid character"));
    }
  }
  auto base = validate_single_filename(s);
  if (!base.ok()) return base;
  if (is_reserved_windows_name(base.value)) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Reserved filename is not allowed"));
  }
  return base;
}

bool is_protected_drive_path(const std::string& norm_rel) {
  if (norm_rel.empty()) return false;
  std::size_t pos = 0;
  std::size_t seg_idx = 0;
  while (pos <= norm_rel.size()) {
    auto slash = norm_rel.find('/', pos);
    std::string seg = (slash == std::string::npos)
                          ? norm_rel.substr(pos)
                          : norm_rel.substr(pos, slash - pos);
    std::string low = to_lower_copy(seg);
    if (low == "trash" || low == ".trash") return true;
    if (seg_idx == 0 &&
        (low == "system" || low == "system volume information" ||
         low == "lost+found" || low == "$recycle.bin")) {
      return true;
    }
    if (slash == std::string::npos) break;
    pos = slash + 1;
    ++seg_idx;
  }
  return false;
}

std::string sanitize_download_header_name(const std::string& name) {
  std::string out;
  out.reserve(name.size());
  for (unsigned char ch : name) {
    if (ch < 0x20 || ch >= 0x7F || ch == '"' || ch == '\\' || ch == ';' || ch == '/') {
      out.push_back('_');
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
  return out.empty() ? std::string("download.bin") : out;
}

std::string fnv1a_drive_id(const LocalDriveInfo& d) {
  if (d.mount_path == "/storage" || d.volume_id == "user") {
    return "user";
  }
  std::uint64_t h = 14695981039346656037ULL;
  for (unsigned char ch : d.mount_path) {
    h ^= static_cast<std::uint64_t>(ch);
    h *= 1099511628211ULL;
  }
  char buf[24];
  std::snprintf(buf, sizeof(buf), "drv_%012llx",
                static_cast<unsigned long long>(h & 0xFFFFFFFFFFFFULL));
  return std::string(buf);
}

std::string make_unique_drive_id(const LocalDriveInfo& d, std::vector<std::string>& seen) {
  std::string base = fnv1a_drive_id(d);
  std::string candidate = base;
  std::size_t suffix = 2;
  while (std::find(seen.begin(), seen.end(), candidate) != seen.end()) {
    candidate = base + "_" + std::to_string(suffix++);
  }
  seen.push_back(candidate);
  return candidate;
}

std::uint64_t monotonic_stamp() {
  return static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
}

#if defined(__linux__) || defined(__unix__)
bool is_rfc1918(const std::string& ip) {
  if (ip.rfind("192.168.", 0) == 0) return true;
  if (ip.rfind("10.", 0) == 0) return true;
  if (ip.rfind("172.", 0) == 0) {
    auto dot = ip.find('.', 4);
    if (dot != std::string::npos) {
      int second = std::atoi(ip.substr(4, dot - 4).c_str());
      if (second >= 16 && second <= 31) return true;
    }
  }
  return false;
}
#endif

std::string generate_unique_id(const std::vector<SourceProfile>& profiles,
                               SourceKind kind) {
  std::size_t n = profiles.size() + 1;
  for (;;) {
    std::string candidate = to_string(kind) + "-" + std::to_string(n);
    bool exists = std::any_of(profiles.begin(), profiles.end(),
                              [&](const SourceProfile& p) { return p.id == candidate; });
    if (!exists) return candidate;
    ++n;
  }
}

SourceKind parse_kind(const std::string& kind) {
  std::string k = to_lower_copy(kind);
  if (k == "afp") return SourceKind::Afp;
  if (k == "local") return SourceKind::Local;
  return SourceKind::Smb;
}

}  // namespace

struct WebCompanionServer::Impl {
#if CRATEBRIDGE_HAVE_HTTPLIB
  httplib::Server server;
#endif
};

WebCompanionServer::WebCompanionServer(AppState& state, CredentialVault& vault)
    : state_(state), vault_(vault), impl_(std::make_unique<Impl>()) {}

WebCompanionServer::~WebCompanionServer() { stop(); }

void WebCompanionServer::set_callbacks(WebCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(state_mutex_);
  callbacks_ = std::move(callbacks);
}

void WebCompanionServer::set_peer_fetcher(PeerTagsFetcher fetcher) {
  std::lock_guard<std::mutex> lock(state_mutex_);
  peer_fetcher_ = std::move(fetcher);
}

void WebCompanionServer::set_drive_discoverer(DrivesDiscoverer discoverer) {
  std::lock_guard<std::mutex> lock(state_mutex_);
  drive_discoverer_ = std::move(discoverer);
}

std::string WebCompanionServer::copy_tags_path_locked() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return state_.tags_path;
}

std::vector<WebCompanionServer::DriveEntry> WebCompanionServer::current_drives() const {
  DrivesDiscoverer disc;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    disc = drive_discoverer_;
  }
  std::vector<LocalDriveInfo> raw = disc ? disc() : LocalSource::discover_drives();
  std::vector<DriveEntry> out;
  std::vector<std::string> seen;
  for (const auto& d : raw) {
    if (!d.present) continue;
    DriveEntry e;
    e.id = make_unique_drive_id(d, seen);
    e.info = d;
    out.push_back(std::move(e));
  }
  return out;
}

bool WebCompanionServer::find_drive_by_id(const std::string& drive_id,
                                          LocalDriveInfo& out_drive) const {
  if (drive_id.empty()) return false;
  for (const auto& d : current_drives()) {
    if (d.id == drive_id) {
      out_drive = d.info;
      return true;
    }
  }
  return false;
}

std::string WebCompanionServer::html_escape(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (char c : raw) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out.push_back(c); break;
    }
  }
  return out;
}

bool WebCompanionServer::is_same_origin_headers(const std::string& host_hdr,
                                                 const std::string& origin_hdr,
                                                 const std::string& referer_hdr,
                                                 const std::string& sec_fetch_site_hdr) {
  const std::string origin_trim = trim_copy(origin_hdr);
  const std::string host_norm = normalize_host_port(host_hdr, false);
  const std::string host_norm_tls = normalize_host_port(host_hdr, true);

  if (!origin_trim.empty()) {
    if (to_lower_copy(origin_trim) == "null") return false;
    bool is_https = false;
    std::string auth = extract_url_authority(origin_trim, &is_https);
    if (auth.empty() || host_norm.empty()) return false;
    const std::string norm_auth = normalize_host_port(auth, is_https);
    return norm_auth == (is_https ? host_norm_tls : host_norm);
  }

  const std::string sfs = to_lower_copy(trim_copy(sec_fetch_site_hdr));
  if (sfs == "cross-site") return false;

  const std::string ref_trim = trim_copy(referer_hdr);
  if (!ref_trim.empty()) {
    bool is_https = false;
    std::string auth = extract_url_authority(ref_trim, &is_https);
    if (auth.empty() || host_norm.empty()) return false;
    const std::string norm_auth = normalize_host_port(auth, is_https);
    return norm_auth == (is_https ? host_norm_tls : host_norm);
  }
  return true;
}

std::string WebCompanionServer::detect_lan_ipv4() {
#if defined(__linux__) || defined(__unix__)
  struct ifaddrs* ifaddr = nullptr;
  if (::getifaddrs(&ifaddr) != 0 || !ifaddr) {
    return "127.0.0.1";
  }
  std::string preferred;
  std::string fallback;
  for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr) continue;
    if (ifa->ifa_addr->sa_family != AF_INET) continue;
    if ((ifa->ifa_flags & IFF_UP) == 0) continue;
    if ((ifa->ifa_flags & IFF_LOOPBACK) != 0) continue;

    char buf[INET_ADDRSTRLEN]{};
    auto* sa = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
    if (!::inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) continue;
    std::string ip(buf);
    if (ip.empty() || ip.rfind("127.", 0) == 0 || ip.rfind("169.254.", 0) == 0) {
      continue;
    }
    if (is_rfc1918(ip)) {
      preferred = ip;
      break;
    }
    if (fallback.empty()) fallback = ip;
  }
  ::freeifaddrs(ifaddr);
  if (!preferred.empty()) return preferred;
  if (!fallback.empty()) return fallback;
#endif
  return "127.0.0.1";
}

std::string WebCompanionServer::format_url(bool lan_enabled, std::uint16_t port) {
  std::string host = lan_enabled ? detect_lan_ipv4() : "127.0.0.1";
  return "http://" + host + ":" + std::to_string(port);
}

bool WebCompanionServer::is_duplicate_profile(const std::vector<SourceProfile>& profiles,
                                              const SourceProfile& candidate,
                                              const std::string& exclude_id) {
  const std::string cand_host = to_lower_copy(candidate.host);
  const std::uint16_t cand_port = effective_port(candidate.port);
  const std::string cand_sub = normalize_subpath(candidate.subpath);
  const std::string cand_user = candidate.guest ? std::string{} : candidate.username;
  for (const auto& p : profiles) {
    if (!exclude_id.empty() && p.id == exclude_id) continue;
    if (p.kind == candidate.kind &&
        to_lower_copy(p.host) == cand_host &&
        effective_port(p.port) == cand_port &&
        p.share == candidate.share &&
        normalize_subpath(p.subpath) == cand_sub &&
        p.guest == candidate.guest &&
        (p.guest ? std::string{} : p.username) == cand_user) {
      return true;
    }
  }
  return false;
}

std::string WebCompanionServer::build_safe_status_json(
    const AppState& state, const CredentialVault& vault) {
  nlohmann::json j;
  j["version"] = state.health.version;
  j["mode"] = (state.health.mode == RunMode::OverlayAddIn) ? "overlay_addin"
                                                           : "standalone_takeover";
  j["lan_ip"] = detect_lan_ipv4();
  j["connected_profile_id"] = state.health.connected_profile_id;
  j["connected_profile_ids"] = state.health.connected_profile_ids;
  j["vault_unlocked"] = vault.is_unlocked();
  j["vault_dont_ask_again"] = vault.is_dont_ask_again_enabled();
  j["vault_threat_model"] = CredentialVault::kThreatModelNotice;
  j["connection_history"] = state.health.connection_history;
  j["profiles"] = nlohmann::json::array();
  for (const auto& p : state.settings.profiles) {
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
        {"connected", state.health.is_profile_connected(p.id)},
    });
  }
  return j.dump(2);
}

std::string WebCompanionServer::render_html_page(const AppState& state) {
  std::string html = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>CrateBridge</title>
<style>
  :root{
    --bg:#000000;--panel:#0c0c0d;--bar:#131316;--side:#101012;--card:#181818;--card-hi:#1d1d20;
    --btn-hi:#1e1e21;--pressed:#262629;--border:#2a2e35;--text:#f8fafc;
    --muted:#94a3b8;--accent:#e11d48;--accent-hi:#f02753;--sel-bg:#240912;
    --danger:#991b1b;--danger-hi:#a91f1f;--warn:#f59e0b;
  }
  *{box-sizing:border-box}
  body{font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text);margin:0;line-height:1.4}
  .topbar{background:linear-gradient(180deg,var(--bar),var(--panel));border-bottom:1px solid var(--border);height:64px;padding:0 16px;display:flex;align-items:center;justify-content:space-between;gap:12px}
  .brand{display:flex;align-items:center;gap:12px;min-width:0}
  .brand-logo{height:34px;width:auto;max-width:100%;display:block}
  .ver-pill{background:var(--card);border:1px solid var(--border);color:var(--muted);border-radius:3px;font-size:0.75rem;padding:2px 7px;font-weight:600;white-space:nowrap}
  .app-shell{display:grid;grid-template-columns:224px 1fr;min-height:calc(100vh - 64px)}
  .sidebar{background:linear-gradient(180deg,var(--side),var(--panel));border-right:1px solid var(--border);padding:12px;display:flex;flex-direction:column;gap:8px}
  .side-div{height:1px;background:var(--border);margin:4px 0}
  #driveNavList{display:flex;flex-direction:column;gap:8px}
  .side-btn{width:100%;display:flex;align-items:center;justify-content:space-between;gap:8px;background:linear-gradient(180deg,var(--btn-hi),var(--card));color:var(--text);border:1px solid var(--border);border-radius:5px;padding:11px 12px;font-size:0.94rem;font-weight:600;cursor:pointer;text-align:left}
  .side-btn.active{background:linear-gradient(90deg,var(--sel-bg),#17080e);border:2px solid var(--accent);color:var(--accent)}
  .side-drv-lbl{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
  .main-pane{padding:14px 16px 24px;min-width:0}
  .panel-hidden{display:none}
  .grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
  .two{display:grid;grid-template-columns:1fr 1fr;gap:8px}
  .three{display:grid;grid-template-columns:2fr 1fr;gap:8px}
  @media(max-width:780px){
    .app-shell{grid-template-columns:1fr;min-height:auto}
    .sidebar{border-right:none;border-bottom:1px solid var(--border);flex-direction:row;flex-wrap:wrap;gap:6px;padding:10px 12px}
    .side-div{display:none}
    #driveNavList{display:contents}
    .side-btn{width:auto;flex:1 1 auto;padding:8px 12px;font-size:0.86rem}
    .grid,.two,.three{grid-template-columns:1fr}
  }
  .card{background:var(--panel);border:1px solid var(--border);border-radius:5px;padding:16px;margin-bottom:12px}
  h2{margin:0 0 12px;font-size:0.95rem;letter-spacing:0.05em;text-transform:uppercase;color:var(--text)}
  label{display:block;color:var(--muted);font-size:0.8rem;margin:8px 0 3px}
  input,select{width:100%;padding:9px 10px;background:var(--card);color:var(--text);border:1px solid var(--border);border-radius:3px;font-size:0.95rem}
  input:focus,select:focus{outline:none;border-color:var(--accent)}
  input:disabled{opacity:0.45}
  .row{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-top:10px}
  .chk{display:flex;align-items:center;gap:8px;margin-top:10px;color:var(--text);font-size:0.9rem}
  .chk input{width:auto}
  button{background:linear-gradient(180deg,var(--btn-hi),var(--card));color:var(--text);border:1px solid var(--border);border-radius:5px;padding:8px 13px;cursor:pointer;font-size:0.88rem;font-weight:500}
  button:active{background:var(--pressed);border-color:var(--accent)}
  button.primary{background:linear-gradient(180deg,var(--accent-hi),var(--accent));color:#f8fafc;font-weight:600;border-color:#fb486e}
  button.danger{background:linear-gradient(180deg,var(--danger-hi),var(--danger));color:#f8fafc;border-color:#b91c1c}
  button:disabled{opacity:0.4;cursor:not-allowed}
  .item-card{background:var(--card);border:1px solid var(--border);border-radius:5px;padding:10px 12px;margin-bottom:8px}
  .item-card.selected{background:var(--sel-bg);border-color:var(--accent)}
  .item-top{display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap}
  .item-meta{color:var(--muted);font-size:0.84rem;margin-top:3px;word-break:break-word}
  .badge{display:inline-block;background:var(--accent);color:#f8fafc;font-size:0.72rem;font-weight:700;padding:2px 7px;border-radius:999px;margin-left:6px}
  .badge-muted{background:var(--card-hi);border:1px solid var(--border);color:var(--muted)}
  .msg{font-size:0.88rem;min-height:1.2em;margin-top:8px;color:var(--accent)}
  .msg.err{color:#fb7185}
  .msg.warn{color:var(--warn)}
  .kv{display:grid;grid-template-columns:160px 1fr;gap:6px 12px;font-size:0.9rem}
  .kv .k{color:var(--muted)}
  .hist{max-height:200px;overflow-y:auto;font-family:ui-monospace,Consolas,monospace;font-size:0.8rem;color:var(--muted);background:var(--card);border:1px solid var(--border);border-radius:3px;padding:8px 10px}
  .hist div{padding:2px 0;border-bottom:1px solid #1f2228}
  .hist div:last-child{border-bottom:none}
  .tag-row{display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap;background:var(--card);border:1px solid var(--border);border-radius:5px;padding:8px 12px;margin-bottom:6px}
  .tag-name{font-weight:600;color:var(--text)}
  .browse-bar{display:flex;align-items:center;justify-content:space-between;gap:8px;flex-wrap:wrap;margin-bottom:10px}
  .crumbs{display:flex;align-items:center;flex-wrap:wrap;gap:4px;background:var(--card);border:1px solid var(--border);border-radius:3px;padding:5px 8px;flex:1;min-width:180px}
  .crumb-btn{background:transparent;border:1px solid transparent;border-radius:3px;padding:4px 8px;font-size:0.86rem;font-family:ui-monospace,Consolas,monospace;color:var(--text)}
  .crumb-btn:hover{border-color:var(--border);background:var(--btn-hi)}
  .crumb-btn.drop-hover{border-color:var(--accent);background:var(--sel-bg);color:var(--accent)}
  .crumb-sep{color:var(--muted);font-size:0.82rem;user-select:none}
  .dropzone{border:1px dashed var(--border);border-radius:5px;background:var(--card);color:var(--muted);padding:12px 14px;text-align:center;font-weight:600;font-size:0.88rem;margin-bottom:10px;transition:border-color 0.12s,background 0.12s}
  .dropzone.active{border-color:var(--accent);background:var(--sel-bg);color:var(--text)}
  .up-queue{display:flex;flex-direction:column;gap:6px;margin-bottom:10px}
  .up-row{background:var(--card);border:1px solid var(--border);border-radius:4px;padding:7px 10px;display:flex;align-items:center;gap:10px;flex-wrap:wrap}
  .up-name{font-size:0.86rem;font-weight:600;flex:1;min-width:140px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
  .up-bar{width:140px;height:6px;background:var(--border);border-radius:3px;overflow:hidden}
  .up-fill{height:100%;background:var(--accent);width:0%}
  .up-st{font-size:0.8rem;color:var(--muted);min-width:72px;text-align:right}
  .tbl-wrap{overflow-x:auto;border:1px solid var(--border);border-radius:5px;background:var(--card)}
  table.browse-tbl{width:100%;border-collapse:collapse;font-size:0.88rem}
  table.browse-tbl th{background:var(--bar);color:var(--muted);font-size:0.76rem;text-transform:uppercase;letter-spacing:0.04em;text-align:left;padding:8px 10px;border-bottom:1px solid var(--border);white-space:nowrap}
  table.browse-tbl td{padding:8px 10px;border-bottom:1px solid #1f2228;vertical-align:middle}
  table.browse-tbl tbody tr{cursor:pointer}
  table.browse-tbl tbody tr:hover{background:var(--card-hi)}
  table.browse-tbl tbody tr.selected{background:var(--sel-bg)}
  table.browse-tbl tbody tr.selected td:first-child{box-shadow:inset 3px 0 0 var(--accent)}
  table.browse-tbl tbody tr.drop-hover{background:var(--sel-bg);outline:2px solid var(--accent)}
  table.browse-tbl tr:last-child td{border-bottom:none}
  .entry-tag{display:inline-block;font-size:0.72rem;font-weight:700;padding:2px 6px;border-radius:3px;background:var(--panel);border:1px solid var(--border);color:var(--muted)}
  .entry-tag.dir{color:var(--accent);border-color:var(--accent)}
  .entry-name{font-weight:500;word-break:break-word}
  .entry-mono{color:var(--muted);font-size:0.82rem;white-space:nowrap}
  .modal-back{position:fixed;inset:0;background:rgba(0,0,0,0.72);display:none;align-items:center;justify-content:center;padding:16px;z-index:40}
  .modal-back.open{display:flex}
  .modal-card{width:100%;max-width:440px;margin-bottom:0}
</style>
</head>
<body>
<header class="topbar">
  <div class="brand">
    <img class="brand-logo" alt="CRATEBRIDGE" width="500" height="42" src="data:image/png;base64,)HTML";
  html += kLogoPngBase64;
  html += R"HTML(">
    <span id="hdrVer" class="ver-pill">v)HTML";
  html += html_escape(state.health.version);
  html += R"HTML(</span>
  </div>
</header>

<div class="app-shell">
  <aside class="sidebar" id="sidebarNav">
    <div id="driveNavList"></div>
    <div class="side-div"></div>
    <button type="button" class="side-btn active" data-tab="mounts">Mounts</button>
    <button type="button" class="side-btn" data-tab="tags">Tags</button>
    <button type="button" class="side-btn" data-tab="system">System</button>
  </aside>

  <main class="main-pane">
    <section id="tabMounts">
      <div class="grid">
        <div class="card">
          <h2 id="formTitle">Add Mount Profile</h2>
          <input id="editId" type="hidden" value="">
          <label for="kind">Protocol</label>
          <select id="kind">
            <option value="smb">SMB2/3</option>
          </select>
          <label for="labelInput">Label</label>
          <input id="labelInput" type="text" placeholder="StudioNAS">
          <label class="chk"><input id="guest" type="checkbox"> Guest</label>
          <div class="three">
            <div>
              <label for="host">Host / IP</label>
              <input id="host" type="text" placeholder="NAS IP / hostname">
            </div>
            <div>
              <label for="portInput">Port</label>
              <input id="portInput" type="number" min="0" max="65535" placeholder="445">
            </div>
          </div>
          <div class="two">
            <div>
              <label for="share">Share / Volume</label>
              <input id="share" type="text" placeholder="Samples">
            </div>
            <div>
              <label for="subpath">Folder / Subpath</label>
              <input id="subpath" type="text" placeholder="optional">
            </div>
          </div>
          <label for="username">Username</label>
          <input id="username" type="text" placeholder="username">
          <label for="password">Password</label>
          <div class="row" style="margin-top:0;flex-wrap:nowrap">
            <input id="password" type="password" placeholder="blank keeps saved" style="flex:1">
            <button type="button" id="passwordEye" data-pw="password">Show</button>
          </div>
          <div class="row">
            <button type="button" id="saveProfileBtn" class="primary">Save Profile</button>
            <button type="button" id="cancelEditBtn" style="display:none">Cancel Edit</button>
          </div>
          <div id="formMsg" class="msg"></div>
        </div>

        <div>
          <div class="card">
            <h2>Saved Mounts</h2>
            <div id="mountList" class="item-meta">Loading...</div>
            <div id="listMsg" class="msg"></div>
          </div>
          <div class="card">
            <h2>Connection History</h2>
            <div id="connHistory" class="hist"></div>
          </div>
        </div>
      </div>
    </section>

    <section id="tabTags" class="panel-hidden">
      <div class="grid">
        <div class="card">
          <h2>Tags</h2>
          <div class="row" style="margin-top:0">
            <input id="newTagInput" type="text" placeholder="New tag name" style="flex:1;min-width:160px">
            <button type="button" id="createTagBtn" class="primary">+ New</button>
          </div>
          <div id="tagsList" style="margin-top:12px"></div>
          <div id="tagsCrudMsg" class="msg"></div>
        </div>

        <div>
          <div class="card">
            <h2>Tags JSON</h2>
            <div class="row" style="margin-top:0">
              <button type="button" id="exportTagsBtn" class="primary">Export JSON</button>
            </div>
            <div class="row">
              <input id="tagsFile" type="file" accept=".json,application/json" style="flex:1;min-width:180px">
              <button type="button" id="importTagsBtn">Import &amp; Merge</button>
            </div>
            <div id="tagsMsg" class="msg"></div>
          </div>

          <div class="card">
            <h2>Sync from MPC</h2>
            <div class="row" style="margin-top:0">
              <input id="peerIpInput" type="text" placeholder="Peer MPC IP / hostname" style="flex:1;min-width:160px">
              <button type="button" id="syncPeerBtn" class="primary">Sync</button>
            </div>
            <div id="peerMsg" class="msg"></div>
          </div>
        </div>
      </div>
    </section>

    <section id="tabSystem" class="panel-hidden">
      <div class="grid">
        <div class="card">
          <h2>Encrypted Credential Vault</h2>
          <div id="vaultState" class="item-meta">Loading...</div>
          <div class="row">
            <input id="vaultPin" type="password" placeholder="PIN / passphrase" style="flex:1;min-width:180px">
            <button type="button" id="vaultPinEye" data-pw="vaultPin">Show</button>
            <button type="button" id="unlockVaultBtn" class="primary">Unlock</button>
            <button type="button" id="lockVaultBtn">Lock</button>
          </div>
          <div id="vaultMsg" class="msg"></div>
        </div>

        <div class="card">
          <h2>Device Status</h2>
          <div class="kv">
            <div class="k">Version</div><div id="sysVersion">-</div>
            <div class="k">Mode</div><div id="sysMode">-</div>
            <div class="k">LAN IP</div><div id="sysLanIp">-</div>
            <div class="k">Don't Ask Again</div><div id="sysDontAsk">-</div>
          </div>
        </div>
      </div>
    </section>

    <section id="tabBrowse" class="panel-hidden">
      <div class="card">
        <div class="browse-bar">
          <div style="display:flex;align-items:center;gap:8px;flex-wrap:wrap">
            <h2 id="browseDriveTitle" style="margin:0">Drive</h2>
            <span id="browseRoBadge" class="badge badge-muted"></span>
            <span id="browseSpaceBadge" class="badge badge-muted"></span>
          </div>
          <div class="row" style="margin-top:0">
            <button type="button" id="browseUpBtn">Up</button>
            <button type="button" id="browseRefreshBtn">Refresh</button>
            <button type="button" id="browseDownloadSelBtn" disabled>Download</button>
            <button type="button" id="browseMoveSelBtn" disabled>Move to...</button>
            <input id="browseUploadFiles" type="file" multiple style="display:none">
            <button type="button" id="browseUploadBtn" class="primary">Upload...</button>
          </div>
        </div>
        <div class="browse-bar">
          <div id="browseBreadcrumbs" class="crumbs"></div>
        </div>
        <div id="browseDropzone" class="dropzone">Drop files here</div>
        <div id="browseUploadQueue" class="up-queue" style="display:none"></div>
        <div id="browseMsg" class="msg"></div>
        <div class="tbl-wrap">
          <table class="browse-tbl">
            <thead>
              <tr>
                <th style="width:34px"><input id="browseSelAll" type="checkbox"></th>
                <th>Name</th>
                <th style="width:74px">Kind</th>
                <th style="width:92px">Size</th>
                <th style="width:136px">Modified</th>
                <th style="width:110px">Action</th>
              </tr>
            </thead>
            <tbody id="browseList"></tbody>
          </table>
        </div>
      </div>
    </section>
  </main>
</div>

<div id="moveModal" class="modal-back">
  <div class="card modal-card">
    <h2>Move Items</h2>
    <div id="moveModalSummary" class="item-meta" style="color:var(--text);font-size:0.92rem"></div>
    <div id="moveDestWrap" style="margin-top:8px">
      <label for="moveDestSelect">Destination</label>
      <select id="moveDestSelect"></select>
    </div>
    <label class="chk"><input id="moveOverwrite" type="checkbox"> Overwrite existing</label>
    <div id="moveModalMsg" class="msg err"></div>
    <div class="row" style="justify-content:flex-end">
      <button type="button" id="moveCancelBtn">Cancel</button>
      <button type="button" id="moveConfirmBtn" class="primary">Move</button>
    </div>
  </div>
</div>

<script>
let currentProfiles = [];
let currentTags = [];
let currentDrives = [];
let browseEntries = [];
let selectedBrowseIds = new Set();
let uploadJobs = [];
let nextUploadJobId = 1;
let dragMovePaths = [];
let pendingMoveSources = [];
let pendingMoveDest = '';
let pendingMoveChooseDest = false;
let activeTab = 'mounts';
let activeDriveId = '';
let activeDrivePath = '';
let pendingDeleteMountId = '';
let pendingDeleteTagKey = '';
let pendingRenameTagKey = '';

function esc(s){
  return String(s === undefined || s === null ? '' : s).replace(/[&<>"']/g, function(c){
    return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c];
  });
}
function setMsg(id, txt, cls){
  const el = document.getElementById(id);
  if(!el) return;
  el.textContent = txt || '';
  el.className = cls ? ('msg ' + cls) : 'msg';
}
function fmtBytes(n){
  const v = Number(n || 0);
  if(v >= 1024*1024*1024) return (v / (1024*1024*1024)).toFixed(1) + ' GB';
  if(v >= 1024*1024) return (v / (1024*1024)).toFixed(1) + ' MB';
  if(v >= 1024) return Math.round(v / 1024) + ' KB';
  return v + ' B';
}
function updateSidebarActive(){
  document.querySelectorAll('#sidebarNav button[data-tab]').forEach(function(btn){
    const isAct = (activeTab !== 'browse' && btn.getAttribute('data-tab') === activeTab);
    btn.className = isAct ? 'side-btn active' : 'side-btn';
  });
  document.querySelectorAll('#driveNavList button[data-drive]').forEach(function(btn){
    const isAct = (activeTab === 'browse' && btn.getAttribute('data-drive') === activeDriveId);
    btn.className = isAct ? 'side-btn active' : 'side-btn';
  });
}
function switchTab(name){
  activeTab = name;
  const map = {mounts:'tabMounts', tags:'tabTags', system:'tabSystem', browse:'tabBrowse'};
  Object.keys(map).forEach(function(k){
    document.getElementById(map[k]).className = (k === name) ? '' : 'panel-hidden';
  });
  updateSidebarActive();
}
function syncGuest(){
  const g = document.getElementById('guest').checked;
  document.getElementById('username').disabled = g;
  document.getElementById('password').disabled = g;
  document.getElementById('passwordEye').disabled = g;
}
function togglePw(inputId, btnId){
  const el = document.getElementById(inputId);
  const btn = document.getElementById(btnId);
  const show = (el.type === 'password');
  el.type = show ? 'text' : 'password';
  btn.textContent = show ? 'Hide' : 'Show';
}
function maskPw(inputId, btnId){
  document.getElementById(inputId).type = 'password';
  document.getElementById(btnId).textContent = 'Show';
}
function resetForm(){
  document.getElementById('editId').value = '';
  document.getElementById('formTitle').textContent = 'Add Mount Profile';
  document.getElementById('kind').value = 'smb';
  document.getElementById('labelInput').value = '';
  document.getElementById('guest').checked = false;
  document.getElementById('host').value = '';
  document.getElementById('portInput').value = '';
  document.getElementById('share').value = '';
  document.getElementById('subpath').value = '';
  document.getElementById('username').value = '';
  document.getElementById('password').value = '';
  maskPw('password', 'passwordEye');
  document.getElementById('cancelEditBtn').style.display = 'none';
  syncGuest();
}
function editProfile(id){
  const p = currentProfiles.find(function(x){ return x.id === id; });
  if(!p || p.connected) return;
  document.getElementById('editId').value = p.id;
  document.getElementById('formTitle').textContent = 'Edit Mount (' + p.id + ')';
  document.getElementById('kind').value = p.kind || 'smb';
  document.getElementById('labelInput').value = p.label || '';
  document.getElementById('guest').checked = !!p.guest;
  document.getElementById('host').value = p.host || '';
  document.getElementById('portInput').value = (p.port && Number(p.port) > 0) ? String(p.port) : '';
  document.getElementById('share').value = p.share || '';
  document.getElementById('subpath').value = p.subpath || '';
  document.getElementById('username').value = p.username || '';
  document.getElementById('password').value = '';
  maskPw('password', 'passwordEye');
  document.getElementById('cancelEditBtn').style.display = 'inline-block';
  syncGuest();
  setMsg('formMsg', '', '');
}
async function api(url, opts){
  const res = await fetch(url, Object.assign({headers:{'Content-Type':'application/json'}}, opts || {}));
  const data = await res.json().catch(function(){ return {ok:false, error:'invalid response'}; });
  return {ok:res.ok, status:res.status, data:data};
}
function renderMounts(){
  const box = document.getElementById('mountList');
  if(currentProfiles.length === 0){
    box.innerHTML = '<div class="item-meta">No saved mounts.</div>';
    return;
  }
  const curEdit = document.getElementById('editId').value;
  box.innerHTML = currentProfiles.map(function(p, idx){
    const dis = p.connected ? 'disabled' : '';
    const selCls = (curEdit && curEdit === p.id) ? ' selected' : '';
    const badge = p.connected ? '<span class="badge">Connected</span>' : '';
    const title = p.label ? p.label : (p.host + '/' + p.share);
    const portTxt = (p.port && Number(p.port) > 0) ? (':' + p.port) : '';
    const subTxt = p.subpath ? ('/' + p.subpath) : '';
    const userTxt = p.guest ? 'guest' : (p.username || '');
    const connBtn = p.connected
      ? '<button type="button" data-action="disconnect" data-idx="' + idx + '">Disconnect</button>'
      : '<button type="button" class="primary" data-action="connect" data-idx="' + idx + '">Connect</button>';
    const delControls = (pendingDeleteMountId === p.id)
      ? ('<button type="button" class="danger" data-action="del-yes" data-idx="' + idx + '">Confirm Delete</button>'
         + '<button type="button" data-action="del-no" data-idx="' + idx + '">Cancel</button>')
      : ('<button type="button" class="danger" ' + dis + ' data-action="del-ask" data-idx="' + idx + '">Delete</button>');
    return '<div class="item-card' + selCls + '">'
      + '<div class="item-top"><strong>[' + esc(p.kind) + '] ' + esc(title) + '</strong>' + badge + '</div>'
      + '<div class="item-meta">' + esc(p.host) + esc(portTxt) + '/' + esc(p.share) + esc(subTxt)
      + (userTxt ? (' &middot; ' + esc(userTxt)) : '') + '</div>'
      + '<div class="row" style="margin-top:8px">'
      + connBtn
      + '<button type="button" ' + dis + ' data-action="edit" data-idx="' + idx + '">Edit</button>'
      + '<button type="button" ' + dis + ' data-action="duplicate" data-idx="' + idx + '">Duplicate</button>'
      + delControls
      + '</div></div>';
  }).join('');
}
function renderTags(){
  const box = document.getElementById('tagsList');
  if(!box) return;
  if(currentTags.length === 0){
    box.innerHTML = '<div class="item-meta">No tags yet.</div>';
    return;
  }
  box.innerHTML = currentTags.map(function(t, idx){
    if(pendingRenameTagKey === t.key){
      return '<div class="tag-row">'
        + '<input type="text" id="tagRenameInput" value="' + esc(t.name) + '" style="flex:1;min-width:140px">'
        + '<div class="row" style="margin-top:0">'
        + '<button type="button" class="primary" data-taction="ren-save" data-idx="' + idx + '">Save</button>'
        + '<button type="button" data-taction="ren-cancel" data-idx="' + idx + '">Cancel</button>'
        + '</div></div>';
    }
    const delCtrl = (pendingDeleteTagKey === t.key)
      ? ('<button type="button" class="danger" data-taction="del-yes" data-idx="' + idx + '">Confirm Delete</button>'
         + '<button type="button" data-taction="del-no" data-idx="' + idx + '">Cancel</button>')
      : ('<button type="button" class="danger" data-taction="del-ask" data-idx="' + idx + '">Delete</button>');
    return '<div class="tag-row">'
      + '<div><span class="tag-name">#' + esc(t.name) + '</span>'
      + '<span class="badge badge-muted">' + Number(t.sample_count || 0) + '</span></div>'
      + '<div class="row" style="margin-top:0">'
      + '<button type="button" data-taction="ren-ask" data-idx="' + idx + '">Rename</button>'
      + delCtrl
      + '</div></div>';
  }).join('');
}
function fmtTime(sec){
  const n = Number(sec || 0);
  if(!(n > 0)) return '-';
  const d = new Date(n * 1000);
  if(isNaN(d.getTime())) return '-';
  const p = function(v){ return v < 10 ? ('0' + v) : String(v); };
  return d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate())
    + ' ' + p(d.getHours()) + ':' + p(d.getMinutes());
}
function kindLabel(e){
  if(e.is_dir) return 'DIR';
  const name = String(e.name || '');
  const dot = name.lastIndexOf('.');
  if(dot > 0 && dot + 1 < name.length){
    return name.slice(dot + 1).toUpperCase().slice(0, 6);
  }
  return 'FILE';
}
function isValidMoveTarget(sources, destDir){
  return sources.every(function(src){
    const slash = src.lastIndexOf('/');
    const parent = (slash >= 0) ? src.slice(0, slash) : '';
    if(parent === destDir) return false;
    if(destDir === src || destDir.startsWith(src + '/')) return false;
    return true;
  });
}
function renderDriveSidebar(){
  const box = document.getElementById('driveNavList');
  if(!box) return;
  box.innerHTML = currentDrives.map(function(d){
    const ro = d.read_only ? '<span class="badge badge-muted">RO</span>' : '';
    return '<button type="button" class="side-btn" data-drive="' + esc(d.id) + '">'
      + '<span class="side-drv-lbl">' + esc(d.label) + '</span>' + ro + '</button>';
  }).join('');
  updateSidebarActive();
}
function renderBreadcrumbs(driveLabel){
  const bar = document.getElementById('browseBreadcrumbs');
  if(!bar) return;
  const parts = activeDrivePath ? activeDrivePath.split('/').filter(Boolean) : [];
  let html = '<button type="button" class="crumb-btn" data-crumb="">' + esc(driveLabel || 'Root') + '</button>';
  let acc = '';
  parts.forEach(function(seg){
    acc = acc ? (acc + '/' + seg) : seg;
    html += '<span class="crumb-sep">/</span>'
      + '<button type="button" class="crumb-btn" data-crumb="' + esc(acc) + '">' + esc(seg) + '</button>';
  });
  bar.innerHTML = html;
}
function renderUploadQueue(){
  const box = document.getElementById('browseUploadQueue');
  if(!box) return;
  if(uploadJobs.length === 0){
    box.style.display = 'none';
    box.innerHTML = '';
    return;
  }
  box.style.display = 'flex';
  box.innerHTML = uploadJobs.map(function(u){
    const pct = Math.max(0, Math.min(100, Math.round(u.pct || 0)));
    let stTxt = u.state === 'uploading' ? (pct + '%') : u.state;
    if(u.state === 'error' && u.error) stTxt = u.error;
    let act = '';
    if(u.state === 'queued' || u.state === 'uploading'){
      act = '<button type="button" data-uact="cancel" data-uid="' + u.id + '">Cancel</button>';
    } else if(u.state === 'conflict'){
      act = '<button type="button" class="primary" data-uact="overwrite" data-uid="' + u.id + '">Overwrite</button>'
        + '<button type="button" data-uact="dismiss" data-uid="' + u.id + '">Dismiss</button>';
    } else {
      act = '<button type="button" data-uact="dismiss" data-uid="' + u.id + '">Dismiss</button>';
    }
    return '<div class="up-row">'
      + '<span class="up-name">' + esc(u.name) + '</span>'
      + '<div class="up-bar"><div class="up-fill" style="width:' + pct + '%"></div></div>'
      + '<span class="up-st">' + esc(stTxt) + '</span>'
      + '<div class="row" style="margin-top:0">' + act + '</div>'
      + '</div>';
  }).join('');
}
function updateBrowseToolbar(){
  const drv = currentDrives.find(function(x){ return x.id === activeDriveId; });
  const readOnly = (!drv || !!drv.read_only);
  const selEntries = browseEntries.filter(function(e){ return selectedBrowseIds.has(e.id); });
  const hasFileSel = selEntries.some(function(e){ return !e.is_dir; });
  document.getElementById('browseDownloadSelBtn').disabled = !hasFileSel;
  document.getElementById('browseMoveSelBtn').disabled = readOnly || selEntries.length === 0;
  const selAll = document.getElementById('browseSelAll');
  if(selAll){
    selAll.checked = (browseEntries.length > 0 && selEntries.length === browseEntries.length);
  }
}
function renderBrowse(){
  const drv = currentDrives.find(function(x){ return x.id === activeDriveId; });
  const drvLabel = drv ? drv.label : 'Drive';
  document.getElementById('browseDriveTitle').textContent = drvLabel;
  const roBadge = document.getElementById('browseRoBadge');
  roBadge.textContent = (drv && drv.read_only) ? 'Read-Only' : 'Writable';
  const spBadge = document.getElementById('browseSpaceBadge');
  if(drv && drv.has_space_info){
    spBadge.textContent = fmtBytes(drv.free_bytes) + ' / ' + fmtBytes(drv.total_bytes);
    spBadge.style.display = 'inline-block';
  } else {
    spBadge.style.display = 'none';
  }
  const readOnly = (!drv || !!drv.read_only);
  document.getElementById('browseDropzone').style.display = readOnly ? 'none' : 'block';
  document.getElementById('browseUploadBtn').disabled = readOnly;
  document.getElementById('browseUpBtn').disabled = !activeDrivePath;
  renderBreadcrumbs(drvLabel);
  renderUploadQueue();

  const listBox = document.getElementById('browseList');
  if(browseEntries.length === 0){
    listBox.innerHTML = '<tr><td colspan="6" class="item-meta">Empty folder.</td></tr>';
    updateBrowseToolbar();
    return;
  }
  listBox.innerHTML = browseEntries.map(function(e, idx){
    const tagCls = e.is_dir ? 'entry-tag dir' : 'entry-tag';
    const isSel = selectedBrowseIds.has(e.id);
    const actBtn = e.is_dir
      ? '<button type="button" data-baction="open" data-idx="' + idx + '">Open</button>'
      : '<button type="button" data-baction="download" data-idx="' + idx + '">Download</button>';
    const sz = e.is_dir ? '-' : fmtBytes(e.size);
    return '<tr class="' + (isSel ? 'selected' : '') + '" draggable="' + (readOnly ? 'false' : 'true')
      + '" data-idx="' + idx + '" data-entry-id="' + esc(e.id) + '" data-is-dir="' + (e.is_dir ? '1' : '0') + '">'
      + '<td><input type="checkbox" class="browse-chk" data-idx="' + idx + '"' + (isSel ? ' checked' : '') + '></td>'
      + '<td class="entry-name">' + esc(e.name) + '</td>'
      + '<td><span class="' + tagCls + '">' + esc(kindLabel(e)) + '</span></td>'
      + '<td class="entry-mono">' + esc(sz) + '</td>'
      + '<td class="entry-mono">' + esc(fmtTime(e.modified_unix)) + '</td>'
      + '<td>' + actBtn + '</td>'
      + '</tr>';
  }).join('');
  updateBrowseToolbar();
}
function pumpUploadQueue(){
  const activeCount = uploadJobs.filter(function(j){ return j.state === 'uploading'; }).length;
  if(activeCount >= 2) return;
  const next = uploadJobs.find(function(j){ return j.state === 'queued'; });
  if(!next) return;
  next.state = 'uploading';
  next.pct = 0;
  renderUploadQueue();
  const form = new FormData();
  form.append('file', next.file, next.name);
  const xhr = new XMLHttpRequest();
  next.xhr = xhr;
  const url = '/api/drives/upload?drive=' + encodeURIComponent(next.driveId)
    + '&path=' + encodeURIComponent(next.targetDir)
    + (next.overwrite ? '&overwrite=1' : '');
  xhr.open('POST', url, true);
  xhr.upload.onprogress = function(ev){
    if(ev.lengthComputable && ev.total > 0){
      next.pct = Math.round((ev.loaded / ev.total) * 100);
      renderUploadQueue();
    }
  };
  xhr.onload = function(){
    next.xhr = null;
    if(xhr.status >= 200 && xhr.status < 300){
      next.state = 'done';
      next.pct = 100;
      if(activeTab === 'browse' && activeDriveId === next.driveId && activeDrivePath === next.targetDir){
        openDriveFolder(activeDriveId, activeDrivePath);
      }
    } else if(xhr.status === 409){
      next.state = 'conflict';
      next.error = 'exists';
    } else {
      let msg = 'failed';
      try { msg = JSON.parse(xhr.responseText).error || msg; } catch(e){}
      next.state = 'error';
      next.error = msg;
    }
    renderUploadQueue();
    pumpUploadQueue();
  };
  xhr.onerror = function(){
    next.xhr = null;
    next.state = 'error';
    next.error = 'network error';
    renderUploadQueue();
    pumpUploadQueue();
  };
  xhr.onabort = function(){
    next.xhr = null;
    next.state = 'cancelled';
    renderUploadQueue();
    pumpUploadQueue();
  };
  xhr.send(form);
}
function queueUploads(files, targetDir){
  const drv = currentDrives.find(function(x){ return x.id === activeDriveId; });
  if(!drv || drv.read_only || !files || files.length === 0) return;
  Array.from(files).forEach(function(f){
    uploadJobs.push({
      id: nextUploadJobId++,
      driveId: activeDriveId,
      targetDir: targetDir || '',
      file: f,
      name: f.name,
      pct: 0,
      state: 'queued',
      overwrite: false,
      error: '',
      xhr: null
    });
  });
  renderUploadQueue();
  pumpUploadQueue();
}
function openMoveModal(sources, destDir, chooseDest){
  if(!sources || sources.length === 0) return;
  pendingMoveSources = sources.slice();
  pendingMoveDest = destDir || '';
  pendingMoveChooseDest = !!chooseDest;
  document.getElementById('moveOverwrite').checked = false;
  setMsg('moveModalMsg', '', 'err');
  const wrap = document.getElementById('moveDestWrap');
  const sel = document.getElementById('moveDestSelect');
  if(pendingMoveChooseDest){
    wrap.style.display = 'block';
    const opts = [];
    if(activeDrivePath){
      opts.push({val:'', lbl:'/'});
      const slash = activeDrivePath.lastIndexOf('/');
      if(slash >= 0){
        const parent = activeDrivePath.slice(0, slash);
        opts.push({val:parent, lbl:'/' + parent});
      }
    }
    browseEntries.forEach(function(e){
      if(e.is_dir && isValidMoveTarget(pendingMoveSources, e.id)){
        opts.push({val:e.id, lbl:'/' + e.id});
      }
    });
    if(opts.length === 0){
      setMsg('browseMsg', 'No valid destination folder.', 'err');
      return;
    }
    sel.innerHTML = opts.map(function(o){
      return '<option value="' + esc(o.val) + '">' + esc(o.lbl) + '</option>';
    }).join('');
    pendingMoveDest = opts[0].val;
    document.getElementById('moveModalSummary').textContent =
      'Move ' + pendingMoveSources.length + ' item(s)';
  } else {
    if(!isValidMoveTarget(pendingMoveSources, pendingMoveDest)){
      setMsg('browseMsg', 'Invalid move destination.', 'err');
      return;
    }
    wrap.style.display = 'none';
    const destLbl = pendingMoveDest ? ('/' + pendingMoveDest) : '/';
    document.getElementById('moveModalSummary').textContent =
      'Move ' + pendingMoveSources.length + ' item(s) to ' + destLbl;
  }
  document.getElementById('moveModal').className = 'modal-back open';
}
function closeMoveModal(){
  pendingMoveSources = [];
  document.getElementById('moveModal').className = 'modal-back';
}
async function openDriveFolder(driveId, relPath){
  const sameDrive = (driveId === activeDriveId);
  activeDriveId = driveId;
  activeDrivePath = relPath || '';
  if(!sameDrive || activeTab !== 'browse'){
    selectedBrowseIds.clear();
  }
  switchTab('browse');
  setMsg('browseMsg', '', '');
  const r = await api('/api/drives/list?drive=' + encodeURIComponent(driveId) + '&path=' + encodeURIComponent(activeDrivePath));
  if(!r.ok){
    browseEntries = [];
    selectedBrowseIds.clear();
    renderBrowse();
    setMsg('browseMsg', r.data.error || 'Browse failed', 'err');
    return;
  }
  activeDrivePath = r.data.rel_path || '';
  browseEntries = r.data.entries || [];
  selectedBrowseIds.clear();
  renderBrowse();
}
async function refreshStatus(){
  const r = await api('/api/status');
  if(!r.ok) return;
  const d = r.data;
  currentProfiles = d.profiles || [];
  document.getElementById('hdrVer').textContent = 'v' + (d.version || '');
  document.getElementById('sysVersion').textContent = d.version || '-';
  document.getElementById('sysMode').textContent = d.mode || '-';
  document.getElementById('sysLanIp').textContent = d.lan_ip || '-';
  document.getElementById('sysDontAsk').textContent = d.vault_dont_ask_again ? 'On' : 'Off';
  document.getElementById('vaultState').textContent = 'Vault: ' + (d.vault_unlocked ? 'UNLOCKED' : 'LOCKED');
  const histBox = document.getElementById('connHistory');
  const hist = d.connection_history || [];
  histBox.innerHTML = hist.length
    ? hist.map(function(line){ return '<div>' + esc(line) + '</div>'; }).join('')
    : '<div>No events yet.</div>';
  renderMounts();
}
async function refreshTags(){
  const r = await api('/api/tags');
  if(!r.ok) return;
  currentTags = r.data.tags || [];
  renderTags();
}
async function refreshDrives(){
  const r = await api('/api/drives');
  if(!r.ok) return;
  currentDrives = r.data.drives || [];
  renderDriveSidebar();
  if(activeTab === 'browse'){
    if(!currentDrives.some(function(d){ return d.id === activeDriveId; })){
      switchTab('mounts');
    } else {
      renderBrowse();
    }
  }
}
async function refresh(){
  await Promise.all([refreshStatus(), refreshTags(), refreshDrives()]);
}
async function saveProfile(){
  const editId = document.getElementById('editId').value;
  const guest = document.getElementById('guest').checked;
  const portRaw = document.getElementById('portInput').value.trim();
  const portNum = portRaw ? Number(portRaw) : 0;
  if(portRaw && (!Number.isInteger(portNum) || portNum < 0 || portNum > 65535)){
    setMsg('formMsg', 'Port must be 0..65535.', 'err');
    return;
  }
  const payload = {
    kind: document.getElementById('kind').value,
    label: document.getElementById('labelInput').value.trim(),
    guest: guest,
    host: document.getElementById('host').value.trim(),
    port: portNum,
    share: document.getElementById('share').value.trim(),
    subpath: document.getElementById('subpath').value.trim(),
    username: guest ? '' : document.getElementById('username').value.trim(),
    password: guest ? '' : document.getElementById('password').value
  };
  if(!payload.host || !payload.share){
    setMsg('formMsg', 'Host / IP and Share / Volume required.', 'err');
    return;
  }
  const url = editId ? ('/api/profiles/' + encodeURIComponent(editId)) : '/api/profiles';
  const method = editId ? 'PUT' : 'POST';
  const r = await api(url, {method:method, body:JSON.stringify(payload)});
  if(!r.ok){
    setMsg('formMsg', r.data.error || 'Save failed', 'err');
    return;
  }
  setMsg('formMsg', editId ? 'Profile updated.' : 'Profile added.', '');
  resetForm();
  refreshStatus();
}

document.getElementById('sidebarNav').addEventListener('click', function(ev){
  const tbtn = ev.target.closest('button[data-tab]');
  if(tbtn){
    switchTab(tbtn.getAttribute('data-tab'));
    return;
  }
  const dbtn = ev.target.closest('button[data-drive]');
  if(dbtn){
    openDriveFolder(dbtn.getAttribute('data-drive'), '');
  }
});
document.getElementById('guest').addEventListener('change', syncGuest);
document.getElementById('passwordEye').addEventListener('click', function(){ togglePw('password', 'passwordEye'); });
document.getElementById('vaultPinEye').addEventListener('click', function(){ togglePw('vaultPin', 'vaultPinEye'); });
document.getElementById('saveProfileBtn').addEventListener('click', saveProfile);
document.getElementById('cancelEditBtn').addEventListener('click', resetForm);

document.getElementById('browseUpBtn').addEventListener('click', function(){
  if(!activeDriveId || !activeDrivePath) return;
  const idx = activeDrivePath.lastIndexOf('/');
  const parent = (idx >= 0) ? activeDrivePath.slice(0, idx) : '';
  openDriveFolder(activeDriveId, parent);
});
document.getElementById('browseRefreshBtn').addEventListener('click', function(){
  if(activeDriveId) openDriveFolder(activeDriveId, activeDrivePath);
});
document.getElementById('browseDownloadSelBtn').addEventListener('click', function(){
  const files = browseEntries.filter(function(e){ return !e.is_dir && selectedBrowseIds.has(e.id); });
  if(files.length === 0) return;
  window.location.href = '/api/drives/download?drive=' + encodeURIComponent(activeDriveId)
    + '&path=' + encodeURIComponent(files[0].id);
});
document.getElementById('browseMoveSelBtn').addEventListener('click', function(){
  const sources = browseEntries.filter(function(e){ return selectedBrowseIds.has(e.id); }).map(function(e){ return e.id; });
  if(sources.length === 0) return;
  openMoveModal(sources, activeDrivePath, true);
});
document.getElementById('browseUploadBtn').addEventListener('click', function(){
  const inp = document.getElementById('browseUploadFiles');
  if(inp) inp.click();
});
document.getElementById('browseUploadFiles').addEventListener('change', function(ev){
  if(ev.target && ev.target.files && ev.target.files.length > 0){
    queueUploads(ev.target.files, activeDrivePath);
    ev.target.value = '';
  }
});
document.getElementById('browseSelAll').addEventListener('change', function(ev){
  selectedBrowseIds.clear();
  if(ev.target.checked){
    browseEntries.forEach(function(e){ selectedBrowseIds.add(e.id); });
  }
  renderBrowse();
});
(function(){
  const dz = document.getElementById('browseDropzone');
  dz.addEventListener('dragover', function(ev){
    if(ev.dataTransfer && ev.dataTransfer.types && Array.from(ev.dataTransfer.types).includes('Files')){
      ev.preventDefault();
      dz.classList.add('active');
    }
  });
  dz.addEventListener('dragleave', function(){ dz.classList.remove('active'); });
  dz.addEventListener('drop', function(ev){
    dz.classList.remove('active');
    if(ev.dataTransfer && ev.dataTransfer.files && ev.dataTransfer.files.length > 0){
      ev.preventDefault();
      queueUploads(ev.dataTransfer.files, activeDrivePath);
    }
  });
  const crumbs = document.getElementById('browseBreadcrumbs');
  crumbs.addEventListener('click', function(ev){
    const btn = ev.target.closest('button[data-crumb]');
    if(!btn) return;
    openDriveFolder(activeDriveId, btn.getAttribute('data-crumb') || '');
  });
  crumbs.addEventListener('dragover', function(ev){
    const btn = ev.target.closest('button[data-crumb]');
    if(!btn || dragMovePaths.length === 0) return;
    const dest = btn.getAttribute('data-crumb') || '';
    if(!isValidMoveTarget(dragMovePaths, dest)) return;
    ev.preventDefault();
    btn.classList.add('drop-hover');
  });
  crumbs.addEventListener('dragleave', function(ev){
    const btn = ev.target.closest('button[data-crumb]');
    if(btn) btn.classList.remove('drop-hover');
  });
  crumbs.addEventListener('drop', function(ev){
    const btn = ev.target.closest('button[data-crumb]');
    if(!btn || dragMovePaths.length === 0) return;
    btn.classList.remove('drop-hover');
    const dest = btn.getAttribute('data-crumb') || '';
    if(!isValidMoveTarget(dragMovePaths, dest)) return;
    ev.preventDefault();
    const mv = dragMovePaths.slice();
    dragMovePaths = [];
    openMoveModal(mv, dest, false);
  });
})();
document.getElementById('browseUploadQueue').addEventListener('click', function(ev){
  const btn = ev.target.closest('button[data-uact]');
  if(!btn) return;
  const uid = Number(btn.getAttribute('data-uid'));
  const job = uploadJobs.find(function(j){ return j.id === uid; });
  if(!job) return;
  const act = btn.getAttribute('data-uact');
  if(act === 'cancel'){
    if(job.xhr) job.xhr.abort();
    else { job.state = 'cancelled'; renderUploadQueue(); }
    return;
  }
  if(act === 'overwrite'){
    job.overwrite = true;
    job.state = 'queued';
    job.error = '';
    renderUploadQueue();
    pumpUploadQueue();
    return;
  }
  if(act === 'dismiss'){
    uploadJobs = uploadJobs.filter(function(j){ return j.id !== uid; });
    renderUploadQueue();
  }
});
(function(){
  const tbody = document.getElementById('browseList');
  tbody.addEventListener('click', function(ev){
    const btn = ev.target.closest('button[data-baction]');
    if(btn){
      const idx = Number(btn.getAttribute('data-idx'));
      const entry = browseEntries[idx];
      if(!entry) return;
      const act = btn.getAttribute('data-baction');
      if(act === 'open' && entry.is_dir){
        openDriveFolder(activeDriveId, entry.id);
      } else if(act === 'download' && !entry.is_dir){
        window.location.href = '/api/drives/download?drive=' + encodeURIComponent(activeDriveId)
          + '&path=' + encodeURIComponent(entry.id);
      }
      return;
    }
    const chk = ev.target.closest('input.browse-chk');
    const tr = ev.target.closest('tr[data-entry-id]');
    if(!tr) return;
    const eid = tr.getAttribute('data-entry-id');
    if(chk){
      if(chk.checked) selectedBrowseIds.add(eid);
      else selectedBrowseIds.delete(eid);
      renderBrowse();
      return;
    }
    if(ev.ctrlKey || ev.metaKey){
      if(selectedBrowseIds.has(eid)) selectedBrowseIds.delete(eid);
      else selectedBrowseIds.add(eid);
    } else {
      selectedBrowseIds.clear();
      selectedBrowseIds.add(eid);
    }
    renderBrowse();
  });
  tbody.addEventListener('dblclick', function(ev){
    const tr = ev.target.closest('tr[data-entry-id]');
    if(!tr) return;
    if(tr.getAttribute('data-is-dir') === '1'){
      openDriveFolder(activeDriveId, tr.getAttribute('data-entry-id'));
    }
  });
  tbody.addEventListener('dragstart', function(ev){
    const tr = ev.target.closest('tr[data-entry-id]');
    if(!tr) return;
    const eid = tr.getAttribute('data-entry-id');
    if(!selectedBrowseIds.has(eid)){
      selectedBrowseIds.clear();
      selectedBrowseIds.add(eid);
    }
    dragMovePaths = browseEntries.filter(function(e){ return selectedBrowseIds.has(e.id); }).map(function(e){ return e.id; });
    if(ev.dataTransfer){
      ev.dataTransfer.effectAllowed = 'move';
      ev.dataTransfer.setData('text/plain', dragMovePaths.join('\n'));
    }
  });
  tbody.addEventListener('dragend', function(){
    dragMovePaths = [];
    tbody.querySelectorAll('tr.drop-hover').forEach(function(r){ r.classList.remove('drop-hover'); });
  });
  tbody.addEventListener('dragover', function(ev){
    const tr = ev.target.closest('tr[data-is-dir="1"]');
    if(!tr) return;
    const drv = currentDrives.find(function(x){ return x.id === activeDriveId; });
    if(!drv || drv.read_only) return;
    const hasFiles = ev.dataTransfer && ev.dataTransfer.types && Array.from(ev.dataTransfer.types).includes('Files');
    const dest = tr.getAttribute('data-entry-id') || '';
    if(hasFiles || (dragMovePaths.length > 0 && isValidMoveTarget(dragMovePaths, dest))){
      ev.preventDefault();
      tr.classList.add('drop-hover');
    }
  });
  tbody.addEventListener('dragleave', function(ev){
    const tr = ev.target.closest('tr[data-is-dir="1"]');
    if(tr) tr.classList.remove('drop-hover');
  });
  tbody.addEventListener('drop', function(ev){
    const tr = ev.target.closest('tr[data-is-dir="1"]');
    if(!tr) return;
    tr.classList.remove('drop-hover');
    const dest = tr.getAttribute('data-entry-id') || '';
    if(ev.dataTransfer && ev.dataTransfer.files && ev.dataTransfer.files.length > 0){
      ev.preventDefault();
      queueUploads(ev.dataTransfer.files, dest);
      return;
    }
    if(dragMovePaths.length > 0 && isValidMoveTarget(dragMovePaths, dest)){
      ev.preventDefault();
      const mv = dragMovePaths.slice();
      dragMovePaths = [];
      openMoveModal(mv, dest, false);
    }
  });
})();
document.getElementById('moveDestSelect').addEventListener('change', function(ev){
  pendingMoveDest = ev.target.value || '';
});
document.getElementById('moveCancelBtn').addEventListener('click', closeMoveModal);
document.getElementById('moveConfirmBtn').addEventListener('click', async function(){
  if(pendingMoveSources.length === 0) return;
  const ow = document.getElementById('moveOverwrite').checked;
  const r = await api('/api/drives/move', {
    method:'POST',
    body:JSON.stringify({
      drive:activeDriveId,
      sources:pendingMoveSources,
      dest_dir:pendingMoveDest,
      overwrite:ow
    })
  });
  if(!r.ok){
    setMsg('moveModalMsg', r.data.error || 'Move failed', 'err');
    return;
  }
  closeMoveModal();
  setMsg('browseMsg', 'Moved ' + (r.data.count || 0) + ' item(s).', '');
  openDriveFolder(activeDriveId, activeDrivePath);
});

document.getElementById('mountList').addEventListener('click', async function(ev){
  const btn = ev.target.closest('button[data-action]');
  if(!btn) return;
  const idx = Number(btn.getAttribute('data-idx'));
  const p = currentProfiles[idx];
  if(!p) return;
  const act = btn.getAttribute('data-action');
  if(act === 'edit'){
    editProfile(p.id);
    return;
  }
  if(act === 'del-ask'){
    pendingDeleteMountId = p.id;
    renderMounts();
    return;
  }
  if(act === 'del-no'){
    pendingDeleteMountId = '';
    renderMounts();
    return;
  }
  if(act === 'del-yes'){
    pendingDeleteMountId = '';
    const r = await api('/api/profiles/' + encodeURIComponent(p.id), {method:'DELETE'});
    setMsg('listMsg', r.ok ? 'Deleted saved profile.' : (r.data.error || 'Delete failed'), r.ok ? '' : 'err');
    if(document.getElementById('editId').value === p.id) resetForm();
    refreshStatus();
    return;
  }
  if(act === 'duplicate'){
    const r = await api('/api/profiles/' + encodeURIComponent(p.id) + '/duplicate', {method:'POST'});
    setMsg('listMsg', r.ok ? 'Duplicated.' : (r.data.error || 'Duplicate failed'), r.ok ? '' : 'err');
    await refreshStatus();
    if(r.ok && r.data.id) editProfile(r.data.id);
    return;
  }
  if(act === 'connect'){
    const r = await api('/api/profiles/' + encodeURIComponent(p.id) + '/connect', {method:'POST'});
    setMsg('listMsg', r.ok ? 'Connect queued.' : (r.data.error || 'Connect failed'), r.ok ? '' : 'err');
    setTimeout(refreshStatus, 800);
    return;
  }
  if(act === 'disconnect'){
    const r = await api('/api/profiles/' + encodeURIComponent(p.id) + '/disconnect', {method:'POST'});
    setMsg('listMsg', r.ok ? 'Disconnect queued.' : (r.data.error || 'Disconnect failed'), r.ok ? '' : 'err');
    setTimeout(refreshStatus, 400);
  }
});

document.getElementById('createTagBtn').addEventListener('click', async function(){
  const inp = document.getElementById('newTagInput');
  const name = inp.value.trim();
  if(!name){
    setMsg('tagsCrudMsg', 'Tag name required.', 'err');
    return;
  }
  const r = await api('/api/tags', {method:'POST', body:JSON.stringify({name:name})});
  if(!r.ok){
    setMsg('tagsCrudMsg', r.data.error || 'Create failed', 'err');
    return;
  }
  inp.value = '';
  setMsg('tagsCrudMsg', 'Tag created.', '');
  refreshTags();
});

document.getElementById('tagsList').addEventListener('click', async function(ev){
  const btn = ev.target.closest('button[data-taction]');
  if(!btn) return;
  const idx = Number(btn.getAttribute('data-idx'));
  const t = currentTags[idx];
  if(!t) return;
  const act = btn.getAttribute('data-taction');
  if(act === 'ren-ask'){
    pendingRenameTagKey = t.key;
    pendingDeleteTagKey = '';
    renderTags();
    return;
  }
  if(act === 'ren-cancel'){
    pendingRenameTagKey = '';
    renderTags();
    return;
  }
  if(act === 'ren-save'){
    const newInp = document.getElementById('tagRenameInput');
    const newName = newInp ? newInp.value.trim() : '';
    const r = await api('/api/tags/rename', {
      method:'POST',
      body:JSON.stringify({old_key:t.key, new_name:newName})
    });
    if(!r.ok){
      setMsg('tagsCrudMsg', r.data.error || 'Rename failed', 'err');
      return;
    }
    pendingRenameTagKey = '';
    setMsg('tagsCrudMsg', 'Tag renamed.', '');
    refreshTags();
    return;
  }
  if(act === 'del-ask'){
    pendingDeleteTagKey = t.key;
    pendingRenameTagKey = '';
    renderTags();
    return;
  }
  if(act === 'del-no'){
    pendingDeleteTagKey = '';
    renderTags();
    return;
  }
  if(act === 'del-yes'){
    pendingDeleteTagKey = '';
    const r = await api('/api/tags/delete', {method:'POST', body:JSON.stringify({key:t.key})});
    setMsg('tagsCrudMsg', r.ok ? 'Tag deleted.' : (r.data.error || 'Delete failed'), r.ok ? '' : 'err');
    refreshTags();
  }
});

document.getElementById('exportTagsBtn').addEventListener('click', function(){
  window.location.href = '/api/tags/export';
});
document.getElementById('importTagsBtn').addEventListener('click', async function(){
  const inp = document.getElementById('tagsFile');
  if(!inp || !inp.files || inp.files.length === 0){
    setMsg('tagsMsg', 'Choose a tags JSON file.', 'err');
    return;
  }
  const text = await inp.files[0].text();
  const r = await api('/api/tags/import', {method:'POST', body:text});
  if(!r.ok){
    setMsg('tagsMsg', r.data.error || 'Import failed', 'err');
    return;
  }
  const rej = Number(r.data.paths_rejected || 0);
  setMsg('tagsMsg',
    'Merged ' + (r.data.entries_merged || 0) + ' entries (' + (r.data.tags_merged || 0) + ' tags, ' + rej + ' rejected).',
    rej > 0 ? 'warn' : '');
  inp.value = '';
  refreshTags();
});
document.getElementById('syncPeerBtn').addEventListener('click', async function(){
  const inp = document.getElementById('peerIpInput');
  const peer = inp ? inp.value.trim() : '';
  if(!peer){
    setMsg('peerMsg', 'Peer IP / hostname required.', 'err');
    return;
  }
  setMsg('peerMsg', 'Syncing...', '');
  const r = await api('/api/tags/sync-peer', {method:'POST', body:JSON.stringify({peer:peer})});
  if(!r.ok){
    setMsg('peerMsg', r.data.error || 'Sync failed', 'err');
    return;
  }
  const rej = Number(r.data.paths_rejected || 0);
  setMsg('peerMsg',
    'Synced ' + (r.data.entries_merged || 0) + ' entries (' + (r.data.tags_merged || 0) + ' tags, ' + rej + ' rejected).',
    rej > 0 ? 'warn' : '');
  refreshTags();
});

document.getElementById('unlockVaultBtn').addEventListener('click', async function(){
  const pin = document.getElementById('vaultPin').value;
  maskPw('vaultPin', 'vaultPinEye');
  const r = await api('/api/vault/unlock', {method:'POST', body:JSON.stringify({passphrase:pin})});
  setMsg('vaultMsg', r.ok ? 'Vault unlocked.' : (r.data.error || 'Unlock failed'), r.ok ? '' : 'err');
  refreshStatus();
});
document.getElementById('lockVaultBtn').addEventListener('click', async function(){
  maskPw('vaultPin', 'vaultPinEye');
  const r = await api('/api/vault/lock', {method:'POST'});
  setMsg('vaultMsg', r.ok ? 'Vault locked.' : 'Lock failed', r.ok ? '' : 'err');
  refreshStatus();
});

syncGuest();
refresh();
setInterval(refresh, 4000);
</script>
</body></html>)HTML";
  return html;
}

WebApiResponse WebCompanionServer::handle_create_profile(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return {400, R"({"ok":false,"error":"invalid json"})"};
  }
  SourceProfile p;
  p.kind = parse_kind(j.value("kind", std::string("smb")));
  p.host = trim_copy(j.value("host", std::string{}));
  if (j.contains("port")) {
    if (!j["port"].is_number_integer()) {
      return {400, R"({"ok":false,"error":"invalid port"})"};
    }
    const int port_val = j["port"].get<int>();
    if (port_val < 0 || port_val > 65535) {
      return {400, R"({"ok":false,"error":"port must be 0..65535"})"};
    }
    p.port = static_cast<std::uint16_t>(port_val);
  }
  p.share = trim_copy(j.value("share", std::string{}));
  p.subpath = normalize_subpath(j.value("subpath", std::string{}));
  p.guest = j.value("guest", false);
  p.username = p.guest ? std::string{} : trim_copy(j.value("username", std::string{}));
  if (p.kind != SourceKind::Local && (p.host.empty() || p.share.empty())) {
    return {400, R"({"ok":false,"error":"host and share are required"})"};
  }
  std::string pass = (!p.guest && j.contains("password") && j["password"].is_string())
                         ? j["password"].get<std::string>()
                         : std::string{};
  p.label = trim_copy(j.value("label", std::string{}));
  if (p.label.empty()) {
    p.label = p.host + "/" + p.share + (p.subpath.empty() ? "" : ("/" + p.subpath));
  }

  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (!pass.empty() && !vault_.is_unlocked()) {
      return {409, R"({"ok":false,"error":"vault is locked; unlock vault in System before saving a password"})"};
    }
    if (is_duplicate_profile(state_.settings.profiles, p)) {
      return {409, R"({"ok":false,"error":"duplicate mount profile already exists"})"};
    }
    p.id = j.value("id", std::string{});
    if (p.id.empty()) {
      p.id = generate_unique_id(state_.settings.profiles, p.kind);
    }
    if (!pass.empty()) {
      p.secret_vault_key = "cred:" + p.id;
      vault_.set_secret(p.secret_vault_key, pass);
    }
    state_.settings.profiles.push_back(p);
    if (!state_.settings_path.empty()) {
      (void)state_.settings.save_to_file(state_.settings_path);
    }
    notify = callbacks_.on_profiles_changed;
  }
  if (notify) notify();
  return {201, nlohmann::json{{"ok", true}, {"id", p.id}}.dump()};
}

WebApiResponse WebCompanionServer::handle_update_profile(const std::string& id,
                                                         const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return {400, R"({"ok":false,"error":"invalid json"})"};
  }

  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (state_.health.is_profile_connected(id)) {
      return {409, R"({"ok":false,"error":"disconnect mount before editing"})"};
    }
    auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                           [&](const SourceProfile& p) { return p.id == id; });
    if (it == state_.settings.profiles.end()) {
      return {404, R"({"ok":false,"error":"profile not found"})"};
    }
    SourceProfile updated = *it;
    if (j.contains("kind") && j["kind"].is_string()) {
      updated.kind = parse_kind(j["kind"].get<std::string>());
    }
    if (j.contains("host") && j["host"].is_string()) {
      updated.host = trim_copy(j["host"].get<std::string>());
    }
    if (j.contains("port")) {
      if (!j["port"].is_number_integer()) {
        return {400, R"({"ok":false,"error":"invalid port"})"};
      }
      const int port_val = j["port"].get<int>();
      if (port_val < 0 || port_val > 65535) {
        return {400, R"({"ok":false,"error":"port must be 0..65535"})"};
      }
      updated.port = static_cast<std::uint16_t>(port_val);
    }
    if (j.contains("share") && j["share"].is_string()) {
      updated.share = trim_copy(j["share"].get<std::string>());
    }
    if (j.contains("subpath") && j["subpath"].is_string()) {
      updated.subpath = normalize_subpath(j["subpath"].get<std::string>());
    }
    if (j.contains("guest") && j["guest"].is_boolean()) updated.guest = j["guest"].get<bool>();
    if (updated.guest) {
      updated.username.clear();
    } else if (j.contains("username") && j["username"].is_string()) {
      updated.username = trim_copy(j["username"].get<std::string>());
    }
    if (updated.kind != SourceKind::Local && (updated.host.empty() || updated.share.empty())) {
      return {400, R"({"ok":false,"error":"host and share are required"})"};
    }
    std::string default_label = updated.host + "/" + updated.share +
                                (updated.subpath.empty() ? "" : ("/" + updated.subpath));
    if (j.contains("label") && j["label"].is_string()) {
      std::string lbl = trim_copy(j["label"].get<std::string>());
      updated.label = lbl.empty() ? default_label : lbl;
    } else if (updated.label.empty()) {
      updated.label = default_label;
    }

    std::string pass;
    if (!updated.guest && j.contains("password") && j["password"].is_string()) {
      pass = j["password"].get<std::string>();
    }
    if (!pass.empty() && !vault_.is_unlocked()) {
      return {409, R"({"ok":false,"error":"vault is locked; unlock vault in System before saving a password"})"};
    }
    if (is_duplicate_profile(state_.settings.profiles, updated, id)) {
      return {409, R"({"ok":false,"error":"duplicate mount profile already exists"})"};
    }
    if (!pass.empty()) {
      updated.secret_vault_key = "cred:" + updated.id;
      vault_.set_secret(updated.secret_vault_key, pass);
    }
    *it = std::move(updated);
    if (!state_.settings_path.empty()) {
      (void)state_.settings.save_to_file(state_.settings_path);
    }
    notify = callbacks_.on_profiles_changed;
  }
  if (notify) notify();
  return {200, nlohmann::json{{"ok", true}, {"id", id}}.dump()};
}

WebApiResponse WebCompanionServer::handle_delete_profile(const std::string& id) {
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (state_.health.is_profile_connected(id)) {
      return {409, R"({"ok":false,"error":"disconnect mount before deleting"})"};
    }
    auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                           [&](const SourceProfile& p) { return p.id == id; });
    if (it == state_.settings.profiles.end()) {
      return {404, R"({"ok":false,"error":"profile not found"})"};
    }
    if (!it->secret_vault_key.empty() && vault_.is_unlocked()) {
      vault_.remove_secret(it->secret_vault_key);
    }
    state_.settings.profiles.erase(it);
    if (!state_.settings_path.empty()) {
      (void)state_.settings.save_to_file(state_.settings_path);
    }
    notify = callbacks_.on_profiles_changed;
  }
  if (notify) notify();
  return {200, R"({"ok":true})"};
}

WebApiResponse WebCompanionServer::handle_duplicate_profile(const std::string& id) {
  std::string new_id;
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                           [&](const SourceProfile& p) { return p.id == id; });
    if (it == state_.settings.profiles.end()) {
      return {404, R"({"ok":false,"error":"profile not found"})"};
    }
    SourceProfile copy = *it;
    copy.id = generate_unique_id(state_.settings.profiles, copy.kind);
    copy.label = it->label + " (Copy)";
    copy.secret_vault_key.clear();
    {
      const std::string base_sub = copy.subpath.empty() ? "copy" : (copy.subpath + "-copy");
      copy.subpath = base_sub;
      std::size_t suffix = 2;
      while (is_duplicate_profile(state_.settings.profiles, copy)) {
        copy.subpath = base_sub + "-" + std::to_string(suffix++);
      }
    }
    if (!it->secret_vault_key.empty() && vault_.is_unlocked()) {
      auto sec = vault_.get_secret(it->secret_vault_key);
      if (sec.ok()) {
        copy.secret_vault_key = "cred:" + copy.id;
        vault_.set_secret(copy.secret_vault_key, sec.value);
      }
    }
    new_id = copy.id;
    state_.settings.profiles.push_back(std::move(copy));
    if (!state_.settings_path.empty()) {
      (void)state_.settings.save_to_file(state_.settings_path);
    }
    notify = callbacks_.on_profiles_changed;
  }
  if (notify) notify();
  return {201, nlohmann::json{{"ok", true}, {"id", new_id}}.dump()};
}

WebApiResponse WebCompanionServer::handle_connect_profile(const std::string& id) {
  std::function<void(const std::string&)> cb;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = std::find_if(state_.settings.profiles.begin(), state_.settings.profiles.end(),
                           [&](const SourceProfile& p) { return p.id == id; });
    if (it == state_.settings.profiles.end()) {
      return {404, R"({"ok":false,"error":"profile not found"})"};
    }
    cb = callbacks_.on_connect_profile;
  }
  if (!cb) {
    return {503, R"({"ok":false,"error":"device connect handler unavailable"})"};
  }
  cb(id);
  return {202, nlohmann::json{{"ok", true}, {"queued", true}, {"id", id}}.dump()};
}

WebApiResponse WebCompanionServer::handle_disconnect_profile(const std::string& id) {
  std::function<void()> cb;
  std::function<void(const std::string&)> cb_id;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (!state_.health.is_profile_connected(id)) {
      return {409, R"({"ok":false,"error":"profile is not currently connected"})"};
    }
    cb_id = callbacks_.on_disconnect_profile_id;
    cb = callbacks_.on_disconnect_profile;
  }
  if (cb_id) {
    cb_id(id);
    return {202, nlohmann::json{{"ok", true}, {"queued", true}, {"id", id}}.dump()};
  }
  if (!cb) {
    return {503, R"({"ok":false,"error":"device disconnect handler unavailable"})"};
  }
  cb();
  return {202, nlohmann::json{{"ok", true}, {"queued", true}, {"id", id}}.dump()};
}

WebApiResponse WebCompanionServer::handle_vault_unlock(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.contains("passphrase") || !j["passphrase"].is_string()) {
    return {400, R"({"ok":false,"error":"passphrase required"})"};
  }
  std::function<void()> notify;
  Error e;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    e = vault_.create_or_unlock(j["passphrase"].get<std::string>());
    if (e.ok()) notify = callbacks_.on_vault_changed;
  }
  if (!e.ok()) {
    return {401, nlohmann::json{{"ok", false}, {"error", e.message}}.dump()};
  }
  if (notify) notify();
  return {200, R"({"ok":true})"};
}

WebApiResponse WebCompanionServer::handle_vault_lock() {
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    vault_.lock();
    notify = callbacks_.on_vault_changed;
  }
  if (notify) notify();
  return {200, R"({"ok":true})"};
}

WebApiResponse WebCompanionServer::handle_tags_list() {
  std::vector<TagSummary> tags;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    tags = state_.tags.list_all_tags();
  } else {
    tags = state_.tags.list_all_tags();
  }
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& t : tags) {
    arr.push_back({
        {"key", t.key},
        {"name", t.name},
        {"sample_count", t.sample_count},
    });
  }
  return {200, nlohmann::json{{"ok", true}, {"tags", std::move(arr)}}.dump()};
}

WebApiResponse WebCompanionServer::handle_tags_create(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object() || !j.contains("name") || !j["name"].is_string()) {
    return {400, R"({"ok":false,"error":"tag name required"})"};
  }
  const std::string tags_path = copy_tags_path_locked();
  Result<std::string> res = Result<std::string>::failure(
      Error::make(ErrorCode::InvalidPath, "Tag name cannot be empty"));
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    res = state_.tags.create_tag(j["name"].get<std::string>());
    if (res.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  } else {
    res = state_.tags.create_tag(j["name"].get<std::string>());
    if (res.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  }
  if (!res.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", res.error.message}}.dump()};
  }
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    notify = callbacks_.on_tags_changed;
  }
  if (notify) notify();
  return {201, nlohmann::json{{"ok", true},
                              {"key", TagStore::normalize_tag_key(res.value)},
                              {"name", res.value}}
                   .dump()};
}

WebApiResponse WebCompanionServer::handle_tags_rename(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object() ||
      !j.contains("old_key") || !j["old_key"].is_string() ||
      !j.contains("new_name") || !j["new_name"].is_string()) {
    return {400, R"({"ok":false,"error":"old_key and new_name required"})"};
  }
  const std::string tags_path = copy_tags_path_locked();
  Error err;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    err = state_.tags.rename_tag(j["old_key"].get<std::string>(),
                                 j["new_name"].get<std::string>());
    if (err.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  } else {
    err = state_.tags.rename_tag(j["old_key"].get<std::string>(),
                                 j["new_name"].get<std::string>());
    if (err.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  }
  if (!err.ok()) {
    int status = (err.code == ErrorCode::NotFound) ? 404 : 400;
    return {status, nlohmann::json{{"ok", false}, {"error", err.message}}.dump()};
  }
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    notify = callbacks_.on_tags_changed;
  }
  if (notify) notify();
  return {200, R"({"ok":true})"};
}

WebApiResponse WebCompanionServer::handle_tags_delete(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object() || !j.contains("key") || !j["key"].is_string()) {
    return {400, R"({"ok":false,"error":"tag key required"})"};
  }
  const std::string tags_path = copy_tags_path_locked();
  Error err;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    err = state_.tags.delete_tag(j["key"].get<std::string>());
    if (err.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  } else {
    err = state_.tags.delete_tag(j["key"].get<std::string>());
    if (err.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  }
  if (!err.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", err.message}}.dump()};
  }
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    notify = callbacks_.on_tags_changed;
  }
  if (notify) notify();
  return {200, R"({"ok":true})"};
}

WebApiResponse WebCompanionServer::handle_tags_export() {
  (void)copy_tags_path_locked();
  std::string payload;
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    payload = state_.tags.export_bundle_json();
  } else {
    payload = state_.tags.export_bundle_json();
  }
  return {200, payload};
}

WebApiResponse WebCompanionServer::handle_tags_import(const std::string& body) {
  const std::string tags_path = copy_tags_path_locked();
  Result<TagImportStats> res = Result<TagImportStats>::failure(
      Error::make(ErrorCode::ProtocolError, "Invalid tags JSON"));
  if (state_.tags_mutex) {
    std::lock_guard<std::mutex> lock(*state_.tags_mutex);
    res = state_.tags.import_bundle_json(body);
    if (res.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  } else {
    res = state_.tags.import_bundle_json(body);
    if (res.ok() && !tags_path.empty()) {
      (void)state_.tags.save_to_file(tags_path);
    }
  }
  if (!res.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", res.error.message}}.dump()};
  }
  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    notify = callbacks_.on_tags_changed;
  }
  if (notify) notify();
  return {200, nlohmann::json{
                   {"ok", true},
                   {"tags_merged", res.value.tags_merged},
                   {"entries_merged", res.value.entries_merged},
                   {"paths_rejected", res.value.paths_rejected},
               }
                   .dump()};
}

WebApiResponse WebCompanionServer::handle_tags_sync_peer(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object() || !j.contains("peer") || !j["peer"].is_string()) {
    return {400, R"({"ok":false,"error":"peer IP or hostname required"})"};
  }
  std::string peer = trim_copy(j["peer"].get<std::string>());
  if (peer.rfind("http://", 0) == 0) peer = peer.substr(7);
  while (!peer.empty() && peer.back() == '/') peer.pop_back();

  std::uint16_t peer_port = 8765;
  if (j.contains("port") && j["port"].is_number_integer()) {
    int pv = j["port"].get<int>();
    if (pv <= 0 || pv > 65535) {
      return {400, R"({"ok":false,"error":"invalid peer port"})"};
    }
    peer_port = static_cast<std::uint16_t>(pv);
  }
  auto colon = peer.rfind(':');
  if (colon != std::string::npos && peer.find(']') == std::string::npos &&
      peer.find(':') == colon) {
    int pv = std::atoi(peer.substr(colon + 1).c_str());
    if (pv <= 0 || pv > 65535) {
      return {400, R"({"ok":false,"error":"invalid peer port"})"};
    }
    peer_port = static_cast<std::uint16_t>(pv);
    peer = peer.substr(0, colon);
  }
  if (!is_valid_peer_host(peer)) {
    return {400, R"({"ok":false,"error":"invalid peer host"})"};
  }

  PeerTagsFetcher fetcher;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    fetcher = peer_fetcher_;
  }

  Result<std::string> remote = Result<std::string>::failure(
      Error::make(ErrorCode::Unsupported, "HTTP client unavailable"));
  if (fetcher) {
    remote = fetcher(peer, peer_port);
  } else {
#if CRATEBRIDGE_HAVE_HTTPLIB
    httplib::Client cli(peer, peer_port);
    cli.set_connection_timeout(2, 0);
    cli.set_read_timeout(3, 0);
    auto http_res = cli.Get("/api/tags/export");
    if (!http_res) {
      remote = Result<std::string>::failure(
          Error::make(ErrorCode::Unreachable, "Peer MPC unreachable"));
    } else if (http_res->status != 200) {
      remote = Result<std::string>::failure(
          Error::make(ErrorCode::ProtocolError,
                      "Peer HTTP " + std::to_string(http_res->status)));
    } else {
      remote = Result<std::string>::success(http_res->body);
    }
#endif
  }
  if (!remote.ok()) {
    return {502, nlohmann::json{{"ok", false}, {"error", remote.error.message}}.dump()};
  }

  auto imp = handle_tags_import(remote.value);
  if (imp.status != 200) return imp;
  auto parsed = nlohmann::json::parse(imp.json, nullptr, false);
  if (!parsed.is_discarded() && parsed.is_object()) {
    parsed["peer"] = peer;
    return {200, parsed.dump()};
  }
  return imp;
}

WebApiResponse WebCompanionServer::handle_list_drives() {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& d : current_drives()) {
    arr.push_back({
        {"id", d.id},
        {"label", d.info.label},
        {"read_only", d.info.read_only},
        {"has_space_info", d.info.has_space_info},
        {"free_bytes", d.info.free_bytes},
        {"total_bytes", d.info.total_bytes},
    });
  }
  return {200, nlohmann::json{{"ok", true}, {"drives", std::move(arr)}}.dump()};
}

WebApiResponse WebCompanionServer::handle_browse_drive(const std::string& drive_id,
                                                         const std::string& rel_path) {
  LocalDriveInfo drv;
  if (!find_drive_by_id(drive_id, drv)) {
    return {404, R"({"ok":false,"error":"drive not found"})"};
  }
  auto norm = normalize_relative_path(rel_path);
  if (!norm.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", norm.error.message}}.dump()};
  }

  LocalSource src(drv.mount_path, drv.label);
  SourceProfile prof;
  prof.kind = SourceKind::Local;
  prof.share = drv.mount_path;
  prof.label = drv.label;
  Error ce = src.connect(prof, {});
  if (!ce.ok()) {
    return {404, nlohmann::json{{"ok", false}, {"error", ce.message}}.dump()};
  }

  Node target{norm.value, norm.value, "", NodeKind::Directory};
  auto lr = src.list(target, ListOptions{false, 0, 500});
  if (!lr.ok()) {
    int st = (lr.error.code == ErrorCode::InvalidPath)
                 ? 400
                 : (lr.error.code == ErrorCode::PermissionDenied ? 403 : 404);
    return {st, nlohmann::json{{"ok", false}, {"error", lr.error.message}}.dump()};
  }

  nlohmann::json entries = nlohmann::json::array();
  for (const auto& n : lr.value.entries) {
    if (n.kind == NodeKind::Symlink || n.symlink_escapes_root || n.symlink_broken) {
      continue;
    }
    if (n.kind != NodeKind::Directory && n.kind != NodeKind::File) continue;
    entries.push_back({
        {"id", n.id},
        {"name", n.name},
        {"is_dir", n.kind == NodeKind::Directory},
        {"size", n.size},
        {"modified_unix", n.modified_unix},
    });
  }
  return {200, nlohmann::json{
                   {"ok", true},
                   {"drive_id", drive_id},
                   {"label", drv.label},
                   {"read_only", drv.read_only},
                   {"rel_path", norm.value},
                   {"has_more", lr.value.has_more},
                   {"entries", std::move(entries)},
               }
                   .dump()};
}

WebBinaryResponse WebCompanionServer::handle_download_drive_file(
    const std::string& drive_id, const std::string& rel_path) {
  WebBinaryResponse out;
  LocalDriveInfo drv;
  if (!find_drive_by_id(drive_id, drv)) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"drive not found"})";
    return out;
  }
  auto norm = normalize_relative_path(rel_path);
  if (!norm.ok() || norm.value.empty()) {
    out.status = 400;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"valid file path required"})";
    return out;
  }

  LocalSource src(drv.mount_path, drv.label);
  SourceProfile prof;
  prof.kind = SourceKind::Local;
  prof.share = drv.mount_path;
  prof.label = drv.label;
  Error ce = src.connect(prof, {});
  if (!ce.ok()) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = nlohmann::json{{"ok", false}, {"error", ce.message}}.dump();
    return out;
  }

  std::error_code ec;
  fs::path raw_candidate = fs::path(drv.mount_path) / fs::path(norm.value);
  auto lstat = fs::symlink_status(raw_candidate, ec);
  if (ec || !fs::exists(lstat)) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"file not found"})";
    return out;
  }
  if (fs::is_symlink(lstat)) {
    fs::path canon_root = fs::weakly_canonical(drv.mount_path, ec);
    fs::path canon_target = fs::weakly_canonical(raw_candidate, ec);
    if (ec || !is_within_root(canon_root.string(), canon_target.string())) {
      out.status = 403;
      out.content_type = "application/json";
      out.body = R"({"ok":false,"error":"symlink escapes drive root"})";
      return out;
    }
  }

  fs::path canon_root = fs::weakly_canonical(drv.mount_path, ec);
  if (ec) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"drive root unavailable"})";
    return out;
  }
  fs::path target_path = fs::weakly_canonical(raw_candidate, ec);
  if (ec || !is_within_root(canon_root.string(), target_path.string())) {
    out.status = 403;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"path escapes drive root"})";
    return out;
  }
  if (!fs::exists(target_path, ec)) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"file not found"})";
    return out;
  }
  if (fs::is_directory(target_path, ec)) {
    out.status = 400;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"cannot download a directory"})";
    return out;
  }
  if (!fs::is_regular_file(target_path, ec)) {
    out.status = 400;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"not a regular file"})";
    return out;
  }

  std::uint64_t fsz = fs::file_size(target_path, ec);
  if (ec) {
    out.status = 500;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"cannot stat file"})";
    return out;
  }

  out.status = 200;
  out.content_type = "application/octet-stream";
  out.filename = sanitize_download_header_name(target_path.filename().string());
  out.disk_path = target_path.string();
  out.file_size = fsz;
  if (fsz <= 4ull * 1024ull * 1024ull) {
    std::ifstream ifs(target_path, std::ios::binary);
    if (ifs) {
      out.body.assign((std::istreambuf_iterator<char>(ifs)),
                      std::istreambuf_iterator<char>());
    }
  }
  return out;
}

WebApiResponse WebCompanionServer::handle_upload_drive_file(const std::string& drive_id,
                                                            const std::string& rel_dir,
                                                            const std::string& filename,
                                                            const std::string& data,
                                                            bool overwrite) {
  LocalDriveInfo drv;
  if (!find_drive_by_id(drive_id, drv)) {
    return {404, R"({"ok":false,"error":"drive not found"})"};
  }
  if (drv.read_only) {
    return {403, R"({"ok":false,"error":"drive is read-only"})"};
  }
  if (data.size() > kMaxWebUploadBytes) {
    return {413, R"({"ok":false,"error":"upload exceeds 64 MB limit"})"};
  }
  auto norm_dir = normalize_relative_path(rel_dir);
  if (!norm_dir.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", norm_dir.error.message}}.dump()};
  }
  if (is_protected_drive_path(norm_dir.value)) {
    return {403, R"({"ok":false,"error":"protected system folder"})"};
  }
  auto valid_name = validate_upload_filename(filename);
  if (!valid_name.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", valid_name.error.message}}.dump()};
  }

  LocalSource src(drv.mount_path, drv.label);
  SourceProfile prof;
  prof.kind = SourceKind::Local;
  prof.share = drv.mount_path;
  prof.label = drv.label;
  Error ce = src.connect(prof, {});
  if (!ce.ok()) {
    return {404, nlohmann::json{{"ok", false}, {"error", ce.message}}.dump()};
  }

  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(drv.mount_path, ec);
  if (ec) {
    return {500, R"({"ok":false,"error":"cannot verify drive root"})"};
  }
  fs::path raw_dir = norm_dir.value.empty() ? canon_root
                                            : (canon_root / fs::path(norm_dir.value));
  fs::path dir_path = fs::weakly_canonical(raw_dir, ec);
  if (ec || !is_within_root(canon_root.string(), dir_path.string())) {
    return {403, R"({"ok":false,"error":"directory escapes drive root"})"};
  }
  if (!fs::exists(dir_path, ec) || !fs::is_directory(dir_path, ec)) {
    return {404, R"({"ok":false,"error":"target directory not found"})"};
  }
  fs::path dest_path = dir_path / fs::path(valid_name.value);
  fs::path canon_dest = fs::weakly_canonical(dest_path, ec);
  if (ec || !is_within_root(canon_root.string(), canon_dest.string())) {
    return {403, R"({"ok":false,"error":"destination escapes drive root"})"};
  }

  auto existing = fs::symlink_status(dest_path, ec);
  if (!ec && fs::exists(existing)) {
    if (!overwrite) {
      return {409, R"({"ok":false,"error":"file already exists"})"};
    }
    if (fs::is_directory(existing)) {
      return {409, R"({"ok":false,"error":"cannot overwrite directory"})"};
    }
  }

#ifdef _WIN32
  const unsigned long pid = static_cast<unsigned long>(::_getpid());
#else
  const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
  fs::path tmp_path = dir_path / (".cb_up_" + std::to_string(pid) + "_" +
                                  std::to_string(monotonic_stamp()) + ".tmp");
  {
    std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
      return {500, R"({"ok":false,"error":"failed to create temp file"})"};
    }
    if (!data.empty()) {
      ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    }
    ofs.flush();
    if (!ofs.good()) {
      ofs.close();
      fs::remove(tmp_path, ec);
      return {500, R"({"ok":false,"error":"failed writing upload bytes"})"};
    }
  }
  if (overwrite && !ec && fs::exists(existing) && !fs::is_directory(existing)) {
    fs::remove(dest_path, ec);
  }
  fs::rename(tmp_path, dest_path, ec);
  if (ec) {
    fs::remove(tmp_path, ec);
    return {500, nlohmann::json{{"ok", false}, {"error", ec.message()}}.dump()};
  }

  std::string full_rel = norm_dir.value.empty()
                             ? valid_name.value
                             : (norm_dir.value + "/" + valid_name.value);
  return {201, nlohmann::json{{"ok", true},
                              {"name", valid_name.value},
                              {"path", full_rel},
                              {"size", data.size()}}
                   .dump()};
}

WebApiResponse WebCompanionServer::handle_move_drive_items(const std::string& body) {
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return {400, R"({"ok":false,"error":"invalid json"})"};
  }
  const std::string drive_id = trim_copy(j.value("drive", std::string{}));
  if (drive_id.empty()) {
    return {400, R"({"ok":false,"error":"drive required"})"};
  }
  LocalDriveInfo drv;
  if (!find_drive_by_id(drive_id, drv)) {
    return {404, R"({"ok":false,"error":"drive not found"})"};
  }
  if (drv.read_only) {
    return {403, R"({"ok":false,"error":"drive is read-only"})"};
  }
  if (!j.contains("sources") || !j["sources"].is_array() || j["sources"].empty()) {
    return {400, R"({"ok":false,"error":"sources array required"})"};
  }
  if (j["sources"].size() > 500) {
    return {400, R"({"ok":false,"error":"too many items in single move"})"};
  }
  const bool overwrite = j.value("overwrite", false);
  auto norm_dest = normalize_relative_path(j.value("dest_dir", std::string{}));
  if (!norm_dest.ok()) {
    return {400, nlohmann::json{{"ok", false}, {"error", norm_dest.error.message}}.dump()};
  }
  const std::string dest_dir = norm_dest.value;
  if (is_protected_drive_path(dest_dir)) {
    return {403, R"({"ok":false,"error":"protected system folder"})"};
  }

  LocalSource src(drv.mount_path, drv.label);
  SourceProfile prof;
  prof.kind = SourceKind::Local;
  prof.share = drv.mount_path;
  prof.label = drv.label;
  Error ce = src.connect(prof, {});
  if (!ce.ok()) {
    return {404, nlohmann::json{{"ok", false}, {"error", ce.message}}.dump()};
  }

  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(drv.mount_path, ec);
  if (ec) {
    return {500, R"({"ok":false,"error":"cannot verify drive root"})"};
  }
  fs::path raw_dest_dir = dest_dir.empty() ? canon_root : (canon_root / fs::path(dest_dir));
  fs::path dest_path = fs::weakly_canonical(raw_dest_dir, ec);
  if (ec || !is_within_root(canon_root.string(), dest_path.string())) {
    return {403, R"({"ok":false,"error":"destination escapes drive root"})"};
  }
  if (!fs::exists(dest_path, ec) || !fs::is_directory(dest_path, ec)) {
    return {404, R"({"ok":false,"error":"destination directory not found"})"};
  }

  struct MovePlan {
    std::string rel;
    fs::path src_path;
    fs::path dst_path;
    bool remove_existing_file = false;
  };
  std::vector<MovePlan> plans;
  std::vector<std::string> seen_rel;
  plans.reserve(j["sources"].size());

  for (const auto& item : j["sources"]) {
    if (!item.is_string()) {
      return {400, R"({"ok":false,"error":"invalid source path"})"};
    }
    auto norm_src = normalize_relative_path(item.get<std::string>());
    if (!norm_src.ok()) {
      return {400, nlohmann::json{{"ok", false}, {"error", norm_src.error.message}}.dump()};
    }
    const std::string& src_rel = norm_src.value;
    if (src_rel.empty()) {
      return {400, R"({"ok":false,"error":"cannot move drive root"})"};
    }
    if (is_protected_drive_path(src_rel)) {
      return {403, R"({"ok":false,"error":"protected system folder cannot be moved"})"};
    }
    if (dest_dir == src_rel || dest_dir.rfind(src_rel + "/", 0) == 0) {
      return {400, R"({"ok":false,"error":"cannot move a folder into itself or a subfolder"})"};
    }
    auto slash = src_rel.find_last_of('/');
    const std::string src_parent = (slash == std::string::npos) ? std::string{} : src_rel.substr(0, slash);
    if (src_parent == dest_dir) {
      return {400, R"({"ok":false,"error":"item is already in destination folder"})"};
    }
    if (std::find(seen_rel.begin(), seen_rel.end(), src_rel) != seen_rel.end()) {
      continue;
    }
    seen_rel.push_back(src_rel);

    fs::path raw_src = canon_root / fs::path(src_rel);
    fs::path canon_src_parent = fs::weakly_canonical(raw_src.parent_path(), ec);
    if (ec || !is_within_root(canon_root.string(), canon_src_parent.string())) {
      return {403, R"({"ok":false,"error":"source escapes drive root"})"};
    }
    auto lstat = fs::symlink_status(raw_src, ec);
    if (ec || !fs::exists(lstat)) {
      return {404, nlohmann::json{{"ok", false}, {"error", "source not found: " + src_rel}}.dump()};
    }
    if (fs::is_symlink(lstat)) {
      fs::path canon_target = fs::weakly_canonical(raw_src, ec);
      if (ec || !is_within_root(canon_root.string(), canon_target.string())) {
        return {403, R"({"ok":false,"error":"symlink escapes drive root"})"};
      }
    }
    fs::path canon_src = fs::weakly_canonical(raw_src, ec);
    if (ec || !is_within_root(canon_root.string(), canon_src.string())) {
      return {403, R"({"ok":false,"error":"source escapes drive root"})"};
    }

    const std::string base_name = raw_src.filename().string();
    fs::path dst_item = dest_path / fs::path(base_name);
    fs::path canon_dst_parent = fs::weakly_canonical(dst_item.parent_path(), ec);
    if (ec || !is_within_root(canon_root.string(), canon_dst_parent.string())) {
      return {403, R"({"ok":false,"error":"destination escapes drive root"})"};
    }
    auto dst_stat = fs::symlink_status(dst_item, ec);
    bool dst_exists = (!ec && fs::exists(dst_stat));
    bool remove_dst = false;
    if (dst_exists) {
      if (!overwrite) {
        return {409, nlohmann::json{{"ok", false}, {"error", "destination exists: " + base_name}}.dump()};
      }
      if (fs::is_directory(dst_stat) || fs::is_directory(lstat)) {
        return {409, nlohmann::json{{"ok", false}, {"error", "cannot overwrite directory: " + base_name}}.dump()};
      }
      remove_dst = true;
    }
    plans.push_back(MovePlan{src_rel, raw_src, dst_item, remove_dst});
  }

  nlohmann::json moved = nlohmann::json::array();
  for (const auto& plan : plans) {
    if (plan.remove_existing_file) {
      fs::remove(plan.dst_path, ec);
      if (ec) {
        return {500, nlohmann::json{{"ok", false}, {"error", ec.message()}}.dump()};
      }
    }
    fs::rename(plan.src_path, plan.dst_path, ec);
    if (ec) {
      return {500, nlohmann::json{{"ok", false}, {"error", ec.message()}}.dump()};
    }
    moved.push_back(plan.rel);
  }

  return {200, nlohmann::json{{"ok", true},
                              {"dest_dir", dest_dir},
                              {"moved", moved},
                              {"count", plans.size()}}
                   .dump()};
}

Error WebCompanionServer::start(const std::string& bind_host, std::uint16_t port) {
#if !CRATEBRIDGE_HAVE_HTTPLIB
  (void)bind_host;
  (void)port;
  return Error::make(ErrorCode::Unsupported, "Built without cpp-httplib");
#else
  if (running_.load()) return Error::success();

  impl_->server.set_payload_max_length(kMaxWebUploadBytes + 65536ull);

  auto check_origin = [](const httplib::Request& req, httplib::Response& res) -> bool {
    if (is_same_origin_headers(req.get_header_value("Host"),
                               req.get_header_value("Origin"),
                               req.get_header_value("Referer"),
                               req.get_header_value("Sec-Fetch-Site"))) {
      return true;
    }
    res.status = 403;
    res.set_content(R"({"ok":false,"error":"cross-origin request blocked"})",
                    "application/json");
    return false;
  };

  impl_->server.Get("/", [this](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    res.set_content(render_html_page(state_), "text/html; charset=utf-8");
  });

  impl_->server.Get("/api/status", [this](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    res.set_content(build_safe_status_json(state_, vault_), "application/json");
  });

  impl_->server.Post("/api/profiles", [this, check_origin](const httplib::Request& req,
                                                           httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_create_profile(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Put(R"(/api/profiles/([A-Za-z0-9_.-]+))",
                    [this, check_origin](const httplib::Request& req, httplib::Response& res) {
                      if (!check_origin(req, res)) return;
                      auto r = handle_update_profile(req.matches[1].str(), req.body);
                      res.status = r.status;
                      res.set_content(r.json, "application/json");
                    });

  impl_->server.Delete(R"(/api/profiles/([A-Za-z0-9_.-]+))",
                       [this, check_origin](const httplib::Request& req, httplib::Response& res) {
                         if (!check_origin(req, res)) return;
                         auto r = handle_delete_profile(req.matches[1].str());
                         res.status = r.status;
                         res.set_content(r.json, "application/json");
                       });

  impl_->server.Post(R"(/api/profiles/([A-Za-z0-9_.-]+)/duplicate)",
                     [this, check_origin](const httplib::Request& req, httplib::Response& res) {
                       if (!check_origin(req, res)) return;
                       auto r = handle_duplicate_profile(req.matches[1].str());
                       res.status = r.status;
                       res.set_content(r.json, "application/json");
                     });

  impl_->server.Post(R"(/api/profiles/([A-Za-z0-9_.-]+)/connect)",
                     [this, check_origin](const httplib::Request& req, httplib::Response& res) {
                       if (!check_origin(req, res)) return;
                       auto r = handle_connect_profile(req.matches[1].str());
                       res.status = r.status;
                       res.set_content(r.json, "application/json");
                     });

  impl_->server.Post(R"(/api/profiles/([A-Za-z0-9_.-]+)/disconnect)",
                     [this, check_origin](const httplib::Request& req, httplib::Response& res) {
                       if (!check_origin(req, res)) return;
                       auto r = handle_disconnect_profile(req.matches[1].str());
                       res.status = r.status;
                       res.set_content(r.json, "application/json");
                     });

  impl_->server.Post("/api/vault/unlock", [this, check_origin](const httplib::Request& req,
                                                               httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_vault_unlock(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/vault/lock", [this, check_origin](const httplib::Request& req,
                                                             httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_vault_lock();
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Get("/api/tags", [this](const httplib::Request&, httplib::Response& res) {
    auto r = handle_tags_list();
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/tags", [this, check_origin](const httplib::Request& req,
                                                       httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_tags_create(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/tags/rename", [this, check_origin](const httplib::Request& req,
                                                              httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_tags_rename(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/tags/delete", [this, check_origin](const httplib::Request& req,
                                                              httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_tags_delete(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Get("/api/tags/export", [this](const httplib::Request&, httplib::Response& res) {
    auto r = handle_tags_export();
    res.status = r.status;
    res.set_header("Content-Disposition", "attachment; filename=\"cratebridge-tags.json\"");
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/tags/import", [this, check_origin](const httplib::Request& req,
                                                              httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_tags_import(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/tags/sync-peer", [this, check_origin](const httplib::Request& req,
                                                                 httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_tags_sync_peer(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Get("/api/drives", [this](const httplib::Request&, httplib::Response& res) {
    auto r = handle_list_drives();
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Get("/api/drives/list", [this](const httplib::Request& req,
                                               httplib::Response& res) {
    std::string drv = req.has_param("drive") ? req.get_param_value("drive") : std::string{};
    std::string path = req.has_param("path") ? req.get_param_value("path") : std::string{};
    auto r = handle_browse_drive(drv, path);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Get("/api/drives/download", [this](const httplib::Request& req,
                                                   httplib::Response& res) {
    std::string drv = req.has_param("drive") ? req.get_param_value("drive") : std::string{};
    std::string path = req.has_param("path") ? req.get_param_value("path") : std::string{};
    auto r = handle_download_drive_file(drv, path);
    res.status = r.status;
    if (r.status != 200) {
      res.set_content(r.body, "application/json");
      return;
    }
    res.set_header("X-Content-Type-Options", "nosniff");
    res.set_header("Content-Disposition", "attachment; filename=\"" + r.filename + "\"");
    if (!r.disk_path.empty()) {
      auto ifs = std::make_shared<std::ifstream>(r.disk_path, std::ios::binary);
      if (!*ifs) {
        res.status = 404;
        res.set_content(R"({"ok":false,"error":"file not readable"})", "application/json");
        return;
      }
      res.set_content_provider(
          static_cast<std::size_t>(r.file_size), r.content_type,
          [ifs](std::size_t offset, std::size_t length, httplib::DataSink& sink) {
            std::vector<char> buf(std::min<std::size_t>(length, 65536));
            ifs->seekg(static_cast<std::streamoff>(offset));
            ifs->read(buf.data(), static_cast<std::streamsize>(buf.size()));
            auto got = ifs->gcount();
            if (got <= 0) return false;
            sink.write(buf.data(), static_cast<std::size_t>(got));
            return true;
          });
      return;
    }
    res.set_content(r.body, r.content_type);
  });

  impl_->server.Post("/api/drives/upload", [this, check_origin](const httplib::Request& req,
                                                                httplib::Response& res) {
    if (!check_origin(req, res)) return;
    std::string drv = req.has_param("drive") ? req.get_param_value("drive") : std::string{};
    std::string path = req.has_param("path") ? req.get_param_value("path") : std::string{};
    std::string fname;
    std::string payload;
    if (req.form.has_file("file")) {
      const auto f = req.form.get_file("file");
      fname = f.filename;
      payload = f.content;
    } else {
      fname = req.has_header("X-Filename")
                  ? req.get_header_value("X-Filename")
                  : (req.has_param("filename") ? req.get_param_value("filename") : std::string{});
      payload = req.body;
    }
    std::string ow_str = req.has_param("overwrite") ? req.get_param_value("overwrite") : std::string{};
    bool overwrite = (ow_str == "1" || ow_str == "true");
    auto r = handle_upload_drive_file(drv, path, fname, payload, overwrite);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/drives/move", [this, check_origin](const httplib::Request& req,
                                                              httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_move_drive_items(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  int bound = (port == 0) ? impl_->server.bind_to_any_port(bind_host.c_str())
                          : (impl_->server.bind_to_port(bind_host.c_str(), port) ? port : -1);
  if (bound <= 0) {
    return Error::make(ErrorCode::IoError, "Failed to bind web companion server");
  }
  bind_host_ = bind_host;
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
