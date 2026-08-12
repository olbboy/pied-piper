/* codec_lz.c — LZSS with deflate-style length/distance coding.
 *
 * Two canonical Huffman tables per block:
 *   main[320] = 256 literals + 64 length codes (base + extra bits, 4..65538)
 *   dist[44]  = distance codes (base + extra bits, 1..2^21); window = block size
 *
 * Both length and distance are entropy-coded rather than stored raw. That
 * matters: the first version used a flat 16-bit offset and capped matches at
 * 130 bytes, which cost roughly 40% of the achievable ratio on raw video —
 * long uniform runs paid 16 bits per 130 bytes, and inter-frame repeats sat
 * beyond the 64 KB window entirely. Both limits were found by measurement.
 *
 * Block payload layout:
 *   [u8 type]  0 = raw (verbatim copy), 1 = compressed
 *   type 1: [320 x 4-bit lengths][44 x 4-bit lengths][token bitstream]
 */
#include "codec_lz.h"
#include "bitio.h"
#include "huffman.h"
#include <stdlib.h>
#include <string.h>

#define NLIT        256
#define NLEN        64  /* enough codes to reach MAX_MATCH; see lz_init */
#define NSYM        (NLIT + NLEN)   /* 320, within HUF_MAX_SYMS */
#define NDIST       44
#define MIN_MATCH   4               /* hash is 4-byte; shorter matches rarely pay */
#define MAX_MATCH   65538
#define HASH_BITS   16
#define HASH_SIZE   (1u << HASH_BITS)
/* Hash chains are polluted by short-distance repeats: inside a run of similar
 * bytes every position shares a hash, so the chain walks 1,2,3... and a chain
 * cap of 64 was exhausted before reaching the real long-range match. On raw
 * video (row stride 640) raising this to 128 moved the ratio from 86x to
 * 2017x, and got FASTER — longer matches mean fewer tokens. 256 leaves head-
 * room for wider strides at no measured cost. */
#define MAX_CHAIN   256
#define NICE_MATCH  512             /* stop searching once a match is this good */
#define MIN_CHAIN   8               /* floor used when the data yields no matches */
#define ADAPT_WINDOW 8192           /* positions between match-rate reassessments */

/* ---------------- length / distance code tables ---------------- */

static uint32_t len_base[NLEN], dist_base[NDIST];
static int      len_extra[NLEN], dist_extra[NDIST];
static uint32_t lz_len_cap;   /* longest match the length table can represent */
static uint32_t lz_dist_cap;  /* longest distance the distance table can represent */
static int      lz_tables_ready = 0;

void lz_init(void) {
    if (lz_tables_ready) return;
    len_base[0] = MIN_MATCH;
    for (int c = 0; c < NLEN; c++) {
        len_extra[c] = c < 8 ? 0 : (c >> 2) - 1;
        if (c) len_base[c] = len_base[c - 1] + (1u << len_extra[c - 1]);
    }
    dist_base[0] = 1;
    for (int c = 0; c < NDIST; c++) {
        dist_extra[c] = c < 4 ? 0 : (c >> 1) - 1;
        if (c) dist_base[c] = dist_base[c - 1] + (1u << dist_extra[c - 1]);
    }
    /* Never emit a length or distance the tables cannot round-trip: the extra
     * field is fixed-width, so an out-of-range value would silently truncate. */
    lz_len_cap = len_base[NLEN - 1] + (1u << len_extra[NLEN - 1]) - 1;
    if (lz_len_cap > MAX_MATCH) lz_len_cap = MAX_MATCH;
    lz_dist_cap = dist_base[NDIST - 1] + (1u << dist_extra[NDIST - 1]) - 1;
    lz_tables_ready = 1;
}

/* Largest code whose base does not exceed v (<=44 entries; a linear scan from
 * the top is fast and keeps the mapping obviously correct). */
static inline int code_for(uint32_t v, const uint32_t *base, int n) {
    int c = n - 1;
    while (c > 0 && base[c] > v) c--;
    return c;
}

