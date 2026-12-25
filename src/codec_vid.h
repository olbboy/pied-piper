/* codec_vid.h — lossless codec for raw planar video (Y4M / raw YUV).
 *
 * A block is a whole group of frames, so block independence still holds: any
 * block decodes without its neighbours, which keeps both the parallel pipeline
 * and random access to any group. Inside a block, each frame picks its own
 * prediction mode, so a static scene still exploits frame-to-frame redundancy
 * without any cross-block reference. */
#ifndef PP_CODEC_VID_H
#define PP_CODEC_VID_H

#include <stdint.h>
#include <stddef.h>
#include "codec_lz.h"
#include "rangecoder.h"

#define VID_MAX_FRAMES 4096   /* frames per block; bounds the mode array */
#define VID_MB_SIZE    16     /* motion-compensation block, luma pixels */
#define VID_MV_RANGE   16     /* motion search half-range, luma pixels */

/* Vectors are stored in HALF-PEL units: +-16 pixels is +-32 here, well inside
 * int8. Real motion rarely lands on a whole pixel, and interpolating the
 * reference to the half grid removes the edge a whole-pixel vector leaves. */
/* Residual contexts. With Huffman each context cost a transmitted code-length
 * table, which capped the useful count at 8. An adaptive model transmits
 * nothing, so the only cost is memory and dilution, and the grid can be much
 * finer: 16 activity levels crossed with luma vs chroma. */
#define VID_NACT       16
#define VID_NCTX       (VID_NACT * 2)       /* activity x luma/chroma */

typedef struct { int8_t dx, dy; } vid_mv_t;

typedef struct {
    int w, h;      /* luma plane */
    int cw, ch;    /* chroma plane; 0 x 0 for monochrome */
} vid_geom_t;

static inline size_t vid_frame_bytes(const vid_geom_t *g) {
    return (size_t)g->w * g->h + 2 * (size_t)g->cw * g->ch;
}

/* +1 type byte; the raw fallback caps expansion exactly as the lz codec does. */
static inline size_t vid_max_comp_size(size_t n) { return n + 32; }

/* One adaptive model per block. Reset for every block, which is what keeps
 * blocks independent and the middle-out property intact. */
typedef struct {
    rc_prob_t is_run[VID_NCTX];        /* zero run or literal residual */
    rc_prob_t lit[VID_NCTX][256];      /* 8-bit tree over residual bytes */
    rc_prob_t runc[VID_NCTX][64];      /* 6-bit tree over run codes */
    rc_prob_t mv[256];                 /* 8-bit tree over zigzagged vectors */
    rc_prob_t mode[4];                 /* 2-bit tree over frame modes */
} vid_model_t;

typedef struct {
    size_t   cap;
    uint8_t *res;   /* residual plane buffer, cap bytes */
    uint8_t *alt;   /* candidate residual for the mode decision, one frame */
    uint8_t *tmp;   /* staging for the predicted form */
    vid_mv_t *mvs;  /* motion field for the block, one entry per macroblock */
    size_t    mv_cap;
    uint8_t  *mcres;/* candidate residual from motion compensation, one frame */
    uint8_t  *lzbuf;/* staging for the lz candidate, NULL when unused */
    lz_scratch_t lz;
    int      has_lz;
    vid_model_t *model;
    vid_model_t *pmodel;  /* throwaway model the price walk adapts, never coded */
} vid_scratch_t;

/* Builds the run-length code tables. Idempotent; call once before threads. */
void vid_init(void);

/* want_lz allocates the lz candidate buffers. They are only worth their weight
 * when a block holds a single frame: with two or more frames the temporal mode
 * already captures the static redundancy lz was there to find, and on a 5 GB
 * 1080p clip the candidate changed the output by 0.005% while costing 28x the
 * encode time and 3x the memory. */
int  vid_scratch_init(vid_scratch_t *s, size_t max_block, size_t max_frame, int want_lz);
void vid_scratch_free(vid_scratch_t *s);

/* n must be a whole number of frames. Returns compressed bytes, 0 on error. */
size_t vid_encode(vid_scratch_t *s, const uint8_t *in, size_t n,
                  const vid_geom_t *g, uint8_t *out, size_t cap);

/* Decodes exactly n bytes (a whole number of frames). 0 on success, -1 on
 * malformed input. Stateless apart from the shared tables. */
int vid_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n,
               const vid_geom_t *g);

/* The motion search on its own, for codec_vidx.c: one vector per macroblock, and
 * the previous frame moved along them. */
int    vid_mb_cols(const vid_geom_t *g);
size_t vid_mb_count(const vid_geom_t *g);
void   vid_motion_field(const uint8_t *cur, const uint8_t *prev,
                        const vid_geom_t *g, vid_mv_t *mvs);
void   vid_motion_predict(uint8_t *out, const uint8_t *prev,
                          const vid_geom_t *g, const vid_mv_t *mvs);

#endif /* PP_CODEC_VID_H */
