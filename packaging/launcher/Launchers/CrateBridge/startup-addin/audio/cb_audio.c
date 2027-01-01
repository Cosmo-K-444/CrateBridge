/* CrateBridge pure-C, zero-dependency LD_PRELOAD ALSA audio mixer add-in for MPC OS 3.11.
 *
 * Strictly isolated from cb_restore.so, libcratebridge_vfs.so, and libcratebridge_dispswap.so:
 * hooks only ALSA playback symbols inside the MPC process and mixes CrateBridge's S32_LE
 * 44100 Hz stereo preview ring from /run/cratebridge-page/audio.shm onto card0 (ACVA3)
 * with zero locks, zero allocations, zero syscalls, and zero logging in snd_pcm_write*.
 */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "platform/audio_shm_proto.h"

#define CB_AUD_EXPORT __attribute__((visibility("default")))
#define CB_AUD_MAX_HANDLES 8
#define CB_AUD_HB_INTERVAL_FRAMES 4096u

typedef struct _snd_pcm snd_pcm_t;
typedef struct _snd_pcm_hw_params snd_pcm_hw_params_t;
typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;

typedef int (*PcmOpenFn)(snd_pcm_t **, const char *, int, int);
typedef int (*PcmCloseFn)(snd_pcm_t *);
typedef int (*PcmHwParamsFn)(snd_pcm_t *, snd_pcm_hw_params_t *);
typedef snd_pcm_sframes_t (*PcmWriteiFn)(snd_pcm_t *, const void *, snd_pcm_uframes_t);
typedef snd_pcm_sframes_t (*PcmWritenFn)(snd_pcm_t *, void **, snd_pcm_uframes_t);

typedef int (*PcmStreamFn)(snd_pcm_t *);
typedef const char *(*PcmNameFn)(snd_pcm_t *);
typedef size_t (*PcmInfoSizeofFn)(void);
typedef int (*PcmInfoFn)(snd_pcm_t *, void *);
typedef int (*PcmInfoGetIntFn)(const void *);
typedef int (*PcmHwGetUIntFn)(const snd_pcm_hw_params_t *, unsigned int *);
typedef int (*PcmHwGetIntFn)(const snd_pcm_hw_params_t *, int *);
typedef int (*PcmHwGetRateFn)(const snd_pcm_hw_params_t *, unsigned int *, int *);

typedef struct CbAudSlot {
  snd_pcm_t *pcm;
  uint32_t in_write;
  int stream;
  int eligible;
  unsigned int access;
  unsigned int channels;
  char open_name[96];
  CbAudConsumerState dsp;
  uint32_t hb_acc;
  int32_t scratch_inter[CB_AUD_SLICE_MAX_FRAMES * CB_AUD_CHANNELS];
  int32_t scratch_l[CB_AUD_SLICE_MAX_FRAMES];
  int32_t scratch_r[CB_AUD_SLICE_MAX_FRAMES];
} CbAudSlot;

typedef struct CbAudShmMap {
  int fd;
  dev_t dev;
  ino_t ino;
  size_t bytes;
  CbAudioShmHeader *hdr;
} CbAudShmMap;

static int g_is_mpc_cached = -1;
static pthread_mutex_t g_handles_mu = PTHREAD_MUTEX_INITIALIZER;
static CbAudSlot g_slots[CB_AUD_MAX_HANDLES];
static int g_eligible_count = 0;

static volatile int g_running = 1;
static int g_watcher_started = 0;
static pthread_t g_watcher_thread;

static CbAudioShmHeader *g_active_shm = NULL;
static CbAudShmMap *g_active_map = NULL;
static uint32_t g_rt_in_hook = 0u;

static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_log_init = 0;
static char g_log_path[256];
static size_t g_log_bytes = 0u;

