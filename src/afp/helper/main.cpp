/*
 * cratebridge-afp-helper — Separate GPL-2.0 executable for CrateBridge AFP.
 * Uses Netatalk/netatalk-client (commit 4fbd66b4bd8424ff52e1928f5297e9d9ae3c6e35)
 * via the libafpsl C API (<netatalk-client/afpsl.h>).
 *
 * Talks to GPL-3.0 CrateBridge strictly over a Unix domain socket:
 *   [4-byte BE JSON control len][JSON control][4-byte BE binary len][raw binary]
 *
 * Allowed ops: connect, disconnect, list, stat, read_range, write_save (with overwrite).
 * Explicitly NOT exposed: rename, move, unlink, rmdir (D14).
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(__unix__) && defined(CRATEBRIDGE_HAVE_LIBAFPSL)
#include <fcntl.h>
#include <netatalk-client/afpsl.h>
#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

using json = nlohmann::json;

static afpc_server_t g_server = nullptr;
static afpc_volume_t g_volume = nullptr;
static struct afpc_url g_url{};

static bool write_all(int fd, const void* buf, std::size_t n) {
  const auto* p = static_cast<const std::uint8_t*>(buf);
  std::size_t off = 0;
  while (off < n) {
    ssize_t w = ::send(fd, p + off, n - off, 0);
    if (w <= 0) return false;
    off += static_cast<std::size_t>(w);
  }
  return true;
}

static bool read_all(int fd, void* buf, std::size_t n) {
  auto* p = static_cast<std::uint8_t*>(buf);
  std::size_t off = 0;
  while (off < n) {
    ssize_t r = ::recv(fd, p + off, n - off, 0);
    if (r <= 0) return false;
    off += static_cast<std::size_t>(r);
  }
  return true;
}

static void send_frame(int fd, const json& ctrl, const std::vector<std::uint8_t>& bin) {
  std::string js = ctrl.dump();
  auto jlen = static_cast<std::uint32_t>(js.size());
  auto blen = static_cast<std::uint32_t>(bin.size());
  std::uint8_t hdr[4] = {
      static_cast<std::uint8_t>((jlen >> 24) & 0xFF),
      static_cast<std::uint8_t>((jlen >> 16) & 0xFF),
      static_cast<std::uint8_t>((jlen >> 8) & 0xFF),
      static_cast<std::uint8_t>(jlen & 0xFF),
  };
  write_all(fd, hdr, 4);
  if (jlen) write_all(fd, js.data(), jlen);
  hdr[0] = static_cast<std::uint8_t>((blen >> 24) & 0xFF);
  hdr[1] = static_cast<std::uint8_t>((blen >> 16) & 0xFF);
  hdr[2] = static_cast<std::uint8_t>((blen >> 8) & 0xFF);
  hdr[3] = static_cast<std::uint8_t>(blen & 0xFF);
  write_all(fd, hdr, 4);
  if (blen) write_all(fd, bin.data(), blen);
}

static std::uint32_t be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

int main(int argc, char** argv) {
  const char* sock_path = (argc > 1) ? argv[1] : "/tmp/cratebridge-afp-helper.sock";
  ::unlink(sock_path);

  int srv = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (srv < 0) return 1;
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
  if (::bind(srv, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0 ||
      ::listen(srv, 4) < 0) {
    ::close(srv);
    return 1;
  }

  for (;;) {
    int cli = ::accept(srv, nullptr, nullptr);
    if (cli < 0) break;
    std::uint8_t hdr[4];
    if (!read_all(cli, hdr, 4)) { ::close(cli); continue; }
    std::uint32_t jlen = be32(hdr);
    std::string jstr(jlen, '\0');
    if (jlen && !read_all(cli, &jstr[0], jlen)) { ::close(cli); continue; }
    if (!read_all(cli, hdr, 4)) { ::close(cli); continue; }
    std::uint32_t blen = be32(hdr);
    std::vector<std::uint8_t> bin(blen);
    if (blen && !read_all(cli, bin.data(), blen)) { ::close(cli); continue; }

    json req = json::parse(jstr, nullptr, false);
    if (req.is_discarded()) {
      send_frame(cli, {{"ok", false}, {"code", "protocol_error"}, {"error", "invalid JSON"}}, {});
      ::close(cli);
      continue;
    }

    std::string op = req.value("op", std::string{});
    if (op == "connect") {
      std::memset(&g_url, 0, sizeof(g_url));
      std::string host = req.value("host", std::string{});
      std::string vol = req.value("volume", std::string{});
      std::string user = req.value("username", std::string{});
      std::string pass = req.value("password", std::string{});
      std::strncpy(g_url.servername, host.c_str(), sizeof(g_url.servername) - 1);
      std::strncpy(g_url.volumename, vol.c_str(), sizeof(g_url.volumename) - 1);
      std::strncpy(g_url.username, user.c_str(), sizeof(g_url.username) - 1);
      std::strncpy(g_url.password, pass.c_str(), sizeof(g_url.password) - 1);
      g_url.port = req.value("port", 548);
      char loginmsg[1024]{};
      unsigned int uams = req.value("guest", false) ? afp_sl_uam_by_name("No User Authent")
                                                    : afp_sl_default_uams();
      int rc = afp_sl_connect(&g_url, uams, &g_server, loginmsg);
      if (rc != 0) {
        send_frame(cli, {{"ok", false}, {"code", "auth_failed"}, {"error", std::strerror(rc)}}, {});
      } else {
        enum afp_sl_attach_status st = AFP_SL_ATTACH_STATUS_NONE;
        rc = afp_sl_attach(g_server, &g_url, 0, &g_volume, &st);
        if (rc != 0) {
          send_frame(cli, {{"ok", false}, {"code", "not_found"}, {"error", "afp_sl_attach failed"}}, {});
        } else {
          send_frame(cli, {{"ok", true}}, {});
        }
      }
    } else if (op == "disconnect") {
      if (g_volume) afp_sl_detach(&g_volume, &g_url);
      if (g_server) afp_sl_disconnect(&g_server);
      send_frame(cli, {{"ok", true}}, {});
    } else if (op == "list" && g_volume) {
      std::string path = "/" + req.value("path", std::string{});
      unsigned int numfiles = 0;
      struct afpc_file_info* fpb = nullptr;
      int eod = 0;
      int rc = afp_sl_readdir(&g_volume, path.c_str(), &g_url,
                              req.value("offset", 0), req.value("limit", 500),
                              &numfiles, &fpb, &eod);
      if (rc != 0) {
        send_frame(cli, {{"ok", false}, {"code", "io_error"}, {"error", "afp_sl_readdir failed"}}, {});
      } else {
        json entries = json::array();
        for (unsigned int i = 0; i < numfiles && fpb; ++i) {
          std::string name = fpb[i].name;
          std::string rel = req.value("path", std::string{});
          std::string id = rel.empty() ? name : (rel + "/" + name);
          entries.push_back({
              {"id", id},
              {"name", name},
              {"is_dir", (fpb[i].unixprivs.permissions & S_IFDIR) != 0},
              {"size", fpb[i].size},
              {"mtime", fpb[i].modification_date},
          });
        }
        send_frame(cli, {{"ok", true}, {"entries", entries}, {"has_more", eod == 0}}, {});
        std::free(fpb);
      }
    } else if (op == "stat" && g_volume) {
      std::string path = "/" + req.value("path", std::string{});
      struct stat st{};
      int rc = afp_sl_stat(&g_volume, path.c_str(), &g_url, &st);
      if (rc != 0) {
        send_frame(cli, {{"ok", false}, {"code", "not_found"}, {"error", "afp_sl_stat failed"}}, {});
      } else {
        send_frame(cli, {{"ok", true},
                         {"is_dir", S_ISDIR(st.st_mode)},
                         {"size", static_cast<std::uint64_t>(st.st_size)},
                         {"mtime", static_cast<std::int64_t>(st.st_mtime)}}, {});
      }
    } else if (op == "read_range" && g_volume) {
      std::string path = "/" + req.value("path", std::string{});
      unsigned int fid = 0;
      if (afp_sl_open(&g_volume, path.c_str(), &g_url, &fid, O_RDONLY) != 0) {
        send_frame(cli, {{"ok", false}, {"code", "not_found"}, {"error", "afp_sl_open failed"}}, {});
      } else {
        unsigned int len = req.value("length", 65536u);
        if (len > 8u * 1024u * 1024u) len = 8u * 1024u * 1024u;
        std::vector<std::uint8_t> data(len);
        unsigned int got = 0;
        unsigned int eof = 0;
        int rc = afp_sl_read(&g_volume, fid, 0, req.value("offset", 0ull), len, &got,
                             &eof, reinterpret_cast<char*>(data.data()));
        afp_sl_close(&g_volume, fid);
        if (rc != 0) {
          send_frame(cli, {{"ok", false}, {"code", "io_error"}, {"error", "afp_sl_read failed"}}, {});
        } else {
          data.resize(got);
          send_frame(cli, {{"ok", true}}, data);
        }
      }
    } else if (op == "write_save" && g_volume) {
      std::string path = "/" + req.value("path", std::string{});
      bool overwrite = req.value("overwrite", false);
      struct stat st{};
      bool exists = (afp_sl_stat(&g_volume, path.c_str(), &g_url, &st) == 0);
      if (exists && !overwrite) {
        send_frame(cli, {{"ok", false}, {"code", "already_exists"}, {"error", "file exists"}}, {});
      } else {
        if (!exists) afp_sl_creat(&g_volume, path.c_str(), &g_url, 0644);
        unsigned int fid = 0;
        if (afp_sl_open(&g_volume, path.c_str(), &g_url, &fid, O_WRONLY) != 0) {
          send_frame(cli, {{"ok", false}, {"code", "permission_denied"}, {"error", "afp_sl_open write failed"}}, {});
        } else {
          if (exists && overwrite) afp_sl_truncate(&g_volume, path.c_str(), &g_url, 0);
          unsigned int written = 0;
          int rc = afp_sl_write(&g_volume, fid, 0, 0, static_cast<unsigned int>(bin.size()),
                                &written, reinterpret_cast<const char*>(bin.data()));
          afp_sl_close(&g_volume, fid);
          if (rc != 0) {
            send_frame(cli, {{"ok", false}, {"code", "io_error"}, {"error", "afp_sl_write failed"}}, {});
          } else {
            send_frame(cli, {{"ok", true}, {"written", written}}, {});
          }
        }
      }
    } else {
      // Rename, move, and delete are intentionally refused (D14).
      send_frame(cli, {{"ok", false}, {"code", "unsupported"}, {"error", "unsupported op"}}, {});
    }
    ::close(cli);
  }

  afp_sl_exit();
  ::close(srv);
  ::unlink(sock_path);
  return 0;
}
#else
int main() {
  std::fprintf(stderr,
               "cratebridge-afp-helper requires Linux/POSIX and libafpsl "
               "(Netatalk/netatalk-client, Meson GPL-2.0).\n");
  return 2;
}
#endif
