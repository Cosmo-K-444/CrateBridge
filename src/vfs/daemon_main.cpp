#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "core/app_state.hpp"
#include "core/logger.hpp"
#include "core/path_safety.hpp"
#include "core/remote_source.hpp"
#include "core/source_registry.hpp"
#include "platform/vault.hpp"
#include "vfs/staging_cache.hpp"
#include "vfs/vfs_protocol.hpp"

namespace {

namespace fs = std::filesystem;

volatile std::sig_atomic_t g_stop = 0;

void handle_term(int) { g_stop = 1; }

void apply_socket_timeouts(int fd, int timeout_ms) {
  struct timeval tv{};
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

bool read_exact(int fd, std::uint8_t* dst, std::size_t n) {
  std::size_t got = 0;
  while (got < n) {
    ssize_t r = ::recv(fd, dst + got, n - got, 0);
    if (r <= 0) return false;
    got += static_cast<std::size_t>(r);
  }
  return true;
}

bool write_all(int fd, const std::uint8_t* src, std::size_t n) {
  std::size_t sent = 0;
  while (sent < n) {
    ssize_t w = ::send(fd, src + sent, n - sent, MSG_NOSIGNAL);
    if (w <= 0) return false;
    sent += static_cast<std::size_t>(w);
  }
  return true;
}

bool recv_frame(int fd, cratebridge::vfs::VfsFrame& out) {
  std::uint8_t hdr[8];
  if (!read_exact(fd, hdr, sizeof(hdr))) return false;
  std::uint32_t jlen = (static_cast<std::uint32_t>(hdr[0]) << 24) |
                       (static_cast<std::uint32_t>(hdr[1]) << 16) |
                       (static_cast<std::uint32_t>(hdr[2]) << 8) |
                       static_cast<std::uint32_t>(hdr[3]);
  std::uint32_t blen = (static_cast<std::uint32_t>(hdr[4]) << 24) |
                       (static_cast<std::uint32_t>(hdr[5]) << 16) |
                       (static_cast<std::uint32_t>(hdr[6]) << 8) |
                       static_cast<std::uint32_t>(hdr[7]);
  if (jlen > cratebridge::vfs::kMaxVfsFrameBytes ||
      blen > cratebridge::vfs::kMaxVfsFrameBytes) {
    return false;
  }
  out.json_control.resize(jlen);
  if (jlen > 0 && !read_exact(fd, reinterpret_cast<std::uint8_t*>(out.json_control.data()), jlen)) {
    return false;
  }
  out.binary_data.resize(blen);
  if (blen > 0 && !read_exact(fd, out.binary_data.data(), blen)) {
    return false;
  }
  return true;
}

bool send_json(int fd, const nlohmann::json& j) {
  cratebridge::vfs::VfsFrame f{j.dump(), {}};
  auto wire = cratebridge::vfs::encode_vfs_frame(f);
  return write_all(fd, wire.data(), wire.size());
}

void log_rpc(const std::string& op, const std::string& path, bool ok, int err_no,
             const std::string& detail = {}) {
  std::cerr << "rpc op=" << op << " path=" << path << " ok=" << (ok ? 1 : 0)
            << " errno=" << err_no;
  if (!detail.empty()) {
    std::cerr << " " << detail;
  }
  std::cerr << "\n" << std::flush;
}

void block_nonessential_signals() {
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGPIPE);
  sigaddset(&mask, SIGHUP);
  sigaddset(&mask, SIGUSR1);
  sigaddset(&mask, SIGUSR2);
  ::sigprocmask(SIG_BLOCK, &mask, nullptr);
}

int error_to_errno(const cratebridge::Error& err) {
  switch (err.code) {
    case cratebridge::ErrorCode::NotFound:
      return ENOENT;
    case cratebridge::ErrorCode::Timeout:
      return ETIMEDOUT;
    case cratebridge::ErrorCode::AuthFailed:
    case cratebridge::ErrorCode::PermissionDenied:
      return EACCES;
    case cratebridge::ErrorCode::InvalidPath:
      return EINVAL;
    case cratebridge::ErrorCode::Unsupported:
      return ENOSYS;
    default:
      return EIO;
  }
}

std::string sanitize_folder_name(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char ch : raw) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == ' ') {
      out.push_back(static_cast<char>(ch));
    } else {
      out.push_back('_');
    }
  }
  while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  if (out == "." || out == "..") return "";
  return out;
}

