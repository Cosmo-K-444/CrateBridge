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
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>

#include "core/path_safety.hpp"

#if CRATEBRIDGE_HAVE_NLOHMANN_JSON
#include <nlohmann/json.hpp>
#endif

#if CRATEBRIDGE_HAVE_LIBSODIUM
#include <sodium.h>
#endif

#ifdef _WIN32
#include <io.h>
#include <sys/stat.h>
#else
#include <csignal>
#include <dlfcn.h>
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

bool fsync_file_path(const fs::path& p) {
#ifdef _WIN32
  int fd = ::_wopen(p.wstring().c_str(), _O_RDWR | _O_BINARY);
  if (fd < 0) return false;
  int rc = ::_commit(fd);
  ::_close(fd);
  return rc == 0;
#else
  int fd = ::open(p.c_str(), O_RDWR);
  if (fd < 0) fd = ::open(p.c_str(), O_RDONLY);
  if (fd < 0) return false;
  int rc = ::fsync(fd);
  ::close(fd);
  return rc == 0;
#endif
}

Error write_file_atomic(const fs::path& final_path, const std::string& content) {
  std::error_code ec;
  if (final_path.has_parent_path()) {
    fs::create_directories(final_path.parent_path(), ec);
    if (ec) {
      return Error::make(ErrorCode::IoError, "Cannot create directory: " + ec.message());
    }
  }
  fs::path part = final_path.string() + ".part";
  {
    std::ofstream ofs(part, std::ios::binary | std::ios::trunc);
    if (!ofs) {
      return Error::make(ErrorCode::IoError, "Cannot open temp file for writing");
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    if (!ofs) {
      ofs.close();
      fs::remove(part, ec);
      return Error::make(ErrorCode::IoError, "Failed writing file payload");
    }
  }
  (void)fsync_file_path(part);
  fs::rename(part, final_path, ec);
  if (ec) {
    fs::remove(part, ec);
    return Error::make(ErrorCode::IoError, "Failed finalizing file: " + ec.message());
  }
  return Error::success();
}

#ifndef _WIN32
struct LibCurlRuntime {
  void* so = nullptr;
  int (*global_init)(long) = nullptr;
  void* (*easy_init)() = nullptr;
  void (*easy_cleanup)(void*) = nullptr;
  int (*easy_setopt)(void*, int, ...) = nullptr;
  int (*easy_perform)(void*) = nullptr;
  const char* (*easy_strerror)(int) = nullptr;
  bool loaded = false;
};

const LibCurlRuntime& get_libcurl_runtime() {
  static LibCurlRuntime rt;
  static std::once_flag once;
  std::call_once(once, []() {
    rt.so = ::dlopen("libcurl.so.4", RTLD_LAZY | RTLD_LOCAL);
    if (!rt.so) rt.so = ::dlopen("libcurl.so", RTLD_LAZY | RTLD_LOCAL);
    if (!rt.so) return;
    rt.global_init = reinterpret_cast<int (*)(long)>(::dlsym(rt.so, "curl_global_init"));
    rt.easy_init = reinterpret_cast<void* (*)()>(::dlsym(rt.so, "curl_easy_init"));
    rt.easy_cleanup = reinterpret_cast<void (*)(void*)>(::dlsym(rt.so, "curl_easy_cleanup"));
    rt.easy_setopt = reinterpret_cast<int (*)(void*, int, ...)>(::dlsym(rt.so, "curl_easy_setopt"));
    rt.easy_perform = reinterpret_cast<int (*)(void*)>(::dlsym(rt.so, "curl_easy_perform"));
    rt.easy_strerror = reinterpret_cast<const char* (*)(int)>(::dlsym(rt.so, "curl_easy_strerror"));
    if (rt.easy_init && rt.easy_cleanup && rt.easy_setopt && rt.easy_perform) {
      if (rt.global_init) (void)rt.global_init(3L);  // CURL_GLOBAL_DEFAULT
      rt.loaded = true;
    } else {
      ::dlclose(rt.so);
      rt.so = nullptr;
    }
  });
  return rt;
}

const char* find_ca_bundle_path() {
  static constexpr const char* kCaPaths[] = {
      "/etc/ssl/certs/ca-certificates.crt",
      "/etc/pki/tls/certs/ca-bundle.crt",
      "/etc/ssl/cert.pem",
  };
  std::error_code ec;
  for (const char* p : kCaPaths) {
    if (fs::is_regular_file(p, ec)) return p;
  }
  return nullptr;
}
#endif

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
  if (const auto& lc = get_libcurl_runtime(); lc.loaded) {
    struct FileDlCtx {
      std::ofstream* ofs = nullptr;
      std::atomic<bool>* cancel = nullptr;
      std::uint64_t expected = 0;
      std::uint64_t written = 0;
      bool io_err = false;
      ModelDownloadProgressCb* cb = nullptr;
      std::chrono::steady_clock::time_point last_cb{};
    };
    auto write_cb = +[](char* ptr, std::size_t size, std::size_t nmemb, void* ud) -> std::size_t {
      auto* ctx = static_cast<FileDlCtx*>(ud);
      const std::size_t bytes = size * nmemb;
      if (!ctx || !ctx->ofs || (ctx->cancel && ctx->cancel->load())) return 0;
      ctx->ofs->write(ptr, static_cast<std::streamsize>(bytes));
      if (!(*ctx->ofs)) {
        ctx->io_err = true;
        return 0;
      }
      ctx->written += bytes;
      return bytes;
    };
    auto xfer_cb = +[](void* ud, std::int64_t dltotal, std::int64_t dlnow,
                       std::int64_t /*ultotal*/, std::int64_t /*ulnow*/) -> int {
      auto* ctx = static_cast<FileDlCtx*>(ud);
      if (!ctx) return 0;
      if (ctx->cancel && ctx->cancel->load()) return 1;
      if (ctx->cb && *ctx->cb) {
        auto now = std::chrono::steady_clock::now();
        if (now - ctx->last_cb >= std::chrono::milliseconds(80)) {
          ctx->last_cb = now;
          const std::uint64_t cur = dlnow > 0 ? static_cast<std::uint64_t>(dlnow) : ctx->written;
          const std::uint64_t tot =
              (dltotal > 0) ? static_cast<std::uint64_t>(dltotal) : ctx->expected;
          (*ctx->cb)(cur, tot);
        }
      }
      return 0;
    };

    std::ofstream ofs(part_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
      return Error::make(ErrorCode::IoError, "Cannot open temp .part file for download");
    }
    void* curl = lc.easy_init();
    if (!curl) {
      return Error::make(ErrorCode::IoError, "curl_easy_init failed");
    }
    FileDlCtx ctx{&ofs, &cancel_flag, expected_bytes, 0, false,
                  on_progress ? &on_progress : nullptr,
                  std::chrono::steady_clock::time_point{}};

    constexpr int kOptWriteData = 10001;
    constexpr int kOptUrl = 10002;
    constexpr int kOptLowSpeedLimit = 19;
    constexpr int kOptLowSpeedTime = 20;
    constexpr int kOptNoProgress = 43;
    constexpr int kOptFailOnError = 45;
    constexpr int kOptFollowLocation = 52;
    constexpr int kOptSslVerifyPeer = 64;
    constexpr int kOptCaInfo = 10065;
    constexpr int kOptMaxRedirs = 68;
    constexpr int kOptConnectTimeout = 78;
    constexpr int kOptSslVerifyHost = 81;
    constexpr int kOptXferInfoData = 10057;
    constexpr int kOptProtocols = 181;
    constexpr int kOptRedirProtocols = 182;
    constexpr int kOptWriteFunction = 20011;
    constexpr int kOptXferInfoFunction = 20219;
    constexpr int kOptUserAgent = 10018;
    constexpr long kProtoHttps = 2L;

    (void)lc.easy_setopt(curl, kOptUrl, url.c_str());
    (void)lc.easy_setopt(curl, kOptUserAgent, "CrateBridge/1.0");
    (void)lc.easy_setopt(curl, kOptFollowLocation, 1L);
    (void)lc.easy_setopt(curl, kOptMaxRedirs, 8L);
    (void)lc.easy_setopt(curl, kOptFailOnError, 1L);
    (void)lc.easy_setopt(curl, kOptSslVerifyPeer, 1L);
    (void)lc.easy_setopt(curl, kOptSslVerifyHost, 2L);
    if (const char* ca = find_ca_bundle_path()) {
      (void)lc.easy_setopt(curl, kOptCaInfo, ca);
    }
    (void)lc.easy_setopt(curl, kOptProtocols, kProtoHttps);
    (void)lc.easy_setopt(curl, kOptRedirProtocols, kProtoHttps);
    (void)lc.easy_setopt(curl, kOptConnectTimeout, 15L);
    (void)lc.easy_setopt(curl, kOptLowSpeedLimit, 1024L);
    (void)lc.easy_setopt(curl, kOptLowSpeedTime, 30L);
    (void)lc.easy_setopt(curl, kOptWriteFunction, write_cb);
    (void)lc.easy_setopt(curl, kOptWriteData, &ctx);
    (void)lc.easy_setopt(curl, kOptNoProgress, 0L);
    (void)lc.easy_setopt(curl, kOptXferInfoFunction, xfer_cb);
    (void)lc.easy_setopt(curl, kOptXferInfoData, &ctx);

    const int rc = lc.easy_perform(curl);
    lc.easy_cleanup(curl);
    ofs.flush();
    ofs.close();

    if (cancel_flag.load() || rc == 42) {
      return Error::make(ErrorCode::Cancelled, "Model download cancelled");
    }
    if (rc != 0 || ctx.io_err) {
      const char* msg = (lc.easy_strerror && rc != 0) ? lc.easy_strerror(rc) : "write error";
      return Error::make(ErrorCode::IoError, std::string("Download failed (") + msg + ")");
    }
    if (on_progress) {
      on_progress(ctx.written, expected_bytes > 0 ? expected_bytes : ctx.written);
    }
    return Error::success();
  }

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
        return Error::make(ErrorCode::IoError, "Neither libcurl.so.4 nor curl binary available");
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

#ifndef _WIN32
Error fetch_https_text_via_libcurl(const char* url, int timeout_sec, std::string& out_text) {
  out_text.clear();
  const auto& lc = get_libcurl_runtime();
  if (!lc.loaded) {
    return Error::make(ErrorCode::Unsupported, "libcurl.so.4 unavailable");
  }

  struct TextCtx {
    std::string* buf = nullptr;
    std::size_t max_bytes = 1048576u;
  } ctx{&out_text, 1048576u};
  auto write_cb = +[](char* ptr, std::size_t size, std::size_t nmemb, void* ud) -> std::size_t {
    auto* c = static_cast<TextCtx*>(ud);
    const std::size_t bytes = size * nmemb;
    if (!c || !c->buf || c->buf->size() + bytes > c->max_bytes) return 0;
    c->buf->append(ptr, bytes);
    return bytes;
  };
  void* curl = lc.easy_init();
  if (!curl) {
    return Error::make(ErrorCode::IoError, "curl_easy_init failed");
  }
  const char* ca_path = find_ca_bundle_path();
  (void)lc.easy_setopt(curl, 10002, url);                       // CURLOPT_URL
  (void)lc.easy_setopt(curl, 10018, "CrateBridge/1.0");         // CURLOPT_USERAGENT
  (void)lc.easy_setopt(curl, 52, 1L);                           // CURLOPT_FOLLOWLOCATION
  (void)lc.easy_setopt(curl, 68, 8L);                           // CURLOPT_MAXREDIRS
  (void)lc.easy_setopt(curl, 45, 1L);                           // CURLOPT_FAILONERROR
  (void)lc.easy_setopt(curl, 64, 1L);                           // CURLOPT_SSL_VERIFYPEER
  (void)lc.easy_setopt(curl, 81, 2L);                           // CURLOPT_SSL_VERIFYHOST
  if (ca_path) (void)lc.easy_setopt(curl, 10065, ca_path);      // CURLOPT_CAINFO
  (void)lc.easy_setopt(curl, 181, 2L);                          // CURLOPT_PROTOCOLS = HTTPS
  (void)lc.easy_setopt(curl, 182, 2L);                          // CURLOPT_REDIR_PROTOCOLS = HTTPS
  (void)lc.easy_setopt(curl, 78, 5L);                           // CURLOPT_CONNECTTIMEOUT
  (void)lc.easy_setopt(curl, 13, static_cast<long>(timeout_sec));  // CURLOPT_TIMEOUT
  (void)lc.easy_setopt(curl, 43, 1L);                           // CURLOPT_NOPROGRESS
  (void)lc.easy_setopt(curl, 20011, write_cb);                  // CURLOPT_WRITEFUNCTION
  (void)lc.easy_setopt(curl, 10001, &ctx);                      // CURLOPT_WRITEDATA
  const int rc = lc.easy_perform(curl);
  lc.easy_cleanup(curl);
  if (rc != 0) {
    const char* msg = lc.easy_strerror ? lc.easy_strerror(rc) : "curl perform error";
    out_text.clear();
    return Error::make(ErrorCode::IoError, std::string("Manifest fetch failed (") + msg + ")");
  }
  if (out_text.empty()) {
    return Error::make(ErrorCode::IoError, "Fetched empty manifest");
  }
  return Error::success();
}
#endif

bool is_valid_sha256_hex(const std::string& hex) {
  if (hex.size() != 64) return false;
  for (char c : hex) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

std::string format_stems_summary(const std::vector<std::string>& stems) {
  auto title_case = [](std::string s) {
    if (!s.empty()) {
      s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    }
    return s;
  };
  std::string out;
  for (std::size_t i = 0; i < stems.size(); ++i) {
    if (i > 0) out += ", ";
    out += title_case(stems[i]);
  }
  return out;
}

std::vector<ModelFileSpec> effective_files(const StemModelSpec& spec) {
  if (!spec.files.empty()) return spec.files;
  if (!spec.filename.empty()) {
    return {ModelFileSpec{spec.filename, spec.download_url, spec.approx_bytes, spec.expected_sha256}};
  }
  return {};
}

std::array<int, 3> parse_semver_tuple(const std::string& s) {
  std::array<int, 3> out{0, 0, 0};
  std::size_t idx = 0;
  std::size_t pos = 0;
  while (pos < s.size() && idx < 3) {
    if (!std::isdigit(static_cast<unsigned char>(s[pos]))) {
      if (s[pos] == 'v' || s[pos] == 'V') {
        ++pos;
        continue;
      }
      break;
    }
    int v = 0;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
      v = v * 10 + (s[pos] - '0');
      ++pos;
    }
    out[idx++] = v;
    if (pos < s.size() && s[pos] == '.') ++pos;
  }
  return out;
}

std::string receipt_path_for(const fs::path& models_dir, const std::string& id) {
  return (models_dir / (id + ".installed.json")).string();
}

void write_installed_receipt(const fs::path& models_dir, const StemModelSpec& spec) {
#if CRATEBRIDGE_HAVE_NLOHMANN_JSON
  nlohmann::json j;
  j["id"] = spec.id;
  j["name"] = spec.display_name;
  j["version"] = spec.version;
  j["adapter"] = spec.adapter;
  j["stems"] = spec.stem_ids;
  j["stem_count"] = spec.stem_count;
  j["expected_sample_rate"] = spec.expected_sample_rate;
  nlohmann::json files_arr = nlohmann::json::array();
  for (const auto& f : effective_files(spec)) {
    files_arr.push_back({
        {"filename", f.filename},
        {"size", f.size},
        {"sha256", lowercase_ascii(f.sha256)},
    });
  }
  j["files"] = std::move(files_arr);
  (void)write_file_atomic(receipt_path_for(models_dir, spec.id), j.dump(2) + "\n");
#else
  (void)models_dir;
  (void)spec;
#endif
}

struct InstalledReceipt {
  bool valid = false;
  std::string id;
  std::string display_name;
  std::string version;
  std::string adapter;
  std::vector<std::string> stem_ids;
  int stem_count = 0;
  std::uint32_t expected_sample_rate = 44100;
  std::vector<ModelFileSpec> files;
};

InstalledReceipt read_installed_receipt(const std::string& path) {
  InstalledReceipt r;
#if CRATEBRIDGE_HAVE_NLOHMANN_JSON
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return r;
  std::string body((std::istreambuf_iterator<char>(ifs)),
                   std::istreambuf_iterator<char>());
  auto j = nlohmann::json::parse(body, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return r;
  r.id = j.value("id", std::string{});
  r.display_name = j.value("name", r.id);
  r.version = j.value("version", std::string{});
  r.adapter = j.value("adapter", std::string{});
  if (j.contains("stems") && j["stems"].is_array()) {
    for (const auto& s : j["stems"]) {
      if (s.is_string()) r.stem_ids.push_back(s.get<std::string>());
    }
  }
  r.stem_count = j.value("stem_count", static_cast<int>(r.stem_ids.size()));
  r.expected_sample_rate = j.value("expected_sample_rate", 44100u);
  if (j.contains("files") && j["files"].is_array()) {
    for (const auto& f : j["files"]) {
      if (!f.is_object()) continue;
      ModelFileSpec mf;
      mf.filename = f.value("filename", std::string{});
      mf.size = f.value("size", std::uint64_t{0});
      mf.sha256 = lowercase_ascii(f.value("sha256", std::string{}));
      if (!mf.filename.empty()) r.files.push_back(std::move(mf));
    }
  }
  r.valid = !r.id.empty() && !r.files.empty();
#else
  (void)path;
#endif
  return r;
}

bool check_receipt_update_needed(const fs::path& models_dir, const StemModelSpec& spec) {
  InstalledReceipt r = read_installed_receipt(receipt_path_for(models_dir, spec.id));
  if (!r.valid) return false;
  if (!spec.version.empty() && !r.version.empty() && r.version != spec.version) {
    return true;
  }
  auto spec_files = effective_files(spec);
  if (r.files.size() != spec_files.size()) return true;
  for (std::size_t i = 0; i < spec_files.size(); ++i) {
    if (r.files[i].filename != spec_files[i].filename) return true;
    const std::string want_sha = lowercase_ascii(spec_files[i].sha256);
    if (!want_sha.empty() && lowercase_ascii(r.files[i].sha256) != want_sha) {
      return true;
    }
  }
  return false;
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

bool StemModelManager::is_trusted_download_url(const std::string& url) {
  static constexpr const char* kHttps = "https://";
  if (url.size() <= 8u || url.compare(0, 8u, kHttps) != 0) return false;
  if (url.find("..") != std::string::npos) return false;
  for (unsigned char ch : url) {
    if (ch <= 0x20 || ch == 0x7F || ch == '"' || ch == '\'' || ch == '\\') {
      return false;
    }
  }
  const std::size_t slash = url.find('/', 8u);
  if (slash == std::string::npos || slash <= 8u || slash + 1u >= url.size()) {
    return false;  // Require explicit path segment after host.
  }
  const std::string authority = lowercase_ascii(url.substr(8u, slash - 8u));
  if (authority.find('@') != std::string::npos ||
      authority.find(':') != std::string::npos ||
      authority.find('?') != std::string::npos ||
      authority.find('#') != std::string::npos) {
    return false;
  }
  if (authority == "github.com" ||
      authority == "raw.githubusercontent.com" ||
      authority == "objects.githubusercontent.com" ||
      authority == "huggingface.co") {
    return true;
  }
  // Allow cdn-lfs*.huggingface.co CDN hosts used by HuggingFace LFS downloads.
  static constexpr const char* kCdnSuffix = ".huggingface.co";
  static constexpr std::size_t kCdnSuffixLen = 15u;
  if (authority.compare(0, 7u, "cdn-lfs") == 0 &&
      authority.size() > 7u + kCdnSuffixLen &&
      authority.compare(authority.size() - kCdnSuffixLen, kCdnSuffixLen, kCdnSuffix) == 0) {
    const std::string mid = authority.substr(7u, authority.size() - 7u - kCdnSuffixLen);
    for (char c : mid) {
      if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
        return false;
      }
    }
    return true;
  }
  return false;
}

bool StemModelManager::is_supported_adapter(const std::string& adapter) {
  return adapter.empty() || adapter == "mdx2stem" || adapter == "htdemucs" ||
         adapter == "mdx23c" || adapter == "spleeter2" ||
         adapter == "spleeter4_multi" || adapter == "spleeter5";
}

int StemModelManager::compare_semver(const std::string& a, const std::string& b) {
  auto va = parse_semver_tuple(a);
  auto vb = parse_semver_tuple(b);
  for (std::size_t i = 0; i < 3; ++i) {
    if (va[i] < vb[i]) return -1;
    if (va[i] > vb[i]) return 1;
  }
  return 0;
}

ModelCompatibility StemModelManager::check_compatibility(const StemModelSpec& spec,
                                                           const RuntimeLibrarySpec& runtime) {
  if (spec.backend == StemBackendKind::FastDsp) return ModelCompatibility::Supported;
  if (!is_supported_adapter(spec.adapter)) {
    return ModelCompatibility::UnsupportedAdapter;
  }
  if (!spec.min_runtime_version.empty() && !runtime.version.empty() &&
      compare_semver(runtime.version, spec.min_runtime_version) < 0) {
    return ModelCompatibility::RuntimeTooOld;
  }
  return ModelCompatibility::Supported;
}

ModelCatalog StemModelManager::builtin_manifest_catalog() {
  const std::string base = std::string(kTrustedDownloadPrefix) + "models-v1/";

  auto make_single = [&](const std::string& id,
                         const std::string& name,
                         const std::string& version,
                         const std::string& adapter,
                         std::vector<std::string> stems,
                         const std::string& filename,
                         std::uint64_t bytes,
                         const std::string& sha256) {
    StemModelSpec s;
    s.id = id;
    s.filename = filename;
    s.display_name = name;
    s.stems_summary = format_stems_summary(stems);
    s.download_url = base + filename;
    s.expected_sha256 = sha256;
    s.approx_bytes = bytes;
    s.backend = StemBackendKind::Onnx;
    s.stem_count = static_cast<int>(stems.size());
    s.expected_sample_rate = 44100;
    s.version = version;
    s.adapter = adapter;
    s.stem_ids = std::move(stems);
    s.files = {ModelFileSpec{filename, base + filename, bytes, sha256}};
    return s;
  };

  ModelCatalog cat;
  cat.schema_version = 1;
  cat.runtime.id = "onnxruntime";
  cat.runtime.name = "ONNX Runtime";
  cat.runtime.version = "1.32.0";
  cat.runtime.min_glibc = "2.28";
  cat.runtime.files = {
      ModelFileSpec{"libonnxruntime.so",
                    base + "libonnxruntime.so",
                    27165936ull,
                    "fd1db07c49cb1ad11370ef4393a405eef959fa9622fb5b2880f85d025757e719"},
  };

  StemModelSpec fast;
  fast.id = "fast_dsp";
  fast.display_name = "Fast DSP (2-Stem)";
  fast.stems_summary = "Vocals, Inst";
  fast.backend = StemBackendKind::FastDsp;
  fast.stem_count = 2;
  fast.expected_sample_rate = 0;
  fast.stem_ids = {"vocals", "inst"};
  cat.models.push_back(std::move(fast));

  cat.models.push_back(make_single(
      "2stem", "2-Stem (UVR-MDX-NET-Voc_FT)", "1.0.0", "mdx2stem",
      {"vocals", "accompaniment"}, "2stem.onnx", 66762490ull,
      "534b2070fcc7df514b13ef660dc8cbb328679c2374d04354a5c42bb14ecce111"));

  cat.models.push_back(make_single(
      "htdemucs", "HTDemucs (4-Stem)", "1.0.0", "htdemucs",
      {"drums", "bass", "other", "vocals"}, "htdemucs.onnx", 304321552ull,
      "d2b401f322558cd57d67a752ed7be3fa55178a0626011eda8ac7bb74e17280c0"));

  cat.models.push_back(make_single(
      "htdemucs_ft", "HTDemucs Fine-Tuned (4-Stem)", "1.0.0", "htdemucs",
      {"drums", "bass", "other", "vocals"}, "htdemucs_ft.onnx", 810972210ull,
      "f44c3550b1c78a7fab905cad1cccedcf1f149a4cd2ce17e3eb0b7841e31ffca3"));

  cat.models.push_back(make_single(
      "spleeter_2stems", "Spleeter 2-Stem", "1.0.0", "spleeter2",
      {"vocals", "accompaniment"}, "spleeter_2stems.onnx", 78647052ull,
      "0dd595bdf104c4b6ec67b29cbf901cf8e891f2d3f2aaf763c028a2334d37ba43"));

  {
    StemModelSpec sp4;
    sp4.id = "spleeter_4stems";
    sp4.filename = "spleeter_4stems_vocals.onnx";
    sp4.display_name = "Spleeter 4-Stem";
    sp4.stem_ids = {"vocals", "drums", "bass", "other"};
    sp4.stems_summary = format_stems_summary(sp4.stem_ids);
    sp4.backend = StemBackendKind::Onnx;
    sp4.stem_count = 4;
    sp4.expected_sample_rate = 44100;
    sp4.version = "1.0.0";
    sp4.adapter = "spleeter4_multi";
    sp4.files = {
        {"spleeter_4stems_vocals.onnx", base + "spleeter_4stems_vocals.onnx", 39307068ull,
         "636b3dc39c8b6658a66c1b04c89a998612383de10db8177a3f9554efd806b733"},
        {"spleeter_4stems_drums.onnx", base + "spleeter_4stems_drums.onnx", 39307306ull,
         "00e1d8bf1c6dbc899c5753bbc1cd1fc0c2f21606fa52abdc1bc6b5b8b068ec76"},
        {"spleeter_4stems_bass.onnx", base + "spleeter_4stems_bass.onnx", 39307387ull,
         "58ceb47772981d2c50391618565b9abf37a5896533b10cc573c3a1ef7115a64f"},
        {"spleeter_4stems_other.onnx", base + "spleeter_4stems_other.onnx", 39307381ull,
         "c917dbb6dbd935a9bbf8ec160d3c6cc5cf00c8215781152067d3199a3747f8bc"},
    };
    sp4.download_url = sp4.files.front().url;
    sp4.expected_sha256 = sp4.files.front().sha256;
    for (const auto& f : sp4.files) sp4.approx_bytes += f.size;
    cat.models.push_back(std::move(sp4));
  }

  cat.models.push_back(make_single(
      "spleeter_5stems", "Spleeter 5-Stem", "1.0.0", "spleeter5",
      {"vocals", "piano", "drums", "bass", "other"}, "spleeter_5stems.onnx", 196647290ull,
      "533f0f260e6bfd14f55027594ba443e9d5c1cd8a1507a67000fa312d5b2374cf"));

  cat.models.push_back(make_single(
      "drumsep_v2", "DrumSep v2 (4-Stem)", "2.0.0", "htdemucs",
      {"kick", "snare", "cymbals", "toms"}, "drumsep_v2_w10_f16w.onnx", 168050967ull,
      "b05779ea756870f3fe359c63ac501dd12caf3b24d66237b1404bb4dd5b32839a"));

  {
    StemModelSpec ds6;
    ds6.id = "drumsep_6stems";
    ds6.filename = "mdx23c_drumsep.onnx";
    ds6.display_name = "DrumSep (MDX23C 6-Stem)";
    ds6.stem_ids = {"kick", "snare", "toms", "hh", "ride", "crash"};
    ds6.stems_summary = "Kick, Snare, Toms, Hi-Hat, Ride, Crash";
    ds6.download_url = "https://huggingface.co/scragnog/HOT-Step-CPP-SuperSep/resolve/main/mdx23c_drumsep.onnx";
    ds6.expected_sha256 = "dd94f6605e1ff42b11b6d7232117fb25ae24870613d25d8a6d083e2fd868b01d";
    ds6.approx_bytes = 437702626ull;
    ds6.backend = StemBackendKind::Onnx;
    ds6.stem_count = 6;
    ds6.expected_sample_rate = 44100;
    ds6.version = "1.0.0";
    ds6.adapter = "mdx23c";
    ds6.files = {ModelFileSpec{ds6.filename, ds6.download_url, ds6.approx_bytes, ds6.expected_sha256}};
    cat.models.push_back(std::move(ds6));
  }

  return cat;
}

std::vector<StemModelSpec> StemModelManager::builtin_catalog() {
  return builtin_manifest_catalog().models;
}

const StemModelSpec* StemModelManager::find_spec(const std::vector<StemModelSpec>& catalog,
                                                 const std::string& id) {
  for (const auto& s : catalog) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

Result<ModelCatalog> StemModelManager::parse_manifest_json(const std::string& json_text) {
#if !CRATEBRIDGE_HAVE_NLOHMANN_JSON
  (void)json_text;
  return Result<ModelCatalog>::failure(
      Error::make(ErrorCode::Unsupported, "JSON parser unavailable"));
#else
  auto j = nlohmann::json::parse(json_text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return Result<ModelCatalog>::failure(
        Error::make(ErrorCode::InvalidPath, "Invalid manifest JSON payload"));
  }
  const int schema_ver = j.value("schema_version", 0);
  if (schema_ver != 1) {
    return Result<ModelCatalog>::failure(
        Error::make(ErrorCode::Unsupported, "Unsupported manifest schema_version"));
  }

  auto parse_files = [](const nlohmann::json& arr,
                        std::vector<ModelFileSpec>& out_files) -> Error {
    if (!arr.is_array() || arr.empty()) {
      return Error::make(ErrorCode::InvalidPath, "Manifest entry missing files[]");
    }
    for (const auto& f : arr) {
      if (!f.is_object()) {
        return Error::make(ErrorCode::InvalidPath, "Invalid file object in manifest");
      }
      ModelFileSpec mf;
      mf.filename = f.value("filename", std::string{});
      mf.url = f.value("url", std::string{});
      mf.size = f.value("size", std::uint64_t{0});
      mf.sha256 = lowercase_ascii(f.value("sha256", std::string{}));
      if (!validate_single_filename(mf.filename).ok()) {
        return Error::make(ErrorCode::InvalidPath, "Unsafe filename in manifest: " + mf.filename);
      }
      if (!is_trusted_download_url(mf.url)) {
        return Error::make(ErrorCode::PermissionDenied,
                           "Untrusted download URL in manifest: " + mf.url);
      }
      if (!is_valid_sha256_hex(mf.sha256)) {
        return Error::make(ErrorCode::InvalidPath,
                           "Invalid SHA-256 in manifest for " + mf.filename);
      }
      out_files.push_back(std::move(mf));
    }
    return Error::success();
  };

  ModelCatalog cat;
  cat.schema_version = schema_ver;
  cat.runtime = builtin_manifest_catalog().runtime;

  if (j.contains("runtime") && j["runtime"].is_object()) {
    const auto& rt = j["runtime"];
    RuntimeLibrarySpec rspec;
    rspec.id = rt.value("id", std::string("onnxruntime"));
    rspec.name = rt.value("name", std::string("ONNX Runtime"));
    rspec.version = rt.value("version", std::string("1.32.0"));
    rspec.min_glibc = rt.value("min_glibc", std::string("2.28"));
    if (rt.contains("files")) {
      Error fe = parse_files(rt["files"], rspec.files);
      if (!fe.ok()) return Result<ModelCatalog>::failure(fe);
    }
    if (!rspec.files.empty()) cat.runtime = std::move(rspec);
  }

  // Always include Fast DSP first so offline mode never loses built-in separation.
  {
    auto def = builtin_manifest_catalog();
    if (!def.models.empty() && def.models.front().backend == StemBackendKind::FastDsp) {
      cat.models.push_back(def.models.front());
    }
  }

  if (!j.contains("models") || !j["models"].is_array()) {
    return Result<ModelCatalog>::failure(
        Error::make(ErrorCode::InvalidPath, "Manifest missing models array"));
  }
  for (const auto& m : j["models"]) {
    if (!m.is_object()) continue;
    StemModelSpec spec;
    spec.id = m.value("id", std::string{});
    if (spec.id.empty() || spec.id == "fast_dsp") continue;
    spec.display_name = m.value("name", spec.id);
    spec.version = m.value("version", std::string("1.0.0"));
    spec.adapter = m.value("adapter", std::string{});
    spec.min_runtime_version = m.value("min_runtime_version", std::string{});
    spec.backend = StemBackendKind::Onnx;
    spec.expected_sample_rate = m.value("sample_rate", 44100u);
    if (m.contains("stems") && m["stems"].is_array()) {
      for (const auto& s : m["stems"]) {
        if (s.is_string()) spec.stem_ids.push_back(s.get<std::string>());
      }
    }
    spec.stem_count = static_cast<int>(spec.stem_ids.size());
    spec.stems_summary = format_stems_summary(spec.stem_ids);
    if (m.contains("files")) {
      Error fe = parse_files(m["files"], spec.files);
      if (!fe.ok()) return Result<ModelCatalog>::failure(fe);
    } else {
      return Result<ModelCatalog>::failure(
          Error::make(ErrorCode::InvalidPath, "Manifest model missing files[]: " + spec.id));
    }
    spec.filename = spec.files.front().filename;
    spec.download_url = spec.files.front().url;
    spec.expected_sha256 = spec.files.front().sha256;
    for (const auto& f : spec.files) spec.approx_bytes += f.size;
    cat.models.push_back(std::move(spec));
  }

  return Result<ModelCatalog>::success(std::move(cat));
#endif
}

Error StemModelManager::fetch_remote_manifest_json(std::string& out_json,
                                                   int timeout_sec,
                                                   ManifestFetchRunner runner) {
  out_json.clear();
  const int clamped_timeout = std::clamp(timeout_sec, 2, 15);
  if (runner) {
    return runner(kManifestUrl, clamped_timeout, out_json);
  }
#ifdef _WIN32
  (void)clamped_timeout;
  return Error::make(ErrorCode::Unsupported, "Remote manifest curl fetch runs on MPC Linux targets.");
#else
  {
    Error lerr = fetch_https_text_via_libcurl(kManifestUrl, clamped_timeout, out_json);
    if (lerr.ok()) return lerr;
    if (lerr.code != ErrorCode::Unsupported) {
      return lerr;
    }
  }
  std::error_code ec;
  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path tmp = fs::temp_directory_path(ec) /
                 ("cb_manifest_" + std::to_string(::getpid()) + "_" + std::to_string(stamp) + ".json");
  if (ec) {
    return Error::make(ErrorCode::IoError, "Temp path unavailable for manifest fetch");
  }
  const std::string tmo = std::to_string(clamped_timeout);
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
        "5",
        "--max-time",
        tmo.c_str(),
        "-o",
        tmp.c_str(),
        kManifestUrl,
        nullptr,
    };
    ::execvp("curl", const_cast<char* const*>(argv));
    ::_exit(127);
  }

  int status = 0;
  if (::waitpid(pid, &status, 0) < 0) {
    fs::remove(tmp, ec);
    return Error::make(ErrorCode::IoError, "waitpid failed fetching manifest");
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fs::remove(tmp, ec);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return Error::make(ErrorCode::IoError, "Manifest fetch failed (exit " + std::to_string(code) + ")");
  }
  std::ifstream ifs(tmp, std::ios::binary);
  if (!ifs) {
    fs::remove(tmp, ec);
    return Error::make(ErrorCode::IoError, "Failed reading fetched manifest");
  }
  out_json.assign((std::istreambuf_iterator<char>(ifs)),
                  std::istreambuf_iterator<char>());
  ifs.close();
  fs::remove(tmp, ec);
  if (out_json.empty()) {
    return Error::make(ErrorCode::IoError, "Fetched empty manifest");
  }
  return Error::success();
#endif
}

Error StemModelManager::save_manifest_cache(const std::string& json_text,
                                            const std::vector<LocalDriveInfo>& drives) {
  auto parsed = parse_manifest_json(json_text);
  if (!parsed.ok()) return parsed.error;
  std::string dir = choose_writable_models_dir(drives);
  if (dir.empty()) {
    return Error::make(ErrorCode::PermissionDenied, "No writable CrateBridge/models dir for cache");
  }
  return write_file_atomic(fs::path(dir) / "manifest-cache.json", json_text);
}

bool StemModelManager::load_manifest_cache(std::string& out_json,
                                           const std::vector<LocalDriveInfo>& drives) {
  out_json.clear();
  for (const auto& drv : drives) {
    if (drv.mount_path.empty()) continue;
    fs::path p = fs::path(drv.mount_path) / "CrateBridge" / "models" / "manifest-cache.json";
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) continue;
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) continue;
    std::string body((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
    if (parse_manifest_json(body).ok()) {
      out_json = std::move(body);
      return true;
    }
  }
  return false;
}

ModelCatalog StemModelManager::load_best_cached_catalog(
    const std::vector<LocalDriveInfo>& drives) {
  std::string cached_json;
  if (load_manifest_cache(cached_json, drives)) {
    auto res = parse_manifest_json(cached_json);
    if (res.ok()) return std::move(res.value);
  }
  return builtin_manifest_catalog();
}

std::vector<StemModelStatus> StemModelManager::scan_models(
    const std::vector<StemModelSpec>& catalog,
    const std::vector<LocalDriveInfo>& drives,
    const RuntimeLibrarySpec& runtime) {
  std::vector<StemModelStatus> out;
  out.reserve(catalog.size());
  std::set<std::string> seen_ids;

  for (const auto& spec : catalog) {
    seen_ids.insert(spec.id);
    StemModelStatus st;
    st.spec = spec;
    st.compat = check_compatibility(spec, runtime);
    st.compatible = (st.compat == ModelCompatibility::Supported);
    if (spec.backend == StemBackendKind::FastDsp) {
      st.installed = true;
      out.push_back(std::move(st));
      continue;
    }

    auto files = effective_files(spec);
    bool files_valid = !files.empty();
    for (const auto& f : files) {
      if (!validate_single_filename(f.filename).ok()) {
        files_valid = false;
        break;
      }
    }
    if (!files_valid) {
      out.push_back(std::move(st));
      continue;
    }

    for (const auto& drv : drives) {
      if (drv.mount_path.empty()) continue;
      fs::path models_dir = fs::path(drv.mount_path) / "CrateBridge" / "models";
      std::vector<std::string> found_paths;
      std::uint64_t total_sz = 0;
      bool all_present = true;
      for (const auto& f : files) {
        fs::path cand = models_dir / f.filename;
        std::error_code ec;
        if (!fs::is_regular_file(cand, ec) ||
            !is_within_root(models_dir.string(), cand.string())) {
          all_present = false;
          break;
        }
        auto sz = fs::file_size(cand, ec);
        if (ec || sz == 0) {
          all_present = false;
          break;
        }
        found_paths.push_back(cand.string());
        total_sz += sz;
      }
      if (all_present && !found_paths.empty()) {
        st.installed = true;
        st.installed_path = found_paths.front();
        st.installed_files = std::move(found_paths);
        st.disk_bytes = total_sz;
        st.update_available = check_receipt_update_needed(models_dir, spec);
        break;
      }
    }
    out.push_back(std::move(st));
  }

  // Keep previously installed models usable and deletable even if removed from remote manifest.json.
  for (const auto& drv : drives) {
    if (drv.mount_path.empty()) continue;
    fs::path models_dir = fs::path(drv.mount_path) / "CrateBridge" / "models";
    std::error_code ec;
    if (!fs::is_directory(models_dir, ec)) continue;
    fs::directory_iterator it(models_dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) continue;
    for (const auto& ent : it) {
      std::string fname = ent.path().filename().string();
      static constexpr const char* kSuffix = ".installed.json";
      const std::size_t slen = std::strlen(kSuffix);
      if (fname.size() <= slen || fname.compare(fname.size() - slen, slen, kSuffix) != 0) {
        continue;
      }
      InstalledReceipt rec = read_installed_receipt(ent.path().string());
      if (!rec.valid || rec.id == "onnxruntime" || seen_ids.count(rec.id) > 0) continue;

      std::vector<std::string> found_paths;
      std::uint64_t total_sz = 0;
      bool all_present = true;
      for (const auto& f : rec.files) {
        if (!validate_single_filename(f.filename).ok()) {
          all_present = false;
          break;
        }
        fs::path cand = models_dir / f.filename;
        std::error_code fec;
        if (!fs::is_regular_file(cand, fec)) {
          all_present = false;
          break;
        }
        auto sz = fs::file_size(cand, fec);
        if (fec || sz == 0) {
          all_present = false;
          break;
        }
        found_paths.push_back(cand.string());
        total_sz += sz;
      }
      if (!all_present || found_paths.empty()) continue;

      seen_ids.insert(rec.id);
      StemModelStatus st;
      st.spec.id = rec.id;
      st.spec.filename = rec.files.front().filename;
      st.spec.display_name = rec.display_name;
      st.spec.version = rec.version;
      st.spec.adapter = rec.adapter;
      st.spec.stem_ids = rec.stem_ids;
      st.spec.stem_count = rec.stem_count;
      st.spec.stems_summary = format_stems_summary(rec.stem_ids);
      st.spec.expected_sample_rate = rec.expected_sample_rate;
      st.spec.backend = StemBackendKind::Onnx;
      st.spec.files = rec.files;
      st.spec.from_manifest = false;
      st.removed_from_catalog = true;
      st.installed = true;
      st.compat = check_compatibility(st.spec, runtime);
      st.compatible = (st.compat == ModelCompatibility::Supported);
      st.installed_version = rec.version;
      st.installed_path = found_paths.front();
      st.installed_files = std::move(found_paths);
      st.disk_bytes = total_sz;
      out.push_back(std::move(st));
    }
  }

  return out;
}

StemModelStatus StemModelManager::scan_runtime(const RuntimeLibrarySpec& runtime,
                                               const std::vector<LocalDriveInfo>& drives) {
  StemModelSpec rt_spec;
  rt_spec.id = runtime.id.empty() ? std::string("onnxruntime") : runtime.id;
  rt_spec.display_name = runtime.name.empty() ? std::string("ONNX Runtime") : runtime.name;
  rt_spec.stems_summary = "Runtime v" + runtime.version;
  rt_spec.version = runtime.version;
  rt_spec.backend = StemBackendKind::Onnx;
  rt_spec.files = runtime.files;
  if (!rt_spec.files.empty()) {
    rt_spec.filename = rt_spec.files.front().filename;
    rt_spec.download_url = rt_spec.files.front().url;
    rt_spec.expected_sha256 = rt_spec.files.front().sha256;
    for (const auto& f : rt_spec.files) rt_spec.approx_bytes += f.size;
  }
  auto res = scan_models({rt_spec}, drives, runtime);
  if (!res.empty()) return res.front();
  StemModelStatus empty_rt{};
  empty_rt.spec = rt_spec;
  return empty_rt;
}

std::string StemModelManager::choose_writable_models_dir(
    const std::vector<LocalDriveInfo>& drives) {
  const LocalDriveInfo* best_user = nullptr;
  const LocalDriveInfo* best_any = nullptr;
  for (const auto& drv : drives) {
    if (drv.read_only || drv.mount_path.empty()) continue;
    const bool is_user = (drv.volume_id == "user" || drv.mount_path == "/storage");
    if (is_user && (!best_user || drv.free_bytes > best_user->free_bytes)) {
      best_user = &drv;
    }
    if (!best_any || drv.free_bytes > best_any->free_bytes) {
      best_any = &drv;
    }
  }
  const LocalDriveInfo* best = best_user ? best_user : best_any;
  if (!best) return {};
  return (fs::path(best->mount_path) / "CrateBridge" / "models").string();
}

std::string StemModelManager::choose_writable_runtime_dir(
    const std::vector<LocalDriveInfo>& drives) {
#ifndef _WIN32
  const LocalDriveInfo* best_user_exec = nullptr;
  const LocalDriveInfo* best_exec = nullptr;
  for (const auto& drv : drives) {
    if (drv.read_only || drv.mount_path.empty()) continue;
    struct statvfs stv{};
    if (::statvfs(drv.mount_path.c_str(), &stv) == 0 && (stv.f_flag & ST_NOEXEC) == 0) {
      const bool is_user = (drv.volume_id == "user" || drv.mount_path == "/storage");
      if (is_user && (!best_user_exec || drv.free_bytes > best_user_exec->free_bytes)) {
        best_user_exec = &drv;
      }
      if (!best_exec || drv.free_bytes > best_exec->free_bytes) {
        best_exec = &drv;
      }
    }
  }
  const LocalDriveInfo* picked = best_user_exec ? best_user_exec : best_exec;
  if (picked) {
    return (fs::path(picked->mount_path) / "CrateBridge" / "models").string();
  }
#endif
  return choose_writable_models_dir(drives);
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
  if (!is_supported_adapter(spec.adapter)) {
    return Error::make(ErrorCode::Unsupported, "Model adapter requires a newer CrateBridge release.");
  }

  auto files = effective_files(spec);
  if (files.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Model manifest entry has no files");
  }
  std::uint64_t total_expected = 0;
  for (const auto& f : files) {
    if (auto e = validate_single_filename(f.filename); !e.ok()) return e.error;
    if (!is_trusted_download_url(f.url)) {
      return Error::make(ErrorCode::PermissionDenied,
                         "Rejected untrusted download URL for " + f.filename);
    }
    if (!is_valid_sha256_hex(f.sha256)) {
      return Error::make(ErrorCode::Unsupported,
                         "Missing or invalid SHA-256 digest for " + f.filename);
    }
    total_expected += f.size;
  }
  if (total_expected == 0) total_expected = spec.approx_bytes;

  const bool is_runtime_dl =
      (spec.id == "onnxruntime" || spec.filename == "libonnxruntime.so");
  std::string dir = is_runtime_dl ? choose_writable_runtime_dir(drives)
                                  : choose_writable_models_dir(drives);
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
  if (chosen_drv && chosen_drv->free_bytes > 0 && total_expected > 0 &&
      chosen_drv->free_bytes < total_expected) {
    return Error::make(ErrorCode::IoError, "Insufficient free space on target drive for " + spec.display_name);
  }

  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    return Error::make(ErrorCode::IoError, "Failed to create models directory: " + ec.message());
  }

  struct StagedFile {
    fs::path final_path;
    fs::path part_path;
  };
  std::vector<StagedFile> staged;
  staged.reserve(files.size());
  auto cleanup_parts = [&]() {
    std::error_code rec;
    for (const auto& sf : staged) {
      fs::remove(sf.part_path, rec);
    }
  };

  std::uint64_t bytes_completed_prev = 0;
  for (const auto& f : files) {
    fs::path final_path = fs::path(dir) / f.filename;
    fs::path part_path = fs::path(dir) / (f.filename + ".part");
    if (!is_within_root(dir, final_path.string()) ||
        !is_within_root(dir, part_path.string())) {
      cleanup_parts();
      return Error::make(ErrorCode::InvalidPath, "Model path escaped models directory");
    }
    fs::remove(part_path, ec);
    staged.push_back(StagedFile{final_path, part_path});

    auto file_prog = [&](std::uint64_t done, std::uint64_t /*ftot*/) {
      if (progress) {
        std::uint64_t agg = bytes_completed_prev + done;
        progress(agg, total_expected > 0 ? total_expected : agg);
      }
    };

    Error dl_err;
    if (runner) {
      dl_err = runner(f.url, part_path.string(), cancel_flag, file_prog);
    } else {
      dl_err = run_system_curl_download(f.url, part_path.string(),
                                        cancel_flag, f.size, file_prog);
    }
    if (!dl_err.ok()) {
      cleanup_parts();
      return dl_err;
    }
    if (cancel_flag.load()) {
      cleanup_parts();
      return Error::make(ErrorCode::Cancelled, "Model download cancelled");
    }

    std::string actual_hex;
    if (auto e = sha256_file_hex(part_path.string(), actual_hex); !e.ok()) {
      cleanup_parts();
      return e;
    }
    if (lowercase_ascii(actual_hex) != lowercase_ascii(f.sha256)) {
      cleanup_parts();
      return Error::make(ErrorCode::IoError, "SHA-256 checksum mismatch for " + f.filename);
    }
    if (!fsync_file_path(part_path)) {
      cleanup_parts();
      return Error::make(ErrorCode::IoError, "fsync failed writing " + f.filename);
    }
    auto actual_sz = fs::file_size(part_path, ec);
    bytes_completed_prev += ec ? f.size : actual_sz;
  }

  for (const auto& sf : staged) {
    fs::rename(sf.part_path, sf.final_path, ec);
    if (ec) {
      cleanup_parts();
      return Error::make(ErrorCode::IoError, "Failed to install model file: " + ec.message());
    }
  }
  write_installed_receipt(fs::path(dir), spec);
  if (out_installed_path && !staged.empty()) {
    *out_installed_path = staged.front().final_path.string();
  }
  return Error::success();
}

