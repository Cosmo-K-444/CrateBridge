#include "stems/onnx_separator.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "core/logger.hpp"
#include "local/local_source.hpp"

#ifndef _WIN32
#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

#if defined(__has_include)
#if __has_include(<onnxruntime_c_api.h>)
#define CRATEBRIDGE_HAS_ORT_HEADER 1
#include <onnxruntime_c_api.h>
#else
#define CRATEBRIDGE_HAS_ORT_HEADER 0
#endif
#else
#define CRATEBRIDGE_HAS_ORT_HEADER 0
#endif

namespace cratebridge {
namespace fs = std::filesystem;

namespace {

constexpr double kPi = 3.1415926535897932384626433832795;

bool is_heavy_drumsep_v2_spec(const StemModelSpec& spec) {
  return spec.id == "drumsep_v2" ||
         spec.filename.find("drumsep_v2") != std::string::npos ||
         (spec.filename.find("_w10_") != std::string::npos &&
          spec.filename.find("_f16w") != std::string::npos);
}

bool is_heavy_htdemucs_ft_spec(const StemModelSpec& spec) {
  return spec.id == "htdemucs_ft" ||
         spec.filename.find("htdemucs_ft") != std::string::npos;
}

void trim_heap_after_ort() {
#if defined(__GLIBC__) && !defined(_WIN32)
  (void)::malloc_trim(0);
#endif
}

bool parse_kb_line(const std::string& line, const char* key, std::uint64_t& out_bytes) {
  std::size_t klen = std::strlen(key);
  if (line.size() < klen || line.compare(0, klen, key) != 0) return false;
  std::size_t pos = klen;
  while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
  std::uint64_t kb = 0;
  bool any = false;
  while (pos < line.size() && std::isdigit(static_cast<unsigned char>(line[pos]))) {
    any = true;
    kb = kb * 10u + static_cast<std::uint64_t>(line[pos] - '0');
    ++pos;
  }
  if (!any) return false;
  out_bytes = kb * 1024ull;
  return true;
}

#ifndef _WIN32
bool is_noexec_path(const std::string& p) {
  struct statvfs stv{};
  std::string probe = p;
  std::error_code ec;
  fs::path fp(p);
  if (!fs::is_directory(fp, ec) && fp.has_parent_path()) {
    probe = fp.parent_path().string();
  }
  return (::statvfs(probe.c_str(), &stv) == 0) && ((stv.f_flag & ST_NOEXEC) != 0);
}

std::vector<std::string> candidate_ort_library_paths() {
  std::vector<std::string> cands;
  if (const char* env_p = std::getenv("CRATEBRIDGE_ONNXRUNTIME_LIB")) {
    if (*env_p) cands.emplace_back(env_p);
  }
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (!ec && !exe.empty()) {
    fs::path dir = exe.parent_path();
    cands.push_back((dir / "lib" / "libonnxruntime.so").string());
    cands.push_back((dir / "libonnxruntime.so").string());
  }
  cands.emplace_back("/tmp/cratebridge-ort/libonnxruntime.so");
  cands.emplace_back("/data/mpc-addins/cratebridge/lib/libonnxruntime.so");
  std::vector<std::string> noexec_cands;
  for (const auto& drv : LocalSource::discover_drives()) {
    if (!drv.present || drv.mount_path.empty()) continue;
    std::string m_so = (fs::path(drv.mount_path) / "CrateBridge" / "models" / "libonnxruntime.so").string();
    std::string l_so = (fs::path(drv.mount_path) / "CrateBridge" / "lib" / "libonnxruntime.so").string();
    if (is_noexec_path(drv.mount_path)) {
      noexec_cands.push_back(std::move(m_so));
      noexec_cands.push_back(std::move(l_so));
    } else {
      cands.push_back(std::move(m_so));
      cands.push_back(std::move(l_so));
    }
  }
  cands.insert(cands.end(),
               std::make_move_iterator(noexec_cands.begin()),
               std::make_move_iterator(noexec_cands.end()));
  cands.emplace_back("libonnxruntime.so");
  cands.emplace_back("libonnxruntime.so.1");
  return cands;
}

bool stage_executable_ort_copy(const std::string& src_path,
                               std::string& out_stage_path,
                               std::string& out_err) {
  out_stage_path.clear();
  std::error_code ec;
  fs::path target;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (!ec && !exe.empty()) {
    fs::path lib_dir = exe.parent_path() / "lib";
    if (!is_noexec_path(exe.parent_path().string())) {
      fs::create_directories(lib_dir, ec);
      if (!ec) target = lib_dir / "libonnxruntime.so";
    }
  }
  if (target.empty()) {
    fs::path tmp_dir("/tmp/cratebridge-ort");
    fs::create_directories(tmp_dir, ec);
    if (ec) {
      out_err = "Failed to create /tmp/cratebridge-ort: " + ec.message();
      return false;
    }
    target = tmp_dir / "libonnxruntime.so";
  }

  auto src_sz = fs::file_size(src_path, ec);
  if (ec || src_sz == 0) {
    out_err = "Invalid source ORT library size";
    return false;
  }
  bool need_copy = true;
  std::error_code tec;
  if (fs::is_regular_file(target, tec) && fs::file_size(target, tec) == src_sz) {
    auto src_mt = fs::last_write_time(src_path, ec);
    auto dst_mt = fs::last_write_time(target, tec);
    if (!ec && !tec && dst_mt >= src_mt) {
      need_copy = false;
    }
  }
  if (need_copy) {
    fs::path part = target.string() + ".part";
    fs::copy_file(src_path, part, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      out_err = "Failed staging ORT library to " + target.string() + ": " + ec.message();
      fs::remove(part, tec);
      return false;
    }
    ::chmod(part.c_str(), 0755);
    fs::rename(part, target, ec);
    if (ec) {
      out_err = "Failed finalizing staged ORT library: " + ec.message();
      fs::remove(part, tec);
      return false;
    }
  } else {
    ::chmod(target.c_str(), 0755);
  }
  out_stage_path = target.string();
  return true;
}

bool open_ort_library(std::string* out_resolved_path,
                      std::string* out_error,
                      void** out_handle) {
  if (out_handle) *out_handle = nullptr;
  std::string first_real_err;
  for (const auto& cand : candidate_ort_library_paths()) {
    const bool has_slash = (cand.find('/') != std::string::npos);
    if (has_slash) {
      std::error_code ec;
      if (!fs::is_regular_file(cand, ec)) continue;
    }

    auto try_open = [&](const std::string& path, std::string& err_out) -> void* {
      (void)::dlerror();
      void* h = ::dlopen(path.c_str(), RTLD_LAZY | RTLD_LOCAL);
      if (!h) {
        const char* de = ::dlerror();
        err_out = de ? std::string(de) : std::string("dlopen returned null");
      }
      return h;
    };

    std::string loaded_path = cand;
    std::string dl_err;
    void* handle = try_open(cand, dl_err);
    if (!handle && has_slash &&
        (is_noexec_path(cand) ||
         dl_err.find("map segment") != std::string::npos ||
         dl_err.find("Permission denied") != std::string::npos ||
         dl_err.find("Operation not permitted") != std::string::npos)) {
      Logger::instance().log(LogLevel::Warn, "stems",
                             "dlopen(" + cand + ") failed on source drive (" + dl_err +
                                 "); staging executable copy");
      std::string staged_path;
      std::string stage_err;
      if (stage_executable_ort_copy(cand, staged_path, stage_err)) {
        dl_err.clear();
        handle = try_open(staged_path, dl_err);
        if (handle) loaded_path = staged_path;
      } else if (!stage_err.empty()) {
        dl_err = stage_err;
      }
    }

    if (!handle) {
      if (has_slash) {
        std::string msg = cand + ": " + dl_err;
        Logger::instance().log(LogLevel::Warn, "stems", "ORT dlopen failed: " + msg);
        if (first_real_err.empty()) first_real_err = std::move(msg);
      } else if (first_real_err.empty() && !dl_err.empty()) {
        first_real_err = cand + ": " + dl_err;
      }
      continue;
    }

    (void)::dlerror();
    void* sym = ::dlsym(handle, "OrtGetApiBase");
    if (!sym) {
      const char* de = ::dlerror();
      std::string msg = loaded_path + ": missing OrtGetApiBase" +
                        (de ? (std::string(" (") + de + ")") : std::string{});
      Logger::instance().log(LogLevel::Warn, "stems", "ORT symbol check failed: " + msg);
      if (first_real_err.empty()) first_real_err = std::move(msg);
      ::dlclose(handle);
      continue;
    }

    if (out_resolved_path) *out_resolved_path = loaded_path;
    if (out_handle) {
      *out_handle = handle;
    } else {
      ::dlclose(handle);
    }
    return true;
  }
  if (!first_real_err.empty()) {
    Logger::instance().log(LogLevel::Warn, "stems", "ORT unavailable: " + first_real_err);
  }
  if (out_error) *out_error = first_real_err;
  return false;
}
#endif

// General mixed-radix Stockham/Cooley-Tukey FFT supporting factors {2, 3, 5}
// (covers 2048, 4096, 6144 = 3*2048, 7680 = 15*512) with O(N^2) fallback for larger primes.
void fft_mixed_impl(const std::complex<double>* in,
                    std::complex<double>* out,
                    std::size_t n,
                    std::size_t stride,
                    bool inverse) {
  if (n == 1) {
    out[0] = in[0];
    return;
  }
  std::size_t r = 0;
  if (n % 2 == 0) r = 2;
  else if (n % 3 == 0) r = 3;
  else if (n % 5 == 0) r = 5;

  const double sign = inverse ? 1.0 : -1.0;
  if (r == 0) {
    for (std::size_t k = 0; k < n; ++k) {
      std::complex<double> sum(0.0, 0.0);
      for (std::size_t j = 0; j < n; ++j) {
        double ang = sign * 2.0 * kPi * static_cast<double>(k * j) / static_cast<double>(n);
        sum += in[j * stride] * std::complex<double>(std::cos(ang), std::sin(ang));
      }
      out[k] = sum;
    }
    return;
  }

  const std::size_t m = n / r;
  for (std::size_t j = 0; j < r; ++j) {
    fft_mixed_impl(in + j * stride, out + j * m, m, stride * r, inverse);
  }
  if (r == 2) {
    for (std::size_t k = 0; k < m; ++k) {
      double ang = sign * 2.0 * kPi * static_cast<double>(k) / static_cast<double>(n);
      std::complex<double> w(std::cos(ang), std::sin(ang));
      std::complex<double> a = out[k];
      std::complex<double> b = out[k + m] * w;
      out[k] = a + b;
      out[k + m] = a - b;
    }
  } else if (r == 3) {
    const double s3 = sign * std::sin(2.0 * kPi / 3.0);
    const std::complex<double> w3a(-0.5, s3);
    const std::complex<double> w3b(-0.5, -s3);
    for (std::size_t k = 0; k < m; ++k) {
      double ang1 = sign * 2.0 * kPi * static_cast<double>(k) / static_cast<double>(n);
      double ang2 = ang1 * 2.0;
      std::complex<double> x0 = out[k];
      std::complex<double> x1 = out[k + m] * std::complex<double>(std::cos(ang1), std::sin(ang1));
      std::complex<double> x2 = out[k + 2 * m] * std::complex<double>(std::cos(ang2), std::sin(ang2));
      out[k] = x0 + x1 + x2;
      out[k + m] = x0 + x1 * w3a + x2 * w3b;
      out[k + 2 * m] = x0 + x1 * w3b + x2 * w3a;
    }
  } else {
    // Radix 5
    std::complex<double> roots[5];
    for (std::size_t j = 0; j < 5; ++j) {
      double ang = sign * 2.0 * kPi * static_cast<double>(j) / 5.0;
      roots[j] = std::complex<double>(std::cos(ang), std::sin(ang));
    }
    for (std::size_t k = 0; k < m; ++k) {
      std::complex<double> t[5];
      t[0] = out[k];
      for (std::size_t j = 1; j < 5; ++j) {
        double ang = sign * 2.0 * kPi * static_cast<double>(k * j) / static_cast<double>(n);
        t[j] = out[k + j * m] * std::complex<double>(std::cos(ang), std::sin(ang));
      }
      for (std::size_t j = 0; j < 5; ++j) {
        std::complex<double> acc = t[0];
        for (std::size_t p = 1; p < 5; ++p) {
          acc += t[p] * roots[(j * p) % 5];
        }
        out[k + j * m] = acc;
      }
    }
  }
}

std::vector<float> make_periodic_hann(std::size_t n_fft) {
  std::vector<float> w(n_fft, 0.0f);
  for (std::size_t i = 0; i < n_fft; ++i) {
    w[i] = static_cast<float>(0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) /
                                                    static_cast<double>(n_fft))));
  }
  return w;
}

}  // namespace

