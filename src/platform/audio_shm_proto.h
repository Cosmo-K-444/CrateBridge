/* Shared pure-C SPSC shared-memory audio protocol between libcratebridge_audio.so
 * (inside MPC) and CrateBridge's ShmAudioOutput (out-of-process overlay UI).
 *
 * Strictly isolated from dispswap, vfs, and restore add-ins: communicates solely
 * through /run/cratebridge-page/audio.shm using lock-free cache-line-separated
 * SPSC atomics and S32_LE stereo 44100 Hz PCM (zero locks/syscalls in RT path).
 */
#ifndef CRATEBRIDGE_AUDIO_SHM_PROTO_H
#define CRATEBRIDGE_AUDIO_SHM_PROTO_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CB_AUD_SHM_PATH           "/run/cratebridge-page/audio.shm"
#define CB_AUD_MAGIC              0x31414243u  /* "CBA1" little-endian */
#define CB_AUD_ABI_VERSION        1u

#define CB_AUD_SAMPLE_RATE        44100u
#define CB_AUD_CHANNELS           2u
#define CB_AUD_MAX_CHANNELS       16u
#define CB_AUD_RING_FRAMES        8192u        /* Power of 2 (~185.76 ms) */
#define CB_AUD_RING_MASK          (CB_AUD_RING_FRAMES - 1u)
#define CB_AUD_DATA_OFFSET        256u

#define CB_AUD_TARGET_FILL_FRAMES 1536u        /* ~34.8 ms producer cap */
#define CB_AUD_REARM_FRAMES       256u         /* ~5.8 ms buffer before post-underrun unmute */
#define CB_AUD_ENV_MAX            32768u       /* Q15 unity (bit-exact >> 15) */
#define CB_AUD_ENV_STEP           512u         /* 64 frames (~1.45 ms @ 44100 Hz) */
#define CB_AUD_HB_TIMEOUT_FRAMES  22050u       /* 0.50 s @ 44100 Hz without producer_hb_seq */
#define CB_AUD_SLICE_MAX_FRAMES   2048u

/* ALSA UAPI constants matching <sound/asound.h> (zero -lasound link dependency). */
#define CB_AUD_ALSA_STREAM_PLAYBACK      0
#define CB_AUD_ALSA_ACCESS_RW_INTER      3u
#define CB_AUD_ALSA_ACCESS_RW_NONINTER   4u
#define CB_AUD_ALSA_FORMAT_S32_LE        10

typedef struct CbAudioShmHeader {
  /* Cache line 0 (0..63): Immutable creation metadata. */
  uint32_t magic;
  uint32_t abi_version;
  uint32_t sample_rate;
  uint32_t channels;
  uint32_t ring_frames;
  uint32_t frame_mask;
  uint32_t data_offset;
  uint32_t producer_pid;
  uint32_t reserved0[8];

  /* Cache line 1 (64..127): Producer-owned state. */
  uint32_t write_idx;
  uint32_t overlay_visible;
  uint32_t stream_active;
  uint32_t flush_req_gen;
  uint32_t producer_hb_seq;
  uint32_t reserved1[11];

  /* Cache line 2 (128..191): Consumer-owned state. */
  uint32_t read_idx;
  uint32_t flush_ack_gen;
  uint32_t consumer_pid;
  uint32_t consumer_active;
  uint32_t consumer_hb_seq;
  uint32_t pad2;
  uint64_t underrun_count;
  uint32_t reserved2[8];

  /* Cache line 3 (192..255): Reserved zero padding up to CB_AUD_DATA_OFFSET. */
  uint32_t reserved3[16];
} CbAudioShmHeader;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(CbAudioShmHeader) == CB_AUD_DATA_OFFSET,
               "CbAudioShmHeader must match CB_AUD_DATA_OFFSET");
#elif defined(__cplusplus)
static_assert(sizeof(CbAudioShmHeader) == CB_AUD_DATA_OFFSET,
              "CbAudioShmHeader must match CB_AUD_DATA_OFFSET");
#endif

typedef struct CbAudConsumerState {
  uint32_t env_q15;
  int32_t last_l;
  int32_t last_r;
  uint32_t last_hb_seq;
  uint32_t hb_stale_frames;
  uint32_t local_flush_ack;
  uint8_t in_underrun;
  uint8_t hb_initialized;
  uint8_t reserved[2];
  uint64_t underrun_events;
} CbAudConsumerState;

static inline size_t cb_aud_shm_bytes(void) {
  return (size_t)CB_AUD_DATA_OFFSET +
         (size_t)CB_AUD_RING_FRAMES * (size_t)CB_AUD_CHANNELS * sizeof(int32_t);
}

static inline int32_t *cb_aud_ring_samples(void *base) {
  return (int32_t *)((uint8_t *)base + CB_AUD_DATA_OFFSET);
}

