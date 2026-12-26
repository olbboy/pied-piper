/* ts_grid.c — see ts_grid.h.
 *
 * A sample is rebuilt in three steps, each exact and the same everywhere:
 *
 *   q = floor((n * mul + add) / 2^shift) + c     a whole number of units
 *   v = q / div, or q * div                      one rounding, as IEEE has it
 *                                               (a second one to a float, if
 *                                               that is what they were)
 *   v moved by u representable doubles
 *
 * n is coded as the difference from a prediction. c and u are mostly nothing,
 * and a block that never needs one of them does not mention it. NaN, infinities
 * and numbers that have no place on the grid at all are holes in it, and travel
 * as they are. Where no unit is found, q is the double's own bits, put in order.
 *
 * Payload: TSG_GRID, a header, then the low bits of large numbers as they are,
 * then one range-coded stream with everything else. A block that holds one value
 * throughout is TSG_SAME and that value. In a table the prediction can come from
 * other columns too: see ts_join.h, whose part follows the header.
 *
 * With -x, n may be coded by ts_mix.c instead. Then its header comes before that
 * of ts_join.c, there is no list, and what it makes of n is a third stream. */
#include "ts_grid.h"
#include "cm.h"
#include "ts_mix.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { F_BITS, F_DIV, F_MUL, F_FLOAT };          /* how q becomes a double */
enum { H_C = 1, H_U = 2, H_HOLES = 4 };          /* what the block uses */

/* What n is expected to be, from the three before it in the same column: rows
 * of several columns are often stored one after the other. */
enum { P_ZERO, P_LAST, P_LINE, P_MEAN, P_HALF, P_QUAD, P_BACK, P_STEP, NPRED };
#define NSTRIDE 10
static const uint8_t strides[NSTRIDE] = {1, 2, 3, 4, 5, 6, 8, 10, 12, 16};
#define PAST 64                                  /* more than three of the longest */

typedef struct {
    int form, pred, uses, shift, stride;
    int64_t mul, add, zero;                      /* zero: the usual n, or step (P_STEP) */
    double div;
} grid_t;

static inline uint64_t zig(int64_t v) { return ((uint64_t)v << 1) ^ (0 - (uint64_t)(v < 0)); }
static inline int64_t unzig(uint64_t z) { return (int64_t)((z >> 1) ^ (0 - (z & 1))); }
static inline int64_t sub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static inline int64_t add(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
static inline int bits_of(uint64_t z) { return z ? 64 - __builtin_clzll(z) : 0; }

/* Doubles in order, as integers: neighbours differ by one. */
static inline int64_t order_of(double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    return (int64_t)(u ^ ((0 - (u >> 63)) >> 1));
}
static inline double of_order(int64_t o) {
    uint64_t u = (uint64_t)o;
    double v;
    u ^= (0 - (u >> 63)) >> 1;
    memcpy(&v, &u, 8);
    return v;
}

/* Floor of a division by 2^s, whatever a compiler does with negative shifts. */
static inline int64_t shr(uint64_t v, int s) {
    return (int64_t)((v ^ 0x8000000000000000u) >> s) - (int64_t)(0x8000000000000000u >> s);
}
static inline int64_t units(const grid_t *g, int64_t n) {
    uint64_t v = (uint64_t)n * (uint64_t)g->mul + (uint64_t)g->add;
    return g->shift ? shr(v, g->shift) : (int64_t)v;
}
static inline double value(const grid_t *g, int64_t q) {
    switch (g->form) {
    case F_BITS: return of_order(q);
    case F_DIV:  return (double)q / g->div;
    case F_MUL:  return (double)q * g->div;
    default:     return (double)(float)((double)q / g->div);
    }
}

static inline int64_t guess(int pred, int64_t zero, int64_t a, int64_t b, int64_t c) {
    int64_t d = sub(a, b);
    switch (pred) {
    case P_ZERO: return zero;
    case P_LINE: return add(a, d);
    case P_MEAN: return sub(a, shr((uint64_t)d, 1));
    case P_HALF: return add(a, shr((uint64_t)d, 1));
    case P_QUAD: return add(add(a, d), sub(d, sub(b, c)));
    case P_STEP: return add(a, zero);
    case P_BACK: return sub(a, shr((uint64_t)d, 2));
    default:     return a;
    }
}

/* ---------------- the coder ---------------- */

/* One text for both directions: `enc` is a constant wherever these are used,
 * and the compiler has to see that. */
#define FORCE static inline __attribute__((always_inline))

/* A probability in two speeds: the quick one follows, the slow one is right.
 * Both start quicker still, as there is nothing yet to stick to. */
typedef struct { uint16_t a, b; uint32_t seen; } prob_t;
#define PBITS 16
#define NRATE 40
static const uint8_t rates[NRATE][2] = {
    {1, 1}, {2, 2}, {2, 2}, {3, 3}, {3, 3}, {3, 3}, {3, 3}, {4, 4}, {4, 4}, {4, 4},
    {4, 4}, {4, 4}, {4, 4}, {4, 4}, {4, 4}, {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5},
    {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5}, {4, 5},
    {4, 5}, {4, 6}, {4, 6}, {4, 6}, {4, 6}, {4, 6}, {4, 6}, {4, 6}, {4, 6}, {4, 7}};

/* Never 0 or 1: the steps come to nothing while a is still 15 from either end
 * and b 127. */
static inline uint32_t prob(const prob_t *p) { return ((uint32_t)p->a + p->b) >> 1; }
FORCE void learn(prob_t *p, int bit) {       /* the chance of a 0 */
    uint32_t m = ((uint32_t)bit - 1) & 65535, a = p->a, b = p->b;
    int x = 4, y = 7;
    if (p->seen < NRATE - 1) { x = rates[p->seen][0]; y = rates[p->seen][1]; p->seen++; }
    /* towards 0 or 65535, never past it */
    a ^= m; b ^= m;
    a -= a >> x; b -= b >> y;
    p->a = (uint16_t)(a ^ m); p->b = (uint16_t)(b ^ m);
}

/* A range coder as in rangecoder.h, in 64 bits: it touches memory once in 32
 * coded bits, where that one does in 8. Both streams are read past their end as
 * zeros; whether that happened is looked at once, when all is decoded. */
typedef struct {
    uint64_t base, range;                        /* base: the lower end, or how far in */
    uint8_t *buf;
    size_t   pos, cap;
    uint64_t acc;                                /* the low bits */
    uint8_t *low;
    size_t   lpos, lcap;
    int      have, bad;
} coder_t;

FORCE void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i)); }
FORCE uint32_t take32(const uint8_t *p, size_t *pos, size_t cap) {
    uint32_t v = 0;
    if (cap >= 4 && *pos <= cap - 4)
        v = (uint32_t)p[*pos] << 24 | (uint32_t)p[*pos + 1] << 16 | (uint32_t)p[*pos + 2] << 8 | p[*pos + 3];
    else for (size_t i = 0; i < 4; i++) v = v << 8 | (*pos + i < cap ? p[*pos + i] : 0);
    *pos += 4;
    return v;
}

FORCE int code_bit(coder_t *k, const int enc, prob_t *p, int bit) {
    const uint64_t r = k->range >> PBITS, chance = prob(p), s = r * chance;
    if (!enc) bit = k->base >= s;
    uint64_t m = 0 - (uint64_t)bit;              /* no branch: it is a coin toss */
    if (enc) {
        /* s, or the range less s: put so that one bit waits less for the other */
        k->range = r * ((chance ^ m) + (m & 65537)) + (k->range & 65535 & m);
        k->base += s & m;
        if (k->base < (s & m)) for (size_t i = k->pos; i && ++k->buf[--i] == 0;) ;
        if (k->range >> 32 == 0) {
            if (k->pos + 4 <= k->cap) { put32(k->buf + k->pos, (uint32_t)(k->base >> 32)); k->pos += 4; }
            else k->bad = 1;
            k->base <<= 32; k->range <<= 32;
        }
    } else {
        k->range = s + ((k->range - 2 * s) & m);
        k->base -= s & m;
        if (k->range >> 32 == 0) { k->base = k->base << 32 | take32(k->buf, &k->pos, k->cap); k->range <<= 32; }
    }
    learn(p, bit);
    return bit;
}

