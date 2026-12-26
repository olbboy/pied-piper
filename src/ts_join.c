/* ts_join.c — see ts_join.h.
 *
 * Head: kind | lean << 2, then
 *   lean:  strength in eighths, how many columns, for each how far left and scale
 *   same:  what is worked out from which two columns; that is the number
 *   sum:   shift, [scale of the column itself], weight of one, of the last
 *          number, which of the last 16 differences and their weights; then how
 *          many sources, and for each: what it is, how far left, scale, which of
 *          its five terms are used and their weights
 *
 * A source is a column, or two of them multiplied, divided, or taken as the
 * sides of a right angle, in doubles: each of these operations has one correct
 * answer. From there on it is whole numbers, 30 bits of a source, that wrap
 * around where a file made to do so makes them. */
#include "ts_join.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { OP_ONE, OP_MUL, OP_DIV, OP_UNDER, OP_LONG, NOP };
#define NSRC  12
#define NTERM 5                     /* difference now, last number, differences 1 to 3 rows back */
#define NARROW 1073741824.0         /* 2^30 */
#define MAXLEAN 3
#define MAXSCALE 1100

/* Fused operations round once where the archive has it twice. */
#ifdef __FP_FAST_FMA
#define ROUNDED volatile double
#else
#define ROUNDED double
#endif
static inline double combine(int op, double a, double b) {
    switch (op) {
    case OP_MUL:   return a * b;
    case OP_DIV:   return a / b;
    case OP_UNDER: return b / a;
    case OP_LONG: {
        ROUNDED p = a * a, q = b * b;
        ROUNDED r = p + q;
        return sqrt(r);
    }
    default:       return a;
    }
}

static inline uint64_t zig(int64_t v) { return ((uint64_t)v << 1) ^ (0 - (uint64_t)(v < 0)); }
static inline int64_t unzig(uint64_t z) { return (int64_t)((z >> 1) ^ (0 - (z & 1))); }
static inline int64_t sub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static inline int bits_of(uint64_t z) { return z ? 64 - __builtin_clzll(z) : 0; }
static inline int64_t order_of(double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    return (int64_t)(u ^ ((0 - (u >> 63)) >> 1));
}

static void put_num(tsj_head_t *h, uint64_t v) {
    while (v > 127) { h->b[h->len++] = (uint8_t)(v | 128); v >>= 7; }
    h->b[h->len++] = (uint8_t)v;
}
static int get_num(const uint8_t *in, size_t len, size_t *at, uint64_t *v) {
    *v = 0;
    for (int s = 0; s < 64; s += 7) {
        if (*at >= len) return -1;
        uint8_t b = in[(*at)++];
        *v |= (uint64_t)(b & 127) << s;
        if (b < 128) return 0;
    }
    return -1;
}
static int get_scale(const uint8_t *in, size_t len, size_t *at, int *s) {
    uint64_t v;
    if (get_num(in, len, at, &v) || v > 2 * MAXSCALE) return -1;
    *s = (int)unzig(v);
    return 0;
}

/* A weight: a few digits and how far up they stand. */
static void put_weight(tsj_head_t *h, int64_t w, int low) {
    int64_t m = w >> low;                    /* the encoder's own rounding */
    while (m && !(m & 1)) { m >>= 1; low++; }
    h->b[h->len++] = (uint8_t)(m ? low : 0);
    put_num(h, zig(m));
}
static int get_weight(const uint8_t *in, size_t len, size_t *at, int64_t *w) {
    uint64_t m;
    if (*at >= len || in[*at] > 62) return -1;
    int low = in[(*at)++];
    if (get_num(in, len, at, &m)) return -1;
    *w = (int64_t)((uint64_t)unzig(m) << low);
    return 0;
}

/* ---------------- both directions ---------------- */

/* A source, and how far it has been followed. */
#define PAST 4                      /* rows back that a term reaches */
typedef struct {
    int op, back, other, terms, size;
    double by;
    tsj_col_t a, b;
    int32_t past[PAST];             /* its last numbers, the latest last */
    int64_t w[NTERM];
} feed_t;
struct tsj_work {
    tsj_from_t *from;
    size_t n, ready;                /* rows, and those that are done */
    int nlively, nsrc, by;
    int64_t one, held;
    feed_t lively[MAXLEAN], src[NSRC];
    int32_t x[PAST + TSJ_PACE], live[TSJ_PACE];
};

void tsj_free(tsj_rule_t *r) {
    free(r->known); free(r->lean); free(r->live); free(r->work);
    r->known = NULL; r->lean = NULL; r->live = NULL; r->work = NULL;
}

