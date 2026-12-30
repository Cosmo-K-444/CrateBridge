#include "stems/model_manager.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <thread>

#include "core/path_safety.hpp"

#if CRATEBRIDGE_HAVE_LIBSODIUM
#include <sodium.h>
#endif

#ifdef _WIN32
#include <io.h>
#include <sys/stat.h>
#else
#include <csignal>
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

#if !CRATEBRIDGE_HAVE_LIBSODIUM
// Minimal FIPS 180-4 SHA-256 fallback when built without libsodium.
struct FallbackSha256 {
  std::uint32_t state[8]{
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  };
  std::uint64_t bitlen = 0;
  std::uint8_t buf[64]{};
  std::size_t buflen = 0;

  static std::uint32_t rotr(std::uint32_t x, std::uint32_t n) {
    return (x >> n) | (x << (32u - n));
  }

  void compress(const std::uint8_t block[64]) {
    static constexpr std::uint32_t kK[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    std::uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    std::uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; ++i) {
      std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      std::uint32_t ch = (e & f) ^ ((~e) & g);
      std::uint32_t t1 = h + S1 + ch + kK[i] + w[i];
      std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      std::uint32_t t2 = S0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
  }

  void update(const std::uint8_t* data, std::size_t len) {
    for (std::size_t i = 0; i < len; ++i) {
      buf[buflen++] = data[i];
      if (buflen == 64) {
        compress(buf);
        bitlen += 512;
        buflen = 0;
      }
    }
  }

  std::array<std::uint8_t, 32> final_bytes() {
    bitlen += static_cast<std::uint64_t>(buflen) * 8u;
    std::size_t i = buflen;
    if (buflen < 56) {
      buf[i++] = 0x80u;
      while (i < 56) buf[i++] = 0x00u;
    } else {
      buf[i++] = 0x80u;
      while (i < 64) buf[i++] = 0x00u;
      compress(buf);
      std::memset(buf, 0, 56);
    }
    for (int j = 0; j < 8; ++j) {
      buf[56 + j] = static_cast<std::uint8_t>((bitlen >> (56 - j * 8)) & 0xFFu);
    }
    compress(buf);
    std::array<std::uint8_t, 32> out{};
    for (int j = 0; j < 8; ++j) {
      out[j * 4] = static_cast<std::uint8_t>((state[j] >> 24) & 0xFFu);
      out[j * 4 + 1] = static_cast<std::uint8_t>((state[j] >> 16) & 0xFFu);
      out[j * 4 + 2] = static_cast<std::uint8_t>((state[j] >> 8) & 0xFFu);
      out[j * 4 + 3] = static_cast<std::uint8_t>(state[j] & 0xFFu);
    }
    return out;
  }
};
#endif

std::string to_hex_lower(const std::uint8_t* digest, std::size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2u);
  for (std::size_t i = 0; i < len; ++i) {
    out.push_back(kHex[(digest[i] >> 4) & 0x0Fu]);
    out.push_back(kHex[digest[i] & 0x0Fu]);
  }
  return out;
}

