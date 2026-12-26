#include "core/error.hpp"
#include "core/types.hpp"

namespace cratebridge {

std::string to_string(SourceKind kind) {
  switch (kind) {
    case SourceKind::Local: return "local";
    case SourceKind::Smb: return "smb";
    case SourceKind::Afp: return "afp";
    case SourceKind::Fake: return "fake";
  }
  return "unknown";
}

std::string to_string(AuthState state) {
  switch (state) {
    case AuthState::SignedOut: return "signed_out";
    case AuthState::SigningIn: return "signing_in";
    case AuthState::Ready: return "ready";
    case AuthState::Expired: return "expired";
  }
  return "unknown";
}

std::string to_string(ErrorCode code) {
  switch (code) {
    case ErrorCode::Ok: return "ok";
    case ErrorCode::Unreachable: return "unreachable";
    case ErrorCode::AuthFailed: return "auth_failed";
    case ErrorCode::AuthExpired: return "auth_expired";
    case ErrorCode::NotFound: return "not_found";
    case ErrorCode::PermissionDenied: return "permission_denied";
    case ErrorCode::RateLimited: return "rate_limited";
    case ErrorCode::Timeout: return "timeout";
    case ErrorCode::Unsupported: return "unsupported";
    case ErrorCode::Cancelled: return "cancelled";
    case ErrorCode::Smb1Refused: return "smb1_refused";
    case ErrorCode::InvalidPath: return "invalid_path";
    case ErrorCode::AlreadyExists: return "already_exists";
    case ErrorCode::IoError: return "io_error";
    case ErrorCode::ProtocolError: return "protocol_error";
    case ErrorCode::DeviceRemoved: return "device_removed";
    case ErrorCode::HelperUnavailable: return "helper_unavailable";
  }
  return "unknown_error";
}

}  // namespace cratebridge
