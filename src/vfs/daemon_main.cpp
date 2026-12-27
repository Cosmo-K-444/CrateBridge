#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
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
             const std::string& detail = {}, bool flush_now = true) {
  std::cerr << "rpc op=" << op << " path=" << path << " ok=" << (ok ? 1 : 0)
            << " errno=" << err_no;
  if (!detail.empty()) {
    std::cerr << " " << detail;
  }
  std::cerr << "\n";
  if (flush_now) {
    std::cerr << std::flush;
  }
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

  struct MetaCacheEntry {
    bool exists = false;
    bool is_dir = false;
    std::uint64_t size = 0;
    std::int64_t mtime = 0;
    std::chrono::steady_clock::time_point expires_at{};
  };
  static constexpr auto kMetaCacheTtl = std::chrono::seconds(20);
  static constexpr auto kMetaNegativeTtl = std::chrono::seconds(4);
  static constexpr std::size_t kMetaCacheMaxEntries = 4096;
  std::unordered_map<std::string, MetaCacheEntry> meta_cache;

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

  void meta_clear() { meta_cache.clear(); }

  void meta_sweep_if_full(std::chrono::steady_clock::time_point now) {
    if (meta_cache.size() < kMetaCacheMaxEntries) return;
    for (auto it = meta_cache.begin(); it != meta_cache.end();) {
      if (now >= it->second.expires_at) {
        it = meta_cache.erase(it);
      } else {
        ++it;
      }
    }
    while (meta_cache.size() >= kMetaCacheMaxEntries) {
      meta_cache.erase(meta_cache.begin());
    }
  }

  void meta_put(const std::string& norm_path, bool is_dir,
                std::uint64_t size, std::int64_t mtime) {
    auto now = std::chrono::steady_clock::now();
    auto it = meta_cache.find(norm_path);
    if (it == meta_cache.end()) {
      meta_sweep_if_full(now);
    }
    meta_cache[norm_path] = MetaCacheEntry{
        true, is_dir, size, mtime, now + kMetaCacheTtl};
  }

  void meta_put_missing(const std::string& norm_path) {
    auto now = std::chrono::steady_clock::now();
    auto it = meta_cache.find(norm_path);
    if (it == meta_cache.end()) {
      meta_sweep_if_full(now);
    }
    meta_cache[norm_path] = MetaCacheEntry{
        false, false, 0, 0, now + kMetaNegativeTtl};
  }

  bool meta_get(const std::string& norm_path, bool& out_exists,
                MetaCacheEntry& out_entry) {
    auto it = meta_cache.find(norm_path);
    if (it == meta_cache.end()) return false;
    auto now = std::chrono::steady_clock::now();
    if (now >= it->second.expires_at) {
      meta_cache.erase(it);
      return false;
    }
    out_exists = it->second.exists;
    out_entry = it->second;
    return true;
  }

  void build_mount_table() {
    meta_clear();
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

  if (op == "open" || op == "upload_file") {
    apply_socket_timeouts(client_fd, cratebridge::vfs::kVfsOpenTimeoutMs);
  }

  if (op == "eject") {
    std::size_t disconnected = 0;
    for (auto& m : ctx.mounts) {
      if (m.source) {
        m.source->disconnect();
        m.source.reset();
        ++disconnected;
      }
      m.connected = false;
    }
    ctx.meta_clear();
    ctx.cache.clear();
    log_rpc(op, "", true, 0, "disconnected=" + std::to_string(disconnected));
    send_json(client_fd, {{"ok", true}, {"disconnected", disconnected}});
    return;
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
        ctx.meta_put(m.folder_name, true, 0, 0);
        arr.push_back({{"name", m.folder_name},
                       {"is_dir", true},
                       {"label", m.profile.label},
                       {"share", m.profile.share},
                       {"subpath", m.profile.subpath},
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
      const bool is_d = (e.kind == cratebridge::NodeKind::Directory);
      const std::string child_rel = norm.value.empty() ? e.name : (norm.value + "/" + e.name);
      ctx.meta_put(child_rel, is_d, is_d ? 0 : e.size, e.modified_unix);
      arr.push_back({{"name", e.name},
                     {"is_dir", is_d},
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
    DaemonContext::MetaCacheEntry cached_meta;
    bool cached_exists = false;
    bool have_cached_meta = ctx.meta_get(norm.value, cached_exists, cached_meta);

    auto staged = ctx.cache.lookup(norm.value);
    if (staged.ok() && op == "open") {
      nlohmann::json resp = {{"ok", true}, {"staged_path", staged.value}, {"is_dir", false}};
      if (have_cached_meta && cached_exists && !cached_meta.is_dir) {
        resp["size"] = cached_meta.size;
        resp["mtime"] = cached_meta.mtime;
      }
      log_rpc(op, norm.value, true, 0, "cached=1 staged=" + staged.value);
      send_json(client_fd, resp);
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m) {
      ctx.meta_put_missing(norm.value);
      log_rpc(op, norm.value, false, ENOENT, "err=unknown_mount");
      send_json(client_fd, {{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    if (rel_inside.empty()) {
      ctx.meta_put(norm.value, true, 0, 0);
      log_rpc(op, norm.value, true, 0, "is_dir=1 bytes=0", op != "stat");
      send_json(client_fd, {{"ok", true}, {"is_dir", true}, {"size", 0}, {"mtime", 0}});
      return;
    }

    if (have_cached_meta && !cached_exists) {
      log_rpc(op, norm.value, false, ENOENT, "mcache=hit", op != "stat");
      send_json(client_fd, {{"ok", false}, {"errno", ENOENT}, {"error", "Not found"}});
      return;
    }

    if (op == "stat" && have_cached_meta && cached_exists) {
      log_rpc(op, norm.value, true, 0,
              std::string("mcache=1 is_dir=") + (cached_meta.is_dir ? "1" : "0") +
                  " bytes=" + std::to_string(cached_meta.size),
              false);
      send_json(client_fd, {{"ok", true},
                            {"is_dir", cached_meta.is_dir},
                            {"size", cached_meta.is_dir ? 0 : cached_meta.size},
                            {"mtime", cached_meta.mtime}});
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

    cratebridge::Node target_node;
    bool is_dir = false;
    std::uint64_t file_size = 0;
    std::int64_t file_mtime = 0;

    if (op == "open" && have_cached_meta && cached_exists) {
      is_dir = cached_meta.is_dir;
      file_size = cached_meta.size;
      file_mtime = cached_meta.mtime;
      target_node = ctx.make_node(*m, remote_rel, is_dir);
      target_node.size = file_size;
      target_node.modified_unix = file_mtime;
    } else {
      auto meta = m->source->stat(ctx.make_node(*m, remote_rel, false));
      if (!meta.ok()) {
        int e = error_to_errno(meta.error);
        if (e == ENOENT) ctx.meta_put_missing(norm.value);
        log_rpc(op, norm.value, false, e, "err=" + meta.error.message);
        send_json(client_fd, {{"ok", false},
                              {"errno", e},
                              {"error", meta.error.message}});
        return;
      }
      target_node = meta.value.node;
      is_dir = (target_node.kind == cratebridge::NodeKind::Directory);
      file_size = is_dir ? 0 : target_node.size;
      file_mtime = target_node.modified_unix;
      ctx.meta_put(norm.value, is_dir, file_size, file_mtime);
    }

    if (is_dir) {
      log_rpc(op, norm.value, true, 0, "is_dir=1 bytes=0", op != "stat");
      send_json(client_fd, {{"ok", true},
                            {"is_dir", true},
                            {"size", 0},
                            {"mtime", file_mtime}});
      return;
    }
    if (op == "stat") {
      log_rpc(op, norm.value, true, 0,
              "is_dir=0 bytes=" + std::to_string(file_size), false);
      send_json(client_fd, {{"ok", true},
                            {"is_dir", false},
                            {"size", file_size},
                            {"mtime", file_mtime}});
      return;
    }
    if (staged.ok()) {
      log_rpc(op, norm.value, true, 0, "cached=1 staged=" + staged.value);
      send_json(client_fd, {{"ok", true},
                            {"staged_path", staged.value},
                            {"is_dir", false},
                            {"size", file_size},
                            {"mtime", file_mtime}});
      return;
    }
    auto put_res = ctx.cache.put_stream(
        norm.value, file_size,
        [&](const std::string& temp_path) {
          return m->source->read_to_file(target_node, temp_path, file_size);
        });
    if (!put_res.ok()) {
      int e = error_to_errno(put_res.error);
      log_rpc(op, norm.value, false, e, "err=" + put_res.error.message);
      send_json(client_fd, {{"ok", false},
                            {"errno", e},
                            {"error", put_res.error.message}});
      return;
    }
    std::error_code sz_ec;
    const std::uint64_t staged_bytes =
        static_cast<std::uint64_t>(fs::file_size(put_res.value, sz_ec));
    const std::uint64_t reported_size = sz_ec ? file_size : staged_bytes;
    ctx.meta_put(norm.value, false, reported_size, file_mtime);
    log_rpc(op, norm.value, true, 0,
            "stream=1 bytes=" + std::to_string(reported_size) + " staged=" + put_res.value);
    send_json(client_fd, {{"ok", true},
                          {"staged_path", put_res.value},
                          {"is_dir", false},
                          {"size", reported_size},
                          {"mtime", file_mtime}});
    return;
  }

  if (op == "mkdir") {
    if (norm.value.empty()) {
      send_json(client_fd, {{"ok", false}, {"errno", EEXIST}, {"error", "root exists"}});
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
      send_json(client_fd, {{"ok", true}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_json(client_fd, {{"ok", false}, {"errno", e}, {"error", conn_err.message}});
      return;
    }
    std::string full_rel = ctx.join_subpath(m->profile, rel_inside);
    auto slash = full_rel.rfind('/');
    std::string parent_rel = (slash == std::string::npos) ? "" : full_rel.substr(0, slash);
    std::string dir_name = (slash == std::string::npos) ? full_rel : full_rel.substr(slash + 1);
    auto mk_err = m->source->create_directory(ctx.make_node(*m, parent_rel, true), dir_name);
    if (!mk_err.ok()) {
      int e = error_to_errno(mk_err);
      log_rpc(op, norm.value, false, e, "err=" + mk_err.message);
      send_json(client_fd, {{"ok", false}, {"errno", e}, {"error", mk_err.message}});
      return;
    }
    std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
    ctx.meta_put(norm.value, true, 0, now_ts);
    log_rpc(op, norm.value, true, 0, "mkdir=1");
    send_json(client_fd, {{"ok", true}});
    return;
  }

  if (op == "upload_file") {
    std::string local_path = j.value("local_path", std::string{});
    bool overwrite = j.value("overwrite", true);
    bool remove_local = j.value("remove_local", false);
    if (local_path.rfind("/tmp/cratebridge-", 0) != 0 ||
        local_path.find("..") != std::string::npos) {
      log_rpc(op, norm.value, false, EINVAL, "err=invalid_local_path");
      send_json(client_fd, {{"ok", false}, {"errno", EINVAL}, {"error", "invalid local staging path"}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m || rel_inside.empty()) {
      log_rpc(op, norm.value, false, ENOENT, "err=invalid_target");
      send_json(client_fd, {{"ok", false}, {"errno", ENOENT}, {"error", "invalid upload target"}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_json(client_fd, {{"ok", false}, {"errno", e}, {"error", conn_err.message}});
      return;
    }
    std::string full_rel = ctx.join_subpath(m->profile, rel_inside);
    auto slash = full_rel.rfind('/');
    std::string parent_rel = (slash == std::string::npos) ? "" : full_rel.substr(0, slash);
    std::string fname = (slash == std::string::npos) ? full_rel : full_rel.substr(slash + 1);
    auto up_err = m->source->upload_from_file(ctx.make_node(*m, parent_rel, true),
                                              fname, local_path, overwrite);
    if (!up_err.ok()) {
      int e = error_to_errno(up_err);
      log_rpc(op, norm.value, false, e, "err=" + up_err.message);
      send_json(client_fd, {{"ok", false}, {"errno", e}, {"error", up_err.message}});
      return;
    }
    std::error_code sz_ec;
    std::uint64_t fsz = static_cast<std::uint64_t>(fs::file_size(local_path, sz_ec));
    if (sz_ec) fsz = 0;
    std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
    ctx.cache.invalidate(norm.value);
    ctx.meta_put(norm.value, false, fsz, now_ts);
    if (remove_local) {
      std::error_code rm_ec;
      fs::remove(local_path, rm_ec);
    }
    log_rpc(op, norm.value, true, 0, "upload=1 bytes=" + std::to_string(fsz));
    send_json(client_fd, {{"ok", true}, {"size", fsz}, {"mtime", now_ts}});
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

    bool all_ok = true;
    bool tested_sample = false;
    for (std::size_t mi = 0; mi < ctx.mounts.size(); ++mi) {
      DaemonMount& m = ctx.mounts[mi];
      auto conn_err = ctx.ensure_connected(m);
      if (!conn_err.ok()) {
        std::cerr << "smoke connect [" << m.folder_name << "] FAILED: " << conn_err.message << "\n";
        all_ok = false;
        continue;
      }
      std::cout << "smoke connect [" << m.folder_name << "]: ok\n";

      std::string root_rel = ctx.join_subpath(m.profile, "");
      auto res = m.source->list(ctx.make_node(m, root_rel, true));
      if (!res.ok()) {
        std::cerr << "smoke list [" << m.folder_name << "] FAILED: " << res.error.message << "\n";
        all_ok = false;
        continue;
      }
      std::cout << "smoke list [" << m.folder_name << "]: ok entries=" << res.value.entries.size() << "\n";

      if (!tested_sample) {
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
          tested_sample = true;
          auto meta = m.source->stat(*sample);
          if (!meta.ok()) {
            std::cerr << "smoke stat [" << sample->name << "] FAILED: " << meta.error.message << "\n";
            all_ok = false;
            continue;
          }
          std::cout << "smoke stat [" << sample->name << "]: ok size=" << meta.value.node.size << "\n";
          auto bytes = m.source->read_range(
              meta.value.node, 0, static_cast<std::size_t>(meta.value.node.size));
          if (!bytes.ok()) {
            std::cerr << "smoke read [" << sample->name << "] FAILED: " << bytes.error.message << "\n";
            all_ok = false;
            continue;
          }
          std::string cache_key = m.folder_name + "/" + sample->name;
          auto put_res = ctx.cache.put(cache_key, bytes.value);
          if (!put_res.ok()) {
            std::cerr << "smoke cache [" << sample->name << "] FAILED: " << put_res.error.message << "\n";
            all_ok = false;
            continue;
          }
          std::cout << "smoke open+cache [" << sample->name << "]: ok bytes="
                    << bytes.value.size() << " staged=" << put_res.value << "\n";
        }
      }
    }
    if (!tested_sample) {
      std::cout << "smoke open+cache: skipped (no top-level files in any mount)\n";
    }
    std::cout << "smoke-check: " << (all_ok ? "PASS" : "FAIL") << "\n";
    return all_ok ? 0 : 1;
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