static int get_source(const uint8_t *in, size_t len, size_t *at, tsj_from_t *from, int op, feed_t *s) {
    uint64_t d;
    s->op = op;
    if (get_num(in, len, at, &d) || d < 1 || d > (uint64_t)from->left) return -1;
    s->back = s->other = (int)d;
    s->a = s->b = from->get(from, (int)d);
    if (!s->a.v) return -1;
    if (op == OP_ONE) return 0;
    if (get_num(in, len, at, &d) || d < 1 || d > (uint64_t)from->left) return -1;
    s->other = (int)d;
    s->b = from->get(from, (int)d);
    return s->b.v ? 0 : -1;
}
static int get_by(const uint8_t *in, size_t len, size_t *at, feed_t *s) {
    int scale;
    if (get_scale(in, len, at, &scale)) return -1;
    s->by = ldexp(1, scale);
    return 0;
}
static int wait_for(const struct tsj_work *k, const feed_t *s, size_t upto) {
    if (!k->from->wait) return 0;
    return k->from->wait(k->from, s->back, upto) || (s->other != s->back && k->from->wait(k->from, s->other, upto));
}

/* A source in 30 bits, for m rows from row i on; x[-1] is the one before. */
static void narrow(int32_t *x, feed_t *s, size_t i, size_t m) {
    const tsj_col_t a = {s->a.v + i * s->a.step, s->a.step}, b = {s->b.v + i * s->b.step, s->b.step};
    const double by = s->by;
    int32_t held = s->past[PAST - 1];
    memcpy(x - PAST, s->past, sizeof s->past);
#define EACH(expr) for (size_t t = 0; t < m; t++) x[t] = held = (int32_t)tsj_fixed(expr, by, NARROW, held)
    if (s->op == OP_ONE) EACH(a.v[t * a.step]);
    else EACH(combine(s->op, a.v[t * a.step], b.v[t * b.step]));
#undef EACH
    memmove(s->past, x + m - PAST, sizeof s->past);
}

static void add_term(int64_t *sum, const int32_t *x, int term, int64_t w, size_t i, size_t m) {
    const uint64_t u = (uint64_t)w;
    uint64_t *t = (uint64_t *)sum;
    const size_t lag = term > 1 ? (size_t)term - 1 : 0, from = i > lag ? 0 : lag + 1 - i;
    if (term == 1) for (size_t k = from; k < m; k++) t[k] += u * (uint64_t)(int64_t)x[(ptrdiff_t)k - 1];
    else for (size_t k = from; k < m; k++) t[k] += u * (uint64_t)((int64_t)x[(ptrdiff_t)(k - lag)] - x[(ptrdiff_t)(k - lag) - 1]);
}

/* How long a column's differences are against what they have been of late, in
 * sixteenths of a bit. */
static void add_lively(int32_t *sum, const int32_t *x, int *was, size_t i, size_t m) {
    int size = *was;
    for (size_t k = i == 0; k < m; k++) {
        int len = bits_of(zig((int64_t)x[k] - x[(ptrdiff_t)k - 1])) * 16;
        sum[k] += len - size;
        size += (len - size) / 4;
    }
    *was = size;
}

static inline int16_t weigh(int32_t live, int by, int k) { return (int16_t)(live * by / (8 * k)); }

int tsj_more(tsj_rule_t *r, size_t upto) {
    struct tsj_work *k = r->work;
    if (!k || upto <= k->ready) return 0;
    if (upto > k->n) upto = k->n;
    for (int j = 0; j < k->nlively; j++) if (wait_for(k, &k->lively[j], upto)) return -1;
    for (int j = 0; j < k->nsrc; j++) if (wait_for(k, &k->src[j], upto)) return -1;
    for (size_t i = k->ready, m; i < upto; i += m) {
        int32_t *x = k->x + PAST;
        m = upto - i < TSJ_PACE ? upto - i : TSJ_PACE;
        if (k->nlively) {
            memset(k->live, 0, m * sizeof *k->live);
            for (int j = 0; j < k->nlively; j++) {
                narrow(x, &k->lively[j], i, m);
                add_lively(k->live, x, &k->lively[j].size, i, m);
            }
            for (size_t t = 0; t < m; t++) r->lean[i + t] = weigh(k->live[t], k->by, k->nlively);
            if (r->live) memcpy(r->live + i, k->live, m * sizeof *k->live);
        }
        if (r->kind == TSJ_SAME) {
            const feed_t *s = &k->src[0];
            for (size_t t = i; t < i + m; t++) {
                double z = combine(s->op, s->a.v[t * s->a.step], s->b.v[t * s->b.step]);
                if (z - z == 0) k->held = order_of(z);
                r->known[t] = k->held;
            }
        }
        if (r->kind == TSJ_SUM) {
            for (size_t t = i; t < i + m; t++) r->known[t] = k->one;
            for (int j = 0; j < k->nsrc; j++) {
                narrow(x, &k->src[j], i, m);
                for (int t = 0; t < NTERM; t++) if (k->src[j].terms >> t & 1) add_term(r->known + i, x, t, k->src[j].w[t], i, m);
            }
        }
    }
    k->ready = upto;
    return 0;
}

