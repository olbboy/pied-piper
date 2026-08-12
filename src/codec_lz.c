/* codec_lz.c — LZSS + canonical Huffman, deflate-inspired but simpler.
 *
 * Block payload layout:
 *   [u8 type]  0 = raw (verbatim copy), 1 = compressed
 *   type 1: [384 x 4-bit code lengths][token bitstream]
 *   token: huffman code; symbols 0..255 = literal byte,
 *          256..383 = match of length (sym-256)+3, followed by 16 raw offset bits
 */
#include "codec_lz.h"
#include "bitio.h"
#include "huffman.h"
#include <stdlib.h>
#include <string.h>

#define NSYM        384 /* == HUF_MAX_SYMS */
#define MAX_CODELEN HUF_MAX_CODELEN
#define MIN_MATCH   3
#define MAX_MATCH   130
#define MAX_OFFSET  65535
#define HASH_BITS   15
#define HASH_SIZE   (1u << HASH_BITS)
#define MAX_CHAIN   96

/* ---------------- LZSS tokenization ---------------- */

static inline uint32_t hash3(const uint8_t *p) {
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (v * 2654435761u) >> (32 - HASH_BITS);
}

static inline size_t match_len(const uint8_t *a, const uint8_t *b, size_t maxl) {
    size_t l = 0;
    while (l < maxl && a[l] == b[l]) l++;
    return l;
}

size_t lz_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (cap < n + 1) return 0;
    if (n == 0) { out[0] = 0; return 1; }

    uint16_t *syms = NULL, *offs = NULL;
    int32_t *head = NULL, *prev = NULL;
    uint8_t *tmp = NULL;
    size_t result = 0;

    syms = malloc(n * sizeof(uint16_t));
    offs = malloc(n * sizeof(uint16_t));
    head = malloc(HASH_SIZE * sizeof(int32_t));
    prev = malloc(n * sizeof(int32_t));
    size_t tmp_cap = 200 + n + n / 4 + 4096; /* header + generous bitstream room */
    tmp = malloc(tmp_cap);
    if (!syms || !offs || !head || !prev || !tmp) goto done;

    memset(head, -1, HASH_SIZE * sizeof(int32_t));

    size_t ntok = 0, noff = 0, pos = 0;
    while (pos < n) {
        size_t best_len = 0, best_off = 0;
        if (pos + MIN_MATCH <= n) {
            uint32_t h = hash3(in + pos);
            int32_t cand = head[h];
            int steps = 0;
            size_t maxl = n - pos < MAX_MATCH ? n - pos : MAX_MATCH;
            while (cand >= 0 && steps++ < MAX_CHAIN && pos - (size_t)cand <= MAX_OFFSET) {
                /* quick reject on the byte that would extend the best match */
                if (best_len == 0 || in[(size_t)cand + best_len] == in[pos + best_len]) {
                    size_t l = match_len(in + cand, in + pos, maxl);
                    if (l > best_len) {
                        best_len = l; best_off = pos - (size_t)cand;
                        if (l >= maxl) break;
                    }
                }
                cand = prev[cand];
            }
        }
        if (best_len >= MIN_MATCH) {
            syms[ntok++] = (uint16_t)(256 + (best_len - MIN_MATCH));
            offs[noff++] = (uint16_t)best_off;
            /* insert hash entries for covered positions */
            size_t end = pos + best_len;
            for (; pos < end && pos + MIN_MATCH <= n; pos++) {
                uint32_t h2 = hash3(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
            }
            pos = end;
        } else {
            syms[ntok++] = in[pos];
            if (pos + MIN_MATCH <= n) {
                uint32_t h2 = hash3(in + pos);
                prev[pos] = head[h2];
                head[h2] = (int32_t)pos;
            }
            pos++;
        }
    }

    /* frequencies → lengths → codes */
    uint32_t freq[NSYM] = {0};
    for (size_t i = 0; i < ntok; i++) freq[syms[i]]++;
    int len[NSYM];
    uint32_t code[NSYM];
    huf_lengths(freq, NSYM, len);
    huf_codes(len, NSYM, code);

    /* emit compressed stream into tmp */
    tmp[0] = 1;
    bw_t w;
    bw_init(&w, tmp + 1, tmp_cap - 1);
    for (int i = 0; i < NSYM; i++) bw_put(&w, (uint64_t)len[i], 4);
    size_t oi = 0;
    for (size_t i = 0; i < ntok; i++) {
        uint16_t s = syms[i];
        bw_put(&w, code[s], len[s]);
        if (s >= 256) bw_put(&w, offs[oi++], 16);
    }
    size_t comp = bw_flush(&w);

    if (comp == 0 || w.overflow || comp + 1 >= n + 1) {
        /* raw fallback: cheaper (or safer) than compressed form */
        out[0] = 0;
        memcpy(out + 1, in, n);
        result = n + 1;
    } else {
        memcpy(out, tmp, comp + 1);
        result = comp + 1;
    }

done:
    free(syms); free(offs); free(head); free(prev); free(tmp);
    return result;
}

/* ---------------- decoder ---------------- */

int lz_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n) {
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

    int len[NSYM];
    for (int i = 0; i < NSYM; i++) len[i] = (int)br_get(&r, 4);
    huf_dec_t dec;
    huf_dec_init(len, NSYM, &dec);

    size_t op = 0;
    while (op < n) {
        int sym = huf_dec_sym(&r, &dec);
        if (sym < 0) return -1;
        if (r.pos > r.len + 8) return -1; /* ran past end of stream */

        if (sym < 256) {
            out[op++] = (uint8_t)sym;
        } else {
            size_t mlen = (size_t)(sym - 256) + MIN_MATCH;
            size_t off = (size_t)br_get(&r, 16);
            if (off == 0 || off > op || op + mlen > n) return -1;
            for (size_t k = 0; k < mlen; k++, op++)
                out[op] = out[op - off]; /* overlap-safe byte copy */
        }
    }
    return 0;
}
