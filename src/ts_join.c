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
#include "cm.h"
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

/* Loops that a compiler makes several numbers at a time of. What they add up is in
 * four sums that go round, so it is the same on any processor. */
typedef double v4_t __attribute__((vector_size(32), aligned(8), may_alias));
#define V4(p) (*(const v4_t *)(p))
static inline double all_of(const v4_t *s) { return (*s)[0] + (*s)[1] + (*s)[2] + (*s)[3]; }

/* A source in 30 bits, unless there is one that is not a number that small. */
CM_HOT static int fix_all(int32_t *x, const double *v, double by, size_t m) {
    int bad = 0;
    for (size_t t = 0; t < m; t++) {
        double u = v[t] * by;
        int ok = (u > -NARROW) & (u < NARROW);
        x[t] = (int32_t)(ok ? u : 0);
        bad |= !ok;
    }
    return bad;
}
CM_HOT static void combine_all(double *z, int op, const double *a, const double *b, size_t m) {
    switch (op) {
    case OP_MUL:   for (size_t t = 0; t < m; t++) z[t] = combine(OP_MUL, a[t], b[t]); break;
    case OP_DIV:   for (size_t t = 0; t < m; t++) z[t] = combine(OP_DIV, a[t], b[t]); break;
    case OP_UNDER: for (size_t t = 0; t < m; t++) z[t] = combine(OP_UNDER, a[t], b[t]); break;
    default:       for (size_t t = 0; t < m; t++) z[t] = combine(op, a[t], b[t]); break;
    }
}
static const double *in_a_row(double *d, tsj_col_t c, size_t i, size_t m) {
    const double *v = c.v + i * c.step;
    if (c.step == 1) return v;
    for (size_t t = 0; t < m; t++) d[t] = v[t * c.step];
    return d;
}

/* A source in 30 bits, for m rows from row i on; x[-1] is the one before. */
static void narrow(int32_t *x, feed_t *s, size_t i, size_t m) {
    double a[TSJ_PACE], b[TSJ_PACE];
    const double *v = in_a_row(a, s->a, i, m);
    memcpy(x - PAST, s->past, sizeof s->past);
    if (s->op != OP_ONE) { combine_all(a, s->op, v, in_a_row(b, s->b, i, m), m); v = a; }
    if (fix_all(x, v, s->by, m)) {
        int32_t held = s->past[PAST - 1];
        for (size_t t = 0; t < m; t++) x[t] = held = (int32_t)tsj_fixed(v[t], s->by, NARROW, held);
    }
    memmove(s->past, x + m - PAST, sizeof s->past);
}

CM_HOT static void add_term(int64_t *sum, const int32_t *x, int term, int64_t w, size_t i, size_t m) {
    const uint64_t u = (uint64_t)w;
    uint64_t *t = (uint64_t *)sum;
    const size_t lag = term > 1 ? (size_t)term - 1 : 0, from = i > lag ? 0 : lag + 1 - i;
    if (term == 1) for (size_t k = from; k < m; k++) t[k] += u * (uint64_t)(int64_t)x[(ptrdiff_t)k - 1];
    else for (size_t k = from; k < m; k++) t[k] += u * (uint64_t)((int64_t)x[(ptrdiff_t)(k - lag)] - x[(ptrdiff_t)(k - lag) - 1]);
}

/* How long a column's differences are against what they have been of late, in
 * sixteenths of a bit. */
CM_BITS static void add_lively(int32_t *sum, const int32_t *x, int *was, size_t i, size_t m) {
    int size = *was;
    for (size_t k = i == 0; k < m; k++) {
        int len = bits_of(zig((int64_t)x[k] - x[(ptrdiff_t)k - 1])) * 16;
        sum[k] += len - size;
        size += (len - size) / 4;
    }
    *was = size;
}