void tsj_weigh_lean(tsj_rule_t *r, int by, size_t n) {
    if (!by) { free(r->lean); r->lean = NULL; return; }
    if (!r->lean && !(r->lean = malloc((n + 1) * sizeof *r->lean))) return;
    for (size_t i = 0; i < n; i++) r->lean[i] = weigh(r->live[i], by, r->nlive);
}

static struct tsj_work *new_work(tsj_from_t *from, size_t n) {
    struct tsj_work *k = calloc(1, sizeof *k);
    if (k) { k->from = from; k->n = n; }
    return k;
}
/* From the strength on. */
static int load_lean(tsj_rule_t *r, const uint8_t *in, size_t inlen, size_t *at) {
    struct tsj_work *k = r->work;
    if (inlen - *at < 2) return -1;
    k->by = in[(*at)++]; k->nlively = r->nlive = in[(*at)++];
    if (k->by < 1 || k->by > 16 || k->nlively < 1 || k->nlively > MAXLEAN) { k->nlively = 0; return -1; }
    if (!(r->lean = malloc((k->n + 1) * sizeof *r->lean))) return -1;
    for (int j = 0; j < k->nlively; j++)
        if (get_source(in, inlen, at, k->from, OP_ONE, &k->lively[j]) || get_by(in, inlen, at, &k->lively[j])) return -1;
    return 0;
}

int tsj_add_lean(tsj_rule_t *r, const tsj_head_t *h, tsj_from_t *from, size_t n) {
    size_t at = 1;
    tsj_rule_t t;
    memset(&t, 0, sizeof t);
    t.work = new_work(from, n); t.live = malloc((n + 1) * sizeof *t.live);
    int rc = t.work && t.live ? load_lean(&t, h->b, h->len, &at) || tsj_more(&t, n) ? -1 : 0 : -1;
    if (!rc) {
        free(r->lean); free(r->live);
        r->lean = t.lean; r->live = t.live; r->nlive = t.nlive;
        t.lean = NULL; t.live = NULL;
    }
    tsj_free(&t);
    return rc;
}

int tsj_load(tsj_rule_t *r, const uint8_t *in, size_t inlen, size_t *at, int bits, tsj_from_t *from, size_t n) {
    uint64_t v;
    int scale;
    memset(r, 0, sizeof *r);
    if (*at >= inlen || in[*at] > 6 || (in[*at] & 3) > TSJ_SAME) return -1;
    r->kind = in[*at] & 3; r->bits = bits;
    int lean = in[(*at)++] >> 2;
    if (r->kind == TSJ_SAME && !bits) return -1;
    struct tsj_work *k = r->work = new_work(from, n);
    if (!k || (lean && load_lean(r, in, inlen, at))) goto bad;
    if (r->kind == TSJ_USUAL) {
        if (!lean) goto bad;
        goto good;
    }
    if (!(r->known = calloc(n + 1, sizeof *r->known))) goto bad;
    if (r->kind == TSJ_SAME) {
        if (*at >= inlen) goto bad;
        int op = in[(*at)++];
        if (op >= NOP || get_source(in, inlen, at, from, op, &k->src[0])) goto bad;
        k->nsrc = 1;
        goto good;
    }
    if (*at >= inlen || in[*at] > 62) goto bad;
    r->shift = in[(*at)++];
    if (bits) {
        if (get_scale(in, inlen, at, &scale)) goto bad;
        r->fix = ldexp(1, scale); r->unfix = ldexp(1, -scale);
    }
    int64_t one;
    if (get_weight(in, inlen, at, &one) || get_weight(in, inlen, at, &r->level) ||
        get_num(in, inlen, at, &v) || v >> TSJ_LAGS) goto bad;
    for (int l = 0; l < TSJ_LAGS; l++) if (v >> l & 1) {
        if (get_weight(in, inlen, at, &r->w[r->nlag])) goto bad;
        r->lag[r->nlag++] = l + 1;
    }
    k->one = (int64_t)((uint64_t)one + (r->shift ? (uint64_t)1 << (r->shift - 1) : 0));
    if (*at >= inlen || in[*at] > NSRC) goto bad;
    for (int left = in[(*at)++]; left > 0; left--) {
        feed_t *s = &k->src[k->nsrc];
        if (*at >= inlen || in[*at] >= NOP) goto bad;
        int op = in[(*at)++];
        if (get_source(in, inlen, at, from, op, s) || get_by(in, inlen, at, s)) goto bad;
        if (*at >= inlen || in[*at] >> NTERM) goto bad;
        s->terms = in[(*at)++];
        for (int t = 0; t < NTERM; t++) if (s->terms >> t & 1 && get_weight(in, inlen, at, &s->w[t])) goto bad;
        k->nsrc++;
    }
good:
    if (from->wait || !tsj_more(r, n)) return 0;
bad:
    tsj_free(r);
    return -1;
}

