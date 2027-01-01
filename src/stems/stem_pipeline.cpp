#include "stems/stem_pipeline.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "preview/resampler.hpp"
#include "preview/warp_engine.hpp"
#include "stems/dsp_separator.hpp"
#include "stems/onnx_separator.hpp"

namespace cratebridge {
namespace fs = std::filesystem;

namespace {

constexpr char kRawStemMagic[4] = {'C', 'B', 'R', 'S'};

struct RawStemHeader {
  char magic[4];
  std::uint32_t sample_rate;
  std::uint32_t channels;
  std::uint64_t frames;
};

AudioMetadata metadata_from_buffer(const StereoFloatBuffer& buf) {
  AudioMetadata m{};
  m.sample_rate = buf.sample_rate;
  m.channels = 2;
  m.bit_depth = 24;
  m.frame_count = buf.frames();
  m.duration_sec = (buf.sample_rate > 0)
                       ? static_cast<double>(buf.frames()) / static_cast<double>(buf.sample_rate)
                       : 0.0;
  return m;
}

std::string make_session_dir_name() {
  auto ticks = static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  return "cb_stem_" + std::to_string(ticks);
}

}  // namespace

Result<StereoFloatBuffer> StemPipeline::trim_stereo_range(const StereoFloatBuffer& input,
                                                        double start_ratio,
                                                        double end_ratio,
                                                        double edge_fade_sec) {
  if (input.sample_rate == 0 || input.frames() == 0) {
    return Result<StereoFloatBuffer>::failure(
        Error::make(ErrorCode::InvalidPath, "Empty source audio for trim"));
  }
  double s = std::clamp(start_ratio, 0.0, 1.0);
  double e = std::clamp(end_ratio, 0.0, 1.0);
  if (e <= s) {
    return Result<StereoFloatBuffer>::failure(
        Error::make(ErrorCode::InvalidPath, "Invalid [S, E] trim bounds"));
  }

  const std::size_t total = input.frames();
  std::size_t s_frame = static_cast<std::size_t>(std::floor(s * static_cast<double>(total)));
  std::size_t e_frame = static_cast<std::size_t>(std::ceil(e * static_cast<double>(total)));
  s_frame = std::min(s_frame, total - 1);
  e_frame = std::clamp(e_frame, s_frame + 1, total);

  StereoFloatBuffer out;
  out.sample_rate = input.sample_rate;
  const std::size_t n = e_frame - s_frame;
  out.left.assign(input.left.begin() + static_cast<std::ptrdiff_t>(s_frame),
                  input.left.begin() + static_cast<std::ptrdiff_t>(e_frame));
  out.right.assign(input.right.begin() + static_cast<std::ptrdiff_t>(s_frame),
                   input.right.begin() + static_cast<std::ptrdiff_t>(e_frame));

  std::size_t fade_frames = static_cast<std::size_t>(
      std::llround(std::max(0.0, edge_fade_sec) * static_cast<double>(out.sample_rate)));
  fade_frames = std::min(fade_frames, n / 4);
  for (std::size_t i = 0; i < fade_frames; ++i) {
    float g = static_cast<float>(i + 1) / static_cast<float>(fade_frames + 1);
    out.left[i] *= g;
    out.right[i] *= g;
    out.left[n - 1 - i] *= g;
    out.right[n - 1 - i] *= g;
  }
  return Result<StereoFloatBuffer>::success(std::move(out));
}

Error StemPipeline::write_raw_stem_cache(const std::string& path, const StereoFloatBuffer& buf) {
  if (path.empty() || buf.sample_rate == 0 || buf.frames() == 0) {
    return Error::make(ErrorCode::InvalidPath, "Invalid raw stem cache arguments");
  }
  std::error_code ec;
  fs::path p(path);
  if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);

  std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
  if (!ofs) return Error::make(ErrorCode::IoError, "Failed to write raw stem cache: " + path);

  RawStemHeader hdr{};
  std::memcpy(hdr.magic, kRawStemMagic, 4);
  hdr.sample_rate = buf.sample_rate;
  hdr.channels = 2;
  hdr.frames = static_cast<std::uint64_t>(buf.frames());
  ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
  ofs.write(reinterpret_cast<const char*>(buf.left.data()),
            static_cast<std::streamsize>(buf.frames() * sizeof(float)));
  ofs.write(reinterpret_cast<const char*>(buf.right.data()),
            static_cast<std::streamsize>(buf.frames() * sizeof(float)));
  if (!ofs) return Error::make(ErrorCode::IoError, "I/O error writing raw stem cache: " + path);
  return Error::success();
}

