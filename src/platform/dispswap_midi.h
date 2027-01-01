/* Pure-C RawMIDI interception & stripping state machine shared by
 * libcratebridge_dispswap.so and host unit tests.
 *
 * Guarantees while CrateBridge overlay is active:
 *   - Q-Links CC 16-19 and capacitive touch Notes 84-87 Note On (0x90, d2>0)
 *     are stripped from MPC and forwarded to CrateBridge.
 *   - Q-Link Note Off (0x80 or 0x90, d2==0) is ALWAYS passed through to MPC
 *     AND forwarded to CrateBridge so MPC never stays stuck on a touched knob.
 *   - Data wheel CC 100 (d2=1/127) and press notes 58/111 (d2>0) are stripped
 *     and forwarded to CrateBridge; press releases pass through cleanly.
 *   - Verified MPC One G2 buttons (notes 39=Full Level, 52=Menu exit default,
 *     0=Q-Link/Edit, 82=Play, 81=Stop): press & release are stripped from MPC
 *     and press is forwarded to CrateBridge (or triggers exit_requested=1).
 *   - Separate incoming vs emitted running status prevents stream corruption
 *     across stripped messages and split snd_rawmidi_read() calls.
 */
#ifndef CRATEBRIDGE_DISPSWAP_MIDI_H
#define CRATEBRIDGE_DISPSWAP_MIDI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CbDsMidiState {
  uint8_t in_status;
  uint8_t out_status;
  uint8_t data[2];
  uint8_t data_pos;
  uint8_t in_sysex;
  uint8_t qlink_held_mask; /* bits 0..3 correspond to Notes 84..87 intercepted Note On */
  uint8_t cur_msg_len;     /* actual input wire bytes of current message (incl. status if sent) */
  uint8_t sysex_len;       /* short SysEx capture buffer length for passive Diagnostics */
  uint8_t sysex_buf[24];   /* short SysEx capture buffer */
} CbDsMidiState;

typedef struct CbDsExitNotes {
  uint8_t notes[16];
  size_t count;
} CbDsExitNotes;

static inline void cb_ds_midi_init(CbDsMidiState *st) {
  if (!st) return;
  st->in_status = 0u;
  st->out_status = 0u;
  st->data[0] = 0u;
  st->data[1] = 0u;
  st->data_pos = 0u;
  st->in_sysex = 0u;
  st->qlink_held_mask = 0u;
  st->cur_msg_len = 0u;
  st->sysex_len = 0u;
}

static inline void cb_ds_parse_exit_notes(const char *env, CbDsExitNotes *cfg) {
  if (!cfg) return;
  cfg->count = 0u;
  if (!env || env[0] == '\0') {
    /* Verified Menu notes: 52 (0x34) MPC One G2, 123 (0x7B) MPC Live III.
     * Overridable via CRATEBRIDGE_EXIT_NOTES="n1,n2" or "none". */
    cfg->notes[0] = 52u;
    cfg->notes[1] = 123u;
    cfg->count = 2u;
    return;
  }
  if ((env[0] == 'n' || env[0] == 'N') &&
      (env[1] == 'o' || env[1] == 'O') &&
      (env[2] == 'n' || env[2] == 'N') &&
      (env[3] == 'e' || env[3] == 'E') && env[4] == '\0') {
    return;
  }
  const char *p = env;
  while (*p != '\0' && cfg->count < 16u) {
    if (*p >= '0' && *p <= '9') {
      unsigned v = 0u;
      while (*p >= '0' && *p <= '9') {
        v = v * 10u + (unsigned)(*p - '0');
        ++p;
      }
      if (v <= 127u) {
        cfg->notes[cfg->count++] = (uint8_t)v;
      }
    } else {
      ++p;
    }
  }
}

static inline int cb_ds_is_exit_note(const CbDsExitNotes *cfg, uint8_t note) {
  if (!cfg || cfg->count == 0u) return 0;
  for (size_t i = 0u; i < cfg->count; ++i) {
    if (cfg->notes[i] == note) return 1;
  }
  return 0;
}

