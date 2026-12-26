/* codec_ts.c — lossless float64 time-series codec.
 *
 * Telemetry is quantised at the sensor: a value reads 230.47, never
 * 230.4700000000000273. Recovering the integer behind the decimal turns a
 * float problem into an integer one, and integers a few units apart cost a few
 * bits instead of sixty-four.
 *
 * INT mode, taken whenever every sample survives the round trip through a
 * scaled int64:
 *   stride   difference against the same column one row back, not against the
 *            previous sample, because dumps interleave columns
 *   delta    or delta-of-delta, whichever measures cheaper
 *   coding   magnitude bucket through an adaptive binary range coder, with the
 *            previous bucket as context, then the bits under the leading one
 *
 * That was the first version. ts_grid.c looks further, for steps that are no
 * decimals and rounding on top of them, and is what a block is written with
 * unless the way above looks like the smaller one.
 *
 * XOR mode is the Gorilla scheme, for data that is not decimal-quantised.
 *
 * The range coder replaced canonical Huffman here for the same reasons it did
 * in the other two codecs: a Huffman symbol costs a whole bit, and a quiet
 * sensor emits nothing but zeros, which should cost almost nothing. It also
 * removes the 1024-bit code-length table that every block used to carry.
 */
#include "codec_ts.h"
#include "cm.h"
#include "rangecoder.h"
#include "ts_grid.h"
#include "ts_table.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

static const int ts_strides[TS_NSTRIDE] = {1, 2, 3, 4, 5, 6, 8, 10, 12, 16};

static inline uint64_t f64_bits(double d) {
    uint64_t u; memcpy(&u, &d, 8); return u;
}
static inline double bits_f64(uint64_t u) {
    double d; memcpy(&d, &u, 8); return d;
}
static inline uint64_t zigzag(int64_t v) {
    return ((uint64_t)v << 1) ^ (uint64_t)(v >> 63);
}
static inline int64_t unzigzag(uint64_t z) {
    return (int64_t)(z >> 1) ^ -(int64_t)(z & 1);
}

/* Differences of values near the ends of the range do not fit in 63 bits. They
 * wrap, which is harmless as long as it is defined: the decoder wraps back. */
static inline int64_t wsub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static inline int64_t wadd(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }

/* Magnitude bucket: 0 for zero, otherwise the number of significant bits. */
static inline int buck_of(uint64_t z) {
    return z ? 64 - __builtin_clzll(z) : 0;
}

/* ---------------- decimal detection ---------------- */

static const double POW10[8] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};

/* Can this sample join the integer stream at this scale? Verified by round
 * trip, never assumed. */
static inline int scale_fits(double v, double scale, int64_t *out) {
    if (!(v == v) || v > 1e300 || v < -1e300) return 0;   /* NaN or infinity */
    double x = v * scale;
    if (!(x >= -4.5e18 && x <= 4.5e18)) return 0;
    int64_t r = x > -4e15 && x < 4e15 ? (int64_t)(x < 0 ? x - 0.5 : x + 0.5) : (int64_t)llround(x);
    if ((double)r / scale != v) return 0;
    if (r == 0 && signbit(v)) return 0;     /* -0.0 equals 0.0, yet is not it */
    *out = r;
    return 1;
}

/* Picks the scale and, with it, the samples that cannot use it.
 *
 * The smallest scale that fits EVERY sample wins outright: it keeps magnitudes
 * small and needs no side channel. Only when no scale fits everything does the
 * search fall back to counting failures, which is what lets a handful of NaNs
 * through without dragging the whole block into XOR mode.
 *
 * Scoring the fallback by delta magnitude was tried and broke interleaved data
 * badly (a micros timestamp column beside a decimal column fell from 24.5x to
 * 1.1x), because a stride-1 delta across interleaved columns is meaningless,
 * which is the whole reason the stride search exists. Failure count is the only
 * signal used here; magnitude is left to the stride search that follows. */
