#include "core/app_state.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "core/error.hpp"

namespace cratebridge {

namespace {
using json = nlohmann::json;

SourceKind kind_from_json(const std::string& s) {
  if (s == "smb") return SourceKind::Smb;
  if (s == "afp") return SourceKind::Afp;
  if (s == "fake") return SourceKind::Fake;
  return SourceKind::Local;
}
}  // namespace

Error AppSettings::save_to_file(const std::string& path) const {
  json j;
  j["show_hidden"] = show_hidden;
  j["follow_external_symlinks"] = follow_external_symlinks;
  j["cache_max_bytes"] = cache_max_bytes;
  j["web_companion_port"] = web_companion_port;
  j["web_companion_enabled"] = web_companion_enabled;
  j["web_allow_lan"] = web_allow_lan;
  j["vault_dont_ask_again"] = vault_dont_ask_again;
  j["preview_loop"] = preview_loop;
  j["warp"] = {
      {"bpm_warp_enabled", warp.bpm_warp_enabled},
      {"pitch_warp_enabled", warp.pitch_warp_enabled},
      {"engine", warp.engine},
      {"target_bpm", warp.target_bpm},
      {"target_key", warp.target_key},
      {"target_from_xpj", warp.target_from_xpj},
  };
  j["profiles"] = json::array();
  for (const auto& p : profiles) {
    // Passwords/secrets are NEVER persisted here (only opaque vault key).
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
        {"secret_vault_key", p.secret_vault_key},
        {"last_node_id", p.last_node_id},
        {"require_encryption", p.require_encryption},
    });
  }

  j["favorites"] = json::array();
  for (const auto& f : favorites) {
    j["favorites"].push_back({
        {"is_local", f.is_local},
        {"source_key", f.source_key},
        {"profile_id", f.profile_id},
        {"local_root", f.local_root},
        {"node_id", f.node_id},
        {"name", f.name},
        {"is_dir", f.is_dir},
    });
  }

  j["browse_spots"] = json::object();
  for (const auto& kv : browse_spots) {
    if (kv.first.empty()) continue;
    j["browse_spots"][kv.first] = {
        {"dir_id", kv.second.dir_id},
        {"selected_index", kv.second.selected_index},
        {"scroll_y", kv.second.scroll_y},
    };
  }

  const std::string payload = j.dump(2) + '\n';
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path target_path(path);
  if (target_path.has_parent_path() && !target_path.parent_path().empty()) {
    fs::create_directories(target_path.parent_path(), ec);
  }

#ifdef _WIN32
  const std::string tmp_path = path + ".tmp." + std::to_string(_getpid());
  int fd = ::_open(tmp_path.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY,
                   _S_IREAD | _S_IWRITE);
  if (fd < 0) {
    return Error::make(ErrorCode::IoError, "Cannot open temp settings file for writing");
  }
  const char* p = payload.data();
  std::size_t rem = payload.size();
  while (rem > 0) {
    unsigned int chunk = rem > 0x40000000u ? 0x40000000u : static_cast<unsigned int>(rem);
    int w = ::_write(fd, p, chunk);
    if (w <= 0) {
      ::_close(fd);
      ::_unlink(tmp_path.c_str());
      return Error::make(ErrorCode::IoError, "Failed writing temp settings file");
    }
    p += w;
    rem -= static_cast<std::size_t>(w);
  }
  if (::_commit(fd) != 0) {
    ::_close(fd);
    ::_unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed flushing temp settings file");
  }
  if (::_close(fd) != 0) {
    ::_unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed closing temp settings file");
  }
  if (!MoveFileExA(tmp_path.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    ::_unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed replacing settings file atomically");
  }
  return Error::success();
#else
  const std::string tmp_path = path + ".tmp." + std::to_string(static_cast<long>(::getpid()));
  int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    return Error::make(ErrorCode::IoError, "Cannot open temp settings file for writing");
  }
  const char* p = payload.data();
  std::size_t rem = payload.size();
  while (rem > 0) {
    ssize_t w = ::write(fd, p, rem);
    if (w < 0) {
      if (errno == EINTR) continue;
      ::close(fd);
      ::unlink(tmp_path.c_str());
      return Error::make(ErrorCode::IoError, "Failed writing temp settings file");
    }
    p += w;
    rem -= static_cast<std::size_t>(w);
  }
  if (::fsync(fd) != 0) {
    ::close(fd);
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed fsyncing temp settings file");
  }
  if (::close(fd) != 0) {
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed closing temp settings file");
  }
  if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
    ::unlink(tmp_path.c_str());
    return Error::make(ErrorCode::IoError, "Failed replacing settings file atomically");
  }
  // Best-effort directory fsync for rename durability (ignore on filesystems like vfat).
  if (target_path.has_parent_path() && !target_path.parent_path().empty()) {
    int dfd = ::open(target_path.parent_path().c_str(), O_RDONLY);
    if (dfd >= 0) {
      (void)::fsync(dfd);
      ::close(dfd);
    }
  }
  return Error::success();
