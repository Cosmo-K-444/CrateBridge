/* Shared pure-C protocol between libcratebridge_dispswap.so (inside MPC) and
 * CrateBridge's OverlayBackend (separate out-of-process UI).
 *
 * Clean-room GPL-3.0 design modeled after OpenMPC's display-swap architecture
 * (open-mpc/plugin-manager shim/src/dispswap.c, src/pmframe.h, src/pmtouch.h)
 * with CrateBridge's own runtime dir (/run/cratebridge-page), magic ("CBR1"),
 * dynamic dimensions/rotation, and top-right Exit semantics (no hardcoded
 * bottom-right exit corner).
 */
#ifndef CRATEBRIDGE_DISPSWAP_PROTO_H
#define CRATEBRIDGE_DISPSWAP_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CB_DS_DIR          "/run/cratebridge-page"
#define CB_DS_OPENMPC_DIR  "/run/openmpc-page"
#define CB_DS_FRAME_FILE   "frame.raw"
#define CB_DS_SOCK_FILE    "input.sock"
#define CB_DS_OPEN_FILE    "open"
#define CB_DS_READY_FILE   "shim.ready"

#define CB_DS_MAGIC        0x31524243u  /* "CBR1" little-endian */
#define CB_DS_ABI_VERSION  1u
#define CB_DS_FRESH_S      3

/* Dirty-cell grid: 64x16 pixel cells covering up to 4096x2048 dynamically. */
#define CB_DS_CELL_W       64u
#define CB_DS_CELL_H       16u
#define CB_DS_MAX_COLS     64u
#define CB_DS_MAX_ROWS     128u
#define CB_DS_MAX_CELLS    (CB_DS_MAX_COLS * CB_DS_MAX_ROWS)

/* Header size = 64 + 8192*4 = 32832 bytes; align pixel base to 4096-byte page. */
#define CB_DS_PIXEL_OFFSET 36864u

typedef struct CbDsHeader {
  uint32_t magic;
  uint32_t abi_version;
  uint32_t width;        /* Upright logical width (e.g. 1280) */
  uint32_t height;       /* Upright logical height (e.g. 800) */
  uint32_t stride_px;    /* Logical row stride in XRGB8888 pixels (>= width) */
  uint32_t rotation;     /* 0, 90, 180, or 270 degrees CW (logical -> physical) */
  uint32_t cell_w;       /* CB_DS_CELL_W */
  uint32_t cell_h;       /* CB_DS_CELL_H */
  uint32_t grid_cols;    /* (width + cell_w - 1) / cell_w */
  uint32_t grid_rows;    /* (height + cell_h - 1) / cell_h */
  uint32_t pixel_offset; /* Byte offset from file start to XRGB8888 pixels */
  uint32_t frame_seq;    /* Incremented on flush; FUTEX_WAKE target */
  uint32_t client_pid;   /* Out-of-process UI PID */
  uint32_t qlink_bank_led; /* 0=unchanged, 1=Bank1 (CC 90=0x03), 2=Bank2 (CC 91=0x03), 3=Bank3 (CC 92=0x03) */
  uint32_t qlink_bank_seq; /* Monotonic bump when qlink_bank_led changes */
  uint32_t reserved;
  uint32_t cell_seq[CB_DS_MAX_CELLS];
} CbDsHeader;

enum CbDsMsgKind {
  CB_DS_MSG_TOUCH        = 1,
  CB_DS_MSG_MIDI         = 2,
  CB_DS_MSG_EXIT_REQUEST = 3,
};

typedef struct CbDsInputPacket {
  uint32_t magic;     /* CB_DS_MAGIC */
  uint32_t kind;      /* enum CbDsMsgKind */
  uint32_t a;         /* TOUCH: logical x; MIDI: byte count (<=64); EXIT: reason */
  uint32_t b;         /* TOUCH: logical y; MIDI: port tag (0=public, 1=private) */
  uint32_t c;         /* TOUCH: pressed (0/1) */
  uint8_t  data[64];  /* Forwarded RawMIDI bytes when kind == CB_DS_MSG_MIDI */
} CbDsInputPacket;

