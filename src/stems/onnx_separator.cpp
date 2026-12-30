#include "stems/onnx_separator.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#ifndef _WIN32
#include <dlfcn.h>
#include <unistd.h>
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
  cands.emplace_back("/data/mpc-addins/cratebridge/lib/libonnxruntime.so");
  cands.emplace_back("libonnxruntime.so");
  cands.emplace_back("libonnxruntime.so.1");
  return cands;
}
#endif

}  // namespace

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

bool onnx_runtime_available(std::string* out_resolved_path) {
#ifdef _WIN32
  (void)out_resolved_path;
  return false;
#else
  for (const auto& cand : candidate_ort_library_paths()) {
    if (cand.find('/') != std::string::npos) {
      std::error_code ec;
      if (!fs::is_regular_file(cand, ec)) continue;
    }
    void* handle = ::dlopen(cand.c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (!handle) continue;
    void* sym = ::dlsym(handle, "OrtGetApiBase");
    ::dlclose(handle);
    if (sym) {
      if (out_resolved_path) *out_resolved_path = cand;
      return true;
    }
  }
  return false;
#endif
}

Result<SeparationOutput> separate_onnx_chunked(const StereoFloatBuffer& input,
                                               const StemModelSpec& spec,
                                               const std::string& model_path,
                                               StemProgressCallback progress) {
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

  std::string ort_path;
  if (!onnx_runtime_available(&ort_path)) {
    return Result<SeparationOutput>::failure(Error::make(
        ErrorCode::Unsupported,
        "ONNX Runtime shared library (libonnxruntime.so) not installed. Use Fast DSP or install ONNX Runtime into CrateBridge/lib/."));
  }

  // Protect live acvs session from OOM on 4 GB G2 hardware.
  const std::uint64_t min_ram = (spec.stem_count >= 4)
                                    ? (384ull * 1024ull * 1024ull)
                                    : (192ull * 1024ull * 1024ull);
  if (read_available_ram_bytes() < min_ram) {
    return Result<SeparationOutput>::failure(Error::make(
        ErrorCode::IoError,
        "Insufficient free RAM for ONNX stem model; trim [S, E] shorter or use Fast DSP."));
  }

  if (progress && !progress(0.05f, "Loading ONNX model")) {
    return Result<SeparationOutput>::failure(Error::make(ErrorCode::Cancelled, "Separation cancelled"));
  }

#if CRATEBRIDGE_HAS_ORT_HEADER && !defined(_WIN32)
  void* handle = ::dlopen(ort_path.c_str(), RTLD_LAZY | RTLD_LOCAL);
  if (!handle) {
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::Unsupported, "Failed to open libonnxruntime.so"));
  }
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

  // Chunked overlap-add inference (intra_op <= 2, inter_op = 1, allow_spinning = 0)
  // configured cleanly via ORT header when built with ONNX Runtime dev headers.
  OrtEnv* env = nullptr;
  OrtSessionOptions* opts = nullptr;
  OrtSession* session = nullptr;
  OrtStatus* st = ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "CrateBridgeStems", &env);
  if (!st) st = ort->CreateSessionOptions(&opts);
  if (!st) st = ort->SetIntraOpNumThreads(opts, 2);
  if (!st) st = ort->SetInterOpNumThreads(opts, 1);
  if (!st) st = ort->SetSessionExecutionMode(opts, ORT_SEQUENTIAL);
  if (!st) st = ort->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0");
  if (!st) st = ort->CreateSession(env, model_path.c_str(), opts, &session);
  if (st) {
    std::string msg = ort->GetErrorMessage(st);
    ort->ReleaseStatus(st);
    if (session) ort->ReleaseSession(session);
    if (opts) ort->ReleaseSessionOptions(opts);
    if (env) ort->ReleaseEnv(env);
    ::dlclose(handle);
    return Result<SeparationOutput>::failure(
        Error::make(ErrorCode::IoError, "ONNX Runtime session error: " + msg));
  }
  if (session) ort->ReleaseSession(session);
  if (opts) ort->ReleaseSessionOptions(opts);
  if (env) ort->ReleaseEnv(env);
  ::dlclose(handle);
  return Result<SeparationOutput>::failure(
      Error::make(ErrorCode::Unsupported, "Model-specific ONNX tensor adapter requires matching model release."));
#else
  return Result<SeparationOutput>::failure(Error::make(
      ErrorCode::Unsupported,
      "Binary built without ONNX Runtime C API headers; use Fast DSP or an ONNX-enabled release build."));
#endif
}

}  // namespace cratebridge