/* The shortest end that still lies within the range. */
static void flush(coder_t *k) {
    int len = 1;
    uint64_t v = 0;
    for (; len < 8; len++) {
        uint64_t m = ~(uint64_t)0 >> (8 * len);
        v = (k->base + m) & ~m;
        if (v >= k->base && v - k->base < k->range) break;
    }
    if (len == 8) v = k->base;
    if (k->pos + 8 > k->cap || k->lpos + 4 > k->lcap) { k->bad = 1; return; }
    for (int i = 0; i < len; i++) k->buf[k->pos++] = (uint8_t)(v >> (56 - 8 * i));
    for (; k->have > 0; k->have -= 8) { k->low[k->lpos++] = (uint8_t)(k->acc >> 56); k->acc <<= 8; }
}

/* First in, first out, from the top of acc down. */
FORCE uint64_t code_low32(coder_t *k, const int enc, uint64_t v, int nb) {
    if (enc) {
        if (!nb) return v;
        k->acc |= v << (64 - k->have - nb);
        k->have += nb;
        if (k->have >= 32) {
            if (k->lpos + 4 <= k->lcap) { put32(k->low + k->lpos, (uint32_t)(k->acc >> 32)); k->lpos += 4; }
            else k->bad = 1;
            k->acc <<= 32; k->have -= 32;
        }
        return v;
    }
    if (k->have < nb) {
        k->acc |= (uint64_t)take32(k->low, &k->lpos, k->lcap) << (32 - k->have);
        k->have += 32;
    }
    v = k->acc >> 32 >> (32 - nb);
    k->acc <<= nb; k->have -= nb;
    return v;
}

FORCE uint64_t code_low(coder_t *k, const int enc, uint64_t v, int nb) {
    if (nb <= 32) return code_low32(k, enc, v, nb);
    uint64_t hi = code_low32(k, enc, v >> 32, nb - 32);
    return hi << 32 | code_low32(k, enc, v & 0xFFFFFFFFu, 32);
}

/* Whole numbers: is it 0, then a token that says 1 to 7 outright and of anything
 * larger how long it is and the two bits after its first. Among large numbers a
 * 0 is one token more, not worth a question of its own. */
#define NCTX 24
#define BUSY 6
typedef struct {
    prob_t zero[NCTX][8];
    prob_t tok[NCTX][64], big[256];              /* 63: it is in big */
    int size;                                    /* usual length of late, times 16 */
    int hist;                                    /* which of the last three were 0 */
} ints_t;

/* The token and what follows it, z being the number in zigzag form. */
FORCE uint64_t code_rest(coder_t *k, const int enc, ints_t *m, int cx, uint64_t z) {
    uint32_t t = 0, i = 1;
    if (enc) {
        int len = bits_of(z);
        t = len < 4 ? (uint32_t)z : (uint32_t)(4 * len - 8) + (uint32_t)(z >> (len - 3) & 3);
    }
    uint32_t s = t < 63 ? t : 63;
    for (int b = 5; b >= 0; b--) i = i << 1 | (uint32_t)code_bit(k, enc, &m->tok[cx][i], (int)(s >> b & 1));
    s = i & 63;
    if (s == 63) {
        i = 1;
        for (int b = 7; b >= 0; b--) i = i << 1 | (uint32_t)code_bit(k, enc, &m->big[i], (int)(t >> b & 1));
        s = i & 255;
    }
    if ((t = s) < 8) return t;
    int nb = (int)(t >> 2) - 1;
    if (nb > 61) { k->bad = 1; return 0; }
    uint64_t lo = code_low(k, enc, z & (((uint64_t)1 << nb) - 1), nb);
    return (uint64_t)(4 | (t & 3)) << nb | lo;
}

/* Where a sensor has few levels, or several that add up, few differences ever
 * occur, however large. A block may list up to 255 of them and name them by
 * number; 0 is for the others. */
#define NLIST 255
#define NSLOT 1024
typedef struct {
    int n;
    int64_t val[NLIST + 1];                      /* from 1, rising */
    uint8_t slot[NSLOT];                         /* by value, encoder only */
} list_t;

static inline uint32_t hash_of(int64_t v, int bits) {
    return (uint32_t)(((uint64_t)v * 0x9E3779B97F4A7C15u) >> (64 - bits));
}
static void list_index(list_t *l) {
    memset(l->slot, 0, sizeof l->slot);
    for (int i = 1; i <= l->n; i++) {
        uint32_t h = hash_of(l->val[i], 10);
        while (l->slot[h]) h = (h + 1) % NSLOT;
        l->slot[h] = (uint8_t)i;
    }
}
static inline uint32_t list_find(const list_t *l, int64_t v) {
    for (uint32_t h = hash_of(v, 10);; h = (h + 1) % NSLOT) {
        uint32_t i = l->slot[h];
        if (!i || l->val[i] == v) return i;
    }
}

typedef struct { prob_t hole[8], again[2], which[8], name[NCTX / 2][256]; ints_t n, c, u; } model_t;

FORCE int64_t code_int(coder_t *k, const int enc, model_t *w, ints_t *m, const list_t *l, int lean, int64_t v) {
    int cx = m->size + lean, len = 0;
    cx = cx < 0 ? 0 : (cx + 8) >> 4;
    if (cx >= NCTX) cx = NCTX - 1;
    int nz = !l && cx >= BUSY ? 1 : code_bit(k, enc, &m->zero[cx][m->hist], v != 0);
    if (nz) {
        uint32_t t = 0, i = 1;
        uint64_t z = 0;
        if (l) {
            if (enc) t = list_find(l, v);
            prob_t *p = w->name[cx / 2];
            for (int b = 7; b >= 0; b--) i = i << 1 | (uint32_t)code_bit(k, enc, &p[i], (int)(t >> b & 1));
            t = i & 255;
            if (t) z = zig(l->val[t]);
        }
        if (!t) z = code_rest(k, enc, m, cx, zig(v));
        len = bits_of(z);
        v = unzig(z);
    }
    m->size += (len * 16 - m->size) / 4;
    m->hist = (m->hist << 1 | nz) & 7;
    return v;
}

static void even(void *probs, size_t bytes) {
    prob_t *p = probs;
    for (size_t i = 0; i < bytes / sizeof *p; i++) p[i].a = p[i].b = 32768;
}
static model_t *model_new(void) {
    model_t *m = malloc(sizeof *m);
    if (!m) return NULL;
    memset(m, 0, sizeof *m);
    even(m->hole, sizeof m->hole); even(m->again, sizeof m->again);
    even(m->which, sizeof m->which); even(m->name, sizeof m->name);
    even(m->n.zero, sizeof m->n.zero); even(m->n.tok, sizeof m->n.tok); even(m->n.big, sizeof m->n.big);
    even(m->c.zero, sizeof m->c.zero); even(m->c.tok, sizeof m->c.tok); even(m->c.big, sizeof m->c.big);
    even(m->u.zero, sizeof m->u.zero); even(m->u.tok, sizeof m->u.tok); even(m->u.big, sizeof m->u.big);
    return m;
}

/* A column's own part in a sum with others: its last number and differences. */
typedef struct { int64_t last, d[2 * TSJ_LAGS]; unsigned at; int begun; } own_t;

FORCE int64_t own_sum(const tsj_rule_t *r, const own_t *o, int64_t known) {
    uint64_t a = (uint64_t)known + (uint64_t)r->level * (uint64_t)o->last;
    for (int k = 0; k < r->nlag; k++)
        a += (uint64_t)r->w[k] * (uint64_t)o->d[(o->at - (unsigned)r->lag[k]) % (2 * TSJ_LAGS)];
    int64_t v = add(o->last, r->shift ? shr(a, r->shift) : (int64_t)a);
    return r->bits ? order_of((double)v * r->unfix) : v;
}
FORCE void own_next(own_t *o, int64_t v) {
    o->d[o->at++ % (2 * TSJ_LAGS)] = o->begun ? sub(v, o->last) : 0;
    o->last = v; o->begun = 1;
}

/* A decoder beside others: row i is next. Says so, sees to it that what the rows
 * from there on need of other columns is there, and how far that goes. */
static size_t go_on(tsj_from_t *from, tsj_rule_t *r, tsm_t *mix, size_t i, size_t n) {
    if (!from || !from->wait) return n;
    if (i && from->tell) from->tell(from, i);
    if (n - i > TSJ_PACE) n = i + TSJ_PACE;
    return (r && tsj_more(r, n)) || (mix && tsm_more(mix, n)) ? 0 : n;
}

/* What holes held of late: they are mostly the same NaN. */
typedef struct { uint64_t odd[8]; unsigned last, next; int hist; } holes_t;
#define HOLES {{0x7FF8000000000000u, 0xFFF8000000000000u, 0x7FF0000000000000u, 0xFFF0000000000000u}, 0, 4, 0}