static int detect_scale(const double *s, size_t n, int64_t *q, uint8_t *exc,
                        int *k_out, size_t *nexc_out) {
    int best_k = -1;
    size_t best_fails = n / 4 + 1;                 /* as many are too many */
    for (int k = 0; k < 8 && best_fails; k++) {
        double scale = POW10[k];
        size_t fails = 0;
        int64_t r;
        for (size_t i = 0; i < n && fails < best_fails; i++)
            if (!scale_fits(s[i], scale, &r)) fails++;
        if (fails < best_fails) { best_k = k; best_fails = fails; }
    }
    if (best_k < 0) return 0;

    double scale = POW10[best_k];
    int64_t prev = 0, r;
    size_t fails = 0;
    for (size_t i = 0; i < n; i++) {
        if (scale_fits(s[i], scale, &r)) { exc[i] = 0; q[i] = prev = r; }
        else { exc[i] = 1; q[i] = prev; fails++; }
    }
    *k_out = best_k;
    *nexc_out = fails;
    return 1;
}

int ts_to_int(const double *s, size_t n, int64_t *q, uint8_t *exc, int *k, size_t *nexc) {
    return detect_scale(s, n, q, exc, k, nexc);
}
double ts_from_int(int64_t q, int k) { return (double)q / POW10[k]; }

/* ---------------- residual cost, in bits ---------------- */

/* Rough bit cost of a stride and difference order, used only to choose between
 * them. A zero is charged one bit and anything else its magnitude plus the
 * bucket overhead.
 *
 * An order-0 entropy estimate was tried here and measured WORSE: it scored
 * battery state-of-charge at 142.7x against this estimate's 147.2x, because
 * entropy alone cannot see what the context model does with long zero runs, so
 * it undervalued the mode that produces them. The cruder estimate happens to
 * lean the right way. */
CM_BITS static uint64_t stream_cost(const int64_t *m, size_t n, int stride, int dod, uint64_t most) {
    uint64_t cost = 0;
    for (size_t i = (size_t)stride; i < n && cost < most; i++) {
        int64_t d = wsub(m[i], m[i - stride]);
        int64_t res = d;
        if (dod) {
            int64_t pd = (i >= (size_t)stride * 2) ? wsub(m[i - stride], m[i - stride * 2]) : 0;
            res = wsub(d, pd);
        }
        int b = buck_of(zigzag(res));
        cost += (uint64_t)(b ? b + 6 : 1);
    }
    return cost;
}

/* An exception travels as its raw bit pattern, byte by byte through per-position
 * trees. Repeated NaNs share one pattern, so after the first they cost almost
 * nothing. */
static void put_exception(rc_enc_t *e, ts_model_t *m, double v) {
    uint64_t u = f64_bits(v);
    for (int b = 0; b < 8; b++)
        rc_encode_tree(e, m->excb[b], 8, (uint32_t)((u >> (b * 8)) & 0xFF));
}

static double get_exception(rc_dec_t *d, ts_model_t *m) {
    uint64_t u = 0;
    for (int b = 0; b < 8; b++)
        u |= (uint64_t)rc_decode_tree(d, m->excb[b], 8) << (b * 8);
    return bits_f64(u);
}

/* The coder takes 32 bits at a time. Handing it more used to drop the upper ones
 * without a word: a gap of six hours in a microsecond timestamp column was
 * enough to write an archive that could not be restored. */
static void put_bits(rc_enc_t *e, uint64_t v, int n) {
    if (n > 32) { rc_encode_direct(e, (uint32_t)(v >> 32), n - 32); n = 32; }
    rc_encode_direct(e, (uint32_t)v, n);
}

static uint64_t get_bits(rc_dec_t *d, int n) {
    uint64_t hi = 0;
    if (n > 32) { hi = (uint64_t)rc_decode_direct(d, n - 32) << 32; n = 32; }
    return hi | rc_decode_direct(d, n);
}

