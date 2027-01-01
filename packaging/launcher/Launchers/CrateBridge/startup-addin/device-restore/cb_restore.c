/* Minimal zero-dependency cold-boot helper loaded by MPC's Lua Device Script VM
 * via package.loadlib(). Lives solely on writable /storage/MPC Documents/Devices/.
 * Never modifies read-only / (dm-verity) or /etc (overlay).
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *kLogPath = "/tmp/cb-restore.log";
static const char *kBootMarker = "/tmp/cratebridge-boot-restarted";
static const char *kLauncherPathFile = "/data/cratebridge-launcher.path";
static const char *kReadOnlyFlagFile = "/data/cratebridge-places.readonly";
static const char *kDaemonUnitPath = "/run/systemd/system/cratebridge-daemon.service";

static void log_trace(const char *fmt, ...) {
  int fd = open(kLogPath, O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd < 0) return;

  time_t now = time(NULL);
  struct tm tmv;
  char ts[32];
  if (localtime_r(&now, &tmv) != NULL) {
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
  } else {
    snprintf(ts, sizeof(ts), "0000-00-00 00:00:00");
  }

  char msg[768];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  char line[896];
  int len = snprintf(line, sizeof(line), "[%s] pid=%ld %s\n",
                     ts, (long)getpid(), msg);
  if (len > 0) {
    size_t to_write = (size_t)len < sizeof(line) ? (size_t)len : sizeof(line) - 1;
    ssize_t wr = write(fd, line, to_write);
    (void)wr;
  }
  close(fd);
}

static int file_exists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0;
}

static int run_argv_rc(char *const argv[]) {
  pid_t pid = fork();
  if (pid < 0) return -errno;
  if (pid == 0) {
    unsetenv("LD_PRELOAD");
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, STDIN_FILENO);
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO) close(devnull);
    }
    execvp(argv[0], argv);
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return -errno;
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return -1;
}

static int is_mpc_process(char *exe_out, size_t cap) {
  if (cap > 0) exe_out[0] = '\0';
  ssize_t n = readlink("/proc/self/exe", exe_out, cap - 1);
  if (n > 0) {
    exe_out[n] = '\0';
    size_t len = (size_t)n;
    if (len == 3 && strcmp(exe_out, "MPC") == 0) return 1;
    if (len >= 4 && strcmp(exe_out + len - 4, "/MPC") == 0) return 1;
    return 0;
  }
  /* Fallback to /proc/self/comm if readlink failed. */
  FILE *f = fopen("/proc/self/comm", "r");
  if (!f) return 0;
  char comm[64];
  int match = 0;
  if (fgets(comm, (int)sizeof(comm), f) != NULL) {
    size_t len = strlen(comm);
    while (len > 0 && (comm[len - 1] == '\n' || comm[len - 1] == '\r')) {
      comm[--len] = '\0';
    }
    if (strcmp(comm, "MPC") == 0) {
      match = 1;
      snprintf(exe_out, cap, "comm:%s", comm);
    }
  }
  fclose(f);
  return match;
}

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

static int unit_file_present(const char *unit_name) {
  static const char *kDirs[] = {
      "/run/systemd/system",
      "/etc/systemd/system",
      "/lib/systemd/system",
      "/usr/lib/systemd/system",
      NULL,
  };
  char path[256];
  for (int i = 0; kDirs[i] != NULL; ++i) {
    snprintf(path, sizeof(path), "%s/%s.service", kDirs[i], unit_name);
    if (file_exists(path)) return 1;
  }
  return 0;
}

static const char *detect_mpc_unit(void) {
  char *acvs_status[] = {"systemctl", "status", "acvs", NULL};
  if (unit_file_present("acvs") && run_argv_rc(acvs_status) == 0) {
    return "acvs";
  }
  if (unit_file_present("acvs")) {
    return "acvs";
  }
  if (unit_file_present("inmusic-mpc")) {
    return "inmusic-mpc";
  }
  return "acvs";
}

static int daemon_unit_present(void) {
  return file_exists(kDaemonUnitPath);
}