CM_HOT static void weigh(int16_t *lean, const int32_t *live, int by, int k, size_t n) {
    switch (k) {                                   /* a constant divides quicker */
    case 1:  for (size_t i = 0; i < n; i++) lean[i] = (int16_t)(live[i] * by / 8); break;
    case 2:  for (size_t i = 0; i < n; i++) lean[i] = (int16_t)(live[i] * by / 16); break;
    default: for (size_t i = 0; i < n; i++) lean[i] = (int16_t)(live[i] * by / 24); break;
    }
}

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
            weigh(r->lean + i, k->live, k->by, k->nlively, m);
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
    weigh(r->lean, r->live, by, r->nlive, n);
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
#define NEAR   TSJ_NEAR             /* columns considered */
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
    int all, at[ROWS];              /* which of the rows that a tsj_seen_t has; all of them */
    double y[ROWS], res[ROWS], wt[ROWS], vw[ROWS];
    double near[NEAR + 1][ROWS];    /* difference of each column near by, if not all */
    double v[NREG][ROWS], unit[NREG], top[NREG];
    double g[NREG][NREG], b[NREG], q[MOST][NREG];
    double w[NREG];
    int pick[MOST], np;
    src_t src[NPEER + NPAIR]; int nsrc;
} fit_t;

static inline double gap(double x, double y) { double d = x - y; return d - d == 0 ? d : 0; }

/* Rows to look at: all, or some runs of them. The 17 before each are there. */
typedef struct { size_t runs, len, skip; } plan_t;
static plan_t plan_for(size_t n) {
    size_t of = n - (TSJ_LAGS + 1);
    if (of <= ROWS) return (plan_t){1, of, 0};
    return (plan_t){ROWS / RUN, RUN, (of - RUN) / (ROWS / RUN - 1)};
}

static void choose_rows(fit_t *f, const tsj_job_t *j) {
    const plan_t p = plan_for(j->n);
    f->m = 0;
    for (size_t r = 0, k = 0; r < p.runs; r++)
        for (size_t i = TSJ_LAGS + 1 + r * p.skip, e = i + p.len; i < e; i++, k++)
            if (!j->hole[i]) { f->at[f->m] = (int)k; f->row[f->m++] = i; }
    f->all = f->m == p.runs * p.len;
}

/* What there is to know of a column that may help others. */
#define REACH 4                     /* rows back that a term goes */
struct tsj_seen {
    size_t n;
    double gap[ROWS];               /* the difference, at each of the rows */
    double win[ROWS + ROWS / RUN * REACH];     /* the runs, and what comes before them */
    double probe[PROBE];
    int32_t lively[ROWS];           /* rows from the middle */
    double size;                    /* of lively, squared; 0: it is no use */
    int scale;
};
static size_t place(plan_t p, size_t i) { return i + REACH * (i / p.len + 1); }     /* of a row in win */
static size_t probe_row(size_t i, size_t n) { return (size_t)(((double)i + 0.5) * (double)n / PROBE); }

/* The power of two that puts `top` just under 2^30. */
static int scale_for(double top, int width) {
    int e;
    if (!(top > 0) || top - top != 0) return 0;
    frexp(top, &e);
    e = width - e;
    return e > MAXSCALE ? MAXSCALE : e < -MAXSCALE ? -MAXSCALE : e;
}

CM_HOT static void all_gaps(double *g, const double *v, size_t m) {
    for (size_t i = 0; i < m; i++) g[i] = gap(v[i], v[(ptrdiff_t)i - 1]);
}
CM_HOT static void numbers(double *g, const double *v, size_t m) {
    for (size_t i = 0; i < m; i++) g[i] = gap(v[i], 0);
}
/* The smallest step there is, and the largest number. */
CM_HOT static void step_and_top(const double *v, size_t n, double *step, double *top) {
    const double inf = HUGE_VAL;
    v4_t s = {inf, inf, inf, inf}, t = {0, 0, 0, 0};
    double low[4], high[4];
    size_t i = 1;
    for (int k = 0; k < 4; k++) { low[k] = s[k]; high[k] = t[k]; }
    for (; i < n; i++) {
        double d = fabs(gap(v[i], v[i - 1])), a = v[i] - v[i] == 0 ? fabs(v[i]) : 0;
        d = d > 0 ? d : inf;
        low[i & 3] = d < low[i & 3] ? d : low[i & 3];
        high[i & 3] = a > high[i & 3] ? a : high[i & 3];
    }
    for (int k = 1; k < 4; k++) { if (low[k] < low[0]) low[0] = low[k]; if (high[k] > high[0]) high[0] = high[k]; }
    *step = low[0] < inf ? low[0] : 0;
    *top = high[0];
}