/* Is there a hole, and what is in it? */
FORCE int code_hole(coder_t *k, const int enc, model_t *m, holes_t *h, int none, double *v) {
    none = code_bit(k, enc, &m->hole[h->hist], none);
    h->hist = (h->hist << 1 | none) & 7;
    if (!none) return 0;
    uint64_t u = 0;
    unsigned j = h->last;
    if (enc) {
        memcpy(&u, v, 8);
        if (h->odd[j] != u) for (j = 0; j < 8 && h->odd[j] != u; j++) ;
    }
    if (code_bit(k, enc, &m->again[0], j != h->last)) {
        unsigned c = 1;
        if (code_bit(k, enc, &m->again[1], j == 8)) {
            j = h->next++ & 7;
            h->odd[j] = code_low(k, enc, u, 64);
        } else {
            for (int b = 2; b >= 0; b--) c = c << 1 | (unsigned)code_bit(k, enc, &m->which[c], (int)(j >> b & 1));
            j = c & 7;
        }
    }
    h->last = j;
    if (!enc) memcpy(v, &h->odd[j], 8);
    return 1;
}

/* Both directions, and with mix, which codes n if there is one. s, hole, nn, cc
 * and uu are read when encoding. r is NULL, and the compiler sees that, or a rule
 * that involves other columns. An encoder without mix has write_misses(). */
FORCE int code_all(coder_t *const kp, const int enc, const grid_t *g, const list_t *l, tsj_rule_t *r, tsm_t *mix, tsj_from_t *from, double *out,
                   const double *s, const uint8_t *hole, const int64_t *nn, const int64_t *cc,
                   const int64_t *uu, size_t n) {
    model_t *m = model_new();
    if (!m) return -1;
    coder_t kk = *kp, *const k = &kk;
    int64_t past[PAST] = {0};
    const unsigned stride = (unsigned)g->stride;
    unsigned at = 0;
    holes_t holes = HOLES;
    own_t own;
    if (r) memset(&own, 0, sizeof own);
    for (size_t i = 0, stop = enc ? n : 0; i < n; i++) {
        if (!enc && i == stop && !(stop = go_on(from, r, mix, i, n))) { k->bad = 1; break; }
        if (g->uses & H_HOLES) {
            double v = enc ? s[i] : 0;
            if (code_hole(k, enc, m, &holes, enc && hole[i], &v)) {
                if (!enc) out[i] = v;
                /* a hole keeps its place in a row of several columns */
                if (stride > 1) { past[at & (PAST - 1)] = past[(at - stride) & (PAST - 1)]; at++; }
                if (mix) tsm_hole(mix);
                continue;
            }
        }
        int64_t p = guess(g->pred, g->zero, past[(at - stride) & (PAST - 1)],
                          past[(at - 2 * stride) & (PAST - 1)], past[(at - 3 * stride) & (PAST - 1)]), usual = p;
        if (r && r->kind == TSJ_SAME) p = r->known[i];
        if (r && r->kind == TSJ_SUM) p = own_sum(r, &own, r->known[i]);
        const int lean = r && r->lean ? r->lean[i] : 0;
        int64_t x = mix ? tsm_row(mix, p, usual, lean, enc ? nn[i] : 0)
                        : add(p, code_int(k, enc, m, &m->n, l->n ? l : NULL, lean, enc ? sub(nn[i], p) : 0));
        if (mix && tsm_bad(mix)) { k->bad = 1; break; }
        past[at++ & (PAST - 1)] = x;
        int64_t dc = g->uses & H_C ? code_int(k, enc, m, &m->c, NULL, 0, enc ? cc[i] : 0) : 0;
        int64_t du = g->uses & H_U ? code_int(k, enc, m, &m->u, NULL, 0, enc ? uu[i] : 0) : 0;
        if (!enc) {
            double v = value(g, add(units(g, x), dc));
            out[i] = du ? of_order(add(order_of(v), du)) : v;
        }
        if (mix) tsm_next(mix, x, enc ? s[i] : out[i]);
        if (r && r->kind == TSJ_SUM)
            own_next(&own, r->bits ? tsj_fixed(enc ? s[i] : out[i], r->fix, TSJ_WIDE, own.last) : x);
    }
    if (!enc && (k->pos > k->cap + 8 || k->lpos * 8 - (size_t)k->have > k->lcap * 8)) k->bad = 1;
    free(m);
    *kp = kk;
    return k->bad ? -1 : 0;
}

/* The encoder's side of it, once it is known what the guesses miss by. */
FORCE void write_row(coder_t *k, const int uses, model_t *m, holes_t *holes, const list_t *l, const double *s, const uint8_t *hole,
                     int64_t miss, int lean, const int64_t *cc, const int64_t *uu, size_t i) {
    if (uses & H_HOLES) {
        double v = s[i];
        if (code_hole(k, 1, m, holes, hole[i], &v)) return;
    }
    code_int(k, 1, m, &m->n, l, lean, miss);
    if (uses & H_C) code_int(k, 1, m, &m->c, NULL, 0, cc[i]);
    if (uses & H_U) code_int(k, 1, m, &m->u, NULL, 0, uu[i]);
}
CM_BITS static int write_misses(coder_t *const kp, int uses, const list_t *l, const int16_t *lean, const int64_t *miss,
                        const double *s, const uint8_t *hole, const int64_t *cc, const int64_t *uu, size_t n) {
    model_t *m = model_new();
    if (!m) return -1;
    coder_t kk = *kp, *const k = &kk;
    holes_t holes = HOLES;
    if (uses || l->n) for (size_t i = 0; i < n; i++) write_row(k, uses, m, &holes, l->n ? l : NULL, s, hole, miss[i], lean ? lean[i] : 0, cc, uu, i);
    else if (lean) for (size_t i = 0; i < n; i++) write_row(k, 0, m, &holes, NULL, s, hole, miss[i], lean[i], cc, uu, i);
    else for (size_t i = 0; i < n; i++) write_row(k, 0, m, &holes, NULL, s, hole, miss[i], 0, cc, uu, i);
    free(m);
    *kp = kk;
    return k->bad ? -1 : 0;
}

/* ---------------- finding the grid (encoder only) ---------------- */

static const double P10[17] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10,
                               1e11, 1e12, 1e13, 1e14, 1e15, 1e16};
#define SAMPLE 4096                              /* looked at closely, in runs */
#define RUN    512
#define REACH  4.0e15                            /* q stays exact as a double */

CM_HOT static void lengths(uint32_t h[4][65], const int64_t *r, size_t n) {
    enum { MANY = 256 };
    uint32_t z[MANY], len[MANY];
    union { float f[MANY]; uint32_t u[MANY]; } as;
    size_t i = 0;                                /* four counts, as neighbours are often alike */
    for (; i + MANY <= n; i += MANY) {
        uint64_t top = 0;
        for (int k = 0; k < MANY; k++) { uint64_t v = zig(r[i + (size_t)k]); z[k] = (uint32_t)v; top |= v; }
        if (top >> 31) { for (int k = 0; k < MANY; k++) h[k & 3][bits_of(zig(r[i + (size_t)k]))]++; continue; }
        /* the length is in the exponent; without the second bit nothing is rounded up */
        for (int k = 0; k < MANY; k++) as.f[k] = (float)(int32_t)(z[k] & ~(z[k] >> 1));
        for (int k = 0; k < MANY; k++) { int e = (int)(as.u[k] >> 23) - 126; len[k] = (uint32_t)(e > 0 ? e : 0); }
        for (int k = 0; k < MANY; k += 4) { h[0][len[k]]++; h[1][len[k + 1]]++; h[2][len[k + 2]]++; h[3][len[k + 3]]++; }
    }
    for (; i < n; i++) h[0][bits_of(zig(r[i]))]++;
}
/* Roughly what a list of numbers costs, in bits each: the entropy of their
 * lengths and the bits after the first. */
static double cost(const int64_t *r, size_t n) {
    uint32_t h[4][65] = {{0}};
    double bits = 0;
    lengths(h, r, n);
    for (int b = 0; b < 65; b++) {
        uint32_t c = h[0][b] + h[1][b] + h[2][b] + h[3][b];
        if (c) bits += c * (log2((double)n / c) + (b > 1 ? b - 1 : 0));
    }
    return n ? bits / (double)n : 0;
}