/* ---------------- encode ---------------- */

/* 0 also if it takes more than `most` bytes. */
static size_t encode_v1(const double *samples, size_t n, uint8_t *out, size_t cap, size_t most) {
    if (cap < 2) return 0;
    if (n == 0) { out[0] = 0; return 1; }

    ts_model_t *m = malloc(sizeof *m);
    int64_t *q = malloc(n * sizeof(int64_t));
    uint8_t *exc = calloc(n, 1);
    if (!m || !q || !exc) { free(m); free(q); free(exc); return 0; }
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));

    int k = 0;
    size_t nexc = 0;
    int is_int = detect_scale(samples, n, q, exc, &k, &nexc);

    out[0] = 1;
    rc_enc_t e;
    rc_enc_init(&e, out + 1, cap - 1);

    if (is_int) {
        int best_stride = 1, best_dod = 0;
        uint64_t best = UINT64_MAX;
        /* with something to beat, which is hardly ever done, a part will do */
        size_t len = most < cap && n > 8192 ? 8192 : n, from = (n - len) / 2;
        for (int si = 0; si < TS_NSTRIDE; si++) {
            int s = ts_strides[si];
            if ((size_t)s * 2 >= len) break;
            for (int dod = 0; dod < 2; dod++) {
                uint64_t c = stream_cost(q + from, len, s, dod, best);
                if (c < best) { best = c; best_stride = s; best_dod = dod; }
            }
        }

        rc_encode_direct(&e, 1, 1);                    /* mode = INT */
        rc_encode_direct(&e, (uint32_t)k, 3);
        rc_encode_direct(&e, (uint32_t)best_dod, 1);
        rc_encode_direct(&e, (uint32_t)(best_stride - 1), 5);
        /* A clean block pays nothing per sample for a channel it never uses:
         * carrying the flag regardless cost a resting sensor 40%. */
        int has_exc = nexc != 0;
        rc_encode_direct(&e, (uint32_t)has_exc, 1);

        /* the first row of each column goes out verbatim */
        size_t seed = (size_t)best_stride < n ? (size_t)best_stride : n;
        int prev_exc = 0;
        for (size_t i = 0; i < seed; i++) {
            if (has_exc) {
                rc_encode_bit(&e, &m->is_exc[prev_exc], exc[i]);
                if (exc[i]) { put_exception(&e, m, samples[i]); prev_exc = 1; continue; }
                prev_exc = 0;
            }
            rc_encode_direct(&e, (uint32_t)((uint64_t)q[i] >> 32), 32);
            rc_encode_direct(&e, (uint32_t)((uint64_t)q[i] & 0xFFFFFFFFu), 32);
        }

        int prev_buck = 0;
        for (size_t i = seed; i < n && e.pos <= most; i++) {
            if (has_exc) {
                rc_encode_bit(&e, &m->is_exc[prev_exc], exc[i]);
                if (exc[i]) { put_exception(&e, m, samples[i]); prev_exc = 1; continue; }
                prev_exc = 0;
            }
            int64_t d = wsub(q[i], q[i - best_stride]);
            int64_t res = d;
            if (best_dod) {
                int64_t pd = (i >= seed + (size_t)best_stride)
                           ? wsub(q[i - best_stride], q[i - best_stride * 2]) : 0;
                res = wsub(d, pd);
            }
            uint64_t z = zigzag(res);
            int b = buck_of(z);
            int ctx = prev_buck < TS_NCTX ? prev_buck : TS_NCTX - 1;
            rc_encode_bit(&e, &m->zero[ctx], z == 0);
            uint32_t sym = z < TS_ESCAPE ? (uint32_t)z : TS_ESCAPE;
            if (z != 0) {
                uint32_t lo = z < TS_SMALL ? (uint32_t)z : TS_SMALL;
                rc_encode_tree(&e, m->sym4[ctx], 4, lo);
                if (lo == TS_SMALL) rc_encode_tree(&e, m->sym[ctx], 8, sym);
            }
            if (z != 0 && sym == TS_ESCAPE) {
                rc_encode_tree(&e, m->buck, 7, (uint32_t)b);
                uint64_t rest = z & (((uint64_t)1 << (b - 1)) - 1);
                rc_encode_bit(&e, &m->low[b < 16 ? b : 15],
                              (int)((rest >> (b - 2)) & 1));
                if (b > 2) put_bits(&e, rest & (((uint64_t)1 << (b - 2)) - 1), b - 2);
            }
            prev_buck = b;
        }
    } else {
        rc_encode_direct(&e, 0, 1);                    /* mode = XOR */
        uint64_t prev = f64_bits(samples[0]);
        rc_encode_direct(&e, (uint32_t)(prev >> 32), 32);
        rc_encode_direct(&e, (uint32_t)(prev & 0xFFFFFFFFu), 32);

        int prev_lead = -1, prev_trail = 0;
        for (size_t i = 1; i < n && e.pos <= most; i++) {
            uint64_t cur = f64_bits(samples[i]);
            uint64_t x = prev ^ cur;
            prev = cur;
            if (x == 0) { rc_encode_bit(&e, &m->xzero[0], 0); continue; }
            rc_encode_bit(&e, &m->xzero[0], 1);
            int lead = __builtin_clzll(x);
            int trail = __builtin_ctzll(x);
            if (lead > 31) lead = 31;
            if (prev_lead >= 0 && lead >= prev_lead && trail >= prev_trail) {
                rc_encode_bit(&e, &m->xsame[0], 0);
                int width = 64 - prev_lead - prev_trail;
                uint64_t v = x >> prev_trail;
                if (width > 32) rc_encode_direct(&e, (uint32_t)(v >> 32), width - 32);
                rc_encode_direct(&e, (uint32_t)(v & 0xFFFFFFFFu), width > 32 ? 32 : width);
            } else {
                rc_encode_bit(&e, &m->xsame[0], 1);
                int width = 64 - lead - trail;
                rc_encode_tree(&e, m->xlead, 5, (uint32_t)lead);
                rc_encode_tree(&e, m->xwidth, 6, (uint32_t)(width & 63));
                uint64_t v = x >> trail;
                if (width > 32) rc_encode_direct(&e, (uint32_t)(v >> 32), width - 32);
                rc_encode_direct(&e, (uint32_t)(v & 0xFFFFFFFFu), width > 32 ? 32 : width);
                prev_lead = lead;
                prev_trail = trail;
            }
        }
    }

    size_t comp = rc_enc_flush(&e);
    free(m); free(q); free(exc);

    if (comp == 0 || comp > most || comp + 1 >= n * 8 + 1) {
        /* raw fallback keeps expansion bounded on data that models badly */
        if (cap < n * 8 + 1 || n * 8 + 1 > most) return 0;
        out[0] = 0;
        memcpy(out + 1, samples, n * 8);
        return n * 8 + 1;
    }
    return comp + 1;
}

