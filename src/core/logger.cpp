#include "core/logger.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <fstream>
#include <sstream>

namespace cratebridge {

namespace {

const char* level_str(LogLevel level) {
  switch (level) {
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warn: return "WARN";
    case LogLevel::Error: return "ERROR";
  }
  return "INFO";
}

std::string timestamp_utc() {
  using namespace std::chrono;
  auto now = system_clock::now();
  std::time_t t = system_clock::to_time_t(now);
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return std::string(buf);
}

std::string redact_key_value_pattern(std::string text, const std::string& key) {
  std::string lower = text;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::string lower_key = key;
  std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  std::size_t pos = 0;
  while ((pos = lower.find(lower_key, pos)) != std::string::npos) {
    std::size_t val_start = pos + lower_key.size();
    std::size_t val_end = val_start;
    while (val_end < text.size() && text[val_end] != ' ' &&
           text[val_end] != '&' && text[val_end] != ';' &&
           text[val_end] != ',' && text[val_end] != '"' &&
           text[val_end] != '\'') {
      ++val_end;
    }
    text.replace(val_start, val_end - val_start, "[REDACTED]");
    lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    pos = val_start + 10;
  }
  return text;
}

}  // namespace

Logger& Logger::instance() {
  static Logger inst;
  return inst;
}

void Logger::set_log_file(const std::string& path) {
  std::lock_guard<std::mutex> lock(mutex_);
  log_file_ = path;
}

void Logger::register_secret(const std::string& secret) {
  if (secret.size() < 3) return;
  std::lock_guard<std::mutex> lock(mutex_);
  if (std::find(secrets_.begin(), secrets_.end(), secret) == secrets_.end()) {
    secrets_.push_back(secret);
  }
}

void Logger::clear_secrets() {
  std::lock_guard<std::mutex> lock(mutex_);
  secrets_.clear();
}

std::string Logger::redact(const std::string& input) const {
  std::string out = input;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& s : secrets_) {
      if (s.empty()) continue;
      std::size_t pos = 0;
      while ((pos = out.find(s, pos)) != std::string::npos) {
        out.replace(pos, s.size(), "[REDACTED]");
        pos += 10;
      }
    }
  }
  out = redact_key_value_pattern(std::move(out), "password=");
  out = redact_key_value_pattern(std::move(out), "passphrase=");
  out = redact_key_value_pattern(std::move(out), "token=");
  out = redact_key_value_pattern(std::move(out), "secret=");
  out = redact_key_value_pattern(std::move(out), "authorization:");
  out = redact_key_value_pattern(std::move(out), "bearer ");
  return out;
}

void Logger::log(LogLevel level, const std::string& component,
                 const std::string& message) {
  std::string line = timestamp_utc() + " [" + level_str(level) + "] [" +
                     component + "] " + redact(message);
  std::lock_guard<std::mutex> lock(mutex_);
  ring_.push_back(line);
  if (ring_.size() > 256) {
    ring_.erase(ring_.begin());
  }
  if (!log_file_.empty()) {
    std::ofstream ofs(log_file_, std::ios::app);
    if (ofs) {
      ofs << line << '\n';
    }
  }
}

std::vector<std::string> Logger::recent_lines(std::size_t max_lines) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (ring_.size() <= max_lines) return ring_;
  return std::vector<std::string>(ring_.end() - static_cast<std::ptrdiff_t>(max_lines),
                                  ring_.end());
}

}  // namespace cratebridge
