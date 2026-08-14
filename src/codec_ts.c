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
 * XOR mode is the Gorilla scheme, for data that is not decimal-quantised.
 *
 * The range coder replaced canonical Huffman here for the same reasons it did
 * in the other two codecs: a Huffman symbol costs a whole bit, and a quiet
 * sensor emits nothing but zeros, which should cost almost nothing. It also
 * removes the 1024-bit code-length table that every block used to carry.
 */
#include "codec_ts.h"
#include "rangecoder.h"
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

/* Magnitude bucket: 0 for zero, otherwise the number of significant bits. */
static inline int buck_of(uint64_t z) {
    return z ? 64 - __builtin_clzll(z) : 0;
}

/* ---------------- decimal detection ---------------- */

static const double POW10[8] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};

/* True when every sample is exactly representable as an int64 scaled by 10^k,
 * for the smallest k that works. Verified by round trip, never assumed. */
static int detect_decimal(const double *s, size_t n, int64_t *m, int *k_out) {
    for (int k = 0; k < 8; k++) {
        double scale = POW10[k];
        int ok = 1;
        for (size_t i = 0; i < n; i++) {
            double v = s[i] * scale;
            if (!(v >= -4.5e18 && v <= 4.5e18)) { ok = 0; break; }
            int64_t r = (int64_t)llround(v);
            if ((double)r / scale != s[i]) { ok = 0; break; }
            m[i] = r;
        }
        if (ok) { *k_out = k; return 1; }
    }
    return 0;
}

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
static uint64_t stream_cost(const int64_t *m, size_t n, int stride, int dod) {
    uint64_t cost = 0;
    for (size_t i = (size_t)stride; i < n; i++) {
        int64_t d = m[i] - m[i - stride];
        int64_t res = d;
        if (dod) {
            int64_t pd = (i >= (size_t)stride * 2) ? m[i - stride] - m[i - stride * 2] : 0;
            res = d - pd;
        }
        int b = buck_of(zigzag(res));
        cost += (uint64_t)(b ? b + 6 : 1);
    }
    return cost;
}

/* ---------------- encode ---------------- */

