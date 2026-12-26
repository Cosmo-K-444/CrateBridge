#pragma once

#include <string>
#include <utility>

namespace cratebridge {

enum class ErrorCode {
  Ok,
  Unreachable,
  AuthFailed,
  AuthExpired,
  NotFound,
  PermissionDenied,
  RateLimited,
  Timeout,
  Unsupported,
  Cancelled,
  Smb1Refused,
  InvalidPath,
  AlreadyExists,
  IoError,
  ProtocolError,
  DeviceRemoved,
  HelperUnavailable,
};

std::string to_string(ErrorCode code);

struct Error {
  ErrorCode code = ErrorCode::Ok;
  std::string message;
  std::string source_label;
  std::string operation;
  bool retryable = false;

  bool ok() const { return code == ErrorCode::Ok; }

  static Error success() { return Error{}; }
  static Error make(ErrorCode c, std::string msg, bool retry = false,
                    std::string src = {}, std::string op = {}) {
    Error e;
    e.code = c;
    e.message = std::move(msg);
    e.retryable = retry;
    e.source_label = std::move(src);
    e.operation = std::move(op);
    return e;
  }
};

template <typename T>
struct Result {
  T value{};
  Error error{};

  bool ok() const { return error.ok(); }

  static Result<T> success(T v) {
    Result<T> r;
    r.value = std::move(v);
    return r;
  }

  static Result<T> failure(Error e) {
    Result<T> r;
    r.error = std::move(e);
    return r;
  }
};

}  // namespace cratebridge