void fft_complex_inplace(std::vector<std::complex<float>>& buf, bool inverse) {
  const std::size_t n = buf.size();
  if (n <= 1) return;
  std::vector<std::complex<double>> in_d(n);
  std::vector<std::complex<double>> out_d(n);
  for (std::size_t i = 0; i < n; ++i) {
    in_d[i] = std::complex<double>(buf[i].real(), buf[i].imag());
  }
  fft_mixed_impl(in_d.data(), out_d.data(), n, 1, inverse);
  const double inv_scale = inverse ? (1.0 / static_cast<double>(n)) : 1.0;
  for (std::size_t i = 0; i < n; ++i) {
    buf[i] = std::complex<float>(static_cast<float>(out_d[i].real() * inv_scale),
                                 static_cast<float>(out_d[i].imag() * inv_scale));
  }
}

StftComplexGrid compute_stft_stereo(const StereoFloatBuffer& audio,
                                    std::size_t n_fft,
                                    std::size_t hop_length,
                                    bool center,
                                    bool normalized) {
  StftComplexGrid g;
  g.n_fft = n_fft;
  g.hop_length = hop_length;
  g.n_bins = n_fft / 2u + 1u;
  g.orig_frames = audio.frames();
  g.normalized = normalized;
  if (audio.empty() || n_fft < 2 || hop_length == 0) return g;

  const std::size_t pad = center ? (n_fft / 2u) : 0u;
  const std::size_t padded_len = g.orig_frames + 2u * pad;
  std::size_t n_frames = (padded_len >= n_fft) ? (1u + (padded_len - n_fft) / hop_length) : 1u;
  g.n_frames = n_frames;

  std::vector<float> win = make_periodic_hann(n_fft);
  const float norm_scale = normalized ? static_cast<float>(1.0 / std::sqrt(static_cast<double>(n_fft))) : 1.0f;

  auto sample_at = [&](const std::vector<float>& ch, std::size_t idx) -> float {
    if (idx < pad || idx >= pad + g.orig_frames) return 0.0f;
    return ch[idx - pad];
  };

  g.left.resize(n_frames * g.n_bins);
  g.right.resize(n_frames * g.n_bins);
  std::vector<std::complex<float>> fft_buf(n_fft);

  for (int c = 0; c < 2; ++c) {
    const auto& src = (c == 0) ? audio.left : audio.right;
    auto& dst = (c == 0) ? g.left : g.right;
    for (std::size_t t = 0; t < n_frames; ++t) {
      const std::size_t base = t * hop_length;
      for (std::size_t k = 0; k < n_fft; ++k) {
        fft_buf[k] = std::complex<float>(sample_at(src, base + k) * win[k], 0.0f);
      }
      fft_complex_inplace(fft_buf, false);
      for (std::size_t b = 0; b < g.n_bins; ++b) {
        dst[t * g.n_bins + b] = fft_buf[b] * norm_scale;
      }
    }
  }
  return g;
}

StereoFloatBuffer reconstruct_istft_stereo(const StftComplexGrid& grid,
                                           std::uint32_t sample_rate) {
  StereoFloatBuffer out;
  out.sample_rate = sample_rate;
  if (grid.n_frames == 0 || grid.n_fft < 2 || grid.orig_frames == 0) return out;

  const std::size_t n_fft = grid.n_fft;
  const std::size_t hop = grid.hop_length;
  const std::size_t pad = n_fft / 2u;
  const std::size_t full_len = (grid.n_frames - 1u) * hop + n_fft;

  std::vector<float> win = make_periodic_hann(n_fft);
  std::vector<double> norm_env(full_len, 0.0);
  for (std::size_t t = 0; t < grid.n_frames; ++t) {
    const std::size_t base = t * hop;
    for (std::size_t k = 0; k < n_fft; ++k) {
      norm_env[base + k] += static_cast<double>(win[k]) * static_cast<double>(win[k]);
    }
  }

  const float norm_scale = grid.normalized ? static_cast<float>(std::sqrt(static_cast<double>(n_fft))) : 1.0f;
  std::vector<std::complex<float>> spec_full(n_fft);
  std::vector<double> acc_l(full_len, 0.0);
  std::vector<double> acc_r(full_len, 0.0);

  for (int c = 0; c < 2; ++c) {
    const auto& src = (c == 0) ? grid.left : grid.right;
    auto& acc = (c == 0) ? acc_l : acc_r;
    for (std::size_t t = 0; t < grid.n_frames; ++t) {
      std::fill(spec_full.begin(), spec_full.end(), std::complex<float>(0.0f, 0.0f));
      for (std::size_t b = 0; b < grid.n_bins && b <= n_fft / 2u; ++b) {
        std::complex<float> v = src[t * grid.n_bins + b] * norm_scale;
        spec_full[b] = v;
        if (b > 0 && b < n_fft / 2u) {
          spec_full[n_fft - b] = std::conj(v);
        }
      }
      fft_complex_inplace(spec_full, true);
      const std::size_t base = t * hop;
      for (std::size_t k = 0; k < n_fft; ++k) {
        acc[base + k] += static_cast<double>(spec_full[k].real()) * static_cast<double>(win[k]);
      }
    }
  }

  out.left.resize(grid.orig_frames, 0.0f);
  out.right.resize(grid.orig_frames, 0.0f);
  for (std::size_t i = 0; i < grid.orig_frames; ++i) {
    const std::size_t pos = i + pad;
    if (pos >= full_len) break;
    const double d = norm_env[pos];
    if (d > 1e-8) {
      out.left[i] = static_cast<float>(acc_l[pos] / d);
      out.right[i] = static_cast<float>(acc_r[pos] / d);
    }
  }
  return out;
}

void pack_mdx_stft_chunk(const StftComplexGrid& grid,
                         std::size_t start_frame,
                         std::size_t dim_f,
                         std::size_t dim_t,
                         std::vector<float>& out_tensor) {
  out_tensor.assign(4u * dim_f * dim_t, 0.0f);
  const std::size_t plane_sz = dim_f * dim_t;
  const std::size_t f_lim = std::min(dim_f, grid.n_bins);
  for (std::size_t t = 0; t < dim_t; ++t) {
    const std::size_t gf = start_frame + t;
    if (gf >= grid.n_frames) break;
    for (std::size_t f = 0; f < f_lim; ++f) {
      const std::size_t idx = f * dim_t + t;
      const auto& l = grid.left[gf * grid.n_bins + f];
      const auto& r = grid.right[gf * grid.n_bins + f];
      out_tensor[0u * plane_sz + idx] = l.real();
      out_tensor[1u * plane_sz + idx] = l.imag();
      out_tensor[2u * plane_sz + idx] = r.real();
      out_tensor[3u * plane_sz + idx] = r.imag();
    }
  }
}

void unpack_mdx_stft_chunk(const std::vector<float>& tensor,
                           std::size_t dim_f,
                           std::size_t dim_t,
                           std::size_t n_fft,
                           std::size_t hop_length,
                           std::size_t valid_frames,
                           StftComplexGrid& out_grid) {
  out_grid.n_fft = n_fft;
  out_grid.hop_length = hop_length;
  out_grid.n_bins = n_fft / 2u + 1u;
  out_grid.n_frames = std::min(dim_t, valid_frames);
  out_grid.normalized = false;
  out_grid.left.assign(out_grid.n_frames * out_grid.n_bins, std::complex<float>(0.0f, 0.0f));
  out_grid.right.assign(out_grid.n_frames * out_grid.n_bins, std::complex<float>(0.0f, 0.0f));
  const std::size_t plane_sz = dim_f * dim_t;
  if (tensor.size() < 4u * plane_sz) return;
  const std::size_t f_lim = std::min(dim_f, out_grid.n_bins);
  for (std::size_t t = 0; t < out_grid.n_frames; ++t) {
    for (std::size_t f = 0; f < f_lim; ++f) {
      const std::size_t idx = f * dim_t + t;
      out_grid.left[t * out_grid.n_bins + f] =
          std::complex<float>(tensor[0u * plane_sz + idx], tensor[1u * plane_sz + idx]);
      out_grid.right[t * out_grid.n_bins + f] =
          std::complex<float>(tensor[2u * plane_sz + idx], tensor[3u * plane_sz + idx]);
    }
  }
}