/* ---------------- finding the weights (encoder only) ---------------- */

#define ROWS   4096                 /* looked at, in runs */
#define RUN    512
#define NEAR   64                   /* columns considered */
#define PAIRED 24                   /* and two at a time */
#define NPEER  6                    /* columns, and pairs, that get as far as the fit */
#define NPAIR  TSJ_NPAIR
#define NOWN   (2 + TSJ_LAGS)
#define NREG   (NOWN + (NPEER + NPAIR) * NTERM)
#define MOST   24                   /* weights in all */
#define PROBE  64                   /* rows on which pairs are tried */

typedef struct { int op, a, b; } src_t;
typedef struct {
    size_t m, row[ROWS];
    double y[ROWS], res[ROWS], wt[ROWS], vw[ROWS];
    double near[NEAR + 1][ROWS];    /* difference of each column near by */
    double v[NREG][ROWS], unit[NREG], top[NREG];
    double g[NREG][NREG], b[NREG], q[MOST][NREG];
    double w[NREG];
    int pick[MOST], np;
    src_t src[NPEER + NPAIR]; int nsrc;
} fit_t;

static double at_row(tsj_col_t c, size_t i) { return c.v[i * c.step]; }
static double value_of(tsj_col_t a, tsj_col_t b, int op, size_t i) { return combine(op, at_row(a, i), at_row(b, i)); }
static double gap(double x, double y) { double d = x - y; return d - d == 0 ? d : 0; }

/* Rows to look at: all, or some runs of them. The 17 before each are there. */
static void choose_rows(fit_t *f, const tsj_job_t *j) {
    size_t first = TSJ_LAGS + 1, of = j->n - first;
    f->m = 0;
    if (of <= ROWS) { for (size_t i = first; i < j->n; i++) if (!j->hole[i]) f->row[f->m++] = i; return; }
    size_t runs = ROWS / RUN, skip = (of - RUN) / (runs - 1);
    for (size_t r = 0; r < runs; r++)
        for (size_t i = first + r * skip, e = i + RUN; i < e; i++) if (!j->hole[i]) f->row[f->m++] = i;
}

static double average(const double *x, size_t m) {
    double s = 0;
    for (size_t i = 0; i < m; i++) s += fabs(x[i]);
    return m ? s / (double)m : 0;
}
/* Far misses count by their size, not its square: bits go with the logarithm. */
static void reweigh(fit_t *f, double least) {
    double u = average(f->res, f->m) + least;
    for (size_t i = 0; i < f->m; i++) f->wt[i] = 1 / (u + fabs(f->res[i]));
}
static double dot(const double *a, const double *b, size_t m) {
    typedef double two_t __attribute__((vector_size(16), aligned(8)));
    two_t s = {0, 0}, t = {0, 0};
    size_t i = 0;
    for (; i + 4 <= m; i += 4) {
        s += *(const two_t *)(a + i) * *(const two_t *)(b + i);
        t += *(const two_t *)(a + i + 2) * *(const two_t *)(b + i + 2);
    }
    for (; i < m; i++) s[0] += a[i] * b[i];
    return s[0] + s[1] + t[0] + t[1];
}
/* a in terms of the weights, for all products it takes part in */
static const double *weighed(fit_t *f, const double *a) {
    for (size_t i = 0; i < f->m; i++) f->vw[i] = a[i] * f->wt[i];
    return f->vw;
}

static void add_reg(fit_t *f, int r) {
    double u = average(f->v[r], f->m), top = 0;
    f->unit[r] = u > 0 ? 1 / u : 0;
    for (size_t i = 0; i < f->m; i++) {
        if (fabs(f->v[r][i]) > top) top = fabs(f->v[r][i]);
        f->v[r][i] *= f->unit[r];
    }
    f->top[r] = top;
}