static int daemon_is_active_rc(void) {
  char *argv[] = {"systemctl", "is-active", "--quiet",
                  "cratebridge-daemon.service", NULL};
  return run_argv_rc(argv);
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
__attribute__((visibility("default")))
int cb_restore_check(void *lua_state) {
  (void)lua_state;

  int env_vfs = environ_has_vfs_flag();
  int unit_exists = daemon_unit_present();
  int marker_exists = file_exists(kBootMarker);

  /* Fast non-blocking path if this boot already attempted restore. */
  if (marker_exists) {
    log_trace("enter cb_restore_check: marker_exists=1 env_vfs=%d unit_exists=%d (fast return)",
              env_vfs, unit_exists);
    return 0;
  }

  int active_rc = unit_exists ? daemon_is_active_rc() : -1;
  log_trace("enter cb_restore_check: marker_exists=0 env_vfs=%d unit_exists=%d daemon_active_rc=%d",
            env_vfs, unit_exists, active_rc);

  if (env_vfs && unit_exists && active_rc == 0) {
    log_trace("early return: already attached and daemon active");
    return 0;
  }

  /* Atomically guard once-per-boot so MPC can never enter a restart loop. */
  int mfd = open(kBootMarker, O_WRONLY | O_CREAT | O_EXCL, 0644);
  if (mfd < 0) {
    log_trace("early return: boot marker create failed errno=%d (%s)",
              errno, strerror(errno));
    return 0;
  }
  close(mfd);
  log_trace("created boot marker: %s", kBootMarker);

  int path_file_exists = file_exists(kLauncherPathFile);
  char launcher_dir[512];
  launcher_dir[0] = '\0';
  if (!path_file_exists ||
      !read_trimmed_line(kLauncherPathFile, launcher_dir, sizeof(launcher_dir))) {
    log_trace("early return: launcher path file exists=%d unreadable/empty (%s)",
              path_file_exists, kLauncherPathFile);
    return 0;
  }
  log_trace("resolved launcher_dir: %s", launcher_dir);

  char install_sh[640];
  snprintf(install_sh, sizeof(install_sh), "%s/startup-addin/install-addin.sh", launcher_dir);
  if (!file_exists(install_sh)) {
    log_trace("early return: install script missing (%s)", install_sh);
    return 0;
  }

  int read_only = file_exists(kReadOnlyFlagFile) ? 1 : 0;
  log_trace("forking detached restore: install_sh=%s read_only=%d", install_sh, read_only);

  pid_t pid = fork();
  if (pid < 0) {
    log_trace("fork failed errno=%d (%s)", errno, strerror(errno));
    return 0;
  }
  if (pid > 0) {
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    log_trace("spawned restore worker via child pid=%ld", (long)pid);
    return 0;
  }
  setsid();
  if (fork() != 0) _exit(0);
  {
    unsetenv("LD_PRELOAD");
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, STDIN_FILENO);
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO) close(devnull);
    }

    int inst_rc = 0;
    if (read_only) {
      char *argv[] = {"sh", install_sh, "--install", "--read-only", "--no-device-script", NULL};
      inst_rc = run_argv_rc(argv);
    } else {
      char *argv[] = {"sh", install_sh, "--install", "--no-device-script", NULL};
      inst_rc = run_argv_rc(argv);
    }
    log_trace("install-addin.sh (write units) rc=%d unit_exists_after=%d",
              inst_rc, daemon_unit_present());

    if (inst_rc != 0) {
      log_trace("child aborting restart because install-addin.sh failed");
      _exit(inst_rc);
    }

    char *reload_argv[] = {"systemctl", "daemon-reload", NULL};
    int reload_rc = run_argv_rc(reload_argv);
    log_trace("systemctl daemon-reload rc=%d", reload_rc);

    char *start_argv[] = {"systemctl", "start", "cratebridge-daemon.service", NULL};
    int start_rc = run_argv_rc(start_argv);
    log_trace("systemctl start cratebridge-daemon.service rc=%d active_rc=%d",
              start_rc, daemon_is_active_rc());

    sleep(1);
    const char *primary_unit = detect_mpc_unit();
    const char *fallback_unit =
        (strcmp(primary_unit, "acvs") == 0) ? "inmusic-mpc" : "acvs";
    log_trace("invoking detached systemctl restart %s", primary_unit);
    char *restart_primary[] = {"systemctl", "restart", (char *)primary_unit, NULL};
    int restart_rc = run_argv_rc(restart_primary);
    log_trace("systemctl restart %s rc=%d", primary_unit, restart_rc);
    if (restart_rc != 0) {
      log_trace("invoking fallback systemctl restart %s", fallback_unit);
      char *restart_fb[] = {"systemctl", "restart", (char *)fallback_unit, NULL};
      int fb_rc = run_argv_rc(restart_fb);
      log_trace("systemctl restart %s rc=%d", fallback_unit, fb_rc);
    }
    _exit(0);
  }
}

__attribute__((visibility("default")))
int addin_restore_check(void *lua_state) {
  return cb_restore_check(lua_state);
}

__attribute__((constructor))
static void cb_restore_ctor(void) {
  char exe[256];
  if (!is_mpc_process(exe, sizeof(exe))) {
    return;
  }
  log_trace("cb_restore_ctor: matched exe=%s, calling cb_restore_check", exe);
  cb_restore_check(NULL);
}