void apply_wiener_masks(const StftComplexGrid& mix,
                        const std::vector<std::vector<float>>& stem_mags_l,
                        const std::vector<std::vector<float>>& stem_mags_r,
                        std::size_t model_bins,
                        std::vector<StftComplexGrid>& out_grids) {
  const std::size_t k_stems = stem_mags_l.size();
  out_grids.clear();
  out_grids.resize(k_stems);
  for (std::size_t s = 0; s < k_stems; ++s) {
    out_grids[s].n_fft = mix.n_fft;
    out_grids[s].hop_length = mix.hop_length;
    out_grids[s].n_bins = mix.n_bins;
    out_grids[s].n_frames = mix.n_frames;
    out_grids[s].orig_frames = mix.orig_frames;
    out_grids[s].normalized = mix.normalized;
    out_grids[s].left.assign(mix.n_frames * mix.n_bins, std::complex<float>(0.0f, 0.0f));
    out_grids[s].right.assign(mix.n_frames * mix.n_bins, std::complex<float>(0.0f, 0.0f));
  }
  const std::size_t f_lim = std::min(model_bins, mix.n_bins);
  for (std::size_t t = 0; t < mix.n_frames; ++t) {
    for (std::size_t b = 0; b < f_lim; ++b) {
      const std::size_t midx = t * model_bins + b;
      const std::size_t gidx = t * mix.n_bins + b;
      double sum_sq_l = 1e-10;
      double sum_sq_r = 1e-10;
      for (std::size_t s = 0; s < k_stems; ++s) {
        double ml = (midx < stem_mags_l[s].size()) ? std::max(0.0, static_cast<double>(stem_mags_l[s][midx])) : 0.0;
        double mr = (midx < stem_mags_r[s].size()) ? std::max(0.0, static_cast<double>(stem_mags_r[s][midx])) : 0.0;
        sum_sq_l += ml * ml;
        sum_sq_r += mr * mr;
      }
      for (std::size_t s = 0; s < k_stems; ++s) {
        double ml = (midx < stem_mags_l[s].size()) ? std::max(0.0, static_cast<double>(stem_mags_l[s][midx])) : 0.0;
        double mr = (midx < stem_mags_r[s].size()) ? std::max(0.0, static_cast<double>(stem_mags_r[s][midx])) : 0.0;
        float wl = static_cast<float>((ml * ml) / sum_sq_l);
        float wr = static_cast<float>((mr * mr) / sum_sq_r);
        out_grids[s].left[gidx] = mix.left[gidx] * wl;
        out_grids[s].right[gidx] = mix.right[gidx] * wr;
      }
    }
  }
}

SpleeterTensorSpec resolve_spleeter_tensor_spec(const std::vector<int64_t>& in_shape,
                                                std::size_t n_frames) {
  SpleeterTensorSpec sp;
  const auto is_freq_dim = [](int64_t d) { return d == 1024 || d == 1536 || d == 2049; };
  const std::size_t dyn_t = std::max<std::size_t>(512, n_frames);
  if (in_shape.size() == 4) {
    if (in_shape[0] == 2) {
      if (is_freq_dim(in_shape[2])) {
        sp.layout = SpleeterTensorLayout::ChanWindowsFT;
        sp.dim_f = static_cast<std::size_t>(in_shape[2]);
        sp.dim_t = (in_shape[3] > 0) ? static_cast<std::size_t>(in_shape[3]) : dyn_t;
        sp.shape = {2, 1, static_cast<int64_t>(sp.dim_f), static_cast<int64_t>(sp.dim_t)};
      } else {
        sp.layout = SpleeterTensorLayout::ChanWindowsTF;
        sp.dim_t = (in_shape[2] > 0) ? static_cast<std::size_t>(in_shape[2]) : dyn_t;
        sp.dim_f = (in_shape[3] > 0) ? static_cast<std::size_t>(in_shape[3]) : 1024u;
        sp.shape = {2, 1, static_cast<int64_t>(sp.dim_t), static_cast<int64_t>(sp.dim_f)};
      }
      return sp;
    }
    if (in_shape[1] == 2) {
      if (is_freq_dim(in_shape[2])) {
        sp.layout = SpleeterTensorLayout::BatchChanFT;
        sp.dim_f = static_cast<std::size_t>(in_shape[2]);
        sp.dim_t = (in_shape[3] > 0) ? static_cast<std::size_t>(in_shape[3]) : dyn_t;
        sp.shape = {1, 2, static_cast<int64_t>(sp.dim_f), static_cast<int64_t>(sp.dim_t)};
      } else {
        sp.layout = SpleeterTensorLayout::BatchChanTF;
        sp.dim_t = (in_shape[2] > 0) ? static_cast<std::size_t>(in_shape[2]) : dyn_t;
        sp.dim_f = (in_shape[3] > 0) ? static_cast<std::size_t>(in_shape[3]) : 1024u;
        sp.shape = {1, 2, static_cast<int64_t>(sp.dim_t), static_cast<int64_t>(sp.dim_f)};
      }
      return sp;
    }
    if (in_shape[3] == 2) {
      sp.layout = SpleeterTensorLayout::BatchTFC;
      sp.dim_t = (in_shape[1] > 0) ? static_cast<std::size_t>(in_shape[1]) : dyn_t;
      sp.dim_f = (in_shape[2] > 0) ? static_cast<std::size_t>(in_shape[2]) : 1024u;
      sp.shape = {1, static_cast<int64_t>(sp.dim_t), static_cast<int64_t>(sp.dim_f), 2};
      return sp;
    }
  }
  return sp;
}

void pack_spleeter_stft_segment(const StftComplexGrid& mix,
                                const SpleeterTensorSpec& tspec,
                                std::size_t start_frame,
                                std::vector<float>& out_data) {
  out_data.assign(2u * tspec.dim_t * tspec.dim_f, 0.0f);
  const std::size_t t_valid =
      (start_frame < mix.n_frames) ? std::min(tspec.dim_t, mix.n_frames - start_frame) : 0u;
  const std::size_t f_lim = std::min(tspec.dim_f, mix.n_bins);
  const bool chan_first = (tspec.layout != SpleeterTensorLayout::BatchTFC);
  const bool t_first = (tspec.layout != SpleeterTensorLayout::ChanWindowsFT &&
                        tspec.layout != SpleeterTensorLayout::BatchChanFT);
  const std::size_t chan_stride = tspec.dim_t * tspec.dim_f;
  for (std::size_t t = 0; t < t_valid; ++t) {
    for (std::size_t f = 0; f < f_lim; ++f) {
      const float ml = std::abs(mix.left[(start_frame + t) * mix.n_bins + f]);
      const float mr = std::abs(mix.right[(start_frame + t) * mix.n_bins + f]);
      if (chan_first && t_first) {
        out_data[t * tspec.dim_f + f] = ml;
        out_data[chan_stride + t * tspec.dim_f + f] = mr;
      } else if (chan_first) {
        out_data[f * tspec.dim_t + t] = ml;
        out_data[chan_stride + f * tspec.dim_t + t] = mr;
      } else {
        out_data[(t * tspec.dim_f + f) * 2u] = ml;
        out_data[(t * tspec.dim_f + f) * 2u + 1u] = mr;
      }
    }
  }
}

void accumulate_spleeter_stem_output(const float* stem_slice,
                                     const SpleeterTensorSpec& tspec,
                                     std::size_t start_frame,
                                     std::size_t t_valid,
                                     std::vector<float>& out_mag_l,
                                     std::vector<float>& out_mag_r) {
  if (!stem_slice) return;
  const bool chan_first = (tspec.layout != SpleeterTensorLayout::BatchTFC);
  const bool t_first = (tspec.layout != SpleeterTensorLayout::ChanWindowsFT &&
                        tspec.layout != SpleeterTensorLayout::BatchChanFT);
  const std::size_t chan_stride = tspec.dim_t * tspec.dim_f;
  for (std::size_t t = 0; t < t_valid; ++t) {
    for (std::size_t f = 0; f < tspec.dim_f; ++f) {
      const std::size_t midx = (start_frame + t) * tspec.dim_f + f;
      if (chan_first && t_first) {
        out_mag_l[midx] += stem_slice[t * tspec.dim_f + f];
        out_mag_r[midx] += stem_slice[chan_stride + t * tspec.dim_f + f];
      } else if (chan_first) {
        out_mag_l[midx] += stem_slice[f * tspec.dim_t + t];
        out_mag_r[midx] += stem_slice[chan_stride + f * tspec.dim_t + t];
      } else {
        out_mag_l[midx] += stem_slice[(t * tspec.dim_f + f) * 2u];
        out_mag_r[midx] += stem_slice[(t * tspec.dim_f + f) * 2u + 1u];
      }
    }
  }
}

bool parse_proc_meminfo_bytes(const std::string& meminfo_text,
                              std::uint64_t& out_avail_bytes,
                              std::uint64_t* out_total_bytes) {
  std::istringstream iss(meminfo_text);
  std::string line;
  bool got_avail = false;
  bool got_free = false;
  bool got_total = false;
  std::uint64_t avail = 0;
  std::uint64_t free_b = 0;
  std::uint64_t total = 0;
  while (std::getline(iss, line)) {
    std::uint64_t v = 0;
    if (parse_kb_line(line, "MemAvailable:", v)) {
      avail = v;
      got_avail = true;
    } else if (parse_kb_line(line, "MemFree:", v)) {
      free_b = v;
      got_free = true;
    } else if (parse_kb_line(line, "MemTotal:", v)) {
      total = v;
      got_total = true;
    }
  }
  if (out_total_bytes) *out_total_bytes = got_total ? total : 0;
  if (got_avail) {
    out_avail_bytes = avail;
    return true;
  }
  if (got_free) {
    out_avail_bytes = free_b;
    return true;
  }
  out_avail_bytes = 0;
  return false;
}

