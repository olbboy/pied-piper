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

#define VID_MAX_FRAMES 4096   /* frames per block; bounds the mode array */
#define VID_MB_SIZE    16     /* motion-compensation block, luma pixels */
#define VID_MV_RANGE   16     /* motion search half-range, luma pixels */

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

#endif /* PP_CODEC_VID_H */