Error run_system_curl_download(const std::string& url,
                               const std::string& part_path,
                               std::atomic<bool>& cancel_flag,
                               std::uint64_t expected_bytes,
                               ModelDownloadProgressCb on_progress) {
#ifdef _WIN32
  (void)url;
  (void)part_path;
  (void)cancel_flag;
  (void)expected_bytes;
  (void)on_progress;
  return Error::make(ErrorCode::Unsupported, "Model HTTPS curl download runs on MPC Linux targets.");
#else
  pid_t pid = ::fork();
  if (pid < 0) {
    return Error::make(ErrorCode::IoError, "Failed to spawn curl process");
  }
  if (pid == 0) {
    const char* argv[] = {
        "curl",
        "--fail",
        "--location",
        "--silent",
        "--show-error",
        "--connect-timeout",
        "15",
        "-o",
        part_path.c_str(),
        url.c_str(),
        nullptr,
    };
    ::execvp("curl", const_cast<char* const*>(argv));
    ::_exit(127);
  }

  for (;;) {
    if (cancel_flag.load()) {
      ::kill(pid, SIGTERM);
      int status = 0;
      ::waitpid(pid, &status, 0);
      return Error::make(ErrorCode::Cancelled, "Model download cancelled");
    }

    std::error_code ec;
    auto cur_size = fs::file_size(part_path, ec);
    if (!ec && on_progress) {
      on_progress(cur_size, expected_bytes);
    }

    int status = 0;
    pid_t w = ::waitpid(pid, &status, WNOHANG);
    if (w == pid) {
      if (cancel_flag.load()) {
        return Error::make(ErrorCode::Cancelled, "Model download cancelled");
      }
      if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        std::error_code ec2;
        auto final_sz = fs::file_size(part_path, ec2);
        if (!ec2 && on_progress) {
          on_progress(final_sz, expected_bytes > 0 ? expected_bytes : final_sz);
        }
        return Error::success();
      }
      int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
      if (code == 127) {
        return Error::make(ErrorCode::IoError, "curl binary not found on PATH");
      }
      return Error::make(ErrorCode::IoError, "Download failed (curl exit " + std::to_string(code) + ")");
    }
    if (w < 0) {
      return Error::make(ErrorCode::IoError, "waitpid failed during curl download");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
  }
#endif
}

bool is_valid_sha256_hex(const std::string& hex) {
  if (hex.size() != 64) return false;
  for (char c : hex) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::string sha256_bytes_hex(const void* data, std::size_t len) {
  const auto* bytes = static_cast<const std::uint8_t*>(data);
#if CRATEBRIDGE_HAVE_LIBSODIUM
  std::uint8_t out[crypto_hash_sha256_BYTES]{};
  crypto_hash_sha256(out, bytes, static_cast<unsigned long long>(len));
  return to_hex_lower(out, sizeof(out));
#else
  FallbackSha256 h;
  if (bytes && len > 0) h.update(bytes, len);
  auto out = h.final_bytes();
  return to_hex_lower(out.data(), out.size());
#endif
}

Error sha256_file_hex(const std::string& path, std::string& out_hex) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) {
    return Error::make(ErrorCode::IoError, "Unable to open file for SHA-256 verification");
  }
  std::array<std::uint8_t, 65536> buf{};
#if CRATEBRIDGE_HAVE_LIBSODIUM
  crypto_hash_sha256_state st;
  crypto_hash_sha256_init(&st);
  while (ifs) {
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    std::streamsize got = ifs.gcount();
    if (got > 0) {
      crypto_hash_sha256_update(&st, buf.data(), static_cast<unsigned long long>(got));
    }
  }
  std::uint8_t out[crypto_hash_sha256_BYTES]{};
  crypto_hash_sha256_final(&st, out);
  out_hex = to_hex_lower(out, sizeof(out));
  return Error::success();
#else
  FallbackSha256 h;
  while (ifs) {
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    std::streamsize got = ifs.gcount();
    if (got > 0) {
      h.update(buf.data(), static_cast<std::size_t>(got));
    }
  }
  auto out = h.final_bytes();
  out_hex = to_hex_lower(out.data(), out.size());
  return Error::success();
#endif
}

