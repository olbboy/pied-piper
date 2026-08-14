/* codec_lz.c — LZSS with deflate-style length/distance coding.
 *
 * LZSS tokens (literal, or length + distance) go through an adaptive binary
 * range coder with contexts, in the manner of LZMA. Canonical Huffman was
 * measured against xz at an equal 1 MB window on unwrapped archive data and
 * lost by 40% (2.85x against 3.99x), which is the entropy layer, not the
 * window; the window itself was worth a further 18%. Huffman also had to ship
 * a code-length table in every block, which an adaptive model does not.
 *
 * Length codes cover 4..65538 and distance codes 1..2^21, both as a code plus
 * extra bits. An earlier version used a flat 16-bit offset and capped matches
 * at 130 bytes, which cost roughly 40% of the achievable ratio on raw video.
 *
 * Block payload layout:
 *   [u8 type]  0 = raw (verbatim copy), 1 = compressed
 *   type 1: one range-coded token stream
 */
#include "codec_lz.h"
#include "rangecoder.h"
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
    s->head = malloc(HASH_SIZE * sizeof(int32_t));
    s->prev = malloc(max_block * sizeof(int32_t));
    /* Coding is single-pass now, so the token arrays the two-pass Huffman
     * version needed (10 bytes per input byte) are gone. */
    s->tmp  = malloc(max_block + 8192);
    s->model = malloc(sizeof *s->model);
    if (!s->head || !s->prev || !s->tmp || !s->model) {
        lz_scratch_free(s);
        return -1;
    }
    return 0;
}

void lz_scratch_free(lz_scratch_t *s) {
    free(s->head); free(s->prev); free(s->tmp); free(s->model);
    memset(s, 0, sizeof *s);
}

/* ---------------- LZSS tokenization ---------------- */

static inline uint32_t hash4(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return (v * 2654435761u) >> (32 - HASH_BITS);
}

/* Long distances get their low four bits modelled rather than sent raw: strides
 * in structured data land on the same alignment over and over. */
static void encode_dist_extra(rc_enc_t *e, lz_model_t *m, uint32_t v, int nbits) {
    if (nbits <= 4) { rc_encode_direct(e, v, nbits); return; }
    rc_encode_direct(e, v >> 4, nbits - 4);
    rc_encode_tree(e, m->align, 4, v & 15);
}

static uint32_t decode_dist_extra(rc_dec_t *d, lz_model_t *m, int nbits) {
    if (nbits <= 4) return rc_decode_direct(d, nbits);
    uint32_t hi = rc_decode_direct(d, nbits - 4);
    return (hi << 4) | rc_decode_tree(d, m->align, 4);
}

/* Best match for the string at `pos`, walking the hash chain. Returns its
 * length (0 if none) and writes the distance to *off. */
static size_t find_match(const uint8_t *in, size_t n, size_t pos,
                         const int32_t *head, const int32_t *prev, int chain,
                         size_t *off);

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

/* Emitting straight into the range coder means one pass: no token arrays, and
 * no frequency pass before the coding pass. */
static size_t find_match(const uint8_t *in, size_t n, size_t pos,
                         const int32_t *head, const int32_t *prev, int chain,
                         size_t *off) {
    size_t best_len = 0;
    *off = 0;
    uint32_t h = hash4(in + pos);
    int32_t cand = head[h];
    int steps = 0;
    size_t maxl = n - pos < lz_len_cap ? n - pos : lz_len_cap;
    while (cand >= 0 && steps++ < chain && pos - (size_t)cand <= lz_dist_cap) {
        /* reject early on the byte that would have to extend the best */
        if (best_len == 0 || in[(size_t)cand + best_len] == in[pos + best_len]) {
            size_t l = match_len(in + cand, in + pos, maxl);
            if (l > best_len) {
                best_len = l;
                *off = pos - (size_t)cand;
                if (l >= maxl || l >= NICE_MATCH) break;
            }
        }
        cand = prev[cand];
    }
    return best_len;
}

