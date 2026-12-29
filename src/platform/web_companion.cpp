#include "platform/web_companion.hpp"

#include <algorithm>
#include <cctype>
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
  const std::string cand_sub = normalize_subpath(candidate.subpath);
  const std::string cand_user = candidate.guest ? std::string{} : candidate.username;
  for (const auto& p : profiles) {
    if (!exclude_id.empty() && p.id == exclude_id) continue;
    if (p.kind == candidate.kind &&
        to_lower_copy(p.host) == cand_host &&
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
  :root{--bg:#000000;--panel:#0c0c0d;--card:#181818;--border:#2a2e35;--text:#f8fafc;--muted:#94a3b8;--accent:#e11d48;--danger:#991b1b;}
  *{box-sizing:border-box}
  body{font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--text);margin:0;padding:20px;line-height:1.4}
  .wrap{max-width:980px;margin:0 auto}
  h1{margin:0 0 12px;color:var(--accent);font-size:1.5rem;letter-spacing:0.08em}
  h2{margin:0 0 12px;font-size:1rem;letter-spacing:0.04em;text-transform:uppercase;color:var(--text)}
  .sub{color:var(--muted);font-size:0.88rem;margin-bottom:10px}
  .grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
  .two{display:grid;grid-template-columns:1fr 1fr;gap:8px}
  @media(max-width:760px){.grid,.two{grid-template-columns:1fr}}
  .card{background:var(--panel);border:1px solid var(--border);border-radius:3px;padding:16px;margin-bottom:12px}
  .msg{font-size:0.88rem;min-height:1.2em;margin-top:8px;color:var(--accent)}
  .msg.err{color:#fb7185}
  label{display:block;color:var(--muted);font-size:0.8rem;margin:8px 0 3px}
  input,select{width:100%;padding:9px 10px;background:var(--card);color:var(--text);border:1px solid var(--border);border-radius:3px;font-size:0.95rem}
  input:focus,select:focus{outline:none;border-color:var(--accent)}
  input:disabled{opacity:0.45}
  .row{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-top:10px}
  .chk{display:flex;align-items:center;gap:8px;margin-top:10px;color:var(--text);font-size:0.9rem}
  .chk input{width:auto}
  button{background:var(--card);color:var(--text);border:1px solid var(--border);border-radius:3px;padding:8px 12px;cursor:pointer;font-size:0.88rem}
  button.primary{background:var(--accent);color:#f8fafc;font-weight:600;border-color:var(--accent)}
  button.danger{background:var(--danger);border-color:var(--danger)}
  button:disabled{opacity:0.4;cursor:not-allowed}
  .mount{background:var(--card);border:1px solid var(--border);border-radius:3px;padding:10px 12px;margin-bottom:8px}
  .badge{display:inline-block;background:var(--accent);color:#f8fafc;font-size:0.72rem;font-weight:700;padding:2px 6px;border-radius:2px;margin-left:6px}
</style>
</head>
<body>
<div class="wrap">
  <h1>CRATEBRIDGE</h1>
  <div class="sub">v)HTML";
  html += state.health.version;
  html += R"HTML(</div>

  <div class="card">
    <h2>Encrypted Credential Vault</h2>
    <div id="vaultState" class="sub">Loading...</div>
    <div class="row">
      <input id="vaultPin" type="password" placeholder="PIN / passphrase" style="flex:1;min-width:180px">
      <button type="button" id="vaultPinEye" onclick="togglePw('vaultPin','vaultPinEye')">Show</button>
      <button class="primary" onclick="unlockVault()">Unlock</button>
      <button onclick="lockVault()">Lock</button>
    </div>
    <div id="vaultMsg" class="msg"></div>
  </div>

  <div class="grid">
    <div class="card">
      <h2 id="formTitle">Add Mount Profile</h2>
      <input id="editId" type="hidden" value="">
      <label for="kind">Protocol</label>
      <select id="kind">
        <option value="smb">SMB2/3</option>
      </select>
      <label class="chk"><input id="guest" type="checkbox" onchange="syncGuest()"> Guest</label>
      <label for="host">Host / IP</label>
      <input id="host" type="text" placeholder="NAS IP / hostname">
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
        <button type="button" id="passwordEye" onclick="togglePw('password','passwordEye')">Show</button>
      </div>
      <div class="row">
        <button class="primary" onclick="saveProfile()">Save Profile</button>
        <button id="cancelEditBtn" style="display:none" onclick="resetForm()">Cancel Edit</button>
      </div>
      <div id="formMsg" class="msg"></div>
    </div>

    <div class="card">
      <h2>Saved Mounts</h2>
      <div id="mountList" class="sub">Loading...</div>
      <div id="listMsg" class="msg"></div>
    </div>
  </div>

  <div class="card">
    <h2>Tags Sync</h2>
    <div class="row">
      <button class="primary" type="button" onclick="exportTags()">Export Tags JSON</button>
      <input id="tagsFile" type="file" accept=".json,application/json" style="flex:1;min-width:200px">
      <button type="button" onclick="importTags()">Import &amp; Merge</button>
    </div>
    <div id="tagsMsg" class="msg"></div>
  </div>
</div>

<script>
let currentProfiles = [];
function esc(s){return String(s||'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));}
function setMsg(id, txt, err){const el=document.getElementById(id);el.textContent=txt||'';el.className=err?'msg err':'msg';}
function syncGuest(){
  const g=document.getElementById('guest').checked;
  document.getElementById('username').disabled=g;
  document.getElementById('password').disabled=g;
  document.getElementById('passwordEye').disabled=g;
}
function togglePw(inputId, btnId){
  const el=document.getElementById(inputId);
  const btn=document.getElementById(btnId);
  const show=(el.type==='password');
  el.type=show?'text':'password';
  btn.textContent=show?'Hide':'Show';
}
function maskPw(inputId, btnId){
  document.getElementById(inputId).type='password';
  document.getElementById(btnId).textContent='Show';
}
function resetForm(){
  document.getElementById('editId').value='';
  document.getElementById('formTitle').textContent='Add Mount Profile';
  document.getElementById('kind').value='smb';
  document.getElementById('guest').checked=false;
  document.getElementById('host').value='';
  document.getElementById('share').value='';
  document.getElementById('subpath').value='';
  document.getElementById('username').value='';
  document.getElementById('password').value='';
  maskPw('password','passwordEye');
  document.getElementById('cancelEditBtn').style.display='none';
  syncGuest();
}
function editProfile(id){
  const p=currentProfiles.find(x=>x.id===id);
  if(!p || p.connected) return;
  document.getElementById('editId').value=p.id;
  document.getElementById('formTitle').textContent='Edit Mount ('+p.id+')';
  document.getElementById('kind').value=p.kind||'smb';
  document.getElementById('guest').checked=!!p.guest;
  document.getElementById('host').value=p.host||'';
  document.getElementById('share').value=p.share||'';
  document.getElementById('subpath').value=p.subpath||'';
  document.getElementById('username').value=p.username||'';
  document.getElementById('password').value='';
  maskPw('password','passwordEye');
  document.getElementById('cancelEditBtn').style.display='inline-block';
  syncGuest();
  setMsg('formMsg','',false);
}
async function api(url, opts){
  const res = await fetch(url, Object.assign({headers:{'Content-Type':'application/json'}}, opts||{}));
  const data = await res.json().catch(()=>({ok:false,error:'invalid response'}));
  return {ok:res.ok, status:res.status, data};
}
async function refresh(){
  const r = await api('/api/status');
  if(!r.ok) return;
  const d = r.data;
  currentProfiles = d.profiles || [];
  document.getElementById('vaultState').textContent = 'Vault: ' + (d.vault_unlocked ? 'UNLOCKED' : 'LOCKED');
  const box = document.getElementById('mountList');
  if(currentProfiles.length === 0){
    box.innerHTML = '<div class="sub">No saved mounts.</div>';
    return;
  }
  box.innerHTML = currentProfiles.map(p=>{
    const dis = p.connected ? 'disabled' : '';
    const badge = p.connected ? '<span class="badge">Connected</span>' : '';
    const sub = p.subpath ? ('/' + esc(p.subpath)) : '';
    const userTxt = p.guest ? 'guest' : esc(p.username);
    const connBtn = p.connected
      ? '<button onclick="disconnectProfile(\''+esc(p.id)+'\')">Disconnect</button>'
      : '<button class="primary" onclick="connectProfile(\''+esc(p.id)+'\')">Connect</button>';
    return '<div class="mount"><div><strong>['+esc(p.kind)+'] '+esc(p.host)+'/'+esc(p.share)+sub+'</strong>'+badge+'</div>'
      + '<div class="sub" style="margin:3px 0 8px">'+userTxt+'</div>'
      + '<div class="row" style="margin-top:4px">'
      + connBtn
      + '<button '+dis+' onclick="editProfile(\''+esc(p.id)+'\')">Edit</button>'
      + '<button '+dis+' onclick="duplicateProfile(\''+esc(p.id)+'\')">Duplicate</button>'
      + '<button class="danger" '+dis+' onclick="deleteProfile(\''+esc(p.id)+'\')">Delete</button>'
      + '</div></div>';
  }).join('');
}
async function saveProfile(){
  const editId = document.getElementById('editId').value;
  const guest = document.getElementById('guest').checked;
  const payload = {
    kind: document.getElementById('kind').value,
    guest,
    host: document.getElementById('host').value.trim(),
    share: document.getElementById('share').value.trim(),
    subpath: document.getElementById('subpath').value.trim(),
    username: guest ? '' : document.getElementById('username').value.trim(),
    password: guest ? '' : document.getElementById('password').value
  };
  if(!payload.host || !payload.share){
    setMsg('formMsg','Host / IP and Share / Volume required.',true);
    return;
  }
  const url = editId ? ('/api/profiles/' + encodeURIComponent(editId)) : '/api/profiles';
  const method = editId ? 'PUT' : 'POST';
  const r = await api(url, {method, body:JSON.stringify(payload)});
  if(!r.ok){ setMsg('formMsg', r.data.error || 'Save failed', true); return; }
  setMsg('formMsg', editId ? 'Profile updated.' : 'Profile added.', false);
  resetForm();
  refresh();
}
async function connectProfile(id){
  const r = await api('/api/profiles/'+encodeURIComponent(id)+'/connect',{method:'POST'});
  setMsg('listMsg', r.ok ? 'Connect queued.' : (r.data.error||'Connect failed'), !r.ok);
  setTimeout(refresh, 800);
}
async function disconnectProfile(id){
  const r = await api('/api/profiles/'+encodeURIComponent(id)+'/disconnect',{method:'POST'});
  setMsg('listMsg', r.ok ? 'Disconnect queued.' : (r.data.error||'Disconnect failed'), !r.ok);
  setTimeout(refresh, 400);
}
async function duplicateProfile(id){
  const r = await api('/api/profiles/'+encodeURIComponent(id)+'/duplicate',{method:'POST'});
  setMsg('listMsg', r.ok ? 'Duplicated.' : (r.data.error||'Duplicate failed'), !r.ok);
  refresh();
}
async function deleteProfile(id){
  const r = await api('/api/profiles/'+encodeURIComponent(id),{method:'DELETE'});
  setMsg('listMsg', r.ok ? 'Deleted saved profile.' : (r.data.error||'Delete failed'), !r.ok);
  refresh();
}
async function unlockVault(){
  const pin = document.getElementById('vaultPin').value;
  maskPw('vaultPin','vaultPinEye');
  const r = await api('/api/vault/unlock',{method:'POST',body:JSON.stringify({passphrase:pin})});
  setMsg('vaultMsg', r.ok ? 'Vault unlocked.' : (r.data.error||'Unlock failed'), !r.ok);
  refresh();
}
async function lockVault(){
  maskPw('vaultPin','vaultPinEye');
  const r = await api('/api/vault/lock',{method:'POST'});
  setMsg('vaultMsg', r.ok ? 'Vault locked.' : 'Lock failed', !r.ok);
  refresh();
}
function exportTags(){
  window.location.href = '/api/tags/export';
}
async function importTags(){
  const inp = document.getElementById('tagsFile');
  if(!inp || !inp.files || inp.files.length === 0){
    setMsg('tagsMsg', 'Choose a tags JSON file.', true);
    return;
  }
  const text = await inp.files[0].text();
  const r = await api('/api/tags/import', {method:'POST', body:text});
  if(!r.ok){ setMsg('tagsMsg', r.data.error || 'Import failed', true); return; }
  setMsg('tagsMsg', 'Merged ' + (r.data.entries_merged || 0) + ' entries (' + (r.data.tags_merged || 0) + ' tags).', false);
  inp.value = '';
}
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
  p.host = j.value("host", std::string{});
  p.port = j.value("port", static_cast<std::uint16_t>(0));
  p.share = j.value("share", std::string{});
  p.subpath = normalize_subpath(j.value("subpath", std::string{}));
  p.guest = j.value("guest", false);
  p.username = p.guest ? std::string{} : j.value("username", std::string{});
  if (p.kind != SourceKind::Local && (p.host.empty() || p.share.empty())) {
    return {400, R"({"ok":false,"error":"host and share are required"})"};
  }
  std::string pass = (!p.guest && j.contains("password") && j["password"].is_string())
                         ? j["password"].get<std::string>()
                         : std::string{};
  p.label = j.value("label", std::string{});
  if (p.label.empty()) {
    p.label = p.host + "/" + p.share + (p.subpath.empty() ? "" : ("/" + p.subpath));
  }

  std::function<void()> notify;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (is_duplicate_profile(state_.settings.profiles, p)) {
      return {409, R"({"ok":false,"error":"duplicate mount profile already exists"})"};
    }
    p.id = j.value("id", std::string{});
    if (p.id.empty()) {
      p.id = generate_unique_id(state_.settings.profiles, p.kind);
    }
    if (!pass.empty() && vault_.is_unlocked()) {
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
    if (j.contains("host") && j["host"].is_string()) updated.host = j["host"].get<std::string>();
    if (j.contains("port") && j["port"].is_number_integer()) {
      updated.port = static_cast<std::uint16_t>(j["port"].get<int>());
    }
    if (j.contains("share") && j["share"].is_string()) updated.share = j["share"].get<std::string>();
    if (j.contains("subpath") && j["subpath"].is_string()) {
      updated.subpath = normalize_subpath(j["subpath"].get<std::string>());
    }
    if (j.contains("guest") && j["guest"].is_boolean()) updated.guest = j["guest"].get<bool>();
    if (updated.guest) {
      updated.username.clear();
    } else if (j.contains("username") && j["username"].is_string()) {
      updated.username = j["username"].get<std::string>();
    }
    if (updated.kind != SourceKind::Local && (updated.host.empty() || updated.share.empty())) {
      return {400, R"({"ok":false,"error":"host and share are required"})"};
    }
    std::string default_label = updated.host + "/" + updated.share +
                                (updated.subpath.empty() ? "" : ("/" + updated.subpath));
    updated.label = j.value("label", default_label);
    if (is_duplicate_profile(state_.settings.profiles, updated, id)) {
      return {409, R"({"ok":false,"error":"duplicate mount profile already exists"})"};
    }
    // Preserve existing vault secret when password is omitted or left blank.
    if (!updated.guest && j.contains("password") && j["password"].is_string()) {
      std::string pass = j["password"].get<std::string>();
      if (!pass.empty() && vault_.is_unlocked()) {
        updated.secret_vault_key = "cred:" + updated.id;
        vault_.set_secret(updated.secret_vault_key, pass);
      }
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

WebApiResponse WebCompanionServer::handle_tags_export() {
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
  Result<TagImportStats> res = Result<TagImportStats>::failure(
      Error::make(ErrorCode::ProtocolError, "Invalid tags JSON"));
  std::string tags_path = state_.tags_path;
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

Error WebCompanionServer::start(const std::string& bind_host, std::uint16_t port) {
#if !CRATEBRIDGE_HAVE_HTTPLIB
  (void)bind_host;
  (void)port;
  return Error::make(ErrorCode::Unsupported, "Built without cpp-httplib");
#else
  if (running_.load()) return Error::success();

  impl_->server.Get("/", [this](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    res.set_content(render_html_page(state_), "text/html; charset=utf-8");
  });

  impl_->server.Get("/api/status", [this](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    res.set_content(build_safe_status_json(state_, vault_), "application/json");
  });

  impl_->server.Post("/api/profiles", [this](const httplib::Request& req, httplib::Response& res) {
    auto r = handle_create_profile(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Put(R"(/api/profiles/([A-Za-z0-9_.-]+))",
                    [this](const httplib::Request& req, httplib::Response& res) {
                      auto r = handle_update_profile(req.matches[1].str(), req.body);
                      res.status = r.status;
                      res.set_content(r.json, "application/json");
                    });

  impl_->server.Delete(R"(/api/profiles/([A-Za-z0-9_.-]+))",
                       [this](const httplib::Request& req, httplib::Response& res) {
                         auto r = handle_delete_profile(req.matches[1].str());
                         res.status = r.status;
                         res.set_content(r.json, "application/json");
                       });

  impl_->server.Post(R"(/api/profiles/([A-Za-z0-9_.-]+)/duplicate)",
                     [this](const httplib::Request& req, httplib::Response& res) {
                       auto r = handle_duplicate_profile(req.matches[1].str());
                       res.status = r.status;
                       res.set_content(r.json, "application/json");
                     });

  impl_->server.Post(R"(/api/profiles/([A-Za-z0-9_.-]+)/connect)",
                     [this](const httplib::Request& req, httplib::Response& res) {
                       auto r = handle_connect_profile(req.matches[1].str());
                       res.status = r.status;
                       res.set_content(r.json, "application/json");
                     });

  impl_->server.Post(R"(/api/profiles/([A-Za-z0-9_.-]+)/disconnect)",
                     [this](const httplib::Request& req, httplib::Response& res) {
                       auto r = handle_disconnect_profile(req.matches[1].str());
                       res.status = r.status;
                       res.set_content(r.json, "application/json");
                     });

  impl_->server.Post("/api/vault/unlock", [this](const httplib::Request& req, httplib::Response& res) {
    auto r = handle_vault_unlock(req.body);
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/vault/lock", [this](const httplib::Request&, httplib::Response& res) {
    auto r = handle_vault_lock();
    res.status = r.status;
    res.set_content(r.json, "application/json");
  });

  impl_->server.Get("/api/tags/export", [this](const httplib::Request&, httplib::Response& res) {
    auto r = handle_tags_export();
    res.status = r.status;
    res.set_header("Content-Disposition", "attachment; filename=\"cratebridge-tags.json\"");
    res.set_content(r.json, "application/json");
  });

  impl_->server.Post("/api/tags/import", [this](const httplib::Request& req, httplib::Response& res) {
    auto r = handle_tags_import(req.body);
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