struct DaemonMount {
  std::string folder_name;
  cratebridge::SourceProfile profile;
  std::unique_ptr<cratebridge::RemoteSource> source;
  bool connected = false;
};

struct DaemonContext {
  cratebridge::AppState state;
  cratebridge::SourceRegistry registry;
  cratebridge::CredentialVault vault;
  cratebridge::vfs::StagingCache cache;
  std::vector<DaemonMount> mounts;
  std::map<std::string, std::size_t> by_folder;

  DaemonContext(cratebridge::AppState s,
                const std::string& vault_path,
                const std::string& autounlock_path,
                const std::string& cache_dir)
      : state(std::move(s)),
        registry(cratebridge::SourceRegistry::create_default()),
        vault(vault_path, autounlock_path),
        cache(cache_dir) {
    if (state.settings.vault_dont_ask_again && vault.is_dont_ask_again_enabled()) {
      auto err = vault.try_auto_unlock();
      if (!err.ok()) {
        cratebridge::Logger::instance().log(cratebridge::LogLevel::Warn, "vfs-daemon",
                                            "Auto-unlock skipped: " + err.message);
      }
    }
    build_mount_table();
  }

  void build_mount_table() {
    std::map<std::string, int> counts;
    std::vector<std::string> sanitized;
    sanitized.reserve(state.settings.profiles.size());
    for (const auto& p : state.settings.profiles) {
      std::string s = sanitize_folder_name(p.label);
      sanitized.push_back(s);
      if (!s.empty()) counts[s]++;
    }
    std::set<std::string> used;
    for (std::size_t i = 0; i < state.settings.profiles.size(); ++i) {
      const auto& p = state.settings.profiles[i];
      if (p.kind != cratebridge::SourceKind::Smb && p.kind != cratebridge::SourceKind::Afp) {
        continue;
      }
      std::string folder = sanitized[i];
      if (folder.empty() || counts[folder] > 1 || used.count(folder) > 0) {
        folder = sanitize_folder_name(p.id);
      }
      if (folder.empty() || used.count(folder) > 0) {
        folder = "profile_" + std::to_string(i + 1);
      }
      used.insert(folder);
      DaemonMount m;
      m.folder_name = folder;
      m.profile = p;
      by_folder[folder] = mounts.size();
      mounts.push_back(std::move(m));
    }
  }

  cratebridge::Error ensure_connected(DaemonMount& m) {
    if (m.connected && m.source) return cratebridge::Error::success();
    auto src = registry.create(m.profile.kind);
    if (!src) {
      return cratebridge::Error::make(cratebridge::ErrorCode::Unsupported,
                                      "Source backend unavailable");
    }
    cratebridge::ConnectionCredentials creds;
    creds.username = m.profile.username;
    creds.guest = m.profile.guest;
    if (!m.profile.guest && !m.profile.secret_vault_key.empty() && vault.is_unlocked()) {
      auto sec = vault.get_secret(m.profile.secret_vault_key);
      if (sec.ok()) creds.password = sec.value;
    }
    cratebridge::Error err = src->connect(m.profile, creds);
    if (!err.ok()) {
      return err;
    }
    m.source = std::move(src);
    m.connected = true;
    return cratebridge::Error::success();
  }

  DaemonMount* resolve_mount(const std::string& norm_path, std::string& rel_inside) {
    auto slash = norm_path.find('/');
    std::string head = (slash == std::string::npos) ? norm_path : norm_path.substr(0, slash);
    rel_inside = (slash == std::string::npos) ? "" : norm_path.substr(slash + 1);
    auto it = by_folder.find(head);
    if (it == by_folder.end()) return nullptr;
    return &mounts[it->second];
  }

