/* CrateBridge pure-C, zero-dependency LD_PRELOAD display-swap shim for MPC OS 3.11.
 *
 * Clean-room GPL-3.0 design modeled after OpenMPC's display-swap architecture
 * (open-mpc/plugin-manager shim/src/dispswap.c, src/pmframe.h, src/pmtouch.h,
 * src/pmwheel.h, src/pmbuttons.h; open-mpc/mpc-vst-plugins docs/ADDINS.md).
 *
 * Features:
 *   - Separate runtime dir /run/cratebridge-page (never touches /run/openmpc-page).
 *   - Mutual exclusion: stays passive when /run/openmpc-page/open is fresh.
 *   - Hooks ioctl(DRM_IOCTL_MODE_ATOMIC) (plus __ioctl_time64 on 32-bit ILP32)
 *     to swap a single XR24 dumb buffer only while /run/cratebridge-page/open is
 *     fresh (DS_FRESH_S=3s timeout restores MPC FB and releases EVIOCGRAB).
 *   - Dirty-cell (64x16 px) rotation for 0/90/180/270 in a shim-side thread
 *     (never blocks MPC's render/atomic-commit thread in FUTEX_WAIT).
 *   - EVIOCGRAB slot-0 multitouch -> AF_UNIX SOCK_DGRAM input.sock, synthesizing
 *     release on close/timeout.
 *   - snd_rawmidi_{open,close,read} interception on Public & Private ports with
 *     per-handle running-status tracking, stripping Q-Link CC 16-19 & touch
 *     Note On 84-87 while always passing/synthesizing Note Offs.
 *   - Zero snd_pcm_* hooks (CrateBridge stays audio-silent while MPC runs).
 */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#if __has_include(<drm/drm.h>) && __has_include(<drm/drm_mode.h>)
#include <drm/drm.h>
#include <drm/drm_mode.h>
#define CB_DS_HAVE_DRM_UAPI 1
#else
#define CB_DS_HAVE_DRM_UAPI 0
#endif

#include "platform/dispswap_midi.h"
#include "platform/dispswap_proto.h"

#ifndef CB_FOURCC_XR24
#define CB_FOURCC_XR24 0x34325258u /* DRM_FORMAT_XRGB8888 */
#endif

#define CB_DS_MAX_MIDI_HANDLES 8

static const char *kFramePath = CB_DS_DIR "/" CB_DS_FRAME_FILE;
static const char *kSockPath  = CB_DS_DIR "/" CB_DS_SOCK_FILE;
static const char *kOpenPath  = CB_DS_DIR "/" CB_DS_OPEN_FILE;
static const char *kReadyPath = CB_DS_DIR "/" CB_DS_READY_FILE;
static const char *kOpenMpcOpenPath = CB_DS_OPENMPC_DIR "/" CB_DS_OPEN_FILE;

typedef int (*IoctlFn)(int, unsigned long, ...);
typedef int (*RawMidiOpenFn)(void **, void **, const char *, int);
typedef int (*RawMidiCloseFn)(void *);
typedef ssize_t (*RawMidiReadFn)(void *, void *, size_t);
typedef ssize_t (*RawMidiWriteFn)(void *, const void *, size_t);

static __thread int g_in_hook = 0;

static pthread_mutex_t g_state_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_is_mpc_cached = -1;
static volatile int g_running = 1;
static int g_worker_started = 0;
static pthread_t g_worker_thread;

/* DRM swap state (protected by g_state_mu). */
static int g_drm_fd = -1;
static uint32_t g_plane_id = 0;
static uint32_t g_fb_prop_id = 0;
static uint32_t g_orig_fb_id = 0;
static uint32_t g_phys_w = 0;
static uint32_t g_phys_h = 0;
static uint32_t g_rotation = 0;
static int g_rot_override = -1;
static int g_ready_written = 0;
static int g_overlay_active = 0;

static uint32_t g_swap_handle = 0;
static uint32_t g_swap_fb_id = 0;
static uint32_t g_swap_pitch = 0;
static uint64_t g_swap_size = 0;
static uint8_t *g_swap_map = NULL;

static int g_shm_fd = -1;
static size_t g_shm_size = 0;
static uint8_t *g_shm_ptr = NULL;
static uint32_t g_last_frame_seq = 0;
static uint32_t g_last_cell_seq[CB_DS_MAX_CELLS];

/* Cached property & plane-type lookups (avoid querying kernel every atomic commit). */
static uint32_t g_known_fb_prop_ids[8];
static size_t g_known_fb_prop_count = 0;
static uint32_t g_non_fb_prop_ids[64];
static size_t g_non_fb_prop_count = 0;
typedef struct PlaneTypeEntry {
  uint32_t obj_id;
  int type; /* 0 = PRIMARY, 1 = OVERLAY, 2 = CURSOR, -1 = unknown */
} PlaneTypeEntry;
static PlaneTypeEntry g_plane_types[16];
static size_t g_plane_type_count = 0;
static uint32_t g_last_skip_obj = 0;
static uint32_t g_last_skip_fb = 0;
static uint32_t g_last_other_obj = 0;
static uint32_t g_last_other_fb = 0;

/* Touch grab state (worker thread owned while active). */
static int g_touch_fd = -1;
static int g_touch_is_mt = 0;
static int g_touch_slot = 0;
static int g_touch_min_x = 0, g_touch_max_x = 4095;
static int g_touch_min_y = 0, g_touch_max_y = 4095;
static int g_touch_raw_x = 0, g_touch_raw_y = 0;
static int g_touch_pressed = 0;
static int g_send_sock = -1;
static pthread_mutex_t g_sock_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_debug_log_path[256];
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static size_t g_debug_log_bytes = 0u;
static time_t g_last_log_sec[2] = {0, 0};
static unsigned g_last_log_count[2] = {0u, 0u};
static time_t g_last_commit_log_sec = 0;

/* RawMIDI handle tracking (protected by g_midi_mu). */
typedef struct MidiHandleEntry {
  void *handle;
  uint8_t port_tag; /* 0 = public/default, 1 = private */
  int pending_release_qlinks;
  CbDsMidiState state;
  uint8_t pending_pass[256];
  size_t pending_len;
} MidiHandleEntry;

static pthread_mutex_t g_midi_mu = PTHREAD_MUTEX_INITIALIZER;
static MidiHandleEntry g_midi[CB_DS_MAX_MIDI_HANDLES];
static CbDsExitNotes g_exit_notes;

/* MPC Private output handle & stock Q-Link Bank LEDs (CC 90..93 = 0x5A..0x5D). */
static void *g_priv_out_handle = NULL;
static uint8_t g_priv_out_run_status = 0u;
static uint8_t g_priv_out_d[2] = {0u, 0u};
static size_t g_priv_out_dpos = 0u;
static int g_priv_out_in_sysex = 0;
static uint8_t g_stock_bank_leds[4] = {0x03u, 0x00u, 0x00u, 0x00u};
static uint32_t g_last_cb_bank_seq = 0u;
static int g_cb_leds_applied = 0;

static IoctlFn get_real_ioctl(void) {
  static IoctlFn fn = NULL;
  if (!fn) fn = (IoctlFn)dlsym(RTLD_NEXT, "ioctl");
  return fn;
}

static RawMidiOpenFn get_real_rm_open(void) {
  static RawMidiOpenFn fn = NULL;
  if (!fn) fn = (RawMidiOpenFn)dlsym(RTLD_NEXT, "snd_rawmidi_open");
  return fn;
}

static RawMidiCloseFn get_real_rm_close(void) {
  static RawMidiCloseFn fn = NULL;
  if (!fn) fn = (RawMidiCloseFn)dlsym(RTLD_NEXT, "snd_rawmidi_close");
  return fn;
}

