/* codec_tsx.c — see codec_tsx.h.
 *
 * Block payload: u8 decimal scale | exceptions << 3 | base << 4, u8 columns,
 * then one arithmetic-coded stream, sample by sample.
 */
#include "codec_tsx.h"
#include "codec_ts.h"
#include "cm_num.h"
#include "cm_ols.h"
#include <string.h>

#define NC      20
#define MAXCOL  64
#define NIN     14             /* inputs of the fitted predictor */
#define HIST    8

enum { BASE_LAST, BASE_LINE, BASE_FIT, NBASE };

typedef struct {
    int64_t q1, q2;            /* the last two values */
    int64_t mean;              /* slow average of the value */
    int64_t d[HIST];           /* recent differences, newest first */
    int64_t r[HIST];           /* recent residuals */
    uint64_t fast, slow;       /* average residual size, Q8 */
    int     run, prevrun;      /* unchanged values in a row, now and last time */
    int64_t step;              /* the last difference that was not zero */
    uint64_t rows;
    cm_ols_t fit;
} col_t;

typedef struct {
    cm_num_t *num;
    col_t     col[MAXCOL];
    int       pe;              /* which of the last two were exceptions */
    int64_t   rowd[MAXCOL];    /* this row's differences, last row's further on */
    cm_slot_t isexc[4], excb[8][256];
} model_t;