size_t ts_encode_v1(const double *samples, size_t n, uint8_t *out, size_t cap) {
    return encode_v1(samples, n, out, cap, (size_t)-1);
}

/* What v1 would come to is guessed from a short stretch or two; only when that is
 * close does it get to try the whole block. */
#define GUESS 1024

static size_t encode_column(const double *samples, size_t n, tsg_column_t *c, size_t len, uint8_t *out, size_t cap) {
    size_t old = 0;
    if (!len) len = c ? tsg_write(c, out, cap) : tsg_encode(samples, n, out, cap);
    if (len && len < 32) return len;
    size_t room = ts_max_comp_size(n);
    uint8_t *b = malloc(room);
    if (!b) return len;
    int try_v1 = !len || n <= 4096;
    if (!try_v1) {
        const double close = 1.1 * (double)len / (double)n * GUESS;
        double part = (double)encode_v1(samples + n / 4, GUESS, b, room, (size_t)(1.3 * close) + 1), more;
        if (part > 0 && part < 1.3 * close) {          /* a second opinion */
            more = (double)encode_v1(samples + n / 4 * 3 - GUESS, GUESS, b, room, (size_t)(2 * close - part) + 1);
            try_v1 = more > 0 && part + more < 2 * close;
        }
    }
    if (try_v1) old = encode_v1(samples, n, b, room, len ? len : (size_t)-1);
    if (old && old <= cap && (!len || old < len)) { memcpy(out, b, old); len = old; }
    free(b);
    return len;
}

