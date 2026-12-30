#pragma once

#include <cstdint>
#include <string>

#include "core/error.hpp"
#include "preview/audio_buffer.hpp"
#include "stems/model_manager.hpp"
#include "stems/stem_types.hpp"

namespace cratebridge {

// Reads available system RAM in bytes (/proc/meminfo MemAvailable on Linux).
std::uint64_t read_available_ram_bytes(std::uint64_t* out_total_bytes = nullptr);

// Parses MemAvailable / MemTotal from /proc/meminfo-formatted text (for tests).
bool parse_proc_meminfo_bytes(const std::string& meminfo_text,
                              std::uint64_t& out_avail_bytes,
                              std::uint64_t* out_total_bytes = nullptr);

// Returns true when libonnxruntime.so can be located/opened at runtime.
bool onnx_runtime_available(std::string* out_resolved_path = nullptr);

// Runs memory-bounded overlap-add ONNX stem inference via runtime-loaded
// libonnxruntime.so (intra_op <= 2, inter_op = 1, allow_spinning = 0).
Result<SeparationOutput> separate_onnx_chunked(const StereoFloatBuffer& input,
                                               const StemModelSpec& spec,
                                               const std::string& model_path,
                                               StemProgressCallback progress = nullptr);

}  // namespace cratebridge