std::uint64_t read_available_ram_bytes(std::uint64_t* out_total_bytes) {
#ifdef __linux__
  std::ifstream ifs("/proc/meminfo");
  if (ifs) {
    std::string body((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
    std::uint64_t avail = 0;
    if (parse_proc_meminfo_bytes(body, avail, out_total_bytes)) {
      return avail;
    }
  }
#endif
  if (out_total_bytes) *out_total_bytes = 4ull * 1024ull * 1024ull * 1024ull;
  return 2ull * 1024ull * 1024ull * 1024ull;
}

bool onnx_runtime_available(std::string* out_resolved_path,
                            std::string* out_error) {
#ifdef _WIN32
  (void)out_resolved_path;
  if (out_error) out_error->clear();
  return false;
#else
  return open_ort_library(out_resolved_path, out_error, nullptr);
#endif
}

#if CRATEBRIDGE_HAS_ORT_HEADER && !defined(_WIN32)
namespace {

std::string stem_display_label(const std::string& id) {
  if (id.empty()) return "Stem";
  std::string out = id;
  out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
  if (out == "Accompaniment") return "Inst";
  if (out == "Hh" || out == "Hihat" || out == "Hi-hat") return "Hi-Hat";
  return out;
}

struct TensorIO {
  std::string name;
  std::vector<int64_t> shape;
  std::vector<float> data;
};

struct OrtSessionWrap {
  const OrtApi* ort = nullptr;
  OrtEnv* env = nullptr;
  OrtSessionOptions* opts = nullptr;
  OrtSession* session = nullptr;
  OrtAllocator* alloc = nullptr;
  OrtMemoryInfo* mem = nullptr;
  std::vector<std::string> in_names;
  std::vector<std::vector<int64_t>> in_shapes;
  std::vector<std::string> out_names;
  std::vector<std::vector<int64_t>> out_shapes;

  ~OrtSessionWrap() {
    if (ort) {
      if (mem) ort->ReleaseMemoryInfo(mem);
      if (session) ort->ReleaseSession(session);
      if (opts) ort->ReleaseSessionOptions(opts);
      if (env) ort->ReleaseEnv(env);
    }
  }

  Error open(const OrtApi* api, const std::string& path, const OrtSessionPolicy& policy) {
    ort = api;
    auto check_st = [&](OrtStatus* st) -> Error {
      if (!st) return Error::success();
      std::string msg = ort->GetErrorMessage(st);
      ort->ReleaseStatus(st);
      return Error::make(ErrorCode::IoError, "ONNX Runtime error: " + msg);
    };
    const int threads = std::clamp(policy.intra_op_threads, 1, 4);
    if (auto e = check_st(ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "CrateBridgeStems", &env)); !e.ok()) return e;
    if (auto e = check_st(ort->CreateSessionOptions(&opts)); !e.ok()) return e;
    if (auto e = check_st(ort->SetIntraOpNumThreads(opts, threads)); !e.ok()) return e;
    if (auto e = check_st(ort->SetInterOpNumThreads(opts, 1)); !e.ok()) return e;
    if (auto e = check_st(ort->SetSessionExecutionMode(opts, ORT_SEQUENTIAL)); !e.ok()) return e;
    if (policy.disable_mem_pattern) {
      if (auto e = check_st(ort->DisableMemPattern(opts)); !e.ok()) return e;
    }
    if (policy.disable_cpu_mem_arena) {
      if (auto e = check_st(ort->DisableCpuMemArena(opts)); !e.ok()) return e;
    }
    if (auto e = check_st(ort->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0")); !e.ok()) return e;
    if (auto e = check_st(ort->CreateSession(env, path.c_str(), opts, &session)); !e.ok()) return e;
    if (auto e = check_st(ort->GetAllocatorWithDefaultOptions(&alloc)); !e.ok()) return e;
    if (auto e = check_st(ort->CreateCpuMemoryInfo(OrtDeviceAllocator, OrtMemTypeDefault, &mem)); !e.ok()) return e;

    std::size_t n_in = 0;
    std::size_t n_out = 0;
    if (auto e = check_st(ort->SessionGetInputCount(session, &n_in)); !e.ok()) return e;
    if (auto e = check_st(ort->SessionGetOutputCount(session, &n_out)); !e.ok()) return e;

    for (std::size_t i = 0; i < n_in; ++i) {
      char* nm = nullptr;
      if (auto e = check_st(ort->SessionGetInputName(session, i, alloc, &nm)); !e.ok()) return e;
      in_names.emplace_back(nm ? nm : "");
      if (nm) {
        if (OrtStatus* fs = ort->AllocatorFree(alloc, nm)) ort->ReleaseStatus(fs);
      }

      OrtTypeInfo* ti = nullptr;
      if (auto e = check_st(ort->SessionGetInputTypeInfo(session, i, &ti)); !e.ok()) return e;
      const OrtTensorTypeAndShapeInfo* ts = nullptr;
      if (ort->CastTypeInfoToTensorInfo(ti, &ts) == nullptr && ts) {
        std::size_t ndims = 0;
        if (ort->GetDimensionsCount(ts, &ndims) == nullptr && ndims > 0) {
          std::vector<int64_t> dims(ndims, -1);
          if (ort->GetDimensions(ts, dims.data(), ndims) == nullptr) {
            in_shapes.push_back(std::move(dims));
          } else {
            in_shapes.emplace_back();
          }
        } else {
          in_shapes.emplace_back();
        }
      } else {
        in_shapes.emplace_back();
      }
      if (ti) ort->ReleaseTypeInfo(ti);
    }

    for (std::size_t i = 0; i < n_out; ++i) {
      char* nm = nullptr;
      if (auto e = check_st(ort->SessionGetOutputName(session, i, alloc, &nm)); !e.ok()) return e;
      out_names.emplace_back(nm ? nm : "");
      if (nm) {
        if (OrtStatus* fs = ort->AllocatorFree(alloc, nm)) ort->ReleaseStatus(fs);
      }

      OrtTypeInfo* ti = nullptr;
      if (auto e = check_st(ort->SessionGetOutputTypeInfo(session, i, &ti)); !e.ok()) return e;
      const OrtTensorTypeAndShapeInfo* ts = nullptr;
      if (ort->CastTypeInfoToTensorInfo(ti, &ts) == nullptr && ts) {
        std::size_t ndims = 0;
        if (ort->GetDimensionsCount(ts, &ndims) == nullptr && ndims > 0) {
          std::vector<int64_t> dims(ndims, -1);
          if (ort->GetDimensions(ts, dims.data(), ndims) == nullptr) {
            out_shapes.push_back(std::move(dims));
          } else {
            out_shapes.emplace_back();
          }
        } else {
          out_shapes.emplace_back();
        }
      } else {
        out_shapes.emplace_back();
      }
      if (ti) ort->ReleaseTypeInfo(ti);
    }
    return Error::success();
  }

  Error run(std::vector<TensorIO> inputs, std::vector<TensorIO>& outputs) const {
    if (inputs.size() != in_names.size()) {
      return Error::make(ErrorCode::InvalidPath, "Input tensor count mismatch");
    }
    std::vector<const char*> c_in_names;
    std::vector<OrtValue*> in_vals(inputs.size(), nullptr);
    auto release_inputs = [&]() {
      for (auto* v : in_vals) {
        if (v) ort->ReleaseValue(v);
      }
      inputs.clear();
      std::vector<TensorIO>().swap(inputs);
    };
    for (std::size_t i = 0; i < inputs.size(); ++i) {
      c_in_names.push_back(in_names[i].c_str());
      OrtStatus* st = ort->CreateTensorWithDataAsOrtValue(
          mem, const_cast<float*>(inputs[i].data.data()),
          inputs[i].data.size() * sizeof(float),
          inputs[i].shape.data(), inputs[i].shape.size(),
          ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_vals[i]);
      if (st) {
        std::string msg = ort->GetErrorMessage(st);
        ort->ReleaseStatus(st);
        release_inputs();
        return Error::make(ErrorCode::IoError, "ORT tensor input creation failed: " + msg);
      }
    }

    std::vector<const char*> c_out_names;
    for (const auto& nm : out_names) c_out_names.push_back(nm.c_str());
    std::vector<OrtValue*> out_vals(out_names.size(), nullptr);

    OrtStatus* st = ort->Run(session, nullptr,
                             c_in_names.data(), in_vals.data(), inputs.size(),
                             c_out_names.data(), out_names.size(), out_vals.data());
    release_inputs();
    if (st) {
      std::string msg = ort->GetErrorMessage(st);
      ort->ReleaseStatus(st);
      for (auto* v : out_vals) if (v) ort->ReleaseValue(v);
      return Error::make(ErrorCode::IoError, "ONNX inference failed: " + msg);
    }

    outputs.clear();
    outputs.resize(out_vals.size());
    for (std::size_t i = 0; i < out_vals.size(); ++i) {
      outputs[i].name = out_names[i];
      OrtTensorTypeAndShapeInfo* ts = nullptr;
      OrtStatus* ts_st = ort->GetTensorTypeAndShape(out_vals[i], &ts);
      if (ts_st) ort->ReleaseStatus(ts_st);
      if (!ts_st && ts) {
        std::size_t nd = 0;
        OrtStatus* dc_st = ort->GetDimensionsCount(ts, &nd);
        if (dc_st) ort->ReleaseStatus(dc_st);
        if (!dc_st && nd > 0) {
          outputs[i].shape.resize(nd);
          if (OrtStatus* d_st = ort->GetDimensions(ts, outputs[i].shape.data(), nd)) {
            ort->ReleaseStatus(d_st);
          }
        }
        std::size_t n_elems = 0;
        if (OrtStatus* ec_st = ort->GetTensorShapeElementCount(ts, &n_elems)) {
          ort->ReleaseStatus(ec_st);
        }
        ort->ReleaseTensorTypeAndShapeInfo(ts);
        float* ptr = nullptr;
        OrtStatus* md_st = ort->GetTensorMutableData(out_vals[i], reinterpret_cast<void**>(&ptr));
        if (md_st) ort->ReleaseStatus(md_st);
        if (n_elems > 0 && !md_st && ptr) {
          outputs[i].data.assign(ptr, ptr + n_elems);
        }
      }
      ort->ReleaseValue(out_vals[i]);
    }
    return Error::success();
  }
};

void accumulate_hann_overlap_add(const StereoFloatBuffer& chunk,
                                 std::size_t dst_offset,
                                 std::size_t valid_len,
                                 bool fade_left,
                                 bool fade_right,
                                 StereoFloatBuffer& accum,
                                 std::vector<double>& weight_sum) {
  const std::size_t total = accum.frames();
  const std::size_t fade_len = std::min<std::size_t>(valid_len / 4u, 22050u);
  for (std::size_t i = 0; i < valid_len && (dst_offset + i) < total; ++i) {
    double w = 1.0;
    if (fade_left && fade_len > 0 && i < fade_len) {
      w *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(i) / static_cast<double>(fade_len)));
    }
    if (fade_right && fade_len > 0 && (valid_len - 1u - i) < fade_len) {
      std::size_t rem = valid_len - 1u - i;
      w *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(rem) / static_cast<double>(fade_len)));
    }
    accum.left[dst_offset + i] += static_cast<float>(static_cast<double>(chunk.left[i]) * w);
    accum.right[dst_offset + i] += static_cast<float>(static_cast<double>(chunk.right[i]) * w);
    weight_sum[dst_offset + i] += w;
  }
}

