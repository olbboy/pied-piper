/* codec_lz.h — Phase 2: general-purpose byte codec.
 * LZSS (64KB window, match len 3..130, hash-chain search) + canonical Huffman
 * over a 384-symbol alphabet (256 literals + 128 match lengths), 16-bit raw
 * offsets. Per-block raw fallback guarantees bounded expansion on
 * incompressible input. Blocks are self-contained (middle-out property). */
#ifndef PP_CODEC_LZ_H
#define PP_CODEC_LZ_H

#include <stdint.h>
#include <stddef.h>

/* +1 type byte; raw fallback caps expansion. */
static inline size_t lz_max_comp_size(size_t n) {
    return n + 16;
}

/* Returns compressed byte count (<= lz_max_comp_size(n)), or 0 on error. */
size_t lz_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

/* Decode exactly n bytes. Returns 0 on success, -1 on malformed input. */
int lz_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n);

#endif /* PP_CODEC_LZ_H */
