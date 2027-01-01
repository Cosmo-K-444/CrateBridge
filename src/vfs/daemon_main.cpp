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
#include <fcntl.h>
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
#include "core/tag_store.hpp"
#include "local/local_source.hpp"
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

struct FavoriteItem {
  std::string display_name;
  cratebridge::FavoriteEntry entry;
  std::size_t smb_mount_idx = static_cast<std::size_t>(-1);
  bool is_local = false;
};

struct FavoriteGroup {
  std::string folder_name;
  std::vector<FavoriteItem> items;
  std::map<std::string, std::size_t> by_item;
};

struct ResolvedFavorite {
  enum class Kind { NotFound, Root, Group, Item };
  Kind kind = Kind::NotFound;
  FavoriteGroup* group = nullptr;
  FavoriteItem* item = nullptr;
  std::string sub_rel;
};

bool profiles_equal(const std::vector<cratebridge::SourceProfile>& a,
                    const std::vector<cratebridge::SourceProfile>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].id != b[i].id ||
        a[i].kind != b[i].kind ||
        a[i].label != b[i].label ||
        a[i].host != b[i].host ||
        a[i].share != b[i].share ||
        a[i].subpath != b[i].subpath ||
        a[i].username != b[i].username ||
        a[i].guest != b[i].guest ||
        a[i].secret_vault_key != b[i].secret_vault_key) {
      return false;
    }
  }
  return true;
}

bool favorites_equal(const std::vector<cratebridge::FavoriteEntry>& a,
                     const std::vector<cratebridge::FavoriteEntry>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].is_local != b[i].is_local ||
        a[i].source_key != b[i].source_key ||
        a[i].profile_id != b[i].profile_id ||
        a[i].local_root != b[i].local_root ||
        a[i].node_id != b[i].node_id ||
        a[i].name != b[i].name ||
        a[i].is_dir != b[i].is_dir) {
      return false;
    }
  }
  return true;
}

std::int64_t file_time_to_unix_sec(const fs::file_time_type& ft) {
  using namespace std::chrono;
  auto sctp = time_point_cast<system_clock::duration>(
      ft - fs::file_time_type::clock::now() + system_clock::now());
  return duration_cast<seconds>(sctp.time_since_epoch()).count();
}

bool fsync_fd_and_close(int fd) {
  bool ok = (::fsync(fd) == 0);
  ::close(fd);
  return ok;
}

bool copy_staged_to_local_atomic(const std::string& src_path,
                                 const std::string& dst_path,
                                 bool overwrite,
                                 std::uint64_t& out_size,
                                 int& out_errno) {
  std::error_code ec;
  if (!overwrite && fs::exists(dst_path, ec)) {
    out_errno = EEXIST;
    return false;
  }
  fs::path parent = fs::path(dst_path).parent_path();
  if (!parent.empty()) {
    fs::create_directories(parent, ec);
    if (ec) {
      out_errno = EIO;
      return false;
    }
  }
  std::uint64_t expected = static_cast<std::uint64_t>(fs::file_size(src_path, ec));
  if (ec) {
    out_errno = ENOENT;
    return false;
  }
  std::string tmp_path = dst_path + ".cb_tmp";
  int in_fd = ::open(src_path.c_str(), O_RDONLY);
  if (in_fd < 0) {
    out_errno = errno;
    return false;
  }
  int out_fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (out_fd < 0) {
    out_errno = errno;
    ::close(in_fd);
    return false;
  }
  char buf[65536];
  while (true) {
    ssize_t r = ::read(in_fd, buf, sizeof(buf));
    if (r == 0) break;
    if (r < 0) {
      out_errno = errno;
      ::close(in_fd);
      ::close(out_fd);
      ::unlink(tmp_path.c_str());
      return false;
    }
    ssize_t off = 0;
    while (off < r) {
      ssize_t w = ::write(out_fd, buf + off, static_cast<std::size_t>(r - off));
      if (w <= 0) {
        out_errno = (w < 0) ? errno : EIO;
        ::close(in_fd);
        ::close(out_fd);
        ::unlink(tmp_path.c_str());
        return false;
      }
      off += w;
    }
  }
  ::close(in_fd);
  if (!fsync_fd_and_close(out_fd)) {
    out_errno = errno;
    ::unlink(tmp_path.c_str());
    return false;
  }
  std::uint64_t copied = static_cast<std::uint64_t>(fs::file_size(tmp_path, ec));
  if (ec || copied != expected) {
    out_errno = EIO;
    ::unlink(tmp_path.c_str());
    return false;
  }
  if (::rename(tmp_path.c_str(), dst_path.c_str()) != 0) {
    out_errno = errno;
    ::unlink(tmp_path.c_str());
    return false;
  }
  out_size = copied;
  out_errno = 0;
  return true;
}