/* The least squares for the picks so far, f->w in units of the regressors. */
static int solve(fit_t *f) {
    double l[MOST][MOST], z[MOST];
    for (int i = 0; i < f->np; i++) {
        const int p = f->pick[i];
        double s;
        for (int k = 0; k <= i; k++) {
            s = f->g[p][f->pick[k]] * (k == i ? 1 + 1e-12 : 1);
            for (int t = 0; t < k; t++) s -= l[i][t] * l[k][t];
            if (k < i) l[i][k] = s / l[k][k];
        }
        if (!(s > 1e-13 * f->g[p][p])) return 0;
        l[i][i] = sqrt(s);
        s = f->b[p];
        for (int t = 0; t < i; t++) s -= l[i][t] * z[t];
        z[i] = s / l[i][i];
    }
    for (int i = f->np - 1; i >= 0; i--) {
        double s = z[i];
        for (int t = i + 1; t < f->np; t++) s -= l[t][i] * f->w[f->pick[t]];
        f->w[f->pick[i]] = s / l[i][i];
    }
    return 1;
}
static void residual(fit_t *f) {
    memcpy(f->res, f->y, f->m * sizeof *f->y);
    for (int k = 0; k < f->np; k++) {
        const double w = f->w[f->pick[k]], *v = f->v[f->pick[k]];
        for (size_t i = 0; i < f->m; i++) f->res[i] -= w * v[i];
    }
}

/* Takes the regressors one by one, each time the one that helps most, for as
 * long as that pays for its weight in a column of n. */
static int fit_sum(fit_t *f, int nreg, size_t n, double least) {
    double g[NREG], b[NREG], e;
    char in[NREG] = {0};
    for (int i = 0; i < nreg; i++) {
        const double *v = weighed(f, f->v[i]);
        b[i] = f->b[i] = dot(v, f->y, f->m);
        g[i] = f->g[i][i] = dot(v, f->v[i], f->m);
    }
    e = dot(weighed(f, f->y), f->y, f->m);
    for (f->np = 0; f->np < MOST; ) {
        int best = -1;
        double most = 0;
        for (int i = 0; i < nreg; i++) {
            if (in[i] || !(g[i] > 1e-11 * f->g[i][i])) continue;
            if (b[i] * b[i] / g[i] > most) { most = b[i] * b[i] / g[i]; best = i; }
        }
        double bits = best < 0 ? 0 : most < e ? log2(e / (e - most)) / 2 : 9;
        if (bits * (double)n < 40 || bits * (double)f->m < 6) break;
        in[best] = 1;
        const double *v = weighed(f, f->v[best]);
        for (int i = 0; i < nreg; i++)                 /* the row that is needed, not all of them */
            if (!in[i]) f->g[best][i] = f->g[i][best] = dot(v, f->v[i], f->m);
        double d = sqrt(g[best]), *q = f->q[f->np], c = b[best] / d;
        for (int i = 0; i < nreg; i++) {
            q[i] = f->g[best][i];
            for (int k = 0; k < f->np; k++) q[i] -= f->q[k][best] * f->q[k][i];
            q[i] /= d;
        }
        for (int i = 0; i < nreg; i++) { b[i] -= q[i] * c; g[i] -= q[i] * q[i]; }
        f->pick[f->np++] = best;
        e -= most;
        if (!(e > 0)) break;
    }
    if (!f->np || !solve(f)) return 0;
    residual(f);
    for (int again = 0; again < 2; again++) {
        reweigh(f, least);
        for (int i = 0; i < f->np; i++) {
            const int p = f->pick[i];
            const double *v = weighed(f, f->v[p]);
            for (int k = 0; k <= i; k++) {
                int o = f->pick[k];
                f->g[p][o] = f->g[o][p] = dot(v, f->v[o], f->m);
            }
            f->b[p] = dot(v, f->y, f->m);
        }
        if (!solve(f)) return 0;
        residual(f);
    }
    return 1;
}

