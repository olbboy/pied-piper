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

/* +1 type byte; raw fallback caps expansion. */
static inline size_t lz_max_comp_size(size_t n) {
    return n + 16;
}

typedef struct {
    size_t    cap;    /* largest block these buffers can serve */
    uint16_t *syms;   /* token stream (literal or length code) */
    uint32_t *offs;   /* match offsets, one per match token */
    uint32_t *lens;   /* match lengths, parallel to offs */
    int32_t  *head;   /* hash heads */
    int32_t  *prev;   /* hash chains */
    uint8_t  *tmp;    /* staging for the compressed form */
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