size_t ts_encode_f64(const double *samples, size_t n, uint8_t *out, size_t cap) {
    if (cap < 2) return 0;
    if (n == 0) { out[0] = 0; return 1; }

    ts_model_t *m = malloc(sizeof *m);
    int64_t *q = malloc(n * sizeof(int64_t));
    if (!m || !q) { free(m); free(q); return 0; }
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));

    int k = 0;
    int is_int = detect_decimal(samples, n, q, &k);

    out[0] = 1;
    rc_enc_t e;
    rc_enc_init(&e, out + 1, cap - 1);

    if (is_int) {
        int best_stride = 1, best_dod = 0;
        uint64_t best = UINT64_MAX;
        for (int si = 0; si < TS_NSTRIDE; si++) {
            int s = ts_strides[si];
            if ((size_t)s * 2 >= n) break;
            for (int dod = 0; dod < 2; dod++) {
                uint64_t c = stream_cost(q, n, s, dod);
                if (c < best) { best = c; best_stride = s; best_dod = dod; }
            }
        }

        rc_encode_direct(&e, 1, 1);                    /* mode = INT */
        rc_encode_direct(&e, (uint32_t)k, 3);
        rc_encode_direct(&e, (uint32_t)best_dod, 1);
        rc_encode_direct(&e, (uint32_t)(best_stride - 1), 5);

        /* the first row of each column goes out verbatim */
        size_t seed = (size_t)best_stride < n ? (size_t)best_stride : n;
        for (size_t i = 0; i < seed; i++) {
            rc_encode_direct(&e, (uint32_t)((uint64_t)q[i] >> 32), 32);
            rc_encode_direct(&e, (uint32_t)((uint64_t)q[i] & 0xFFFFFFFFu), 32);
        }

        int prev_buck = 0;
        for (size_t i = seed; i < n; i++) {
            int64_t d = q[i] - q[i - best_stride];
            int64_t res = d;
            if (best_dod) {
                int64_t pd = (i >= seed + (size_t)best_stride)
                           ? q[i - best_stride] - q[i - best_stride * 2] : 0;
                res = d - pd;
            }
            uint64_t z = zigzag(res);
            int b = buck_of(z);
            int ctx = prev_buck < TS_NCTX ? prev_buck : TS_NCTX - 1;
            rc_encode_bit(&e, &m->zero[ctx], z == 0);
            uint32_t sym = z < TS_ESCAPE ? (uint32_t)z : TS_ESCAPE;
            if (z != 0) rc_encode_tree(&e, m->sym[ctx], 8, sym);
            if (z != 0 && sym == TS_ESCAPE) {
                rc_encode_tree(&e, m->buck, 7, (uint32_t)b);
                uint64_t rest = z & (((uint64_t)1 << (b - 1)) - 1);
                rc_encode_bit(&e, &m->low[b < 16 ? b : 15],
                              (int)((rest >> (b - 2)) & 1));
                if (b > 2) rc_encode_direct(&e,
                    (uint32_t)(rest & (((uint64_t)1 << (b - 2)) - 1)), b - 2);
            }
            prev_buck = b;
        }
    } else {
        rc_encode_direct(&e, 0, 1);                    /* mode = XOR */
        uint64_t prev = f64_bits(samples[0]);
        rc_encode_direct(&e, (uint32_t)(prev >> 32), 32);
        rc_encode_direct(&e, (uint32_t)(prev & 0xFFFFFFFFu), 32);

        int prev_lead = -1, prev_trail = 0;
        for (size_t i = 1; i < n; i++) {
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
    free(m); free(q);

    if (comp == 0 || comp + 1 >= n * 8 + 1) {
        /* raw fallback keeps expansion bounded on data that models badly */
        if (cap < n * 8 + 1) return 0;
        out[0] = 0;
        memcpy(out + 1, samples, n * 8);
        return n * 8 + 1;
    }
    return comp + 1;
}

/* ---------------- decode ---------------- */

int ts_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n) {
    if (n == 0) return 0;
    if (inlen < 1) return -1;

    if (in[0] == 0) {
        if (inlen - 1 < n * 8) return -1;
        memcpy(out, in + 1, n * 8);
        return 0;
    }
    if (in[0] != 1) return -1;

    ts_model_t *m = malloc(sizeof *m);
    if (!m) return -1;
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));

    rc_dec_t d;
    rc_dec_init(&d, in + 1, inlen - 1);

    if (rc_decode_direct(&d, 1)) {                     /* INT mode */
        int k = (int)rc_decode_direct(&d, 3);
        int use_dod = (int)rc_decode_direct(&d, 1);
        int stride = (int)rc_decode_direct(&d, 5) + 1;
        if (k > 7 || stride < 1) { free(m); return -1; }

        int64_t *q = malloc(n * sizeof(int64_t));
        if (!q) { free(m); return -1; }

        size_t seed = (size_t)stride < n ? (size_t)stride : n;
        for (size_t i = 0; i < seed; i++) {
            uint64_t hi = rc_decode_direct(&d, 32);
            uint64_t lo = rc_decode_direct(&d, 32);
            q[i] = (int64_t)((hi << 32) | lo);
            out[i] = (double)q[i] / POW10[k];
        }

        int prev_buck = 0;
        for (size_t i = seed; i < n; i++) {
            int ctx = prev_buck < TS_NCTX ? prev_buck : TS_NCTX - 1;
            uint64_t z;
            int b;
            if (rc_decode_bit(&d, &m->zero[ctx])) {
                z = 0; b = 0;
            } else {
            uint32_t sym = rc_decode_tree(&d, m->sym[ctx], 8);
            if (d.overflow) { free(q); free(m); return -1; }
            if (sym < TS_ESCAPE) {
                z = sym;
                b = buck_of(z);
            } else {
                b = (int)rc_decode_tree(&d, m->buck, 7);
                if (b < 2 || b >= TS_MAXBUCK) { free(q); free(m); return -1; }
                uint64_t rest = (uint64_t)rc_decode_bit(&d, &m->low[b < 16 ? b : 15]) << (b - 2);
                if (b > 2) rest |= rc_decode_direct(&d, b - 2);
                z = ((uint64_t)1 << (b - 1)) | rest;
            }
            }
            int64_t res = unzigzag(z);
            int64_t dd = res;
            if (use_dod) {
                int64_t pd = (i >= seed + (size_t)stride)
                           ? q[i - stride] - q[i - stride * 2] : 0;
                dd = pd + res;
            }
            q[i] = q[i - stride] + dd;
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
