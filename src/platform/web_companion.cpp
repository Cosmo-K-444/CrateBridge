#include "platform/web_companion.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <nlohmann/json.hpp>

#if defined(__linux__) || defined(__unix__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

#if CRATEBRIDGE_HAVE_HTTPLIB
#include <httplib.h>
#endif

namespace cratebridge {

namespace {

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

std::string WebCompanionServer::copy_tags_path_locked() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return state_.tags_path;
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
    --bg:#000000;--panel:#0c0c0d;--bar:#131316;--card:#181818;--card-hi:#1d1d20;
    --btn-hi:#1e1e21;--pressed:#262629;--border:#2a2e35;--text:#f8fafc;
    --muted:#94a3b8;--accent:#e11d48;--accent-hi:#f02753;--sel-bg:#240912;
    --danger:#991b1b;--danger-hi:#a91f1f;--warn:#f59e0b;
  }
  *{box-sizing:border-box}
  body{font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text);margin:0;line-height:1.4}
  .topbar{background:linear-gradient(180deg,var(--bar),var(--panel));border-bottom:1px solid var(--border);padding:0 16px}
  .topbar-in{max-width:1040px;margin:0 auto;min-height:64px;display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap;padding:8px 0}
  .brand{display:flex;align-items:center;gap:10px}
  .brand-svg{height:30px;width:auto;display:block}
  .ver-pill{background:var(--card);border:1px solid var(--border);color:var(--muted);border-radius:3px;font-size:0.75rem;padding:2px 7px;font-weight:600}
  .tabs{display:flex;gap:8px;flex-wrap:wrap}
  .tab{background:linear-gradient(180deg,var(--btn-hi),var(--card));color:var(--text);border:1px solid var(--border);border-radius:5px;padding:8px 16px;font-size:0.9rem;font-weight:600;cursor:pointer}
  .tab.active{background:linear-gradient(90deg,var(--sel-bg),#17080e);border:2px solid var(--accent);color:var(--accent)}
  .wrap{max-width:1040px;margin:0 auto;padding:14px 16px 24px}
  .panel-hidden{display:none}
  .grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
  .two{display:grid;grid-template-columns:1fr 1fr;gap:8px}
  .three{display:grid;grid-template-columns:2fr 1fr;gap:8px}
  @media(max-width:780px){.grid,.two,.three{grid-template-columns:1fr}}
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
</style>
</head>
<body>
<header class="topbar">
  <div class="topbar-in">
    <div class="brand">
      <svg class="brand-svg" viewBox="0 0 340 44" role="img" aria-label="CRATEBRIDGE" xmlns="http://www.w3.org/2000/svg">
        <text x="0" y="34" fill="#e11d48" font-family="system-ui,-apple-system,Segoe UI,sans-serif" font-size="34" font-weight="900" letter-spacing="3">CRATEBRIDGE</text>
      </svg>
      <span id="hdrVer" class="ver-pill">v)HTML";
  html += html_escape(state.health.version);
  html += R"HTML(</span>
    </div>
    <nav class="tabs" id="navTabs">
      <button type="button" class="tab active" data-tab="mounts">Mounts</button>
      <button type="button" class="tab" data-tab="tags">Tags</button>
      <button type="button" class="tab" data-tab="system">System</button>
    </nav>
  </div>
</header>

<main class="wrap">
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
</main>

<script>
let currentProfiles = [];
let currentTags = [];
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
function switchTab(name){
  const map = {mounts:'tabMounts', tags:'tabTags', system:'tabSystem'};
  Object.keys(map).forEach(function(k){
    document.getElementById(map[k]).className = (k === name) ? '' : 'panel-hidden';
  });
  document.querySelectorAll('#navTabs .tab').forEach(function(btn){
    btn.className = (btn.getAttribute('data-tab') === name) ? 'tab active' : 'tab';
  });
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
async function refresh(){
  await Promise.all([refreshStatus(), refreshTags()]);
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

document.getElementById('navTabs').addEventListener('click', function(ev){
  const btn = ev.target.closest('button[data-tab]');
  if(btn) switchTab(btn.getAttribute('data-tab'));
});
document.getElementById('guest').addEventListener('change', syncGuest);
document.getElementById('passwordEye').addEventListener('click', function(){ togglePw('password', 'passwordEye'); });
document.getElementById('vaultPinEye').addEventListener('click', function(){ togglePw('vaultPin', 'vaultPinEye'); });
document.getElementById('saveProfileBtn').addEventListener('click', saveProfile);
document.getElementById('cancelEditBtn').addEventListener('click', resetForm);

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

Error WebCompanionServer::start(const std::string& bind_host, std::uint16_t port) {
#if !CRATEBRIDGE_HAVE_HTTPLIB
  (void)bind_host;
  (void)port;
  return Error::make(ErrorCode::Unsupported, "Built without cpp-httplib");
#else
  if (running_.load()) return Error::success();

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