static inline uint32_t cb_ds_norm_rotation(uint32_t rot) {
  if (rot == 90u || rot == 180u || rot == 270u) return rot;
  return 0u;
}

/* Reject cursor planes (type == 2) and tiny FBs; accept full-screen PRIMARY (0),
 * OVERLAY (1), or drivers omitting "type" (-1). Live MPC One G2 hardware drives
 * its double-buffered 800x1280 screen plane with type == 1 (OVERLAY). */
static inline int cb_ds_plane_is_candidate(int ptype, uint32_t fb_w, uint32_t fb_h) {
  if (ptype == 2) return 0;
  if (fb_w < 320u || fb_h < 240u) return 0;
  return 1;
}

/* Latch the first valid full-screen non-cursor plane and avoid flapping between
 * multiple full-screen planes; switch only if a different plane covers a
 * strictly larger pixel area. */
static inline int cb_ds_should_latch_plane(uint32_t cur_plane_id,
                                           uint32_t cur_w, uint32_t cur_h,
                                           uint32_t cand_plane_id,
                                           uint32_t cand_w, uint32_t cand_h) {
  if (cur_plane_id == 0u || cur_plane_id == cand_plane_id) return 1;
  uint64_t cur_area = (uint64_t)cur_w * (uint64_t)cur_h;
  uint64_t cand_area = (uint64_t)cand_w * (uint64_t)cand_h;
  return (cand_area > cur_area) ? 1 : 0;
}

static inline size_t cb_ds_frame_bytes(uint32_t stride_px, uint32_t height) {
  return (size_t)CB_DS_PIXEL_OFFSET + (size_t)stride_px * (size_t)height * 4u;
}

static inline uint32_t cb_ds_atomic_inc_u32(uint32_t *ptr) {
#if defined(__GNUC__) || defined(__clang__)
  return __atomic_add_fetch(ptr, 1u, __ATOMIC_RELEASE);
#else
  return ++(*ptr);
#endif
}

static inline uint32_t cb_ds_atomic_load_u32(const uint32_t *ptr) {
#if defined(__GNUC__) || defined(__clang__)
  return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
#else
  return *ptr;
#endif
}

/* Maps upright logical coordinates (lx, ly) inside (log_w x log_h) onto the
 * physical framebuffer for rotation in {0, 90, 180, 270} degrees CW:
 *   0   : phys = (log_w, log_h), px = lx,              py = ly
 *   90  : phys = (log_h, log_w), px = log_h - 1 - ly,  py = lx
 *   180 : phys = (log_w, log_h), px = log_w - 1 - lx,  py = log_h - 1 - ly
 *   270 : phys = (log_h, log_w), px = ly,              py = log_w - 1 - lx
 * (270 matches the portrait-mounted MPC One G2 panel in drm_evdev.cpp.)
 */
static inline void cb_ds_logical_to_physical(uint32_t lx, uint32_t ly,
                                             uint32_t log_w, uint32_t log_h,
                                             uint32_t rotation,
                                             uint32_t *px, uint32_t *py) {
  uint32_t rot = cb_ds_norm_rotation(rotation);
  if (log_w == 0u || log_h == 0u) {
    *px = 0u;
    *py = 0u;
    return;
  }
  if (lx >= log_w) lx = log_w - 1u;
  if (ly >= log_h) ly = log_h - 1u;
  if (rot == 90u) {
    *px = (log_h - 1u) - ly;
    *py = lx;
  } else if (rot == 180u) {
    *px = (log_w - 1u) - lx;
    *py = (log_h - 1u) - ly;
  } else if (rot == 270u) {
    *px = ly;
    *py = (log_w - 1u) - lx;
  } else {
    *px = lx;
    *py = ly;
  }
}