/* ---------------- scratch lifecycle ---------------- */

int lz_scratch_init(lz_scratch_t *s, size_t max_block) {
    lz_init();
    memset(s, 0, sizeof *s);
    s->cap  = max_block;
    s->syms = malloc(max_block * sizeof(uint16_t));
    s->offs = malloc(max_block * sizeof(uint32_t));
    s->lens = malloc(max_block * sizeof(uint32_t));
    s->head = malloc(HASH_SIZE * sizeof(int32_t));
    s->prev = malloc(max_block * sizeof(int32_t));
    s->tmp  = malloc(400 + max_block + max_block / 4 + 4096);
    if (!s->syms || !s->offs || !s->lens || !s->head || !s->prev || !s->tmp) {
        lz_scratch_free(s);
        return -1;
    }
    return 0;
}

void lz_scratch_free(lz_scratch_t *s) {
    free(s->syms); free(s->offs); free(s->lens);
    free(s->head); free(s->prev); free(s->tmp);
    memset(s, 0, sizeof *s);
}

/* ---------------- LZSS tokenization ---------------- */

static inline uint32_t hash4(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return (v * 2654435761u) >> (32 - HASH_BITS);
}

static inline size_t match_len(const uint8_t *a, const uint8_t *b, size_t maxl) {
    size_t l = 0;
    while (l + 8 <= maxl) {          /* 8 bytes at a time, then a byte tail */
        uint64_t x, y;
        memcpy(&x, a + l, 8);
        memcpy(&y, b + l, 8);
        if (x != y) break;
        l += 8;
    }
    while (l < maxl && a[l] == b[l]) l++;
    return l;
}