size_t ts_encode_f64(const double *samples, size_t n, uint8_t *out, size_t cap) {
    return encode_column(samples, n, NULL, 0, out, cap);
}

/* A table: each column is what the function above makes of it. */
#define TS_TABLE 4                       /* 0 raw, 1 v1, 2 and 3 in ts_grid.h */
#define TS_JOINED 5                      /* only in a table */
static size_t room_for(size_t n) { return ts_max_comp_size(n); }
static int decode_column(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from) {
    (void)from;
    return ts_decode_f64(in, inlen, out, n);
}
const tst_coder_t tst_plain = {room_for, encode_column, decode_column, TS_TABLE, TS_JOINED, 0, 0};

size_t ts_encode_rows(const double *samples, size_t n, int cols, uint8_t *out, size_t cap, int threads) {
    size_t len = 0;
    if (cols > 1 && cap > 1) {
        len = tst_encode(&tst_plain, samples, n, cols, out + 1, cap - 1, threads);
        if (len) { out[0] = TS_TABLE; len++; }
        if (len && n > 65536) return len;
    }
    /* few rows leave each column little to learn from: try them mixed too */
    size_t room = ts_max_comp_size(n);
    uint8_t *b = len ? malloc(room) : out;
    if (!b) return len;
    size_t mixed = ts_encode_f64(samples, n, b, len ? room : cap);
    if (!len) return mixed;
    if (mixed && mixed < len) { memcpy(out, b, mixed); len = mixed; }
    free(b);
    return len;
}

/* ---------------- decode ---------------- */

int ts_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n) {
    return ts_decode_rows(in, inlen, out, n, 1);
}