/* Exact inverse of cb_ds_logical_to_physical(). */
static inline void cb_ds_physical_to_logical(uint32_t px, uint32_t py,
                                             uint32_t log_w, uint32_t log_h,
                                             uint32_t rotation,
                                             uint32_t *lx, uint32_t *ly) {
  uint32_t rot = cb_ds_norm_rotation(rotation);
  if (log_w == 0u || log_h == 0u) {
    *lx = 0u;
    *ly = 0u;
    return;
  }
  if (rot == 90u) {
    uint32_t x = py;
    uint32_t y = (px < log_h) ? ((log_h - 1u) - px) : 0u;
    *lx = (x < log_w) ? x : (log_w - 1u);
    *ly = y;
  } else if (rot == 180u) {
    *lx = (px < log_w) ? ((log_w - 1u) - px) : 0u;
    *ly = (py < log_h) ? ((log_h - 1u) - py) : 0u;
  } else if (rot == 270u) {
    uint32_t x = (py < log_w) ? ((log_w - 1u) - py) : 0u;
    uint32_t y = px;
    *lx = x;
    *ly = (y < log_h) ? y : (log_h - 1u);
  } else {
    *lx = (px < log_w) ? px : (log_w - 1u);
    *ly = (py < log_h) ? py : (log_h - 1u);
  }
}

static inline void cb_ds_mark_dirty(CbDsHeader *hdr, int x1, int y1, int x2, int y2) {
  if (!hdr || hdr->width == 0u || hdr->height == 0u) return;
  if (x2 < 0 || y2 < 0) return;
  uint32_t cw = hdr->cell_w ? hdr->cell_w : CB_DS_CELL_W;
  uint32_t ch = hdr->cell_h ? hdr->cell_h : CB_DS_CELL_H;
  uint32_t cols = hdr->grid_cols;
  uint32_t rows = hdr->grid_rows;
  if (cols > CB_DS_MAX_COLS) cols = CB_DS_MAX_COLS;
  if (rows > CB_DS_MAX_ROWS) rows = CB_DS_MAX_ROWS;
  if (cols == 0u || rows == 0u) return;

  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if ((uint32_t)x2 >= hdr->width) x2 = (int)hdr->width - 1;
  if ((uint32_t)y2 >= hdr->height) y2 = (int)hdr->height - 1;
  if (x1 > x2 || y1 > y2) return;

  uint32_t c0 = (uint32_t)x1 / cw;
  uint32_t c1 = (uint32_t)x2 / cw;
  uint32_t r0 = (uint32_t)y1 / ch;
  uint32_t r1 = (uint32_t)y2 / ch;
  if (c1 >= cols) c1 = cols - 1u;
  if (r1 >= rows) r1 = rows - 1u;

  for (uint32_t r = r0; r <= r1; ++r) {
    for (uint32_t c = c0; c <= c1; ++c) {
      cb_ds_atomic_inc_u32(&hdr->cell_seq[r * cols + c]);
    }
  }
}

static inline void cb_ds_mark_all_dirty(CbDsHeader *hdr) {
  if (!hdr || hdr->width == 0u || hdr->height == 0u) return;
  cb_ds_mark_dirty(hdr, 0, 0, (int)hdr->width - 1, (int)hdr->height - 1);
  cb_ds_atomic_inc_u32(&hdr->frame_seq);
}

/* Copies one dirty logical rectangle [x0..x1) x [y0..y1) into a physical XRGB8888
 * framebuffer using contiguous row copies (friendly to write-combined DRM mmaps). */