/* Non-RT diagnostic logger gated on CRATEBRIDGE_AUDIO_LOG (never called in snd_pcm_write*). */
static void cb_aud_log_event(const char *fmt, ...) {
  pthread_mutex_lock(&g_log_mu);
  if (!g_log_init) {
    g_log_init = 1;
    const char *p = getenv("CRATEBRIDGE_AUDIO_LOG");
    if (p && p[0] != '\0') {
      snprintf(g_log_path, sizeof(g_log_path), "%s", p);
      struct stat st;
      if (stat(g_log_path, &st) == 0 && st.st_size > 0) {
        g_log_bytes = (size_t)st.st_size;
      }
    }
  }
  if (g_log_path[0] == '\0' || g_log_bytes >= 65536u) {
    pthread_mutex_unlock(&g_log_mu);
    return;
  }
  int fd = open(g_log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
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
      if (wr > 0) g_log_bytes += (size_t)wr;
    }
    close(fd);
  }
  pthread_mutex_unlock(&g_log_mu);
}

static void *resolve_alsa_sym(const char *name, const char *ver) {
  void *fn = NULL;
#if defined(__linux__)
  if (ver && ver[0] != '\0') {
    fn = dlvsym(RTLD_NEXT, name, ver);
  }
#else
  (void)ver;
#endif
  if (!fn) fn = dlsym(RTLD_NEXT, name);
  return fn;
}

static PcmOpenFn get_real_open(void) {
  static PcmOpenFn fn = NULL;
  if (!fn) fn = (PcmOpenFn)resolve_alsa_sym("snd_pcm_open", "ALSA_0.9");
  return fn;
}

static PcmCloseFn get_real_close(void) {
  static PcmCloseFn fn = NULL;
  if (!fn) fn = (PcmCloseFn)resolve_alsa_sym("snd_pcm_close", "ALSA_0.9");
  return fn;
}

static PcmHwParamsFn get_real_hw_params(void) {
  static PcmHwParamsFn fn = NULL;
  if (!fn) fn = (PcmHwParamsFn)resolve_alsa_sym("snd_pcm_hw_params", "ALSA_0.9");
  return fn;
}

static PcmWriteiFn get_real_writei(void) {
  static PcmWriteiFn fn = NULL;
  if (!fn) fn = (PcmWriteiFn)resolve_alsa_sym("snd_pcm_writei", "ALSA_0.9");
  return fn;
}