void finalize_overlap_add(StereoFloatBuffer& buf, const std::vector<double>& weight_sum) {
  for (std::size_t i = 0; i < buf.frames(); ++i) {
    if (weight_sum[i] > 1e-8) {
      buf.left[i] = static_cast<float>(static_cast<double>(buf.left[i]) / weight_sum[i]);
      buf.right[i] = static_cast<float>(static_cast<double>(buf.right[i]) / weight_sum[i]);
    }
  }
}

Result<SeparationOutput> run_mdx2stem_adapter(const StereoFloatBuffer& input,
                                              const StemModelSpec& spec,
                                              const OrtSessionWrap& sess,
                                              const OnnxStemOptions& opts,
                                              StemProgressCallback progress) {
  const auto& in_shape = sess.in_shapes.empty() ? std::vector<int64_t>{} : sess.in_shapes[0];
  std::size_t dim_f = 3072;
  std::size_t dim_t = 256;
  if (in_shape.size() == 4) {
    if (in_shape[2] > 0) dim_f = static_cast<std::size_t>(in_shape[2]);
    if (in_shape[3] > 0) dim_t = static_cast<std::size_t>(in_shape[3]);
  }
  const std::size_t hop = 1024;
  const std::size_t n_fft = (dim_f == 3072) ? 6144u : (dim_f * 2u);
  const std::size_t n_frames_in = input.frames();

  StftComplexGrid mix = compute_stft_stereo(input, n_fft, hop, true, false);
  const bool hq = (opts.quality == "hq");
  const std::size_t step_t = std::max<std::size_t>(1, hq ? (dim_t / 2u) : (dim_t * 3u / 4u));

  StereoFloatBuffer vocals_acc;
  vocals_acc.sample_rate = input.sample_rate;
  vocals_acc.left.assign(n_frames_in, 0.0f);
  vocals_acc.right.assign(n_frames_in, 0.0f);
  std::vector<double> wsum(n_frames_in, 0.0);

  const std::size_t total_chunks = std::max<std::size_t>(
      1, (mix.n_frames + step_t - 1u) / step_t);
  std::vector<float> in_tensor;
  for (std::size_t c = 0; c * step_t < mix.n_frames || c == 0; ++c) {
    if (progress && !progress(0.1f + 0.85f * static_cast<float>(c) / static_cast<float>(total_chunks),
                              spec.display_name)) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }
    const std::size_t start_f = c * step_t;
    pack_mdx_stft_chunk(mix, start_f, dim_f, dim_t, in_tensor);
    std::vector<TensorIO> ins(1);
    ins[0].name = sess.in_names[0];
    ins[0].shape = {1, 4, static_cast<int64_t>(dim_f), static_cast<int64_t>(dim_t)};
    ins[0].data = std::move(in_tensor);
    std::vector<TensorIO> outs;
    if (auto e = sess.run(std::move(ins), outs); !e.ok()) {
      return Result<SeparationOutput>::failure(e);
    }
    if (outs.empty()) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::IoError, "MDX model produced no outputs"));
    }

    const std::size_t valid_f = std::min(dim_f, mix.n_bins);
    const std::size_t chunk_spec_frames = std::min(dim_t, mix.n_frames - start_f);
    StftComplexGrid chunk_grid;
    unpack_mdx_stft_chunk(outs[0].data, dim_f, dim_t, n_fft, hop, chunk_spec_frames, chunk_grid);
    (void)valid_f;

    const std::size_t start_sample = start_f * hop;
    const std::size_t rem_samples = (start_sample < n_frames_in) ? (n_frames_in - start_sample) : 0u;
    const std::size_t chunk_audio_len = std::min<std::size_t>(rem_samples, chunk_spec_frames * hop);
    if (chunk_audio_len == 0) break;
    chunk_grid.orig_frames = chunk_audio_len;
    StereoFloatBuffer voc_chunk = reconstruct_istft_stereo(chunk_grid, input.sample_rate);
    accumulate_hann_overlap_add(
        voc_chunk, start_sample, chunk_audio_len,
        c > 0, (start_f + dim_t) < mix.n_frames, vocals_acc, wsum);
    if (start_f + dim_t >= mix.n_frames) break;
  }
  finalize_overlap_add(vocals_acc, wsum);

  StereoFloatBuffer inst;
  inst.sample_rate = input.sample_rate;
  inst.left.resize(n_frames_in);
  inst.right.resize(n_frames_in);
  for (std::size_t i = 0; i < n_frames_in; ++i) {
    inst.left[i] = input.left[i] - vocals_acc.left[i];
    inst.right[i] = input.right[i] - vocals_acc.right[i];
  }

  SeparationOutput out;
  out.stems.push_back(SeparatedStem{"vocals", "Vocals", std::move(vocals_acc)});
  out.stems.push_back(SeparatedStem{"inst", "Inst", std::move(inst)});
  return Result<SeparationOutput>::success(std::move(out));
}