static inline void cb_ds_copy_cell_rotated(const uint32_t *src_base,
                                           uint32_t src_stride_px,
                                           uint32_t log_w, uint32_t log_h,
                                           uint32_t x0, uint32_t y0,
                                           uint32_t x1, uint32_t y1,
                                           uint32_t rotation,
                                           uint32_t *dst_base,
                                           uint32_t dst_pitch_px,
                                           uint32_t phys_w, uint32_t phys_h,
                                           size_t dst_size_px) {
  if (!src_base || !dst_base || x0 >= x1 || y0 >= y1) return;
  if (x1 > log_w) x1 = log_w;
  if (y1 > log_h) y1 = log_h;
  if (x0 >= x1 || y0 >= y1) return;

  uint32_t rot = cb_ds_norm_rotation(rotation);
  uint32_t cw = x1 - x0;
  uint32_t ch = y1 - y0;
  uint32_t tmp[64];

  if (rot == 0u) {
    if (x0 >= phys_w) return;
    if (x1 > phys_w) cw = phys_w - x0;
    for (uint32_t ly = y0; ly < y1 && ly < phys_h; ++ly) {
      size_t doff = (size_t)ly * dst_pitch_px + x0;
      if (doff + cw > dst_size_px) break;
      const uint32_t *srow = src_base + (size_t)ly * src_stride_px + x0;
      uint32_t *drow = dst_base + doff;
      for (uint32_t i = 0u; i < cw; ++i) drow[i] = srow[i];
    }
    return;
  }

  if (rot == 180u && cw <= 64u) {
    uint32_t px0 = (log_w - x1);
    if (px0 >= phys_w || px0 + cw > phys_w) return;
    for (uint32_t ly = y0; ly < y1; ++ly) {
      uint32_t py = (log_h - 1u) - ly;
      if (py >= phys_h) continue;
      size_t doff = (size_t)py * dst_pitch_px + px0;
      if (doff + cw > dst_size_px) continue;
      const uint32_t *srow = src_base + (size_t)ly * src_stride_px;
      for (uint32_t i = 0u; i < cw; ++i) tmp[i] = srow[x1 - 1u - i];
      uint32_t *drow = dst_base + doff;
      for (uint32_t i = 0u; i < cw; ++i) drow[i] = tmp[i];
    }
    return;
  }

  if (rot == 270u && ch <= 64u) {
    if (y0 >= phys_w || y1 > phys_w) return;
    for (uint32_t lx = x0; lx < x1; ++lx) {
      uint32_t py = (log_w - 1u) - lx;
      if (py >= phys_h) continue;
      size_t doff = (size_t)py * dst_pitch_px + y0;
      if (doff + ch > dst_size_px) continue;
      for (uint32_t i = 0u; i < ch; ++i) {
        tmp[i] = src_base[(size_t)(y0 + i) * src_stride_px + lx];
      }
      uint32_t *drow = dst_base + doff;
      for (uint32_t i = 0u; i < ch; ++i) drow[i] = tmp[i];
    }
    return;
  }

  if (rot == 90u && ch <= 64u) {
    uint32_t px0 = log_h - y1;
    if (px0 >= phys_w || px0 + ch > phys_w) return;
    for (uint32_t lx = x0; lx < x1; ++lx) {
      if (lx >= phys_h) continue;
      size_t doff = (size_t)lx * dst_pitch_px + px0;
      if (doff + ch > dst_size_px) continue;
      for (uint32_t i = 0u; i < ch; ++i) {
        tmp[i] = src_base[(size_t)(y1 - 1u - i) * src_stride_px + lx];
      }
      uint32_t *drow = dst_base + doff;
      for (uint32_t i = 0u; i < ch; ++i) drow[i] = tmp[i];
    }
    return;
  }

  /* Generic fallback for oversized cells. */
  for (uint32_t ly = y0; ly < y1; ++ly) {
    const uint32_t *srow = src_base + (size_t)ly * src_stride_px;
    for (uint32_t lx = x0; lx < x1; ++lx) {
      uint32_t px = 0u, py = 0u;
      cb_ds_logical_to_physical(lx, ly, log_w, log_h, rot, &px, &py);
      if (px < phys_w && py < phys_h) {
        size_t doff = (size_t)py * dst_pitch_px + px;
        if (doff < dst_size_px) dst_base[doff] = srow[lx];
      }
    }
  }
}

#ifdef __cplusplus
}
#endif

#endif /* CRATEBRIDGE_DISPSWAP_PROTO_H */
