#include "core/path_safety.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <vector>

namespace cratebridge {

namespace fs = std::filesystem;

Result<std::string> normalize_relative_path(const std::string& raw) {
  if (raw.find('\0') != std::string::npos) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Path contains NUL byte"));
  }
  std::string slash = raw;
  std::replace(slash.begin(), slash.end(), '\\', '/');

  std::vector<std::string> parts;
  std::size_t i = 0;
  while (i < slash.size()) {
    while (i < slash.size() && slash[i] == '/') ++i;
    if (i >= slash.size()) break;
    std::size_t j = slash.find('/', i);
    if (j == std::string::npos) j = slash.size();
    std::string seg = slash.substr(i, j - i);
    i = j;

    if (seg == "." || seg.empty()) continue;
    if (seg == "..") {
      if (parts.empty()) {
        return Result<std::string>::failure(
            Error::make(ErrorCode::InvalidPath, "Path escapes root via '..'"));
      }
      parts.pop_back();
      continue;
    }
    parts.push_back(std::move(seg));
  }

  std::string out;
  for (std::size_t k = 0; k < parts.size(); ++k) {
    if (k > 0) out += '/';
    out += parts[k];
  }
  return Result<std::string>::success(std::move(out));
}

Result<std::string> join_safe_path(const std::string& base,
                                   const std::string& rel) {
  if (rel.find('\0') != std::string::npos || base.find('\0') != std::string::npos) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Path contains NUL byte"));
  }
  // Reject absolute Windows/POSIX paths passed as relative dependencies.
  if (!rel.empty() && (rel[0] == '/' || rel[0] == '\\' ||
                       (rel.size() >= 2 && std::isalpha(static_cast<unsigned char>(rel[0])) && rel[1] == ':'))) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Absolute path refused as relative reference"));
  }
  auto norm_base = normalize_relative_path(base);
  if (!norm_base.ok()) return norm_base;

  std::string combined = norm_base.value.empty() ? rel : (norm_base.value + "/" + rel);
  return normalize_relative_path(combined);
}

Result<std::string> validate_single_filename(const std::string& name) {
  if (name.empty() || name == "." || name == "..") {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Invalid file name"));
  }
  if (name.find('\0') != std::string::npos ||
      name.find('/') != std::string::npos ||
      name.find('\\') != std::string::npos) {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "File name must not contain separators or NUL"));
  }
  return Result<std::string>::success(name);
}

Result<std::string> validate_directory_name(const std::string& raw) {
  std::size_t b = 0;
  std::size_t e = raw.size();
  while (b < e && (raw[b] == ' ' || raw[b] == '\t' || raw[b] == '\r' || raw[b] == '\n')) ++b;
  while (e > b && (raw[e - 1] == ' ' || raw[e - 1] == '\t' || raw[e - 1] == '\r' || raw[e - 1] == '\n')) --e;
  const std::string trimmed = raw.substr(b, e - b);
  auto single = validate_single_filename(trimmed);
  if (!single.ok()) return single;
  if (trimmed.back() == '.') {
    return Result<std::string>::failure(
        Error::make(ErrorCode::InvalidPath, "Folder name cannot end with '.'"));
  }
  static constexpr const char* kBad = ":*?\"<>|";
  for (unsigned char ch : trimmed) {
    if (ch < 0x20u || std::strchr(kBad, static_cast<char>(ch)) != nullptr) {
      return Result<std::string>::failure(
          Error::make(ErrorCode::InvalidPath, "Folder name contains invalid characters"));
    }
  }
  return Result<std::string>::success(trimmed);
}

bool is_within_root(const std::string& canonical_root,
                    const std::string& canonical_candidate) {
  std::error_code ec;
  fs::path root = fs::path(canonical_root).lexically_normal();
  fs::path cand = fs::path(canonical_candidate).lexically_normal();
  auto root_it = root.begin();
  auto cand_it = cand.begin();
  for (; root_it != root.end(); ++root_it, ++cand_it) {
    if (cand_it == cand.end()) return false;
#ifdef _WIN32
    std::string a = root_it->string();
    std::string b = cand_it->string();
    std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (a != b) return false;
#else
    if (*root_it != *cand_it) return false;
#endif
  }
  return !ec;
}

std::string lowercase_extension(const std::string& path) {
  std::size_t slash = path.find_last_of("/\\");
  std::size_t dot = path.find_last_of('.');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
    return {};
  }
  std::string ext = path.substr(dot);
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext;
}

}  // namespace cratebridge
