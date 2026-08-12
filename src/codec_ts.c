/* codec_ts.c — time-series float64 codec, two modes chosen per block:
 *
 *   INT mode  — when every value in the block is exactly m * 10^-k
 *               (k <= 7, |m| < 9e14): scale to int64, then delta or
 *               delta-of-delta (cheaper of the two, decided by measured
 *               bit cost), zigzag + prefix-bucket varint. This is what
 *               quantized SCADA/BMS/PMU telemetry actually looks like,
 *               and where XOR codecs waste bits (0.01 steps are not dyadic).
 *   XOR mode  — Gorilla-style XOR-of-previous fallback for everything else
 *               (full-precision floats, NaN/Inf, mixed content).
 *
 * INT-mode residuals are entropy-coded when that measurably wins: symbol =
 * min(zigzag, 255) through a canonical Huffman table (255 = escape + bucket
 * varint). Plain bucket varint is kept for blocks where the 128-byte table
 * would not pay for itself — chosen by exact bit cost, never by guess.
 *
 * Block header: 1 bit mode. INT: +3 bits k, +1 bit dod, +1 bit huff.
 * Blocks are self-contained — the middle-out property (parallel + random access).
 *
 * Bucket code for zigzagged residual z:
 *   '0'                  z == 0
 *   '10'    +  7 bits    z <= 0x7F
 *   '110'   + 12 bits    z <= 0xFFF
 *   '1110'  + 20 bits    z <= 0xFFFFF
 *   '11110' + 32 bits    z <= 0xFFFFFFFF
 *   '11111' + 64 bits    otherwise
 */
#include "codec_ts.h"
#include "bitio.h"
#include "huffman.h"
#include <string.h>
#include <math.h>
#include <stdlib.h>

#define TS_NSYM   256 /* residual symbols: zigzag 0..254 + 255 = escape */
#define TS_ESCAPE 255

static inline uint64_t f64_bits(double d) {
    uint64_t u; memcpy(&u, &d, sizeof u); return u;
}
static inline double bits_f64(uint64_t u) {
    double d; memcpy(&d, &u, sizeof d); return d;
}
static inline uint64_t zigzag(int64_t v) {
    return ((uint64_t)v << 1) ^ (uint64_t)(v >> 63);
}
static inline int64_t unzigzag(uint64_t z) {
    return (int64_t)(z >> 1) ^ -(int64_t)(z & 1);
}

/* ---------------- INT mode helpers ---------------- */

static const double POW10[8] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};

/* Try to represent all samples as m * 10^-k for the smallest k in 0..7.
 * Requires bit-exact reconstruction: (double)m / 10^k == original bits. */
static int detect_decimal(const double *s, size_t n, int64_t *m, int *k_out) {
    for (int k = 0; k <= 7; k++) {
        int ok = 1;
        for (size_t i = 0; i < n; i++) {
            double v = s[i];
            if (!isfinite(v) || fabs(v) > 9e14) { ok = 0; break; }
            double scaled = v * POW10[k];
            if (fabs(scaled) > 9.1e15) { ok = 0; break; }
            int64_t mi = llround(scaled);
            if (f64_bits((double)mi / POW10[k]) != f64_bits(v)) { ok = 0; break; }
            m[i] = mi;
        }
        if (ok) { *k_out = k; return 1; }
    }
    return 0;
}

static inline int bucket_bits(uint64_t z) {
    if (z == 0) return 1;
    if (z <= 0x7F) return 2 + 7;
    if (z <= 0xFFF) return 3 + 12;
    if (z <= 0xFFFFF) return 4 + 20;
    if (z <= 0xFFFFFFFFull) return 5 + 32;
    return 5 + 64;
}

