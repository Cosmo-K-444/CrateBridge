/* Minimal zero-dependency cold-boot helper loaded by MPC's Lua Device Script VM
 * via package.loadlib(). Lives solely on writable /storage/MPC Documents/Devices/.
 * Never modifies read-only / (dm-verity) or /etc (overlay).
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static const char *kBootMarker = "/tmp/cratebridge-boot-restarted";
static const char *kLauncherPathFile = "/data/cratebridge-launcher.path";
static const char *kReadOnlyFlagFile = "/data/cratebridge-places.readonly";

static int environ_has_vfs_flag(void) {
  int fd = open("/proc/self/environ", O_RDONLY);
  if (fd < 0) return 0;
  char buf[8192];
  ssize_t total = 0;
  while (total < (ssize_t)(sizeof(buf) - 1)) {
    ssize_t n = read(fd, buf + total, sizeof(buf) - 1 - (size_t)total);
    if (n <= 0) break;
    total += n;
  }
  close(fd);
  buf[total] = '\0';

  const char *needle = "CRATEBRIDGE_DBUS_DRIVE=1";
  size_t nlen = strlen(needle);
  ssize_t i = 0;
  while (i < total) {
    size_t len = strlen(buf + i);
    if (len == nlen && memcmp(buf + i, needle, nlen) == 0) {
      return 1;
    }
    i += (ssize_t)len + 1;
  }
  return 0;
}

static int daemon_unit_present(void) {
  struct stat st;
  return stat("/run/systemd/system/cratebridge-daemon.service", &st) == 0;
}

static int read_trimmed_line(const char *path, char *out, size_t cap) {
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  if (!fgets(out, (int)cap, f)) {
    fclose(f);
    return 0;
  }
  fclose(f);
  size_t len = strlen(out);
  while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' ||
                     out[len - 1] == ' ' || out[len - 1] == '\t')) {
    out[--len] = '\0';
  }
  return len > 0;
}

/* Lua CFunction ABI: takes lua_State*, returns number of pushed Lua results (0). */
int cb_restore_check(void *lua_state) {
  (void)lua_state;

  if (environ_has_vfs_flag() && daemon_unit_present()) {
    return 0;
  }

  /* Atomically guard once-per-boot so MPC can never enter a restart loop. */
  int mfd = open(kBootMarker, O_WRONLY | O_CREAT | O_EXCL, 0644);
  if (mfd < 0) {
    return 0;
  }
  close(mfd);

  char launcher_dir[512];
  if (!read_trimmed_line(kLauncherPathFile, launcher_dir, sizeof(launcher_dir))) {
    return 0;
  }

  char install_sh[640];
  snprintf(install_sh, sizeof(install_sh), "%s/startup-addin/install-addin.sh", launcher_dir);
  struct stat st;
  if (stat(install_sh, &st) != 0) {
    return 0;
  }

  int read_only = (stat(kReadOnlyFlagFile, &st) == 0) ? 1 : 0;

  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "sh '%s' --install %s --no-device-script >/dev/null 2>&1 && sleep 1 && "
             "(systemctl restart acvs >/dev/null 2>&1 || systemctl restart inmusic-mpc >/dev/null 2>&1)",
             install_sh, read_only ? "--read-only" : "");
    execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
    _exit(127);
  }
  return 0;
}
