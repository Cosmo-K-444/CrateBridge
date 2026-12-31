#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "core/error.hpp"

namespace cratebridge {

struct ReleaseInfo {
  std::string version;     // e.g. "0.2.0"
  std::string tag;         // e.g. "v0.2.0"
  std::string asset_name;  // "CrateBridge-mpc-arm64.zip"
  std::string url;
  std::string sha256;      // 64 lowercase hex chars
  std::uint64_t size = 0;
  std::string notes_url;
};

struct StagedUpdateStatus {
  bool ready = false;
  std::string version;
  std::string tag;
  std::string stage_dir;
};

using ReleaseFetchRunner = std::function<Error(const std::string& url,
                                               int timeout_sec,
                                               std::string& out_json)>;

using UpdateProgressCb =
    std::function<void(std::uint64_t bytes_done, std::uint64_t bytes_total)>;

using UpdateDownloadRunner = std::function<Error(const std::string& url,
                                                 const std::string& part_path,
                                                 std::atomic<bool>& cancel_flag,
                                                 std::uint64_t expected_bytes,
                                                 UpdateProgressCb on_progress)>;

using UpdateExtractRunner = std::function<Error(const std::string& zip_path,
                                                const std::string& stage_dir)>;

class AppUpdater {
 public:
  static constexpr const char* kReleasesApiUrl =
      "https://api.github.com/repos/Cosmo-K-444/CrateBridge/releases?per_page=15";
  static constexpr const char* kExpectedAssetName = "CrateBridge-mpc-arm64.zip";

  static std::string current_version();

  // Strict stable release tag filter: ^v\d+\.\d+\.\d+$ (ignores models-v1, -rc1, etc.).
  static bool is_strict_semver_tag(const std::string& tag);

  // Compares semantic version tuples (with optional leading 'v'/'V'): <0, 0, >0.
  static int compare_semver(const std::string& a, const std::string& b);

  // Allows HTTPS URLs only on github.com / objects.githubusercontent.com / release-assets.githubusercontent.com.
  static bool is_trusted_release_url(const std::string& url);

  // Parses strict "sha256:<64-hex>" into lowercase hex; returns false if missing or invalid.
  static bool extract_sha256_digest(const std::string& raw, std::string& out_hex);

  // Parses GitHub /releases JSON array: selects first entry where !draft && !prerelease &&
  // strict vMAJOR.MINOR.PATCH tag, requiring expected asset, size > 0, trusted URL,
  // and valid sha256 digest (fail closed if missing/invalid).
  static Result<std::optional<ReleaseInfo>> parse_latest_stable_release_json(
      const std::string& json_text);

  static Error check_latest_stable_release(
      std::optional<ReleaseInfo>& out_release,
      int timeout_sec = 8,
      ReleaseFetchRunner runner = nullptr);

  // Requires >= 2.5x zip_size free bytes on both launcher_dir and /tmp via statvfs().
  static bool has_sufficient_update_space(const std::string& launcher_dir,
                                          std::uint64_t zip_size_bytes,
                                          std::string* out_error = nullptr);

  // Downloads zip to <launcher_dir>/.update/CrateBridge-mpc-arm64.zip.part, verifies
  // exact byte size and SHA-256, extracts to .update/stage/, validates cratebridge & run.sh,
  // and writes .update/apply.ready.
  static Error download_and_stage_update(
      const ReleaseInfo& rel,
      const std::string& launcher_dir,
      std::atomic<bool>& cancel_flag,
      UpdateProgressCb progress = nullptr,
      UpdateDownloadRunner dl_runner = nullptr,
      UpdateExtractRunner extract_runner = nullptr);

  static StagedUpdateStatus read_staged_update(const std::string& launcher_dir);
  static bool has_pending_verify(const std::string& launcher_dir);
  static void clear_pending_verify(const std::string& launcher_dir);
};

}  // namespace cratebridge