Result<StereoFloatBuffer> StemPipeline::read_raw_stem_cache(const std::string& path) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return Result<StereoFloatBuffer>::failure(Error::make(ErrorCode::IoError, "Missing raw stem cache: " + path));

  RawStemHeader hdr{};
  ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
  if (!ifs || std::memcmp(hdr.magic, kRawStemMagic, 4) != 0 ||
      hdr.sample_rate == 0 || hdr.channels != 2 || hdr.frames == 0 ||
      hdr.frames > 100000000ull) {
    return Result<StereoFloatBuffer>::failure(Error::make(ErrorCode::IoError, "Corrupt raw stem cache: " + path));
  }

  StereoFloatBuffer buf;
  buf.sample_rate = hdr.sample_rate;
  const std::size_t n = static_cast<std::size_t>(hdr.frames);
  buf.left.resize(n);
  buf.right.resize(n);
  ifs.read(reinterpret_cast<char*>(buf.left.data()),
           static_cast<std::streamsize>(n * sizeof(float)));
  ifs.read(reinterpret_cast<char*>(buf.right.data()),
           static_cast<std::streamsize>(n * sizeof(float)));
  if (!ifs) return Result<StereoFloatBuffer>::failure(Error::make(ErrorCode::IoError, "Truncated raw stem cache: " + path));
  return Result<StereoFloatBuffer>::success(std::move(buf));
}

Result<StereoFloatBuffer> StemPipeline::bake_stem_audio(const StereoFloatBuffer& raw_stem,
                                                       const StemBakeSettings& settings,
                                                       float clip_ceiling) {
  if (raw_stem.sample_rate == 0 || raw_stem.frames() == 0) {
    return Result<StereoFloatBuffer>::failure(Error::make(ErrorCode::InvalidPath, "Empty stem buffer for bake"));
  }

  LiveWarpParams wp = compute_live_warp_params(
      settings.source_info, settings.warp.bpm_warp_enabled,
      settings.warp.pitch_warp_enabled, settings.warp.target_bpm,
      settings.warp.target_key, settings.manual_pitch_semitones);

  const bool need_time = wp.do_bpm && std::abs(wp.time_ratio - 1.0) > 1e-4;
  const bool need_pitch = wp.do_pitch && std::abs(wp.semitone_shift) > 1e-4;

  StereoFloatBuffer out;
  if (!need_time && !need_pitch) {
    out = raw_stem;
  } else {
    WarpRequest req;
    req.bpm_warp_enabled = settings.warp.bpm_warp_enabled;
    req.pitch_warp_enabled = settings.warp.pitch_warp_enabled;
    req.engine = WarpEngineKind::Signalsmith;
    req.sample_info = settings.source_info;
    req.target_bpm = settings.warp.target_bpm;
    req.target_key = settings.warp.target_key;
    req.manual_pitch_semitones = settings.manual_pitch_semitones;

    WarpEngine engine;
    auto wres = engine.process(raw_stem, req);
    if (!wres.ok()) return Result<StereoFloatBuffer>::failure(wres.error);
    out = std::move(wres.value.audio);
  }

  // Soft clip guard so summed stretch transients never wrap in 24-bit WAV export.
  if (clip_ceiling > 0.0f) {
    float peak = 0.0f;
    for (float v : out.left) peak = std::max(peak, std::abs(v));
    for (float v : out.right) peak = std::max(peak, std::abs(v));
    if (peak > clip_ceiling && peak > 1e-6f) {
      float scale = clip_ceiling / peak;
      for (float& v : out.left) v *= scale;
      for (float& v : out.right) v *= scale;
    }
  }
  return Result<StereoFloatBuffer>::success(std::move(out));
}

std::string StemPipeline::choose_temp_root(const std::vector<LocalDriveInfo>& drives) {
  const LocalDriveInfo* best_user = nullptr;
  const LocalDriveInfo* best_any = nullptr;
  for (const auto& d : drives) {
    if (d.read_only || d.mount_path.empty()) continue;
    const bool is_user =
        (d.volume_id == "user" || d.mount_path == "/nvme" || d.mount_path == "/storage");
    if (is_user && (!best_user || d.free_bytes > best_user->free_bytes)) best_user = &d;
    if (!best_any || d.free_bytes > best_any->free_bytes) best_any = &d;
  }
  const LocalDriveInfo* best = best_user ? best_user : best_any;
  if (best) {
    return (fs::path(best->mount_path) / "CrateBridge" / "tmp-stems").string();
  }
  std::error_code ec;
  fs::path tmp = fs::temp_directory_path(ec);
  if (ec || tmp.empty()) return "/tmp/cratebridge-stems";
  return (tmp / "cratebridge-stems").string();
}

void StemPipeline::sweep_stale_temp_dirs(const std::vector<LocalDriveInfo>& drives) {
  std::vector<fs::path> roots;
  for (const auto& d : drives) {
    if (!d.read_only && !d.mount_path.empty()) {
      roots.push_back(fs::path(d.mount_path) / "CrateBridge" / "tmp-stems");
    }
  }
  std::error_code ec;
  fs::path tmp = fs::temp_directory_path(ec);
  if (!ec && !tmp.empty()) roots.push_back(tmp / "cratebridge-stems");
#ifndef _WIN32
  roots.emplace_back("/tmp/cratebridge-stems");
#endif

  for (const auto& root : roots) {
    if (!fs::is_directory(root, ec)) continue;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
      if (!entry.is_directory(ec)) continue;
      std::string name = entry.path().filename().string();
      if (name.rfind("cb_stem_", 0) == 0) {
        fs::remove_all(entry.path(), ec);
      }
    }
  }
}