  cratebridge::Node make_node(const DaemonMount& m, const std::string& rel_inside,
                              bool is_dir = true) const {
    cratebridge::Node n;
    n.id = rel_inside;
    auto slash = rel_inside.rfind('/');
    n.name = (slash == std::string::npos) ? rel_inside : rel_inside.substr(slash + 1);
    n.kind = is_dir ? cratebridge::NodeKind::Directory : cratebridge::NodeKind::File;
    return n;
  }

  std::string join_subpath(const cratebridge::SourceProfile& p,
                           const std::string& rel_inside) const {
    if (p.subpath.empty()) return rel_inside;
    if (rel_inside.empty()) return p.subpath;
    return p.subpath + "/" + rel_inside;
  }
};

void handle_client(int client_fd, DaemonContext& ctx) {
  apply_socket_timeouts(client_fd, cratebridge::vfs::kVfsSocketTimeoutMs);
  cratebridge::vfs::VfsFrame req;
  if (!recv_frame(client_fd, req)) return;

  auto j = nlohmann::json::parse(req.json_control, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    log_rpc("invalid", "", false, EINVAL, "err=invalid_json");
    send_json(client_fd, {{"ok", false}, {"errno", EINVAL}, {"error", "invalid json"}});
    return;
  }
  std::string op = j.value("op", std::string{});
  std::string path = j.value("path", std::string{});

  if (op == "open") {
    apply_socket_timeouts(client_fd, cratebridge::vfs::kVfsOpenTimeoutMs);
  }

  if (cratebridge::vfs::is_disallowed_remote_op(op)) {
    log_rpc(op, path, false, EROFS, "err=ro_guard");
    send_json(client_fd, {{"ok", false}, {"errno", EROFS},
                          {"error", "read-only remote mount: operation disabled"}});
    return;
  }

  if (op == "ping") {
    log_rpc(op, path, true, 0, "mounts=" + std::to_string(ctx.mounts.size()));
    send_json(client_fd, {{"ok", true},
                          {"profiles", ctx.mounts.size()},
                          {"vault_unlocked", ctx.vault.is_unlocked()}});
    return;
  }

  auto norm = cratebridge::normalize_relative_path(path);
  if (!norm.ok()) {
    log_rpc(op, path, false, EINVAL, "err=" + norm.error.message);
    send_json(client_fd, {{"ok", false}, {"errno", EINVAL}, {"error", norm.error.message}});
    return;
  }

  if (op == "list") {
    auto arr = nlohmann::json::array();
    if (norm.value.empty()) {
      for (const auto& m : ctx.mounts) {
        arr.push_back({{"name", m.folder_name},
                       {"is_dir", true},
                       {"label", m.profile.label},
                       {"profile_id", m.profile.id}});
      }
      log_rpc(op, norm.value, true, 0, "entries=" + std::to_string(arr.size()));
      send_json(client_fd, {{"ok", true}, {"entries", arr}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m) {
      log_rpc(op, norm.value, false, ENOENT, "err=unknown_mount");
      send_json(client_fd, {{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_json(client_fd, {{"ok", false},
                            {"errno", e},
                            {"error", conn_err.message}});
      return;
    }
    std::string remote_rel = ctx.join_subpath(m->profile, rel_inside);
    auto res = m->source->list(ctx.make_node(*m, remote_rel, true));
    if (!res.ok()) {
      int e = error_to_errno(res.error);
      log_rpc(op, norm.value, false, e, "err=" + res.error.message);
      send_json(client_fd, {{"ok", false},
                            {"errno", e},
                            {"error", res.error.message}});
      return;
    }
    for (const auto& e : res.value.entries) {
      arr.push_back({{"name", e.name},
                     {"is_dir", e.kind == cratebridge::NodeKind::Directory},
                     {"size", e.size},
                     {"mtime", e.modified_unix}});
    }
    log_rpc(op, norm.value, true, 0, "entries=" + std::to_string(arr.size()));
    send_json(client_fd, {{"ok", true}, {"entries", arr}});
    return;
  }

  if (op == "stat" || op == "open") {
    if (norm.value.empty()) {
      log_rpc(op, norm.value, true, 0, "is_dir=1 bytes=0");
      send_json(client_fd, {{"ok", true}, {"is_dir", true}, {"size", 0}, {"mtime", 0}});
      return;
    }
    auto staged = ctx.cache.lookup(norm.value);
    if (staged.ok() && op == "open") {
      log_rpc(op, norm.value, true, 0, "cached=1 staged=" + staged.value);
      send_json(client_fd, {{"ok", true}, {"staged_path", staged.value}, {"is_dir", false}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m) {
      log_rpc(op, norm.value, false, ENOENT, "err=unknown_mount");
      send_json(client_fd, {{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    if (rel_inside.empty()) {
      log_rpc(op, norm.value, true, 0, "is_dir=1 bytes=0");
      send_json(client_fd, {{"ok", true}, {"is_dir", true}, {"size", 0}, {"mtime", 0}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_json(client_fd, {{"ok", false},
                            {"errno", e},
                            {"error", conn_err.message}});
      return;
    }
    std::string remote_rel = ctx.join_subpath(m->profile, rel_inside);
    auto meta = m->source->stat(ctx.make_node(*m, remote_rel, false));
    if (!meta.ok()) {
      int e = error_to_errno(meta.error);
      log_rpc(op, norm.value, false, e, "err=" + meta.error.message);
      send_json(client_fd, {{"ok", false},
                            {"errno", e},
                            {"error", meta.error.message}});
      return;
    }
    if (meta.value.node.kind == cratebridge::NodeKind::Directory) {
      log_rpc(op, norm.value, true, 0, "is_dir=1 bytes=0");
      send_json(client_fd, {{"ok", true},
                            {"is_dir", true},
                            {"size", 0},
                            {"mtime", meta.value.node.modified_unix}});
      return;
    }
    if (op == "stat") {
      log_rpc(op, norm.value, true, 0,
              "is_dir=0 bytes=" + std::to_string(meta.value.node.size));
      send_json(client_fd, {{"ok", true},
                            {"is_dir", false},
                            {"size", meta.value.node.size},
                            {"mtime", meta.value.node.modified_unix}});
      return;
    }
    if (staged.ok()) {
      log_rpc(op, norm.value, true, 0, "cached=1 staged=" + staged.value);
      send_json(client_fd, {{"ok", true}, {"staged_path", staged.value}, {"is_dir", false}});
      return;
    }
    auto bytes = m->source->read_range(
        meta.value.node, 0, static_cast<std::size_t>(meta.value.node.size));
    if (!bytes.ok()) {
      int e = error_to_errno(bytes.error);
      log_rpc(op, norm.value, false, e, "err=" + bytes.error.message);
      send_json(client_fd, {{"ok", false},
                            {"errno", e},
                            {"error", bytes.error.message}});
      return;
    }
    auto put_res = ctx.cache.put(norm.value, bytes.value);
    if (!put_res.ok()) {
      log_rpc(op, norm.value, false, EIO, "err=" + put_res.error.message);
      send_json(client_fd, {{"ok", false}, {"errno", EIO}, {"error", put_res.error.message}});
      return;
    }
    log_rpc(op, norm.value, true, 0,
            "bytes=" + std::to_string(bytes.value.size()) + " staged=" + put_res.value);
    send_json(client_fd, {{"ok", true},
                          {"staged_path", put_res.value},
                          {"is_dir", false},
                          {"size", bytes.value.size()}});
    return;
  }

  if (op == "write_stage") {
    auto put_res = ctx.cache.put(norm.value, req.binary_data);
    if (!put_res.ok()) {
      log_rpc(op, norm.value, false, EIO, "err=" + put_res.error.message);
      send_json(client_fd, {{"ok", false}, {"errno", EIO}, {"error", put_res.error.message}});
      return;
    }
    log_rpc(op, norm.value, true, 0,
            "bytes=" + std::to_string(req.binary_data.size()) + " staged=" + put_res.value);
    send_json(client_fd, {{"ok", true}, {"staged_path", put_res.value}});
    return;
  }

  log_rpc(op, norm.value, false, ENOSYS, "err=unsupported_op");
  send_json(client_fd, {{"ok", false}, {"errno", ENOSYS}, {"error", "unsupported op"}});
}

}  // namespace

int main(int argc, char** argv) {
  std::string sock_path = cratebridge::vfs::kDefaultSocketPath;
  std::string settings_path = "/tmp/cratebridge-settings.json";
  std::string cache_dir = "/tmp/cratebridge-vfs-cache";
  std::string vault_path;
  std::string autounlock_path;
  bool smoke_check = false;

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--socket" && i + 1 < argc) sock_path = argv[++i];
    else if (a == "--settings" && i + 1 < argc) settings_path = argv[++i];
    else if (a == "--cache-dir" && i + 1 < argc) cache_dir = argv[++i];
    else if (a == "--vault" && i + 1 < argc) vault_path = argv[++i];
    else if (a == "--autounlock" && i + 1 < argc) autounlock_path = argv[++i];
    else if (a == "--smoke-check") smoke_check = true;
  }

  const fs::path settings_dir = fs::path(settings_path).parent_path();
  if (vault_path.empty()) {
    vault_path = (settings_dir.empty() ? fs::path(".") : settings_dir / "cratebridge.vault").string();
  }
  if (autounlock_path.empty()) {
    autounlock_path =
        (settings_dir.empty() ? fs::path(".") : settings_dir / "cratebridge.autounlock").string();
  }

  if (::nice(10) == -1 && errno != 0) {
    cratebridge::Logger::instance().log(cratebridge::LogLevel::Warn, "vfs-daemon",
                                        "nice(10) did not adjust priority");
  }
  block_nonessential_signals();
  std::signal(SIGINT, handle_term);
  std::signal(SIGTERM, handle_term);

  cratebridge::AppState state;
  state.settings_path = settings_path;
  auto loaded = cratebridge::AppSettings::load_from_file(settings_path);
  if (loaded.ok()) {
    state.settings = std::move(loaded.value);
  }
  DaemonContext ctx(std::move(state), vault_path, autounlock_path, cache_dir);

  if (smoke_check) {
    auto is_audio_name = [](const std::string& name) {
      std::string low = name;
      std::transform(low.begin(), low.end(), low.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      auto ends_with = [&](const char* ext) {
        std::size_t n = std::strlen(ext);
        return low.size() >= n && low.compare(low.size() - n, n, ext) == 0;
      };
      return ends_with(".wav") || ends_with(".aif") || ends_with(".aiff") ||
             ends_with(".flac") || ends_with(".mp3") || ends_with(".ogg");
    };

    std::cout << "smoke ping: ok mounts=" << ctx.mounts.size()
              << " vault_unlocked=" << (ctx.vault.is_unlocked() ? "yes" : "no") << "\n";
    if (!cratebridge::vfs::is_disallowed_remote_op("unlink") ||
        !cratebridge::vfs::is_disallowed_remote_op("rename")) {
      std::cerr << "smoke EROFS guard FAILED\n";
      return 1;
    }
    std::cout << "smoke ro-guard: ok (unlink/rename -> EROFS)\n";

    std::cout << "smoke list /: ";
    for (std::size_t i = 0; i < ctx.mounts.size(); ++i) {
      if (i > 0) std::cout << ", ";
      std::cout << ctx.mounts[i].folder_name;
    }
    std::cout << "\n";

    if (ctx.mounts.empty()) {
      std::cout << "smoke complete: no remote mounts configured\n";
      return 0;
    }

    DaemonMount& m = ctx.mounts[0];
    auto conn_err = ctx.ensure_connected(m);
    if (!conn_err.ok()) {
      std::cerr << "smoke connect [" << m.folder_name << "] FAILED: " << conn_err.message << "\n";
      return 1;
    }
    std::cout << "smoke connect [" << m.folder_name << "]: ok\n";

    std::string root_rel = ctx.join_subpath(m.profile, "");
    auto res = m.source->list(ctx.make_node(m, root_rel, true));
    if (!res.ok()) {
      std::cerr << "smoke list [" << m.folder_name << "] FAILED: " << res.error.message << "\n";
      return 1;
    }
    std::cout << "smoke list [" << m.folder_name << "]: ok entries=" << res.value.entries.size() << "\n";

    const cratebridge::Node* sample = nullptr;
    for (const auto& e : res.value.entries) {
      if (e.kind == cratebridge::NodeKind::File && is_audio_name(e.name)) {
        sample = &e;
        break;
      }
    }
    if (!sample) {
      for (const auto& e : res.value.entries) {
        if (e.kind == cratebridge::NodeKind::File) {
          sample = &e;
          break;
        }
      }
    }
    if (sample) {
      auto meta = m.source->stat(*sample);
      if (!meta.ok()) {
        std::cerr << "smoke stat [" << sample->name << "] FAILED: " << meta.error.message << "\n";
        return 1;
      }
      auto bytes = m.source->read_range(
          meta.value.node, 0, static_cast<std::size_t>(meta.value.node.size));
      if (!bytes.ok()) {
        std::cerr << "smoke read [" << sample->name << "] FAILED: " << bytes.error.message << "\n";
        return 1;
      }
      std::string cache_key = m.folder_name + "/" + sample->name;
      auto put_res = ctx.cache.put(cache_key, bytes.value);
      if (!put_res.ok()) {
        std::cerr << "smoke cache [" << sample->name << "] FAILED: " << put_res.error.message << "\n";
        return 1;
      }
      std::cout << "smoke open+cache [" << sample->name << "]: ok bytes="
                << bytes.value.size() << " staged=" << put_res.value << "\n";
    } else {
      std::cout << "smoke open+cache: skipped (no top-level files in mount)\n";
    }
    std::cout << "smoke-check: PASS\n";
    return 0;
  }

  ::unlink(sock_path.c_str());
  int srv_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (srv_fd < 0) {
    std::cerr << "cratebridge-daemon: socket() failed: " << std::strerror(errno) << "\n";
    return 1;
  }

  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (sock_path.size() >= sizeof(addr.sun_path)) {
    std::cerr << "cratebridge-daemon: socket path too long\n";
    ::close(srv_fd);
    return 1;
  }
  std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1);

  if (::bind(srv_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    std::cerr << "cratebridge-daemon: bind() failed: " << std::strerror(errno) << "\n";
    ::close(srv_fd);
    return 1;
  }
  ::chmod(sock_path.c_str(), 0600);
  if (::listen(srv_fd, 8) != 0) {
    std::cerr << "cratebridge-daemon: listen() failed: " << std::strerror(errno) << "\n";
    ::close(srv_fd);
    ::unlink(sock_path.c_str());
    return 1;
  }

  apply_socket_timeouts(srv_fd, 500);
  std::cout << "cratebridge-daemon listening on " << sock_path
            << " mounts=" << ctx.mounts.size()
            << " vault_unlocked=" << (ctx.vault.is_unlocked() ? "yes" : "no")
            << "\n" << std::flush;

  while (!g_stop) {
    int cfd = ::accept(srv_fd, nullptr, nullptr);
    if (cfd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
      break;
    }
    handle_client(cfd, ctx);
    ::close(cfd);
  }

  ::close(srv_fd);
  ::unlink(sock_path.c_str());
  return 0;
}