CM_INLINE int32_t lim(int64_t v, int32_t m) { return v > m ? m : v < -m ? -m : (int32_t)v; }
/* Differences of hostile input wrap instead of overflowing; both sides agree. */
CM_INLINE int64_t wsub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
CM_INLINE int64_t wadd(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
CM_INLINE uint64_t mag(int64_t v) { return v < 0 ? 0 - (uint64_t)v : (uint64_t)v; }

static void model_free(model_t *m) { if (m) { cm_num_free(m->num); free(m); } }

static model_t *model_new(size_t n) {
    model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    int bits = 12;
    while (bits < 20 && (size_t)1 << bits < n * 8) bits++;
    m->num = cm_num_new(NC, bits);
    if (!m->num) { free(m); return NULL; }
    cm_slots_init(m->isexc, 4);
    cm_slots_init(&m->excb[0][0], 8 * 256);
    for (int c = 0; c < MAXCOL; c++) m->col[c].fit.n = NIN;
    return m;
}

static int slot_bit(cm_ac_t *ac, cm_slot_t *s, int bit) {
    int p = (int)(*s >> 16);
    p = p < 8 ? 8 : p > 65527 ? 65527 : p;
    bit = cm_ac_code(ac, bit, (uint32_t)p);
    cm_slot_update(s, bit, 250);
    return bit;
}

CM_HOT
static int run(model_t *m, int64_t *q, uint8_t *exc, uint64_t *raw, size_t from, size_t n,
               int ncol, int base_kind, int has_exc) {
    cm_num_t *num = m->num;
    cm_ac_t *ac = &num->ac;
    for (size_t i = from; i < n; i++) {
        int c = (int)(i % (size_t)ncol);
        col_t *s = &m->col[c];
        if (has_exc) {
            int e = slot_bit(ac, &m->isexc[m->pe], exc[i]);
            exc[i] = (uint8_t)e;
            m->pe = (m->pe * 2 + e) & 3;
            if (e) {
                uint64_t u = 0;
                for (int b = 0; b < 8; b++) {
                    int node = 1;
                    for (int k = 7; k >= 0; k--)
                        node = node * 2 + slot_bit(ac, &m->excb[b][node], (int)(raw[i] >> (b * 8 + k)) & 1);
                    u |= (uint64_t)(node & 255) << (b * 8);
                }
                raw[i] = u;
                q[i] = s->q1;
                if (ac->overflow) return -1;
                continue;
            }
        }
        int64_t line = wsub(s->q1, s->q2);
        const int64_t *rd = m->rowd;
        int64_t left = c > 0 ? rd[c - 1] : ncol > 1 ? rd[ncol - 1] : 0;
        int64_t left2 = c > 1 ? rd[c - 2] : 0;

        const int32_t B = 1 << 20;
        int32_t f[NIN];
        for (int k = 0; k < HIST; k++) f[k] = lim(s->d[k], B);
        f[8] = lim(left, B); f[9] = lim(left2, B);
        f[10] = c > 2 ? lim(rd[c - 3], B) : 0;
        f[11] = lim(wsub(s->mean, s->q1), B);
        f[12] = lim(s->r[0], B); f[13] = 16;
        int64_t fit = cm_ols_predict(&s->fit, f);              /* a difference, Q4 */
        fit = fit > (int64_t)1 << 25 ? (int64_t)1 << 25 : fit < -((int64_t)1 << 25) ? -((int64_t)1 << 25) : fit;

        int64_t off = base_kind == BASE_LINE ? line : base_kind == BASE_FIT ? (fit + 8) >> 4 : 0;
        int64_t rl = wsub(line, off), rf = (fit >> 2) - lim(off, 1 << 25) * 4;   /* the other opinions */
        int64_t rz = wsub(0, off);
        int qf = num_qmag(s->fast >> 4), qs = num_qmag(s->slow >> 4);
        int rn = num_qmag((uint64_t)s->run), pr = num_qmag((uint64_t)s->prevrun);
#define K(a, b, c, d) ((uint32_t)((a) & 255) | (uint32_t)((b) & 255) << 8 | (uint32_t)((c) & 255) << 16 | (uint32_t)((d) & 255) << 24)
#define H(v) ((uint32_t)(v) ^ (uint32_t)((uint64_t)(v) >> 32) * 0x9E3779B1u)
        const int64_t *r = s->r;
        const uint32_t cx[NC] = {
            K(c, 0, 0, 0), K(c, num_qsgn(r[0]), 1, 0), cm_hash(H(r[0]), K(c, num_qsgn(r[1]), 0, 2)),
            cm_hash(H(r[0]), H(r[1]) + (uint32_t)c), cm_hash(cm_hash(H(r[0]), H(r[1])), H(r[2]) + (uint32_t)c),
            K(c, qf, qs, 3), K(c, qf, num_qsgn(rf), 4), K(c, num_qsgn(rf), num_qsgn(r[0]), 5),
            K(num_qsgn(rl), num_qsgn(rf), qf, c), cm_hash(H(rl), H(rz) + (uint32_t)c),
            K(c, num_qsgn(left), qf, 6), cm_hash(H(left), K(c, num_qsgn(left2), 0, 7)),
            K(c, rn, pr, num_qsgn(s->step)), cm_hash((uint32_t)s->run, K(c, pr, 0, 8)),
            cm_hash(H(s->q1), K(c, 9, 0, 0)), cm_hash(H(s->q1), H(line) + (uint32_t)c),
            cm_hash(cm_hash(H(r[0]), H(r[1])), cm_hash(H(r[2]), H(r[3])) + (uint32_t)c),
            K(c, lim(rf, 120), qf / 2, 10), cm_hash((uint32_t)s->rows, (uint32_t)c),
            K(num_qmag(mag(r[0]) + mag(r[1])), num_qmag(mag(r[2]) + mag(r[3])), num_qmag(mag(r[4]) + mag(r[5])), c),
        };
#undef K
#undef H
        int cc = c < 7 ? c : 7;
        const int sel[NUM_SETS] = {
            (qf < 31 ? qf : 31) * 8 + cc, (rn < 31 ? rn : 31) * 8 + cc,
            (int)((uint32_t)lim(rf, 15) + 16) * 4 + (r[0] == 0) + 2 * (r[1] == 0),
            c * 4 + (left == 0) + 2 * (left2 == 0),
        };
        int64_t pred = wadd(s->q1, off);
        int64_t v = cm_num_code(num, NC, cx, sel, wsub(q[i], pred), 250);
        if (ac->overflow) return -1;
        q[i] = wadd(pred, v);

        int64_t d = wsub(q[i], s->q1);
        if (s->rows > 1) {
            cm_ols_add(&s->fit, f, lim(d, B), 10);
            if (++s->fit.tick >= 4) { s->fit.tick = 0; cm_ols_solve(&s->fit, 16); }
        }
        for (int k = HIST - 1; k > 0; k--) { s->d[k] = s->d[k - 1]; s->r[k] = s->r[k - 1]; }
        s->d[0] = s->rows ? d : 0; s->r[0] = v;
        uint64_t a = mag(v) > (uint64_t)1 << 40 ? (uint64_t)1 << 48 : mag(v) << 8;
        s->fast += a / 8 - s->fast / 8; s->slow += a / 64 - s->slow / 64;
        if (d) { s->step = d; s->prevrun = s->run; s->run = 0; } else s->run++;
        if (!s->rows) s->mean = q[i];
        s->mean = wadd(s->mean, wsub(q[i], s->mean) / 64);
        s->q2 = s->rows ? s->q1 : q[i]; s->q1 = q[i]; s->rows++;
        m->rowd[c] = d;
    }
    return 0;
}

/* Which column count makes rows line up: the smallest summed size of the
 * second-order difference, over the front of the block. */
static int find_columns(const int64_t *q, size_t n) {
    size_t len = n < 32768 ? n : 32768;
    int best = 1;
    uint64_t bc = ~(uint64_t)0;
    for (int s = 1; s <= MAXCOL && (size_t)s * 4 < len; s++) {
        uint64_t c1 = 0, c2 = 0;
        for (size_t i = (size_t)MAXCOL * 2 < len / 2 ? MAXCOL * 2 : (size_t)s * 2; i < len; i++) {
            int64_t d = wsub(q[i], q[i - (size_t)s]), e = wsub(d, wsub(q[i - (size_t)s], q[i - 2 * (size_t)s]));
            c1 += d ? (uint64_t)num_qmag(mag(d)) + 4 : 0; c2 += e ? (uint64_t)num_qmag(mag(e)) + 4 : 0;
        }
        uint64_t c = c1 < c2 ? c1 : c2;
        if (c < bc - bc / 50) { bc = c; best = s; }          /* multiples have to earn it */
    }
    return best;
}

static size_t attempt(int64_t *q, uint8_t *exc, uint64_t *raw, size_t n, int k, int ncol,
                      int base, int has_exc, uint8_t *out, size_t cap) {
    model_t *m = model_new(n);
    if (!m) return 0;
    out[0] = (uint8_t)(k | has_exc << 3 | base << 4);
    out[1] = (uint8_t)ncol;
    cm_enc_init(&m->num->ac, out + 2, cap - 2);
    size_t r = run(m, q, exc, raw, 0, n, ncol, base, has_exc) ? 0 : cm_enc_flush(&m->num->ac);
    model_free(m);
    return r ? r + 2 : 0;
}

size_t tsx_encode_f64(const double *s, size_t n, uint8_t *out, size_t cap) {
    if (n < 8 || cap < 8) return 0;
    int64_t *q = malloc(n * sizeof *q);
    uint64_t *raw = malloc(n * sizeof *raw);
    uint8_t *exc = calloc(n, 1);
    size_t nexc = 0, r = 0;
    int k = 0;
    if (q && raw && exc && ts_to_int(s, n, q, exc, &k, &nexc)) {
        memcpy(raw, s, n * 8);
        int ncol = find_columns(q, n), best = 0;
        size_t part = n > 32768 ? n / 8 : n, bs = 0;
        for (int b = 0; b < NBASE; b++) {               /* try each on a sample */
            size_t t = attempt(q, exc, raw, part, k, ncol, b, nexc != 0, out, cap);
            if (t && (!bs || t < bs)) { bs = t; best = b; }
        }
        r = attempt(q, exc, raw, n, k, ncol, best, nexc != 0, out, cap);
    }
    free(q); free(raw); free(exc);
    return r;
}

int tsx_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n) { return tsx_decode_told(in, inlen, out, n, NULL, NULL); }

