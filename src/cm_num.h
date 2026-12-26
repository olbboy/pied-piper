/* cm_num.h — codes one prediction error under many contexts at once.
 *
 * The codecs that predict numbers (video samples, telemetry) all end the same
 * way: a small signed integer, usually zero, whose spread depends on a dozen
 * things that are each a little informative. This codes that integer as a
 * handful of yes/no questions — zero? negative? more than one? — and mixes the
 * opinion of every context on each of them.
 *
 * Integer only, for the reason given in cm.h. */
#ifndef PP_CM_NUM_H
#define PP_CM_NUM_H

#include "cm.h"
#include <stdlib.h>

#ifndef NUM_MAXC               /* contexts, at most; the archives of codec_vidx depend on it */
#define NUM_MAXC  24
#endif
#define NUM_SETS  4            /* weight sets, chosen by sel[0..3] < NUM_SEL */
#define NUM_SEL   256
#define NUM_NODES 48           /* questions with weights of their own */
#define NUM_NIN   (2 * NUM_MAXC + 1)

/* The weights of the sets, then those of the final mix, in one array. The video
 * codec's fourth selector runs to 263, so its last eight values borrow weights
 * of the final mix. That was an accident, but archives depend on it. */
#define NUM_WF    (NUM_SETS * NUM_SEL * NUM_NODES * NUM_NIN)

typedef struct {
    cm_ac_t    ac;
    cm_slot_t *slot;           /* one table per context, in lines of 16 */
    int        nc, bits;
    int32_t    trust[256];
    int32_t    w[NUM_WF + NUM_SEL * NUM_NODES * NUM_SETS];   /* see num_w, num_wf */
    uint16_t   apm[2][NUM_SEL * NUM_NODES * CM_APM_N];
} cm_num_t;

CM_INLINE int32_t *num_w(cm_num_t *m, int set, int sel, int node) {
    return m->w + (((size_t)set * NUM_SEL + (size_t)sel) * NUM_NODES + (size_t)node) * NUM_NIN;
}
CM_INLINE int32_t *num_wf(cm_num_t *m, int sel, int node) {
    return m->w + NUM_WF + ((size_t)sel * NUM_NODES + (size_t)node) * NUM_SETS;
}

static inline void cm_num_free(cm_num_t *m) { if (m) { free(m->slot); free(m); } }

/* `bits`: slots per context, log2. Pick it from the block size so that small
 * blocks do not pay for clearing a large table. */
static inline cm_num_t *cm_num_new(int nc, int bits) {
    cm_init();
    cm_num_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->nc = nc; m->bits = bits;
    m->slot = malloc(((size_t)nc << bits) * sizeof(cm_slot_t));
    if (!m->slot) { free(m); return NULL; }
    cm_slots_init(m->slot, (size_t)nc << bits);
    for (int k = 0; k < 256; k++) m->trust[k] = (2 * k + 1) * 4096 / (2 * k + 4);
    for (int s = 0; s < NUM_SETS; s++)
        for (int i = 0; i < NUM_SEL; i++)
            for (int n = 0; n < NUM_NODES; n++)
                for (int k = 0; k < nc; k++) num_w(m, s, i, n)[k] = CM_W_ONE * 3 / 2 / nc;
    for (int i = 0; i < NUM_SEL; i++)
        for (int n = 0; n < NUM_NODES; n++)
            for (int s = 0; s < NUM_SETS; s++) num_wf(m, i, n)[s] = CM_W_ONE / NUM_SETS;
    for (int a = 0; a < 2; a++) cm_apm_init(m->apm[a], NUM_SEL * NUM_NODES);
    return m;
}

typedef struct {
    cm_num_t *m;
    uint32_t  h[NUM_MAXC];
    cm_slot_t *line[NUM_MAXC];
    int       cur;             /* which line of the context is loaded */
    const int *sel;
} num_ctx_t;

CM_INLINE void num_line(num_ctx_t *c, int nc, int which) {
    cm_num_t *m = c->m;
    for (int k = 0; k < nc; k++) {
        uint32_t h = cm_hash(c->h[k], (uint32_t)which * 64 + (uint32_t)k) >> (32 - m->bits);
        c->line[k] = m->slot + ((size_t)k << m->bits) + (h & ~15u);
    }
    c->cur = which;
}

/* One question: number `in` of the sixteen that share a cache line, with weights
 * number wn. */