static inline void bucket_put(bw_t *w, uint64_t z) {
    if (z == 0) { bw_putbit(w, 0); return; }
    if (z <= 0x7F) { bw_put(w, 0x2, 2); bw_put(w, z, 7); return; }
    if (z <= 0xFFF) { bw_put(w, 0x6, 3); bw_put(w, z, 12); return; }
    if (z <= 0xFFFFF) { bw_put(w, 0xE, 4); bw_put(w, z, 20); return; }
    if (z <= 0xFFFFFFFFull) { bw_put(w, 0x1E, 5); bw_put(w, z, 32); return; }
    bw_put(w, 0x1F, 5); bw_put(w, z, 64);
}

static inline uint64_t bucket_get(br_t *r) {
    if (br_getbit(r) == 0) return 0;
    if (br_getbit(r) == 0) return br_get(r, 7);
    if (br_getbit(r) == 0) return br_get(r, 12);
    if (br_getbit(r) == 0) return br_get(r, 20);
    if (br_getbit(r) == 0) return br_get(r, 32);
    return br_get(r, 64);
}

/* ---------------- encode ---------------- */

size_t ts_encode_f64(const double *samples, size_t n, uint8_t *out, size_t cap) {
    bw_t w;
    bw_init(&w, out, cap);
    if (n == 0) return bw_flush(&w);

    int64_t *m = malloc(n * sizeof(int64_t));
    int k = 0;
    int is_int = m ? detect_decimal(samples, n, m, &k) : 0;

    if (is_int) {
        /* choose delta vs delta-of-delta by exact bit cost */
        uint64_t cost_d = 0, cost_dd = 0;
        int64_t prev = m[0], pd = 0;
        for (size_t i = 1; i < n; i++) {
            int64_t d = m[i] - prev;
            cost_d += bucket_bits(zigzag(d));
            cost_dd += bucket_bits(zigzag(d - pd));
            pd = d;
            prev = m[i];
        }
        int use_dod = cost_dd < cost_d;

        /* residual stream (n-1 zigzag values) for the chosen scheme */
        int64_t m0_saved = m[0];
        uint64_t *zz = malloc((n > 1 ? n - 1 : 1) * sizeof(uint64_t));
        if (!zz) { free(m); return 0; }
        prev = m[0]; pd = 0;
        for (size_t i = 1; i < n; i++) {
            int64_t d = m[i] - prev;
            zz[i - 1] = zigzag(use_dod ? d - pd : d);
            pd = d;
            prev = m[i];
        }
        free(m);

        /* plain-bucket cost vs huffman cost (256-sym table = 1024 bits) */
        uint32_t freq[TS_NSYM] = {0};
        uint64_t cost_plain = 0, cost_escape_extra = 0;
        for (size_t i = 0; n > 1 && i < n - 1; i++) {
            cost_plain += bucket_bits(zz[i]);
            if (zz[i] < TS_ESCAPE) freq[zz[i]]++;
            else { freq[TS_ESCAPE]++; cost_escape_extra += bucket_bits(zz[i]); }
        }
        uint32_t freq_copy[TS_NSYM];
        memcpy(freq_copy, freq, sizeof freq);
        int len[TS_NSYM];
        huf_lengths(freq_copy, TS_NSYM, len);
        uint64_t cost_huf = TS_NSYM * 4 + cost_escape_extra;
        for (int s = 0; s < TS_NSYM; s++) cost_huf += (uint64_t)freq[s] * (uint64_t)len[s];
        int use_huf = cost_huf < cost_plain;

        bw_putbit(&w, 1);               /* mode = INT */
        bw_put(&w, (uint64_t)k, 3);
        bw_putbit(&w, use_dod);
        bw_putbit(&w, use_huf);
        bw_put(&w, (uint64_t)m0_saved, 64); /* first value raw */

        if (use_huf) {
            uint32_t code[TS_NSYM];
            huf_codes(len, TS_NSYM, code);
            for (int s = 0; s < TS_NSYM; s++) bw_put(&w, (uint64_t)len[s], 4);
            for (size_t i = 0; n > 1 && i < n - 1; i++) {
                int s = zz[i] < TS_ESCAPE ? (int)zz[i] : TS_ESCAPE;
                bw_put(&w, code[s], len[s]);
                if (s == TS_ESCAPE) bucket_put(&w, zz[i]);
            }
        } else {
            for (size_t i = 0; n > 1 && i < n - 1; i++) bucket_put(&w, zz[i]);
        }
        free(zz);
        return bw_flush(&w);
    }
    free(m);

    /* XOR fallback (Gorilla-style) */
    bw_putbit(&w, 0);                   /* mode = XOR */
    uint64_t prev = f64_bits(samples[0]);
    bw_put(&w, prev, 64);

    int prev_lead = -1, prev_trail = 0;
    for (size_t i = 1; i < n; i++) {
        uint64_t cur = f64_bits(samples[i]);
        uint64_t x = prev ^ cur;
        prev = cur;
        if (x == 0) { bw_putbit(&w, 0); continue; }
        bw_putbit(&w, 1);
        int lead = __builtin_clzll(x);
        int trail = __builtin_ctzll(x);
        if (lead > 31) lead = 31;
        if (prev_lead >= 0 && lead >= prev_lead && trail >= prev_trail) {
            bw_putbit(&w, 0);
            bw_put(&w, x >> prev_trail, 64 - prev_lead - prev_trail);
        } else {
            bw_putbit(&w, 1);
            int width = 64 - lead - trail;
            bw_put(&w, (uint64_t)lead, 5);
            bw_put(&w, (uint64_t)(width & 63), 6);
            bw_put(&w, x >> trail, width);
            prev_lead = lead;
            prev_trail = trail;
        }
    }
    return bw_flush(&w);
}