static int by_int(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* Radix sort of at most SAMPLE numbers, a byte at a time. */
static void sort_int(int64_t *a, size_t n) {
    uint64_t other[SAMPLE], *x = (uint64_t *)a, *y = other;
    uint64_t differ = 0;
    for (size_t i = 0; i < n; i++) { x[i] ^= 0x8000000000000000u; differ |= x[i] ^ x[0]; }
    for (int b = 0; b < 8; b++) {
        if (!(differ >> (8 * b) & 255)) continue;
        uint32_t at[256], h[256] = {0}, sum = 0;
        for (size_t i = 0; i < n; i++) h[x[i] >> (8 * b) & 255]++;
        for (int j = 0; j < 256; j++) { at[j] = sum; sum += h[j]; }
        for (size_t i = 0; i < n; i++) y[at[x[i] >> (8 * b) & 255]++] = x[i];
        uint64_t *t = x; x = y; y = t;
    }
    if (x != (uint64_t *)a) memcpy(a, x, n * sizeof *a);
    for (size_t i = 0; i < n; i++) ((uint64_t *)a)[i] ^= 0x8000000000000000u;
}
static void sort_double(double *a, size_t n) {
    int64_t k[SAMPLE];
    for (size_t i = 0; i < n; i++) k[i] = order_of(a[i]);
    sort_int(k, n);
    for (size_t i = 0; i < n; i++) a[i] = of_order(k[i]);
}

typedef struct {
    size_t m, run, k, used;                      /* k of the m are no holes; used of t */
    double x[SAMPLE], v[SAMPLE], work[2 * SAMPLE];
    uint8_t fit[SAMPLE];                         /* fit: on the grid being tried */
    int64_t q[SAMPLE], n[SAMPLE], c[SAMPLE], u[SAMPLE], t[SAMPLE];
    grid_t best;
    double bits;
    int tries, all;                              /* all: every one fits */
} search_t;

/* What the usual guess misses by for numbers i to n, none of them a hole and
 * with three before each. */
CM_HOT static void miss_all(int64_t *miss, const int64_t *v, int pred, int64_t zero, size_t st, size_t i, size_t n) {
#define EACH(P) case P: for (; i < n; i++) miss[i] = sub(v[i], guess(P, zero, v[i - st], v[i - 2 * st], v[i - 3 * st])); break
    switch (pred) {
    EACH(P_ZERO); EACH(P_LINE); EACH(P_MEAN); EACH(P_HALF); EACH(P_QUAD); EACH(P_STEP); EACH(P_BACK);
    default: for (; i < n; i++) miss[i] = sub(v[i], v[i - st]);
    }
#undef EACH
}

/* The best prediction for a sample of n, and what it costs. */
static double pred_cost(search_t *S, int p, size_t s, int64_t zero) {
    size_t k = 0;
    for (size_t a = 0; a < S->m; a += S->run) {
        size_t end = a + S->run < S->m ? a + S->run : S->m;
        if (a + 3 * s >= end) continue;
        if (S->all) {
            miss_all(S->t + k - 3 * s, S->n + a, p, zero, s, 3 * s, end - a);
            k += end - a - 3 * s;
            continue;
        }
        for (size_t i = a + 3 * s; i < end; i++)
            if (S->fit[i]) S->t[k++] = sub(S->n[i], guess(p, zero, S->n[i - s], S->n[i - 2 * s], S->n[i - 3 * s]));
    }
    S->used = k;
    return k ? cost(S->t, k) : 99;
}

static int64_t middle(int64_t *t, size_t k) {
    if (!k) return 0;
    size_t step = k / 255 + 1, m = 0;
    for (size_t i = 0; i < k; i += step) t[m++] = t[i];
    const size_t want = m / 2;
    for (size_t lo = 0, hi = m - 1; lo < hi; ) {     /* only the part that has it */
        int64_t p = t[(lo + hi) / 2];
        size_t i = lo, j = hi;
        while (i <= j) {
            while (t[i] < p) i++;
            while (t[j] > p) j--;
            if (i > j) break;
            int64_t x = t[i]; t[i++] = t[j]; t[j] = x;
            if (!j--) break;
        }
        if (want <= j && j < m) hi = j;
        else if (want >= i) lo = i;
        else break;
    }
    return t[want];
}

static double best_pred(search_t *S, grid_t *g) {
    double best = 1e9;
    /* how the columns lie is settled by the first two looks at them */
    int known = S->tries++ >= 2 ? S->best.stride : 0;
    for (int j = 0; j < NSTRIDE; j++) {
        if (known && strides[j] != known) continue;
        double c = pred_cost(S, P_LAST, strides[j], 0) + (j ? 0.05 : 0);
        if (c < best) { best = c; g->stride = strides[j]; g->pred = P_LAST; }
    }
    if (g->stride > 1) {                         /* a ramp shows only by its slope */
        double c = pred_cost(S, P_LINE, 1, 0);
        if (c < best) { best = c; g->stride = 1; g->pred = P_LINE; }
    }
    size_t k = 0;
    for (size_t i = 0; i < S->m; i++) if (S->fit[i]) S->t[k++] = S->n[i];
    int64_t usual = middle(S->t, k), step;
    pred_cost(S, P_LAST, (size_t)g->stride, 0);
    step = middle(S->t, S->used);
    g->zero = 0;
    for (int p = 0; p < NPRED; p++) {
        int64_t z = p == P_ZERO ? usual : p == P_STEP ? step : 0;
        if (p == P_LAST || (p == P_STEP && !step)) continue;
        double c = pred_cost(S, p, (size_t)g->stride, z) + 0.02;
        if (c < best) { best = c; g->pred = p; g->zero = z; }
    }
    return best;
}

/* The step and the phase of the grid on which most of `u` lies: sorted numbers
 * without repetitions. The first guess `b` comes from differences between
 * neighbours; it is then made exact by looking at more and more of the numbers,
 * leaving out those that are far off. Returns how good the grid is: the bits it
 * takes off a number, or less than 0. */
CM_HOT static double fit_grid(const double *u, size_t m, double b, double noise, double *step, double *phase) {
    size_t mid = m / 2;
    double a = 0, x0 = u[mid];
    for (size_t w = 4;; w = w * 3 / 2 + 1) {
        size_t lo = mid > w ? mid - w : 0, hi = mid + w < m ? mid + w : m;
        double sn = 0, sx = 0, snn = 0, snx = 0, k = 0, all = 0;
        for (size_t i = lo; i < hi; i += (hi - lo) / 512 + 1) {
            all++;
            double x = u[i] - x0, y = (x - a) / b, n = floor(y + 0.5);
            if (fabs(y - n) > 0.25) continue;
            sn += n; sx += x; snn += n * n; snx += n * x; k++;
        }
        double den = snn * k - sn * sn;
        if (k * 2 < all) return -1;
        if (den > 0) {
            double nb = (snx * k - sn * sx) / den;
            if (!(nb > b * 0.7 && nb < b * 1.4)) return -1;
            b = nb; a = (sx - b * sn) / k;
        }
        if (lo == 0 && hi == m) break;
    }
    double e = 0, in = 0, all = 0;
    for (size_t i = 0; i < m; i += m / 1024 + 1) {
        all++;
        double y = (u[i] - x0 - a) / b;
        y = fabs(y - floor(y + 0.5));
        if (y < 0.25) { e += y * y; in++; }
    }
    e = sqrt(e / in);
    in /= all;
    if (in < 0.7 || e > 0.13) return -1;         /* 0.144 and half of them is none */
    a += x0;
    *step = b;
    *phase = a - floor(a / b) * b;
    return in * log2(b / noise) - log2(e + 0.02) - (1 - in) * 20;
}

CM_HOT static int find_grid(search_t *S, const double *x, double noise, double *step, double *phase) {
    double *tmp = S->work, *d = S->work + SAMPLE, gain = 0;
    memcpy(tmp, x, S->k * sizeof *x);
    sort_double(tmp, S->k);
    size_t k = 1, nd = 0;
    for (size_t i = 1; i < S->k; i++) if (tmp[i] - tmp[k - 1] > noise) tmp[k++] = tmp[i];
    if (k < 6) return 0;
    for (size_t i = 1; i < k; i++) d[nd++] = tmp[i] - tmp[i - 1];
    sort_double(d, nd);
    static const int at[] = {0, 1, 2, 5, 10, 20, 35, 50, 70};
    double was = 0;
    for (size_t j = 0; j < sizeof at / sizeof *at; j++) {
        double b = d[nd * (size_t)at[j] / 100], s = 0, p = 0;
        if (b < was * 1.0001) continue;
        was = b;
        double g = fit_grid(tmp, k, b, noise, &s, &p);
        if (g > gain) { gain = g; *step = s; *phase = p; }
    }
    return gain > 0;
}

/* The nearest n for q units. */
static inline int64_t count_of(const grid_t *g, double inv, int64_t q) {
    if (g->mul == 1 && !g->shift) return sub(q, g->add);
    /* the middle of the unit, less the phase */
    double x = ((double)q - (double)g->add / (double)((uint64_t)1 << g->shift) + (g->shift ? 0.5 : 0)) * inv;
    return (int64_t)floor(x + 0.5);
}

/* Returns which of c and u it takes, or H_HOLES if the grid is no help. */
static inline int take_apart(const grid_t *g, double inv, double v, int64_t *n, int64_t *c, int64_t *u) {
    int64_t q;
    if (!(v - v == 0)) return H_HOLES;
    if (g->form == F_BITS) q = order_of(v);
    else {
        double x = g->form == F_MUL ? v / g->div : v * g->div;
        if (!(x > -REACH && x < REACH)) return H_HOLES;
        q = (int64_t)floor(x + 0.5);
    }
    *n = count_of(g, inv, q);
    *c = sub(q, units(g, *n));
    *u = sub(order_of(v), order_of(value(g, q)));
    if (zig(*u) >> 40) return H_HOLES;
    return (*c != 0) * H_C | (*u != 0) * H_U;
}
static double inverse(const grid_t *g) { return (double)((uint64_t)1 << g->shift) / (double)g->mul; }

CM_HOT static void try_grid(search_t *S, grid_t *g) {
    double inv = inverse(g);
    g->uses = 0;
    size_t k = 0;
    for (size_t i = 0; i < S->m; i++) {
        int w = take_apart(g, inv, S->x[i], &S->n[i], &S->c[k], &S->u[k]);
        S->fit[i] = w != H_HOLES;
        if (S->fit[i]) { g->uses |= w; k++; }
        else S->n[i] = i ? S->n[i - 1] : 0;
    }
    if (!k) return;
    S->all = k == S->m;
    double bits = 0;
    if (g->form == F_BITS) bits += 0.1;
    bits += (double)(S->k - k) * 64 / (double)k;
    if (g->uses & H_C) bits += cost(S->c, k);
    if (g->uses & H_U) bits += cost(S->u, k);
    if (bits >= S->bits) { S->tries++; return; }     /* whatever the guess */
    bits += best_pred(S, g);
    if (bits < S->bits) { S->bits = bits; S->best = *g; }
}

/* A step of `step` units, starting at `phase`, in integers. */
static int set_step(grid_t *g, double step, double phase) {
    int whole = fabs(step - floor(step + 0.5)) * 4096 < 1e-3 * step && step < 2e9;
    g->shift = 0;
    if (whole) step = floor(step + 0.5);
    else while (g->shift < 40 && step * (double)((uint64_t)2 << g->shift) < 2147483648.0) g->shift++;
    if (step >= 4e18) return 0;
    double one = (double)((uint64_t)1 << g->shift);
    g->mul = (int64_t)floor(step * one + 0.5);
    g->add = (int64_t)floor((phase + (whole ? 0 : 0.5)) * one + (whole ? 0.5 : 0));
    return g->mul > 0;
}

/* Every one a multiple of something, give or take the same rest? */
static void try_multiple(search_t *S, grid_t *g) {
    uint64_t d = 0;
    for (size_t i = 1; i < S->k && d != 1; i++) {
        uint64_t y = (uint64_t)(S->q[i] > S->q[0] ? sub(S->q[i], S->q[0]) : sub(S->q[0], S->q[i]));
        while (y) { uint64_t t = d % y; d = y; y = t; }
    }
    if (d < 2 || d >> 52) return;
    int64_t rest = S->q[0] % (int64_t)d;
    g->mul = (int64_t)d; g->add = rest < 0 ? rest + (int64_t)d : rest;
    try_grid(S, g);
}

CM_HOT static void find_form(search_t *S) {
    grid_t g = {F_BITS, 0, 0, 0, 1, 1, 0, 0, 1.0};
    S->bits = 1e9; S->tries = 0;
    try_grid(S, &g);

    double top = 0;
    size_t flt = 0;
    for (size_t i = 0; i < S->k; i++) {
        if (fabs(S->v[i]) > top) top = fabs(S->v[i]);
        S->q[i] = order_of(S->v[i]);
        flt += (S->q[i] & 0x1FFFFFFF) == 0;
    }
    try_multiple(S, &g);

    /* decimals: the fewest that leave nearly every number within a few doubles */
    int dec = -1, isflt = flt * 100 >= S->k * 97;
    for (int k = 0; k <= (isflt ? 9 : 16) && top * P10[k] < REACH; k++) {
        size_t near = 0, far = 0;
        for (size_t i = 0; i < S->k && far * 100 <= S->k * 3; i++) {
            double w = floor(S->v[i] * P10[k] + 0.5) / P10[k];
            int64_t u = sub(order_of(S->v[i]), order_of(isflt ? (double)(float)w : w));
            if (u >= -8 && u <= 8) near++; else far++;
        }
        if (far * 100 <= S->k * 3 && near) { dec = k; break; }
    }
    double step, phase;
    if (dec >= 0) {
        g.form = isflt ? F_FLOAT : F_DIV; g.div = P10[dec]; g.mul = 1; g.add = 0;
        try_grid(S, &g);
        for (size_t i = 0; i < S->k; i++) S->q[i] = (int64_t)floor(S->v[i] * g.div + 0.5);
        try_multiple(S, &g);
        /* or nearly so, or in steps that are no whole number */
        double *xs = (double *)malloc(S->k * sizeof *xs);
        if (!xs) return;
        for (size_t i = 0; i < S->k; i++) xs[i] = (double)S->q[i];
        if (find_grid(S, xs, 0.5, &step, &phase) && step > 1.2 && set_step(&g, step, phase)) try_grid(S, &g);
        free(xs);
    }

    /* steps that no number of decimals can write: 1/600, or 110/273 */
    if (isflt || (dec >= 0 && dec < 6) || !find_grid(S, S->v, top * 1e-14, &step, &phase)) return;
    double most = top / step;
    if (most >= REACH || (phase > step * 0.05 && phase < step * 0.95)) return;
    double nx = 0, nn = 0;                       /* they start from nothing, then */
    for (size_t i = 0; i < S->k; i++) {
        double n = floor(S->v[i] / step + 0.5);
        if (fabs(S->v[i] / step - n) < 0.25) { nx += n * S->v[i]; nn += n * n; }
    }
    if (nn > 0) step = nx / nn;
    g.shift = 0; g.add = 0; g.form = F_MUL; g.mul = 1; g.div = step;
    try_grid(S, &g);
    g.form = F_DIV; g.div = 1 / step;
    try_grid(S, &g);
    double p0 = 0, q0 = 1, p1 = 1, q1 = 0, y = step;     /* its fractions, shortest first */
    for (int i = 0, tries = 0; i < 24 && tries < 3; i++) {
        double a = floor(y), p2 = a * p1 + p0, q2 = a * q1 + q0;
        if (p2 * most >= REACH || q2 >= REACH) break;
        p0 = p1; q0 = q1; p1 = p2; q1 = q2;
        if (p1 > 0 && fabs(p1 / q1 - step) * most < 0.2 * step) {
            g.mul = (int64_t)p1; g.div = q1; tries++;
            try_grid(S, &g);
        }
        if (y - a < 1e-9) break;
        y = 1 / (y - a);
    }
}

/* ---------------- the list (encoder only) ---------------- */

typedef struct { int64_t v; uint32_t n; } count_t;

static int by_count(const void *a, const void *b) {
    const count_t *x = a, *y = b;
    return x->n != y->n ? (x->n < y->n) - (x->n > y->n) : (x->v > y->v) - (x->v < y->v);
}

/* Sorts those that were met more than twice, and puts them first: nobody asks for
 * the order of the others. Returns how many they are. */
static size_t most_often(count_t *c, size_t m) {
    size_t k = 0;
    for (size_t i = 0; i < m; i++) if (c[i].n > 2) { count_t t = c[k]; c[k++] = c[i]; c[i] = t; }
    qsort(c, k, sizeof *c, by_count);
    return k;
}

/* Would a list pay, going by the sample? */
static int want_list(search_t *S, size_t n) {
    const grid_t *g = &S->best;
    size_t k, m = 0;
    S->all = 0;
    for (size_t i = 0; i < S->m; i++) {
        int64_t c, u;
        S->fit[i] = take_apart(g, inverse(g), S->x[i], &S->n[i], &c, &u) != H_HOLES;
        if (!S->fit[i]) S->n[i] = i ? S->n[i - 1] : 0;
    }
    pred_cost(S, g->pred, (size_t)g->stride, g->zero);          /* leaves them in t */
    k = S->used;
    if (k < 64) return 0;
    double was = cost(S->t, k), bits = 0;
    count_t *c = malloc(k * sizeof *c);
    if (!c) return 0;
    sort_int(S->t, k);
    for (size_t i = 0; i < k; i++) {
        if (!i || S->t[i] != S->t[i - 1]) { c[m].v = S->t[i]; c[m++].n = 0; }
        c[m - 1].n++;
    }
    size_t in = 0, left = 0, often = 0;
    for (size_t i = 0; i < m; i++) if (c[i].n > 2) often += c[i].n;
    if (often * 10 < k) { free(c); return 0; }
    const size_t top = most_often(c, m);
    for (; in < top && in < NLIST; in++) bits += c[in].n * log2((double)k / c[in].n);
    for (size_t i = in; i < m; i++) for (uint32_t j = 0; j < c[i].n; j++) S->t[left++] = c[i].v;
    if (left) bits += (double)left * (log2((double)k / (double)left) + cost(S->t, left));
    bits = bits / (double)k + (double)in * 40 / (double)n;
    free(c);
    return in > 1 && bits < was * 0.97 - 0.02;
}

/* The differences found most often in the whole block. */
static void make_list(list_t *l, const grid_t *g, const uint8_t *hole, const int64_t *nn, size_t n) {
    enum { BITS = 13, SIZE = 1 << BITS };
    count_t *c = calloc(SIZE, sizeof *c);
    l->n = 0;
    if (!c) return;
    int64_t past[PAST] = {0};
    unsigned at = 0, st = (unsigned)g->stride, used = 0;
    for (size_t i = 0; i < n; i++) {
        if (hole[i]) {
            if (st > 1) { past[at & (PAST - 1)] = past[(at - st) & (PAST - 1)]; at++; }
            continue;
        }
        int64_t d = sub(nn[i], guess(g->pred, g->zero, past[(at - st) & (PAST - 1)],
                                     past[(at - 2 * st) & (PAST - 1)], past[(at - 3 * st) & (PAST - 1)]));
        past[at++ & (PAST - 1)] = nn[i];
        uint32_t h = hash_of(d, BITS);
        while (c[h].n && c[h].v != d) h = (h + 1) & (SIZE - 1);
        if (!c[h].n) {
            if (used >= SIZE * 3 / 4) continue;
            used++; c[h].v = d;
        }
        c[h].n++;
    }
    const size_t top = most_often(c, SIZE);
    int64_t v[NLIST];
    for (size_t i = 0; l->n < NLIST && i < top; i++) if (c[i].v) v[l->n++] = c[i].v;
    free(c);
    qsort(v, (size_t)l->n, sizeof *v, by_int);
    for (int i = 0; i < l->n; i++) l->val[i + 1] = v[i];
    list_index(l);
}

/* ---------------- encode and decode ---------------- */

/* Header numbers: 7 bits a byte, the last one with its top bit clear. */
static size_t put_num(uint8_t *p, uint64_t v) {
    size_t i = 0;
    while (v > 127) { p[i++] = (uint8_t)(v | 128); v >>= 7; }
    p[i++] = (uint8_t)v;
    return i;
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
#define HDR_MAX (80 + 10 * NLIST + TSM_HDR)
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

/* One value from end to end: a decimal if it is one, else its 8 bytes. */
static size_t put_same(double v, uint8_t *out, size_t cap) {
    uint8_t b[16];
    size_t len = 0;
    for (int k = 0; k <= 16 && !len && fabs(v) * P10[k] < REACH; k++) {
        double q = floor(v * P10[k] + 0.5);
        if (order_of(q / P10[k]) != order_of(v)) continue;
        b[1] = (uint8_t)k;
        len = 2 + put_num(b + 2, zig((int64_t)q));
    }
    if (!len) {
        uint64_t u;
        memcpy(&u, &v, 8);
        b[1] = 255; put64(b + 2, u); len = 10;
    }
    b[0] = TSG_SAME;
    if (len > cap) return 0;
    memcpy(out, b, len);
    return len;
}
static int get_same(const uint8_t *in, size_t inlen, double *out, size_t n) {
    double v;
    uint64_t u;
    size_t at = 2;
    if (inlen < 3) return -1;
    if (in[1] == 255) {
        if (inlen < 10) return -1;
        u = get64(in + 2);
        memcpy(&v, &u, 8);
    } else {
        if (in[1] > 16 || get_num(in, inlen, &at, &u)) return -1;
        v = (double)unzig(u) / P10[in[1]];
    }
    for (size_t i = 0; i < n; i++) out[i] = v;
    return 0;
}

/* A column taken apart. */
typedef struct tsg_column {
    const double *s;
    search_t *S;
    int64_t *nn, *cc, *uu, *usual;               /* usual: what the usual guess misses by */
    double cost;                                 /* and what that comes to; 0: not yet */
    uint8_t *hole;
    grid_t g;
    size_t n;
    list_t l;                                    /* empty until list_of() */
    int listed;
    tsj_rule_t rule;                             /* what tsg_write_joined() found, and */
    tsj_head_t join;                             /* where from: 0 bytes if nothing */
} column_t;

static void column_free(column_t *c) { free(c->S); free(c->nn); free(c->hole); tsj_free(&c->rule); }

CM_HOT static int column_take(column_t *c, const double *s, size_t n) {
    search_t *S = c->S = malloc(sizeof *S);
    int64_t *nn = c->nn = malloc(4 * n * sizeof *nn);
    uint8_t *hole = c->hole = malloc(n);
    if (!S || !nn || !hole) return -1;
    c->cc = nn + n; c->uu = nn + 2 * n; c->usual = nn + 3 * n; c->n = n; c->s = s;

    /* a sample, in runs. Holes are left out of it where they are most. */
    size_t fin = 0;
    for (size_t i = 0; i < n; i++) fin += s[i] - s[i] == 0;
    int skip = fin * 2 < n;
    size_t of = skip ? fin : n, runs = SAMPLE / RUN, gap = of > SAMPLE ? (of - RUN) / (runs - 1) : 0;
    S->m = S->k = 0; S->run = gap ? RUN : SAMPLE;
    for (size_t i = 0, seen = 0, next = 0; i < n && S->m < SAMPLE; i++) {
        int ok = s[i] - s[i] == 0;
        if (skip && !ok) continue;
        if (seen++ < next) continue;
        if (ok) S->v[S->k++] = s[i];
        S->x[S->m++] = s[i];
        if (gap && S->m % RUN == 0) next = S->m / RUN * gap;
    }
    if (S->k) find_form(S);
    else { grid_t g = {F_BITS, P_LAST, 0, 0, 1, 1, 0, 0, 1.0}; S->best = g; }

    c->g = S->best;
    int64_t held = 0;
    double inv = inverse(&c->g);
    c->g.uses = 0;
    for (size_t i = 0; i < n; i++) {
        int w = take_apart(&c->g, inv, s[i], &nn[i], &c->cc[i], &c->uu[i]);
        c->g.uses |= w;
        hole[i] = w == H_HOLES;
        if (hole[i]) { nn[i] = held; c->cc[i] = c->uu[i] = 0; } else held = nn[i];
    }
    return 0;
}

static size_t put_grid(uint8_t *head, const grid_t *g, int listed) {
    uint64_t u;
    size_t h = 4;
    int whole = g->div >= 1 && g->div < REACH && g->div == floor(g->div);
    head[0] = TSG_GRID;
    head[1] = (uint8_t)(g->form | g->pred << 2 | g->uses << 5);
    head[2] = (uint8_t)(g->shift | whole << 7);
    head[3] = (uint8_t)(g->stride | (listed ? 128 : 0));
    h += put_num(head + h, (uint64_t)g->mul);
    h += put_num(head + h, zig(g->add));
    h += put_num(head + h, zig(g->zero));
    memcpy(&u, &g->div, 8);
    if (whole) h += put_num(head + h, (uint64_t)g->div); else { put64(head + h, u); h += 8; }
    return h;
}

/* The payload: with a rule, `join` is what tsj_load read it from, and `miss` what
 * it leaves. */
static size_t column_write(const column_t *c, const list_t *l, const tsj_rule_t *r, const tsj_head_t *join,
                           const int64_t *miss, uint8_t *out, size_t cap) {
    const grid_t *g = &c->g;
    const size_t n = c->n;
    uint8_t head[HDR_MAX + TSJ_HDR];
    size_t h = put_grid(head, g, l->n), len = 0;
    if (r) { memcpy(head + h, join->b, join->len); h += join->len; }
    if (l->n) {
        head[h++] = (uint8_t)l->n;
        for (int i = 1; i <= l->n; i++) h += put_num(head + h, i > 1 ? (uint64_t)sub(l->val[i], l->val[i - 1]) : zig(l->val[i]));
    }

    coder_t k;
    memset(&k, 0, sizeof k);
    uint8_t *tail = malloc(cap);
    if (!tail) return 0;
    k.low = malloc(n * 25 + 16); k.lcap = n * 25 + 16;
    k.buf = tail; k.cap = cap; k.range = ~(uint64_t)0;
    if (k.low && !write_misses(&k, g->uses, l, r ? r->lean : NULL, miss, c->s, c->hole, c->cc, c->uu, n)) {
        flush(&k);
        size_t t = k.pos;
        h += put_num(head + h, k.lpos);
        if (!k.bad && h + k.lpos + t <= cap) {
            memcpy(out, head, h);
            memcpy(out + h, k.low, k.lpos);
            memcpy(out + h + k.lpos, tail, t);
            len = h + k.lpos + t;
        }
    }
    free(k.low);
    free(tail);
    return len;
}

/* Every number the same? */
static int all_same(const double *s, size_t n) {
    uint64_t first, u;
    memcpy(&first, s, 8);
    for (size_t i = 1; i < n; i++) if (memcpy(&u, &s[i], 8), u != first) return 0;
    return 1;
}

column_t *tsg_take(const double *s, size_t n) {
    if (n == 0 || all_same(s, n)) return NULL;
    column_t *c = calloc(1, sizeof *c);
    if (c && column_take(c, s, n)) { tsg_drop(c); c = NULL; }
    return c;
}
void tsg_drop(column_t *c) {
    if (!c) return;
    column_free(c);
    free(c);
}

double tsg_bits(const column_t *c) { return c->S->bits; }

static const list_t *list_of(column_t *c) {
    if (!c->listed && c->S->k && want_list(c->S, c->n)) make_list(&c->l, &c->g, c->hole, c->nn, c->n);
    c->listed = 1;
    return &c->l;
}

/* What a rule leaves to be coded. `own` is the column as a sum sees it. */
CM_HOT static void add_lag(int64_t *sum, const int64_t *v, int64_t w, size_t lag, size_t n) {
    for (size_t i = lag + 1; i < n; i++) sum[i] = (int64_t)((uint64_t)sum[i] + (uint64_t)w * (uint64_t)sub(v[i - lag], v[i - lag - 1]));
}
CM_HOT static void end_sum(int64_t *sum, const int64_t *v, int64_t level, int shift, size_t n) {
    for (size_t i = 1; i < n; i++) sum[i] = (int64_t)((uint64_t)sum[i] + (uint64_t)level * (uint64_t)v[i - 1]);
    if (shift) for (size_t i = 0; i < n; i++) sum[i] = shr((uint64_t)sum[i], shift);
    for (size_t i = 1; i < n; i++) sum[i] = add(sum[i], v[i - 1]);
}
CM_HOT static void sub_all(int64_t *miss, const int64_t *v, const int64_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) miss[i] = sub(v[i], p[i]);
}
static void misses(const column_t *c, const tsj_rule_t *r, const int64_t *own_v, int64_t *miss) {
    const grid_t *g = &c->g;
    int64_t past[PAST] = {0};
    unsigned at = 0;
    const unsigned st = (unsigned)g->stride;
    const size_t n = c->n;
    const int kind = r ? r->kind : TSJ_USUAL, plain = !(g->uses & H_HOLES);
    size_t i = 0;
    if (plain && kind == TSJ_SAME) { sub_all(miss, c->nn, r->known, n); return; }
    if (plain && kind == TSJ_SUM) {
        memcpy(miss, r->known, n * sizeof *miss);
        for (int k = 0; k < r->nlag; k++) add_lag(miss, own_v, r->w[k], (size_t)r->lag[k], n);
        end_sum(miss, own_v, r->level, r->shift, n);
        if (r->bits) for (; i < n; i++) miss[i] = order_of((double)miss[i] * r->unfix);
        sub_all(miss, c->nn, miss, n);
        return;
    }
    own_t own;
    memset(&own, 0, sizeof own);
    for (; i < n; i++) {
        if (plain && i == 3 * st) { miss_all(miss, c->nn, g->pred, g->zero, st, i, n); return; }
        miss[i] = 0;
        if (c->hole[i]) {
            if (st > 1) { past[at & (PAST - 1)] = past[(at - st) & (PAST - 1)]; at++; }
            continue;
        }
        int64_t p;
        if (kind == TSJ_SAME) p = r->known[i];
        else if (kind == TSJ_SUM) {
            p = own_sum(r, &own, r->known[i]);
            own_next(&own, own_v[i]);
        } else p = guess(g->pred, g->zero, past[(at - st) & (PAST - 1)], past[(at - 2 * st) & (PAST - 1)], past[(at - 3 * st) & (PAST - 1)]);
        past[at++ & (PAST - 1)] = c->nn[i];
        miss[i] = sub(c->nn[i], p);
    }
}
static const int64_t *usual_of(column_t *c) {
    if (c->cost == 0) { misses(c, NULL, NULL, c->usual); c->cost = cost(c->usual, c->n) + 1e-300; }
    return c->usual;
}

size_t tsg_write(column_t *c, uint8_t *out, size_t cap) {
    return column_write(c, list_of(c), NULL, NULL, usual_of(c), out, cap);
}

size_t tsg_encode(const double *s, size_t n, uint8_t *out, size_t cap) {
    if (n == 0) return 0;
    if (all_same(s, n)) return put_same(s[0], out, cap);
    column_t *c = tsg_take(s, n);
    size_t r = c ? tsg_write(c, out, cap) : 0;
    tsg_drop(c);
    return r;
}

/* How strongly to lean, by coding a stretch from the middle, and the part of it
 * that saves. 0: not at all. */
static int lean_by(const column_t *c, const list_t *l, const tsj_rule_t *r, const int64_t *miss, double *saves) {
    enum { STRETCH = 8192 };
    size_t n = c->n < STRETCH ? c->n : STRETCH, from = (c->n - n) / 2, best = 0, plain = 0;
    int16_t *lean = malloc((n + 1) * sizeof *lean);
    int by = 0;
    coder_t k;
    memset(&k, 0, sizeof k);
    k.lcap = k.cap = n * 25 + 64;
    k.low = malloc(2 * k.cap); k.buf = k.low + k.cap;
    if (lean && k.low) for (int a = 0; a <= 16 && by * 2 >= a - 4; a = a ? 2 * a : 4) {   /* until it gets no better */
        k.pos = k.lpos = 0; k.base = k.acc = 0; k.have = k.bad = 0; k.range = ~(uint64_t)0;
        for (size_t i = 0; i < n; i++) lean[i] = (int16_t)(r->lean[from + i] * a / 8);
        if (write_misses(&k, c->g.uses, l, lean, miss + from, c->s + from, c->hole + from, c->cc + from, c->uu + from, n)) break;
        size_t len = k.pos + k.lpos;
        if (!a) plain = len;
        if (!a || len + len / 512 + 4 < best) { best = len; by = a; }
    }
    *saves = plain ? 1 - (double)best / (double)plain : 0;
    free(k.low); free(lean);
    return by;
}

size_t tsg_write_joined(column_t *c, tsj_from_t *from, uint8_t *out, size_t cap, int *sure) {
    const double *const s = c->s;
    const size_t n = c->n;
    if (sure) *sure = 0;
    if (n < 128) return 0;
    static const list_t none;
    const list_t *l = &none;
    tsj_rule_t r, t;
    tsj_head_t head, h;
    size_t len = 0, at;
    int64_t *miss = malloc(3 * n * sizeof *miss), *other = miss + n, *own = other + n;
    const int64_t *usual = usual_of(c);
    if (!miss) return 0;
    memset(&r, 0, sizeof r);
    head.len = 0;

    tsj_job_t j = {.s = s, .own = c->nn, .usual = usual, .hole = c->hole, .n = n, .bits = c->g.form == F_BITS, .npair = -1};
    if (j.bits) {
        double top = 0;
        int e;
        for (size_t i = 0; i < n; i++) if (!c->hole[i] && fabs(s[i]) > top) top = fabs(s[i]);
        frexp(top, &e);
        j.scale = 46 - e;
        if (j.scale > 1000) j.scale = 1000;
        int64_t held = 0;
        for (size_t i = 0; i < n; i++) own[i] = held = c->hole[i] ? held : tsj_fixed(s[i], ldexp(1, j.scale), TSJ_WIDE, held);
        j.own = own;
    }
    const int64_t *left = usual;                       /* to be coded, as it stands */
    double was = c->cost, best = was;
    for (int kind = TSJ_SUM; kind <= TSJ_SAME; kind++) {
        if (kind == TSJ_SAME && (c->g.mul != 1 || c->g.shift || c->g.add)) break;
        if (!(kind == TSJ_SUM ? tsj_find_sum(&j, from, &h) : tsj_find_same(&j, from, &h))) continue;
        at = 0;
        if (tsj_load(&t, h.b, h.len, &at, j.bits, from, n)) continue;
        misses(c, &t, j.own, other);
        double b = cost(other, n) + 8.0 * (double)h.len / (double)n;
        if (b < best - was * 0.002) {                  /* or it is not worth the time */
            best = b;
            tsj_free(&r); r = t; head = h;
            int64_t *m = miss; miss = other; other = m; left = miss;
        } else tsj_free(&t);
    }
    /* Columns of which the estimate says at least 1.5% do gain by it, but it
     * knows nothing of lists. */
    if (r.kind == TSJ_USUAL) l = list_of(c);
    const int guess = r.kind == TSJ_USUAL || !list_of(c)->n;
    double hope = was > 0 ? best / was : 1;            /* what is left of it */
    if (tsj_find_lean(&j, left, from, &head, &h) && !tsj_add_lean(&r, &h, from, n)) {
        double saves;
        int by = lean_by(c, l, &r, left, &saves);
        tsj_weigh_lean(&r, by, n);
        hope *= 1 - saves;
        h.b[1] = (uint8_t)by;
        c->join = h;
        if (by) head = h;
    } else c->join = head;
    if (sure) *sure = guess && hope < 0.985;
    if (head.len) len = column_write(c, l, &r, &head, left, out, cap);
    tsj_free(&c->rule);
    c->rule = r;
    free(miss < other ? miss : other);
    tsj_done(&j);
    return len;
}

/* A mix weighs for itself how lively others are: a whole for a whole. */
#define PLAIN_LEAN 8

size_t tsg_write_mixed(column_t *c, tsj_from_t *from, uint8_t *out, size_t cap) {
    static const list_t none;
    const size_t n = c->n;
    tsj_rule_t *r = &c->rule;
    size_t best = 0;
    if (n < 128) return 0;
    if (r->live) { c->join.b[1] = PLAIN_LEAN; tsj_weigh_lean(r, PLAIN_LEAN, n); }
    const int ruled = c->join.len > 0;
    tsm_t *mix = tsm_new(n, c->g.form == F_BITS);
    coder_t k;
    memset(&k, 0, sizeof k);
    k.lcap = k.cap = n * 25 + 64;
    k.low = malloc(2 * k.cap); k.buf = k.low + k.cap;
    uint8_t *to = malloc(cap);
    if (!mix || !k.low || !to || (r->live && !r->lean) || tsm_plan(mix, c->s, c->nn, c->hole, from)) goto done;
    for (int way = -1, ways = 0; way < ways; way++) {        /* -1: only looking */
        if (way >= 0 && tsm_begin(mix, way, to, cap)) break;
        k.pos = k.lpos = 0; k.base = k.acc = 0; k.have = k.bad = 0; k.range = ~(uint64_t)0;
        int bad = code_all(&k, 1, &c->g, &none, r, mix, NULL, NULL, c->s, c->hole, c->nn, c->cc, c->uu, n);
        if (way < 0) {
            if (bad || !(ways = tsm_settle(mix, c->nn, c->hole, ruled))) break;
            continue;
        }
        if (bad) continue;
        flush(&k);
        uint8_t head[HDR_MAX + TSJ_HDR];
        size_t h = put_grid(head, &c->g, 0), len = tsm_end(mix);
        h += tsm_put(mix, head + h);
        if (ruled) { memcpy(head + h, c->join.b, c->join.len); h += c->join.len; }
        h += put_num(head + h, k.lpos);
        h += put_num(head + h, k.pos);
        size_t all = h + k.lpos + k.pos + len;
        if (k.bad || tsm_bad(mix) || all > cap || (best && all >= best)) continue;
        memcpy(out, head, h);
        memcpy(out + h, k.low, k.lpos);
        memcpy(out + h + k.lpos, k.buf, k.pos);
        memcpy(out + h + k.lpos + k.pos, to, len);
        best = all;
    }
done:
    tsm_free(mix);
    free(k.low); free(to);
    return best;
}

int tsg_decode(const uint8_t *in, size_t inlen, double *out, size_t n) { return tsg_decode_joined(in, inlen, out, n, NULL); }

static int get_grid(const uint8_t *in, size_t inlen, size_t *at, grid_t *g) {
    if (inlen < 4 || in[0] != TSG_GRID) return -1;
    g->form = in[1] & 3; g->pred = in[1] >> 2 & 7; g->uses = in[1] >> 5;
    g->shift = in[2] & 127; g->stride = in[3] & 127;
    if (g->shift > 40 || g->stride < 1 || g->stride > 16) return -1;
    size_t h = 4;
    uint64_t mul, first, zero, u;
    if (get_num(in, inlen, &h, &mul) || get_num(in, inlen, &h, &first) || get_num(in, inlen, &h, &zero)) return -1;
    g->mul = (int64_t)mul; g->add = unzig(first); g->zero = unzig(zero);
    if (in[2] >> 7) {
        if (get_num(in, inlen, &h, &u)) return -1;
        g->div = (double)u;
    } else {
        if (inlen - h < 8) return -1;
        u = get64(in + h); h += 8;
        memcpy(&g->div, &u, 8);
    }
    *at = h;
    return 0;
}

/* The two streams from h on, the first of nl bytes and the second of nb. */
static coder_t opened(const uint8_t *in, size_t h, size_t nl, size_t nb) {
    coder_t k;
    memset(&k, 0, sizeof k);
    k.low = (uint8_t *)(uintptr_t)(in + h); k.lcap = nl;
    k.buf = (uint8_t *)(uintptr_t)(in + h + nl); k.cap = nb;
    k.range = ~(uint64_t)0;
    k.base = (uint64_t)take32(k.buf, &k.pos, k.cap) << 32;
    k.base |= take32(k.buf, &k.pos, k.cap);
    return k;
}

int tsg_decode_mixed(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from) {
    static const list_t none;
    grid_t g;
    size_t h;
    uint64_t nl, nb;
    if (get_grid(in, inlen, &h, &g) || in[3] >> 7) return -1;
    tsj_rule_t r;
    memset(&r, 0, sizeof r);
    int rc = -1;
    tsm_t *mix = tsm_new(n, g.form == F_BITS);
    int ruled = mix ? tsm_get(mix, in, inlen, &h, from) : -1;
    if (ruled < 0 || (ruled && tsj_load(&r, in, inlen, &h, g.form == F_BITS, from, n))) goto done;
    if (get_num(in, inlen, &h, &nl) || get_num(in, inlen, &h, &nb) || nl > inlen - h || nb > inlen - h - nl) goto done;
    if (tsm_open(mix, in + h + nl + nb, inlen - h - nl - nb)) goto done;
    coder_t k = opened(in, h, nl, nb);
    rc = code_all(&k, 0, &g, &none, &r, mix, from, out, NULL, NULL, NULL, NULL, NULL, n);
done:
    tsj_free(&r);
    tsm_free(mix);
    return rc;
}

int tsg_decode_joined(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from) {
    if (!from && inlen && in[0] == TSG_SAME) return get_same(in, inlen, out, n);
    grid_t g;
    size_t h;
    uint64_t u, nl;
    if (get_grid(in, inlen, &h, &g)) return -1;
    tsj_rule_t r;
    memset(&r, 0, sizeof r);
    if (from && tsj_load(&r, in, inlen, &h, g.form == F_BITS, from, n)) return -1;
    int rc = -1;
    list_t l;
    memset(&l, 0, sizeof l);
    if (in[3] >> 7) {
        if (h >= inlen) goto done;
        l.n = in[h++];
        for (int i = 1; i <= l.n; i++) {
            if (get_num(in, inlen, &h, &u)) goto done;
            l.val[i] = i > 1 ? add(l.val[i - 1], (int64_t)u) : unzig(u);
        }
    }
    if (get_num(in, inlen, &h, &nl) || nl > inlen - h) goto done;
    coder_t k = opened(in, h, nl, inlen - h - nl);
    rc = from ? code_all(&k, 0, &g, &l, &r, NULL, from, out, NULL, NULL, NULL, NULL, NULL, n)
              : code_all(&k, 0, &g, &l, NULL, NULL, NULL, out, NULL, NULL, NULL, NULL, NULL, n);
done:
    tsj_free(&r);
    return rc;
}
