#pragma once

#include <complex>
#include <cstdint>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"
#include "stems/model_manager.hpp"
#include "stems/stem_types.hpp"

namespace cratebridge {

// Parses Linux /proc/meminfo text; returns true when MemAvailable or MemFree is found.
bool parse_proc_meminfo_bytes(const std::string& meminfo_text,
                              std::uint64_t& out_avail_bytes,
                              std::uint64_t* out_total_bytes = nullptr);

// Reads available RAM in bytes (Linux /proc/meminfo; conservative fallback elsewhere).
std::uint64_t read_available_ram_bytes(std::uint64_t* out_total_bytes = nullptr);

// Checks if libonnxruntime.so is discoverable and loadable; populates out_error with dlerror() on load failures.
bool onnx_runtime_available(std::string* out_resolved_path = nullptr,
                            std::string* out_error = nullptr);

// Pure C++ mixed-radix FFT / STFT / iSTFT utilities used by ONNX tensor adapters (and tests).
void fft_complex_inplace(std::vector<std::complex<float>>& buf, bool inverse);

struct StftComplexGrid {
  std::size_t n_fft = 4096;
  std::size_t hop_length = 1024;
  std::size_t n_bins = 2049;
  std::size_t n_frames = 0;
  std::size_t orig_frames = 0;
  bool normalized = false;
  // Row-major [frame * n_bins + bin]
  std::vector<std::complex<float>> left;
  std::vector<std::complex<float>> right;
};

StftComplexGrid compute_stft_stereo(const StereoFloatBuffer& audio,
                                    std::size_t n_fft,
                                    std::size_t hop_length,
                                    bool center = true,
                                    bool normalized = false);

StereoFloatBuffer reconstruct_istft_stereo(const StftComplexGrid& grid,
                                           std::uint32_t sample_rate);

// Pure tensor packing & Wiener masking helpers for unit verification without ORT weights.
void pack_mdx_stft_chunk(const StftComplexGrid& grid,
                         std::size_t start_frame,
                         std::size_t dim_f,
                         std::size_t dim_t,
                         std::vector<float>& out_tensor);

void unpack_mdx_stft_chunk(const std::vector<float>& tensor,
                           std::size_t dim_f,
                           std::size_t dim_t,
                           std::size_t n_fft,
                           std::size_t hop_length,
                           std::size_t valid_frames,
                           StftComplexGrid& out_grid);

void apply_wiener_masks(const StftComplexGrid& mix,
                        const std::vector<std::vector<float>>& stem_mags_l,
                        const std::vector<std::vector<float>>& stem_mags_r,
                        std::size_t model_bins,
                        std::vector<StftComplexGrid>& out_grids);

// Memory & ORT session policy helpers (hardened for 4 GB panic_on_oom targets).
struct OrtSessionPolicy {
  bool disable_cpu_mem_arena = true;
  bool disable_mem_pattern = true;
  int intra_op_threads = 2;
};

std::uint64_t recommended_min_ram_bytes(const StemModelSpec& spec);
OrtSessionPolicy compute_ort_session_policy(const StemModelSpec& spec, int requested_threads = 2);

// Runs ONNX stem separation via dlopen("libonnxruntime.so") + per-model tensor adapters.
Result<SeparationOutput> separate_onnx_chunked(const StereoFloatBuffer& input,
                                               const StemModelSpec& spec,
                                               const std::string& model_path,
                                               StemProgressCallback progress = nullptr,
                                               const OnnxStemOptions& options = {});

}  // namespace cratebridge
