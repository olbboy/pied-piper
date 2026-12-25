/* codec_vidx.h — the slow, small form of a video block.
 *
 * Same frames, same motion search and same block independence as codec_vid.c.
 * What differs is everything after that: several predictors blended by how well
 * each has just been doing in this neighbourhood, and the leftover coded under
 * about twenty contexts at once instead of one. */
#ifndef PP_CODEC_VIDX_H
#define PP_CODEC_VIDX_H

#include "codec_vid.h"

/* n must be a whole number of frames. Returns compressed bytes, 0 on failure. */
size_t vidx_encode(const uint8_t *in, size_t n, const vid_geom_t *g,
                   uint8_t *out, size_t cap);

/* Decodes exactly n bytes. 0 on success, -1 on malformed input. */
int vidx_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n,
                const vid_geom_t *g);

#endif /* PP_CODEC_VIDX_H */