tsj_seen_t *tsj_look(tsj_col_t c, size_t n) {
    if (n < 128 || !c.v) return NULL;
    struct tsj_seen *s = malloc(sizeof *s);
    if (!s) return NULL;
    const plan_t p = plan_for(n);
    s->n = n;
    for (size_t r = 0; r < p.runs; r++) {
        double *w = s->win + r * (p.len + REACH);
        const double *v = c.v + (TSJ_LAGS + 1 - REACH + r * p.skip) * c.step;
        for (size_t i = 0; i < p.len + REACH; i++) w[i] = v[i * c.step];
        all_gaps(s->gap + r * p.len, w + REACH, p.len);
    }
    for (size_t i = 0; i < PROBE; i++) s->probe[i] = c.v[probe_row(i, n) * c.step];

    size_t m = n < ROWS ? n : ROWS;
    double d[ROWS], step, top;
    int32_t room[PAST + ROWS];
    feed_t f;
    memset(&f, 0, sizeof f);
    f.a.v = in_a_row(d, c, (n - m) / 2, m); f.a.step = 1; f.b = f.a;
    step_and_top(f.a.v, m, &step, &top);           /* the smallest there is counts as one */
    s->size = 0;
    if (step == 0) return s;
    int most = scale_for(top, 29);
    s->scale = scale_for(step, 1);
    if (s->scale > most) s->scale = most;
    f.by = ldexp(1, s->scale);
    narrow(room + PAST, &f, 0, m);
    memset(s->lively, 0, sizeof s->lively);
    add_lively(s->lively, room + PAST, &f.size, 0, m);
    int64_t sum = 0;
    for (size_t i = 0; i < m; i++) sum += (int64_t)s->lively[i] * s->lively[i];
    s->size = (double)sum;
    return s;
}
void tsj_forget(tsj_seen_t *s) { free(s); }

static const struct tsj_seen *see(tsj_job_t *j, tsj_from_t *from, int back) {
    const struct tsj_seen *s = from->seen ? from->seen(from, back, j->n) : NULL;
    if (s) return s;
    if (!j->mine[back]) j->mine[back] = tsj_look(from->get(from, back), j->n);
    return j->mine[back];
}
void tsj_done(tsj_job_t *j) {
    for (int c = 0; c <= NEAR; c++) { free(j->mine[c]); j->mine[c] = NULL; }
}

CM_HOT static double average(const double *x, size_t m) {
    double s[4] = {0};
    v4_t t = {0, 0, 0, 0};
    size_t i = 0;
    for (; i + 4 <= m; i += 4) { v4_t v = V4(x + i), a; for (int k = 0; k < 4; k++) a[k] = fabs(v[k]); t += a; }
    for (int k = 0; k < 4; k++) s[k] = t[k];
    for (; i < m; i++) s[0] += fabs(x[i]);
    return m ? (s[0] + s[1] + s[2] + s[3]) / (double)m : 0;
}
/* Far misses count by their size, not its square: bits go with the logarithm. */
CM_HOT static void weights(double *wt, const double *res, double u, size_t m) {
    for (size_t i = 0; i < m; i++) wt[i] = 1 / (u + fabs(res[i]));
}
static void reweigh(fit_t *f, double least) { weights(f->wt, f->res, average(f->res, f->m) + least, f->m); }

