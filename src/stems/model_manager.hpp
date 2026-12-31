#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "local/local_source.hpp"

namespace cratebridge {

enum class StemBackendKind {
  FastDsp,
  Onnx,
};

enum class ModelCompatibility {
  Supported,
  UnsupportedAdapter,
  RuntimeTooOld,
};

struct ModelFileSpec {
  std::string filename;
  std::string url;
  std::uint64_t size = 0;
  std::string sha256;  // 64 lowercase hex chars
};

struct StemModelSpec {
  std::string id;            // "fast_dsp", "2stem", "htdemucs", ...
  std::string filename;      // "" for fast_dsp, else primary filename (files[0].filename)
  std::string display_name;
  std::string stems_summary;
  std::string download_url;     // primary URL when single-file
  std::string expected_sha256;  // primary SHA-256 when single-file
  std::uint64_t approx_bytes = 0;
  StemBackendKind backend = StemBackendKind::FastDsp;
  int stem_count = 2;
  std::uint32_t expected_sample_rate = 44100;
  std::string version = "1.0.0";
  std::string adapter;              // "mdx2stem", "htdemucs", "spleeter2", "spleeter4_multi", "spleeter5"
  std::string min_runtime_version;  // optional semver lower bound
  std::vector<std::string> stem_ids;
  std::vector<ModelFileSpec> files;
  bool from_manifest = true;
};

struct RuntimeLibrarySpec {
  std::string id = "onnxruntime";
  std::string name = "ONNX Runtime";
  std::string version = "1.32.0";
  std::string min_glibc = "2.28";
  std::vector<ModelFileSpec> files;
};

struct ModelCatalog {
  int schema_version = 1;
  RuntimeLibrarySpec runtime{};
  std::vector<StemModelSpec> models;
};

struct StemModelStatus {
  StemModelSpec spec{};
  bool installed = false;
  bool update_available = false;
  bool compatible = true;
  ModelCompatibility compat = ModelCompatibility::Supported;
  bool removed_from_catalog = false;
  std::string installed_version;
  std::string installed_path;
  std::vector<std::string> installed_files;
  std::uint64_t disk_bytes = 0;
};

using ModelDownloadProgressCb =
    std::function<void(std::uint64_t bytes_done, std::uint64_t bytes_total)>;

// Injectable transport seam for unit tests (defaults to system curl).
using ModelDownloadRunner = std::function<Error(
    const std::string& url,
    const std::string& part_path,
    std::atomic<bool>& cancel_flag,
    ModelDownloadProgressCb on_progress)>;

using ManifestFetchRunner = std::function<Error(
    const std::string& url,
    int timeout_sec,
    std::string& out_json)>;

std::string sha256_bytes_hex(const void* data, std::size_t len);
Error sha256_file_hex(const std::string& path, std::string& out_hex);

class StemModelManager {
 public:
  static constexpr const char* kManifestUrl =
      "https://raw.githubusercontent.com/Cosmo-K-444/CrateBridge/main/models/manifest.json";
  static constexpr const char* kTrustedDownloadPrefix =
      "https://github.com/Cosmo-K-444/CrateBridge/releases/download/";

  static bool is_trusted_download_url(const std::string& url);
  static bool is_supported_adapter(const std::string& adapter);
  static int compare_semver(const std::string& a, const std::string& b);
  static ModelCompatibility check_compatibility(const StemModelSpec& spec,
                                                const RuntimeLibrarySpec& runtime);

  static ModelCatalog builtin_manifest_catalog();
  static std::vector<StemModelSpec> builtin_catalog();
  static const StemModelSpec* find_spec(const std::vector<StemModelSpec>& catalog,
                                        const std::string& id);

  static Result<ModelCatalog> parse_manifest_json(const std::string& json_text);

  static Error fetch_remote_manifest_json(
      std::string& out_json,
      int timeout_sec = 7,
      ManifestFetchRunner runner = nullptr);

  static Error save_manifest_cache(
      const std::string& json_text,
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  static bool load_manifest_cache(
      std::string& out_json,
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  static ModelCatalog load_best_cached_catalog(
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  static std::vector<StemModelStatus> scan_models(
      const std::vector<StemModelSpec>& catalog = builtin_catalog(),
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives(),
      const RuntimeLibrarySpec& runtime = builtin_manifest_catalog().runtime);

  static StemModelStatus scan_runtime(
      const RuntimeLibrarySpec& runtime = builtin_manifest_catalog().runtime,
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  static std::string choose_writable_models_dir(
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  // Prefers executable (non-ST_NOEXEC) writable drives for shared libraries like libonnxruntime.so.
  static std::string choose_writable_runtime_dir(
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  static Error download_model(
      const StemModelSpec& spec,
      const std::vector<LocalDriveInfo>& drives,
      std::atomic<bool>& cancel_flag,
      ModelDownloadProgressCb progress = nullptr,
      std::string* out_installed_path = nullptr,
      ModelDownloadRunner runner = nullptr);

  static Error delete_model(
      const StemModelSpec& spec,
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());
};

}  // namespace cratebridge
