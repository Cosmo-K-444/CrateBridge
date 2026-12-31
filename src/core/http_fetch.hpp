#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "core/error.hpp"

namespace cratebridge {

using HttpsProgressCb =
    std::function<void(std::uint64_t bytes_done, std::uint64_t bytes_total)>;

// Fetches an HTTPS text/JSON payload via dlopen("libcurl.so.4") with strict TLS
// verification (CA bundle + SSL_VERIFYPEER/HOST), falling back to system `curl`.
Error fetch_https_text(const std::string& url,
                       int timeout_sec,
                       std::string& out_text,
                       std::size_t max_bytes = 2u * 1024u * 1024u);

// Streams an HTTPS asset into part_path via dlopen("libcurl.so.4") -> system `curl`.
Error download_https_file(const std::string& url,
                          const std::string& part_path,
                          std::atomic<bool>& cancel_flag,
                          std::uint64_t expected_bytes,
                          HttpsProgressCb on_progress = nullptr);

}  // namespace cratebridge