/* a with each of k others */
CM_HOT static void dots(double *out, const double *a, const double *const *b, int k, size_t m) {
    const size_t whole = m & ~(size_t)3;
    for (int j = 0; j < k; j += 4) {
        const double *const b0 = b[j], *const b1 = b[j + 1 < k ? j + 1 : j], *const b2 = b[j + 2 < k ? j + 2 : j], *const b3 = b[j + 3 < k ? j + 3 : j];
        v4_t s = {0, 0, 0, 0}, t = s, u = s, v = s;
        for (size_t i = 0; i < whole; i += 4) {
            const v4_t x = V4(a + i);
            s += x * V4(b0 + i); t += x * V4(b1 + i); u += x * V4(b2 + i); v += x * V4(b3 + i);
        }
        for (size_t i = whole; i < m; i++) { s[0] += a[i] * b0[i]; t[0] += a[i] * b1[i]; u[0] += a[i] * b2[i]; v[0] += a[i] * b3[i]; }
        out[j] = all_of(&s);
        if (j + 1 < k) out[j + 1] = all_of(&t);
        if (j + 2 < k) out[j + 2] = all_of(&u);
        if (j + 3 < k) out[j + 3] = all_of(&v);
    }
}
/* a with itself and with y, under the weights */
CM_HOT static void two_dots(double *aa, double *ay, const double *a, const double *y, const double *wt, size_t m) {
    const size_t whole = m & ~(size_t)3;
    v4_t s = {0, 0, 0, 0}, t = s;
    for (size_t i = 0; i < whole; i += 4) {
        const v4_t v = V4(a + i), x = v * V4(wt + i);
        s += x * v; t += x * V4(y + i);
    }
    for (size_t i = whole; i < m; i++) { double x = a[i] * wt[i]; s[0] += x * a[i]; t[0] += x * y[i]; }
    *aa = all_of(&s); *ay = all_of(&t);
}
/* a in terms of the weights, for all products it takes part in */
CM_HOT static void times(double *z, const double *a, const double *wt, size_t m) {
    for (size_t i = 0; i < m; i++) z[i] = a[i] * wt[i];
}
static const double *weighed(fit_t *f, const double *a) {
    times(f->vw, a, f->wt, f->m);
    return f->vw;
}
CM_HOT static void take_off(double *res, const double *v, double w, size_t m) {
    for (size_t i = 0; i < m; i++) res[i] -= w * v[i];
}
CM_HOT static double scale_all(double *v, double by, size_t m) {
    double top[4] = {0};
    size_t i = 0;
    for (; i + 4 <= m; i += 4) for (int k = 0; k < 4; k++) {
        double a = fabs(v[i + k]);
        top[k] = a > top[k] ? a : top[k];
        v[i + k] *= by;
    }
    for (; i < m; i++) { if (fabs(v[i]) > top[0]) top[0] = fabs(v[i]); v[i] *= by; }
    for (int k = 1; k < 4; k++) if (top[k] > top[0]) top[0] = top[k];
    return top[0];
}

static void add_reg(fit_t *f, int r) {
    double u = average(f->v[r], f->m);
    f->unit[r] = u > 0 ? 1 / u : 0;
    f->top[r] = scale_all(f->v[r], f->unit[r], f->m);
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
    for (int k = 0; k < f->np; k++) take_off(f->res, f->v[f->pick[k]], f->w[f->pick[k]], f->m);
}

/* Takes the regressors one by one, each time the one that helps most, for as
 * long as that pays for its weight in a column of n. */
static int fit_sum(fit_t *f, int nreg, size_t n, double least) {
    double g[NREG], b[NREG], e;
    char in[NREG] = {0};
    for (int i = 0; i < nreg; i++) {
        two_dots(&g[i], &b[i], f->v[i], f->y, f->wt, f->m);
        f->b[i] = b[i]; f->g[i][i] = g[i];
    }
    two_dots(&e, &e, f->y, f->y, f->wt, f->m);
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
        int other[NREG], k = 0;                        /* the row that is needed, not all of them */
        const double *with[NREG];
        double got[NREG];
        for (int i = 0; i < nreg; i++) if (!in[i]) { other[k] = i; with[k++] = f->v[i]; }
        dots(got, weighed(f, f->v[best]), with, k, f->m);
        while (k--) f->g[best][other[k]] = f->g[other[k]][best] = got[k];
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
            const double *with[MOST + 1];
            double got[MOST + 1];
            for (int k = 0; k <= i; k++) with[k] = f->v[f->pick[k]];
            with[i + 1] = f->y;
            dots(got, weighed(f, f->v[p]), with, i + 2, f->m);
            for (int k = 0; k <= i; k++) f->g[p][f->pick[k]] = f->g[f->pick[k]][p] = got[k];
            f->b[p] = got[i + 1];
        }
        if (!solve(f)) return 0;
        residual(f);
    }
    return 1;
}

/* Pairs of columns that together say what this one is, but for a factor. How far
 * off is z times that, against `usual`, by and large? 2 if it is no use. */