size_t lz_encode(lz_scratch_t *sc, const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (cap < n + 1 || n > sc->cap) return 0;
    if (n == 0) { out[0] = 0; return 1; }

    uint16_t *syms = sc->syms;
    uint32_t *offs = sc->offs, *lens = sc->lens;
    int32_t  *head = sc->head, *prev = sc->prev;
    uint8_t  *tmp  = sc->tmp;
    size_t tmp_cap = 400 + sc->cap + sc->cap / 4 + 4096;

    memset(head, -1, HASH_SIZE * sizeof(int32_t));

    /* Adaptive chain length. A long walk pays for itself on structured data
     * (see MAX_CHAIN) but is pure waste on incompressible input, where every
     * candidate fails and the search still costs 256 probes per byte. Sample
     * the recent hit rate and fall back to a short chain when nothing matches. */
    int chain = MAX_CHAIN;
    size_t win_probes = 0, win_hits = 0;

    size_t ntok = 0, nmatch = 0, pos = 0;
    while (pos < n) {
        if (win_probes >= ADAPT_WINDOW) {
            chain = (win_hits * 20 < win_probes) ? MIN_CHAIN : MAX_CHAIN;
            win_probes = win_hits = 0;
        }
        size_t best_len = 0, best_off = 0;
        if (pos + 4 <= n) {
            uint32_t h = hash4(in + pos);
            int32_t cand = head[h];
            int steps = 0;
            win_probes++;
            size_t maxl = n - pos < lz_len_cap ? n - pos : lz_len_cap;
            while (cand >= 0 && steps++ < chain &&
                   pos - (size_t)cand <= lz_dist_cap) {
                /* reject early on the byte that would have to extend the best */
                if (best_len == 0 || in[(size_t)cand + best_len] == in[pos + best_len]) {
                    size_t l = match_len(in + cand, in + pos, maxl);
                    if (l > best_len) {
                        best_len = l;
                        best_off = pos - (size_t)cand;
                        if (l >= maxl || l >= NICE_MATCH) break;
                    }
                }
                cand = prev[cand];
            }
        }
        if (best_len >= MIN_MATCH) {
            win_hits++;
            syms[ntok++] = (uint16_t)(NLIT + code_for((uint32_t)best_len, len_base, NLEN));
            offs[nmatch] = (uint32_t)best_off;
            lens[nmatch] = (uint32_t)best_len;
            nmatch++;
            size_t end = pos + best_len;
            for (; pos < end; pos++) {
                if (pos + 4 > n) break;
                uint32_t h2 = hash4(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
            }
            pos = end;
        } else {
            syms[ntok++] = in[pos];
            if (pos + 4 <= n) {
                uint32_t h2 = hash4(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
            }
            pos++;
        }
    }

    uint32_t freq[NSYM] = {0}, dfreq[NDIST] = {0};
    for (size_t i = 0; i < ntok; i++) freq[syms[i]]++;
    for (size_t i = 0; i < nmatch; i++) dfreq[code_for(offs[i], dist_base, NDIST)]++;

    int len[NSYM], dlen[NDIST];
    uint32_t code[NSYM], dcode[NDIST];
    huf_lengths(freq, NSYM, len);
    huf_codes(len, NSYM, code);
    huf_lengths(dfreq, NDIST, dlen);
    huf_codes(dlen, NDIST, dcode);

    tmp[0] = 1;
    bw_t w;
    bw_init(&w, tmp + 1, tmp_cap - 1);
    for (int i = 0; i < NSYM; i++) bw_put(&w, (uint64_t)len[i], 4);
    for (int i = 0; i < NDIST; i++) bw_put(&w, (uint64_t)dlen[i], 4);

    size_t mi = 0;
    for (size_t i = 0; i < ntok; i++) {
        uint16_t s = syms[i];
        bw_put(&w, code[s], len[s]);
        if (s >= NLIT) {
            int lc = s - NLIT;
            bw_put(&w, lens[mi] - len_base[lc], len_extra[lc]);
            int dc = code_for(offs[mi], dist_base, NDIST);
            bw_put(&w, dcode[dc], dlen[dc]);
            bw_put(&w, offs[mi] - dist_base[dc], dist_extra[dc]);
            mi++;
        }
    }
    size_t comp = bw_flush(&w);

    if (comp == 0 || w.overflow || comp + 1 >= n + 1) {
        /* raw fallback: cheaper (or safer) than the compressed form */
        out[0] = 0;
        memcpy(out + 1, in, n);
        return n + 1;
    }
    memcpy(out, tmp, comp + 1);
    return comp + 1;
}

/* ---------------- decoder ---------------- */

int lz_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n) {
    lz_init();
    if (inlen < 1) return n == 0 ? 0 : -1;
    uint8_t type = in[0];

    if (type == 0) {
        if (inlen - 1 < n) return -1;
        memcpy(out, in + 1, n);
        return 0;
    }
    if (type != 1) return -1;

    br_t r;
    br_init(&r, in + 1, inlen - 1);

    int len[NSYM], dlen[NDIST];
    for (int i = 0; i < NSYM; i++) len[i] = (int)br_get(&r, 4);
    for (int i = 0; i < NDIST; i++) dlen[i] = (int)br_get(&r, 4);
    huf_dec_t dec, ddec;
    huf_dec_init(len, NSYM, &dec);
    huf_dec_init(dlen, NDIST, &ddec);

    size_t op = 0;
    while (op < n) {
        int sym = huf_dec_sym(&r, &dec);
        if (sym < 0) return -1;
        if (r.pos > r.len + 8) return -1; /* ran past the end of the stream */

        if (sym < NLIT) {
            out[op++] = (uint8_t)sym;
        } else {
            int lc = sym - NLIT;
            size_t mlen = len_base[lc] + (size_t)br_get(&r, len_extra[lc]);
            int dc = huf_dec_sym(&r, &ddec);
            if (dc < 0) return -1;
            size_t off = dist_base[dc] + (size_t)br_get(&r, dist_extra[dc]);
            if (off == 0 || off > op || op + mlen > n) return -1;
            for (size_t k = 0; k < mlen; k++, op++)
                out[op] = out[op - off]; /* overlap-safe byte copy */
        }
    }
    return 0;
}
