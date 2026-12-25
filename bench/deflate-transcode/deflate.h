/* deflate.h — parse a DEFLATE stream into its exact token sequence, and put it
 * back together byte for byte.
 *
 * Why not just decompress and recompress? Because that is not lossless at the
 * FILE level. Reproducing a zip means reproducing its deflate bytes exactly,
 * and those depend on which encoder made them. Measured across 240 streams in
 * three real archives, stock zlib at every level and strategy reproduced 2.
 * So guessing the encoder is not enough by itself: either store where the guess
 * is wrong (not done here, see verify-roundtrip.c) or transcode the stream.
 *
 * Transcoding keeps deflate's parse (its literal/match decisions) and replaces
 * only the entropy layer. The hope was that an adaptive context-modelled range
 * coder would beat deflate's per-block Huffman codes by a wide margin; measured,
 * it is worth 1.010x.
 *
 * Two details that make exactness possible:
 *   The dynamic-block header is captured as raw bits and replayed verbatim,
 *   because the run-length encoding of its code lengths is itself ambiguous
 *   and guessing which form an encoder used would be another lost cause.
 *
 *   Length 258 has two legal codings, symbol 285 and symbol 284 with an extra
 *   field of 31. Tokens therefore record the SYMBOL, never the decoded length.
 */
#ifndef PP_DEFLATE_H
#define PP_DEFLATE_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define DFL_MAX_BITS   15
#define DFL_NLIT       288
#define DFL_NDIST      30
#define DFL_HDR_MAX    512     /* bytes of captured dynamic-block header */

/* ---------------- LSB-first bit reader ---------------- */

typedef struct {
    const uint8_t *buf;
    size_t len, pos;
    uint32_t bitbuf;
    int bitcnt;
    int error;
} dfl_br_t;

static inline void dfl_br_init(dfl_br_t *b, const uint8_t *buf, size_t len) {
    b->buf = buf; b->len = len; b->pos = 0; b->bitbuf = 0; b->bitcnt = 0; b->error = 0;
}

static inline int dfl_bits(dfl_br_t *b, int need) {
    uint32_t val = b->bitbuf;
    while (b->bitcnt < need) {
        if (b->pos >= b->len) { b->error = 1; return 0; }
        val |= (uint32_t)b->buf[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    b->bitbuf = val >> need;
    b->bitcnt -= need;
    return (int)(val & ((1u << need) - 1));
}

/* Bits consumed so far, counted from the start of the stream. */
static inline size_t dfl_br_bitpos(const dfl_br_t *b) {
    return b->pos * 8 - (size_t)b->bitcnt;
}

/* ---------------- LSB-first bit writer ---------------- */

typedef struct {
    uint8_t *buf;
    size_t cap, pos;
    uint32_t bitbuf;
    int bitcnt;
    int overflow;
} dfl_bw_t;

static inline void dfl_bw_init(dfl_bw_t *w, uint8_t *buf, size_t cap) {
    w->buf = buf; w->cap = cap; w->pos = 0; w->bitbuf = 0; w->bitcnt = 0; w->overflow = 0;
}

static inline void dfl_put(dfl_bw_t *w, uint32_t v, int n) {
    w->bitbuf |= (v & ((1u << n) - 1)) << w->bitcnt;
    w->bitcnt += n;
    while (w->bitcnt >= 8) {
        if (w->pos < w->cap) w->buf[w->pos++] = (uint8_t)(w->bitbuf & 0xFF);
        else w->overflow = 1;
        w->bitbuf >>= 8;
        w->bitcnt -= 8;
    }
}

/* A Huffman code travels most-significant bit first through an LSB-first stream. */
static inline void dfl_put_code(dfl_bw_t *w, uint16_t code, int len) {
    for (int i = len - 1; i >= 0; i--) dfl_put(w, (uint32_t)((code >> i) & 1), 1);
}

static inline size_t dfl_bw_flush(dfl_bw_t *w) {
    if (w->bitcnt > 0) {
        if (w->pos < w->cap) w->buf[w->pos++] = (uint8_t)(w->bitbuf & 0xFF);
        else w->overflow = 1;
        w->bitbuf = 0; w->bitcnt = 0;
    }
    return w->pos;
}

/* ---------------- canonical Huffman ---------------- */

typedef struct {
    int16_t count[DFL_MAX_BITS + 1];
    int16_t symbol[DFL_NLIT];
} dfl_huff_t;

static inline int dfl_build(dfl_huff_t *h, const uint8_t *lengths, int n) {
    for (int i = 0; i <= DFL_MAX_BITS; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    if (h->count[0] == n) return -1;                 /* no codes at all */

    int left = 1;
    for (int len = 1; len <= DFL_MAX_BITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;                     /* over-subscribed */
    }
    int16_t offs[DFL_MAX_BITS + 1];
    offs[1] = 0;
    for (int len = 1; len < DFL_MAX_BITS; len++) offs[len + 1] = offs[len] + h->count[len];
    for (int i = 0; i < n; i++) if (lengths[i]) h->symbol[offs[lengths[i]]++] = (int16_t)i;
    return 0;
}

static inline int dfl_decode_sym(dfl_br_t *b, const dfl_huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= DFL_MAX_BITS; len++) {
        code |= dfl_bits(b, 1);
        if (b->error) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

/* Canonical code values for a set of lengths, in the order deflate assigns. */
static inline void dfl_gen_codes(const uint8_t *lengths, int n, uint16_t *codes) {
    uint16_t bl_count[DFL_MAX_BITS + 1] = {0}, next[DFL_MAX_BITS + 2];
    for (int i = 0; i < n; i++) bl_count[lengths[i]]++;
    bl_count[0] = 0;
    uint16_t code = 0;
    for (int bits = 1; bits <= DFL_MAX_BITS; bits++) {
        code = (uint16_t)((code + bl_count[bits - 1]) << 1);
        next[bits] = code;
    }
    for (int i = 0; i < n; i++) codes[i] = lengths[i] ? next[lengths[i]]++ : 0;
}

/* ---------------- length and distance tables ---------------- */

static const uint16_t dfl_len_base[29] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint8_t dfl_len_extra[29] = {
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
};
static const uint16_t dfl_dist_base[30] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
    1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
};
static const uint8_t dfl_dist_extra[30] = {
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
};

/* The fixed tables of a BTYPE=01 block. */
static inline void dfl_fixed_lengths(uint8_t *lit, uint8_t *dist) {
    int i = 0;
    for (; i < 144; i++) lit[i] = 8;
    for (; i < 256; i++) lit[i] = 9;
    for (; i < 280; i++) lit[i] = 7;
    for (; i < 288; i++) lit[i] = 8;
    for (i = 0; i < DFL_NDIST; i++) dist[i] = 5;
}

#endif /* PP_DEFLATE_H */