/* Pairs of columns that together say what this one is, but for a factor. */
static int look_for_pairs(const tsj_job_t *j, tsj_from_t *from, tsj_pair_t *out) {
    enum { most = NPAIR };
    double x[PAIRED + 1][PROBE], y[PROBE], z[PROBE], usual = 0, mid = 0;
    int m = 0, k = from->left < PAIRED ? from->left : PAIRED, n = 0;
    size_t row[PROBE];
    if (k < 2) return 0;
    for (int i = 0; i < PROBE; i++) {
        size_t r = (size_t)(((double)i + 0.5) * (double)j->n / PROBE);
        if (r < j->n && !j->hole[r] && j->s[r] - j->s[r] == 0) { row[m] = r; y[m++] = j->s[r]; mid += j->s[r]; }
    }
    if (m < PROBE / 2) return 0;
    mid /= m;
    for (int i = 0; i < m; i++) usual += fabs(y[i] - mid);
    usual /= m;
    if (!(usual > 0) || usual - usual != 0) return 0;
    for (int c = 1; c <= k; c++) {
        tsj_col_t col = from->get(from, c);
        for (int i = 0; i < m; i++) x[c][i] = at_row(col, row[i]);
    }
    for (int a = 2; a <= k; a++) for (int b = 1; b < a; b++) for (int op = OP_MUL; op < NOP; op++) {
        double yz = 0, zz = 0, miss = 0;
        int bad = 0;
        for (int i = 0; i < m; i++) {
            z[i] = combine(op, x[a][i], x[b][i]);
            if (z[i] - z[i] != 0) { z[i] = 0; bad++; }
            yz += y[i] * z[i]; zz += z[i] * z[i];
        }
        if (bad * 4 > m || !(zz > 0) || zz - zz != 0) continue;
        double w = yz / zz, some = 1 / usual;
        for (int i = 0; i < m; i++) { double e = fabs(y[i] - w * z[i]) * some; miss += e < 1 ? e : 1; }
        if (!(miss < 0.5 * m)) continue;               /* far off: no need for care */
        miss = 0;
        for (int again = 0; again < 2; again++) {      /* most of them, not all */
            yz = zz = 0;
            for (int i = 0; i < m; i++) {
                double u = 1 / (fabs(y[i] - w * z[i]) + usual * 1e-9);
                yz += u * y[i] * z[i]; zz += u * z[i] * z[i];
            }
            w = yz / zz;
        }
        for (int i = 0; i < m; i++) { double e = fabs(y[i] - w * z[i]) / usual; miss += e < 1 ? e : 1; }
        miss /= m;
        if (!(miss < 0.25)) continue;
        int at = n < most ? n++ : most;
        for (; at > 0 && miss < out[at - 1].miss; at--) if (at < most) out[at] = out[at - 1];
        if (at < most) { out[at].miss = miss; out[at].op = op; out[at].a = a; out[at].b = b; }
    }
    return n;
}
static int find_pairs(tsj_job_t *j, tsj_from_t *from) {
    if (j->npair < 0) j->npair = look_for_pairs(j, from, j->pair);
    return j->npair;
}

/* The power of two that puts `top` just under 2^30. */
static int scale_for(double top, int width) {
    int e;
    if (!(top > 0) || top - top != 0) return 0;
    frexp(top, &e);
    e = width - e;
    return e > MAXSCALE ? MAXSCALE : e < -MAXSCALE ? -MAXSCALE : e;
}

static void put_source(tsj_head_t *h, src_t s) {
    put_num(h, (uint64_t)s.a);
    if (s.op != OP_ONE) put_num(h, (uint64_t)s.b);
}