static PcmWritenFn get_real_writen(void) {
  static PcmWritenFn fn = NULL;
  if (!fn) fn = (PcmWritenFn)resolve_alsa_sym("snd_pcm_writen", "ALSA_0.9");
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

static int card0_exists(void) {
  return (access("/proc/asound/card0/id", R_OK) == 0);
}

static void query_pcm_card_device(snd_pcm_t *pcm, const char *open_name,
                                  int *out_card, int *out_dev) {
  *out_card = -1;
  *out_dev = -1;

  PcmInfoSizeofFn info_sz_fn = (PcmInfoSizeofFn)resolve_alsa_sym("snd_pcm_info_sizeof", "ALSA_0.9");
  PcmInfoFn info_fn = (PcmInfoFn)resolve_alsa_sym("snd_pcm_info", "ALSA_0.9");
  PcmInfoGetIntFn get_card_fn = (PcmInfoGetIntFn)resolve_alsa_sym("snd_pcm_info_get_card", "ALSA_0.9");
  PcmInfoGetIntFn get_dev_fn = (PcmInfoGetIntFn)resolve_alsa_sym("snd_pcm_info_get_device", "ALSA_0.9");

  if (info_sz_fn && info_fn && get_card_fn && get_dev_fn) {
    size_t sz = info_sz_fn();
    if (sz > 0 && sz <= 1024u) {
      uint64_t buf[128];
      memset(buf, 0, sz);
      if (info_fn(pcm, buf) == 0) {
        *out_card = get_card_fn(buf);
        *out_dev = get_dev_fn(buf);
        return;
      }
    }
  }

  /* Fallback name match when snd_pcm_info is unavailable for a wrapper PCM. */
  PcmNameFn name_fn = (PcmNameFn)resolve_alsa_sym("snd_pcm_name", "ALSA_0.9");
  const char *pname = name_fn ? name_fn(pcm) : NULL;
  const char *candidates[2] = { pname, open_name };
  for (int i = 0; i < 2; ++i) {
    const char *s = candidates[i];
    if (!s) continue;
    if (strstr(s, "ACVA3") != NULL ||
        strstr(s, "hw:0,0") != NULL ||
        (card0_exists() &&
         (strcmp(s, "default") == 0 || strstr(s, "hw:III") != NULL ||
          strstr(s, "plughw:III") != NULL || strstr(s, "USB Audio") != NULL ||
          strstr(s, "MPC LIVE") != NULL))) {
      *out_card = 0;
      *out_dev = 0;
      return;
    }
  }
}

static void unmap_shm_map(CbAudShmMap *m) {
  if (!m) return;
  if (m->hdr && m->bytes > 0) {
    munmap(m->hdr, m->bytes);
  }
  if (m->fd >= 0) close(m->fd);
  free(m);
}

static CbAudShmMap *try_open_shm(const struct stat *st) {
  const size_t want = cb_aud_shm_bytes();
  if (!st || (size_t)st->st_size < want) return NULL;
  int fd = open(CB_AUD_SHM_PATH, O_RDWR | O_CLOEXEC);
  if (fd < 0) return NULL;
  struct stat fst;
  if (fstat(fd, &fst) != 0 || (size_t)fst.st_size < want) {
    close(fd);
    return NULL;
  }
  void *p = mmap(NULL, want, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (p == MAP_FAILED) {
    close(fd);
    return NULL;
  }
  CbAudioShmHeader *hdr = (CbAudioShmHeader *)p;
  if (cb_aud_atomic_load_u32(&hdr->magic) != CB_AUD_MAGIC ||
      cb_aud_atomic_load_u32(&hdr->abi_version) != CB_AUD_ABI_VERSION ||
      cb_aud_atomic_load_u32(&hdr->sample_rate) != CB_AUD_SAMPLE_RATE ||
      cb_aud_atomic_load_u32(&hdr->channels) != CB_AUD_CHANNELS ||
      cb_aud_atomic_load_u32(&hdr->ring_frames) != CB_AUD_RING_FRAMES ||
      cb_aud_atomic_load_u32(&hdr->data_offset) != CB_AUD_DATA_OFFSET) {
    munmap(p, want);
    close(fd);
    return NULL;
  }
  CbAudShmMap *m = (CbAudShmMap *)calloc(1u, sizeof(CbAudShmMap));
  if (!m) {
    munmap(p, want);
    close(fd);
    return NULL;
  }
  m->fd = fd;
  m->dev = fst.st_dev;
  m->ino = fst.st_ino;
  m->bytes = want;
  m->hdr = hdr;
  return m;
}

static void swap_active_shm(CbAudShmMap *next_map) {
  CbAudShmMap *old = g_active_map;
  if (old == next_map) return;

  __atomic_store_n(&g_active_shm, next_map ? next_map->hdr : NULL, __ATOMIC_RELEASE);
  while (__atomic_load_n(&g_rt_in_hook, __ATOMIC_ACQUIRE) > 0u) {
    usleep(1000);
    if (!__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) break;
  }
  if (next_map && next_map->hdr) {
    cb_aud_atomic_store_u32(&next_map->hdr->consumer_pid, (uint32_t)getpid());
    int act = (__atomic_load_n(&g_eligible_count, __ATOMIC_ACQUIRE) > 0) ? 1 : 0;
    cb_aud_atomic_store_u32(&next_map->hdr->consumer_active, (uint32_t)act);
    cb_aud_atomic_inc_u32(&next_map->hdr->consumer_hb_seq);
    cb_aud_log_event("shm_attach active=%d", act);
  } else {
    cb_aud_log_event("shm_detach");
  }
  g_active_map = next_map;
  if (old) {
    if (__atomic_load_n(&g_rt_in_hook, __ATOMIC_ACQUIRE) == 0u) {
      unmap_shm_map(old);
    } else if (old->fd >= 0) {
      close(old->fd);
      old->fd = -1;
    }
  }
}

static void *watcher_main(void *arg) {
  (void)arg;
  while (__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) {
    struct stat st;
    if (stat(CB_AUD_SHM_PATH, &st) == 0) {
      if (!g_active_map || g_active_map->dev != st.st_dev || g_active_map->ino != st.st_ino) {
        CbAudShmMap *m = try_open_shm(&st);
        if (m) swap_active_shm(m);
      } else if (g_active_map && g_active_map->hdr) {
        int act = (__atomic_load_n(&g_eligible_count, __ATOMIC_ACQUIRE) > 0) ? 1 : 0;
        cb_aud_atomic_store_u32(&g_active_map->hdr->consumer_pid, (uint32_t)getpid());
        cb_aud_atomic_store_u32(&g_active_map->hdr->consumer_active, (uint32_t)act);
        cb_aud_atomic_inc_u32(&g_active_map->hdr->consumer_hb_seq);
      }
    } else if (g_active_map != NULL) {
      swap_active_shm(NULL);
    }
    usleep(100000); /* 100 ms */
  }
  return NULL;
}

static void ensure_watcher_started_locked(void) {
  if (g_watcher_started) return;
  if (pthread_create(&g_watcher_thread, NULL, watcher_main, NULL) == 0) {
    g_watcher_started = 1;
  }
}

static void refresh_eligible_count_locked(void) {
  int cnt = 0;
  for (int i = 0; i < CB_AUD_MAX_HANDLES; ++i) {
    if (__atomic_load_n(&g_slots[i].pcm, __ATOMIC_RELAXED) != NULL && g_slots[i].eligible) {
      ++cnt;
    }
  }
  __atomic_store_n(&g_eligible_count, cnt, __ATOMIC_RELEASE);
}

static CbAudSlot *acquire_rt_slot(snd_pcm_t *pcm) {
  for (int i = 0; i < CB_AUD_MAX_HANDLES; ++i) {
    if (__atomic_load_n(&g_slots[i].pcm, __ATOMIC_ACQUIRE) == pcm) {
      __atomic_add_fetch(&g_slots[i].in_write, 1u, __ATOMIC_ACQ_REL);
      if (__atomic_load_n(&g_slots[i].pcm, __ATOMIC_ACQUIRE) == pcm) {
        return &g_slots[i];
      }
      __atomic_sub_fetch(&g_slots[i].in_write, 1u, __ATOMIC_RELEASE);
    }
  }
  return NULL;
}

static void release_rt_slot(CbAudSlot *slot) {
  if (slot) {
    __atomic_sub_fetch(&slot->in_write, 1u, __ATOMIC_RELEASE);
  }
}

CB_AUD_EXPORT int snd_pcm_open(snd_pcm_t **pcm, const char *name, int stream, int mode) {
  PcmOpenFn real_open = get_real_open();
  if (!real_open) return -ENOSYS;
  int rc = real_open(pcm, name, stream, mode);
  if (rc != 0 || !pcm || !*pcm || !is_mpc_process()) return rc;
  if (stream != CB_AUD_ALSA_STREAM_PLAYBACK) return rc;

  pthread_mutex_lock(&g_handles_mu);
  ensure_watcher_started_locked();
  CbAudSlot *free_slot = NULL;
  for (int i = 0; i < CB_AUD_MAX_HANDLES; ++i) {
    if (__atomic_load_n(&g_slots[i].pcm, __ATOMIC_RELAXED) == *pcm) {
      free_slot = &g_slots[i];
      break;
    }
    if (!free_slot && __atomic_load_n(&g_slots[i].pcm, __ATOMIC_RELAXED) == NULL) {
      free_slot = &g_slots[i];
    }
  }
  if (free_slot) {
    memset(&free_slot->dsp, 0, sizeof(free_slot->dsp));
    free_slot->hb_acc = 0u;
    free_slot->stream = stream;
    free_slot->eligible = 0;
    free_slot->access = 0u;
    free_slot->channels = 0u;
    if (name && name[0] != '\0') {
      snprintf(free_slot->open_name, sizeof(free_slot->open_name), "%s", name);
    } else {
      free_slot->open_name[0] = '\0';
    }
    __atomic_store_n(&free_slot->pcm, *pcm, __ATOMIC_RELEASE);
    refresh_eligible_count_locked();
  }
  pthread_mutex_unlock(&g_handles_mu);
  cb_aud_log_event("pcm_open name=%s stream=%d mode=%d",
                   (name && name[0] != '\0') ? name : "?", stream, mode);
  return rc;
}

CB_AUD_EXPORT int snd_pcm_close(snd_pcm_t *pcm) {
  PcmCloseFn real_close = get_real_close();
  if (!real_close) return -ENOSYS;

  if (pcm && is_mpc_process()) {
    pthread_mutex_lock(&g_handles_mu);
    CbAudSlot *victim = NULL;
    for (int i = 0; i < CB_AUD_MAX_HANDLES; ++i) {
      if (__atomic_load_n(&g_slots[i].pcm, __ATOMIC_RELAXED) == pcm) {
        victim = &g_slots[i];
        __atomic_store_n(&victim->pcm, NULL, __ATOMIC_RELEASE);
        break;
      }
    }
    refresh_eligible_count_locked();
    pthread_mutex_unlock(&g_handles_mu);

    if (victim) {
      while (__atomic_load_n(&victim->in_write, __ATOMIC_ACQUIRE) > 0u) {
        sched_yield();
      }
      victim->eligible = 0;
      victim->access = 0u;
      victim->channels = 0u;
      memset(&victim->dsp, 0, sizeof(victim->dsp));
    }
  }
  return real_close(pcm);
}

CB_AUD_EXPORT int snd_pcm_hw_params(snd_pcm_t *pcm, snd_pcm_hw_params_t *params) {
  PcmHwParamsFn real_hw = get_real_hw_params();
  if (!real_hw) return -ENOSYS;
  int rc = real_hw(pcm, params);
  if (rc < 0 || !pcm || !params || !is_mpc_process()) return rc;

  PcmStreamFn stream_fn = (PcmStreamFn)resolve_alsa_sym("snd_pcm_stream", "ALSA_0.9");
  PcmHwGetUIntFn get_access = (PcmHwGetUIntFn)resolve_alsa_sym("snd_pcm_hw_params_get_access", "ALSA_0.9.0rc4");
  PcmHwGetIntFn get_fmt = (PcmHwGetIntFn)resolve_alsa_sym("snd_pcm_hw_params_get_format", "ALSA_0.9.0rc4");
  PcmHwGetUIntFn get_ch = (PcmHwGetUIntFn)resolve_alsa_sym("snd_pcm_hw_params_get_channels", "ALSA_0.9.0rc4");
  PcmHwGetRateFn get_rate = (PcmHwGetRateFn)resolve_alsa_sym("snd_pcm_hw_params_get_rate", "ALSA_0.9.0rc4");

  unsigned int access_val = 0u, ch_val = 0u, rate_val = 0u;
  int fmt_val = -1, rate_dir = 0;
  int stream_val = stream_fn ? stream_fn(pcm) : CB_AUD_ALSA_STREAM_PLAYBACK;

  int ok_params = (get_access && get_access(params, &access_val) == 0) &&
                  (get_fmt && get_fmt(params, &fmt_val) == 0) &&
                  (get_ch && get_ch(params, &ch_val) == 0) &&
                  (get_rate && get_rate(params, &rate_val, &rate_dir) == 0);

  pthread_mutex_lock(&g_handles_mu);
  ensure_watcher_started_locked();
  CbAudSlot *slot = NULL;
  for (int i = 0; i < CB_AUD_MAX_HANDLES; ++i) {
    if (__atomic_load_n(&g_slots[i].pcm, __ATOMIC_RELAXED) == pcm) {
      slot = &g_slots[i];
      break;
    }
  }
  int card = -1, dev = -1, eligible = 0;
  char open_copy[96];
  open_copy[0] = '\0';
  if (slot) {
    if (ok_params) {
      query_pcm_card_device(pcm, slot->open_name, &card, &dev);
    }
    snprintf(open_copy, sizeof(open_copy), "%s", slot->open_name);
    slot->stream = stream_val;
    slot->access = access_val;
    slot->channels = ch_val;
    slot->eligible = ok_params
        ? cb_aud_handle_matches_target(card, dev, stream_val, access_val,
                                       fmt_val, rate_val, ch_val)
        : 0;
    eligible = slot->eligible;
    refresh_eligible_count_locked();
  }
  pthread_mutex_unlock(&g_handles_mu);
  cb_aud_log_event("hw_params name=%s card=%d dev=%d stream=%d access=%u fmt=%d rate=%u ch=%u ok=%d eligible=%d",
                   open_copy[0] ? open_copy : "?", card, dev, stream_val,
                   access_val, fmt_val, rate_val, ch_val, ok_params, eligible);
  return rc;
}

static snd_pcm_sframes_t rt_write_common(snd_pcm_t *pcm,
                                         const int32_t *inter_buf,
                                         void **noninter_bufs,
                                         snd_pcm_uframes_t size,
                                         int is_noninter) {
  PcmWriteiFn real_wi = is_noninter ? NULL : get_real_writei();
  PcmWritenFn real_wn = is_noninter ? get_real_writen() : NULL;
  if ((!is_noninter && !real_wi) || (is_noninter && !real_wn)) return -ENOSYS;
  if (size == 0u || (!inter_buf && !noninter_bufs)) {
    return is_noninter ? real_wn(pcm, noninter_bufs, size) : real_wi(pcm, inter_buf, size);
  }
  if (g_is_mpc_cached != 1 && !is_mpc_process()) {
    return is_noninter ? real_wn(pcm, noninter_bufs, size) : real_wi(pcm, inter_buf, size);
  }

  __atomic_add_fetch(&g_rt_in_hook, 1u, __ATOMIC_ACQ_REL);
  CbAudioShmHeader *hdr = __atomic_load_n(&g_active_shm, __ATOMIC_ACQUIRE);
  CbAudSlot *slot = (hdr != NULL) ? acquire_rt_slot(pcm) : NULL;

  if (!hdr || !slot || !slot->eligible ||
      (is_noninter && slot->access != CB_AUD_ALSA_ACCESS_RW_NONINTER) ||
      (!is_noninter && slot->access != CB_AUD_ALSA_ACCESS_RW_INTER)) {
    release_rt_slot(slot);
    __atomic_sub_fetch(&g_rt_in_hook, 1u, __ATOMIC_RELEASE);
    return is_noninter ? real_wn(pcm, noninter_bufs, size) : real_wi(pcm, inter_buf, size);
  }

  const uint32_t ch = (slot->channels >= CB_AUD_CHANNELS && slot->channels <= CB_AUD_MAX_CHANNELS)
                          ? slot->channels : CB_AUD_CHANNELS;
  const uint32_t max_slice = (CB_AUD_SLICE_MAX_FRAMES * CB_AUD_CHANNELS) / ch;
  const int32_t *ring = cb_aud_ring_samples_const(hdr);
  snd_pcm_uframes_t done = 0u;
  snd_pcm_sframes_t final_rc = 0;

  while (done < size) {
    snd_pcm_uframes_t rem = size - done;
    uint32_t slice = (rem > max_slice) ? max_slice : (uint32_t)rem;

    const CbAudCtrlSnap ctrl = cb_aud_capture_ctrl(hdr);
    uint32_t cur_r = cb_aud_atomic_load_u32(&hdr->read_idx);
    const uint32_t avail = cb_aud_ring_used(ctrl.write_idx, cur_r);
    const int need_flush = (ctrl.flush_req_gen != slot->dsp.local_flush_ack);

    /* Zero-copy idle fast pass when no preview frames, no active tail fade, and no flush. */
    if (!need_flush && avail == 0u && slot->dsp.env_q15 == 0u) {
      snd_pcm_sframes_t rc;
      if (is_noninter) {
        void *ptrs[CB_AUD_MAX_CHANNELS];
        for (uint32_t c = 0u; c < ch; ++c) {
          ptrs[c] = (void *)((const int32_t *)noninter_bufs[c] + done);
        }
        rc = real_wn(pcm, ptrs, rem);
      } else {
        rc = real_wi(pcm, (const void *)(inter_buf + (size_t)done * ch), rem);
      }
      if (rc > 0) {
        slot->hb_acc += (uint32_t)rc;
        if (slot->hb_acc >= CB_AUD_HB_INTERVAL_FRAMES) {
          slot->hb_acc = 0u;
          cb_aud_atomic_store_u32(&hdr->consumer_active, 1u);
          cb_aud_atomic_inc_u32(&hdr->consumer_hb_seq);
        }
        done += (snd_pcm_uframes_t)rc;
        final_rc = (snd_pcm_sframes_t)done;
      } else if (done == 0u) {
        final_rc = rc;
      }
      break;
    }

    CbAudConsumerState sim = slot->dsp;
    uint32_t sim_r = cur_r;
    int flush_acked = 0;
    snd_pcm_sframes_t rc = 0;

    if (is_noninter) {
      const int32_t *in_l = (const int32_t *)noninter_bufs[0] + done;
      const int32_t *in_r = (const int32_t *)noninter_bufs[1] + done;
      flush_acked = cb_aud_mix_and_step(ring, &ctrl, &sim, &sim_r,
                                        NULL, in_l, in_r, slice,
                                        NULL, slot->scratch_l, slot->scratch_r, 1);
      void *out_ptrs[CB_AUD_MAX_CHANNELS];
      out_ptrs[0] = slot->scratch_l;
      out_ptrs[1] = slot->scratch_r;
      for (uint32_t c = 2u; c < ch; ++c) {
        out_ptrs[c] = (void *)((const int32_t *)noninter_bufs[c] + done);
      }
      rc = real_wn(pcm, out_ptrs, slice);
    } else {
      const int32_t *in_p = inter_buf + (size_t)done * ch;
      flush_acked = cb_aud_mix_and_step_ch(ring, &ctrl, &sim, &sim_r,
                                           in_p, NULL, NULL, slice, ch,
                                           slot->scratch_inter, NULL, NULL, 1);
      rc = real_wi(pcm, slot->scratch_inter, slice);
    }

    if (rc <= 0) {
      if (done == 0u) final_rc = rc;
      break;
    }
    if ((uint32_t)rc < slice) {
      sim = slot->dsp;
      sim_r = cur_r;
      flush_acked = cb_aud_mix_and_step_ch(ring, &ctrl, &sim, &sim_r,
                                           NULL, NULL, NULL, (uint32_t)rc, ch,
                                           NULL, NULL, NULL, 0);
    }
    const uint64_t prev_underruns = slot->dsp.underrun_events;
    slot->dsp = sim;
    cb_aud_atomic_store_u32(&hdr->read_idx, sim_r);
    if (flush_acked) {
      cb_aud_atomic_store_u32(&hdr->flush_ack_gen, sim.local_flush_ack);
    }
    if (sim.underrun_events != prev_underruns) {
      cb_aud_atomic_store_u64(&hdr->underrun_count, sim.underrun_events);
    }
    done += (snd_pcm_uframes_t)rc;
    final_rc = (snd_pcm_sframes_t)done;
    slot->hb_acc += (uint32_t)rc;
    if (slot->hb_acc >= CB_AUD_HB_INTERVAL_FRAMES) {
      slot->hb_acc = 0u;
      cb_aud_atomic_store_u32(&hdr->consumer_active, 1u);
      cb_aud_atomic_inc_u32(&hdr->consumer_hb_seq);
    }
    if ((uint32_t)rc < slice) break;
  }

  release_rt_slot(slot);
  __atomic_sub_fetch(&g_rt_in_hook, 1u, __ATOMIC_RELEASE);
  return final_rc;
}

CB_AUD_EXPORT snd_pcm_sframes_t snd_pcm_writei(snd_pcm_t *pcm,
                                               const void *buffer,
                                               snd_pcm_uframes_t size) {
  return rt_write_common(pcm, (const int32_t *)buffer, NULL, size, 0);
}

CB_AUD_EXPORT snd_pcm_sframes_t snd_pcm_writen(snd_pcm_t *pcm,
                                               void **bufs,
                                               snd_pcm_uframes_t size) {
  return rt_write_common(pcm, NULL, bufs, size, 1);
}

__attribute__((destructor))
static void cb_audio_dtor(void) {
  __atomic_store_n(&g_running, 0, __ATOMIC_RELEASE);
  if (g_watcher_started) {
    pthread_join(g_watcher_thread, NULL);
    g_watcher_started = 0;
  }
  if (g_active_map) {
    unmap_shm_map(g_active_map);
    g_active_map = NULL;
    g_active_shm = NULL;
  }
}