std::vector<StemModelSpec> StemModelManager::builtin_catalog() {
  const std::string base =
      "https://github.com/Cosmo-K-444/CrateBridge/releases/download/stems-models-v1/";
  return {
      {"fast_dsp", "", "Fast DSP (2-Stem)", "Vocals, Inst", "", "", 0,
       StemBackendKind::FastDsp, 2, 0},
      {"2stem", "2stem.onnx", "2-Stem ONNX", "Vocals, Inst",
       base + "2stem.onnx", "", 98ull * 1024ull * 1024ull,
       StemBackendKind::Onnx, 2, 44100},
      {"htdemucs", "htdemucs.onnx", "HTDemucs (4-Stem)", "Drums, Bass, Other, Vocals",
       base + "htdemucs.onnx", "", 85ull * 1024ull * 1024ull,
       StemBackendKind::Onnx, 4, 44100},
      {"htdemucs_ft", "htdemucs_ft.onnx", "HTDemucs Fine-Tuned", "Drums, Bass, Other, Vocals",
       base + "htdemucs_ft.onnx", "", 340ull * 1024ull * 1024ull,
       StemBackendKind::Onnx, 4, 44100},
      {"spleeter_2stems", "spleeter_2stems.onnx", "Spleeter 2-Stem", "Vocals, Accompaniment",
       base + "spleeter_2stems.onnx", "", 76ull * 1024ull * 1024ull,
       StemBackendKind::Onnx, 2, 44100},
      {"spleeter_4stems", "spleeter_4stems.onnx", "Spleeter 4-Stem", "Vocals, Drums, Bass, Other",
       base + "spleeter_4stems.onnx", "", 112ull * 1024ull * 1024ull,
       StemBackendKind::Onnx, 4, 44100},
      {"spleeter_5stems", "spleeter_5stems.onnx", "Spleeter 5-Stem",
       "Vocals, Drums, Bass, Piano, Other",
       base + "spleeter_5stems.onnx", "", 136ull * 1024ull * 1024ull,
       StemBackendKind::Onnx, 5, 44100},
  };
}

const StemModelSpec* StemModelManager::find_spec(const std::vector<StemModelSpec>& catalog,
                                                 const std::string& id) {
  for (const auto& s : catalog) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

std::vector<StemModelStatus> StemModelManager::scan_models(
    const std::vector<StemModelSpec>& catalog,
    const std::vector<LocalDriveInfo>& drives) {
  std::vector<StemModelStatus> out;
  out.reserve(catalog.size());

  for (const auto& spec : catalog) {
    StemModelStatus st;
    st.spec = spec;
    if (spec.backend == StemBackendKind::FastDsp) {
      st.installed = true;
      out.push_back(std::move(st));
      continue;
    }
    if (!validate_single_filename(spec.filename).ok()) {
      out.push_back(std::move(st));
      continue;
    }
    for (const auto& drv : drives) {
      if (drv.mount_path.empty()) continue;
      fs::path models_dir = fs::path(drv.mount_path) / "CrateBridge" / "models";
      fs::path cand = models_dir / spec.filename;
      std::error_code ec;
      if (fs::is_regular_file(cand, ec)) {
        auto sz = fs::file_size(cand, ec);
        if (!ec && sz > 0 && is_within_root(models_dir.string(), cand.string())) {
          st.installed = true;
          st.installed_path = cand.string();
          st.disk_bytes = sz;
          break;
        }
      }
    }
    out.push_back(std::move(st));
  }
  return out;
}

std::string StemModelManager::choose_writable_models_dir(
    const std::vector<LocalDriveInfo>& drives) {
  const LocalDriveInfo* best = nullptr;
  for (const auto& drv : drives) {
    if (drv.read_only || drv.mount_path.empty()) continue;
    if (!best || drv.free_bytes > best->free_bytes) {
      best = &drv;
    }
  }
  if (!best) return {};
  return (fs::path(best->mount_path) / "CrateBridge" / "models").string();
}

Error StemModelManager::download_model(const StemModelSpec& spec,
                                       const std::vector<LocalDriveInfo>& drives,
                                       std::atomic<bool>& cancel_flag,
                                       ModelDownloadProgressCb progress,
                                       std::string* out_installed_path,
                                       ModelDownloadRunner runner) {
  if (spec.backend != StemBackendKind::Onnx) {
    return Error::make(ErrorCode::InvalidPath, "Built-in algorithm does not require download");
  }
  if (auto e = validate_single_filename(spec.filename); !e.ok()) return e.error;
  if (spec.download_url.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Missing model download URL");
  }
  if (!is_valid_sha256_hex(spec.expected_sha256)) {
    return Error::make(ErrorCode::Unsupported,
        "Model release asset SHA-256 not yet published; copy " + spec.filename +
        " into CrateBridge/models/ on a writable drive.");
  }

  std::string dir = choose_writable_models_dir(drives);
  if (dir.empty()) {
    return Error::make(ErrorCode::PermissionDenied, "No writable drive found for CrateBridge/models/");
  }

  const LocalDriveInfo* chosen_drv = nullptr;
  for (const auto& d : drives) {
    if (!d.read_only &&
        (fs::path(d.mount_path) / "CrateBridge" / "models").string() == dir) {
      chosen_drv = &d;
      break;
    }
  }
  if (chosen_drv && chosen_drv->free_bytes > 0 && spec.approx_bytes > 0 &&
      chosen_drv->free_bytes < spec.approx_bytes) {
    return Error::make(ErrorCode::IoError, "Insufficient free space on target drive for " + spec.filename);
  }

  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Failed to create models directory: " + ec.message());
  }

  fs::path final_path = fs::path(dir) / spec.filename;
  fs::path part_path = fs::path(dir) / (spec.filename + ".part");
  if (!is_within_root(dir, final_path.string()) ||
      !is_within_root(dir, part_path.string())) {
    return Error::make(ErrorCode::InvalidPath, "Model path escaped models directory");
  }
  fs::remove(part_path, ec);

  Error dl_err;
  if (runner) {
    dl_err = runner(spec.download_url, part_path.string(), cancel_flag, progress);
  } else {
    dl_err = run_system_curl_download(spec.download_url, part_path.string(),
                                      cancel_flag, spec.approx_bytes, progress);
  }
  if (!dl_err.ok()) {
    fs::remove(part_path, ec);
    return dl_err;
  }
  if (cancel_flag.load()) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::Cancelled, "Model download cancelled");
  }

  std::string actual_hex;
  if (auto e = sha256_file_hex(part_path.string(), actual_hex); !e.ok()) {
    fs::remove(part_path, ec);
    return e;
  }
  if (lowercase_ascii(actual_hex) != lowercase_ascii(spec.expected_sha256)) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "SHA-256 checksum mismatch for " + spec.filename);
  }