int ts_decode_rows(const uint8_t *in, size_t inlen, double *out, size_t n, int threads) {
    if (n == 0) return 0;
    if (inlen < 1) return -1;
    if (in[0] == TS_TABLE) return tst_decode(&tst_plain, in + 1, inlen - 1, out, n, threads);

    if (in[0] == 0) {
        if (inlen - 1 < n * 8) return -1;
        memcpy(out, in + 1, n * 8);
        return 0;
    }
    if (in[0] != 1) return tsg_decode(in, inlen, out, n);

    ts_model_t *m = malloc(sizeof *m);
    if (!m) return -1;
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));

    rc_dec_t d;
    rc_dec_init(&d, in + 1, inlen - 1);

    if (rc_decode_direct(&d, 1)) {                     /* INT mode */
        int k = (int)rc_decode_direct(&d, 3);
        int use_dod = (int)rc_decode_direct(&d, 1);
        int stride = (int)rc_decode_direct(&d, 5) + 1;
        int has_exc = (int)rc_decode_direct(&d, 1);
        if (k > 7 || stride < 1) { free(m); return -1; }

        int64_t *q = malloc(n * sizeof(int64_t));
        if (!q) { free(m); return -1; }

        size_t seed = (size_t)stride < n ? (size_t)stride : n;
        int prev_exc = 0;
        int64_t hold = 0;
        for (size_t i = 0; i < seed; i++) {
            if (has_exc && rc_decode_bit(&d, &m->is_exc[prev_exc])) {
                out[i] = get_exception(&d, m);
                q[i] = hold;
                prev_exc = 1;
                continue;
            }
            prev_exc = 0;
            uint64_t hi = rc_decode_direct(&d, 32);
            uint64_t lo = rc_decode_direct(&d, 32);
            q[i] = hold = (int64_t)((hi << 32) | lo);
            out[i] = (double)q[i] / POW10[k];
        }

        int prev_buck = 0;
        for (size_t i = seed; i < n; i++) {
            if (has_exc && rc_decode_bit(&d, &m->is_exc[prev_exc])) {
                out[i] = get_exception(&d, m);
                q[i] = q[i - 1];
                prev_exc = 1;
                if (d.overflow) { free(q); free(m); return -1; }
                continue;
            }
            prev_exc = 0;
            int ctx = prev_buck < TS_NCTX ? prev_buck : TS_NCTX - 1;
            uint64_t z;
            int b;
            if (rc_decode_bit(&d, &m->zero[ctx])) {
                z = 0; b = 0;
            } else {
            uint32_t lo = rc_decode_tree(&d, m->sym4[ctx], 4);
            uint32_t sym = lo;
            if (lo == TS_SMALL) sym = rc_decode_tree(&d, m->sym[ctx], 8);
            if (d.overflow) { free(q); free(m); return -1; }
            if (sym < TS_ESCAPE) {
                z = sym;
                b = buck_of(z);
            } else {
                b = (int)rc_decode_tree(&d, m->buck, 7);
                if (b < 2 || b >= TS_MAXBUCK) { free(q); free(m); return -1; }
                uint64_t rest = (uint64_t)rc_decode_bit(&d, &m->low[b < 16 ? b : 15]) << (b - 2);
                if (b > 2) rest |= get_bits(&d, b - 2);
                z = ((uint64_t)1 << (b - 1)) | rest;
            }
            }
            int64_t res = unzigzag(z);
            int64_t dd = res;
            if (use_dod) {
                int64_t pd = (i >= seed + (size_t)stride)
                           ? wsub(q[i - stride], q[i - stride * 2]) : 0;
                dd = wadd(pd, res);
            }
            q[i] = wadd(q[i - stride], dd);
            out[i] = (double)q[i] / POW10[k];
            prev_buck = b;
        }
        int bad = d.overflow;
        free(q); free(m);
        return bad ? -1 : 0;
    }

    /* XOR mode */
    uint64_t hi = rc_decode_direct(&d, 32), lo = rc_decode_direct(&d, 32);
    uint64_t prev = (hi << 32) | lo;
    out[0] = bits_f64(prev);
    int prev_lead = -1, prev_trail = 0;
    for (size_t i = 1; i < n; i++) {
        if (d.overflow) { free(m); return -1; }
        if (!rc_decode_bit(&d, &m->xzero[0])) { out[i] = bits_f64(prev); continue; }
        uint64_t x;
        if (!rc_decode_bit(&d, &m->xsame[0])) {
            if (prev_lead < 0) { free(m); return -1; }
            int width = 64 - prev_lead - prev_trail;
            uint64_t v = 0;
            if (width > 32) v = (uint64_t)rc_decode_direct(&d, width - 32) << 32;
            v |= rc_decode_direct(&d, width > 32 ? 32 : width);
            x = v << prev_trail;
        } else {
            int lead = (int)rc_decode_tree(&d, m->xlead, 5);
            int w6 = (int)rc_decode_tree(&d, m->xwidth, 6);
            int width = (w6 == 0) ? 64 : w6;
            int trail = 64 - lead - width;
            if (trail < 0) { free(m); return -1; }
            uint64_t v = 0;
            if (width > 32) v = (uint64_t)rc_decode_direct(&d, width - 32) << 32;
            v |= rc_decode_direct(&d, width > 32 ? 32 : width);
            x = v << trail;
            prev_lead = lead;
            prev_trail = trail;
        }
        prev ^= x;
        out[i] = bits_f64(prev);
    }
    int bad = d.overflow;
    free(m);
    return bad ? -1 : 0;
}