size_t lz_encode(lz_scratch_t *sc, const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (cap < n + 1 || n > sc->cap) return 0;
    if (n == 0) { out[0] = 0; return 1; }

    int32_t *head = sc->head, *prev = sc->prev;
    lz_model_t *m = sc->model;
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));

    memset(head, -1, HASH_SIZE * sizeof(int32_t));

    sc->tmp[0] = 1;
    rc_enc_t e;
    rc_enc_init(&e, sc->tmp + 1, sc->cap + 8192 - 1);

    /* Adaptive chain length. A long walk pays for itself on structured data
     * (see MAX_CHAIN) but is pure waste on incompressible input, where every
     * candidate fails and the search still costs 256 probes per byte. Sample
     * the recent hit rate and fall back to a short chain when nothing matches. */
    int chain = MAX_CHAIN;
    size_t win_probes = 0, win_hits = 0;
    int after_match = 0;
    uint32_t rep0 = 0;               /* the distance the previous match used */
    size_t pos = 0;

    while (pos < n) {
        if (win_probes >= ADAPT_WINDOW) {
            chain = (win_hits * 20 < win_probes) ? MIN_CHAIN : MAX_CHAIN;
            win_probes = win_hits = 0;
        }
        size_t best_len = 0, best_off = 0;
        if (pos + 4 <= n) {
            win_probes++;
            best_len = find_match(in, n, pos, head, prev, chain, &best_off);
        }

        /* Lazy matching: a match starting one byte later may be longer, and a
         * literal plus the longer match can beat the shorter match outright.
         * Greedy parsing gives this up, and it is the largest remaining piece
         * of what separates a simple LZ from an optimal-parsing one. */
        if (best_len >= MIN_MATCH && best_len < NICE_MATCH && pos + 5 <= n) {
            size_t off2 = 0;
            size_t len2 = find_match(in, n, pos + 1, head, prev, chain, &off2);
            if (len2 > best_len) {
                rc_encode_bit(&e, &m->is_match[after_match], 0);
                rc_encode_tree(&e, m->lit[pos ? in[pos - 1] >> (8 - LZ_LC) : 0], 8, in[pos]);
                after_match = 0;
                uint32_t h2 = hash4(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
                pos++;
                continue;
            }
        }

        /* A match at the previous distance costs no distance code at all, so
         * take it whenever it is within a byte of the best candidate. */
        size_t rep_len = 0;
        if (rep0 && rep0 <= pos) {
            size_t maxl = n - pos < lz_len_cap ? n - pos : lz_len_cap;
            rep_len = match_len(in + pos - rep0, in + pos, maxl);
        }
        int use_rep = rep_len >= MIN_MATCH && rep_len + 1 >= best_len;
        if (use_rep) { best_len = rep_len; best_off = rep0; }

        if (best_len >= MIN_MATCH) {
            win_hits++;
            rc_encode_bit(&e, &m->is_match[after_match], 1);
            rc_encode_bit(&e, &m->is_rep[after_match], use_rep);
            int lc = code_for((uint32_t)best_len, len_base, NLEN);
            rc_encode_tree(&e, m->len, 6, (uint32_t)lc);
            rc_encode_direct(&e, (uint32_t)best_len - len_base[lc], len_extra[lc]);
            if (!use_rep) {
                int dc = code_for((uint32_t)best_off, dist_base, NDIST);
                rc_encode_tree(&e, m->dist, 6, (uint32_t)dc);
                encode_dist_extra(&e, m, (uint32_t)best_off - dist_base[dc], dist_extra[dc]);
                rep0 = (uint32_t)best_off;
            }
            after_match = 1;

            size_t end = pos + best_len;
            for (; pos < end; pos++) {
                if (pos + 4 > n) break;
                uint32_t h2 = hash4(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
            }
            pos = end;
        } else {
            rc_encode_bit(&e, &m->is_match[after_match], 0);
            rc_encode_tree(&e, m->lit[pos ? in[pos - 1] >> (8 - LZ_LC) : 0], 8, in[pos]);
            after_match = 0;
            if (pos + 4 <= n) {
                uint32_t h2 = hash4(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
            }
            pos++;
        }
    }

    size_t comp = rc_enc_flush(&e);
    if (comp == 0 || comp + 1 >= n + 1) {
        /* raw fallback: cheaper (or safer) than the compressed form */
        out[0] = 0;
        memcpy(out + 1, in, n);
        return n + 1;
    }
    memcpy(out, sc->tmp, comp + 1);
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

    lz_model_t *m = malloc(sizeof *m);
    if (!m) return -1;
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));

    rc_dec_t d;
    rc_dec_init(&d, in + 1, inlen - 1);

    size_t op = 0;
    int after_match = 0;
    uint32_t rep0 = 0;
    while (op < n) {
        if (d.overflow) { free(m); return -1; }
        if (!rc_decode_bit(&d, &m->is_match[after_match])) {
            out[op] = (uint8_t)rc_decode_tree(&d, m->lit[op ? out[op - 1] >> (8 - LZ_LC) : 0], 8);
            op++;
            after_match = 0;
            continue;
        }
        int is_rep = rc_decode_bit(&d, &m->is_rep[after_match]);
        int lc = (int)rc_decode_tree(&d, m->len, 6);
        if (lc >= NLEN) { free(m); return -1; }
        size_t mlen = len_base[lc] + (size_t)rc_decode_direct(&d, len_extra[lc]);
        size_t off;
        if (is_rep) {
            off = rep0;
        } else {
            int dc = (int)rc_decode_tree(&d, m->dist, 6);
            if (dc >= NDIST) { free(m); return -1; }
            off = dist_base[dc] + (size_t)decode_dist_extra(&d, m, dist_extra[dc]);
            rep0 = (uint32_t)off;
        }
        if (off == 0 || off > op || op + mlen > n) { free(m); return -1; }
        for (size_t k = 0; k < mlen; k++, op++)
            out[op] = out[op - off];      /* overlap-safe byte copy */
        after_match = 1;
    }
    int bad = d.overflow;
    free(m);
    return bad ? -1 : 0;
}