static RawMidiReadFn get_real_rm_read(void) {
  static RawMidiReadFn fn = NULL;
  if (!fn) fn = (RawMidiReadFn)dlsym(RTLD_NEXT, "snd_rawmidi_read");
  return fn;
}

static RawMidiWriteFn get_real_rm_write(void) {
  static RawMidiWriteFn fn = NULL;
  if (!fn) fn = (RawMidiWriteFn)dlsym(RTLD_NEXT, "snd_rawmidi_write");
  return fn;
}

static int is_mpc_process(void) {
  if (g_is_mpc_cached >= 0) return g_is_mpc_cached;
  char exe[256];
  exe[0] = '\0';
  ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (n > 0) {
    exe[n] = '\0';
    size_t len = (size_t)n;
    if ((len == 3 && strcmp(exe, "MPC") == 0) ||
        (len >= 4 && strcmp(exe + len - 4, "/MPC") == 0)) {
      g_is_mpc_cached = 1;
      return 1;
    }
    g_is_mpc_cached = 0;
    return 0;
  }
  FILE *f = fopen("/proc/self/comm", "r");
  if (!f) {
    g_is_mpc_cached = 0;
    return 0;
  }
  char comm[64];
  int match = 0;
  if (fgets(comm, (int)sizeof(comm), f) != NULL) {
    size_t len = strlen(comm);
    while (len > 0 && (comm[len - 1] == '\n' || comm[len - 1] == '\r')) {
      comm[--len] = '\0';
    }
    if (strcmp(comm, "MPC") == 0) match = 1;
  }
  fclose(f);
  g_is_mpc_cached = match;
  return match;
}

static int is_file_fresh(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0) return 0;
  time_t now = time(NULL);
  long diff = (long)(now - st.st_mtime);
  return (diff <= CB_DS_FRESH_S && diff >= -5);
}

static int overlay_should_be_active(void) {
  return is_file_fresh(kOpenPath) && !is_file_fresh(kOpenMpcOpenPath);
}

static void parse_env_config(void) {
  const char *rot = getenv("CRATEBRIDGE_DISPLAY_ROT");
  if (rot && rot[0] != '\0') {
    long v = strtol(rot, NULL, 10);
    if (v == 0 || v == 90 || v == 180 || v == 270) {
      g_rot_override = (int)v;
    }
  }
  cb_ds_parse_exit_notes(getenv("CRATEBRIDGE_EXIT_NOTES"), &g_exit_notes);
  const char *dlp = getenv("CRATEBRIDGE_DISPSWAP_LOG");
  if (dlp && dlp[0] != '\0') {
    strncpy(g_debug_log_path, dlp, sizeof(g_debug_log_path) - 1u);
    g_debug_log_path[sizeof(g_debug_log_path) - 1u] = '\0';
    struct stat st;
    if (stat(g_debug_log_path, &st) == 0 && st.st_size > 0) {
      g_debug_log_bytes = (size_t)st.st_size;
    }
  } else {
    g_debug_log_path[0] = '\0';
  }
}

static void ds_debug_log_event(const char *fmt, ...) {
  if (g_debug_log_path[0] == '\0') return;
  pthread_mutex_lock(&g_log_mu);
  if (g_debug_log_bytes >= 524288u) {
    pthread_mutex_unlock(&g_log_mu);
    return;
  }
  int fd = open(g_debug_log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  if (fd >= 0) {
    char line[320];
    int pos = snprintf(line, sizeof(line), "t=%ld ev=", (long)time(NULL));
    if (pos > 0 && (size_t)pos + 2u < sizeof(line)) {
      va_list ap;
      va_start(ap, fmt);
      int n = vsnprintf(line + pos, sizeof(line) - (size_t)pos - 1u, fmt, ap);
      va_end(ap);
      if (n > 0) {
        size_t avail = sizeof(line) - (size_t)pos - 1u;
        pos += ((size_t)n < avail) ? n : (int)avail;
      }
      line[pos++] = '\n';
      ssize_t wr = write(fd, line, (size_t)pos);
      if (wr > 0) g_debug_log_bytes += (size_t)wr;
    }
    close(fd);
  }
  pthread_mutex_unlock(&g_log_mu);
}

static int64_t ds_mono_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static int ds_stall_log_allowed(void) {
  return (strncmp(g_debug_log_path, "/tmp/", 5) == 0 ||
          strncmp(g_debug_log_path, "/run/", 5) == 0);
}

static long file_mtime_diff_s(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0) return -999999L;
  return (long)(time(NULL) - st.st_mtime);
}

static void ds_debug_log_midi(uint8_t port_tag, int active,
                              const uint8_t *raw, size_t raw_len,
                              size_t pass_len, size_t fwd_len,
                              size_t stripped_bytes) {
  if (g_debug_log_path[0] == '\0') return;
  size_t tidx = (port_tag == 1u) ? 1u : 0u;
  time_t now = time(NULL);
  pthread_mutex_lock(&g_log_mu);
  /* Cap log at 512 KB and allow bursts up to 40 lines/sec per port. */
  if (g_debug_log_bytes >= 524288u) {
    pthread_mutex_unlock(&g_log_mu);
    return;
  }
  if (now != g_last_log_sec[tidx]) {
    g_last_log_sec[tidx] = now;
    g_last_log_count[tidx] = 0u;
  }
  if (g_last_log_count[tidx] >= 40u) {
    pthread_mutex_unlock(&g_log_mu);
    return;
  }
  ++g_last_log_count[tidx];
  int fd = open(g_debug_log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  if (fd >= 0) {
    char line[256];
    int pos = snprintf(line, sizeof(line),
                       "t=%ld port=%u active=%d rx=%zu pass=%zu fwd=%zu strip=%zu bytes=",
                       (long)now, (unsigned)port_tag, active, raw_len, pass_len, fwd_len,
                       stripped_bytes);
    size_t show = (raw_len < 12u) ? raw_len : 12u;
    for (size_t i = 0u; i < show && pos > 0 && (size_t)pos + 4u < sizeof(line); ++i) {
      pos += snprintf(line + pos, sizeof(line) - (size_t)pos, "%02X ", raw[i]);
    }
    if (pos > 0 && (size_t)pos + 1u < sizeof(line)) {
      line[pos++] = '\n';
      ssize_t wr = write(fd, line, (size_t)pos);
      if (wr > 0) g_debug_log_bytes += (size_t)wr;
    }
    close(fd);
  }
  pthread_mutex_unlock(&g_log_mu);
}

static int is_matching_mpc_midi_name(const char *name, uint8_t *out_tag) {
  if (!name || name[0] == '\0') return 0;
  /* Tighten matching to MPC controller names or ALSA hw:<card>,0,<subdev> so
   * unrelated USB MIDI devices containing "Public"/"Private" are ignored. */
  int is_mpc = (strstr(name, "MPC") != NULL);
  int is_hw0 = (strncmp(name, "hw:", 3) == 0 && strstr(name, ",0,") != NULL);
  if (!is_mpc && !is_hw0) return 0;
  if (strstr(name, "Private") != NULL || strstr(name, ",0,1") != NULL) {
    if (out_tag) *out_tag = 1u;
    return 1;
  }
  if (out_tag) *out_tag = 0u;
  return 1;
}

static void send_input_packet(const CbDsInputPacket *pkt) {
  pthread_mutex_lock(&g_sock_mu);
  if (g_send_sock < 0) {
    g_send_sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  }
  int sfd = g_send_sock;
  pthread_mutex_unlock(&g_sock_mu);
  if (sfd < 0) return;
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  strncpy(addr.sun_path, kSockPath, sizeof(addr.sun_path) - 1);
  (void)sendto(sfd, pkt, sizeof(*pkt), MSG_DONTWAIT,
               (const struct sockaddr *)&addr, sizeof(addr));
}

static void send_touch_packet(uint32_t lx, uint32_t ly, int pressed) {
  CbDsInputPacket pkt;
  memset(&pkt, 0, sizeof(pkt));
  pkt.magic = CB_DS_MAGIC;
  pkt.kind = CB_DS_MSG_TOUCH;
  pkt.a = lx;
  pkt.b = ly;
  pkt.c = pressed ? 1u : 0u;
  send_input_packet(&pkt);
}

static void send_midi_packet(uint8_t port_tag, const uint8_t *bytes, size_t len) {
  size_t off = 0u;
  while (off < len) {
    size_t chunk = len - off;
    if (chunk > 64u) chunk = 64u;
    CbDsInputPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.magic = CB_DS_MAGIC;
    pkt.kind = CB_DS_MSG_MIDI;
    pkt.a = (uint32_t)chunk;
    pkt.b = (uint32_t)port_tag;
    memcpy(pkt.data, bytes + off, chunk);
    send_input_packet(&pkt);
    off += chunk;
  }
}

static void send_exit_request(void) {
  CbDsInputPacket pkt;
  memset(&pkt, 0, sizeof(pkt));
  pkt.magic = CB_DS_MAGIC;
  pkt.kind = CB_DS_MSG_EXIT_REQUEST;
  pkt.a = 1u;
  send_input_packet(&pkt);
}

static void write_shim_ready(uint32_t phys_w, uint32_t phys_h, uint32_t rot) {
  mkdir(CB_DS_DIR, 0755);
  char tmp_path[128];
  snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", kReadyPath, (long)getpid());
  int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) return;
  char buf[160];
  int len = snprintf(buf, sizeof(buf),
                     "abi=%u\npid=%ld\nw=%u\nh=%u\nrot=%u\n",
                     CB_DS_ABI_VERSION, (long)getpid(), phys_w, phys_h, rot);
  if (len > 0) {
    ssize_t wr = write(fd, buf, (size_t)len);
    (void)wr;
  }
  close(fd);
  if (rename(tmp_path, kReadyPath) != 0) {
    unlink(tmp_path);
  }
}