static inline int cb_ds_buf_push(uint8_t *buf, size_t cap, size_t *len, uint8_t b) {
  if (*len >= cap) return 0;
  buf[(*len)++] = b;
  return 1;
}

static inline void cb_ds_emit_pass_msg(CbDsMidiState *st,
                                       uint8_t status,
                                       const uint8_t *data,
                                       size_t n_data,
                                       uint8_t *pass_buf,
                                       size_t pass_cap,
                                       size_t *pass_len) {
  if (st->out_status != status) {
    cb_ds_buf_push(pass_buf, pass_cap, pass_len, status);
    st->out_status = status;
  }
  for (size_t i = 0u; i < n_data; ++i) {
    cb_ds_buf_push(pass_buf, pass_cap, pass_len, data[i]);
  }
}

static inline void cb_ds_emit_fwd_msg(uint8_t status,
                                      const uint8_t *data,
                                      size_t n_data,
                                      uint8_t *fwd_buf,
                                      size_t fwd_cap,
                                      size_t *fwd_len) {
  cb_ds_buf_push(fwd_buf, fwd_cap, fwd_len, status);
  for (size_t i = 0u; i < n_data; ++i) {
    cb_ds_buf_push(fwd_buf, fwd_cap, fwd_len, data[i]);
  }
}

/* Emits synthetic Note Offs (0x80 <84+i> 0x00) for any Q-Link touch whose
 * Note On was stripped while CrateBridge was active. */
static inline void cb_ds_midi_release_held_qlinks(CbDsMidiState *st,
                                                  uint8_t *pass_buf,
                                                  size_t pass_cap,
                                                  size_t *pass_len) {
  if (!st || st->qlink_held_mask == 0u) return;
  for (uint8_t i = 0u; i < 4u; ++i) {
    if (st->qlink_held_mask & (uint8_t)(1u << i)) {
      /* Always emit explicit 0x80 status so synthetic releases work cleanly
       * even across snd_rawmidi_read() boundaries. */
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, 0x80u);
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, (uint8_t)(84u + i));
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, 0u);
      st->out_status = 0x80u;
    }
  }
  st->qlink_held_mask = 0u;
}

