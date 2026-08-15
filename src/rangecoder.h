/* rangecoder.h — binary range coder with adaptive probabilities.
 *
 * The carry-handling and renormalisation follow the LZMA range coder, which is
 * the well-trodden formulation of this idea. Two properties matter here:
 *
 *   Fractional bits. A Huffman symbol costs at least one whole bit, so a
 *   residual that should cost 0.1 bits still costs 1. On predicted video the
 *   distribution is sharp enough that this floor is the dominant loss.
 *
 *   No table to transmit. Probabilities adapt as the block is coded, and the
 *   decoder adapts identically from the same data, so the per-block Huffman
 *   code-length tables disappear entirely.
 *
 * Probabilities are 11-bit, stored as uint16_t, updated by shifting a fifth of
 * the distance toward the observed outcome.
 */
#ifndef PP_RANGECODER_H
#define PP_RANGECODER_H

#include <stdint.h>
#include <stddef.h>

#define RC_TOP          (1u << 24)
#define RC_MODEL_BITS   11
#define RC_MODEL_TOTAL  (1u << RC_MODEL_BITS)
#define RC_MOVE_BITS    5

typedef uint16_t rc_prob_t;

static inline void rc_prob_init(rc_prob_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) p[i] = RC_MODEL_TOTAL / 2;
}

/* ---------------- encoder ---------------- */

typedef struct {
    uint8_t *buf;
    size_t   cap, pos;
    uint64_t low;
    uint32_t range;
    uint8_t  cache;
    uint64_t cache_size;
    int      overflow;
} rc_enc_t;

static inline void rc_enc_init(rc_enc_t *e, uint8_t *buf, size_t cap) {
    e->buf = buf; e->cap = cap; e->pos = 0;
    e->low = 0; e->range = 0xFFFFFFFFu;
    e->cache = 0; e->cache_size = 1; e->overflow = 0;
}

static inline void rc_shift_low(rc_enc_t *e) {
    if ((uint32_t)e->low < 0xFF000000u || (int)(e->low >> 32) != 0) {
        uint8_t temp = e->cache;
        do {
            if (e->pos < e->cap) e->buf[e->pos++] = (uint8_t)(temp + (uint8_t)(e->low >> 32));
            else e->overflow = 1;
            temp = 0xFF;
        } while (--e->cache_size != 0);
        e->cache = (uint8_t)((uint32_t)e->low >> 24);
    }
    e->cache_size++;
    e->low = (uint32_t)e->low << 8;
}

/* The one place a probability moves. Encoder, decoder and the price walk all go
 * through here, so a model can never adapt three slightly different ways. */
static inline void rc_prob_update(rc_prob_t *p, int bit) {
    if (bit) *p = (rc_prob_t)(*p - (*p >> RC_MOVE_BITS));
    else     *p = (rc_prob_t)(*p + ((RC_MODEL_TOTAL - *p) >> RC_MOVE_BITS));
}

static inline void rc_encode_bit(rc_enc_t *e, rc_prob_t *p, int bit) {
    uint32_t bound = (e->range >> RC_MODEL_BITS) * (uint32_t)(*p);
    if (!bit) {
        e->range = bound;
    } else {
        e->low += bound;
        e->range -= bound;
    }
    rc_prob_update(p, bit);
    while (e->range < RC_TOP) { e->range <<= 8; rc_shift_low(e); }
}

/* Equiprobable bits, MSB first: no model, no adaptation. */
static inline void rc_encode_direct(rc_enc_t *e, uint32_t v, int nbits) {
    while (nbits-- > 0) {
        e->range >>= 1;
        e->low += (uint64_t)(e->range) & (0u - (uint32_t)((v >> nbits) & 1));
        while (e->range < RC_TOP) { e->range <<= 8; rc_shift_low(e); }
    }
}

/* Symbol as a binary tree, MSB first. probs must hold (1 << nbits) entries;
 * index 0 is unused, which keeps the walk to a single shift-and-or. */
static inline void rc_encode_tree(rc_enc_t *e, rc_prob_t *probs, int nbits, uint32_t sym) {
    uint32_t m = 1;
    for (int i = nbits; i-- > 0;) {
        int bit = (int)((sym >> i) & 1);
        rc_encode_bit(e, &probs[m], bit);
        m = (m << 1) | (uint32_t)bit;
    }
}

static inline size_t rc_enc_flush(rc_enc_t *e) {
    for (int i = 0; i < 5; i++) rc_shift_low(e);
    return e->overflow ? 0 : e->pos;
}

/* ---------------- decoder ---------------- */