int tsj_find_sum(tsj_job_t *j, tsj_from_t *from, tsj_head_t *h) {
    if (j->n < 128) return 0;
    fit_t *f = malloc(sizeof *f);
    int ok = 0, nreg = NOWN;
    if (!f) return 0;
    choose_rows(f, j);
    if (f->m < 64) goto done;
    const size_t m = f->m;
    const int64_t *n = j->own;
    for (size_t i = 0; i < m; i++) {
        size_t r = f->row[i];
        f->y[i] = (double)sub(n[r], n[r - 1]);
        f->v[0][i] = 1; f->v[1][i] = (double)n[r - 1];
        for (size_t l = 1; l <= TSJ_LAGS; l++) f->v[1 + l][i] = (double)sub(n[r - l], n[r - l - 1]);
    }
    for (int r = 0; r < NOWN; r++) add_reg(f, r);
    const double least = j->bits ? 1 : 0.5;
    memcpy(f->res, f->y, m * sizeof *f->y);
    reweigh(f, least);
    if (fit_sum(f, NOWN, j->n, least)) reweigh(f, least);
    else { memcpy(f->res, f->y, m * sizeof *f->y); f->np = 0; }

    /* which columns follow what is left? One at a time, and less what they do */
    int near = from->left < NEAR ? from->left : NEAR, np = find_pairs(j, from);
    f->nsrc = 0;
    for (int p = 0; p < np; p++) f->src[f->nsrc++] = (src_t){j->pair[p].op, j->pair[p].a, j->pair[p].b};
    for (int c = 1; c <= near; c++) {
        tsj_col_t col = from->get(from, c);
        for (size_t i = 0; i < m; i++) f->near[c][i] = gap(at_row(col, f->row[i]), at_row(col, f->row[i] - 1));
    }
    double left[ROWS], size[NEAR + 1];
    for (int c = 1; c <= near; c++) size[c] = dot(weighed(f, f->near[c]), f->near[c], m);
    char used[NEAR + 1] = {0};
    memcpy(left, f->res, m * sizeof *left);
    for (int k = 0; k < NPEER; k++) {
        double most = 0, by = 0, all;
        const double *lw = weighed(f, left);
        int best = 0;
        all = dot(lw, left, m);
        for (int c = 1; c <= near; c++) if (!used[c]) {
            double xx = size[c], xy = dot(lw, f->near[c], m);
            if (xx > 0 && xy * xy / xx > most) { most = xy * xy / xx; by = xy / xx; best = c; }
        }
        if (!best || most * (double)m < 8 * all) break;
        used[best] = 1;
        for (size_t i = 0; i < m; i++) left[i] -= by * f->near[best][i];
        f->src[f->nsrc].op = OP_ONE; f->src[f->nsrc].a = f->src[f->nsrc].b = best; f->nsrc++;
    }
    int scale[NPEER + NPAIR];
    for (int k = 0; k < f->nsrc; k++) {
        const src_t s = f->src[k];
        tsj_col_t a = from->get(from, s.a), b = from->get(from, s.b);
        double top = 0;
        for (size_t i = 0; i < m; i++) {
            double x[5];
            for (size_t l = 0; l < 5; l++) x[l] = value_of(a, b, s.op, f->row[i] - l);
            if (fabs(x[0]) > top && x[0] - x[0] == 0) top = fabs(x[0]);
            f->v[nreg][i] = gap(x[0], x[1]); f->v[nreg + 1][i] = gap(x[1], 0);
            for (int l = 1; l < 4; l++) f->v[nreg + 1 + l][i] = gap(x[l], x[l + 1]);
        }
        scale[k] = scale_for(top, 29);                 /* twice the largest seen still fits */
        const double u = ldexp(1, scale[k]);
        for (int t = 0; t < NTERM; t++) {
            for (size_t i = 0; i < m; i++) f->v[nreg + t][i] *= u;
            add_reg(f, nreg + t);
        }
        nreg += NTERM;
    }
    if (nreg > NOWN) {
        double was = f->np ? average(f->res, m) : average(f->y, m);
        double w0[NREG]; int p0[MOST], n0 = f->np;
        memcpy(w0, f->w, sizeof w0); memcpy(p0, f->pick, sizeof p0);
        if (!fit_sum(f, nreg, j->n, least) || average(f->res, m) > was) {
            memcpy(f->w, w0, sizeof w0); memcpy(f->pick, p0, sizeof p0); f->np = n0;
            residual(f);
        }
    }
    if (!f->np) goto done;

    /* to whole numbers, no finer than the usual miss has use for */
    double sum = 1, err = average(f->res, m) + 0.2;
    int low[NREG];
    int64_t iw[NREG] = {0};
    for (int k = 0; k < f->np; k++) { int p = f->pick[k]; f->w[p] *= f->unit[p]; sum += fabs(f->w[p]) * f->top[p]; }
    int e;
    frexp(sum, &e);
    int shift = 60 - e;
    if (shift < 0) goto done;
    if (shift > 60) shift = 60;
    for (int k = 0; k < f->np; k++) {
        int p = f->pick[k];
        frexp(err / 4 / (f->top[p] + 1), &e);
        int s = shift + e - 1;
        s = s < 0 ? 0 : s > 60 ? 60 : s;
        double w = floor(ldexp(f->w[p], shift - s) + 0.5);
        if (!(fabs(w) < ldexp(1, 62 - s))) goto done;
        low[p] = s;
        iw[p] = (int64_t)((uint64_t)(int64_t)w << s);
    }
    h->len = 0;
    h->b[h->len++] = TSJ_SUM;
    h->b[h->len++] = (uint8_t)shift;
    if (j->bits) put_num(h, zig(j->scale));
    put_weight(h, iw[0], iw[0] ? low[0] : 0);
    put_weight(h, iw[1], iw[1] ? low[1] : 0);
    uint64_t mask = 0;
    for (int l = 0; l < TSJ_LAGS; l++) if (iw[2 + l]) mask |= (uint64_t)1 << l;
    put_num(h, mask);
    for (int l = 0; l < TSJ_LAGS; l++) if (iw[2 + l]) put_weight(h, iw[2 + l], low[2 + l]);
    size_t count = h->len++;
    h->b[count] = 0;
    for (int k = 0; k < f->nsrc; k++) {
        const int r = NOWN + k * NTERM;
        int terms = 0;
        for (int t = 0; t < NTERM; t++) terms |= (iw[r + t] != 0) << t;
        if (!terms) continue;
        h->b[count]++;
        h->b[h->len++] = (uint8_t)f->src[k].op;
        put_source(h, f->src[k]);
        put_num(h, zig(scale[k]));
        h->b[h->len++] = (uint8_t)terms;
        for (int t = 0; t < NTERM; t++) if (iw[r + t]) put_weight(h, iw[r + t], low[r + t]);
    }
    ok = 1;
done:
    free(f);
    return ok;
}

