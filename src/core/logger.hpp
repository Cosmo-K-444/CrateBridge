#pragma once

#include <mutex>
#include <string>
#include <vector>

namespace cratebridge {

enum class LogLevel {
  Debug,
  Info,
  Warn,
  Error,
};

// Thread-safe logger that strictly redacts registered secrets and credential
// patterns (password=, token=, secret=, Authorization:) before writing.
class Logger {
 public:
  static Logger& instance();

  void set_log_file(const std::string& path);
  void register_secret(const std::string& secret);
  void clear_secrets();

  std::string redact(const std::string& input) const;
  void log(LogLevel level, const std::string& component,
           const std::string& message);

  std::vector<std::string> recent_lines(std::size_t max_lines = 50) const;

 private:
  Logger() = default;
  mutable std::mutex mutex_;
  std::string log_file_;
  std::vector<std::string> secrets_;
  std::vector<std::string> ring_;
};

}  // namespace cratebridge
