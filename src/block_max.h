/* block_max.h — blocks of a version 3 container.
 *
 * Version 2 ties a file to one codec. In version 3 every block starts with a
 * byte naming the method that produced it, and the encoder keeps whichever of
 * the suitable ones came out smallest. The slow context-mixing methods live
 * here, and so does the promise that asking for them can never do worse than
 * storing the block. */
#ifndef PP_BLOCK_MAX_H
#define PP_BLOCK_MAX_H

#include <stdint.h>
#include <stddef.h>
#include "codec_lz.h"
#include "codec_vid.h"

#define CODEC_TS   1
#define CODEC_LZ   2
#define CODEC_VID  3
#define CODEC_MP3  4
#define CODEC_JPG  5           /* these two differ in name only: codec_pack.h */
#define CODEC_ZIP  6

void bm_init(void);                           /* idempotent; call before threads */
static inline size_t bm_max_size(size_t n) { return n + 1; }

/* `vs` is the vid scratch, needed for CODEC_VID only. `cols` is for CODEC_TS:
 * the columns the numbers are rows of, or 1. `threads` may work on one block.
 * Returns bytes written, at most n + 1, or 0 if memory ran out. */
size_t bm_encode(int codec, const uint8_t *in, size_t n, const vid_geom_t *g,
                 vid_scratch_t *vs, int cols, uint8_t *out, size_t cap, int threads);

/* Decodes exactly n bytes. 0 on success, -1 on malformed input. */
int bm_decode(int codec, const uint8_t *in, size_t inlen, uint8_t *out, size_t n,
              const vid_geom_t *g, int threads);

#endif /* PP_BLOCK_MAX_H */