int tsj_find_same(tsj_job_t *j, tsj_from_t *from, tsj_head_t *h) {
    const tsj_pair_t *p = j->pair;
    if (!j->bits || !find_pairs(j, from) || !(p->miss < 1e-6)) return 0;
    h->len = 0;
    h->b[h->len++] = TSJ_SAME;
    h->b[h->len++] = (uint8_t)p->op;
    put_source(h, (src_t){p->op, p->a, p->b});
    return 1;
}

/* The columns that are lively when this one is. */
int tsj_find_lean(const tsj_job_t *j, const int64_t *miss, tsj_from_t *from, const tsj_head_t *was, tsj_head_t *h) {
    enum { TRY = 16 };
    size_t n = j->n < ROWS ? j->n : ROWS, first = (j->n - n) / 2;
    int near = from->left < TRY ? from->left : TRY, k = 0, who[MAXLEAN], scale[MAXLEAN];
    double best[MAXLEAN];
    if (!near || n < 128) return 0;
    int32_t *mine = calloc(2 * n, sizeof *mine), *its = mine + n, *room = malloc((PAST + n) * sizeof *room), *x = room + PAST;
    if (!mine || !room) goto done;
    int size = 0;
    for (size_t i = 0; i < n; i++) {
        if (j->hole[first + i]) continue;
        int len = bits_of(zig(miss[first + i])) * 16;
        if (i) mine[i] = len - size;
        size += (len - size) / 4;
    }
    double mm = 0;
    for (size_t i = 0; i < n; i++) mm += (double)mine[i] * mine[i];
    for (int c = 1; c <= near; c++) {
        tsj_col_t col = from->get(from, c);
        double step = 0, top = 0;                      /* the smallest there is counts as one */
        for (size_t i = 1; i < n; i++) {
            double v = at_row(col, first + i), d = fabs(gap(v, at_row(col, first + i - 1)));
            if (d > 0 && (step == 0 || d < step)) step = d;
            if (v - v == 0 && fabs(v) > top) top = fabs(v);
        }
        if (step == 0) continue;
        int s = scale_for(step, 1), most = scale_for(top, 29);
        if (s > most) s = most;
        col.v += first * col.step;
        feed_t f;
        memset(&f, 0, sizeof f);
        f.a = f.b = col; f.by = ldexp(1, s);
        narrow(x, &f, 0, n);
        memset(its, 0, n * sizeof *its);
        add_lively(its, x, &f.size, 0, n);
        double mx = 0, xx = 0;
        for (size_t i = 0; i < n; i++) { mx += (double)mine[i] * its[i]; xx += (double)its[i] * its[i]; }
        double r = xx > 0 && mm > 0 ? mx / sqrt(xx * mm) : 0;
        if (r < 0.08) continue;
        int at = k < MAXLEAN ? k++ : MAXLEAN;
        for (; at > 0 && r > best[at - 1]; at--) if (at < MAXLEAN) { best[at] = best[at - 1]; who[at] = who[at - 1]; scale[at] = scale[at - 1]; }
        if (at < MAXLEAN) { best[at] = r; who[at] = c; scale[at] = s; }
    }
done:
    free(mine); free(room);
    if (!k) return 0;
    h->len = 0;
    h->b[h->len++] = (uint8_t)((was->len ? was->b[0] : TSJ_USUAL) | 4);
    h->b[h->len++] = 8;
    h->b[h->len++] = (uint8_t)k;
    for (int i = 0; i < k; i++) { put_num(h, (uint64_t)who[i]); put_num(h, zig(scale[i])); }
    if (was->len) { memcpy(h->b + h->len, was->b + 1, was->len - 1); h->len += was->len - 1; }
    return 1;
}
