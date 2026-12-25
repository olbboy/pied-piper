/* jpg_parse.h — takes a JPEG apart into markers and coefficients, and puts it
 * back together byte for byte.
 *
 * Handles sequential and progressive Huffman JPEG with 8-bit samples: any
 * number of scans, any sampling, one to four components, restart markers. What
 * an encoder is free to choose and the coefficients do not reveal (padding
 * bits, where a run of empty blocks was cut) is noted in `side`.
 *
 * Nothing here trusts its input. The writer runs on decoded archives, which may
 * be hostile, and never writes past the length it is given. */
#ifndef PP_JPG_PARSE_H
#define PP_JPG_PARSE_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint8_t  ok;
    uint16_t code[256];        /* writing */
    uint8_t  len[256];         /* 0: the table has no code for this symbol */
    uint8_t  sym[256];         /* reading: canonical decoding */
    int32_t  maxcode[18];      /* first code past length l, left-aligned to 16 bits */
    int32_t  delta[17];
    uint16_t fast[512];        /* nine bits ahead: length << 8 | symbol, or 0 */
} jpg_huff_t;

typedef struct {
    int id, h, v, tq;
    int bw, bh;                /* blocks held, padding blocks included */
    int nw, nh;                /* blocks that carry image */
    int16_t *coef;             /* bw * bh * 64, row by row within a block */
    uint16_t q[64];            /* its quantiser, same order */
    int      hasq;
} jpg_comp_t;

typedef struct {
    int w, h, nc, prog, sof;
    int hmax, vmax, mx, my;    /* sampling maxima, MCUs across and down */
    jpg_comp_t c[4];
    uint16_t   qt[4][64];
    uint8_t    qok[4];
    jpg_huff_t dc[4], ac[4];
    int ri;                    /* restart interval in MCUs */
    /* current scan */
    int ns, sc[4], td[4], ta[4], ss, se, ah, al;
} jpg_t;

typedef struct { uint8_t *p; size_t n, cap; int bad; } jpg_buf_t;
void jpg_put(jpg_buf_t *b, const uint8_t *p, size_t n);
void jpg_put_num(jpg_buf_t *b, uint64_t v);                    /* seven bits a byte */
/* Returns 0 and moves *p, or -1 at the end. */
int  jpg_get_num(const uint8_t **p, const uint8_t *end, uint64_t *v);

extern const uint8_t jpg_zigzag[80];        /* position in the file -> row * 8 + column */

/* Reads a JPEG starting at in[0]. On success fills j (free it with jpg_free),
 * appends markers to `head` and encoder choices to `side`, and returns how many
 * bytes jpg_write is proven to reproduce, starting at in[0]. 0 if there is
 * nothing here to gain from. */
size_t jpg_read(jpg_t *j, const uint8_t *in, size_t n, jpg_buf_t *head, jpg_buf_t *side);

/* Dimensions, quantisers and room for coefficients, from the markers alone.
 * `limit` bounds the number of blocks. 0 on success. */
int  jpg_layout(jpg_t *j, const uint8_t *head, size_t nhead, size_t limit);
void jpg_free(jpg_t *j);

/* Most blocks an image may claim, given the size of the file it is in. */
static inline size_t jpg_block_limit(size_t n) {
    size_t m = (size_t)4 << 20;
    return n >= m / 8 ? m : n * 8 + 4096;
}

/* How many blocks it has. */
static inline size_t jpg_blocks(const jpg_t *j) {
    size_t n = 0;
    for (int i = 0; i < j->nc; i++) n += (size_t)j->c[i].bw * (size_t)j->c[i].bh;
    return n;
}

/* Rebuilds the first n bytes of the file into out. Returns how many it could. */
size_t jpg_write(jpg_t *j, const uint8_t *head, size_t nhead,
                 const uint8_t *side, size_t nside, uint8_t *out, size_t n);

#endif /* PP_JPG_PARSE_H */