/* ---------- Touch grab (slot 0 multitouch -> input.sock) ---------- */

static int test_bit_ul(int bit, const unsigned long *bits) {
  const size_t w = sizeof(unsigned long) * 8u;
  return (bits[bit / w] & (1UL << (bit % w))) != 0;
}

static void open_grab_touch(void) {
  if (g_touch_fd >= 0) return;
  IoctlFn ri = get_real_ioctl();
  if (!ri) return;
  int best_score = -1;
  int best_fd = -1;
  int best_mt = 0;
  int best_min_x = 0, best_max_x = 4095, best_min_y = 0, best_max_y = 4095;
  for (int idx = 0; idx < 32; ++idx) {
    char path[64];
    snprintf(path, sizeof(path), "/dev/input/event%d", idx);
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;

    char name[256];
    memset(name, 0, sizeof(name));
    (void)ri(fd, EVIOCGNAME(sizeof(name) - 1u), name);
    int skip_name = 0;
    for (size_t i = 0u; name[i] != '\0'; ++i) {
      char c = name[i];
      if (c >= 'A' && c <= 'Z') name[i] = (char)(c + ('a' - 'A'));
    }
    if (strstr(name, "mouse") != NULL || strstr(name, "virtual") != NULL) {
      skip_name = 1;
    }
    if (skip_name) {
      close(fd);
      continue;
    }

    unsigned long ev_bits[(EV_MAX / (sizeof(unsigned long) * 8u)) + 2u];
    unsigned long abs_bits[(ABS_MAX / (sizeof(unsigned long) * 8u)) + 2u];
    unsigned long key_bits[(KEY_MAX / (sizeof(unsigned long) * 8u)) + 2u];
    unsigned long prop_bits[(INPUT_PROP_MAX / (sizeof(unsigned long) * 8u)) + 2u];
    memset(ev_bits, 0, sizeof(ev_bits));
    memset(abs_bits, 0, sizeof(abs_bits));
    memset(key_bits, 0, sizeof(key_bits));
    memset(prop_bits, 0, sizeof(prop_bits));

    if (ri(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0 ||
        !test_bit_ul(EV_ABS, ev_bits) || !test_bit_ul(EV_KEY, ev_bits)) {
      close(fd);
      continue;
    }
    if (ri(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) < 0 ||
        ri(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) {
      close(fd);
      continue;
    }
    (void)ri(fd, EVIOCGPROP(sizeof(prop_bits)), prop_bits);

    int has_btn_touch = test_bit_ul(BTN_TOUCH, key_bits);
    int is_mt = test_bit_ul(ABS_MT_POSITION_X, abs_bits) &&
                test_bit_ul(ABS_MT_POSITION_Y, abs_bits);
    int is_st = test_bit_ul(ABS_X, abs_bits) && test_bit_ul(ABS_Y, abs_bits);
    if (!has_btn_touch || (!is_mt && !is_st)) {
      close(fd);
      continue;
    }
    int score = (is_mt ? 10 : 5) + (test_bit_ul(INPUT_PROP_DIRECT, prop_bits) ? 20 : 0);
    if (score <= best_score) {
      close(fd);
      continue;
    }

    struct input_absinfo ax, ay;
    memset(&ax, 0, sizeof(ax));
    memset(&ay, 0, sizeof(ay));
    if (is_mt) {
      ri(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax);
      ri(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
    } else {
      ri(fd, EVIOCGABS(ABS_X), &ax);
      ri(fd, EVIOCGABS(ABS_Y), &ay);
    }
    if (ri(fd, EVIOCGRAB, (unsigned long)1) != 0) {
      close(fd);
      continue;
    }
    if (best_fd >= 0) {
      (void)ri(best_fd, EVIOCGRAB, (unsigned long)0);
      close(best_fd);
    }
    best_score = score;
    best_fd = fd;
    best_mt = is_mt;
    best_min_x = ax.minimum;
    best_max_x = (ax.maximum > ax.minimum) ? ax.maximum : 4095;
    best_min_y = ay.minimum;
    best_max_y = (ay.maximum > ay.minimum) ? ay.maximum : 4095;
  }
  if (best_fd >= 0) {
    g_touch_fd = best_fd;
    g_touch_is_mt = best_mt;
    g_touch_slot = 0;
    g_touch_min_x = best_min_x;
    g_touch_max_x = best_max_x;
    g_touch_min_y = best_min_y;
    g_touch_max_y = best_max_y;
    g_touch_raw_x = g_touch_min_x;
    g_touch_raw_y = g_touch_min_y;
    g_touch_pressed = 0;
  }
}

static void release_grab_touch(void) {
  if (g_touch_fd < 0) return;
  if (g_touch_pressed) {
    send_touch_packet(0u, 0u, 0);
  }
  IoctlFn ri = get_real_ioctl();
  if (ri) {
    (void)ri(g_touch_fd, EVIOCGRAB, (unsigned long)0);
  }
  close(g_touch_fd);
  g_touch_fd = -1;
  g_touch_pressed = 0;
  g_touch_slot = 0;
}

static void pump_touch_events(uint32_t phys_w, uint32_t phys_h, uint32_t rot) {
  if (g_touch_fd < 0 || phys_w == 0u || phys_h == 0u) return;
  uint32_t log_w = (rot == 90u || rot == 270u) ? phys_h : phys_w;
  uint32_t log_h = (rot == 90u || rot == 270u) ? phys_w : phys_h;
  struct input_event ev;
  int pending_sync = 0;
  while (read(g_touch_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
    if (ev.type == EV_ABS) {
      if (g_touch_is_mt) {
        if (ev.code == ABS_MT_SLOT) {
          g_touch_slot = ev.value;
        } else if (g_touch_slot == 0) {
          if (ev.code == ABS_MT_POSITION_X) { g_touch_raw_x = ev.value; pending_sync = 1; }
          else if (ev.code == ABS_MT_POSITION_Y) { g_touch_raw_y = ev.value; pending_sync = 1; }
          else if (ev.code == ABS_MT_TRACKING_ID) {
            g_touch_pressed = (ev.value >= 0) ? 1 : 0;
            pending_sync = 1;
          }
        }
      } else {
        if (ev.code == ABS_X) { g_touch_raw_x = ev.value; pending_sync = 1; }
        else if (ev.code == ABS_Y) { g_touch_raw_y = ev.value; pending_sync = 1; }
      }
    } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
      g_touch_pressed = (ev.value != 0) ? 1 : 0;
      pending_sync = 1;
    } else if (ev.type == EV_SYN && ev.code == SYN_REPORT && pending_sync) {
      long sx = (long)(g_touch_max_x - g_touch_min_x);
      long sy = (long)(g_touch_max_y - g_touch_min_y);
      if (sx < 1) sx = 1;
      if (sy < 1) sy = 1;
      double nx = (double)(g_touch_raw_x - g_touch_min_x) / (double)sx;
      double ny = (double)(g_touch_raw_y - g_touch_min_y) / (double)sy;
      if (nx < 0.0) nx = 0.0;
      if (nx > 1.0) nx = 1.0;
      if (ny < 0.0) ny = 0.0;
      if (ny > 1.0) ny = 1.0;
      uint32_t px = (uint32_t)(nx * (double)(phys_w - 1u) + 0.5);
      uint32_t py = (uint32_t)(ny * (double)(phys_h - 1u) + 0.5);
      uint32_t lx = 0u, ly = 0u;
      cb_ds_physical_to_logical(px, py, log_w, log_h, rot, &lx, &ly);
      send_touch_packet(lx, ly, g_touch_pressed);
      pending_sync = 0;
    }
  }
}

/* ---------- DRM swap buffer + dirty-cell rotation ---------- */

static void mark_all_midi_release_qlinks(void) {
  pthread_mutex_lock(&g_midi_mu);
  for (int i = 0; i < CB_DS_MAX_MIDI_HANDLES; ++i) {
    if (g_midi[i].handle && g_midi[i].state.qlink_held_mask != 0u) {
      g_midi[i].pending_release_qlinks = 1;
    }
  }
  pthread_mutex_unlock(&g_midi_mu);
}

#if CB_DS_HAVE_DRM_UAPI
static int prop_id_is_fb_id(int fd, uint32_t prop_id) {
  for (size_t i = 0u; i < g_known_fb_prop_count; ++i) {
    if (g_known_fb_prop_ids[i] == prop_id) return 1;
  }
  for (size_t i = 0u; i < g_non_fb_prop_count; ++i) {
    if (g_non_fb_prop_ids[i] == prop_id) return 0;
  }
  IoctlFn ri = get_real_ioctl();
  if (!ri) return 0;
  struct drm_mode_get_property prop;
  memset(&prop, 0, sizeof(prop));
  prop.prop_id = prop_id;
  if (ri(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) != 0) return 0;
  if (strcmp(prop.name, "FB_ID") == 0) {
    if (g_known_fb_prop_count < 8u) {
      g_known_fb_prop_ids[g_known_fb_prop_count++] = prop_id;
    }
    return 1;
  }
  if (g_non_fb_prop_count < 64u) {
    g_non_fb_prop_ids[g_non_fb_prop_count++] = prop_id;
  }
  return 0;
}

static int lookup_plane_type(int fd, uint32_t obj_id) {
  for (size_t i = 0u; i < g_plane_type_count; ++i) {
    if (g_plane_types[i].obj_id == obj_id) return g_plane_types[i].type;
  }
  int detected = -1;
  IoctlFn ri = get_real_ioctl();
  if (ri) {
    struct drm_mode_obj_get_properties gp;
    memset(&gp, 0, sizeof(gp));
    gp.obj_id = obj_id;
    gp.obj_type = DRM_MODE_OBJECT_PLANE;
    if (ri(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &gp) == 0 && gp.count_props > 0u) {
      uint32_t prop_ids[64];
      uint64_t prop_vals[64];
      uint32_t n = (gp.count_props <= 64u) ? gp.count_props : 64u;
      gp.count_props = n;
      gp.props_ptr = (uint64_t)(uintptr_t)prop_ids;
      gp.prop_values_ptr = (uint64_t)(uintptr_t)prop_vals;
      if (ri(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &gp) == 0) {
        for (uint32_t k = 0u; k < gp.count_props && k < n; ++k) {
          struct drm_mode_get_property prop;
          memset(&prop, 0, sizeof(prop));
          prop.prop_id = prop_ids[k];
          if (ri(fd, DRM_IOCTL_MODE_GETPROPERTY, &prop) == 0 &&
              strcmp(prop.name, "type") == 0) {
            detected = (int)prop_vals[k];
            break;
          }
        }
      }
    }
  }
  if (g_plane_type_count < 16u) {
    g_plane_types[g_plane_type_count].obj_id = obj_id;
    g_plane_types[g_plane_type_count].type = detected;
    ++g_plane_type_count;
  }
  return detected;
}

static int is_primary_plane_candidate(int fd, uint32_t obj_id, uint32_t fb_w, uint32_t fb_h,
                                      int *out_type) {
  int ptype = lookup_plane_type(fd, obj_id);
  if (out_type) *out_type = ptype;
  return cb_ds_plane_is_candidate(ptype, fb_w, fb_h);
}

static int ensure_swap_buffer_locked(void) {
  if (g_swap_fb_id != 0u && g_swap_map != NULL) return 1;
  if (g_drm_fd < 0 || g_phys_w == 0u || g_phys_h == 0u) return 0;
  IoctlFn ri = get_real_ioctl();
  if (!ri) return 0;

  struct drm_mode_create_dumb creq;
  memset(&creq, 0, sizeof(creq));
  creq.width = g_phys_w;
  creq.height = g_phys_h;
  creq.bpp = 32u;
  if (ri(g_drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) != 0) return 0;

  uint32_t fb_id = 0u;
  struct drm_mode_fb_cmd2 fbreq;
  memset(&fbreq, 0, sizeof(fbreq));
  fbreq.width = g_phys_w;
  fbreq.height = g_phys_h;
  fbreq.pixel_format = CB_FOURCC_XR24;
  fbreq.handles[0] = creq.handle;
  fbreq.pitches[0] = creq.pitch;
  if (ri(g_drm_fd, DRM_IOCTL_MODE_ADDFB2, &fbreq) != 0) {
    struct drm_mode_destroy_dumb dreq;
    memset(&dreq, 0, sizeof(dreq));
    dreq.handle = creq.handle;
    (void)ri(g_drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    return 0;
  }
  fb_id = fbreq.fb_id;

  struct drm_mode_map_dumb mreq;
  memset(&mreq, 0, sizeof(mreq));
  mreq.handle = creq.handle;
  if (ri(g_drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) != 0) {
    (void)ri(g_drm_fd, DRM_IOCTL_MODE_RMFB, &fb_id);
    struct drm_mode_destroy_dumb dreq;
    memset(&dreq, 0, sizeof(dreq));
    dreq.handle = creq.handle;
    (void)ri(g_drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    return 0;
  }
  void *mapped = mmap(NULL, (size_t)creq.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                      g_drm_fd, (off_t)mreq.offset);
  if (mapped == MAP_FAILED) {
    (void)ri(g_drm_fd, DRM_IOCTL_MODE_RMFB, &fb_id);
    struct drm_mode_destroy_dumb dreq;
    memset(&dreq, 0, sizeof(dreq));
    dreq.handle = creq.handle;
    (void)ri(g_drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    return 0;
  }
  g_swap_handle = creq.handle;
  g_swap_fb_id = fb_id;
  g_swap_pitch = creq.pitch;
  g_swap_size = creq.size;
  g_swap_map = (uint8_t *)mapped;
  return 1;
}

static void destroy_swap_buffer_locked(void) {
  IoctlFn ri = get_real_ioctl();
  if (g_swap_map && g_swap_size > 0u) {
    munmap(g_swap_map, (size_t)g_swap_size);
    g_swap_map = NULL;
  }
  if (g_drm_fd >= 0 && ri) {
    if (g_swap_fb_id != 0u) {
      uint32_t id = g_swap_fb_id;
      (void)ri(g_drm_fd, DRM_IOCTL_MODE_RMFB, &id);
    }
    if (g_swap_handle != 0u) {
      struct drm_mode_destroy_dumb dreq;
      memset(&dreq, 0, sizeof(dreq));
      dreq.handle = g_swap_handle;
      (void)ri(g_drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    }
  }
  g_swap_fb_id = 0u;
  g_swap_handle = 0u;
  g_swap_pitch = 0u;
  g_swap_size = 0u;
}

static int commit_plane_fb_locked(uint32_t fb_id, const char *phase, int allow_block) {
  if (g_drm_fd < 0 || g_plane_id == 0u || g_fb_prop_id == 0u || fb_id == 0u) return -EINVAL;
  IoctlFn ri = get_real_ioctl();
  if (!ri) return -ENOSYS;
  uint32_t obj = g_plane_id;
  uint32_t cnt = 1u;
  uint32_t prop = g_fb_prop_id;
  uint64_t val = (uint64_t)fb_id;
  struct drm_mode_atomic req;
  memset(&req, 0, sizeof(req));
  req.flags = DRM_MODE_ATOMIC_NONBLOCK;
  req.count_objs = 1u;
  req.objs_ptr = (uint64_t)(uintptr_t)&obj;
  req.count_props_ptr = (uint64_t)(uintptr_t)&cnt;
  req.props_ptr = (uint64_t)(uintptr_t)&prop;
  req.prop_values_ptr = (uint64_t)(uintptr_t)&val;
  if (ri(g_drm_fd, DRM_IOCTL_MODE_ATOMIC, &req) != 0) {
    int e = errno;
    if (!allow_block) {
      return -e;
    }
    req.flags = 0u;
    if (ri(g_drm_fd, DRM_IOCTL_MODE_ATOMIC, &req) != 0) {
      e = errno;
      ds_debug_log_event("commit_err phase=%s plane=%u fb=%u errno=%d",
                         phase ? phase : "?", g_plane_id, fb_id, e);
      return -e;
    }
  }
  return 0;
}
#endif /* CB_DS_HAVE_DRM_UAPI */

static int ensure_shm_mapped_locked(void) {
  if (g_shm_ptr != NULL) return 1;
  int fd = open(kFramePath, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return 0;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size < (off_t)CB_DS_PIXEL_OFFSET) {
    close(fd);
    return 0;
  }
  void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
  if (m == MAP_FAILED) {
    close(fd);
    return 0;
  }
  const CbDsHeader *hdr = (const CbDsHeader *)m;
  if (hdr->magic != CB_DS_MAGIC || hdr->abi_version != CB_DS_ABI_VERSION) {
    munmap(m, (size_t)st.st_size);
    close(fd);
    return 0;
  }
  g_shm_fd = fd;
  g_shm_size = (size_t)st.st_size;
  g_shm_ptr = (uint8_t *)m;
  g_last_frame_seq = 0u;
  memset(g_last_cell_seq, 0xFF, sizeof(g_last_cell_seq));
  return 1;
}

static void unmap_shm_locked(void) {
  if (g_shm_ptr && g_shm_size > 0u) {
    munmap(g_shm_ptr, g_shm_size);
  }
  if (g_shm_fd >= 0) {
    close(g_shm_fd);
  }
  g_shm_ptr = NULL;
  g_shm_size = 0u;
  g_shm_fd = -1;
  g_last_frame_seq = 0u;
}

static int sync_dirty_cells_locked(void) {
#if CB_DS_HAVE_DRM_UAPI
  if (!g_shm_ptr || !g_swap_map) return 0;
  const CbDsHeader *hdr = (const CbDsHeader *)g_shm_ptr;
  if (hdr->magic != CB_DS_MAGIC || hdr->width == 0u || hdr->height == 0u) return 0;
  size_t need = (size_t)hdr->pixel_offset + (size_t)hdr->stride_px * (size_t)hdr->height * 4u;
  if (need > g_shm_size) return 0;

  uint32_t seq = cb_ds_atomic_load_u32(&hdr->frame_seq);
  if (seq == g_last_frame_seq && g_overlay_active) return 0;

  uint32_t cw = hdr->cell_w ? hdr->cell_w : CB_DS_CELL_W;
  uint32_t ch = hdr->cell_h ? hdr->cell_h : CB_DS_CELL_H;
  uint32_t cols = (hdr->grid_cols <= CB_DS_MAX_COLS) ? hdr->grid_cols : CB_DS_MAX_COLS;
  uint32_t rows = (hdr->grid_rows <= CB_DS_MAX_ROWS) ? hdr->grid_rows : CB_DS_MAX_ROWS;
  uint32_t rot = cb_ds_norm_rotation(g_rotation);
  const uint32_t *src_base = (const uint32_t *)(g_shm_ptr + hdr->pixel_offset);
  int copied_any = 0;

  for (uint32_t r = 0u; r < rows; ++r) {
    for (uint32_t c = 0u; c < cols; ++c) {
      uint32_t idx = r * cols + c;
      uint32_t cseq = cb_ds_atomic_load_u32(&hdr->cell_seq[idx]);
      if (cseq == g_last_cell_seq[idx]) continue;
      g_last_cell_seq[idx] = cseq;
      copied_any = 1;

      uint32_t x0 = c * cw;
      uint32_t y0 = r * ch;
      uint32_t x1 = x0 + cw;
      uint32_t y1 = y0 + ch;
      if (x1 > hdr->width) x1 = hdr->width;
      if (y1 > hdr->height) y1 = hdr->height;

      cb_ds_copy_cell_rotated(src_base, hdr->stride_px, hdr->width, hdr->height,
                              x0, y0, x1, y1, rot,
                              (uint32_t *)g_swap_map, g_swap_pitch / 4u,
                              g_phys_w, g_phys_h, (size_t)(g_swap_size / 4u));
    }
  }
  g_last_frame_seq = seq;
  return copied_any;
#else
  return 0;
#endif
}

static void apply_cb_bank_leds(const uint8_t vals[4]) {
  RawMidiWriteFn rw = get_real_rm_write();
  if (!rw) return;
  const uint8_t pkt[12] = {
      0xB0u, 90u, vals[0],
      0xB0u, 91u, vals[1],
      0xB0u, 92u, vals[2],
      0xB0u, 93u, vals[3],
  };
  pthread_mutex_lock(&g_midi_mu);
  if (g_priv_out_handle != NULL) {
    (void)rw(g_priv_out_handle, pkt, sizeof(pkt));
  }
  pthread_mutex_unlock(&g_midi_mu);
}

static void deactivate_overlay_locked(void) {
  int was_active = g_overlay_active;
  long open_diff = file_mtime_diff_s(kOpenPath);
  int openmpc = is_file_fresh(kOpenMpcOpenPath);
  ds_debug_log_event("deactivate was_active=%d open_diff=%ld openmpc=%d plane=%u orig_fb=%u swap_fb=%u",
                     was_active, open_diff, openmpc, g_plane_id, g_orig_fb_id, g_swap_fb_id);
  g_overlay_active = 0;
  release_grab_touch();
  mark_all_midi_release_qlinks();
  if (g_cb_leds_applied) {
    uint8_t restore_vals[4];
    pthread_mutex_lock(&g_midi_mu);
    memcpy(restore_vals, g_stock_bank_leds, 4);
    pthread_mutex_unlock(&g_midi_mu);
    apply_cb_bank_leds(restore_vals);
    g_cb_leds_applied = 0;
  }
#if CB_DS_HAVE_DRM_UAPI
  if (was_active && g_orig_fb_id != 0u) {
    (void)commit_plane_fb_locked(g_orig_fb_id, "restore", 1);
  }
  destroy_swap_buffer_locked();
#else
  (void)was_active;
#endif
  unmap_shm_locked();
}

static void *worker_main(void *arg) {
  (void)arg;
  g_in_hook = 1;
  while (__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) {
    int want = overlay_should_be_active();
    int64_t t0 = ds_mono_ms();
    pthread_mutex_lock(&g_state_mu);
    int64_t t_mu = ds_mono_ms() - t0;
    if (!want) {
      if (g_overlay_active) {
        deactivate_overlay_locked();
      }
      pthread_mutex_unlock(&g_state_mu);
      struct timespec ts = {0, 150000000L}; /* 150 ms idle check */
      nanosleep(&ts, NULL);
      continue;
    }

    int ready = ensure_shm_mapped_locked();
#if CB_DS_HAVE_DRM_UAPI
    if (ready) ready = ensure_swap_buffer_locked();
#endif
    if (!ready) {
      pthread_mutex_unlock(&g_state_mu);
      struct timespec ts = {0, 25000000L};
      nanosleep(&ts, NULL);
      continue;
    }

    int just_activated = !g_overlay_active;
    uint32_t phys_w = g_phys_w;
    uint32_t phys_h = g_phys_h;
    uint32_t rot = g_rotation;
    int64_t t_sync0 = ds_mono_ms();
    int dirty = sync_dirty_cells_locked();
    int64_t t_sync = ds_mono_ms() - t_sync0;
    int64_t t_commit = 0;
#if CB_DS_HAVE_DRM_UAPI
    if (just_activated || dirty) {
      g_overlay_active = 1;
      if (just_activated) {
        ds_debug_log_event("activate plane=%u swap_fb=%u orig_fb=%u phys=%ux%u rot=%u",
                           g_plane_id, g_swap_fb_id, g_orig_fb_id, phys_w, phys_h, rot);
      }
      int64_t t_c0 = ds_mono_ms();
      (void)commit_plane_fb_locked(g_swap_fb_id,
                                   just_activated ? "activate" : "update",
                                   just_activated ? 1 : 0);
      t_commit = ds_mono_ms() - t_c0;
    }
#else
    (void)dirty;
    g_overlay_active = 1;
#endif
    uint32_t cur_seq = g_last_frame_seq;
    uint32_t *futex_ptr = g_shm_ptr ? &((CbDsHeader *)g_shm_ptr)->frame_seq : NULL;
    uint32_t bank_led = g_shm_ptr ? cb_ds_atomic_load_u32(&((const CbDsHeader *)g_shm_ptr)->qlink_bank_led) : 0u;
    uint32_t bank_seq = g_shm_ptr ? cb_ds_atomic_load_u32(&((const CbDsHeader *)g_shm_ptr)->qlink_bank_seq) : 0u;
    pthread_mutex_unlock(&g_state_mu);

    if (just_activated || (bank_led != 0u && bank_seq != g_last_cb_bank_seq)) {
      g_last_cb_bank_seq = bank_seq;
      uint32_t b = (bank_led >= 1u && bank_led <= 3u) ? bank_led : 1u;
      uint8_t leds[4] = {
          (uint8_t)(b == 1u ? 0x03u : 0x00u),
          (uint8_t)(b == 2u ? 0x03u : 0x00u),
          (uint8_t)(b == 3u ? 0x03u : 0x00u),
          0x00u,
      };
      apply_cb_bank_leds(leds);
      g_cb_leds_applied = 1;
    }

    int64_t t_touch = 0;
    if (just_activated) {
      open_grab_touch();
    }
    if (g_touch_fd >= 0) {
      struct pollfd pfd;
      pfd.fd = g_touch_fd;
      pfd.events = POLLIN;
      pfd.revents = 0;
      if (poll(&pfd, 1, 16) > 0 && (pfd.revents & POLLIN)) {
        int64_t t_t0 = ds_mono_ms();
        pump_touch_events(phys_w, phys_h, rot);
        t_touch = ds_mono_ms() - t_t0;
      }
    } else if (futex_ptr) {
      struct timespec ft = {0, 25000000L}; /* 25 ms FUTEX_WAIT */
      (void)syscall(SYS_futex, futex_ptr, FUTEX_WAIT, cur_seq, &ft, NULL, 0);
    } else {
      struct timespec ts = {0, 16000000L};
      nanosleep(&ts, NULL);
    }
    if (ds_stall_log_allowed() &&
        (t_mu > 25 || t_sync > 25 || t_commit > 25 || t_touch > 25)) {
      ds_debug_log_event("stall_ms mu=%lld sync=%lld commit=%lld touch=%lld dirty=%d",
                         (long long)t_mu, (long long)t_sync,
                         (long long)t_commit, (long long)t_touch, dirty);
    }
  }

  pthread_mutex_lock(&g_state_mu);
  deactivate_overlay_locked();
  pthread_mutex_unlock(&g_state_mu);
  return NULL;
}

static void maybe_start_worker_locked(void) {
  if (g_worker_started || !__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) return;
  if (pthread_create(&g_worker_thread, NULL, worker_main, NULL) == 0) {
    g_worker_started = 1;
  }
}

/* ---------- Exported LD_PRELOAD hooks ---------- */

static int handle_ioctl_common(int fd, unsigned long request, void *arg) {
  IoctlFn ri = get_real_ioctl();
  if (!ri) { errno = EIO; return -1; }
  if (g_in_hook || !is_mpc_process()) {
    return ri(fd, request, arg);
  }

#if CB_DS_HAVE_DRM_UAPI
  if (request == DRM_IOCTL_MODE_ATOMIC && arg != NULL) {
    g_in_hook = 1;
    struct drm_mode_atomic *a = (struct drm_mode_atomic *)arg;
    const uint32_t *objs = (const uint32_t *)(uintptr_t)a->objs_ptr;
    const uint32_t *cnts = (const uint32_t *)(uintptr_t)a->count_props_ptr;
    const uint32_t *props = (const uint32_t *)(uintptr_t)a->props_ptr;
    uint64_t *vals = (uint64_t *)(uintptr_t)a->prop_values_ptr;

    size_t saved_idx = (size_t)-1;
    uint64_t saved_val = 0u;
    size_t cursor = 0u;

    pthread_mutex_lock(&g_state_mu);
    for (uint32_t i = 0u; objs && cnts && props && vals && i < a->count_objs; ++i) {
      uint32_t obj_id = objs[i];
      uint32_t nprops = cnts[i];
      for (uint32_t j = 0u; j < nprops; ++j) {
        size_t pi = cursor + j;
        if (prop_id_is_fb_id(fd, props[pi]) && vals[pi] != 0u) {
          uint32_t fb_id = (uint32_t)vals[pi];
          if (fb_id != g_swap_fb_id) {
            struct drm_mode_fb_cmd fbinfo;
            memset(&fbinfo, 0, sizeof(fbinfo));
            fbinfo.fb_id = fb_id;
            if (ri(fd, DRM_IOCTL_MODE_GETFB, &fbinfo) == 0 &&
                fbinfo.width > 0u && fbinfo.height > 0u) {
              int ptype = -1;
              if (!is_primary_plane_candidate(fd, obj_id, fbinfo.width, fbinfo.height, &ptype)) {
                if (obj_id != g_last_skip_obj || fb_id != g_last_skip_fb) {
                  g_last_skip_obj = obj_id;
                  g_last_skip_fb = fb_id;
                  ds_debug_log_event("plane_skip obj=%u fb=%u size=%ux%u type=%d",
                                     obj_id, fb_id, fbinfo.width, fbinfo.height, ptype);
                }
                continue;
              }
              if (!cb_ds_should_latch_plane(g_plane_id, g_phys_w, g_phys_h,
                                            obj_id, fbinfo.width, fbinfo.height)) {
                if (obj_id != g_last_other_obj || fb_id != g_last_other_fb) {
                  g_last_other_obj = obj_id;
                  g_last_other_fb = fb_id;
                  ds_debug_log_event(
                      "plane_ignored_other obj=%u fb=%u size=%ux%u type=%d latched=%u latched_size=%ux%u",
                      obj_id, fb_id, fbinfo.width, fbinfo.height, ptype,
                      g_plane_id, g_phys_w, g_phys_h);
                }
                continue;
              }
              uint32_t new_rot = (g_rot_override >= 0)
                                     ? (uint32_t)g_rot_override
                                     : ((fbinfo.width < fbinfo.height) ? 270u : 0u);
              if (obj_id != g_plane_id || fb_id != g_orig_fb_id ||
                  fbinfo.width != g_phys_w || fbinfo.height != g_phys_h ||
                  new_rot != g_rotation) {
                ds_debug_log_event("plane_set obj=%u prop=%u fb=%u size=%ux%u rot=%u type=%d active=%d",
                                   obj_id, props[pi], fb_id, fbinfo.width, fbinfo.height,
                                   new_rot, ptype, g_overlay_active);
              }
              g_drm_fd = fd;
              g_plane_id = obj_id;
              g_fb_prop_id = props[pi];
              g_orig_fb_id = fb_id;
              g_phys_w = fbinfo.width;
              g_phys_h = fbinfo.height;
              g_rotation = new_rot;
              if (!g_ready_written) {
                write_shim_ready(g_phys_w, g_phys_h, g_rotation);
                g_ready_written = 1;
              }
              maybe_start_worker_locked();
            }
          }
          if (g_overlay_active && g_swap_fb_id != 0u && saved_idx == (size_t)-1 &&
              obj_id == g_plane_id &&
              (a->flags & DRM_MODE_ATOMIC_TEST_ONLY) == 0u) {
            saved_idx = pi;
            saved_val = vals[pi];
            vals[pi] = (uint64_t)g_swap_fb_id;
            time_t now = time(NULL);
            if (now != g_last_commit_log_sec) {
              g_last_commit_log_sec = now;
              ds_debug_log_event("atomic_swap obj=%u orig_fb=%llu swap_fb=%u flags=0x%x",
                                 obj_id, (unsigned long long)saved_val, g_swap_fb_id, a->flags);
            }
          }
        }
      }
      cursor += nprops;
    }
    pthread_mutex_unlock(&g_state_mu);

    int rc = ri(fd, request, arg);
    if (saved_idx != (size_t)-1) {
      vals[saved_idx] = saved_val;
    }
    g_in_hook = 0;
    return rc;
  }
#endif
  return ri(fd, request, arg);
}

__attribute__((visibility("default")))
int ioctl(int fd, unsigned long request, ...) {
  va_list ap;
  va_start(ap, request);
  void *arg = va_arg(ap, void *);
  va_end(ap);
  return handle_ioctl_common(fd, request, arg);
}

#if defined(__ILP32__) && (defined(__arm__) || defined(__i386__))
__attribute__((visibility("default")))
int __ioctl_time64(int fd, unsigned long request, ...) {
  va_list ap;
  va_start(ap, request);
  void *arg = va_arg(ap, void *);
  va_end(ap);
  return handle_ioctl_common(fd, request, arg);
}
#endif

static MidiHandleEntry *find_or_alloc_midi(void *h, int alloc, uint8_t tag) {
  int free_idx = -1;
  for (int i = 0; i < CB_DS_MAX_MIDI_HANDLES; ++i) {
    if (g_midi[i].handle == h) return &g_midi[i];
    if (alloc && free_idx < 0 && g_midi[i].handle == NULL) free_idx = i;
  }
  if (alloc && free_idx >= 0) {
    memset(&g_midi[free_idx], 0, sizeof(g_midi[free_idx]));
    g_midi[free_idx].handle = h;
    g_midi[free_idx].port_tag = tag;
    cb_ds_midi_init(&g_midi[free_idx].state);
    return &g_midi[free_idx];
  }
  return NULL;
}

__attribute__((visibility("default")))
int snd_rawmidi_open(void **inputp, void **outputp, const char *name, int mode) {
  RawMidiOpenFn ro = get_real_rm_open();
  if (!ro) return -ENOSYS;
  int rc = ro(inputp, outputp, name, mode);
  if (rc == 0 && is_mpc_process()) {
    uint8_t tag = 0u;
    if (is_matching_mpc_midi_name(name, &tag)) {
      pthread_mutex_lock(&g_midi_mu);
      if (inputp && *inputp) {
        (void)find_or_alloc_midi(*inputp, 1, tag);
      }
      if (outputp && *outputp && tag == 1u) {
        g_priv_out_handle = *outputp;
        g_priv_out_run_status = 0u;
        g_priv_out_dpos = 0u;
        g_priv_out_in_sysex = 0;
      }
      pthread_mutex_unlock(&g_midi_mu);
    }
  }
  return rc;
}

__attribute__((visibility("default")))
int snd_rawmidi_close(void *rmidi) {
  RawMidiCloseFn rc_fn = get_real_rm_close();
  if (!rc_fn) return -ENOSYS;
  if (rmidi && is_mpc_process()) {
    pthread_mutex_lock(&g_midi_mu);
    MidiHandleEntry *ent = find_or_alloc_midi(rmidi, 0, 0u);
    if (ent) {
      ent->handle = NULL;
      ent->pending_len = 0u;
      ent->pending_release_qlinks = 0;
    }
    if (rmidi == g_priv_out_handle) {
      g_priv_out_handle = NULL;
      g_priv_out_run_status = 0u;
      g_priv_out_dpos = 0u;
      g_priv_out_in_sysex = 0;
    }
    pthread_mutex_unlock(&g_midi_mu);
  }
  return rc_fn(rmidi);
}

static size_t filter_priv_out_bank_leds(const uint8_t *buf, size_t size,
                                        uint8_t *clean, size_t clean_cap,
                                        int strip_bank_ccs) {
  size_t out_len = 0u;
  int need_status = 0;
  for (size_t i = 0u; i < size; ++i) {
    uint8_t b = buf[i];
    if (b >= 0xF8u) {
      if (out_len < clean_cap) clean[out_len++] = b;
      continue;
    }
    if (g_priv_out_in_sysex) {
      if (b == 0xF7u) g_priv_out_in_sysex = 0;
      if (out_len < clean_cap) clean[out_len++] = b;
      continue;
    }
    if (b == 0xF0u) {
      g_priv_out_in_sysex = 1;
      g_priv_out_run_status = 0u;
      g_priv_out_dpos = 0u;
      if (out_len < clean_cap) clean[out_len++] = b;
      continue;
    }
    if (b >= 0x80u) {
      g_priv_out_dpos = 0u;
      if (b < 0xF0u) {
        g_priv_out_run_status = b;
        need_status = 1;
      } else {
        g_priv_out_run_status = 0u;
        if (out_len < clean_cap) clean[out_len++] = b;
      }
      continue;
    }
    if (g_priv_out_run_status == 0u) {
      if (out_len < clean_cap) clean[out_len++] = b;
      continue;
    }
    uint8_t hi = (uint8_t)(g_priv_out_run_status & 0xF0u);
    size_t need_bytes = (hi == 0xC0u || hi == 0xD0u) ? 1u : 2u;
    g_priv_out_d[g_priv_out_dpos++] = b;
    if (g_priv_out_dpos < need_bytes) continue;
    g_priv_out_dpos = 0u;

    int is_bank_led_cc = (g_priv_out_run_status == 0xB0u &&
                          g_priv_out_d[0] >= 90u && g_priv_out_d[0] <= 93u);
    if (is_bank_led_cc) {
      g_stock_bank_leds[g_priv_out_d[0] - 90u] = g_priv_out_d[1];
      if (strip_bank_ccs) {
        need_status = 1;
        continue;
      }
    }
    if (need_status) {
      if (out_len < clean_cap) clean[out_len++] = g_priv_out_run_status;
      need_status = 0;
    }
    if (out_len + need_bytes <= clean_cap) {
      clean[out_len++] = g_priv_out_d[0];
      if (need_bytes == 2u) clean[out_len++] = g_priv_out_d[1];
    }
  }
  return out_len;
}

__attribute__((visibility("default")))
ssize_t snd_rawmidi_write(void *rmidi, const void *buffer, size_t size) {
  RawMidiWriteFn rw = get_real_rm_write();
  if (!rw) return -ENOSYS;
  if (g_in_hook || !is_mpc_process() || !rmidi || !buffer || size == 0u) {
    return rw(rmidi, buffer, size);
  }

  g_in_hook = 1;
  int is_priv_out = 0;
  int active = overlay_should_be_active();
  uint8_t clean_stack[512];
  size_t clean_len = 0u;
  int used_clean = 0;

  pthread_mutex_lock(&g_midi_mu);
  if (rmidi == g_priv_out_handle) {
    is_priv_out = 1;
    if (active && size <= 384u) {
      clean_len = filter_priv_out_bank_leds(
          (const uint8_t *)buffer, size, clean_stack, sizeof(clean_stack), 1);
      used_clean = 1;
    } else {
      (void)filter_priv_out_bank_leds(
          (const uint8_t *)buffer, size, clean_stack, 0u, 0);
    }
  }
  pthread_mutex_unlock(&g_midi_mu);

  ssize_t rc;
  if (is_priv_out && used_clean) {
    if (clean_len > 0u) {
      ssize_t wr = rw(rmidi, clean_stack, clean_len);
      rc = (wr < 0) ? wr : (ssize_t)size;
    } else {
      rc = (ssize_t)size;
    }
  } else {
    rc = rw(rmidi, buffer, size);
  }
  g_in_hook = 0;
  return rc;
}

__attribute__((visibility("default")))
ssize_t snd_rawmidi_read(void *rmidi, void *buffer, size_t size) {
  RawMidiReadFn rr = get_real_rm_read();
  if (!rr) return -ENOSYS;
  if (g_in_hook || !is_mpc_process() || !rmidi || !buffer || size == 0u) {
    return rr(rmidi, buffer, size);
  }

  g_in_hook = 1;
  pthread_mutex_lock(&g_midi_mu);
  MidiHandleEntry *ent = find_or_alloc_midi(rmidi, 0, 0u);
  if (!ent) {
    pthread_mutex_unlock(&g_midi_mu);
    g_in_hook = 0;
    return rr(rmidi, buffer, size);
  }

  /* Flush any pending synthetic Q-Link Note Offs or excess pass bytes first. */
  if (ent->pending_release_qlinks) {
    uint8_t rel[16];
    size_t rel_len = 0u;
    cb_ds_midi_release_held_qlinks(&ent->state, rel, sizeof(rel), &rel_len);
    for (size_t k = 0u; k < rel_len && ent->pending_len < sizeof(ent->pending_pass); ++k) {
      ent->pending_pass[ent->pending_len++] = rel[k];
    }
    ent->pending_release_qlinks = 0;
  }
  if (ent->pending_len > 0u) {
    size_t take = (ent->pending_len < size) ? ent->pending_len : size;
    memcpy(buffer, ent->pending_pass, take);
    if (take < ent->pending_len) {
      memmove(ent->pending_pass, ent->pending_pass + take, ent->pending_len - take);
    }
    ent->pending_len -= take;
    pthread_mutex_unlock(&g_midi_mu);
    g_in_hook = 0;
    return (ssize_t)take;
  }
  pthread_mutex_unlock(&g_midi_mu);

  uint8_t raw[256];
  size_t ask = (size < sizeof(raw)) ? size : sizeof(raw);
  ssize_t n = rr(rmidi, raw, ask);
  if (n <= 0) {
    g_in_hook = 0;
    return n;
  }

  int active = overlay_should_be_active();
  uint8_t pass_buf[320];
  uint8_t fwd_buf[320];
  size_t pass_len = 0u;
  size_t fwd_len = 0u;
  size_t stripped_bytes = 0u;
  int exit_req = 0;
  uint8_t port_tag = 0u;

  pthread_mutex_lock(&g_midi_mu);
  ent = find_or_alloc_midi(rmidi, 0, 0u);
  if (ent) {
    port_tag = ent->port_tag;
    cb_ds_midi_filter_ex(&ent->state, active, &g_exit_notes, raw, (size_t)n,
                         pass_buf, sizeof(pass_buf), &pass_len,
                         fwd_buf, sizeof(fwd_buf), &fwd_len,
                         &exit_req, &stripped_bytes);
    if (pass_len > size) {
      size_t excess = pass_len - size;
      size_t space = sizeof(ent->pending_pass) - ent->pending_len;
      if (excess > space) excess = space;
      memcpy(ent->pending_pass + ent->pending_len, pass_buf + size, excess);
      ent->pending_len += excess;
      pass_len = size;
    }
  } else {
    memcpy(pass_buf, raw, (size_t)n);
    pass_len = (size_t)n;
  }
  pthread_mutex_unlock(&g_midi_mu);

  if (fwd_len > 0u) {
    send_midi_packet(port_tag, fwd_buf, fwd_len);
  }
  if (exit_req) {
    send_exit_request();
  }
  ds_debug_log_midi(port_tag, active, raw, (size_t)n, pass_len, fwd_len, stripped_bytes);
  g_in_hook = 0;

  if (pass_len == 0u) {
    return -EAGAIN;
  }
  memcpy(buffer, pass_buf, pass_len);
  return (ssize_t)pass_len;
}

__attribute__((constructor))
static void cb_dispswap_ctor(void) {
  if (!is_mpc_process()) return;
  parse_env_config();
}

__attribute__((destructor))
static void cb_dispswap_dtor(void) {
  __atomic_store_n(&g_running, 0, __ATOMIC_RELEASE);
  if (g_worker_started) {
    pthread_join(g_worker_thread, NULL);
    g_worker_started = 0;
  }
  pthread_mutex_lock(&g_sock_mu);
  if (g_send_sock >= 0) {
    close(g_send_sock);
    g_send_sock = -1;
  }
  pthread_mutex_unlock(&g_sock_mu);
  if (g_ready_written) {
    unlink(kReadyPath);
    g_ready_written = 0;
  }
}