#endif
}

Result<AppSettings> AppSettings::load_from_file(const std::string& path) {
  std::ifstream ifs(path);
  if (!ifs) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::NotFound, "Settings file not found"));
  }
  json j;
  try {
    ifs >> j;
  } catch (const std::exception& ex) {
    return Result<AppSettings>::failure(
        Error::make(ErrorCode::ProtocolError, std::string("Invalid settings JSON: ") + ex.what()));
  }

  AppSettings s;
  s.show_hidden = j.value("show_hidden", false);
  s.follow_external_symlinks = j.value("follow_external_symlinks", false);
  s.cache_max_bytes = j.value("cache_max_bytes", s.cache_max_bytes);
  s.web_companion_port = j.value("web_companion_port", s.web_companion_port);
  s.web_companion_enabled = j.value("web_companion_enabled", true);
  s.web_allow_lan = j.value("web_allow_lan", false);
  s.vault_dont_ask_again = j.value("vault_dont_ask_again", false);
  s.preview_loop = j.value("preview_loop", false);

  if (j.contains("warp") && j["warp"].is_object()) {
    const auto& w = j["warp"];
    s.warp.bpm_warp_enabled = w.value("bpm_warp_enabled", false);
    s.warp.pitch_warp_enabled = w.value("pitch_warp_enabled", false);
    s.warp.engine = w.value("engine", std::string("signalsmith"));
    if (s.warp.engine != "signalsmith") {
      // Silently migrate legacy "rubberband_r3" (removed) to Signalsmith Stretch.
      s.warp.engine = "signalsmith";
    }
    s.warp.target_bpm = w.value("target_bpm", 120.0);
    s.warp.target_key = w.value("target_key", std::string("C"));
    s.warp.target_from_xpj = w.value("target_from_xpj", false);
  }

  if (j.contains("profiles") && j["profiles"].is_array()) {
    for (const auto& jp : j["profiles"]) {
      SourceProfile p;
      p.id = jp.value("id", std::string{});
      p.kind = kind_from_json(jp.value("kind", std::string("local")));
      p.label = jp.value("label", std::string{});
      p.host = jp.value("host", std::string{});
      p.port = jp.value("port", static_cast<std::uint16_t>(0));
      p.share = jp.value("share", std::string{});
      p.subpath = jp.value("subpath", std::string{});
      p.username = jp.value("username", std::string{});
      p.guest = jp.value("guest", false);
      p.secret_vault_key = jp.value("secret_vault_key", std::string{});
      p.last_node_id = jp.value("last_node_id", std::string{});
      p.require_encryption = jp.value("require_encryption", false);
      s.profiles.push_back(std::move(p));
    }
  }
  if (j.contains("favorites") && j["favorites"].is_array()) {
    for (const auto& jf : j["favorites"]) {
      FavoriteEntry f;
      f.is_local = jf.value("is_local", false);
      f.source_key = jf.value("source_key", std::string{});
      f.profile_id = jf.value("profile_id", std::string{});
      f.local_root = jf.value("local_root", std::string{});
      f.node_id = jf.value("node_id", std::string{});
      f.name = jf.value("name", std::string{});
      f.is_dir = jf.value("is_dir", false);
      if (!f.name.empty() && !f.source_key.empty()) {
        s.favorites.push_back(std::move(f));
      }
    }
  }
  if (j.contains("browse_spots") && j["browse_spots"].is_object()) {
    for (auto it = j["browse_spots"].begin(); it != j["browse_spots"].end(); ++it) {
      if (it.key().empty() || !it.value().is_object()) continue;
      BrowseSpot bs;
      bs.dir_id = it.value().value("dir_id", std::string{});
      bs.selected_index = it.value().value("selected_index", -1);
      bs.scroll_y = it.value().value("scroll_y", 0);
      s.browse_spots[it.key()] = std::move(bs);
    }
  }
  return Result<AppSettings>::success(std::move(s));
}

}  // namespace cratebridge