Result<SeparationOutput> run_htdemucs_adapter(const StereoFloatBuffer& input,
                                              const StemModelSpec& spec,
                                              const OrtSessionWrap& sess,
                                              const OnnxStemOptions& opts,
                                              StemProgressCallback progress) {
  static const char* const kIds[4] = {"drums", "bass", "other", "vocals"};
  std::array<std::string, 4> stem_ids;
  for (int k = 0; k < 4; ++k) {
    stem_ids[k] = (static_cast<std::size_t>(k) < spec.stem_ids.size() &&
                   !spec.stem_ids[static_cast<std::size_t>(k)].empty())
                      ? spec.stem_ids[static_cast<std::size_t>(k)]
                      : std::string(kIds[k]);
  }
  const auto& wave_shape = sess.in_shapes[0];
  const bool fixed_chunk = (wave_shape.size() >= 3 && wave_shape[2] > 0);
  const std::size_t default_chunk = 343980u;  // 7.8 s at 44100 Hz (HTDemucs default)
  const bool hq = (opts.quality == "hq");
  const int n_shifts = (hq && input.frames() >= 8192u) ? 2 : 1;

  auto run_pass = [&](const StereoFloatBuffer& pass_in,
                      std::array<StereoFloatBuffer, 4>& pass_out,
                      float prog_lo,
                      float prog_hi) -> Error {
    const std::size_t n_frames_pass = pass_in.frames();
    std::size_t chunk_len = fixed_chunk
                                ? static_cast<std::size_t>(wave_shape[2])
                                : std::min<std::size_t>(
                                      std::max<std::size_t>(44100u, ((n_frames_pass + 1023u) / 1024u) * 1024u),
                                      default_chunk);
    const std::size_t step = (chunk_len > 4096u)
                                 ? (hq ? (chunk_len / 2u) : (chunk_len * 3u / 4u))
                                 : chunk_len;

    for (int k = 0; k < 4; ++k) {
      pass_out[k].sample_rate = pass_in.sample_rate;
      pass_out[k].left.assign(n_frames_pass, 0.0f);
      pass_out[k].right.assign(n_frames_pass, 0.0f);
    }
    std::vector<double> wsum(n_frames_pass, 0.0);

    const std::size_t total_chunks = std::max<std::size_t>(1, (n_frames_pass + step - 1u) / step);
    for (std::size_t c = 0; c == 0 || c * step < n_frames_pass; ++c) {
      if (progress && !progress(prog_lo + (prog_hi - prog_lo) * static_cast<float>(c) / static_cast<float>(total_chunks),
                                spec.display_name)) {
        return Error::make(ErrorCode::Cancelled, "Separation cancelled");
      }
      const std::size_t start = c * step;
      const std::size_t copy_len = std::min(chunk_len, n_frames_pass - start);
      StereoFloatBuffer seg;
      seg.sample_rate = pass_in.sample_rate;
      seg.left.assign(chunk_len, 0.0f);
      seg.right.assign(chunk_len, 0.0f);
      std::copy_n(pass_in.left.data() + start, copy_len, seg.left.data());
      std::copy_n(pass_in.right.data() + start, copy_len, seg.right.data());

      {
        std::vector<TensorIO> ins;
        {
          TensorIO w_in;
          w_in.name = sess.in_names[0];
          w_in.shape = {1, 2, static_cast<int64_t>(chunk_len)};
          w_in.data.resize(2u * chunk_len);
          std::copy_n(seg.left.data(), chunk_len, w_in.data.data());
          std::copy_n(seg.right.data(), chunk_len, w_in.data.data() + chunk_len);
          ins.push_back(std::move(w_in));
        }
        if (sess.in_shapes.size() >= 2) {
          // HTDemucs second input: STFT spectrogram [1, 4, 2048, T] or [1, 2, 2048, T, 2]
          const auto& sshape = sess.in_shapes[1];
          StftComplexGrid stft = compute_stft_stereo(seg, 4096, 1024, true, true);
          std::vector<float>().swap(seg.left);
          std::vector<float>().swap(seg.right);
          std::size_t f_dim = (sshape.size() >= 3 && sshape[2] > 0) ? static_cast<std::size_t>(sshape[2]) : 2048u;
          std::size_t t_dim = (sshape.size() >= 4 && sshape[3] > 0) ? static_cast<std::size_t>(sshape[3]) : stft.n_frames;
          TensorIO s_in;
          s_in.name = sess.in_names[1];
          if (sshape.size() == 5 && sshape[4] == 2) {
            s_in.shape = {1, 2, static_cast<int64_t>(f_dim), static_cast<int64_t>(t_dim), 2};
            s_in.data.assign(2u * f_dim * t_dim * 2u, 0.0f);
            const std::size_t f_lim = std::min(f_dim, stft.n_bins);
            const std::size_t t_lim = std::min(t_dim, stft.n_frames);
            for (std::size_t f = 0; f < f_lim; ++f) {
              for (std::size_t t = 0; t < t_lim; ++t) {
                const std::size_t gidx = t * stft.n_bins + f;
                const std::size_t l_off = ((0u * f_dim + f) * t_dim + t) * 2u;
                const std::size_t r_off = ((1u * f_dim + f) * t_dim + t) * 2u;
                s_in.data[l_off + 0] = stft.left[gidx].real();
                s_in.data[l_off + 1] = stft.left[gidx].imag();
                s_in.data[r_off + 0] = stft.right[gidx].real();
                s_in.data[r_off + 1] = stft.right[gidx].imag();
              }
            }
          } else {
            s_in.shape = {1, 4, static_cast<int64_t>(f_dim), static_cast<int64_t>(t_dim)};
            s_in.data.assign(4u * f_dim * t_dim, 0.0f);
            const std::size_t plane = f_dim * t_dim;
            const std::size_t f_lim = std::min(f_dim, stft.n_bins);
            const std::size_t t_lim = std::min(t_dim, stft.n_frames);
            for (std::size_t f = 0; f < f_lim; ++f) {
              for (std::size_t t = 0; t < t_lim; ++t) {
                const std::size_t gidx = t * stft.n_bins + f;
                const std::size_t p = f * t_dim + t;
                s_in.data[0u * plane + p] = stft.left[gidx].real();
                s_in.data[1u * plane + p] = stft.left[gidx].imag();
                s_in.data[2u * plane + p] = stft.right[gidx].real();
                s_in.data[3u * plane + p] = stft.right[gidx].imag();
              }
            }
          }
          ins.push_back(std::move(s_in));
        } else {
          std::vector<float>().swap(seg.left);
          std::vector<float>().swap(seg.right);
        }

        std::vector<TensorIO> outs;
        if (auto e = sess.run(std::move(ins), outs); !e.ok()) {
          return e;
        }
        if (outs.empty()) {
          return Error::make(ErrorCode::IoError, "HTDemucs produced no outputs");
        }

        std::array<StereoFloatBuffer, 4> chunk_stems;
        for (int k = 0; k < 4; ++k) {
          chunk_stems[k].sample_rate = pass_in.sample_rate;
          chunk_stems[k].left.assign(copy_len, 0.0f);
          chunk_stems[k].right.assign(copy_len, 0.0f);
        }

        if (outs.size() >= 4 && outs[0].data.size() >= 2u * chunk_len &&
            (outs[0].shape.empty() || outs[0].shape.size() <= 3)) {
          for (int k = 0; k < 4; ++k) {
            std::copy_n(outs[static_cast<std::size_t>(k)].data.data(), copy_len, chunk_stems[k].left.data());
            std::copy_n(outs[static_cast<std::size_t>(k)].data.data() + chunk_len, copy_len, chunk_stems[k].right.data());
          }
          std::vector<TensorIO>().swap(outs);
        } else {
          // Pick time_output [1, 4, 2, chunk_len] and optional un-summed freq_output [1, 4, 4, f_dim, t_dim].
          std::size_t wave_idx = outs.size() - 1u;
          std::size_t freq_idx = outs.size();
          for (std::size_t oi = 0; oi < outs.size(); ++oi) {
            const auto& o = outs[oi];
            if (o.shape.size() == 4 && o.shape[1] == 4 && o.shape[2] == 2) {
              wave_idx = oi;
            } else if (o.shape.size() == 5 && o.shape[1] == 4 && o.shape[2] == 4) {
              freq_idx = oi;
            }
          }
          if (outs[wave_idx].data.size() < 4u * 2u * chunk_len) {
            return Error::make(ErrorCode::IoError, "Unexpected HTDemucs output shape");
          }
          for (int k = 0; k < 4; ++k) {
            const std::size_t base_k = static_cast<std::size_t>(k) * 2u * chunk_len;
            std::copy_n(outs[wave_idx].data.data() + base_k, copy_len, chunk_stems[k].left.data());
            std::copy_n(outs[wave_idx].data.data() + base_k + chunk_len, copy_len, chunk_stems[k].right.data());
          }
          std::vector<float> freq_data;
          std::size_t f_dim = 0;
          std::size_t t_dim = 0;
          if (freq_idx < outs.size()) {
            f_dim = static_cast<std::size_t>(outs[freq_idx].shape[3]);
            t_dim = static_cast<std::size_t>(outs[freq_idx].shape[4]);
            freq_data = std::move(outs[freq_idx].data);
          }
          // Release wave_out and any other ORT output copies before running 4 iSTFT passes.
          std::vector<TensorIO>().swap(outs);

          const std::size_t plane = f_dim * t_dim;
          const std::size_t stem_stride = 4u * plane;
          if (f_dim > 0 && t_dim > 0 && freq_data.size() >= 4u * stem_stride) {
            const std::size_t n_fft_ht = 4096u;
            const std::size_t hop_ht = 1024u;
            const std::size_t n_bins_ht = n_fft_ht / 2u + 1u;
            const std::size_t f_lim = std::min(f_dim, n_bins_ht);
            StftComplexGrid fg;
            fg.n_fft = n_fft_ht;
            fg.hop_length = hop_ht;
            fg.n_bins = n_bins_ht;
            fg.n_frames = t_dim;
            fg.orig_frames = chunk_len;
            fg.normalized = true;
            fg.left.resize(t_dim * n_bins_ht);
            fg.right.resize(t_dim * n_bins_ht);
            for (int k = 0; k < 4; ++k) {
              std::fill(fg.left.begin(), fg.left.end(), std::complex<float>(0.0f, 0.0f));
              std::fill(fg.right.begin(), fg.right.end(), std::complex<float>(0.0f, 0.0f));
              const std::size_t base_k = static_cast<std::size_t>(k) * stem_stride;
              for (std::size_t f = 0; f < f_lim; ++f) {
                for (std::size_t t = 0; t < t_dim; ++t) {
                  const std::size_t p = f * t_dim + t;
                  const std::size_t gidx = t * n_bins_ht + f;
                  fg.left[gidx] = std::complex<float>(
                      freq_data[base_k + 0u * plane + p],
                      freq_data[base_k + 1u * plane + p]);
                  fg.right[gidx] = std::complex<float>(
                      freq_data[base_k + 2u * plane + p],
                      freq_data[base_k + 3u * plane + p]);
                }
              }
              StereoFloatBuffer fw = reconstruct_istft_stereo(fg, pass_in.sample_rate);
              const std::size_t n_add = std::min(copy_len, fw.frames());
              for (std::size_t i = 0; i < n_add; ++i) {
                chunk_stems[k].left[i] += fw.left[i];
                chunk_stems[k].right[i] += fw.right[i];
              }
            }
            std::vector<float>().swap(freq_data);
          }
        }

        const std::size_t fade_len = std::min<std::size_t>(copy_len / 4u, 22050u);
        const bool fade_l = (c > 0);
        const bool fade_r = (start + chunk_len < n_frames_pass);
        for (std::size_t i = 0; i < copy_len && (start + i) < n_frames_pass; ++i) {
          double w = 1.0;
          if (fade_l && fade_len > 0 && i < fade_len) {
            w *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(i) / static_cast<double>(fade_len)));
          }
          if (fade_r && fade_len > 0 && (copy_len - 1u - i) < fade_len) {
            std::size_t rem = copy_len - 1u - i;
            w *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(rem) / static_cast<double>(fade_len)));
          }
          for (int k = 0; k < 4; ++k) {
            pass_out[k].left[start + i] += static_cast<float>(static_cast<double>(chunk_stems[k].left[i]) * w);
            pass_out[k].right[start + i] += static_cast<float>(static_cast<double>(chunk_stems[k].right[i]) * w);
          }
          wsum[start + i] += w;
        }
      }
      if (start + chunk_len >= n_frames_pass) break;
    }

    for (int k = 0; k < 4; ++k) {
      finalize_overlap_add(pass_out[k], wsum);
    }
    return Error::success();
  };

  std::array<StereoFloatBuffer, 4> accum;
  if (auto e = run_pass(input, accum, 0.1f, (n_shifts > 1) ? 0.525f : 0.95f); !e.ok()) {
    return Result<SeparationOutput>::failure(e);
  }
  if (n_shifts > 1) {
    const std::size_t shift_n = std::min<std::size_t>(11025u, input.frames() / 4u);
    StereoFloatBuffer shifted;
    shifted.sample_rate = input.sample_rate;
    shifted.left.assign(shift_n + input.frames(), 0.0f);
    shifted.right.assign(shift_n + input.frames(), 0.0f);
    std::copy_n(input.left.data(), input.frames(), shifted.left.data() + shift_n);
    std::copy_n(input.right.data(), input.frames(), shifted.right.data() + shift_n);
    std::array<StereoFloatBuffer, 4> pass2;
    if (auto e = run_pass(shifted, pass2, 0.525f, 0.95f); !e.ok()) {
      return Result<SeparationOutput>::failure(e);
    }
    for (int k = 0; k < 4; ++k) {
      for (std::size_t i = 0; i < input.frames(); ++i) {
        accum[k].left[i] = 0.5f * (accum[k].left[i] + pass2[k].left[i + shift_n]);
        accum[k].right[i] = 0.5f * (accum[k].right[i] + pass2[k].right[i + shift_n]);
      }
    }
  }

  SeparationOutput out;
  for (int k = 0; k < 4; ++k) {
    out.stems.push_back(SeparatedStem{stem_ids[k], stem_display_label(stem_ids[k]),
                                      std::move(accum[k])});
  }
  return Result<SeparationOutput>::success(std::move(out));
}

