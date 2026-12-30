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

struct StemModelSpec {
  std::string id;            // "fast_dsp", "2stem", "htdemucs", ...
  std::string filename;      // "" for fast_dsp, else "<id>.onnx"
  std::string display_name;
  std::string stems_summary;
  std::string download_url;
  std::string expected_sha256;  // 64 lowercase hex chars when downloadable
  std::uint64_t approx_bytes = 0;
  StemBackendKind backend = StemBackendKind::FastDsp;
  int stem_count = 2;
  std::uint32_t expected_sample_rate = 44100;
};

struct StemModelStatus {
  StemModelSpec spec{};
  bool installed = false;
  std::string installed_path;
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

std::string sha256_bytes_hex(const void* data, std::size_t len);
Error sha256_file_hex(const std::string& path, std::string& out_hex);

class StemModelManager {
 public:
  static std::vector<StemModelSpec> builtin_catalog();
  static const StemModelSpec* find_spec(const std::vector<StemModelSpec>& catalog,
                                        const std::string& id);

  static std::vector<StemModelStatus> scan_models(
      const std::vector<StemModelSpec>& catalog = builtin_catalog(),
      const std::vector<LocalDriveInfo>& drives = LocalSource::discover_drives());

  static std::string choose_writable_models_dir(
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
