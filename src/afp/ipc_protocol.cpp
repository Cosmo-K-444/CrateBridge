#include "afp/ipc_protocol.hpp"

#include <cstring>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace cratebridge::afp_ipc {

namespace {

void append_be32(std::vector<std::uint8_t>& out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
  out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
}

std::uint32_t read_be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
         static_cast<std::uint32_t>(p[3]);
}

#if defined(__unix__) || defined(__APPLE__)
bool write_all(int fd, const std::uint8_t* data, std::size_t n) {
  std::size_t off = 0;
  while (off < n) {
    ssize_t w = ::send(fd, data + off, n - off, 0);
    if (w <= 0) return false;
    off += static_cast<std::size_t>(w);
  }
  return true;
}

bool read_all(int fd, std::uint8_t* data, std::size_t n) {
  std::size_t off = 0;
  while (off < n) {
    ssize_t r = ::recv(fd, data + off, n - off, 0);
    if (r <= 0) return false;
    off += static_cast<std::size_t>(r);
  }
  return true;
}
#endif

}  // namespace

std::vector<std::uint8_t> encode_frame(const Frame& frame) {
  std::vector<std::uint8_t> out;
  out.reserve(8 + frame.json_control.size() + frame.binary_data.size());
  append_be32(out, static_cast<std::uint32_t>(frame.json_control.size()));
  out.insert(out.end(), frame.json_control.begin(), frame.json_control.end());
  append_be32(out, static_cast<std::uint32_t>(frame.binary_data.size()));
  out.insert(out.end(), frame.binary_data.begin(), frame.binary_data.end());
  return out;
}

Result<Frame> decode_frame(const std::vector<std::uint8_t>& wire_bytes) {
  if (wire_bytes.size() < 8) {
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "Truncated AFP IPC frame header"));
  }
  std::uint32_t json_len = read_be32(wire_bytes.data());
  if (json_len > kMaxControlBytes || 4u + json_len + 4u > wire_bytes.size()) {
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "Invalid AFP IPC JSON length"));
  }
  std::size_t bin_len_off = 4u + json_len;
  std::uint32_t bin_len = read_be32(wire_bytes.data() + bin_len_off);
  if (bin_len > kMaxBinaryBytes || bin_len_off + 4u + bin_len != wire_bytes.size()) {
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "Invalid AFP IPC binary length"));
  }

  Frame f;
  f.json_control.assign(
      reinterpret_cast<const char*>(wire_bytes.data() + 4), json_len);
  f.binary_data.assign(wire_bytes.begin() + static_cast<std::ptrdiff_t>(bin_len_off + 4),
                       wire_bytes.end());
  return Result<Frame>::success(std::move(f));
}

std::string default_socket_path() {
  return "/tmp/cratebridge-afp-helper.sock";
}

Result<Frame> send_and_receive(const std::string& socket_path,
                               const Frame& request) {
#if defined(__unix__) || defined(__APPLE__)
  int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    return Result<Frame>::failure(
        Error::make(ErrorCode::HelperUnavailable, "Failed to create AF_UNIX socket"));
  }
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (socket_path.size() >= sizeof(addr.sun_path)) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::InvalidPath, "AFP helper socket path too long"));
  }
  std::strncpy(addr.sun_path, socket_path.c_str(), sizeof(addr.sun_path) - 1);
  if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::HelperUnavailable,
                    "cratebridge-afp-helper socket unavailable at " + socket_path,
                    true));
  }

  auto wire = encode_frame(request);
  if (!write_all(fd, wire.data(), wire.size())) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::IoError, "AFP IPC send failed", true));
  }

  std::uint8_t hdr[4];
  if (!read_all(fd, hdr, 4)) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "AFP IPC read control length failed"));
  }
  std::uint32_t jlen = read_be32(hdr);
  if (jlen > kMaxControlBytes) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "AFP IPC response control too large"));
  }
  Frame resp;
  resp.json_control.resize(jlen);
  if (jlen > 0 && !read_all(fd, reinterpret_cast<std::uint8_t*>(&resp.json_control[0]), jlen)) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "AFP IPC read control body failed"));
  }
  if (!read_all(fd, hdr, 4)) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "AFP IPC read binary length failed"));
  }
  std::uint32_t blen = read_be32(hdr);
  if (blen > kMaxBinaryBytes) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "AFP IPC response binary too large"));
  }
  resp.binary_data.resize(blen);
  if (blen > 0 && !read_all(fd, resp.binary_data.data(), blen)) {
    ::close(fd);
    return Result<Frame>::failure(
        Error::make(ErrorCode::ProtocolError, "AFP IPC read binary body failed"));
  }
  ::close(fd);
  return Result<Frame>::success(std::move(resp));
#else
  (void)socket_path;
  (void)request;
  return Result<Frame>::failure(
      Error::make(ErrorCode::HelperUnavailable,
                  "AFP Unix domain socket helper runtime is unavailable on non-Unix hosts"));
#endif
}

}  // namespace cratebridge::afp_ipc