Result<SeparationOutput> run_mdx23c_adapter(const StereoFloatBuffer& input,
                                            const StemModelSpec& spec,
                                            const OrtSessionWrap& sess,
                                            const OnnxStemOptions& opts,
                                            StemProgressCallback progress) {
  const auto& in_shape = sess.in_shapes.empty() ? std::vector<int64_t>{} : sess.in_shapes[0];
  std::size_t dim_f = 1024;
  std::size_t dim_t = 256;
  if (in_shape.size() == 4) {
    if (in_shape[2] > 0) dim_f = static_cast<std::size_t>(in_shape[2]);
    if (in_shape[3] > 0) dim_t = static_cast<std::size_t>(in_shape[3]);
  }
  const std::size_t n_fft = dim_f * 2u;
  const std::size_t hop = std::max<std::size_t>(128u, n_fft / 4u);
  const std::size_t n_frames_in = input.frames();

  static const char* const kDefIds[6] = {"kick", "snare", "toms", "hh", "ride", "crash"};
  std::size_t n_stems = !spec.stem_ids.empty() ? spec.stem_ids.size() : 6u;
  if (!sess.out_shapes.empty() && sess.out_shapes[0].size() == 5 && sess.out_shapes[0][1] > 0) {
    n_stems = static_cast<std::size_t>(sess.out_shapes[0][1]);
  }
  std::vector<std::string> stem_ids;
  stem_ids.reserve(n_stems);
  for (std::size_t s = 0; s < n_stems; ++s) {
    if (s < spec.stem_ids.size() && !spec.stem_ids[s].empty()) {
      stem_ids.push_back(spec.stem_ids[s]);
    } else if (s < 6u) {
      stem_ids.emplace_back(kDefIds[s]);
    } else {
      stem_ids.push_back("stem" + std::to_string(s + 1u));
    }
  }

  StftComplexGrid mix = compute_stft_stereo(input, n_fft, hop, true, false);
  const bool hq = (opts.quality == "hq");
  const std::size_t step_t = std::max<std::size_t>(1, hq ? (dim_t / 2u) : (dim_t * 3u / 4u));

  std::vector<StereoFloatBuffer> stem_acc(n_stems);
  for (std::size_t s = 0; s < n_stems; ++s) {
    stem_acc[s].sample_rate = input.sample_rate;
    stem_acc[s].left.assign(n_frames_in, 0.0f);
    stem_acc[s].right.assign(n_frames_in, 0.0f);
  }
  std::vector<double> wsum(n_frames_in, 0.0);

  const std::size_t stem_elems = 4u * dim_f * dim_t;
  const std::size_t total_chunks = std::max<std::size_t>(1, (mix.n_frames + step_t - 1u) / step_t);
  std::vector<float> in_tensor;
  std::vector<float> stem_slice;

  for (std::size_t c = 0; c * step_t < mix.n_frames || c == 0; ++c) {
    if (progress && !progress(0.1f + 0.85f * static_cast<float>(c) / static_cast<float>(total_chunks),
                              spec.display_name)) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }
    const std::size_t start_f = c * step_t;
    pack_mdx_stft_chunk(mix, start_f, dim_f, dim_t, in_tensor);
    std::vector<TensorIO> ins(1);
    ins[0].name = sess.in_names[0];
    ins[0].shape = {1, 4, static_cast<int64_t>(dim_f), static_cast<int64_t>(dim_t)};
    ins[0].data = std::move(in_tensor);
    std::vector<TensorIO> outs;
    if (auto e = sess.run(std::move(ins), outs); !e.ok()) {
      return Result<SeparationOutput>::failure(e);
    }
    if (outs.empty() || outs[0].data.size() < n_stems * stem_elems) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::IoError, "MDX23C output shape mismatch"));
    }

    const std::size_t chunk_spec_frames = std::min(dim_t, mix.n_frames - start_f);
    const std::size_t start_sample = start_f * hop;
    const std::size_t rem_samples = (start_sample < n_frames_in) ? (n_frames_in - start_sample) : 0u;
    const std::size_t chunk_audio_len = std::min<std::size_t>(rem_samples, chunk_spec_frames * hop);
    if (chunk_audio_len == 0) break;

    const std::size_t fade_len = std::min<std::size_t>(chunk_audio_len / 4u, 22050u);
    const bool fade_l = (c > 0);
    const bool fade_r = (start_f + dim_t < mix.n_frames);
    for (std::size_t i = 0; i < chunk_audio_len && (start_sample + i) < n_frames_in; ++i) {
      double w = 1.0;
      if (fade_l && fade_len > 0 && i < fade_len) {
        w *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(i) / static_cast<double>(fade_len)));
      }
      if (fade_r && fade_len > 0 && (chunk_audio_len - 1u - i) < fade_len) {
        std::size_t rem = chunk_audio_len - 1u - i;
        w *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(rem) / static_cast<double>(fade_len)));
      }
      wsum[start_sample + i] += w;
    }

    std::vector<double> dummy_w(n_frames_in, 0.0);
    for (std::size_t s = 0; s < n_stems; ++s) {
      const float* src_s = outs[0].data.data() + s * stem_elems;
      stem_slice.assign(src_s, src_s + stem_elems);
      StftComplexGrid chunk_grid;
      unpack_mdx_stft_chunk(stem_slice, dim_f, dim_t, n_fft, hop, chunk_spec_frames, chunk_grid);
      chunk_grid.orig_frames = chunk_audio_len;
      StereoFloatBuffer sc = reconstruct_istft_stereo(chunk_grid, input.sample_rate);
      std::fill(dummy_w.begin() + static_cast<std::ptrdiff_t>(start_sample),
                dummy_w.begin() + static_cast<std::ptrdiff_t>(std::min(n_frames_in, start_sample + chunk_audio_len)),
                0.0);
      accumulate_hann_overlap_add(sc, start_sample, chunk_audio_len, fade_l, fade_r, stem_acc[s], dummy_w);
    }
    if (start_f + dim_t >= mix.n_frames) break;
  }

  SeparationOutput out;
  for (std::size_t s = 0; s < n_stems; ++s) {
    finalize_overlap_add(stem_acc[s], wsum);
    out.stems.push_back(SeparatedStem{stem_ids[s], stem_display_label(stem_ids[s]), std::move(stem_acc[s])});
  }
  return Result<SeparationOutput>::success(std::move(out));
}

Result<SeparationOutput> run_spleeter_single_session(
    const StereoFloatBuffer& input,
    const StemModelSpec& spec,
    const OrtSessionWrap& sess,
    const OnnxStemOptions& opts,
    StemProgressCallback progress) {
  const auto& in_shape = sess.in_shapes[0];
  const std::vector<std::string> stem_ids = !spec.stem_ids.empty()
      ? spec.stem_ids
      : std::vector<std::string>{"vocals", "accompaniment"};
  const std::size_t n_stems = stem_ids.size();

  // Case 1: Waveform input [N, 2] or [1, 2, L]
  if (in_shape.size() == 2 && (in_shape[1] == 2 || in_shape[0] == 2)) {
    TensorIO ins;
    ins.name = sess.in_names[0];
    const bool chan_last = (in_shape[1] == 2);
    const std::size_t N = input.frames();
    if (chan_last) {
      ins.shape = {static_cast<int64_t>(N), 2};
      ins.data.resize(N * 2u);
      for (std::size_t i = 0; i < N; ++i) {
        ins.data[i * 2u] = input.left[i];
        ins.data[i * 2u + 1u] = input.right[i];
      }
    } else {
      ins.shape = {2, static_cast<int64_t>(N)};
      ins.data.resize(N * 2u);
      std::copy_n(input.left.data(), N, ins.data.data());
      std::copy_n(input.right.data(), N, ins.data.data() + N);
    }
    std::vector<TensorIO> outs;
    if (auto e = sess.run({std::move(ins)}, outs); !e.ok()) return Result<SeparationOutput>::failure(e);
    if (outs.empty()) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::IoError, "Spleeter produced no outputs"));
    }
    SeparationOutput out;
    for (std::size_t s = 0; s < std::min(n_stems, outs.size()); ++s) {
      StereoFloatBuffer sb;
      sb.sample_rate = input.sample_rate;
      sb.left.resize(N, 0.0f);
      sb.right.resize(N, 0.0f);
      const auto& d = outs[s].data;
      if (d.size() >= N * 2u) {
        if (chan_last) {
          for (std::size_t i = 0; i < N; ++i) {
            sb.left[i] = d[i * 2u];
            sb.right[i] = d[i * 2u + 1u];
          }
        } else {
          std::copy_n(d.data(), N, sb.left.data());
          std::copy_n(d.data() + N, N, sb.right.data());
        }
      }
      out.stems.push_back(SeparatedStem{stem_ids[s], stem_display_label(stem_ids[s]), std::move(sb)});
    }
    return Result<SeparationOutput>::success(std::move(out));
  }

  // Case 2: STFT magnitude spectrogram [2, W, T, F] / [B, 2, T, F] / [B, 2, F, T] / [B, T, F, 2]
  const std::size_t n_fft = 4096;
  const std::size_t hop = 1024;
  StftComplexGrid mix = compute_stft_stereo(input, n_fft, hop, true, false);
  const SpleeterTensorSpec tspec = resolve_spleeter_tensor_spec(in_shape, mix.n_frames);
  const std::size_t dim_t = tspec.dim_t;
  const std::size_t dim_f = tspec.dim_f;

  std::vector<std::vector<float>> mags_l(n_stems, std::vector<float>(mix.n_frames * dim_f, 0.0f));
  std::vector<std::vector<float>> mags_r(n_stems, std::vector<float>(mix.n_frames * dim_f, 0.0f));
  std::vector<float> mag_w(mix.n_frames, 0.0f);

  const bool hq = (opts.quality == "hq");
  const std::size_t step_t = (hq && mix.n_frames > dim_t)
                                 ? std::max<std::size_t>(1, dim_t / 2u)
                                 : dim_t;
  const std::size_t total_segs = std::max<std::size_t>(1, (mix.n_frames + step_t - 1u) / step_t);
  for (std::size_t seg = 0; seg * step_t < mix.n_frames; ++seg) {
    if (progress && !progress(0.1f + 0.75f * static_cast<float>(seg) / static_cast<float>(total_segs),
                              spec.display_name)) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }
    const std::size_t tf0 = seg * step_t;
    const std::size_t t_valid = std::min(dim_t, mix.n_frames - tf0);

    TensorIO in_t;
    in_t.name = sess.in_names[0];
    in_t.shape.assign(tspec.shape.begin(), tspec.shape.end());
    pack_spleeter_stft_segment(mix, tspec, tf0, in_t.data);

    std::vector<TensorIO> outs;
    if (auto e = sess.run({std::move(in_t)}, outs); !e.ok()) {
      return Result<SeparationOutput>::failure(e);
    }
    if (outs.empty()) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::IoError, "Spleeter model produced no outputs"));
    }

    const std::size_t plane = 2u * dim_t * dim_f;
    for (std::size_t s = 0; s < n_stems; ++s) {
      const float* p = nullptr;
      if (outs.size() >= n_stems && outs[s].data.size() >= plane) {
        p = outs[s].data.data();
      } else if (outs.size() == 1 && outs[0].data.size() >= n_stems * plane) {
        p = outs[0].data.data() + s * plane;
      }
      accumulate_spleeter_stem_output(p, tspec, tf0, t_valid, mags_l[s], mags_r[s]);
    }
    for (std::size_t t = 0; t < t_valid; ++t) {
      mag_w[tf0 + t] += 1.0f;
    }
    if (tf0 + dim_t >= mix.n_frames) break;
  }

  for (std::size_t t = 0; t < mix.n_frames; ++t) {
    if (mag_w[t] > 1.0f) {
      const float inv = 1.0f / mag_w[t];
      for (std::size_t s = 0; s < n_stems; ++s) {
        for (std::size_t f = 0; f < dim_f; ++f) {
          mags_l[s][t * dim_f + f] *= inv;
          mags_r[s][t * dim_f + f] *= inv;
        }
      }
    }
  }

  std::vector<StftComplexGrid> masked_grids;
  apply_wiener_masks(mix, mags_l, mags_r, dim_f, masked_grids);

  SeparationOutput out;
  for (std::size_t s = 0; s < n_stems; ++s) {
    StereoFloatBuffer sb = reconstruct_istft_stereo(masked_grids[s], input.sample_rate);
    out.stems.push_back(SeparatedStem{stem_ids[s], stem_display_label(stem_ids[s]), std::move(sb)});
  }
  return Result<SeparationOutput>::success(std::move(out));
}