CM_HOT static double pair_miss(int op, const double *a, const double *b, const double *y, int m, double usual) {
    double z[PROBE], q[4], miss = 0;
    int bad = 0;
    v4_t yz = {0, 0, 0, 0}, zz = yz, off = yz;
    memset(z, 0, sizeof z);
    combine_all(z, op, a, b, (size_t)m);
    for (int i = 0; i < m; i++) { int ok = z[i] - z[i] == 0; z[i] = ok ? z[i] : 0; bad += !ok; }
    if (bad * 4 > m) return 2;
    for (int i = 0; i < PROBE; i += 4) { yz += V4(y + i) * V4(z + i); zz += V4(z + i) * V4(z + i); }
    double yy = all_of(&yz), all = all_of(&zz);
    if (!(all > 0) || all - all != 0) return 2;
    double w = yy / all, some = 1 / usual;
    for (int i = 0; i < PROBE; i += 4) {
        for (int k = 0; k < 4; k++) { double e = fabs(y[i + k] - w * z[i + k]) * some; q[k] = e < 1 ? e : 1; }
        off += V4(q);
    }
    if (!(all_of(&off) < 0.5 * m)) return 2;       /* far off: no need for care */
    for (int again = 0; again < 2; again++) {      /* most of them, not all */
        yy = all = 0;
        for (int i = 0; i < m; i++) {
            double u = 1 / (fabs(y[i] - w * z[i]) + usual * 1e-9);
            yy += u * y[i] * z[i]; all += u * z[i] * z[i];
        }
        w = yy / all;
    }
    for (int i = 0; i < m; i++) { double e = fabs(y[i] - w * z[i]) / usual; miss += e < 1 ? e : 1; }
    return miss / m;
}
static int look_for_pairs(tsj_job_t *j, tsj_from_t *from, tsj_pair_t *out) {
    enum { most = NPAIR };
    double x[PAIRED + 1][PROBE], y[PROBE] = {0}, usual = 0, mid = 0;
    int m = 0, k = from->left < PAIRED ? from->left : PAIRED, n = 0, at[PROBE];
    if (k < 2) return 0;
    for (int i = 0; i < PROBE; i++) {
        size_t r = probe_row((size_t)i, j->n);
        if (!j->hole[r] && j->s[r] - j->s[r] == 0) { at[m] = i; y[m++] = j->s[r]; mid += j->s[r]; }
    }
    if (m < PROBE / 2) return 0;
    mid /= m;
    for (int i = 0; i < m; i++) usual += fabs(y[i] - mid);
    usual /= m;
    if (!(usual > 0) || usual - usual != 0) return 0;
    for (int c = 1; c <= k; c++) {
        const struct tsj_seen *col = see(j, from, c);
        if (!col) return 0;
        for (int i = 0; i < m; i++) x[c][i] = col->probe[at[i]];
    }
    for (int a = 2; a <= k; a++) for (int b = 1; b < a; b++) for (int op = OP_MUL; op < NOP; op++) {
        double miss = pair_miss(op, x[a], x[b], y, m, usual);
        if (!(miss < 0.25)) continue;
        int to = n < most ? n++ : most;
        for (; to > 0 && miss < out[to - 1].miss; to--) if (to < most) out[to] = out[to - 1];
        if (to < most) { out[to].miss = miss; out[to].op = op; out[to].a = a; out[to].b = b; }
    }
    return n;
}
static int find_pairs(tsj_job_t *j, tsj_from_t *from) {
    if (j->npair < 0) j->npair = look_for_pairs(j, from, j->pair);
    return j->npair;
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
    const plan_t plan = plan_for(j->n);
    const int64_t *n = j->own;
    double z[ROWS + ROWS / RUN * TSJ_LAGS], all[ROWS];
    for (size_t r = 0; r < plan.runs; r++) {           /* its own differences, now and before */
        const int64_t *a = n + r * plan.skip;
        double *to = z + r * (plan.len + TSJ_LAGS);
        for (size_t i = 0; i < plan.len + TSJ_LAGS; i++) to[i] = (double)sub(a[i + 1], a[i]);
    }
    for (size_t i = 0; i < m; i++) { f->v[0][i] = 1; f->v[1][i] = (double)n[f->row[i] - 1]; }
    for (size_t l = 0; l <= TSJ_LAGS; l++) {
        double *v = l ? f->v[1 + l] : f->y, *to = f->all ? v : all;
        for (size_t r = 0; r < plan.runs; r++) memcpy(to + r * plan.len, z + r * (plan.len + TSJ_LAGS) + TSJ_LAGS - l, plan.len * sizeof *to);
        if (!f->all) for (size_t i = 0; i < m; i++) v[i] = all[f->at[i]];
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
    double left[ROWS], size[NEAR + 1];
    const double *gaps[NEAR + 1];                      /* [0]: what is left itself */
    memcpy(left, f->res, m * sizeof *left);
    gaps[0] = left;
    for (int c = 1; c <= near; c++) {
        const struct tsj_seen *col = see(j, from, c);
        double unused;
        if (!col) goto done;
        gaps[c] = col->gap;
        if (!f->all) {
            for (size_t i = 0; i < m; i++) f->near[c][i] = col->gap[f->at[i]];
            gaps[c] = f->near[c];
        }
        two_dots(&size[c], &unused, gaps[c], gaps[c], f->wt, m);
    }
    char used[NEAR + 1] = {0};
    for (int k = 0; k < NPEER; k++) {
        double most = 0, by = 0, with[NEAR + 1];
        int best = 0;
        dots(with, weighed(f, left), gaps, near + 1, m);
        for (int c = 1; c <= near; c++) if (!used[c]) {
            double xx = size[c], xy = with[c];
            if (xx > 0 && xy * xy / xx > most) { most = xy * xy / xx; by = xy / xx; best = c; }
        }
        if (!best || most * (double)m < 8 * with[0]) break;
        used[best] = 1;
        take_off(left, gaps[best], by, m);
        f->src[f->nsrc].op = OP_ONE; f->src[f->nsrc].a = f->src[f->nsrc].b = best; f->nsrc++;
    }
    int scale[NPEER + NPAIR];
    for (int k = 0; k < f->nsrc; k++) {
        const src_t s = f->src[k];
        const struct tsj_seen *a = see(j, from, s.a), *b = see(j, from, s.b);
        double top = 0;
        if (!a || !b) goto done;
        combine_all(z, s.op, a->win, b->win, plan.runs * (plan.len + REACH));
        for (int t = 0; t < NTERM; t++) {
            double *v = f->v[nreg + t], *to = f->all ? v : all;
            for (size_t r = 0; r < plan.runs; r++) {
                const double *w = z + r * (plan.len + REACH) + REACH;
                if (t == 1) numbers(to + r * plan.len, w - 1, plan.len);
                else all_gaps(to + r * plan.len, w - (t ? t - 1 : 0), plan.len);
            }
            if (!f->all) for (size_t i = 0; i < m; i++) v[i] = all[f->at[i]];
        }
        for (size_t i = 0; i < m; i++) {
            const double x = fabs(z[place(plan, (size_t)f->at[i])]);
            if (x > top && x - x == 0) top = x;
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

CM_HOT static int64_t both(const int32_t *a, const int32_t *b, size_t n) {
    int64_t s = 0;
    for (size_t i = 0; i < n; i++) s += (int64_t)a[i] * b[i];
    return s;
}

/* The columns that are lively when this one is. */
int tsj_find_lean(tsj_job_t *j, const int64_t *miss, tsj_from_t *from, const tsj_head_t *was, tsj_head_t *h) {
    enum { TRY = 16 };
    size_t n = j->n < ROWS ? j->n : ROWS, first = (j->n - n) / 2;
    int near = from->left < TRY ? from->left : TRY, k = 0, who[MAXLEAN], scale[MAXLEAN];
    double best[MAXLEAN];
    if (!near || n < 128) return 0;
    int32_t mine[ROWS] = {0};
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
        const struct tsj_seen *col = see(j, from, c);
        if (!col || !(col->size > 0)) continue;
        const int s = col->scale;
        double mx = (double)both(mine, col->lively, n), xx = col->size;
        double r = mm > 0 ? mx / sqrt(xx * mm) : 0;
        if (r < 0.08) continue;
        int at = k < MAXLEAN ? k++ : MAXLEAN;
        for (; at > 0 && r > best[at - 1]; at--) if (at < MAXLEAN) { best[at] = best[at - 1]; who[at] = who[at - 1]; scale[at] = scale[at - 1]; }
        if (at < MAXLEAN) { best[at] = r; who[at] = c; scale[at] = s; }
    }
    if (!k) return 0;
    h->len = 0;
    h->b[h->len++] = (uint8_t)((was->len ? was->b[0] : TSJ_USUAL) | 4);
    h->b[h->len++] = 8;
    h->b[h->len++] = (uint8_t)k;
    for (int i = 0; i < k; i++) { put_num(h, (uint64_t)who[i]); put_num(h, zig(scale[i])); }
    if (was->len) { memcpy(h->b + h->len, was->b + 1, was->len - 1); h->len += was->len - 1; }
    return 1;
}