typedef struct {
    const uint8_t *buf;
    size_t   cap, pos;
    uint32_t range, code;
    int      overflow;
} rc_dec_t;

static inline uint8_t rc_getbyte(rc_dec_t *d) {
    if (d->pos < d->cap) return d->buf[d->pos++];
    d->overflow = 1;
    return 0;
}

static inline void rc_dec_init(rc_dec_t *d, const uint8_t *buf, size_t cap) {
    d->buf = buf; d->cap = cap; d->pos = 0; d->overflow = 0;
    d->range = 0xFFFFFFFFu; d->code = 0;
    rc_getbyte(d);                       /* the encoder's first cache byte is 0 */
    for (int i = 0; i < 4; i++) d->code = (d->code << 8) | rc_getbyte(d);
}

static inline int rc_decode_bit(rc_dec_t *d, rc_prob_t *p) {
    uint32_t bound = (d->range >> RC_MODEL_BITS) * (uint32_t)(*p);
    int bit;
    if (d->code < bound) {
        d->range = bound;
        bit = 0;
    } else {
        d->code -= bound;
        d->range -= bound;
        bit = 1;
    }
    rc_prob_update(p, bit);
    while (d->range < RC_TOP) { d->range <<= 8; d->code = (d->code << 8) | rc_getbyte(d); }
    return bit;
}

static inline uint32_t rc_decode_direct(rc_dec_t *d, int nbits) {
    uint32_t res = 0;
    while (nbits-- > 0) {
        d->range >>= 1;
        d->code -= d->range;
        uint32_t t = 0u - (d->code >> 31);
        d->code += d->range & t;
        res = (res << 1) + (t + 1);
        while (d->range < RC_TOP) { d->range <<= 8; d->code = (d->code << 8) | rc_getbyte(d); }
    }
    return res;
}

static inline uint32_t rc_decode_tree(rc_dec_t *d, rc_prob_t *probs, int nbits) {
    uint32_t m = 1;
    for (int i = 0; i < nbits; i++) m = (m << 1) | (uint32_t)rc_decode_bit(d, &probs[m]);
    return m - ((uint32_t)1 << nbits);
}

/* ---------------- prices ----------------
 * An optimal parse has to compare candidate encodings before committing to
 * one, which means asking what a bit would cost under the current model. The
 * answer is fractional, so prices are carried in sixteenths of a bit. */

#define RC_PRICE_SHIFT 4                  /* prices are in sixteenths of a bit */
#define RC_PRICE_IDX   2                  /* but the table is indexed finer */
#define RC_PRICE_SLOTS (RC_MODEL_TOTAL >> RC_PRICE_IDX)

extern uint32_t rc_price_tab[RC_PRICE_SLOTS + 1];

void rc_price_init(void);   /* idempotent; call before any pricing */

/* Indexed at four times the resolution of the price unit. A coarser table was
 * measured against exact logarithms on a real residual stream and came out 2.6%
 * low, because the logarithm is steep where a well-adapted model spends most of
 * its time. */
static inline uint32_t rc_bit_price(rc_prob_t p, int bit) {
    uint32_t idx = (uint32_t)(bit ? (RC_MODEL_TOTAL - p) : p) >> RC_PRICE_IDX;
    return rc_price_tab[idx];
}

static inline uint32_t rc_tree_price(const rc_prob_t *probs, int nbits, uint32_t sym) {
    uint32_t price = 0, m = 1;
    for (int i = nbits; i-- > 0;) {
        int bit = (int)((sym >> i) & 1);
        price += rc_bit_price(probs[m], bit);
        m = (m << 1) | (uint32_t)bit;
    }
    return price;
}

/* Equiprobable bits cost exactly one bit each. */
static inline uint32_t rc_direct_price(int nbits) {
    return (uint32_t)nbits << RC_PRICE_SHIFT;
}

/* Pricing a long walk rather than a handful of alternatives: the model has to
 * move as the walk proceeds, exactly as it would while encoding, or the price
 * is the price of a model that never learns anything. */
static inline uint32_t rc_bit_price_adapt(rc_prob_t *p, int bit) {
    uint32_t price = rc_bit_price(*p, bit);
    rc_prob_update(p, bit);
    return price;
}

static inline uint32_t rc_tree_price_adapt(rc_prob_t *probs, int nbits, uint32_t sym) {
    uint32_t price = 0, m = 1;
    for (int i = nbits; i-- > 0;) {
        int bit = (int)((sym >> i) & 1);
        price += rc_bit_price_adapt(&probs[m], bit);
        m = (m << 1) | (uint32_t)bit;
    }
    return price;
}

#endif /* PP_RANGECODER_H */
