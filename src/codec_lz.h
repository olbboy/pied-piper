/* codec_lz.h — Phase 2: general-purpose byte codec.
 * LZSS (64KB window, match len 3..130, hash-chain search) + canonical Huffman
 * over a 384-symbol alphabet (256 literals + 128 match lengths), 16-bit raw
 * offsets. Per-block raw fallback guarantees bounded expansion on
 * incompressible input. Blocks are self-contained (middle-out property).
 *
 * Working buffers live in an lz_scratch_t owned by the caller — one per
 * worker thread, allocated once for the whole run rather than per block. */
#ifndef PP_CODEC_LZ_H
#define PP_CODEC_LZ_H

#include <stdint.h>
#include <stddef.h>
#include "rangecoder.h"

/* +1 type byte; raw fallback caps expansion. */
static inline size_t lz_max_comp_size(size_t n) {
    return n + 16;
}

/* Adaptive models, reset per block so blocks stay independent.
 * The literal context is the top LZ_LC bits of the previous byte, which is what
 * makes text and structured binary predictable; the match flag is conditioned
 * on whether the previous token was itself a match.
 *
 * A repeat flag lets a match reuse the previous distance without coding it at
 * all. Structured data returns to the same stride constantly - record rows,
 * pixel rows, repeated XML tags - and paying for that distance every time is
 * most of what separated this coder from LZMA. */
#define LZ_LC       4                  /* literal context bits */
#define LZ_NLITCTX  (1 << LZ_LC)

typedef struct {
    rc_prob_t is_match[2];
    rc_prob_t is_rep[2];               /* reuse of the previous distance */
    rc_prob_t lit[LZ_NLITCTX][256];
    rc_prob_t len[64];                 /* 6-bit tree over length codes */
    rc_prob_t dist[64];                /* 6-bit tree over distance codes */
    rc_prob_t align[16];               /* low 4 bits of a long distance */
} lz_model_t;

typedef struct {
    size_t    cap;    /* largest block these buffers can serve */
    int32_t  *head;   /* hash heads */
    int32_t  *prev;   /* hash chains */
    uint8_t  *tmp;    /* staging for the compressed form */
    lz_model_t *model;
} lz_scratch_t;

/* Builds the length/distance code tables. Idempotent; call once from the main
 * thread before any worker starts (lz_scratch_init and lz_decode also call it). */
void lz_init(void);

/* Returns 0 on success, -1 on allocation failure. */
int  lz_scratch_init(lz_scratch_t *s, size_t max_block);
void lz_scratch_free(lz_scratch_t *s);

/* Returns compressed byte count (<= lz_max_comp_size(n)), or 0 on error.
 * n must not exceed the scratch capacity. */
size_t lz_encode(lz_scratch_t *s, const uint8_t *in, size_t n, uint8_t *out, size_t cap);

/* Decode exactly n bytes. Returns 0 on success, -1 on malformed input.
 * Stateless — needs no scratch. */
int lz_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n);

#endif /* PP_CODEC_LZ_H */
