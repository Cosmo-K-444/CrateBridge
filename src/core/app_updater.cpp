#include "core/app_updater.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>

#include "core/file_atomic.hpp"
#include "core/http_fetch.hpp"
#include "stems/model_manager.hpp"

#if CRATEBRIDGE_HAVE_NLOHMANN_JSON
#include <nlohmann/json.hpp>
#endif

#ifndef _WIN32
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cratebridge {
namespace fs = std::filesystem;

namespace {

std::string lowercase_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool is_hex64(const std::string& s) {
  if (s.size() != 64u) return false;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

#ifndef _WIN32
Error run_busybox_unzip(const std::string& zip_path, const std::string& stage_dir) {
  pid_t pid = ::fork();
  if (pid < 0) {
    return Error::make(ErrorCode::IoError, "Failed to spawn unzip process");
  }
  if (pid == 0) {
    const char* argv[] = {
        "unzip",
        "-o",
        zip_path.c_str(),
        "-d",
        stage_dir.c_str(),
        nullptr,
    };
    ::execvp("unzip", const_cast<char* const*>(argv));
    ::_exit(127);
  }
  int status = 0;
  if (::waitpid(pid, &status, 0) < 0) {
    return Error::make(ErrorCode::IoError, "waitpid failed running unzip");
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    int rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return Error::make(ErrorCode::IoError, "unzip failed with exit code " + std::to_string(rc));
  }
  return Error::success();
}
#endif

bool validate_staged_tree(const fs::path& stage_dir, fs::path& resolved_root) {
  std::error_code ec;
  auto has_core = [&](const fs::path& base) {
    return fs::is_regular_file(base / "cratebridge", ec) &&
           fs::file_size(base / "cratebridge", ec) > 0 &&
           fs::is_regular_file(base / "run.sh", ec) &&
           fs::file_size(base / "run.sh", ec) > 0;
  };
  if (has_core(stage_dir)) {
    resolved_root = stage_dir;
    return true;
  }
  fs::path nested = stage_dir / "Launchers" / "CrateBridge";
  if (has_core(nested)) {
    resolved_root = nested;
    return true;
  }
  return false;
}

}  // namespace

std::string AppUpdater::current_version() {
#ifdef CRATEBRIDGE_VERSION
  return std::string(CRATEBRIDGE_VERSION);
#else
  return std::string("0.1.0");
#endif
}

bool AppUpdater::is_strict_semver_tag(const std::string& tag) {
  static const std::regex kStrictRe(R"(^v[0-9]+\.[0-9]+\.[0-9]+$)");
  return std::regex_match(tag, kStrictRe);
}

int AppUpdater::compare_semver(const std::string& a, const std::string& b) {
  return StemModelManager::compare_semver(a, b);
}

bool AppUpdater::is_trusted_release_url(const std::string& url) {
  if (url.rfind("https://github.com/Cosmo-K-444/CrateBridge/releases/", 0) == 0) {
    return true;
  }
  if (url.rfind("https://objects.githubusercontent.com/", 0) == 0) {
    return true;
  }
  if (url.rfind("https://release-assets.githubusercontent.com/", 0) == 0) {
    return true;
  }
  return false;
}

bool AppUpdater::extract_sha256_digest(const std::string& raw, std::string& out_hex) {
  out_hex.clear();
  static constexpr const char* kPrefix = "sha256:";
  if (raw.size() != 7u + 64u) return false;
  if (lowercase_ascii(raw.substr(0, 7)) != kPrefix) return false;
  std::string hex = raw.substr(7);
  if (!is_hex64(hex)) return false;
  out_hex = lowercase_ascii(std::move(hex));
  return true;
}

Result<std::optional<ReleaseInfo>> AppUpdater::parse_latest_stable_release_json(
    const std::string& json_text) {
#if !CRATEBRIDGE_HAVE_NLOHMANN_JSON
  (void)json_text;
  return Result<std::optional<ReleaseInfo>>::failure(
      Error::make(ErrorCode::Unsupported, "JSON parser unavailable"));
#else
  auto j = nlohmann::json::parse(json_text, nullptr, false);
  if (j.is_discarded() || !j.is_array()) {
    return Result<std::optional<ReleaseInfo>>::failure(
        Error::make(ErrorCode::ProtocolError, "Invalid GitHub releases JSON payload"));
  }

  for (const auto& entry : j) {
    if (!entry.is_object()) continue;
    if (entry.value("draft", false)) continue;
    if (entry.value("prerelease", false)) continue;
    const std::string tag = entry.value("tag_name", std::string{});
    if (!is_strict_semver_tag(tag)) continue;

    if (!entry.contains("assets") || !entry["assets"].is_array()) {
      return Result<std::optional<ReleaseInfo>>::failure(
          Error::make(ErrorCode::ProtocolError, "Stable release " + tag + " has no assets"));
    }

    const nlohmann::json* matched_asset = nullptr;
    for (const auto& a : entry["assets"]) {
      if (!a.is_object()) continue;
      if (a.value("name", std::string{}) == kExpectedAssetName) {
        matched_asset = &a;
        break;
      }
    }
    if (!matched_asset) {
      return Result<std::optional<ReleaseInfo>>::failure(
          Error::make(ErrorCode::NotFound, "Stable release " + tag + " missing " + kExpectedAssetName));
    }

    const std::uint64_t size = matched_asset->value("size", std::uint64_t{0});
    if (size == 0) {
      return Result<std::optional<ReleaseInfo>>::failure(
          Error::make(ErrorCode::ProtocolError, "Release asset has zero byte size"));
    }

    const std::string url = matched_asset->value("browser_download_url", std::string{});
    if (!is_trusted_release_url(url)) {
      return Result<std::optional<ReleaseInfo>>::failure(
          Error::make(ErrorCode::PermissionDenied, "Untrusted release asset URL: " + url));
    }

    std::string sha;
    const std::string digest = matched_asset->value("digest", std::string{});
    if (!extract_sha256_digest(digest, sha)) {
      return Result<std::optional<ReleaseInfo>>::failure(
          Error::make(ErrorCode::ProtocolError, "Release asset missing valid sha256 digest"));
    }

    ReleaseInfo info;
    info.tag = tag;
    info.version = tag.substr(1);
    info.asset_name = kExpectedAssetName;
    info.url = url;
    info.sha256 = std::move(sha);
    info.size = size;
    const std::string notes = entry.value("html_url", std::string{});
    if (is_trusted_release_url(notes)) {
      info.notes_url = notes;
    }
    return Result<std::optional<ReleaseInfo>>::success(std::optional<ReleaseInfo>(std::move(info)));
  }

  return Result<std::optional<ReleaseInfo>>::success(std::optional<ReleaseInfo>{std::nullopt});
#endif
}

Error AppUpdater::check_latest_stable_release(std::optional<ReleaseInfo>& out_release,
                                              int timeout_sec,
                                              ReleaseFetchRunner runner) {
  out_release.reset();
  std::string body;
  Error ferr = runner ? runner(kReleasesApiUrl, std::clamp(timeout_sec, 2, 20), body)
                      : fetch_https_text(kReleasesApiUrl, std::clamp(timeout_sec, 2, 20), body);
  if (!ferr.ok()) return ferr;
  auto parsed = parse_latest_stable_release_json(body);
  if (!parsed.ok()) return parsed.error;
  out_release = std::move(parsed.value);
  return Error::success();
}

bool AppUpdater::has_sufficient_update_space(const std::string& launcher_dir,
                                             std::uint64_t zip_size_bytes,
                                             std::string* out_error) {
  if (launcher_dir.empty() || zip_size_bytes == 0) {
    if (out_error) *out_error = "Invalid launcher path or release size";
    return false;
  }
  const std::uint64_t need = (zip_size_bytes * 2u) + (zip_size_bytes / 2u);
#ifdef _WIN32
  std::error_code ec;
  auto sp = fs::space(launcher_dir, ec);
  if (ec || sp.available < need) {
    if (out_error) *out_error = "Insufficient free disk space for update";
    return false;
  }
  return true;
#else
  auto free_bytes_for = [](const std::string& path, std::uint64_t& out_free) -> bool {
    struct statvfs stv{};
    if (::statvfs(path.c_str(), &stv) != 0) return false;
    const unsigned long bsz = stv.f_frsize > 0 ? stv.f_frsize : stv.f_bsize;
    out_free = static_cast<std::uint64_t>(stv.f_bavail) * static_cast<std::uint64_t>(bsz);
    return true;
  };
  std::uint64_t free_launcher = 0;
  std::uint64_t free_tmp = 0;
  if (!free_bytes_for(launcher_dir, free_launcher) || !free_bytes_for("/tmp", free_tmp)) {
    if (out_error) *out_error = "Failed checking free space via statvfs()";
    return false;
  }
  if (free_launcher < need) {
    if (out_error) *out_error = "Insufficient free space on launcher drive";
    return false;
  }
  if (free_tmp < need) {
    if (out_error) *out_error = "Insufficient free space on /tmp";
    return false;
  }
  return true;
#endif
}

Error AppUpdater::download_and_stage_update(const ReleaseInfo& rel,
                                            const std::string& launcher_dir,
                                            std::atomic<bool>& cancel_flag,
                                            UpdateProgressCb progress,
                                            UpdateDownloadRunner dl_runner,
                                            UpdateExtractRunner extract_runner) {
  if (launcher_dir.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Missing launcher directory");
  }
  if (!is_strict_semver_tag(rel.tag) || rel.size == 0 ||
      !is_trusted_release_url(rel.url) || !is_hex64(rel.sha256)) {
    return Error::make(ErrorCode::InvalidPath, "Invalid release metadata for staging");
  }
  std::string space_err;
  if (!has_sufficient_update_space(launcher_dir, rel.size, &space_err)) {
    return Error::make(ErrorCode::IoError, space_err);
  }

  std::error_code ec;
  fs::path upd_dir = fs::path(launcher_dir) / ".update";
  fs::path stage_dir = upd_dir / "stage";
  fs::path part_path = upd_dir / "CrateBridge-mpc-arm64.zip.part";
  fs::remove_all(stage_dir, ec);
  fs::remove(upd_dir / "apply.ready", ec);
  fs::create_directories(stage_dir, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Failed creating .update staging dir: " + ec.message());
  }

  Error dl_err = dl_runner ? dl_runner(rel.url, part_path.string(), cancel_flag, rel.size, progress)
                           : download_https_file(rel.url, part_path.string(), cancel_flag, rel.size, progress);
  if (!dl_err.ok()) {
    fs::remove(part_path, ec);
    fs::remove_all(stage_dir, ec);
    return dl_err;
  }
  if (cancel_flag.load()) {
    fs::remove(part_path, ec);
    fs::remove_all(stage_dir, ec);
    return Error::make(ErrorCode::Cancelled, "Update download cancelled");
  }

  const auto actual_sz = fs::file_size(part_path, ec);
  if (ec || actual_sz != rel.size) {
    fs::remove(part_path, ec);
    fs::remove_all(stage_dir, ec);
    return Error::make(ErrorCode::IoError, "Downloaded update zip size mismatch");
  }

  std::string actual_sha;
  if (auto e = sha256_file_hex(part_path.string(), actual_sha); !e.ok()) {
    fs::remove(part_path, ec);
    fs::remove_all(stage_dir, ec);
    return e;
  }
  if (lowercase_ascii(actual_sha) != lowercase_ascii(rel.sha256)) {
    fs::remove(part_path, ec);
    fs::remove_all(stage_dir, ec);
    return Error::make(ErrorCode::IoError, "Update zip SHA-256 verification failed");
  }

  Error ex_err;
  if (extract_runner) {
    ex_err = extract_runner(part_path.string(), stage_dir.string());
  } else {
#ifdef _WIN32
    ex_err = Error::make(ErrorCode::Unsupported, "unzip extraction runs on MPC Linux targets");
#else
    ex_err = run_busybox_unzip(part_path.string(), stage_dir.string());
#endif
  }
  fs::remove(part_path, ec);
  if (!ex_err.ok()) {
    fs::remove_all(stage_dir, ec);
    return ex_err;
  }

  fs::path resolved_stage;
  if (!validate_staged_tree(stage_dir, resolved_stage)) {
    fs::remove_all(stage_dir, ec);
    return Error::make(ErrorCode::IoError, "Staged archive missing cratebridge or run.sh");
  }

  std::string payload = "version=" + rel.version + "\ntag=" + rel.tag +
                        "\nstage_dir=" + resolved_stage.string() + "\n";
  Error werr = atomic_write_text_file((upd_dir / "apply.ready").string(), payload);
  if (!werr.ok()) {
    fs::remove_all(stage_dir, ec);
    return werr;
  }
  return Error::success();
}

StagedUpdateStatus AppUpdater::read_staged_update(const std::string& launcher_dir) {
  StagedUpdateStatus st;
  if (launcher_dir.empty()) return st;
  std::ifstream ifs(fs::path(launcher_dir) / ".update" / "apply.ready");
  if (!ifs) return st;
  std::string line;
  while (std::getline(ifs, line)) {
    if (line.rfind("version=", 0) == 0) st.version = line.substr(8);
    else if (line.rfind("tag=", 0) == 0) st.tag = line.substr(4);
    else if (line.rfind("stage_dir=", 0) == 0) st.stage_dir = line.substr(10);
  }
  std::error_code ec;
  st.ready = !st.version.empty() && !st.stage_dir.empty() &&
             fs::is_regular_file(fs::path(st.stage_dir) / "cratebridge", ec);
  return st;
}

bool AppUpdater::has_pending_verify(const std::string& launcher_dir) {
  if (launcher_dir.empty()) return false;
  std::error_code ec;
  return fs::is_regular_file(fs::path(launcher_dir) / ".update" / "verify.pending", ec);
}

void AppUpdater::clear_pending_verify(const std::string& launcher_dir) {
  if (launcher_dir.empty()) return;
  std::error_code ec;
  fs::remove(fs::path(launcher_dir) / ".update" / "verify.pending", ec);
}

}  // namespace cratebridge