static inline void cb_ds_midi_filter_ex(CbDsMidiState *st,
                                        int active,
                                        const CbDsExitNotes *exit_notes,
                                        const uint8_t *in_buf,
                                        size_t in_len,
                                        uint8_t *pass_buf,
                                        size_t pass_cap,
                                        size_t *pass_len,
                                        uint8_t *fwd_buf,
                                        size_t fwd_cap,
                                        size_t *fwd_len,
                                        int *exit_requested,
                                        size_t *stripped_bytes) {
  *pass_len = 0u;
  *fwd_len = 0u;
  if (exit_requested) *exit_requested = 0;
  if (stripped_bytes) *stripped_bytes = 0u;
  if (!st || !in_buf || in_len == 0u) return;

  for (size_t i = 0u; i < in_len; ++i) {
    uint8_t b = in_buf[i];

    /* System real-time bytes pass straight through without disturbing running status. */
    if (b >= 0xF8u) {
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
      continue;
    }

    if (b == 0xF0u) {
      st->in_sysex = 1u;
      st->out_status = 0u;
      st->cur_msg_len = 0u;
      st->sysex_len = 0u;
      st->sysex_buf[st->sysex_len++] = b;
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
      continue;
    }
    if (st->in_sysex) {
      if (b == 0xF7u) {
        if (st->sysex_len < sizeof(st->sysex_buf)) {
          st->sysex_buf[st->sysex_len++] = b;
        } else {
          st->sysex_buf[sizeof(st->sysex_buf) - 1u] = b;
        }
        if (active && st->sysex_len >= 2u) {
          for (size_t k = 0u; k < (size_t)st->sysex_len; ++k) {
            cb_ds_buf_push(fwd_buf, fwd_cap, fwd_len, st->sysex_buf[k]);
          }
        }
        st->in_sysex = 0u;
        st->in_status = 0u;
        st->out_status = 0u;
        st->cur_msg_len = 0u;
        st->sysex_len = 0u;
        cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
        continue;
      }
      if (b & 0x80u) {
        /* Interrupted SysEx per MIDI spec. */
        st->in_sysex = 0u;
        st->in_status = 0u;
        st->out_status = 0u;
        st->cur_msg_len = 0u;
        st->sysex_len = 0u;
        if (b < 0xF0u) {
          st->in_status = b;
          st->data_pos = 0u;
          st->cur_msg_len = 1u;
          continue;
        }
        cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
        continue;
      }
      if (st->sysex_len < (uint8_t)(sizeof(st->sysex_buf) - 1u)) {
        st->sysex_buf[st->sysex_len++] = b;
      }
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
      continue;
    }

    if (b & 0x80u) {
      if (b < 0xF0u) {
        st->in_status = b;
        st->data_pos = 0u;
        st->cur_msg_len = 1u;
      } else {
        st->in_status = 0u;
        st->out_status = 0u;
        st->data_pos = 0u;
        st->cur_msg_len = 0u;
        cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
      }
      continue;
    }

    if (st->in_status == 0u) {
      /* Orphan data byte before any status byte: forward safely. */
      cb_ds_buf_push(pass_buf, pass_cap, pass_len, b);
      continue;
    }

    uint8_t msg_type = (uint8_t)(st->in_status & 0xF0u);
    size_t needed = (msg_type == 0xC0u || msg_type == 0xD0u) ? 1u : 2u;
    st->data[st->data_pos++] = b;
    st->cur_msg_len = (uint8_t)(st->cur_msg_len + 1u);
    if (st->data_pos < needed) continue;
    size_t msg_wire_bytes = (size_t)st->cur_msg_len;
    st->data_pos = 0u;
    st->cur_msg_len = 0u;

    uint8_t d1 = st->data[0];
    uint8_t d2 = (needed == 2u) ? st->data[1] : 0u;

    if (!active) {
      /* Pass everything through; clear held mask on any real Note Off. */
      if ((msg_type == 0x80u || (msg_type == 0x90u && d2 == 0u)) &&
          d1 >= 84u && d1 <= 87u) {
        st->qlink_held_mask &= (uint8_t)(~(1u << (d1 - 84u)));
      }
      cb_ds_emit_pass_msg(st, st->in_status, st->data, needed, pass_buf, pass_cap, pass_len);
      continue;
    }

    /* Active CrateBridge overlay routing: */
    if (msg_type == 0xB0u && d1 >= 16u && d1 <= 19u) {
      /* Q-Link 1-4 CC: intercept & strip from MPC. */
      if (stripped_bytes) *stripped_bytes += msg_wire_bytes;
      cb_ds_emit_fwd_msg(st->in_status, st->data, 2u, fwd_buf, fwd_cap, fwd_len);
      continue;
    }
    if (msg_type == 0x90u && d2 > 0u && d1 >= 84u && d1 <= 87u) {
      /* Capacitive touch Note On: intercept, track held, strip from MPC. */
      st->qlink_held_mask |= (uint8_t)(1u << (d1 - 84u));
      if (stripped_bytes) *stripped_bytes += msg_wire_bytes;
      cb_ds_emit_fwd_msg(st->in_status, st->data, 2u, fwd_buf, fwd_cap, fwd_len);
      continue;
    }
    if ((msg_type == 0x80u || (msg_type == 0x90u && d2 == 0u)) &&
        d1 >= 84u && d1 <= 87u) {
      /* Capacitive touch Note Off: forward AND ALWAYS pass through to MPC. */
      st->qlink_held_mask &= (uint8_t)(~(1u << (d1 - 84u)));
      cb_ds_emit_fwd_msg(st->in_status, st->data, 2u, fwd_buf, fwd_cap, fwd_len);
      cb_ds_emit_pass_msg(st, st->in_status, st->data, 2u, pass_buf, pass_cap, pass_len);
      continue;
    }
    if (msg_type == 0xB0u && d1 == 100u &&
        ((d2 >= 1u && d2 <= 63u) || (d2 >= 65u && d2 <= 127u))) {
      /* Data encoder turn (two's-complement relative 1..63 / 65..127): intercept & strip. */
      if (stripped_bytes) *stripped_bytes += msg_wire_bytes;
      cb_ds_emit_fwd_msg(st->in_status, st->data, 2u, fwd_buf, fwd_cap, fwd_len);
      continue;
    }
    if (msg_type == 0x90u && d2 > 0u && (d1 == 58u || d1 == 111u)) {
      /* Data wheel press (notes 58/111): normalize to 111 d2=127 for RawMidiInput
       * while stripping press from MPC (releases pass through cleanly). */
      uint8_t norm[2] = {111u, 127u};
      if (stripped_bytes) *stripped_bytes += msg_wire_bytes;
      cb_ds_emit_fwd_msg(0x90u, norm, 2u, fwd_buf, fwd_cap, fwd_len);
      continue;
    }
    if ((msg_type == 0x90u || msg_type == 0x80u) &&
        (d1 == 39u || d1 == 0u || d1 == 81u || d1 == 82u ||
         cb_ds_is_exit_note(exit_notes, d1))) {
      /* Verified MPC One G2 overlay buttons:
       *   39 (0x27) Full Level (Screenshot) — checked BEFORE pad range 36..51
       *   52 (0x34) Menu (default exit note, overridable via CRATEBRIDGE_EXIT_NOTES)
       *    0 (0x00) Q-Link / Edit (Bank 1/2 toggle in Stems)
       *   82 (0x52) Play
       *   81 (0x51) Stop
       * Swallow BOTH press and release from MPC so zero button events bleed through. */
      const int is_press = (msg_type == 0x90u && d2 > 0u);
      if (stripped_bytes) *stripped_bytes += msg_wire_bytes;
      if (cb_ds_is_exit_note(exit_notes, d1)) {
        if (is_press && exit_requested) *exit_requested = 1;
      } else if (is_press) {
        cb_ds_emit_fwd_msg(st->in_status, st->data, 2u, fwd_buf, fwd_cap, fwd_len);
      }
      continue;
    }

    /* Passively mirror ALL unmapped non-pad hardware MIDI messages (Note On, Note Off,
     * CC, Program Change, plus SysEx handled above) to CrateBridge Diagnostics while
     * passing them untouched to MPC. */
    if (((msg_type == 0x90u || msg_type == 0x80u) && (d1 < 36u || d1 > 51u)) ||
        msg_type == 0xB0u || msg_type == 0xC0u) {
      cb_ds_emit_fwd_msg(st->in_status, st->data, needed, fwd_buf, fwd_cap, fwd_len);
    }

    /* Everything else (pads, transport, releases, etc.) passes untouched. */
    cb_ds_emit_pass_msg(st, st->in_status, st->data, needed, pass_buf, pass_cap, pass_len);
  }
}

static inline void cb_ds_midi_filter(CbDsMidiState *st,
                                     int active,
                                     const CbDsExitNotes *exit_notes,
                                     const uint8_t *in_buf,
                                     size_t in_len,
                                     uint8_t *pass_buf,
                                     size_t pass_cap,
                                     size_t *pass_len,
                                     uint8_t *fwd_buf,
                                     size_t fwd_cap,
                                     size_t *fwd_len,
                                     int *exit_requested) {
  cb_ds_midi_filter_ex(st, active, exit_notes, in_buf, in_len,
                       pass_buf, pass_cap, pass_len,
                       fwd_buf, fwd_cap, fwd_len,
                       exit_requested, NULL);
}

#ifdef __cplusplus
}
#endif

#endif /* CRATEBRIDGE_DISPSWAP_MIDI_H */