/* ---------------- decode ---------------- */

int ts_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n) {
    br_t r;
    br_init(&r, in, inlen);
    if (n == 0) return 0;

    if (br_getbit(&r) == 1) {           /* INT mode */
        int k = (int)br_get(&r, 3);
        int use_dod = br_getbit(&r);
        int use_huf = br_getbit(&r);
        int64_t prev = (int64_t)br_get(&r, 64); /* stream order: m0, then table */
        huf_dec_t dec;
        if (use_huf) {
            int len[TS_NSYM];
            for (int s = 0; s < TS_NSYM; s++) len[s] = (int)br_get(&r, 4);
            huf_dec_init(len, TS_NSYM, &dec);
        }
        out[0] = (double)prev / POW10[k];
        int64_t pd = 0;
        for (size_t i = 1; i < n; i++) {
            uint64_t z;
            if (use_huf) {
                int s = huf_dec_sym(&r, &dec);
                if (s < 0) return -1;
                z = (s == TS_ESCAPE) ? bucket_get(&r) : (uint64_t)s;
            } else {
                z = bucket_get(&r);
            }
            int64_t res = unzigzag(z);
            int64_t d = use_dod ? pd + res : res;
            prev += d;
            pd = d;
            out[i] = (double)prev / POW10[k];
        }
        return (r.pos > inlen + 8) ? -1 : 0;
    }

    /* XOR mode */
    uint64_t prev = br_get(&r, 64);
    out[0] = bits_f64(prev);
    int prev_lead = -1, prev_trail = 0;
    for (size_t i = 1; i < n; i++) {
        if (br_getbit(&r) == 0) { out[i] = bits_f64(prev); continue; }
        uint64_t x;
        if (br_getbit(&r) == 0) {
            if (prev_lead < 0) return -1;
            x = br_get(&r, 64 - prev_lead - prev_trail) << prev_trail;
        } else {
            int lead = (int)br_get(&r, 5);
            int w6 = (int)br_get(&r, 6);
            int width = (w6 == 0) ? 64 : w6;
            int trail = 64 - lead - width;
            if (trail < 0) return -1;
            x = br_get(&r, width) << trail;
            prev_lead = lead;
            prev_trail = trail;
        }
        prev ^= x;
        out[i] = bits_f64(prev);
    }
    return (r.pos > inlen + 8) ? -1 : 0;
}