Error StemModelManager::delete_model(const StemModelSpec& spec,
                                     const std::vector<LocalDriveInfo>& drives) {
  if (spec.backend != StemBackendKind::Onnx) {
    return Error::make(ErrorCode::InvalidPath, "Built-in algorithm cannot be deleted");
  }
  auto files = effective_files(spec);
  if (files.empty()) {
    return Error::make(ErrorCode::InvalidPath, "Missing model filenames");
  }
  for (const auto& f : files) {
    if (auto e = validate_single_filename(f.filename); !e.ok()) return e.error;
  }

  bool removed_any = false;
  for (const auto& drv : drives) {
    if (drv.read_only || drv.mount_path.empty()) continue;
    fs::path models_dir = fs::path(drv.mount_path) / "CrateBridge" / "models";
    std::error_code ec;
    for (const auto& f : files) {
      fs::path target = models_dir / f.filename;
      fs::path part = models_dir / (f.filename + ".part");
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
    fs::path rec = receipt_path_for(models_dir, spec.id);
    if (is_within_root(models_dir.string(), rec.string()) && fs::exists(rec, ec)) {
      fs::remove(rec, ec);
    }
  }
  if (!removed_any) {
    return Error::make(ErrorCode::IoError, "No writable installed model file removed for " + spec.display_name);
  }
  return Error::success();
}

}  // namespace cratebridge
