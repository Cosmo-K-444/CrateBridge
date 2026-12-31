#include "core/http_fetch.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#ifndef _WIN32
#include <csignal>
#include <dlfcn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace cratebridge {
namespace fs = std::filesystem;

#ifndef _WIN32
namespace {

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

void apply_common_tls_opts(const LibCurlRuntime& lc, void* curl, const std::string& url) {
  (void)lc.easy_setopt(curl, 10002, url.c_str());           // CURLOPT_URL
  (void)lc.easy_setopt(curl, 10018, "CrateBridge/1.0");     // CURLOPT_USERAGENT
  (void)lc.easy_setopt(curl, 52, 1L);                       // CURLOPT_FOLLOWLOCATION
  (void)lc.easy_setopt(curl, 68, 8L);                       // CURLOPT_MAXREDIRS
  (void)lc.easy_setopt(curl, 45, 1L);                       // CURLOPT_FAILONERROR
  (void)lc.easy_setopt(curl, 64, 1L);                       // CURLOPT_SSL_VERIFYPEER
  (void)lc.easy_setopt(curl, 81, 2L);                       // CURLOPT_SSL_VERIFYHOST
  if (const char* ca = find_ca_bundle_path()) {
    (void)lc.easy_setopt(curl, 10065, ca);                  // CURLOPT_CAINFO
  }
  (void)lc.easy_setopt(curl, 181, 2L);                      // CURLOPT_PROTOCOLS = HTTPS
  (void)lc.easy_setopt(curl, 182, 2L);                      // CURLOPT_REDIR_PROTOCOLS = HTTPS
}

}  // namespace
#endif  // !_WIN32

Error fetch_https_text(const std::string& url,
                       int timeout_sec,
                       std::string& out_text,
                       std::size_t max_bytes) {
  out_text.clear();
  const int clamped_timeout = std::clamp(timeout_sec, 2, 30);
#ifdef _WIN32
  (void)url;
  (void)clamped_timeout;
  (void)max_bytes;
  return Error::make(ErrorCode::Unsupported, "Remote HTTPS curl fetch runs on MPC Linux targets.");
#else
  if (const auto& lc = get_libcurl_runtime(); lc.loaded) {
    struct TextCtx {
      std::string* buf = nullptr;
      std::size_t max_sz = 0;
    } ctx{&out_text, max_bytes};
    auto write_cb = +[](char* ptr, std::size_t size, std::size_t nmemb, void* ud) -> std::size_t {
      auto* c = static_cast<TextCtx*>(ud);
      const std::size_t bytes = size * nmemb;
      if (!c || !c->buf || c->buf->size() + bytes > c->max_sz) return 0;
      c->buf->append(ptr, bytes);
      return bytes;
    };
    void* curl = lc.easy_init();
    if (!curl) {
      return Error::make(ErrorCode::IoError, "curl_easy_init failed");
    }
    apply_common_tls_opts(lc, curl, url);
    (void)lc.easy_setopt(curl, 78, 5L);                                  // CURLOPT_CONNECTTIMEOUT
    (void)lc.easy_setopt(curl, 13, static_cast<long>(clamped_timeout));  // CURLOPT_TIMEOUT
    (void)lc.easy_setopt(curl, 43, 1L);                                  // CURLOPT_NOPROGRESS
    (void)lc.easy_setopt(curl, 20011, write_cb);                         // CURLOPT_WRITEFUNCTION
    (void)lc.easy_setopt(curl, 10001, &ctx);                             // CURLOPT_WRITEDATA
    const int rc = lc.easy_perform(curl);
    lc.easy_cleanup(curl);
    if (rc != 0) {
      const char* msg = lc.easy_strerror ? lc.easy_strerror(rc) : "curl perform error";
      out_text.clear();
      return Error::make(ErrorCode::IoError, std::string("HTTPS fetch failed (") + msg + ")");
    }
    if (out_text.empty()) {
      return Error::make(ErrorCode::IoError, "Fetched empty HTTPS payload");
    }
    return Error::success();
  }

  std::error_code ec;
  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path tmp = fs::temp_directory_path(ec) /
                 ("cb_https_" + std::to_string(::getpid()) + "_" + std::to_string(stamp) + ".tmp");
  if (ec) {
    return Error::make(ErrorCode::IoError, "Temp path unavailable for HTTPS fetch");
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
        "--proto",
        "=https",
        "--proto-redir",
        "=https",
        "--connect-timeout",
        "5",
        "--max-time",
        tmo.c_str(),
        "-A",
        "CrateBridge/1.0",
        "-o",
        tmp.c_str(),
        url.c_str(),
        nullptr,
    };
    ::execvp("curl", const_cast<char* const*>(argv));
    ::_exit(127);
  }

  int status = 0;
  if (::waitpid(pid, &status, 0) < 0) {
    fs::remove(tmp, ec);
    return Error::make(ErrorCode::IoError, "waitpid failed fetching HTTPS payload");
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fs::remove(tmp, ec);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return Error::make(ErrorCode::IoError, "HTTPS fetch failed (exit " + std::to_string(code) + ")");
  }
  std::ifstream ifs(tmp, std::ios::binary);
  if (!ifs) {
    fs::remove(tmp, ec);
    return Error::make(ErrorCode::IoError, "Failed reading fetched HTTPS payload");
  }
  out_text.assign((std::istreambuf_iterator<char>(ifs)),
                  std::istreambuf_iterator<char>());
  ifs.close();
  fs::remove(tmp, ec);
  if (out_text.size() > max_bytes) {
    out_text.clear();
    return Error::make(ErrorCode::IoError, "HTTPS payload exceeded size limit");
  }
  if (out_text.empty()) {
    return Error::make(ErrorCode::IoError, "Fetched empty HTTPS payload");
  }
  return Error::success();