static inline const int32_t *cb_aud_ring_samples_const(const void *base) {
  return (const int32_t *)((const uint8_t *)base + CB_AUD_DATA_OFFSET);
}

static inline uint32_t cb_aud_atomic_load_u32(const uint32_t *ptr) {
#if defined(__GNUC__) || defined(__clang__)
  return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
#else
  return *ptr;
#endif
}

static inline void cb_aud_atomic_store_u32(uint32_t *ptr, uint32_t val) {
#if defined(__GNUC__) || defined(__clang__)
  __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
#else
  *ptr = val;
#endif
}

static inline uint32_t cb_aud_atomic_inc_u32(uint32_t *ptr) {
#if defined(__GNUC__) || defined(__clang__)
  return __atomic_add_fetch(ptr, 1u, __ATOMIC_RELEASE);
#else
  return ++(*ptr);
#endif
}

static inline void cb_aud_atomic_store_u64(uint64_t *ptr, uint64_t val) {
#if defined(__GNUC__) || defined(__clang__)
  __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
#else
  *ptr = val;
#endif
}

static inline uint32_t cb_aud_ring_used(uint32_t write_idx, uint32_t read_idx) {
  uint32_t diff = write_idx - read_idx;
  return (diff <= CB_AUD_RING_FRAMES) ? diff : CB_AUD_RING_FRAMES;
}

static inline uint32_t cb_aud_ring_free(uint32_t write_idx, uint32_t read_idx) {
  return CB_AUD_RING_FRAMES - cb_aud_ring_used(write_idx, read_idx);
}

static inline int32_t cb_aud_clamp_s32(int64_t v) {
  if (v > (int64_t)INT32_MAX) return INT32_MAX;
  if (v < (int64_t)INT32_MIN) return INT32_MIN;
  return (int32_t)v;
}

static inline int32_t cb_aud_mix_sample_s32(int32_t host, int32_t prev, uint32_t env_q15) {
  int64_t scaled_prev = ((int64_t)prev * (int64_t)env_q15) >> 15;
  return cb_aud_clamp_s32((int64_t)host + scaled_prev);
}

static inline uint32_t cb_aud_step_env_down(uint32_t env_q15) {
  return (env_q15 > CB_AUD_ENV_STEP) ? (env_q15 - CB_AUD_ENV_STEP) : 0u;
}

static inline uint32_t cb_aud_step_env_up(uint32_t env_q15) {
  uint32_t next = env_q15 + CB_AUD_ENV_STEP;
  return (next > CB_AUD_ENV_MAX) ? CB_AUD_ENV_MAX : next;
}

static inline int cb_aud_handle_matches_target(int card, int device, int stream,
                                               unsigned int access, int format,
                                               unsigned int rate, unsigned int channels) {
  if (stream != CB_AUD_ALSA_STREAM_PLAYBACK) return 0;
  if (card != 0 || device != 0) return 0;
  if (access != CB_AUD_ALSA_ACCESS_RW_INTER && access != CB_AUD_ALSA_ACCESS_RW_NONINTER) {
    return 0;
  }
  if (format != CB_AUD_ALSA_FORMAT_S32_LE) return 0;
  if (rate != CB_AUD_SAMPLE_RATE) return 0;
  if (channels < CB_AUD_CHANNELS || channels > CB_AUD_MAX_CHANNELS) return 0;
  return 1;
}

typedef struct CbAudCtrlSnap {
  uint32_t write_idx;
  uint32_t overlay_visible;
  uint32_t stream_active;
  uint32_t flush_req_gen;
  uint32_t producer_hb_seq;
} CbAudCtrlSnap;

static inline CbAudCtrlSnap cb_aud_capture_ctrl(const CbAudioShmHeader *hdr) {
  CbAudCtrlSnap s;
  s.write_idx = cb_aud_atomic_load_u32(&hdr->write_idx);
  s.overlay_visible = cb_aud_atomic_load_u32(&hdr->overlay_visible);
  s.stream_active = cb_aud_atomic_load_u32(&hdr->stream_active);
  s.flush_req_gen = cb_aud_atomic_load_u32(&hdr->flush_req_gen);
  s.producer_hb_seq = cb_aud_atomic_load_u32(&hdr->producer_hb_seq);
  return s;
}

/* Single pure RT DSP/ring-step function used by both interleaved/non-interleaved
 * hooks (with write_out=1) and partial-write replay (with write_out=0).
 * Never mutates host input buffers. Returns 1 if flush_ack_gen should be updated. */