int tsx_decode_told(const uint8_t *in, size_t inlen, double *out, size_t n, void (*tell)(void *arg, size_t done), void *arg) {
    if (inlen < 2) return -1;
    int k = in[0] & 7, has_exc = in[0] >> 3 & 1, base = in[0] >> 4, ncol = in[1], rc = -1;
    if (base >= NBASE || ncol < 1 || ncol > MAXCOL) return -1;
    model_t *m = model_new(n);
    int64_t *q = calloc(n + 1, sizeof *q);
    uint64_t *raw = calloc(n + 1, sizeof *raw);
    uint8_t *exc = calloc(n + 1, 1);
    if (m && q && raw && exc) {
        cm_dec_init(&m->num->ac, in + 2, inlen - 2);
        rc = 0;
        for (size_t at = 0, to; at < n && !rc; at = to) {
            to = tell && n - at > 4096 ? at + 4096 : n;
            rc = run(m, q, exc, raw, at, to, ncol, base, has_exc);
            for (size_t i = at; i < to && !rc; i++) {
                if (exc[i]) memcpy(&out[i], &raw[i], 8);
                else out[i] = ts_from_int(q[i], k);
            }
            if (tell && !rc) tell(arg, to);
        }
    }
    model_free(m); free(q); free(raw); free(exc);
    return rc;
}