Result<SeparationOutput> run_spleeter4_multi_adapter(
    const StereoFloatBuffer& input,
    const StemModelSpec& spec,
    const OrtApi* ort,
    const std::string& model_path,
    const OnnxStemOptions& opts,
    StemProgressCallback progress) {
  static const char* const kOrder[4] = {"vocals", "drums", "bass", "other"};
  fs::path base_dir = fs::path(model_path).parent_path();
  std::vector<std::string> stem_paths(4);
  for (std::size_t s = 0; s < 4; ++s) {
    std::string fname = std::string("spleeter_4stems_") + kOrder[s] + ".onnx";
    for (const auto& mf : spec.files) {
      if (mf.filename.find(kOrder[s]) != std::string::npos) {
        fname = mf.filename;
        break;
      }
    }
    stem_paths[s] = (base_dir / fname).string();
    std::error_code ec;
    if (!fs::is_regular_file(stem_paths[s], ec)) {
      return Result<SeparationOutput>::failure(
          Error::make(ErrorCode::IoError, "Missing Spleeter 4-stem file: " + fname));
    }
  }

  const std::size_t n_fft = 4096;
  const std::size_t hop = 1024;
  StftComplexGrid mix = compute_stft_stereo(input, n_fft, hop, true, false);
  std::vector<std::vector<float>> mags_l(4);
  std::vector<std::vector<float>> mags_r(4);
  std::size_t model_bins = 1024;

  for (std::size_t s = 0; s < 4; ++s) {
    if (progress && !progress(0.08f + 0.72f * static_cast<float>(s) / 4.0f,
                              std::string("Separating ") + stem_display_label(kOrder[s]))) {
      return Result<SeparationOutput>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
    }
    OrtSessionWrap sub;
    if (auto e = sub.open(ort, stem_paths[s], compute_ort_session_policy(spec, opts.threads)); !e.ok()) {
      return Result<SeparationOutput>::failure(e);
    }
    StemModelSpec single = spec;
    single.stem_ids = {kOrder[s]};
    const SpleeterTensorSpec tspec = resolve_spleeter_tensor_spec(sub.in_shapes[0], mix.n_frames);
    const std::size_t dim_t = tspec.dim_t;
    const std::size_t dim_f = tspec.dim_f;
    model_bins = dim_f;
    mags_l[s].assign(mix.n_frames * dim_f, 0.0f);
    mags_r[s].assign(mix.n_frames * dim_f, 0.0f);
    std::vector<float> mag_w(mix.n_frames, 0.0f);
    const bool hq = (opts.quality == "hq");
    const std::size_t step_t = (hq && mix.n_frames > dim_t)
                                   ? std::max<std::size_t>(1, dim_t / 2u)
                                   : dim_t;

    for (std::size_t seg = 0; seg * step_t < mix.n_frames; ++seg) {
      const std::size_t tf0 = seg * step_t;
      const std::size_t t_valid = std::min(dim_t, mix.n_frames - tf0);
      TensorIO in_t;
      in_t.name = sub.in_names[0];
      in_t.shape.assign(tspec.shape.begin(), tspec.shape.end());
      pack_spleeter_stft_segment(mix, tspec, tf0, in_t.data);

      std::vector<TensorIO> outs;
      if (auto e = sub.run({std::move(in_t)}, outs); !e.ok()) {
        return Result<SeparationOutput>::failure(e);
      }
      if (outs.empty() || outs[0].data.size() < 2u * dim_t * dim_f) continue;
      accumulate_spleeter_stem_output(
          outs[0].data.data(), tspec, tf0, t_valid, mags_l[s], mags_r[s]);
      for (std::size_t t = 0; t < t_valid; ++t) {
        mag_w[tf0 + t] += 1.0f;
      }
      if (tf0 + dim_t >= mix.n_frames) break;
    }
    for (std::size_t t = 0; t < mix.n_frames; ++t) {
      if (mag_w[t] > 1.0f) {
        const float inv = 1.0f / mag_w[t];
        for (std::size_t f = 0; f < dim_f; ++f) {
          mags_l[s][t * dim_f + f] *= inv;
          mags_r[s][t * dim_f + f] *= inv;
        }
      }
    }
  }

  std::vector<StftComplexGrid> masked_grids;
  apply_wiener_masks(mix, mags_l, mags_r, model_bins, masked_grids);

  SeparationOutput out;
  for (std::size_t s = 0; s < 4; ++s) {
    StereoFloatBuffer sb = reconstruct_istft_stereo(masked_grids[s], input.sample_rate);
    out.stems.push_back(SeparatedStem{kOrder[s], stem_display_label(kOrder[s]), std::move(sb)});
  }
  return Result<SeparationOutput>::success(std::move(out));
}

}  // namespace
#endif  // CRATEBRIDGE_HAS_ORT_HEADER && !defined(_WIN32)

Result<SeparationOutput> separate_onnx_chunked(const StereoFloatBuffer& input,
                                               const StemModelSpec& spec,
                                               const std::string& model_path,
                                               StemProgressCallback progress,
                                               const OnnxStemOptions& options) {
  if (input.sample_rate == 0 || input.frames() == 0) {
    return Result<SeparationOutput>::failure(Error::make(ErrorCode::InvalidPath, "Empty audio input"));
  }
  if (spec.backend != StemBackendKind::Onnx || spec.filename.empty()) {
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::InvalidPath, "Selected algorithm is not an ONNX model"));
  }

  std::error_code ec;
  if (model_path.empty() || !fs::is_regular_file(model_path, ec)) {
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::IoError, "Model weights not installed: " + spec.filename));
  }

#ifdef _WIN32
  return Result<SeparationOutput>::failure(Error::make(
      ErrorCode::Unsupported,
      "ONNX Runtime shared library (libonnxruntime.so) not installed. Use Fast DSP or install ONNX Runtime from Stems -> Models."));
#else
  std::string ort_path;
  std::string ort_err;
  void* handle = nullptr;
  if (!open_ort_library(&ort_path, &ort_err, &handle) || !handle) {
    if (!ort_err.empty()) {
      return Result<SeparationOutput>::failure(Error::make(
          ErrorCode::Unsupported,
          "ONNX Runtime failed to load (" + ort_err + "). Use Fast DSP or reinstall ONNX Runtime from Stems -> Models."));
    }
    return Result<SeparationOutput>::failure(Error::make(
        ErrorCode::Unsupported,
        "ONNX Runtime shared library (libonnxruntime.so) not installed. Use Fast DSP or install ONNX Runtime from Stems -> Models."));
  }

  // Protect live acvs session from OOM on 4 GB G2 hardware (panic_on_oom=1).
  const std::uint64_t min_ram = recommended_min_ram_bytes(spec);
  if (read_available_ram_bytes() < min_ram) {
    ::dlclose(handle);
    return Result<SeparationOutput>::failure(Error::make(
        ErrorCode::IoError,
        "Insufficient free RAM for ONNX stem model; trim [S, E] shorter or use Fast DSP."));
  }

  if (progress && !progress(0.05f, "Loading ONNX model")) {
    ::dlclose(handle);
    return Result<SeparationOutput>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
  }

#if CRATEBRIDGE_HAS_ORT_HEADER
  using GetApiBaseFn = const OrtApiBase* (*)(void);
  auto get_api_base = reinterpret_cast<GetApiBaseFn>(::dlsym(handle, "OrtGetApiBase"));
  const OrtApi* ort = (get_api_base && get_api_base())
                          ? get_api_base()->GetApi(ORT_API_VERSION)
                          : nullptr;
  if (!ort) {
    ::dlclose(handle);
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::Unsupported, "Incompatible ONNX Runtime C API version"));
  }

  std::string adapter = spec.adapter;
  if (adapter.empty()) {
    if (spec.id == "2stem") adapter = "mdx2stem";
    else if (spec.id == "htdemucs" || spec.id == "htdemucs_ft" || spec.id == "drumsep_v2") adapter = "htdemucs";
    else if (spec.id == "drumsep_6stems") adapter = "mdx23c";
    else if (spec.id == "spleeter_2stems") adapter = "spleeter2";
    else if (spec.id == "spleeter_4stems") adapter = "spleeter4_multi";
    else if (spec.id == "spleeter_5stems") adapter = "spleeter5";
  }

  Result<SeparationOutput> res = Result<SeparationOutput>::failure(
      Error::make(ErrorCode::Unsupported, "Unsupported ONNX model adapter: " + adapter));
  if (adapter == "spleeter4_multi") {
    res = run_spleeter4_multi_adapter(input, spec, ort, model_path, options, progress);
  } else {
    OrtSessionWrap sess;
    const OrtSessionPolicy policy = compute_ort_session_policy(spec, options.threads);
    if (auto e = sess.open(ort, model_path, policy); !e.ok()) {
      ::dlclose(handle);
      trim_heap_after_ort();
      return Result<SeparationOutput>::failure(e);
    }
    if (adapter == "mdx2stem") {
      res = run_mdx2stem_adapter(input, spec, sess, options, progress);
    } else if (adapter == "mdx23c") {
      res = run_mdx23c_adapter(input, spec, sess, options, progress);
    } else if (adapter == "htdemucs") {
      res = run_htdemucs_adapter(input, spec, sess, options, progress);
    } else if (adapter == "spleeter2" || adapter == "spleeter5") {
      res = run_spleeter_single_session(input, spec, sess, options, progress);
    }
  }
  ::dlclose(handle);
  trim_heap_after_ort();
  return res;
#else
  ::dlclose(handle);
  return Result<SeparationOutput>::failure(Error::make(
      ErrorCode::Unsupported,
      "Binary built without ONNX Runtime C API headers; use Fast DSP or an ONNX-enabled release build."));
#endif
#endif
}

std::uint64_t recommended_min_ram_bytes(const StemModelSpec& spec) {
  if (is_heavy_htdemucs_ft_spec(spec)) {
    return 2800ull * 1024ull * 1024ull;
  }
  if (is_heavy_drumsep_v2_spec(spec)) {
    return 1800ull * 1024ull * 1024ull;
  }
  if (spec.approx_bytes >= 350ull * 1024ull * 1024ull) {
    return 512ull * 1024ull * 1024ull;
  }
  if (spec.stem_count >= 4 || spec.approx_bytes >= 150ull * 1024ull * 1024ull) {
    return 384ull * 1024ull * 1024ull;
  }
  return 192ull * 1024ull * 1024ull;
}

OrtSessionPolicy compute_ort_session_policy(const StemModelSpec& spec, int requested_threads) {
  OrtSessionPolicy p;
  p.disable_cpu_mem_arena = true;
  p.disable_mem_pattern = true;
  p.intra_op_threads = (is_heavy_drumsep_v2_spec(spec) || is_heavy_htdemucs_ft_spec(spec))
                           ? 1
                           : std::clamp(requested_threads, 1, 4);
  return p;
}

}  // namespace cratebridge
