/* ts_mix.c — see ts_mix.h.
 *
 * What is coded is how far a number is from the best of the guesses, in one of
 * two ways. As a number: its low bits as they are, where they are noise, and the
 * rest by cm_num.h. Or, where few such distances ever occur, by which of them it
 * is: the encoder lists them with how often each is met, both sides build the
 * same search tree over the list, and every fork of it is a question put to all
 * contexts. The forks split what is met, not the list, in halves: a column that
 * no context knows anything about costs what its frequencies say.
 *
 * Head: way | ruled << 3 | listed << 4 | columns << 5, shift, low bits, [scale of
 * bare doubles], and for each column to the left how far and its scale. The list
 * comes first in the coded stream.
 *
 * Whole numbers throughout, but for bare doubles, which are multiplied by a power
 * of two and back. */
#define NUM_MAXC 18
#define NUM_NIN  40
#include "ts_mix.h"
#include "cm_num.h"
#include "cm_ols.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NC      NUM_MAXC        /* contexts */
#define NLEFT   6               /* columns to the left that are looked at */
#define NEAR    64              /* and how far to look for them */
#define HIST    8
#define NLIST   4000
#define MAXSCALE 1100
#define WIDE    (1 << 20)       /* inputs of the fits */
#define LIMIT   60              /* how slow a context may get to change its mind */

/* The guesses: the last number, the block's own, what the columns to the left
 * say, and two fits, of which the second forgets sooner. */
enum { G_LAST, G_USUAL, G_KNOWN, G_FIT, G_QUICK, NGUESS };
static const int fades[2] = {10, 7};

typedef struct { int base, low, listed; } way_t;

typedef struct { int64_t val; int often; } item_t;      /* often: in half octaves */
typedef struct {
    int n, zero;                /* zero: where 0 is, or would be */
    item_t it[NLIST];
    uint64_t sum[NLIST + 1];
    struct { int at, next[2]; } fork[NLIST];            /* next: a fork, or ~ of an item */
    int nfork;
} list_t;

struct tsm {
    size_t n, row;
    int bits, scale, shift, nleft, ruled;               /* shift: down, or up if negative */
    double fix, unfix;
    int back[NLEFT], lscale[NLEFT];
    int32_t *left[NLEFT];
    struct { tsj_col_t of; int64_t was; } src[NLEFT];
    tsj_from_t *from;
    size_t ready;               /* rows of left[] */
    way_t way[2];
    int64_t *seen;              /* encoder: the guesses for each row */
    int looking, bad;
    int nfit;                   /* the second is only a guess: no context asks for it */
    list_t *list[2], *l;

    /* what the fits go by */
    int64_t q1, mean, d[HIST];
    int32_t f[OLS_MAX];
    uint64_t rows;
    cm_ols_t fit[2];

    /* what the contexts go by */
    cm_num_t *num;
    cm_slot_t slot[4];
    int     esc, run, prevrun;
    int64_t r[HIST], x1, x2, step;
    uint64_t avg[3];            /* usual size of a miss, Q8, over more and more rows */
};