static inline int cb_aud_mix_and_step_ch(const int32_t *ring,
                                         const CbAudCtrlSnap *ctrl,
                                         CbAudConsumerState *st,
                                         uint32_t *io_read_idx,
                                         const int32_t *in_interleaved,
                                         const int32_t *in_l,
                                         const int32_t *in_r,
                                         uint32_t frames,
                                         uint32_t channels,
                                         int32_t *out_interleaved,
                                         int32_t *out_l,
                                         int32_t *out_r,
                                         int write_out) {
  if (!ring || !ctrl || !st || !io_read_idx) return 0;
  const uint32_t ch = (channels >= CB_AUD_CHANNELS && channels <= CB_AUD_MAX_CHANNELS)
                          ? channels : CB_AUD_CHANNELS;
  const uint32_t write_snap = ctrl->write_idx;
  const uint32_t req_gen = ctrl->flush_req_gen;
  const uint32_t vis = ctrl->overlay_visible;
  const uint32_t stream_act = ctrl->stream_active;
  const uint32_t hb = ctrl->producer_hb_seq;
  int flush_acked = 0;

  if (!st->hb_initialized) {
    st->hb_initialized = 1u;
    st->last_hb_seq = hb;
    st->hb_stale_frames = 0u;
  } else if (hb != st->last_hb_seq) {
    st->last_hb_seq = hb;
    st->hb_stale_frames = 0u;
  }

  for (uint32_t i = 0u; i < frames; ++i) {
    if (st->hb_stale_frames < UINT32_MAX - 1u && hb == st->last_hb_seq) {
      st->hb_stale_frames += 1u;
    }

    const int flushing = (req_gen != st->local_flush_ack);
    const int healthy = (vis != 0u) && (st->hb_stale_frames < CB_AUD_HB_TIMEOUT_FRAMES);

    if (flushing) {
      st->env_q15 = cb_aud_step_env_down(st->env_q15);
      if (st->env_q15 == 0u) {
        *io_read_idx = write_snap;
        st->in_underrun = 0u;
        st->local_flush_ack = req_gen;
        flush_acked = 1;
      }
    } else if (!healthy) {
      st->env_q15 = cb_aud_step_env_down(st->env_q15);
    } else {
      const uint32_t avail = cb_aud_ring_used(write_snap, *io_read_idx);
      if (avail == 0u) {
        if (st->env_q15 > 0u && !st->in_underrun && stream_act != 0u) {
          st->underrun_events += 1u;
          st->in_underrun = 1u;
        }
        st->env_q15 = cb_aud_step_env_down(st->env_q15);
      } else if (st->in_underrun && avail < CB_AUD_REARM_FRAMES && stream_act != 0u) {
        st->env_q15 = cb_aud_step_env_down(st->env_q15);
      } else {
        st->in_underrun = 0u;
        st->env_q15 = cb_aud_step_env_up(st->env_q15);
        const uint32_t idx = (*io_read_idx) & CB_AUD_RING_MASK;
        st->last_l = ring[(size_t)idx * 2u];
        st->last_r = ring[(size_t)idx * 2u + 1u];
        *io_read_idx += 1u;
      }
    }

    if (write_out) {
      int32_t hl = 0;
      int32_t hr = 0;
      if (in_interleaved) {
        hl = in_interleaved[(size_t)i * ch];
        hr = in_interleaved[(size_t)i * ch + 1u];
      } else if (in_l && in_r) {
        hl = in_l[i];
        hr = in_r[i];
      }
      const int32_t ml = cb_aud_mix_sample_s32(hl, st->last_l, st->env_q15);
      const int32_t mr = cb_aud_mix_sample_s32(hr, st->last_r, st->env_q15);
      if (out_interleaved) {
        out_interleaved[(size_t)i * ch] = ml;
        out_interleaved[(size_t)i * ch + 1u] = mr;
        for (uint32_t c = 2u; c < ch; ++c) {
          out_interleaved[(size_t)i * ch + c] =
              in_interleaved ? in_interleaved[(size_t)i * ch + c] : 0;
        }
      } else if (out_l && out_r) {
        out_l[i] = ml;
        out_r[i] = mr;
      }
    }
  }

  return flush_acked;
}

static inline int cb_aud_mix_and_step(const int32_t *ring,
                                      const CbAudCtrlSnap *ctrl,
                                      CbAudConsumerState *st,
                                      uint32_t *io_read_idx,
                                      const int32_t *in_interleaved,
                                      const int32_t *in_l,
                                      const int32_t *in_r,
                                      uint32_t frames,
                                      int32_t *out_interleaved,
                                      int32_t *out_l,
                                      int32_t *out_r,
                                      int write_out) {
  return cb_aud_mix_and_step_ch(ring, ctrl, st, io_read_idx,
                                in_interleaved, in_l, in_r, frames,
                                CB_AUD_CHANNELS, out_interleaved, out_l, out_r,
                                write_out);
}

#ifdef __cplusplus
}
#endif

#endif /* CRATEBRIDGE_AUDIO_SHM_PROTO_H */