struct DaemonContext {
  cratebridge::AppState state;
  cratebridge::SourceRegistry registry;
  cratebridge::CredentialVault vault;
  cratebridge::vfs::StagingCache cache;
  std::vector<DaemonMount> mounts;
  std::map<std::string, std::size_t> by_folder;
  std::vector<FavoriteGroup> favorite_groups;
  std::map<std::string, std::size_t> fav_group_by_folder;
  std::vector<FavoriteItem> favorite_flat_items;
  std::map<std::string, std::size_t> fav_flat_by_name;
  std::uint64_t favorites_gen = 1;
  bool has_settings_mtime = false;
  fs::file_time_type settings_mtime{};
  std::uintmax_t settings_size = 0;
  bool has_tags_mtime = false;
  fs::file_time_type tags_mtime{};
  std::uintmax_t tags_size = 0;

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
    record_settings_stat();
    build_mount_table();
    build_favorites_table();
  }

  void record_settings_stat() {
    if (!state.settings_path.empty()) {
      std::error_code ec;
      auto mt = fs::last_write_time(state.settings_path, ec);
      auto sz = ec ? 0 : fs::file_size(state.settings_path, ec);
      if (!ec) {
        settings_mtime = mt;
        settings_size = sz;
        has_settings_mtime = true;
      } else {
        has_settings_mtime = false;
      }
    }
    if (!state.tags_path.empty()) {
      std::error_code ec;
      auto mt = fs::last_write_time(state.tags_path, ec);
      auto sz = ec ? 0 : fs::file_size(state.tags_path, ec);
      if (!ec) {
        tags_mtime = mt;
        tags_size = sz;
        has_tags_mtime = true;
      } else {
        has_tags_mtime = false;
      }
    }
  }

  void meta_clear_favorites() {
    for (auto it = meta_cache.begin(); it != meta_cache.end();) {
      if (cratebridge::vfs::is_favorites_path(it->first)) {
        it = meta_cache.erase(it);
      } else {
        ++it;
      }
    }
  }

  void reload_favorites_if_changed() {
    bool fav_changed = false;
    bool mounts_changed = false;
    if (!state.settings_path.empty()) {
      std::error_code ec;
      auto mt = fs::last_write_time(state.settings_path, ec);
      auto sz = ec ? 0 : fs::file_size(state.settings_path, ec);
      if (!ec && (!has_settings_mtime || mt != settings_mtime || sz != settings_size)) {
        settings_mtime = mt;
        settings_size = sz;
        has_settings_mtime = true;
        auto loaded = cratebridge::AppSettings::load_from_file(state.settings_path);
        if (loaded.ok()) {
          state.settings.vault_dont_ask_again = loaded.value.vault_dont_ask_again;
          if (!profiles_equal(state.settings.profiles, loaded.value.profiles)) {
            state.settings.profiles = std::move(loaded.value.profiles);
            mounts_changed = true;
          }
          if (!favorites_equal(state.settings.favorites, loaded.value.favorites)) {
            state.settings.favorites = std::move(loaded.value.favorites);
            fav_changed = true;
          }
        }
      }
    }
    if (!vault.is_unlocked() && state.settings.vault_dont_ask_again && vault.is_dont_ask_again_enabled()) {
      if (vault.try_auto_unlock().ok()) {
        mounts_changed = true;
      }
    }
    if (mounts_changed) {
      for (auto& m : mounts) {
        if (m.source) {
          m.source->disconnect();
          m.source.reset();
        }
        m.connected = false;
      }
      build_mount_table();
      fav_changed = true;
      cratebridge::Logger::instance().log(
          cratebridge::LogLevel::Info, "vfs-daemon",
          "reloaded mount profiles count=" + std::to_string(mounts.size()) +
              " vault_unlocked=" + (vault.is_unlocked() ? "yes" : "no"));
    }
    if (!state.tags_path.empty()) {
      std::error_code ec;
      auto mt = fs::last_write_time(state.tags_path, ec);
      auto sz = ec ? 0 : fs::file_size(state.tags_path, ec);
      if (!ec && (!has_tags_mtime || mt != tags_mtime || sz != tags_size)) {
        tags_mtime = mt;
        tags_size = sz;
        has_tags_mtime = true;
        auto tloaded = cratebridge::TagStore::load_from_file(state.tags_path);
        if (tloaded.ok()) {
          state.tags = std::move(tloaded.value);
          fav_changed = true;
        }
      }
    }
    if (fav_changed) {
      ++favorites_gen;
      build_favorites_table();
      meta_clear_favorites();
      cratebridge::Logger::instance().log(
          cratebridge::LogLevel::Info, "vfs-daemon",
          "reloaded favorites/tags gen=" + std::to_string(favorites_gen));
    }
  }

  void build_favorites_table() {
    favorite_groups.clear();
    fav_group_by_folder.clear();
    favorite_flat_items.clear();
    fav_flat_by_name.clear();

    struct PendingFav {
      cratebridge::FavoriteEntry entry;
      std::size_t smb_idx = static_cast<std::size_t>(-1);
      bool is_local = false;
      std::string group_key;
      std::string mount_label;
    };
    std::map<std::string, std::vector<PendingFav>> by_mount;
    std::vector<std::string> group_order;

    for (const auto& f : state.settings.favorites) {
      if (f.name.empty() || f.node_id.empty()) continue;
      PendingFav pf;
      pf.entry = f;
      pf.is_local = f.is_local;
      if (f.is_local) {
        if (f.local_root.empty()) continue;
        pf.group_key = "local:" + f.local_root;
        std::string raw_mount = (f.local_root == "/storage" || f.local_root == "/nvme")
                                    ? std::string("User")
                                    : ((f.local_root == "/synths")
                                           ? std::string("System")
                                           : fs::path(f.local_root).filename().string());
        if (raw_mount.empty()) raw_mount = "local";
        pf.mount_label = cratebridge::vfs::normalize_favorites_mount_label(raw_mount);
        if (pf.mount_label.empty()) pf.mount_label = "local";
      } else {
        if (f.profile_id.empty()) continue;
        pf.group_key = "smb:" + f.profile_id;
        for (std::size_t i = 0; i < mounts.size(); ++i) {
          if (mounts[i].profile.id == f.profile_id) {
            pf.smb_idx = i;
            pf.mount_label = cratebridge::vfs::normalize_favorites_mount_label(
                mounts[i].folder_name);
            break;
          }
        }
        if (pf.smb_idx == static_cast<std::size_t>(-1)) {
          continue;  // Skip favorites referencing removed/unknown SMB profile.
        }
      }
      if (by_mount.find(pf.group_key) == by_mount.end()) {
        group_order.push_back(pf.group_key);
      }
      by_mount[pf.group_key].push_back(std::move(pf));
    }

    // Flatten ALL favorited items directly at Favorites/<item> (prefixing
    // "<mount_label> - <item>" on name collisions). Tag folders remain grouped below.
    std::map<std::string, int> name_counts;
    for (const auto& gkey : group_order) {
      for (const auto& pf : by_mount[gkey]) {
        std::string base = cratebridge::vfs::sanitize_favorites_segment(pf.entry.name);
        if (base.empty()) base = "item";
        ++name_counts[base];
      }
    }

    std::vector<std::string> used_top_names;
    for (const auto& gkey : group_order) {
      for (const auto& pf : by_mount[gkey]) {
        std::string base = cratebridge::vfs::sanitize_favorites_segment(pf.entry.name);
        if (base.empty()) base = "item";
        const bool collides = (name_counts[base] > 1);
        std::string raw_flat = collides ? (pf.mount_label + " - " + base) : base;
        std::string dname = cratebridge::vfs::make_unique_favorites_name(
            raw_flat, used_top_names, !pf.entry.is_dir);
        used_top_names.push_back(dname);
        FavoriteItem fi;
        fi.display_name = dname;
        fi.entry = pf.entry;
        fi.smb_mount_idx = pf.smb_idx;
        fi.is_local = pf.is_local;
        fav_flat_by_name[dname] = favorite_flat_items.size();
        favorite_flat_items.push_back(std::move(fi));
      }
    }

    // 3. Non-empty tag folders: Favorites/#<TagName>/<Sample> (hide empty tag folders).
    const auto drives = cratebridge::LocalSource::discover_drives();
    for (const auto& tf : state.tags.list_non_empty_tag_folders()) {
      std::vector<FavoriteItem> resolved_items;
      std::vector<std::string> item_names;
      for (const auto& s : tf.samples) {
        FavoriteItem fi;
        fi.is_local = s.is_local;
        fi.entry.is_local = s.is_local;
        fi.entry.source_key = s.source_key;
        fi.entry.node_id = s.rel_path;
        fi.entry.name = s.name;
        fi.entry.is_dir = s.is_dir;

        if (s.is_local) {
          std::string resolved_root = s.last_local_root;
          for (const auto& d : drives) {
            if ((!s.last_local_root.empty() && d.mount_path == s.last_local_root) ||
                (!s.drive_label.empty() && d.label == s.drive_label)) {
              resolved_root = d.mount_path;
              break;
            }
          }
          std::error_code ec;
          if (resolved_root.empty() || !fs::exists(resolved_root, ec)) continue;
          fi.entry.local_root = resolved_root;
        } else {
          std::size_t smb_idx = static_cast<std::size_t>(-1);
          for (std::size_t i = 0; i < mounts.size(); ++i) {
            if (cratebridge::TagStore::make_smb_source_key(
                    mounts[i].profile.host, mounts[i].profile.share) == s.source_key) {
              smb_idx = i;
              break;
            }
          }
          if (smb_idx == static_cast<std::size_t>(-1) && !s.share.empty()) {
            std::string sl = s.share;
            std::transform(sl.begin(), sl.end(), sl.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            for (std::size_t i = 0; i < mounts.size(); ++i) {
              std::string ml = mounts[i].profile.share;
              std::transform(ml.begin(), ml.end(), ml.begin(),
                             [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
              if (ml == sl) {
                smb_idx = i;
                break;
              }
            }
          }
          if (smb_idx == static_cast<std::size_t>(-1)) continue;
          fi.smb_mount_idx = smb_idx;
          fi.entry.profile_id = mounts[smb_idx].profile.id;
        }

        std::string dname = cratebridge::vfs::make_unique_favorites_name(
            s.name, item_names, !s.is_dir);
        item_names.push_back(dname);
        fi.display_name = dname;
        resolved_items.push_back(std::move(fi));
      }
      if (resolved_items.empty()) continue;

      std::string tfolder = cratebridge::vfs::make_unique_favorites_tag_folder(
          tf.folder_name, used_top_names);
      used_top_names.push_back(tfolder);
      FavoriteGroup fg;
      fg.folder_name = tfolder;
      for (auto& fi : resolved_items) {
        fg.by_item[fi.display_name] = fg.items.size();
        fg.items.push_back(std::move(fi));
      }
      fav_group_by_folder[tfolder] = favorite_groups.size();
      favorite_groups.push_back(std::move(fg));
    }
  }

  bool has_any_favorites() const {
    return !favorite_groups.empty() || !favorite_flat_items.empty();
  }

  ResolvedFavorite resolve_favorite(const std::string& norm_path) {
    ResolvedFavorite res;
    if (!cratebridge::vfs::is_favorites_path(norm_path)) return res;
    if (norm_path == cratebridge::vfs::kFavoritesFolderName) {
      res.kind = ResolvedFavorite::Kind::Root;
      return res;
    }
    std::string rest = norm_path.substr(std::strlen(cratebridge::vfs::kFavoritesFolderName) + 1);
    auto s1 = rest.find('/');
    std::string head = (s1 == std::string::npos) ? rest : rest.substr(0, s1);

    // Check flattened single-item favorites first.
    auto fit = fav_flat_by_name.find(head);
    if (fit != fav_flat_by_name.end()) {
      res.kind = ResolvedFavorite::Kind::Item;
      res.item = &favorite_flat_items[fit->second];
      res.sub_rel = (s1 == std::string::npos) ? std::string{} : rest.substr(s1 + 1);
      return res;
    }

    auto git = fav_group_by_folder.find(head);
    if (git == fav_group_by_folder.end()) return res;
    FavoriteGroup* fg = &favorite_groups[git->second];
    if (s1 == std::string::npos) {
      res.kind = ResolvedFavorite::Kind::Group;
      res.group = fg;
      return res;
    }
    std::string after_g = rest.substr(s1 + 1);
    auto s2 = after_g.find('/');
    std::string iname = (s2 == std::string::npos) ? after_g : after_g.substr(0, s2);
    auto iit = fg->by_item.find(iname);
    if (iit == fg->by_item.end()) return res;
    res.kind = ResolvedFavorite::Kind::Item;
    res.group = fg;
    res.item = &fg->items[iit->second];
    res.sub_rel = (s2 == std::string::npos) ? std::string{} : after_g.substr(s2 + 1);
    return res;
  }

  cratebridge::Result<std::string> resolve_local_fav_path(const FavoriteItem& fi,
                                                          const std::string& sub_rel) const {
    auto base_norm = cratebridge::normalize_relative_path(fi.entry.node_id);
    if (!base_norm.ok()) return base_norm;
    std::string rel = base_norm.value;
    if (!sub_rel.empty()) {
      if (!fi.entry.is_dir) {
        return cratebridge::Result<std::string>::failure(
            cratebridge::Error::make(cratebridge::ErrorCode::InvalidPath, "Not a directory"));
      }
      auto sub_norm = cratebridge::normalize_relative_path(sub_rel);
      if (!sub_norm.ok()) return sub_norm;
      if (!sub_norm.value.empty()) {
        rel = rel.empty() ? sub_norm.value : (rel + "/" + sub_norm.value);
      }
    }
    std::error_code ec;
    fs::path canon_root = fs::weakly_canonical(fi.entry.local_root, ec);
    if (ec) {
      return cratebridge::Result<std::string>::failure(
          cratebridge::Error::make(cratebridge::ErrorCode::NotFound, "Local root unavailable"));
    }
    fs::path full = rel.empty() ? canon_root : (canon_root / rel);
    fs::path canon = fs::weakly_canonical(full, ec);
    if (ec || !cratebridge::is_within_root(canon_root.string(), canon.string())) {
      return cratebridge::Result<std::string>::failure(
          cratebridge::Error::make(cratebridge::ErrorCode::InvalidPath, "Path escapes local root"));
    }
    return cratebridge::Result<std::string>::success(canon.string());
  }

  void meta_clear() { meta_cache.clear(); }

  void meta_erase(const std::string& norm_path) {
    meta_cache.erase(norm_path);
    const std::string prefix = norm_path + "/";
    for (auto it = meta_cache.begin(); it != meta_cache.end();) {
      if (it->first.compare(0, prefix.size(), prefix) == 0) {
        it = meta_cache.erase(it);
      } else {
        ++it;
      }
    }
  }

  bool is_local_root_writable(const std::string& local_root) const {
    if (local_root.empty()) return false;
    for (const auto& d : cratebridge::LocalSource::discover_drives(true)) {
      if (d.mount_path == local_root) return d.present && !d.read_only;
    }
    return ::access(local_root.c_str(), W_OK) == 0;
  }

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
    mounts.clear();
    by_folder.clear();
    meta_clear();
    std::set<std::string> used;
    for (std::size_t i = 0; i < state.settings.profiles.size(); ++i) {
      const auto& p = state.settings.profiles[i];
      if (p.kind != cratebridge::SourceKind::Smb) {
        continue;
      }
      std::string base = cratebridge::vfs::format_mount_folder_name(p.label, p.share, p.subpath);
      if (base.empty()) {
        base = sanitize_folder_name(p.id);
      }
      if (base.empty()) {
        base = "profile_" + std::to_string(i + 1);
      }
      std::string folder = base;
      std::size_t suffix = 2;
      while (used.count(folder) > 0) {
        folder = base + "_" + std::to_string(suffix++);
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

  auto send_reply = [&](nlohmann::json payload) {
    payload["favorites_gen"] = ctx.favorites_gen;
    send_json(client_fd, payload);
  };

  if (op == "ping") {
    ctx.reload_favorites_if_changed();
    log_rpc(op, path, true, 0, "mounts=" + std::to_string(ctx.mounts.size()));
    send_reply({{"ok", true},
                {"profiles", ctx.mounts.size()},
                {"vault_unlocked", ctx.vault.is_unlocked()}});
    return;
  }

  auto norm = cratebridge::normalize_relative_path(path);
  if (!norm.ok()) {
    log_rpc(op, path, false, EINVAL, "err=" + norm.error.message);
    send_reply({{"ok", false}, {"errno", EINVAL}, {"error", norm.error.message}});
    return;
  }

  const bool is_fav = cratebridge::vfs::is_favorites_path(norm.value);
  if (is_fav || (op == "list" && norm.value.empty())) {
    ctx.reload_favorites_if_changed();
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
      if (ctx.has_any_favorites()) {
        ctx.meta_put(cratebridge::vfs::kFavoritesFolderName, true, 0, 0);
        arr.push_back({{"name", cratebridge::vfs::kFavoritesFolderName},
                       {"is_dir", true},
                       {"label", cratebridge::vfs::kFavoritesFolderName},
                       {"virtual", true}});
      }
      log_rpc(op, norm.value, true, 0, "entries=" + std::to_string(arr.size()));
      send_reply({{"ok", true}, {"entries", arr}});
      return;
    }
    if (is_fav) {
      auto rf = ctx.resolve_favorite(norm.value);
      if (rf.kind == ResolvedFavorite::Kind::Root) {
        for (const auto& fg : ctx.favorite_groups) {
          std::string child_rel = std::string(cratebridge::vfs::kFavoritesFolderName) + "/" + fg.folder_name;
          ctx.meta_put(child_rel, true, 0, 0);
          arr.push_back({{"name", fg.folder_name}, {"is_dir", true}, {"size", 0}, {"mtime", 0}});
        }
        for (const auto& fi : ctx.favorite_flat_items) {
          std::string child_rel = std::string(cratebridge::vfs::kFavoritesFolderName) + "/" + fi.display_name;
          std::uint64_t fsz = 0;
          std::int64_t fmt = 0;
          if (!fi.entry.is_dir && fi.is_local) {
            auto lp = ctx.resolve_local_fav_path(fi, "");
            std::error_code ec;
            if (lp.ok() && fs::exists(lp.value, ec)) {
              fsz = static_cast<std::uint64_t>(fs::file_size(lp.value, ec));
              fmt = file_time_to_unix_sec(fs::last_write_time(lp.value, ec));
            }
          }
          ctx.meta_put(child_rel, fi.entry.is_dir, fi.entry.is_dir ? 0 : fsz, fmt);
          arr.push_back({{"name", fi.display_name}, {"is_dir", fi.entry.is_dir},
                         {"size", fsz}, {"mtime", fmt}});
        }
        send_reply({{"ok", true}, {"entries", arr}});
        return;
      }
      if (rf.kind == ResolvedFavorite::Kind::Group && rf.group) {
        for (const auto& fi : rf.group->items) {
          std::string child_rel = norm.value + "/" + fi.display_name;
          std::uint64_t fsz = 0;
          std::int64_t fmt = 0;
          if (!fi.entry.is_dir && fi.is_local) {
            auto lp = ctx.resolve_local_fav_path(fi, "");
            std::error_code ec;
            if (lp.ok() && fs::exists(lp.value, ec)) {
              fsz = static_cast<std::uint64_t>(fs::file_size(lp.value, ec));
              fmt = file_time_to_unix_sec(fs::last_write_time(lp.value, ec));
            }
          }
          ctx.meta_put(child_rel, fi.entry.is_dir, fi.entry.is_dir ? 0 : fsz, fmt);
          arr.push_back({{"name", fi.display_name}, {"is_dir", fi.entry.is_dir},
                         {"size", fsz}, {"mtime", fmt}});
        }
        send_reply({{"ok", true}, {"entries", arr}});
        return;
      }
      if (rf.kind == ResolvedFavorite::Kind::Item && rf.item) {
        if (!rf.item->entry.is_dir) {
          send_reply({{"ok", false}, {"errno", ENOTDIR}, {"error", "not a directory"}});
          return;
        }
        if (rf.item->is_local) {
          auto lp = ctx.resolve_local_fav_path(*rf.item, rf.sub_rel);
          if (!lp.ok()) {
            send_reply({{"ok", false}, {"errno", error_to_errno(lp.error)}, {"error", lp.error.message}});
            return;
          }
          std::error_code ec;
          if (!fs::exists(lp.value, ec) || !fs::is_directory(lp.value, ec)) {
            send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "directory not found"}});
            return;
          }
          fs::directory_iterator dit(lp.value, fs::directory_options::skip_permission_denied, ec);
          for (fs::directory_iterator end; !ec && dit != end; dit.increment(ec)) {
            std::error_code eec;
            std::string ename = dit->path().filename().string();
            if (ename.empty() || ename[0] == '.') continue;
            bool is_d = dit->is_directory(eec);
            std::uint64_t esz = is_d ? 0 : static_cast<std::uint64_t>(dit->file_size(eec));
            if (eec) esz = 0;
            std::int64_t emt = 0;
            auto lwt = dit->last_write_time(eec);
            if (!eec) emt = file_time_to_unix_sec(lwt);
            ctx.meta_put(norm.value + "/" + ename, is_d, esz, emt);
            arr.push_back({{"name", ename}, {"is_dir", is_d}, {"size", esz}, {"mtime", emt}});
          }
          send_reply({{"ok", true}, {"entries", arr}});
          return;
        }
        DaemonMount& m = ctx.mounts[rf.item->smb_mount_idx];
        auto conn_err = ctx.ensure_connected(m);
        if (!conn_err.ok()) {
          send_reply({{"ok", false}, {"errno", error_to_errno(conn_err)}, {"error", conn_err.message}});
          return;
        }
        std::string item_rel = rf.item->entry.node_id;
        if (!rf.sub_rel.empty()) item_rel += "/" + rf.sub_rel;
        auto res = m.source->list(ctx.make_node(m, item_rel, true));
        if (!res.ok()) {
          send_reply({{"ok", false}, {"errno", error_to_errno(res.error)}, {"error", res.error.message}});
          return;
        }
        for (const auto& e : res.value.entries) {
          bool is_d = (e.kind == cratebridge::NodeKind::Directory);
          ctx.meta_put(norm.value + "/" + e.name, is_d, is_d ? 0 : e.size, e.modified_unix);
          arr.push_back({{"name", e.name}, {"is_dir", is_d},
                         {"size", e.size}, {"mtime", e.modified_unix}});
        }
        send_reply({{"ok", true}, {"entries", arr}});
        return;
      }
      send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "favorite not found"}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m) {
      log_rpc(op, norm.value, false, ENOENT, "err=unknown_mount");
      send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_reply({{"ok", false},
                  {"errno", e},
                  {"error", conn_err.message}});
      return;
    }
    std::string remote_rel = ctx.join_subpath(m->profile, rel_inside);
    auto res = m->source->list(ctx.make_node(*m, remote_rel, true));
    if (!res.ok()) {
      int e = error_to_errno(res.error);
      log_rpc(op, norm.value, false, e, "err=" + res.error.message);
      send_reply({{"ok", false},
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
    send_reply({{"ok", true}, {"entries", arr}});
    return;
  }

  if (op == "stat" || op == "open") {
    if (norm.value.empty()) {
      log_rpc(op, norm.value, true, 0, "is_dir=1 bytes=0");
      send_reply({{"ok", true}, {"is_dir", true}, {"size", 0}, {"mtime", 0}});
      return;
    }
    if (is_fav) {
      auto rf = ctx.resolve_favorite(norm.value);
      if (rf.kind == ResolvedFavorite::Kind::Root ||
          rf.kind == ResolvedFavorite::Kind::Group) {
        ctx.meta_put(norm.value, true, 0, 0);
        send_reply({{"ok", true}, {"is_dir", true}, {"size", 0}, {"mtime", 0}});
        return;
      }
      if (rf.kind != ResolvedFavorite::Kind::Item || !rf.item) {
        ctx.meta_put_missing(norm.value);
        send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "favorite not found"}});
        return;
      }
      if (rf.item->is_local) {
        auto lp = ctx.resolve_local_fav_path(*rf.item, rf.sub_rel);
        if (!lp.ok()) {
          send_reply({{"ok", false}, {"errno", error_to_errno(lp.error)}, {"error", lp.error.message}});
          return;
        }
        std::error_code ec;
        if (!fs::exists(lp.value, ec)) {
          ctx.meta_put_missing(norm.value);
          send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "not found"}});
          return;
        }
        bool is_d = fs::is_directory(lp.value, ec);
        std::uint64_t fsz = is_d ? 0 : static_cast<std::uint64_t>(fs::file_size(lp.value, ec));
        if (ec) fsz = 0;
        std::int64_t fmt = 0;
        auto lwt = fs::last_write_time(lp.value, ec);
        if (!ec) fmt = file_time_to_unix_sec(lwt);
        ctx.meta_put(norm.value, is_d, fsz, fmt);
        if (op == "stat" || is_d) {
          send_reply({{"ok", true}, {"is_dir", is_d}, {"size", fsz}, {"mtime", fmt}});
        } else {
          send_reply({{"ok", true}, {"staged_path", lp.value}, {"is_dir", false},
                      {"size", fsz}, {"mtime", fmt}});
        }
        return;
      }
      // SMB favorite resolves to backing DaemonMount + node_id[/sub_rel]
      DaemonMount& m = ctx.mounts[rf.item->smb_mount_idx];
      auto conn_err = ctx.ensure_connected(m);
      if (!conn_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(conn_err)}, {"error", conn_err.message}});
        return;
      }
      std::string remote_rel = rf.item->entry.node_id;
      if (!rf.sub_rel.empty()) remote_rel += "/" + rf.sub_rel;
      auto meta = m.source->stat(ctx.make_node(m, remote_rel, false));
      if (!meta.ok()) {
        int e = error_to_errno(meta.error);
        if (e == ENOENT) ctx.meta_put_missing(norm.value);
        send_reply({{"ok", false}, {"errno", e}, {"error", meta.error.message}});
        return;
      }
      bool is_d = (meta.value.node.kind == cratebridge::NodeKind::Directory);
      std::uint64_t fsz = is_d ? 0 : meta.value.node.size;
      std::int64_t fmt = meta.value.node.modified_unix;
      ctx.meta_put(norm.value, is_d, fsz, fmt);
      if (op == "stat" || is_d) {
        send_reply({{"ok", true}, {"is_dir", is_d}, {"size", fsz}, {"mtime", fmt}});
        return;
      }
      std::string cache_key = m.folder_name + "/" + remote_rel;
      auto staged = ctx.cache.lookup(cache_key);
      if (staged.ok()) {
        send_reply({{"ok", true}, {"staged_path", staged.value}, {"is_dir", false},
                    {"size", fsz}, {"mtime", fmt}});
        return;
      }
      auto put_res = ctx.cache.put_stream(
          cache_key, fsz,
          [&](const std::string& temp_path) {
            return m.source->read_to_file(meta.value.node, temp_path, fsz);
          });
      if (!put_res.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(put_res.error)},
                    {"error", put_res.error.message}});
        return;
      }
      send_reply({{"ok", true}, {"staged_path", put_res.value}, {"is_dir", false},
                  {"size", fsz}, {"mtime", fmt}});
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
      send_reply({{"ok", false}, {"errno", EEXIST}, {"error", "root exists"}});
      return;
    }
    if (is_fav) {
      if (cratebridge::vfs::is_favorites_root_write_blocked(norm.value)) {
        send_reply({{"ok", false}, {"errno", EROFS},
                    {"error", "read-only virtual Favorites root"}});
        return;
      }
      auto rf = ctx.resolve_favorite(norm.value);
      if (rf.kind != ResolvedFavorite::Kind::Item || rf.group != nullptr ||
          !rf.item || !rf.item->entry.is_dir || rf.sub_rel.empty()) {
        send_reply({{"ok", false}, {"errno", EROFS},
                    {"error", "cannot create directory here in Favorites"}});
        return;
      }
      if (rf.item->is_local) {
        if (!ctx.is_local_root_writable(rf.item->entry.local_root)) {
          send_reply({{"ok", false}, {"errno", EROFS}, {"error", "read-only local drive"}});
          return;
        }
        auto lp = ctx.resolve_local_fav_path(*rf.item, rf.sub_rel);
        if (!lp.ok()) {
          send_reply({{"ok", false}, {"errno", error_to_errno(lp.error)}, {"error", lp.error.message}});
          return;
        }
        std::error_code ec;
        fs::create_directories(lp.value, ec);
        if (ec) {
          send_reply({{"ok", false}, {"errno", EIO}, {"error", ec.message()}});
          return;
        }
        std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
        ctx.meta_put(norm.value, true, 0, now_ts);
        send_reply({{"ok", true}});
        return;
      }
      DaemonMount& m = ctx.mounts[rf.item->smb_mount_idx];
      auto conn_err = ctx.ensure_connected(m);
      if (!conn_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(conn_err)}, {"error", conn_err.message}});
        return;
      }
      std::string full_rel = rf.item->entry.node_id + "/" + rf.sub_rel;
      auto slash = full_rel.rfind('/');
      std::string parent_rel = (slash == std::string::npos) ? "" : full_rel.substr(0, slash);
      std::string dir_name = (slash == std::string::npos) ? full_rel : full_rel.substr(slash + 1);
      auto mk_err = m.source->create_directory(ctx.make_node(m, parent_rel, true), dir_name);
      if (!mk_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(mk_err)}, {"error", mk_err.message}});
        return;
      }
      std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
      ctx.meta_put(norm.value, true, 0, now_ts);
      send_reply({{"ok", true}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m) {
      log_rpc(op, norm.value, false, ENOENT, "err=unknown_mount");
      send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    if (rel_inside.empty()) {
      send_reply({{"ok", true}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_reply({{"ok", false}, {"errno", e}, {"error", conn_err.message}});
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
      send_reply({{"ok", false}, {"errno", e}, {"error", mk_err.message}});
      return;
    }
    std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
    ctx.meta_put(norm.value, true, 0, now_ts);
    log_rpc(op, norm.value, true, 0, "mkdir=1");
    send_reply({{"ok", true}});
    return;
  }

  if (op == "upload_file") {
    std::string local_path = j.value("local_path", std::string{});
    bool overwrite = j.value("overwrite", true);
    bool remove_local = j.value("remove_local", false);
    if (local_path.rfind("/tmp/cratebridge-", 0) != 0 ||
        local_path.find("..") != std::string::npos) {
      log_rpc(op, norm.value, false, EINVAL, "err=invalid_local_path");
      send_reply({{"ok", false}, {"errno", EINVAL}, {"error", "invalid local staging path"}});
      return;
    }
    if (is_fav) {
      if (cratebridge::vfs::is_favorites_root_write_blocked(norm.value)) {
        send_reply({{"ok", false}, {"errno", EROFS},
                    {"error", "read-only virtual Favorites root"}});
        return;
      }
      auto rf = ctx.resolve_favorite(norm.value);
      if (rf.kind != ResolvedFavorite::Kind::Item || rf.group != nullptr || !rf.item) {
        send_reply({{"ok", false}, {"errno", EROFS},
                    {"error", "cannot create file at virtual Favorites path"}});
        return;
      }
      if (rf.item->is_local) {
        if (!ctx.is_local_root_writable(rf.item->entry.local_root)) {
          send_reply({{"ok", false}, {"errno", EROFS}, {"error", "read-only local drive"}});
          return;
        }
        auto lp = ctx.resolve_local_fav_path(*rf.item, rf.sub_rel);
        if (!lp.ok()) {
          send_reply({{"ok", false}, {"errno", error_to_errno(lp.error)}, {"error", lp.error.message}});
          return;
        }
        std::uint64_t fsz = 0;
        int cerr = 0;
        if (!copy_staged_to_local_atomic(local_path, lp.value, overwrite, fsz, cerr)) {
          send_reply({{"ok", false}, {"errno", cerr}, {"error", std::strerror(cerr)}});
          return;
        }
        std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
        ctx.meta_put(norm.value, false, fsz, now_ts);
        if (remove_local) {
          std::error_code rm_ec;
          fs::remove(local_path, rm_ec);
        }
        send_reply({{"ok", true}, {"size", fsz}, {"mtime", now_ts}});
        return;
      }
      DaemonMount& m = ctx.mounts[rf.item->smb_mount_idx];
      auto conn_err = ctx.ensure_connected(m);
      if (!conn_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(conn_err)}, {"error", conn_err.message}});
        return;
      }
      std::string full_rel = rf.item->entry.node_id;
      if (!rf.sub_rel.empty()) full_rel += "/" + rf.sub_rel;
      auto slash = full_rel.rfind('/');
      std::string parent_rel = (slash == std::string::npos) ? "" : full_rel.substr(0, slash);
      std::string fname = (slash == std::string::npos) ? full_rel : full_rel.substr(slash + 1);
      auto up_err = m.source->upload_from_file(ctx.make_node(m, parent_rel, true),
                                               fname, local_path, overwrite);
      if (!up_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(up_err)}, {"error", up_err.message}});
        return;
      }
      std::error_code sz_ec;
      std::uint64_t fsz = static_cast<std::uint64_t>(fs::file_size(local_path, sz_ec));
      if (sz_ec) fsz = 0;
      std::int64_t now_ts = static_cast<std::int64_t>(std::time(nullptr));
      ctx.cache.invalidate(m.folder_name + "/" + full_rel);
      ctx.meta_put(norm.value, false, fsz, now_ts);
      if (remove_local) {
        std::error_code rm_ec;
        fs::remove(local_path, rm_ec);
      }
      send_reply({{"ok", true}, {"size", fsz}, {"mtime", now_ts}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m || rel_inside.empty()) {
      log_rpc(op, norm.value, false, ENOENT, "err=invalid_target");
      send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "invalid upload target"}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_reply({{"ok", false}, {"errno", e}, {"error", conn_err.message}});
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
      send_reply({{"ok", false}, {"errno", e}, {"error", up_err.message}});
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
    send_reply({{"ok", true}, {"size", fsz}, {"mtime", now_ts}});
    return;
  }

  if (op == "unlink" || op == "rmdir") {
    const bool want_dir = (op == "rmdir");
    if (norm.value.empty()) {
      send_reply({{"ok", false}, {"errno", EROFS}, {"error", "cannot remove VFS root"}});
      return;
    }
    if (is_fav) {
      if (cratebridge::vfs::is_favorites_root_write_blocked(norm.value)) {
        send_reply({{"ok", false}, {"errno", EROFS}, {"error", "read-only virtual Favorites root"}});
        return;
      }
      auto rf = ctx.resolve_favorite(norm.value);
      if (rf.kind != ResolvedFavorite::Kind::Item || rf.group != nullptr ||
          !rf.item || !rf.item->entry.is_dir || rf.sub_rel.empty()) {
        send_reply({{"ok", false}, {"errno", EROFS}, {"error", "cannot modify virtual Favorites path"}});
        return;
      }
      if (rf.item->is_local) {
        if (!ctx.is_local_root_writable(rf.item->entry.local_root)) {
          send_reply({{"ok", false}, {"errno", EROFS}, {"error", "read-only local drive"}});
          return;
        }
        auto lp = ctx.resolve_local_fav_path(*rf.item, rf.sub_rel);
        if (!lp.ok()) {
          send_reply({{"ok", false}, {"errno", error_to_errno(lp.error)}, {"error", lp.error.message}});
          return;
        }
        int rc = want_dir ? ::rmdir(lp.value.c_str()) : ::unlink(lp.value.c_str());
        if (rc != 0) {
          int e = errno;
          send_reply({{"ok", false}, {"errno", e}, {"error", std::strerror(e)}});
          return;
        }
        ctx.meta_erase(norm.value);
        send_reply({{"ok", true}});
        return;
      }
      DaemonMount& m = ctx.mounts[rf.item->smb_mount_idx];
      auto conn_err = ctx.ensure_connected(m);
      if (!conn_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(conn_err)}, {"error", conn_err.message}});
        return;
      }
      std::string full_rel = rf.item->entry.node_id + "/" + rf.sub_rel;
      cratebridge::Node target = ctx.make_node(m, full_rel, want_dir);
      cratebridge::Error rm_err = want_dir ? m.source->remove_directory(target)
                                           : m.source->unlink_file(target);
      if (!rm_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(rm_err)}, {"error", rm_err.message}});
        return;
      }
      ctx.cache.invalidate(m.folder_name + "/" + full_rel);
      ctx.meta_erase(norm.value);
      send_reply({{"ok", true}});
      return;
    }
    std::string rel_inside;
    DaemonMount* m = ctx.resolve_mount(norm.value, rel_inside);
    if (!m) {
      log_rpc(op, norm.value, false, ENOENT, "err=unknown_mount");
      send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    if (rel_inside.empty()) {
      send_reply({{"ok", false}, {"errno", EROFS}, {"error", "cannot remove mount root"}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      log_rpc(op, norm.value, false, e, "err=" + conn_err.message);
      send_reply({{"ok", false}, {"errno", e}, {"error", conn_err.message}});
      return;
    }
    std::string full_rel = ctx.join_subpath(m->profile, rel_inside);
    cratebridge::Node target = ctx.make_node(*m, full_rel, want_dir);
    cratebridge::Error rm_err = want_dir ? m->source->remove_directory(target)
                                         : m->source->unlink_file(target);
    if (!rm_err.ok()) {
      int e = error_to_errno(rm_err);
      log_rpc(op, norm.value, false, e, "err=" + rm_err.message);
      send_reply({{"ok", false}, {"errno", e}, {"error", rm_err.message}});
      return;
    }
    ctx.cache.invalidate(norm.value);
    ctx.meta_erase(norm.value);
    log_rpc(op, norm.value, true, 0, want_dir ? "rmdir=1" : "unlink=1");
    send_reply({{"ok", true}});
    return;
  }

  if (op == "rename") {
    std::string raw_new = j.value("new_path", std::string{});
    auto norm_new = cratebridge::normalize_relative_path(raw_new);
    if (!norm_new.ok() || norm.value.empty() || norm_new.value.empty()) {
      send_reply({{"ok", false}, {"errno", EINVAL}, {"error", "invalid rename path"}});
      return;
    }
    const bool new_fav = cratebridge::vfs::is_favorites_path(norm_new.value);
    if (is_fav != new_fav) {
      send_reply({{"ok", false}, {"errno", EXDEV}, {"error", "cross-volume rename unsupported"}});
      return;
    }
    if (is_fav) {
      if (cratebridge::vfs::is_favorites_root_write_blocked(norm.value) ||
          cratebridge::vfs::is_favorites_root_write_blocked(norm_new.value)) {
        send_reply({{"ok", false}, {"errno", EROFS}, {"error", "read-only virtual Favorites root"}});
        return;
      }
      auto rf_old = ctx.resolve_favorite(norm.value);
      auto rf_new = ctx.resolve_favorite(norm_new.value);
      if (rf_old.kind != ResolvedFavorite::Kind::Item || rf_new.kind != ResolvedFavorite::Kind::Item ||
          rf_old.group != nullptr || rf_new.group != nullptr ||
          !rf_old.item || !rf_new.item || rf_old.item != rf_new.item ||
          !rf_old.item->entry.is_dir || rf_old.sub_rel.empty() || rf_new.sub_rel.empty()) {
        send_reply({{"ok", false}, {"errno", EROFS}, {"error", "cannot rename virtual Favorites path"}});
        return;
      }
      if (rf_old.item->is_local) {
        if (!ctx.is_local_root_writable(rf_old.item->entry.local_root)) {
          send_reply({{"ok", false}, {"errno", EROFS}, {"error", "read-only local drive"}});
          return;
        }
        auto lp_old = ctx.resolve_local_fav_path(*rf_old.item, rf_old.sub_rel);
        auto lp_new = ctx.resolve_local_fav_path(*rf_new.item, rf_new.sub_rel);
        if (!lp_old.ok() || !lp_new.ok()) {
          send_reply({{"ok", false}, {"errno", EINVAL}, {"error", "invalid local path"}});
          return;
        }
        if (::rename(lp_old.value.c_str(), lp_new.value.c_str()) != 0) {
          int e = errno;
          send_reply({{"ok", false}, {"errno", e}, {"error", std::strerror(e)}});
          return;
        }
        ctx.meta_erase(norm.value);
        ctx.meta_erase(norm_new.value);
        send_reply({{"ok", true}});
        return;
      }
      DaemonMount& m = ctx.mounts[rf_old.item->smb_mount_idx];
      auto conn_err = ctx.ensure_connected(m);
      if (!conn_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(conn_err)}, {"error", conn_err.message}});
        return;
      }
      std::string old_rel = rf_old.item->entry.node_id + "/" + rf_old.sub_rel;
      std::string new_rel = rf_new.item->entry.node_id + "/" + rf_new.sub_rel;
      auto rn_err = m.source->rename_path(ctx.make_node(m, old_rel, false), new_rel);
      if (!rn_err.ok()) {
        send_reply({{"ok", false}, {"errno", error_to_errno(rn_err)}, {"error", rn_err.message}});
        return;
      }
      ctx.cache.invalidate(m.folder_name + "/" + old_rel);
      ctx.cache.invalidate(m.folder_name + "/" + new_rel);
      ctx.meta_erase(norm.value);
      ctx.meta_erase(norm_new.value);
      send_reply({{"ok", true}});
      return;
    }
    std::string rel_old, rel_new;
    DaemonMount* m_old = ctx.resolve_mount(norm.value, rel_old);
    DaemonMount* m_new = ctx.resolve_mount(norm_new.value, rel_new);
    if (!m_old || !m_new) {
      send_reply({{"ok", false}, {"errno", ENOENT}, {"error", "unknown mount"}});
      return;
    }
    if (m_old != m_new) {
      send_reply({{"ok", false}, {"errno", EXDEV}, {"error", "cross-mount rename unsupported"}});
      return;
    }
    if (rel_old.empty() || rel_new.empty()) {
      send_reply({{"ok", false}, {"errno", EROFS}, {"error", "cannot rename mount root"}});
      return;
    }
    auto conn_err = ctx.ensure_connected(*m_old);
    if (!conn_err.ok()) {
      int e = error_to_errno(conn_err);
      send_reply({{"ok", false}, {"errno", e}, {"error", conn_err.message}});
      return;
    }
    std::string full_old = ctx.join_subpath(m_old->profile, rel_old);
    std::string full_new = ctx.join_subpath(m_old->profile, rel_new);
    auto rn_err = m_old->source->rename_path(ctx.make_node(*m_old, full_old, false), full_new);
    if (!rn_err.ok()) {
      int e = error_to_errno(rn_err);
      log_rpc(op, norm.value, false, e, "err=" + rn_err.message);
      send_reply({{"ok", false}, {"errno", e}, {"error", rn_err.message}});
      return;
    }
    ctx.cache.invalidate(norm.value);
    ctx.cache.invalidate(norm_new.value);
    ctx.meta_erase(norm.value);
    ctx.meta_erase(norm_new.value);
    log_rpc(op, norm.value, true, 0, "rename_to=" + norm_new.value);
    send_reply({{"ok", true}});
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
  state.tags_path = (settings_dir.empty() ? fs::path("cratebridge-tags.json")
                                          : (settings_dir / "cratebridge-tags.json")).string();
  auto loaded = cratebridge::AppSettings::load_from_file(settings_path);
  if (loaded.ok()) {
    state.settings = std::move(loaded.value);
  }
  auto tloaded = cratebridge::TagStore::load_from_file(state.tags_path);
  if (tloaded.ok()) {
    state.tags = std::move(tloaded.value);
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
    if (!cratebridge::vfs::is_disallowed_remote_op("move") ||
        !cratebridge::vfs::is_disallowed_remote_op("delete")) {
      std::cerr << "smoke EROFS guard FAILED\n";
      return 1;
    }
    std::cout << "smoke ro-guard: ok (move/delete -> EROFS)\n";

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