#ifdef _WIN32
  {
    int fd = ::_wopen(part_path.wstring().c_str(), _O_RDWR | _O_BINARY);
    if (fd >= 0) {
      ::_commit(fd);
      ::_close(fd);
    }
  }
#else
  {
    int fd = ::open(part_path.c_str(), O_RDWR);
    if (fd < 0) fd = ::open(part_path.c_str(), O_RDONLY);
    if (fd >= 0) {
      ::fsync(fd);
      ::close(fd);
    }
  }
#endif

  fs::rename(part_path, final_path, ec);
  if (ec) {
    fs::remove(part_path, ec);
    return Error::make(ErrorCode::IoError, "Failed to install model file: " + ec.message());
  }
  if (out_installed_path) *out_installed_path = final_path.string();
  return Error::success();
}

Error StemModelManager::delete_model(const StemModelSpec& spec,
                                     const std::vector<LocalDriveInfo>& drives) {
  if (spec.backend != StemBackendKind::Onnx) {
    return Error::make(ErrorCode::InvalidPath, "Built-in algorithm cannot be deleted");
  }
  if (auto e = validate_single_filename(spec.filename); !e.ok()) return e.error;

  bool removed_any = false;
  for (const auto& drv : drives) {
    if (drv.read_only || drv.mount_path.empty()) continue;
    fs::path models_dir = fs::path(drv.mount_path) / "CrateBridge" / "models";
    fs::path target = models_dir / spec.filename;
    fs::path part = models_dir / (spec.filename + ".part");
    std::error_code ec;
    if (is_within_root(models_dir.string(), target.string()) && fs::exists(target, ec)) {
      if (fs::is_regular_file(target, ec) && fs::remove(target, ec)) {
        removed_any = true;
      }
    }
    if (is_within_root(models_dir.string(), part.string()) && fs::exists(part, ec)) {
      if (fs::is_regular_file(part, ec)) {
        fs::remove(part, ec);
      }
    }
  }
  if (!removed_any) {
    return Error::make(ErrorCode::IoError, "No writable installed model file removed for " + spec.filename);
  }
  return Error::success();
}

}  // namespace cratebridge