CM_INLINE int num_bit_at(num_ctx_t *c, int nc, int bit, int line, int in, int wn, int limit) {
    cm_num_t *m = c->m;
    if (line != c->cur) num_line(c, nc, line);
    int32_t x[NUM_NIN];
    const int nin = 2 * nc + 1;
    for (int k = 0; k < nc; k++) {
        cm_slot_t s = c->line[k][in];
        int t = m->trust[s & 255];
        x[k] = cm_slot_st(s) * t / 4096;
        x[nc + k] = (((int32_t)(s >> 16) - 32768) / 64) * t / 4096;
    }
    x[2 * nc] = 256;
    int32_t o[NUM_SETS], *w[NUM_SETS];
    for (int s = 0; s < NUM_SETS; s++) {
        w[s] = num_w(m, s, c->sel[s], wn);
        o[s] = cm_dot(x, w[s], nin);
    }
    int32_t *wf = num_wf(m, c->sel[0], wn);
    int st = cm_dot(o, wf, NUM_SETS), p = cm_squash(st);
    cm_apm_t a0, a1;
    int q0 = cm_apm_p(&a0, m->apm[0], st, c->sel[1] * NUM_NODES + wn);
    int q1 = cm_apm_p(&a1, m->apm[1], st, c->sel[2] * NUM_NODES + wn);
    int pf = (2 * p + q0 + q1 + 2) >> 2;
    if (pf < 1) pf = 1;
    if (pf > 65535) pf = 65535;
    bit = cm_ac_code(&m->ac, bit, (uint32_t)pf);
    int t = bit ? 65535 : 0;
    for (int s = 0; s < NUM_SETS; s++) cm_train(w[s], x, nin, (t - cm_squash(o[s])) >> 2);
    cm_train(wf, o, NUM_SETS, (t - p) >> 4);
    cm_apm_update(&a0, bit, 6);
    cm_apm_update(&a1, bit, 6);
    for (int k = 0; k < nc; k++) cm_slot_update(&c->line[k][in], bit, limit);
    return bit;
}

/* The same where it has one name for all of this. */
CM_INLINE int num_bit(num_ctx_t *c, int nc, int bit, int node, int limit) {
    return num_bit_at(c, nc, bit, node >> 4, node & 15, node < NUM_NODES ? node : NUM_NODES - 1, limit);
}

/* Codes v, or decodes and returns it. Any int64 except INT64_MIN. */
CM_INLINE int64_t cm_num_code(cm_num_t *m, int nc, const uint32_t *ctx, const int *sel,
                              int64_t v, int limit) {
    num_ctx_t c;
    c.m = m; c.sel = sel; c.cur = -1;
    for (int k = 0; k < nc; k++) c.h[k] = ctx[k];
    if (num_bit(&c, nc, v == 0, 0, limit)) return 0;
    int neg = num_bit(&c, nc, v < 0, 1, limit);
    uint64_t a = (v < 0 ? 0 - (uint64_t)v : (uint64_t)v) - 1;
    /* "is it more than this?" up to six, then the length of what is left */
    int node = 2;
    uint64_t r;
    for (; node < 8; node++)
        if (!num_bit(&c, nc, a > (uint64_t)(node - 2), node, limit)) {
            r = (uint64_t)(node - 2);
            goto out;
        }
    a -= 6; a += 1;                       /* >= 1 */
    int len = 0;
    while (len < 62 && num_bit(&c, nc, (a >> len) > 1, node + len < 32 ? node + len : 31, limit)) len++;
    /* the bits under the leading one; past the first three they are noise */
    r = 1;
    for (int b = len - 1; b >= 0; b--) {
        int bit = (int)((a >> b) & 1), d = len - 1 - b;
        if (d < 3) bit = num_bit(&c, nc, bit, 32 + (len > 7 ? 7 : len) * 8 + (1 << d) - 1 + (int)(r & ((1u << d) - 1)), limit);
        else bit = cm_ac_code(&m->ac, bit, 32768);
        r = r * 2 + (uint64_t)bit;
    }
    r = r - 1 + 6;
out:
    r += 1;
    return neg ? (int64_t)(0 - r) : (int64_t)r;
}

/* Small helpers for building contexts. */
CM_INLINE int num_qmag(uint64_t a) {      /* 0..: two steps per octave */
    if (a < 4) return (int)a;
    int l = 63 - __builtin_clzll(a);
    return 2 * l + (int)((a >> (l - 1)) & 1);
}
CM_INLINE int num_qsgn(int64_t v) {       /* the same, signed, centred on 128 */
    return v < 0 ? 128 - num_qmag(0 - (uint64_t)v) : 128 + num_qmag((uint64_t)v);
}

#endif /* PP_CM_NUM_H */