CM_INLINE int32_t lim(int64_t v, int32_t m) { return v > m ? m : v < -m ? -m : (int32_t)v; }
CM_INLINE int64_t wsub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
CM_INLINE int64_t wadd(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
CM_INLINE uint64_t mag(int64_t v) { return v < 0 ? 0 - (uint64_t)v : (uint64_t)v; }
CM_INLINE uint64_t zig(int64_t v) { return ((uint64_t)v << 1) ^ (0 - (uint64_t)(v < 0)); }
CM_INLINE int64_t unzig(uint64_t z) { return (int64_t)((z >> 1) ^ (0 - (z & 1))); }
CM_INLINE int bits_of(uint64_t z) { return z ? 64 - __builtin_clzll(z) : 0; }
CM_INLINE int64_t down(int64_t v, int s) { return s ? (int64_t)(((uint64_t)v ^ (uint64_t)1 << 63) >> s) - (int64_t)((uint64_t)1 << 63 >> s) : v; }

/* Doubles in order, as integers, and back: as in ts_grid.c. */
CM_INLINE int64_t order_of(double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    return (int64_t)(u ^ ((0 - (u >> 63)) >> 1));
}
CM_INLINE double of_order(int64_t o) {
    uint64_t u = (uint64_t)o;
    double v;
    u ^= (0 - (u >> 63)) >> 1;
    memcpy(&v, &u, 8);
    return v;
}

tsm_t *tsm_new(size_t n, int bits) {
    tsm_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->n = n; m->bits = bits; m->fix = m->unfix = 1; m->nfit = 2;
    return m;
}
void tsm_free(tsm_t *m) {
    if (!m) return;
    for (int k = 0; k < NLEFT; k++) free(m->left[k]);
    cm_num_free(m->num);
    free(m->seen); free(m->list[0]); free(m->list[1]);
    free(m);
}
int tsm_bad(const tsm_t *m) { return m->bad; }

/* ---------------- the columns to the left ---------------- */

static void set_scale(tsm_t *m, int scale) {
    m->scale = scale; m->fix = ldexp(1, scale); m->unfix = ldexp(1, -scale);
}

/* The differences of each, as whole numbers. */
static int load_left(tsm_t *m, tsj_from_t *from) {
    m->from = from;
    for (int k = 0; k < m->nleft; k++) {
        m->src[k].of = from->get(from, m->back[k]);
        if (!m->src[k].of.v || !(m->left[k] = malloc((m->n + 1) * sizeof(int32_t)))) return -1;
    }
    return m->nleft && from->wait ? 0 : tsm_more(m, m->n);
}
int tsm_more(tsm_t *m, size_t upto) {
    if (upto > m->n) upto = m->n;
    if (upto <= m->ready) return 0;
    for (int k = 0; k < m->nleft; k++) {
        if (m->from->wait && m->from->wait(m->from, m->back[k], upto)) return -1;
        const tsj_col_t c = m->src[k].of;
        const double by = ldexp(1, m->lscale[k]);
        int64_t held = m->src[k].was, was = held;
        for (size_t i = m->ready; i < upto; i++) {
            held = tsj_fixed(c.v[i * c.step], by, TSJ_WIDE, held);
            m->left[k][i] = i ? lim(wsub(held, was), WIDE) : 0;
            was = held;
        }
        m->src[k].was = was;
    }
    m->ready = upto;
    return 0;
}

/* Which of them: the one whose differences explain most of this column's, then
 * the one that explains most of what is left, and so on. Far-off differences are
 * cut short. A long column is looked at in runs. */
#define LOOK 32768
#define RUN  1024
static double cut(double v, double most) { return v > most ? most : v < -most ? -most : v; }

static int find_left(tsm_t *m, const int64_t *own, tsj_from_t *from) {
    const int left = from->left < NEAR ? from->left : NEAR;
    const size_t len = m->n - 1 < LOOK ? m->n - 1 : LOOK, runs = LOOK / RUN;
    const size_t gap = m->n - 1 > LOOK ? (m->n - 1 - RUN) / (runs - 1) : RUN;
    double *y = malloc((size_t)(left + 1) * len * sizeof *y), size[NEAR + 1];
    if (!y) return -1;
#define ROW(t) (1 + (t) / RUN * gap + (t) % RUN)
    double most = 0;
    for (size_t t = 0; t < len; t++) { size_t i = ROW(t); y[t] = (double)wsub(own[i], own[i - 1]); most += fabs(y[t]); }
    most = 20 * most / (double)len;
    for (size_t t = 0; t < len; t++) y[t] = cut(y[t], most);
    for (int k = 1; k <= left; k++) {
        tsj_col_t c = from->get(from, k);
        double *x = y + (size_t)k * len;
        size[k] = 0;
        if (!c.v) { free(y); return -1; }
        for (size_t t = 0; t < len; t++) {
            size_t i = ROW(t);
            double d = c.v[i * c.step] - c.v[(i - 1) * c.step];
            x[t] = d - d == 0 ? d : 0;
            size[k] += fabs(x[t]) / (double)len;
        }
        if (!(size[k] > 0) || size[k] - size[k] != 0) { size[k] = 0; continue; }
        for (size_t t = 0; t < len; t++) x[t] = cut(x[t], 20 * size[k]) / size[k];
    }
#undef ROW
    while (m->nleft < NLEFT) {
        double best = 0, by = 0;
        int which = 0, e;
        for (int k = 1; k <= left; k++) if (size[k] > 0) {
            const double *x = y + (size_t)k * len;
            double xy = 0, xx = 0;
            for (size_t t = 0; t < len; t++) { xy += x[t] * y[t]; xx += x[t] * x[t]; }
            if (xx > 0 && xy * xy / xx > best) { best = xy * xy / xx; by = xy / xx; which = k; }
        }
        if (!which) break;
        for (size_t t = 0; t < len; t++) y[t] -= by * y[(size_t)which * len + t];
        frexp(size[which], &e);                          /* a usual difference is about 2^8 */
        size[which] = 0;
        m->back[m->nleft] = which;
        m->lscale[m->nleft++] = 8 - e;
    }
    free(y);
    return 0;
}

/* ---------------- the fits ---------------- */

CM_INLINE int32_t scaled(const tsm_t *m, int64_t v) {
    if (m->shift < 0) return lim(lim(v, WIDE) * ((int64_t)1 << -m->shift), WIDE);
    return lim(down(v, m->shift), WIDE);
}

/* A fit gives a difference, in sixteenths. */
CM_INLINE int64_t unscaled(const tsm_t *m, int64_t v) {
    if (m->shift < 0) return down(v + (8 << -m->shift), 4 - m->shift);
    return down((int64_t)((uint64_t)v << m->shift) + 8, 4);
}

static void guess(tsm_t *m, int64_t known, int64_t usual, int64_t *g) {
    int k = 0;
    g[G_LAST] = m->x1; g[G_USUAL] = usual; g[G_KNOWN] = known;
    for (; k < HIST; k++) m->f[k] = scaled(m, m->d[k]);
    m->f[k++] = scaled(m, wsub(m->mean, m->q1));
    m->f[k++] = 64;
    if (m->bits) known = tsj_fixed(of_order(known), m->fix, TSJ_WIDE, m->q1);
    m->f[k++] = scaled(m, wsub(known, m->q1));
    for (int j = 0; j < m->nleft; j++) {
        m->f[k++] = m->left[j][m->row];
        m->f[k++] = m->row ? m->left[j][m->row - 1] : 0;
    }
    for (int j = 0; j < m->nfit; j++) {
        m->fit[j].n = k;
        int64_t v = wadd(m->q1, unscaled(m, cm_ols_predict(&m->fit[j], m->f)));
        g[G_FIT + j] = m->bits ? order_of((double)v * m->unfix) : v;
    }
}

CM_HOT
static void refit(tsm_t *m, int32_t y) {
    for (int j = 0; j < m->nfit; j++) {
        cm_ols_add(&m->fit[j], m->f, y, fades[j]);
        if (++m->fit[j].tick >= 4) { m->fit[j].tick = 0; cm_ols_solve(&m->fit[j], 16); }
    }
}

/* ---------------- the list ---------------- */

static int where(const list_t *l, int64_t v) {           /* the first that is no less */
    int a = 0, b = l->n;
    while (a < b) { int k = (a + b) / 2; if (l->it[k].val < v) a = k + 1; else b = k; }
    return a;
}

/* Splits items a to b so that either half is met about as often. Two forks down
 * the weight is halved at least, so this does not go deep. */
static int grow(list_t *l, int a, int b) {
    if (b - a < 2) return ~a;
    const uint64_t all = l->sum[a] + l->sum[b];
    int at = a + 1, id = l->nfork++;
    while (at < b - 1 && 2 * l->sum[at] < all) at++;
    if (at > a + 1 && all - 2 * l->sum[at - 1] < 2 * l->sum[at] - all) at--;
    l->fork[id].at = at;
    int k = grow(l, a, at);
    l->fork[id].next[0] = k;
    k = grow(l, at, b);
    l->fork[id].next[1] = k;
    return id;
}
static void plant(list_t *l) {
    l->sum[0] = 0;
    for (int i = 0; i < l->n; i++) {
        int o = l->it[i].often;
        l->sum[i + 1] = l->sum[i] + ((uint64_t)(o & 1 ? 181 : 128) << (o >> 1));
    }
    l->nfork = 0;
    l->zero = where(l, 0);
    grow(l, 0, l->n);
}

static int slot_bit(cm_ac_t *ac, cm_slot_t *s, int bit) {
    int p = (int)(*s >> 16);
    p = p < 8 ? 8 : p > 65527 ? 65527 : p;
    bit = cm_ac_code(ac, bit, (uint32_t)p);
    cm_slot_update(s, bit, 30);
    return bit;
}
/* Any number: how long it is, then the bits after its first. */
static uint64_t code_long(cm_ac_t *ac, cm_slot_t *s, uint64_t v) {
    int len = bits_of(v), t = 1;
    for (int b = 6; b >= 0; b--) t = t * 2 + slot_bit(ac, &s[t], len >> b & 1);
    len = t & 127;
    if (len > 64) return 0;
    uint64_t u = len > 0;
    for (int b = len - 2; b >= 0; b--) u = u << 1 | (uint64_t)cm_ac_code(ac, (int)(v >> b & 1), 32768);
    return u;
}

/* Both directions. */
static int code_list(cm_ac_t *ac, list_t *l) {
    cm_slot_t len[2][128], often[64];
    cm_slots_init(&len[0][0], 2 * 128);
    cm_slots_init(often, 64);
    uint64_t n = code_long(ac, len[0], (uint64_t)l->n);
    if (n < 2 || n > NLIST) return -1;
    l->n = (int)n;
    int64_t was = 0;
    for (int i = 0; i < l->n; i++) {
        uint64_t v = i ? (uint64_t)wsub(l->it[i].val, was) : zig(l->it[i].val);
        v = code_long(ac, len[1], v);
        was = l->it[i].val = i ? wadd(was, (int64_t)v) : unzig(v);
        int t = 1;
        for (int b = 5; b >= 0; b--) t = t * 2 + slot_bit(ac, &often[t], l->it[i].often >> b & 1);
        l->it[i].often = t & 63;
        if (ac->overflow) return -1;
    }
    return 0;
}

static int by_int(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* From sorted numbers: those met more than twice, and what coding them so may
 * take, in bits. `rest`: bits for each of the others. */
static double make_list(list_t *l, const int64_t *v, size_t n, double rest) {
    double bits = 0;
    size_t in = 0;
    l->n = 0;
    for (size_t i = 0, j; i < n; i = j) {
        for (j = i + 1; j < n && v[j] == v[i]; ) j++;
        if (j - i < 3) continue;
        if (l->n == NLIST) return HUGE_VAL;
        int o = 0;
        while (o < 63 && ((uint64_t)(o & 1 ? 215 : 152) << (o >> 1)) < (uint64_t)(j - i) * 128) o++;    /* nearest */
        l->it[l->n].val = v[i]; l->it[l->n++].often = o;
        bits += (double)(j - i) * log2((double)n / (double)(j - i)) + 12;
        in += j - i;
    }
    if (in < n) bits += (double)(n - in) * (log2((double)n / (double)(n - in)) + rest + 1);
    return l->n < 2 ? HUGE_VAL : bits;
}

/* ---------------- the encoder's choices ---------------- */

int tsm_plan(tsm_t *m, const double *s, const int64_t *nn, const uint8_t *hole, tsj_from_t *from) {
    const size_t n = m->n;
    int64_t *own = NULL;
    double usual = 0, top = 0;
    if (n < 2) return -1;
    if (m->bits) {
        int e;
        int64_t held = 0;
        for (size_t i = 0; i < n; i++) if (!hole[i] && fabs(s[i]) > top) top = fabs(s[i]);
        frexp(top, &e);
        set_scale(m, 46 - e < 1000 ? 46 - e : 1000);
        if (!(own = malloc(n * sizeof *own))) return -1;
        for (size_t i = 0; i < n; i++) own[i] = held = hole[i] ? held : tsj_fixed(s[i], m->fix, TSJ_WIDE, held);
        nn = own;
    }
    for (size_t i = 1; i < n; i++) usual += fabs((double)nn[i] - (double)nn[i - 1]) / (double)n;
    while (m->shift < 62 && ldexp(usual, -m->shift) > 4096) m->shift++;          /* to 12 bits */
    while (m->shift > -8 && ldexp(usual, -m->shift) < 16) m->shift--;            /* or 4 */
    int rc = from ? find_left(m, nn, from) : 0;
    if (!rc && from) rc = load_left(m, from);
    free(own);
    if (rc || !(m->seen = malloc(n * NGUESS * sizeof *m->seen))) return -1;
    m->looking = 1;
    return 0;
}

/* Two ways if it is not clear which is better: coding is slow, but so is being
 * wrong about a whole column. */
int tsm_settle(tsm_t *m, const int64_t *nn, const uint8_t *hole, int ruled) {
    double best = HUGE_VAL, least = HUGE_VAL, sum = 0;
    size_t k = 0;
    int64_t *v = malloc(m->n * sizeof *v);
    if (!v) return 0;
    m->looking = 0; m->ruled = ruled;
    way_t a = {0, 0, 0}, b = {-1, 0, 1};
    for (int g = 0; g < NGUESS; g++) {
        uint32_t h[65] = {0};
        double bits = 0, all = 0;
        k = 0;
        for (size_t i = 0; i < m->n; i++) if (!hole[i]) { h[bits_of(zig(wsub(nn[i], m->seen[i * NGUESS + (size_t)g])))]++; k++; }
        if (!k) { free(v); return 0; }
        for (int l = 0; l < 65; l++) if (h[l]) {
            bits += h[l] * (log2((double)k / h[l]) + (l > 1 ? l - 1 : 0));
            all += (double)h[l] * (l > 1 ? l - 1 : 0);
        }
        if (bits < best) { best = bits; sum = all; a.base = g; }
    }
    a.low = (int)(sum / (double)k) - 9;
    if (a.low < 0) a.low = 0;
    m->list[0] = malloc(sizeof *m->list[0]); m->list[1] = malloc(sizeof *m->list[1]);
    if (m->list[0] && m->list[1]) for (int g = 0; g < (ruled ? 3 : 2); g++) {
        k = 0;
        for (size_t i = 0; i < m->n; i++) if (!hole[i]) v[k++] = wsub(nn[i], m->seen[i * NGUESS + (size_t)g]);
        qsort(v, k, sizeof *v, by_int);
        double bits = make_list(m->list[1], v, k, best / (double)k);
        if (bits < least) {
            list_t *t = m->list[0]; m->list[0] = m->list[1]; m->list[1] = t;
            least = bits; b.base = g;
        }
    }
    free(v);
    int ways = 0;
    if (least > 0.8 * best) m->way[ways++] = a;
    if (b.base >= 0 && least < 1.3 * best) m->way[ways++] = b;
    if (b.base >= 0) plant(m->list[0]);
    return ways;
}

/* ---------------- head ---------------- */

static size_t put_num(uint8_t *p, uint64_t v) {
    size_t i = 0;
    while (v > 127) { p[i++] = (uint8_t)(v | 128); v >>= 7; }
    p[i++] = (uint8_t)v;
    return i;
}
static int get_num(const uint8_t *in, size_t len, size_t *at, uint64_t most) {
    uint64_t v = 0;
    for (int s = 0; s < 28; s += 7) {
        if (*at >= len) return -1;
        uint8_t b = in[(*at)++];
        v |= (uint64_t)(b & 127) << s;
        if (b < 128) return v <= most ? (int)v : -1;
    }
    return -1;
}

size_t tsm_put(const tsm_t *m, uint8_t *out) {
    const way_t *w = &m->way[0];
    size_t h = 0;
    out[h++] = (uint8_t)(w->base | m->ruled << 3 | w->listed << 4 | m->nleft << 5);
    out[h++] = (uint8_t)(m->shift + 8);
    if (!w->listed) out[h++] = (uint8_t)w->low;
    if (m->bits) h += put_num(out + h, zig(m->scale));
    for (int k = 0; k < m->nleft; k++) {
        out[h++] = (uint8_t)m->back[k];
        h += put_num(out + h, zig(m->lscale[k]));
    }
    return h;
}

/* Returns 1 if a rule follows, 0 if not, -1 if this is no head. */
int tsm_get(tsm_t *m, const uint8_t *in, size_t inlen, size_t *at, tsj_from_t *from) {
    way_t *w = &m->way[0];
    if (*at > inlen || inlen - *at < 3) return -1;
    int b = in[(*at)++], v;
    w->base = b & 7; m->ruled = b >> 3 & 1; w->listed = b >> 4 & 1; m->nleft = b >> 5;
    m->shift = in[(*at)++] - 8;
    m->nfit = w->base == G_QUICK ? 2 : 1;
    if (w->base >= NGUESS || m->nleft > NLEFT || m->shift > 62) return -1;
    if (!w->listed && (w->low = in[(*at)++]) > 60) return -1;
    if (m->bits) {
        if ((v = get_num(in, inlen, at, 2 * MAXSCALE)) < 0) return -1;
        set_scale(m, (int)unzig((uint64_t)v));
    }
    if ((m->nleft || m->ruled) && !from) return -1;
    for (int k = 0; k < m->nleft; k++) {
        if (*at >= inlen || in[*at] < 1 || in[*at] > from->left) return -1;
        m->back[k] = in[(*at)++];
        if ((v = get_num(in, inlen, at, 2 * MAXSCALE)) < 0) return -1;
        m->lscale[k] = (int)unzig((uint64_t)v);
    }
    if (from && load_left(m, from)) return -1;
    return m->ruled;
}

/* ---------------- coding ---------------- */

static int start(tsm_t *m) {
    int bits = 12;
    while (bits < 20 && (size_t)1 << bits < m->n * 4) bits++;
    cm_num_free(m->num);
    if (!(m->num = cm_num_new(NC, bits))) return -1;
    cm_slots_init(m->slot, 4);
    m->row = 0; m->rows = 0; m->bad = m->esc = m->run = m->prevrun = 0;
    m->x1 = m->x2 = m->step = 0;
    memset(m->r, 0, sizeof m->r);
    memset(m->avg, 0, sizeof m->avg);
    return 0;
}

int tsm_begin(tsm_t *m, int way, uint8_t *out, size_t cap) {
    if (way) m->way[0] = m->way[way];
    if (start(m)) return -1;
    m->l = m->way[0].listed ? m->list[0] : NULL;
    cm_enc_init(&m->num->ac, out, cap);
    return m->l && code_list(&m->num->ac, m->l) ? -1 : 0;
}
size_t tsm_end(tsm_t *m) {
    size_t len = cm_enc_flush(&m->num->ac);
    if (m->num->ac.overflow) m->bad = 1;
    return len;
}

int tsm_open(tsm_t *m, const uint8_t *in, size_t inlen) {
    if (start(m)) return -1;
    cm_dec_init(&m->num->ac, in, inlen);
    if (!m->way[0].listed) return 0;
    if (!(m->l = m->list[0] = malloc(sizeof *m->l)) || code_list(&m->num->ac, m->l)) return -1;
    plant(m->l);
    return 0;
}

/* Which item of the list it is, or one that is not there, as it is. Returns the
 * place of it, or of the first that is larger. */
CM_INLINE int code_item(tsm_t *m, const uint32_t *cx, const int *sel, int64_t *e) {
    const list_t *l = m->l;
    cm_num_t *num = m->num;
    int at = 0, dec = num->ac.dec;
    if (!dec) at = where(l, *e);
    int out = slot_bit(&num->ac, &m->slot[m->esc], !dec && !(at < l->n && l->it[at].val == *e));
    m->esc = (m->esc * 2 + out) & 3;
    if (out) {
        uint64_t z = zig(*e), u = 0;
        int len = 0;
        for (int b = 6; b >= 0; b--) len = len * 2 + cm_ac_code(&num->ac, bits_of(z) >> b & 1, 32768);
        if (len > 64) { m->bad = 1; return 0; }
        for (int b = len - 1; b >= 0; b--) u = u << 1 | (uint64_t)cm_ac_code(&num->ac, (int)(z >> b & 1), 32768);
        *e = unzig(u);
        return where(l, *e);
    }
    /* four forks share a cache line, and the weights go by how deep a fork is */
    num_ctx_t c;
    c.m = num; c.sel = sel; c.cur = -1;
    for (int k = 0; k < NC; k++) c.h[k] = cx[k];
    int id = 0, line = 0, in = 1, deep = 0;
    while (id >= 0) {
        int b = num_bit_at(&c, NC, at >= l->fork[id].at, line, in, deep < 4 ? in : deep < 36 ? 12 + deep : 47, LIMIT);
        id = l->fork[id].next[b];
        in = in * 2 + b;
        deep++;
        if (in > 15) { in = 1; line = id + 1; }
    }
    *e = l->it[~id].val;
    return ~id;
}

CM_HOT
int64_t tsm_row(tsm_t *m, int64_t known, int64_t usual, int lean, int64_t x) {
    int64_t now[NGUESS], *g = m->seen ? m->seen + m->row * NGUESS : now;
    if (m->looking || !m->seen) guess(m, known, usual, g);
    if (m->looking) return x;

    const way_t *w = &m->way[0];
    const list_t *l = m->l;
    const int64_t base = g[w->base];
    int64_t o[NGUESS];                          /* the other guesses, as this one sees them */
    for (int k = 0; k < G_QUICK; k++) {
        o[k] = wsub(g[k], base);
        o[k] = l ? where(l, o[k]) - l->zero : down(o[k], w->low);
    }
    const int64_t *r = m->r, step = down(wsub(m->x1, m->x2), w->low);
    const int64_t a = m->nleft ? m->left[0][m->row] : 0, b = m->nleft > 1 ? m->left[1][m->row] : 0,
                  c = m->nleft > 2 ? m->left[2][m->row] : 0;
    const int q0 = num_qmag(m->avg[0] >> 4), q1 = num_qmag(m->avg[1] >> 4),
              q2 = num_qmag(m->avg[2] >> 4);
    const int still = num_qmag((uint64_t)m->run), before = num_qmag((uint64_t)m->prevrun);
    lean = lim(lean / 8, 60) + 64;
#define K(a, b, c, d) ((uint32_t)((a) & 255) | (uint32_t)((b) & 255) << 8 | (uint32_t)((c) & 255) << 16 | (uint32_t)((d) & 255) << 24)
#define H(v) ((uint32_t)(v) ^ (uint32_t)((uint64_t)(v) >> 32) * 0x9E3779B1u)
#define S(v) num_qsgn(v)
#define M(v) num_qmag(mag(v))
    const uint32_t cx[NC] = {
        K(0, 0, 0, 0),
        /* how it went lately */
        K(S(r[0]), 1, 0, 0), K(S(wadd(r[0], r[1])), S(wadd(r[2], r[3])), q2, 2), K(q0, q1, 3, 0),
        K(S(o[G_LAST]), q1, q2 / 2, 4), K(still, before, S(m->step), 5), cm_hash((uint32_t)m->run, K(before, 6, 0, 0)),
        /* where it is */
        cm_hash(H(m->x1), 7), cm_hash(H(m->x1), H(step)),
        /* what else was guessed */
        K(S(o[G_FIT]), S(r[0]), 9, 0), cm_hash(H(o[G_FIT]), H(o[G_LAST])),
        K(S(o[G_USUAL]), S(o[G_FIT]), lean / 4, 11), K(S(o[G_KNOWN]), lean / 2, q1 / 2, 12),
        /* what the columns to the left did */
        cm_hash(H(a), K(S(b), 13, 0, 0)), cm_hash(H(a), H(b)), cm_hash(H(a), H(r[0])),
        cm_hash(cm_hash(H(a), H(b)), H(c)), K(S(a), S(b), S(c), 17),
    };
#undef K
#undef H
#undef S
#undef M
    const int sel[NUM_SETS] = {
        q1 < 63 ? q1 : 63, (still < 31 ? still : 31) * 8,
        (lim(o[G_FIT], 15) + 16) * 4 + (r[0] == 0) + 2 * (r[1] == 0), lean < 127 ? lean : 127,
    };
    cm_ac_t *ac = &m->num->ac;
    int64_t e = wsub(x, base), miss;
    if (l) miss = code_item(m, cx, sel, &e) - l->zero;
    else {
        miss = cm_num_code(m->num, NC, cx, sel, down(e, w->low), LIMIT);
        const uint64_t some = (((uint64_t)1 << w->low) - 1);
        e = (int64_t)((uint64_t)miss << w->low | cm_ac_raw(ac, (uint64_t)e & some, w->low));
    }
    if (ac->overflow) m->bad = 1;

    for (int k = HIST - 1; k > 0; k--) m->r[k] = m->r[k - 1];
    m->r[0] = miss;
    uint64_t z = mag(miss) > (uint64_t)1 << 40 ? (uint64_t)1 << 48 : mag(miss) << 8;
    static const uint8_t over[3] = {3, 8, 64};
    for (int k = 0; k < 3; k++) m->avg[k] += z / over[k] - m->avg[k] / over[k];
    return wadd(base, e);
}

void tsm_next(tsm_t *m, int64_t x, double v) {
    if (m->looking || !m->seen) {
        int64_t y = m->bits ? tsj_fixed(v, m->fix, TSJ_WIDE, m->q1) : x, d = wsub(y, m->q1);
        if (m->rows > 1) refit(m, scaled(m, d));
        for (int k = HIST - 1; k > 0; k--) m->d[k] = m->d[k - 1];
        m->d[0] = m->rows ? d : 0;
        if (!m->rows) m->mean = y;
        m->mean = wadd(m->mean, wsub(y, m->mean) / 64);
        m->q1 = y;
    }
    int64_t step = wsub(x, m->x1);
    if (step) { m->step = down(step, m->way[0].low); m->prevrun = m->run; m->run = 0; } else m->run++;
    m->x2 = m->rows ? m->x1 : x; m->x1 = x;
    m->rows++; m->row++;
}
void tsm_hole(tsm_t *m) { m->row++; }
