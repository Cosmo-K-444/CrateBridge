#include "platform/web_companion.hpp"
#include "platform/web_companion_bundle.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include "platform/screenshot.hpp"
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

std::uint32_t crc32_ieee(const std::uint8_t* data, std::size_t len) {
  std::uint32_t crc = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
  }
  return ~crc;
}

void zip_put_le16(std::string& dst, std::uint16_t v) {
  dst.push_back(static_cast<char>(v & 0xFFu));
  dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void zip_put_le32(std::string& dst, std::uint32_t v) {
  dst.push_back(static_cast<char>(v & 0xFFu));
  dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
  dst.push_back(static_cast<char>((v >> 16) & 0xFFu));
  dst.push_back(static_cast<char>((v >> 24) & 0xFFu));
}

struct ZipInputEntry {
  std::string archive_name;
  std::string bytes;
};

std::string build_store_zip(const std::vector<ZipInputEntry>& entries) {
  std::string out;
  struct CentralRec {
    std::string name;
    std::uint32_t crc = 0;
    std::uint32_t size = 0;
    std::uint32_t local_off = 0;
  };
  std::vector<CentralRec> cds;
  cds.reserve(entries.size());

  for (const auto& e : entries) {
    CentralRec cr;
    cr.name = e.archive_name;
    cr.size = static_cast<std::uint32_t>(e.bytes.size());
    cr.crc = crc32_ieee(reinterpret_cast<const std::uint8_t*>(e.bytes.data()), e.bytes.size());
    cr.local_off = static_cast<std::uint32_t>(out.size());

    zip_put_le32(out, 0x04034B50u);  // Local file header signature
    zip_put_le16(out, 20u);          // Version needed
    zip_put_le16(out, 0x0800u);      // UTF-8 filename flag
    zip_put_le16(out, 0u);           // Compression method 0 (store)
    zip_put_le16(out, 0u);           // Mod time
    zip_put_le16(out, 0x5421u);      // Mod date (fixed clean date)
    zip_put_le32(out, cr.crc);
    zip_put_le32(out, cr.size);
    zip_put_le32(out, cr.size);
    zip_put_le16(out, static_cast<std::uint16_t>(cr.name.size()));
    zip_put_le16(out, 0u);           // Extra length
    out.append(cr.name);
    out.append(e.bytes);
    cds.push_back(std::move(cr));
  }

  const std::uint32_t cd_off = static_cast<std::uint32_t>(out.size());
  for (const auto& cr : cds) {
    zip_put_le32(out, 0x02014B50u);  // Central directory signature
    zip_put_le16(out, 20u);          // Version made by
    zip_put_le16(out, 20u);          // Version needed
    zip_put_le16(out, 0x0800u);      // UTF-8 flag
    zip_put_le16(out, 0u);           // Store
    zip_put_le16(out, 0u);
    zip_put_le16(out, 0x5421u);
    zip_put_le32(out, cr.crc);
    zip_put_le32(out, cr.size);
    zip_put_le32(out, cr.size);
    zip_put_le16(out, static_cast<std::uint16_t>(cr.name.size()));
    zip_put_le16(out, 0u);
    zip_put_le16(out, 0u);
    zip_put_le16(out, 0u);
    zip_put_le16(out, 0u);
    zip_put_le32(out, 0u);
    zip_put_le32(out, cr.local_off);
    out.append(cr.name);
  }
  const std::uint32_t cd_size = static_cast<std::uint32_t>(out.size()) - cd_off;

  zip_put_le32(out, 0x06054B50u);  // EOCD
  zip_put_le16(out, 0u);
  zip_put_le16(out, 0u);
  zip_put_le16(out, static_cast<std::uint16_t>(cds.size()));
  zip_put_le16(out, static_cast<std::uint16_t>(cds.size()));
  zip_put_le32(out, cd_size);
  zip_put_le32(out, cd_off);
  zip_put_le16(out, 0u);
  return out;
}

std::string fnv1a_drive_id(const LocalDriveInfo& d) {
  if (d.mount_path == "/nvme" || d.mount_path == "/storage" || d.volume_id == "user") {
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

void save_settings_locked(const AppState& state) {
  if (state.settings_path.empty()) return;
  if (state.settings_mutex) {
    std::lock_guard<std::mutex> slock(*state.settings_mutex);
    (void)state.settings.save_to_file(state.settings_path);
  } else {
    (void)state.settings.save_to_file(state.settings_path);
  }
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

std::string WebCompanionServer::resolve_screenshots_dir() const {
  std::string configured;
  DrivesDiscoverer disc;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    configured = state_.settings.screenshot_dir;
    disc = drive_discoverer_;
  }
  if (!configured.empty()) return configured;
  std::vector<LocalDriveInfo> raw = disc ? disc() : LocalSource::discover_drives();
  return resolve_default_screenshots_dir(raw);
}

std::vector<WebCompanionServer::DriveEntry> WebCompanionServer::current_drives() const {
  DrivesDiscoverer disc;
  bool inc_sys = false;
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    disc = drive_discoverer_;
    inc_sys = state_.settings.show_system_drive;
  }
  std::vector<LocalDriveInfo> raw = disc ? disc() : LocalSource::discover_drives(inc_sys);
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
  const auto drives = current_drives();
  if (drive_id == "__screenshots__") {
    const std::string shot_dir = resolve_screenshots_dir();
    bool ro = false;
    std::size_t best_len = 0;
    for (const auto& d : drives) {
      if (d.info.mount_path.empty()) continue;
      if (is_within_root(d.info.mount_path, shot_dir) &&
          d.info.mount_path.size() >= best_len) {
        best_len = d.info.mount_path.size();
        ro = d.info.read_only;
      }
    }
    out_drive = LocalDriveInfo{};
    out_drive.label = "Screenshots";
    out_drive.mount_path = shot_dir;
    out_drive.volume_id = "screenshots";
    out_drive.present = true;
    out_drive.read_only = ro;
    return true;
  }
  for (const auto& d : drives) {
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
  std::string html(reinterpret_cast<const char*>(kWebCompanionHtmlBytes),
                   kWebCompanionHtmlSize);
  const auto replace_all = [&](const std::string& token, const std::string& val) {
    std::size_t pos = 0;
    while ((pos = html.find(token, pos)) != std::string::npos) {
      html.replace(pos, token.size(), val);
      pos += val.size();
    }
  };
  replace_all("__CB_VERSION__", html_escape(state.health.version));
  replace_all("__CB_LOGO__", kLogoPngBase64);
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
    save_settings_locked(state_);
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
    save_settings_locked(state_);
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
    save_settings_locked(state_);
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
    save_settings_locked(state_);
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

  if (drive_id == "__screenshots__") {
    std::error_code sec;
    if (!fs::exists(drv.mount_path, sec)) {
      return {200, nlohmann::json{
                       {"ok", true},
                       {"drive_id", drive_id},
                       {"label", drv.label},
                       {"read_only", drv.read_only},
                       {"rel_path", norm.value},
                       {"has_more", false},
                       {"entries", nlohmann::json::array()},
                   }
                       .dump()};
    }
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

WebBinaryResponse WebCompanionServer::handle_download_drive_zip(
    const std::string& drive_id, const std::vector<std::string>& rel_paths) {
  WebBinaryResponse out;
  LocalDriveInfo drv;
  if (!find_drive_by_id(drive_id, drv)) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"drive not found"})";
    return out;
  }
  if (rel_paths.empty() || rel_paths.size() > 500) {
    out.status = 400;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"valid path selection required"})";
    return out;
  }

  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(drv.mount_path, ec);
  if (ec || !fs::exists(canon_root, ec)) {
    out.status = 404;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"drive root unavailable"})";
    return out;
  }

  constexpr std::uint64_t kMaxZipBytes = 128ull * 1024ull * 1024ull;
  std::uint64_t total_bytes = 0;
  std::vector<ZipInputEntry> items;
  std::vector<std::string> seen_names;

  auto push_regular_file = [&](const fs::path& fp, const std::string& arc_name) -> int {
    auto lst = fs::symlink_status(fp, ec);
    if (ec || !fs::exists(lst)) return 404;
    if (fs::is_symlink(lst)) return 403;
    fs::path cp = fs::weakly_canonical(fp, ec);
    if (ec || !is_within_root(canon_root.string(), cp.string())) return 403;
    if (!fs::is_regular_file(cp, ec)) return 0;
    std::uint64_t fsz = fs::file_size(cp, ec);
    if (ec) return 500;
    if (total_bytes + fsz > kMaxZipBytes) return 413;
    std::ifstream ifs(cp, std::ios::binary);
    if (!ifs) return 500;
    std::string payload((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    std::string clean_name = arc_name;
    std::replace(clean_name.begin(), clean_name.end(), '\\', '/');
    while (!clean_name.empty() && clean_name.front() == '/') clean_name.erase(clean_name.begin());
    if (clean_name.empty()) clean_name = "file.bin";
    if (std::find(seen_names.begin(), seen_names.end(), clean_name) != seen_names.end()) {
      return 0;
    }
    seen_names.push_back(clean_name);
    total_bytes += payload.size();
    items.push_back(ZipInputEntry{std::move(clean_name), std::move(payload)});
    return 200;
  };

  for (const auto& raw_rel : rel_paths) {
    auto norm = normalize_relative_path(raw_rel);
    if (!norm.ok() || norm.value.empty()) {
      out.status = 400;
      out.content_type = "application/json";
      out.body = R"({"ok":false,"error":"invalid path in selection"})";
      return out;
    }
    if (is_protected_drive_path(norm.value)) {
      out.status = 403;
      out.content_type = "application/json";
      out.body = R"({"ok":false,"error":"protected system folder"})";
      return out;
    }
    fs::path candidate = canon_root / fs::path(norm.value);
    auto lst = fs::symlink_status(candidate, ec);
    if (ec || !fs::exists(lst)) {
      out.status = 404;
      out.content_type = "application/json";
      out.body = R"({"ok":false,"error":"file not found"})";
      return out;
    }
    if (fs::is_symlink(lst)) {
      out.status = 403;
      out.content_type = "application/json";
      out.body = R"({"ok":false,"error":"symlink cannot be zipped"})";
      return out;
    }
    if (fs::is_regular_file(candidate, ec)) {
      int rc = push_regular_file(candidate, candidate.filename().string());
      if (rc >= 400) {
        out.status = rc;
        out.content_type = "application/json";
        out.body = R"({"ok":false,"error":"unable to package file"})";
        return out;
      }
    } else if (fs::is_directory(candidate, ec)) {
      const std::string prefix = candidate.filename().string();
      for (auto it = fs::recursive_directory_iterator(
               candidate, fs::directory_options::skip_permission_denied, ec);
           !ec && it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_symlink(ec)) continue;
        if (it->is_regular_file(ec)) {
          fs::path rel_sub = fs::relative(it->path(), candidate, ec);
          if (ec) continue;
          int rc = push_regular_file(it->path(), (fs::path(prefix) / rel_sub).generic_string());
          if (rc == 413) {
            out.status = 413;
            out.content_type = "application/json";
            out.body = R"({"ok":false,"error":"zip exceeds 128 MB limit"})";
            return out;
          }
        }
      }
    }
  }

  if (items.empty()) {
    out.status = 400;
    out.content_type = "application/json";
    out.body = R"({"ok":false,"error":"no files selected"})";
    return out;
  }

  out.status = 200;
  out.content_type = "application/zip";
  out.filename = "CrateBridge-selection.zip";
  out.body = build_store_zip(items);
  out.file_size = out.body.size();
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

WebApiResponse WebCompanionServer::handle_delete_drive_items(const std::string& body) {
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
    return {400, R"({"ok":false,"error":"too many items in single delete"})"};
  }

  std::error_code ec;
  fs::path canon_root = fs::weakly_canonical(drv.mount_path, ec);
  if (ec || !fs::exists(canon_root, ec) || !fs::is_directory(canon_root, ec)) {
    return {404, R"({"ok":false,"error":"drive root unavailable"})"};
  }

  std::vector<std::pair<std::string, fs::path>> targets;
  std::vector<std::string> seen_rel;
  targets.reserve(j["sources"].size());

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
      return {400, R"({"ok":false,"error":"cannot delete drive root"})"};
    }
    if (is_protected_drive_path(src_rel)) {
      return {403, R"({"ok":false,"error":"protected system folder cannot be deleted"})"};
    }
    if (std::find(seen_rel.begin(), seen_rel.end(), src_rel) != seen_rel.end()) {
      continue;
    }
    seen_rel.push_back(src_rel);

    fs::path raw_src = canon_root / fs::path(src_rel);
    auto lstat = fs::symlink_status(raw_src, ec);
    if (ec || !fs::exists(lstat)) {
      return {404, nlohmann::json{{"ok", false}, {"error", "not found: " + src_rel}}.dump()};
    }
    if (fs::is_symlink(lstat)) {
      return {403, R"({"ok":false,"error":"cannot delete symlink"})"};
    }
    fs::path canon_src = fs::weakly_canonical(raw_src, ec);
    if (ec || !is_within_root(canon_root.string(), canon_src.string())) {
      return {403, R"({"ok":false,"error":"path escapes drive root"})"};
    }
    if (!fs::is_regular_file(lstat) && !fs::is_directory(lstat)) {
      return {400, nlohmann::json{{"ok", false}, {"error", "unsupported entry type: " + src_rel}}.dump()};
    }
    targets.emplace_back(src_rel, canon_src);
  }

  nlohmann::json deleted = nlohmann::json::array();
  for (const auto& t : targets) {
    fs::remove(t.second, ec);
    if (ec) {
      return {409, nlohmann::json{{"ok", false}, {"error", ec.message()}}.dump()};
    }
    deleted.push_back(t.first);
  }
  return {200, nlohmann::json{{"ok", true},
                              {"deleted", deleted},
                              {"count", targets.size()}}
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

  impl_->server.Get("/api/drives/download-zip", [this](const httplib::Request& req,
                                                       httplib::Response& res) {
    std::string drv = req.has_param("drive") ? req.get_param_value("drive") : std::string{};
    std::vector<std::string> paths;
    for (const auto& kv : req.params) {
      if (kv.first == "path" && !kv.second.empty()) {
        paths.push_back(kv.second);
      }
    }
    if (paths.empty() && req.has_param("paths")) {
      auto parsed = nlohmann::json::parse(req.get_param_value("paths"), nullptr, false);
      if (parsed.is_array()) {
        for (const auto& item : parsed) {
          if (item.is_string()) paths.push_back(item.get<std::string>());
        }
      }
    }
    auto r = handle_download_drive_zip(drv, paths);
    res.status = r.status;
    if (r.status != 200) {
      res.set_content(r.body, "application/json");
      return;
    }
    res.set_header("X-Content-Type-Options", "nosniff");
    res.set_header("Content-Disposition", "attachment; filename=\"" + r.filename + "\"");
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

  impl_->server.Post("/api/drives/delete", [this, check_origin](const httplib::Request& req,
                                                                httplib::Response& res) {
    if (!check_origin(req, res)) return;
    auto r = handle_delete_drive_items(req.body);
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