void StemPipeline::cleanup_session_dir(const std::string& session_dir) {
  if (session_dir.empty()) return;
  std::error_code ec;
  fs::path p(session_dir);
  if (p.filename().string().rfind("cb_stem_", 0) == 0) {
    fs::remove_all(p, ec);
  }
}

Result<StemSessionResult> StemPipeline::run_separation(
    const StereoFloatBuffer& source_audio,
    double start_ratio,
    double end_ratio,
    const StemModelSpec& spec,
    const std::string& model_path,
    const StemBakeSettings& bake_settings,
    const std::string& temp_root,
    StemProgressCallback progress,
    const OnnxStemOptions& onnx_options) {
  if (progress && !progress(0.02f, "Trimming selection")) {
    return Result<StemSessionResult>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
  }
  auto trimmed = trim_stereo_range(source_audio, start_ratio, end_ratio, 0.003);
  if (!trimmed.ok()) return Result<StemSessionResult>::failure(trimmed.error);

  StereoFloatBuffer sep_input = std::move(trimmed.value);
  if (spec.backend == StemBackendKind::Onnx && spec.expected_sample_rate > 0 &&
      sep_input.sample_rate != spec.expected_sample_rate) {
    sep_input = resample_stereo(sep_input, spec.expected_sample_rate);
  }

  Result<SeparationOutput> sep_res;
  if (spec.backend == StemBackendKind::FastDsp) {
    auto dsp_prog = [&](float p, const std::string& s) -> bool {
      if (!progress) return true;
      return progress(0.08f + p * 0.68f, s);
    };
    sep_res = separate_fast_dsp(sep_input, dsp_prog);
  } else {
    auto onnx_prog = [&](float p, const std::string& s) -> bool {
      if (!progress) return true;
      return progress(0.08f + p * 0.68f, s);
    };
    sep_res = separate_onnx_chunked(sep_input, spec, model_path, onnx_prog, onnx_options);
  }
  if (!sep_res.ok()) return Result<StemSessionResult>::failure(sep_res.error);

  std::string root = temp_root.empty() ? choose_temp_root() : temp_root;
  std::string session_dir = (fs::path(root) / make_session_dir_name()).string();

  StemSessionResult result;
  result.session_dir = session_dir;
  result.algorithm_id = spec.id;
  result.stems.reserve(sep_res.value.stems.size());

  const std::size_t count = sep_res.value.stems.size();
  for (std::size_t i = 0; i < count; ++i) {
    if (progress && !progress(0.76f + 0.22f * static_cast<float>(i) /
                                          static_cast<float>(std::max<std::size_t>(1, count)),
                              "Baking " + sep_res.value.stems[i].label)) {
      cleanup_session_dir(session_dir);
      return Result<StemSessionResult>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }

    auto& raw = sep_res.value.stems[i];
    StagedStem staged;
    staged.id = raw.id;
    staged.label = raw.label;
    staged.raw_cache_path = (fs::path(session_dir) / (raw.id + ".raw")).string();
    (void)write_raw_stem_cache(staged.raw_cache_path, raw.audio);

    auto baked = bake_stem_audio(raw.audio, bake_settings);
    if (!baked.ok()) {
      cleanup_session_dir(session_dir);
      return Result<StemSessionResult>::failure(baked.error);
    }
    staged.baked = std::move(baked.value);
    staged.baked_meta = metadata_from_buffer(staged.baked);
    staged.peaks = compute_waveform_peaks(staged.baked, 256);
    result.stems.push_back(std::move(staged));
  }

  if (progress) (void)progress(1.0f, "Complete");
  return Result<StemSessionResult>::success(std::move(result));
}

Error StemPipeline::rebake_staged(std::vector<StagedStem>& stems,
                                  const StemBakeSettings& bake_settings,
                                  StemProgressCallback progress) {
  const std::size_t count = stems.size();
  for (std::size_t i = 0; i < count; ++i) {
    if (progress &&
        !progress(static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, count)),
                  "Baking " + stems[i].label)) {
      return Error::make(ErrorCode::Cancelled, "Re-bake cancelled");
    }
    auto raw = read_raw_stem_cache(stems[i].raw_cache_path);
    if (!raw.ok()) return raw.error;

    auto baked = bake_stem_audio(raw.value, bake_settings);
    if (!baked.ok()) return baked.error;
    stems[i].baked = std::move(baked.value);
    stems[i].baked_meta = metadata_from_buffer(stems[i].baked);
    stems[i].peaks = compute_waveform_peaks(stems[i].baked, 256);
    stems[i].saved = false;
  }
  if (progress) (void)progress(1.0f, "Complete");
  return Error::success();
}

}  // namespace cratebridge