#endif
}

Error download_https_file(const std::string& url,
                          const std::string& part_path,
                          std::atomic<bool>& cancel_flag,
                          std::uint64_t expected_bytes,
                          HttpsProgressCb on_progress) {
#ifdef _WIN32
  (void)url;
  (void)part_path;
  (void)cancel_flag;
  (void)expected_bytes;
  (void)on_progress;
  return Error::make(ErrorCode::Unsupported, "HTTPS download runs on MPC Linux targets.");
#else
  if (const auto& lc = get_libcurl_runtime(); lc.loaded) {
    struct FileDlCtx {
      std::ofstream* ofs = nullptr;
      std::atomic<bool>* cancel = nullptr;
      std::uint64_t expected = 0;
      std::uint64_t written = 0;
      bool io_err = false;
      HttpsProgressCb* cb = nullptr;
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

    apply_common_tls_opts(lc, curl, url);
    (void)lc.easy_setopt(curl, 78, 15L);                      // CURLOPT_CONNECTTIMEOUT
    (void)lc.easy_setopt(curl, 19, 1024L);                    // CURLOPT_LOW_SPEED_LIMIT
    (void)lc.easy_setopt(curl, 20, 30L);                      // CURLOPT_LOW_SPEED_TIME
    (void)lc.easy_setopt(curl, 20011, write_cb);              // CURLOPT_WRITEFUNCTION
    (void)lc.easy_setopt(curl, 10001, &ctx);                  // CURLOPT_WRITEDATA
    (void)lc.easy_setopt(curl, 43, 0L);                       // CURLOPT_NOPROGRESS
    (void)lc.easy_setopt(curl, 20219, xfer_cb);               // CURLOPT_XFERINFOFUNCTION
    (void)lc.easy_setopt(curl, 10057, &ctx);                  // CURLOPT_XFERINFODATA

    const int rc = lc.easy_perform(curl);
    lc.easy_cleanup(curl);
    ofs.flush();
    ofs.close();

    if (cancel_flag.load() || rc == 42) {
      return Error::make(ErrorCode::Cancelled, "Download cancelled");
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
        "--proto",
        "=https",
        "--proto-redir",
        "=https",
        "--connect-timeout",
        "15",
        "-A",
        "CrateBridge/1.0",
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
      return Error::make(ErrorCode::Cancelled, "Download cancelled");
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
        return Error::make(ErrorCode::Cancelled, "Download cancelled");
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

}  // namespace cratebridge
