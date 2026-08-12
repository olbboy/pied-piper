/* bitio.h — MSB-first bit reader/writer over fixed-capacity buffers.
 * Writer: caller pre-allocates worst-case capacity; overflow is reported,
 * never silently truncated. Reader: bounded, returns zeros past end (callers
 * validate via sample counts + container CRC). */
#ifndef PP_BITIO_H
#define PP_BITIO_H

#include <stdint.h>
#include <stddef.h>

static inline uint64_t bio_mask(int n) {
    return n >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << n) - 1);
}

/* ---------------- writer ---------------- */

typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   len;    /* bytes fully emitted */
    uint64_t acc;    /* pending bits, right-aligned */
    int      nbits;  /* number of pending bits in acc (< 8 after each put) */
    int      overflow;
} bw_t;

static inline void bw_init(bw_t *w, uint8_t *buf, size_t cap) {
    w->buf = buf; w->cap = cap; w->len = 0; w->acc = 0; w->nbits = 0; w->overflow = 0;
}

static inline void bw_put(bw_t *w, uint64_t v, int n) {
    if (n <= 0) return;
    if (n > 32) {                     /* split to keep acc within 64 bits */
        bw_put(w, v >> 32, n - 32);
        n = 32;
    }
    w->acc = (w->acc << n) | (v & bio_mask(n));
    w->nbits += n;
    while (w->nbits >= 8) {
        if (w->len >= w->cap) { w->overflow = 1; return; }
        w->buf[w->len++] = (uint8_t)(w->acc >> (w->nbits - 8));
        w->nbits -= 8;
    }
}

static inline void bw_putbit(bw_t *w, int b) { bw_put(w, (uint64_t)(b & 1), 1); }

/* Flush trailing partial byte (zero-padded LSBs). Returns total bytes or 0 on overflow. */
static inline size_t bw_flush(bw_t *w) {
    if (w->nbits > 0) {
        if (w->len >= w->cap) { w->overflow = 1; return 0; }
        w->buf[w->len++] = (uint8_t)((w->acc << (8 - w->nbits)) & 0xFF);
        w->nbits = 0;
    }
    return w->overflow ? 0 : w->len;
}

/* ---------------- reader ---------------- */

typedef struct {
    const uint8_t *buf;
    size_t   len;
    size_t   pos;
    uint64_t acc;
    int      nbits;
} br_t;

static inline void br_init(br_t *r, const uint8_t *buf, size_t len) {
    r->buf = buf; r->len = len; r->pos = 0; r->acc = 0; r->nbits = 0;
}

static inline uint64_t br_get(br_t *r, int n) {
    if (n <= 0) return 0;
    if (n > 32) {
        uint64_t hi = br_get(r, n - 32);
        uint64_t lo = br_get(r, 32);
        return (hi << 32) | lo;
    }
    while (r->nbits < n) {
        uint8_t byte = (r->pos < r->len) ? r->buf[r->pos] : 0;
        r->pos++;
        r->acc = (r->acc << 8) | byte;
        r->nbits += 8;
    }
    uint64_t v = (r->acc >> (r->nbits - n)) & bio_mask(n);
    r->nbits -= n;
    return v;
}

static inline int br_getbit(br_t *r) { return (int)br_get(r, 1); }

#endif /* PP_BITIO_H */
