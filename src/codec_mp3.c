/* codec_mp3.c — see codec_mp3.h.
 *
 * Block payload: one arithmetic-coded stream of items, each a frame or a run
 * of other bytes (tags, padding, a frame cut by the block edge). The main data
 * of all frames is treated as one continuous bit stream, because that is what
 * the bit reservoir makes it: a frame's data usually starts inside an earlier
 * frame. The decoder rebuilds that stream first and slots it back between the
 * headers at the end.
 */
#include "codec_mp3.h"
#include "mp3_parse.h"
#include "mp3_predict.h"
#include "cm.h"
#include <stdlib.h>
#include <string.h>

/* A line quantised to zero was not silent, only below half a step. */
#define ZERO_Q4 5

/* ---------------- model state ----------------
 * The numbers below were tuned on eight files, marked tuned_on in
 * bench/max-corpus.json so that results can be read without them. */
#define NCOEF     29           /* contexts per magnitude decision */
#define COEF_BITS 19           /* slots per context, log2, at most */
#define NIN       (NCOEF + 2)  /* plus a bias and the match model */
#define NSETS     6            /* weight sets voting on a magnitude */
#define SETMAX    1024
#define NSIGN     16           /* contexts per sign */
#define SIGN_BITS 16
#define NGEN      10           /* contexts per side-information bit */
#define GEN_BITS  18
#define NLMS      25           /* neighbours in the magnitude estimate */
#define REC_MAX   16384        /* granules remembered per channel */
#define NSIG      32           /* bands in the outline of a granule */

#define LINES (576 + 32)       /* guard lines on both sides */
#define PAD 16

typedef struct {
    int32_t g[LINES];          /* step size per line, quarter powers of two */
    int32_t m[LINES];          /* magnitude, Q4 */
    int8_t  s[LINES];          /* sign: -1, 0, 1 */
} spec_t;

typedef struct {
    cm_ac_t ac;

    cm_slot_t *coef;           /* NCOEF tables of 1 << cbits */
    int cbits;
    cm_slot_t *sign;
    cm_slot_t *gen;
    int32_t w[NSETS][SETMAX][NIN];
    int32_t wf[1024][NSETS];
    int32_t ws[3][256][NSIGN + 2];
    int32_t wg[2][1024][NGEN + 1];
    uint16_t apm[2][1024 * CM_APM_N];

    /* what the coefficient contexts look at */
    spec_t hist[2][3];         /* per channel, newest first */
    int    hpos[2];
    int32_t avg[2][LINES], avgg[2][LINES];
    uint8_t esf[2][40];        /* scalefactors in force */
    mp3_gr_t last[2][2];       /* side information of the previous frame */
    int     exl;
    int16_t bstep[2][40];      /* effective step of each band last time */

    /* exact repeats of earlier material: loops and sequenced music */
    uint8_t  *mbuf[2];
    uint32_t *mtab[2];
    uint32_t mptr[2], mref[2], mrun[2];
    uint64_t mwin[2];

    /* The same, but forgiving. Music repeats itself without repeating its bits, so
     * this keeps an outline of every granule and looks for the stretch that
     * sounded most like the present; what followed it then is a good guess at what
     * follows now. Twice over: once going by the last couple of granules, which
     * suits short loops, and once by a second or so, which suits whole phrases. */
    uint8_t  *rlev[2];         /* 576 signed levels a granule, see rec_level */
    uint8_t  *rsig[2];         /* its outline */
    uint8_t  *rcls[2];         /* kind of block and stereo mode */
    uint16_t *rdis[2][2];      /* how unlike the present the run up to it was */
    int       rcap, rn[2];

    int32_t lms[4][24][NLMS];  /* online estimate of a magnitude from its neighbours */
    mp3_pred_t snd;            /* the sound so far, for signed predictions */
    int32_t perr[2][LINES];    /* how far off they have been, per line */
    int32_t e0[LINES];         /* left channel's surprise in this granule */
    int64_t sxy[24], sxx[24];  /* and how much of it the right one shares */
    int32_t dq[2][3][576];     /* dequantised history, same slots as hist */
    int     ms;
    int32_t  trust[256];       /* (2n + 1) / (2n + 4), Q12 */
    uint32_t pow[256];         /* 2^(3k/16), Q12, k = -128..127 */

#ifdef MP3_STATS
    double cost[8]; int cat; long nnz;
#endif
} model_t;

#define MBUF_BITS 21
#define MTAB_BITS 18

#ifdef MP3_STATS
#include <math.h>
#include <stdio.h>
#define STAT(m, p, bit) ((m)->cost[(m)->cat] -= log2((bit) ? (p) / 65536.0 : 1 - (p) / 65536.0) / 8)
#define CAT(m, c) ((m)->cat = (c))
#define NNZ(m) ((m)->nnz++)
#else
#define STAT(m, p, bit) ((void)0)
#define CAT(m, c) ((void)0)
#define NNZ(m) ((void)0)
#endif

static void model_free(model_t *m) {
    if (!m) return;
    free(m->coef); free(m->sign); free(m->gen);
    for (int c = 0; c < 2; c++) {
        free(m->mbuf[c]); free(m->mtab[c]);
        free(m->rlev[c]); free(m->rsig[c]); free(m->rcls[c]);
        free(m->rdis[0][c]); free(m->rdis[1][c]);
    }
    free(m);
}

static model_t *model_new(size_t n) {
    model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    /* a short block cannot fill large tables, so it does not wait for them */
    m->cbits = 14;
    while (m->cbits < COEF_BITS && (size_t)1 << m->cbits < n * 8) m->cbits++;
    size_t nc = (size_t)NCOEF << m->cbits, ns = (size_t)NSIGN << SIGN_BITS;
    size_t ng = (size_t)NGEN << GEN_BITS;
    m->coef = malloc(nc * sizeof(cm_slot_t));
    m->sign = malloc(ns * sizeof(cm_slot_t));
    m->gen  = malloc(ng * sizeof(cm_slot_t));
    int ok = m->coef && m->sign && m->gen;
    m->rcap = n / 64 + 16 > REC_MAX ? REC_MAX : (int)(n / 64 + 16);
    for (int c = 0; c < 2; c++) {
        m->mbuf[c] = calloc((size_t)1 << MBUF_BITS, 1);
        m->mtab[c] = calloc((size_t)1 << MTAB_BITS, sizeof(uint32_t));
        m->rlev[c] = malloc((size_t)m->rcap * 576);
        m->rsig[c] = malloc((size_t)m->rcap * NSIG);
        m->rcls[c] = malloc((size_t)m->rcap);
        m->rdis[0][c] = malloc((size_t)m->rcap * sizeof(uint16_t));
        m->rdis[1][c] = malloc((size_t)m->rcap * sizeof(uint16_t));
        ok = ok && m->mbuf[c] && m->mtab[c] && m->rlev[c] && m->rsig[c] && m->rcls[c] &&
             m->rdis[0][c] && m->rdis[1][c];
    }
    if (!ok) { model_free(m); return NULL; }
    cm_slots_init(m->coef, nc);
    cm_slots_init(m->sign, ns);
    cm_slots_init(m->gen, ng);
    for (int s = 0; s < NSETS; s++)
        for (int i = 0; i < SETMAX; i++)
            for (int k = 0; k < NIN; k++) m->w[s][i][k] = 5000;
    for (int i = 0; i < 1024; i++)
        for (int k = 0; k < NSETS; k++) m->wf[i][k] = CM_W_ONE / NSETS;
    for (int s = 0; s < 3; s++)
        for (int i = 0; i < 256; i++)
            for (int k = 0; k <= NSIGN + 1; k++) m->ws[s][i][k] = CM_W_ONE * 3 / 20;
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 1024; i++)
            for (int k = 0; k <= NGEN; k++) m->wg[s][i][k] = CM_W_ONE * 3 / 10;
    for (int a = 0; a < 4; a++)
        for (int b = 0; b < 24; b++)
            for (int k = 0; k < NLMS; k++) m->lms[a][b][k] = 65536 / NLMS;
    for (int a = 0; a < 2; a++) cm_apm_init(m->apm[a], 1024);
    for (int n = 0; n < 256; n++) m->trust[n] = (2 * n + 1) * 4096 / (2 * n + 4);
    /* 2^(3/16) = 1.138788635 in Q30, applied from the centre outwards */
    uint64_t up = (uint64_t)4096 << 16, dn = up;
    for (int k = 0; k < 128; k++) {
        if (k) { up = (up * 1222765000u) >> 30; dn = (dn << 30) / 1222765000u; }
        uint64_t u = up >> 16;
        m->pow[128 + k] = u > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)u;
        m->pow[128 - k] = (uint32_t)(dn >> 16);
    }
    return m;
}

CM_INLINE int cap(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }

/* Three steps per octave over a Q4 magnitude. */
CM_INLINE int qlog(int v) {
    if (v < 4) return v < 2 ? 0 : 1;
    int l = 31 - __builtin_clz((unsigned)v);
    return 2 + (l - 2) * 4 + ((v >> (l - 2)) & 3);
}

CM_INLINE int rescale(const model_t *m, int v, int from, int to) {
    int d = from - to;
    if (d > 127) d = 127;
    if (d < -127) d = -127;
    uint64_t r = ((uint64_t)(uint32_t)v * m->pow[128 + d]) >> 12;
    return r > 0xFFFF ? 0xFFFF : (int)r;
}

/* ---------------- side information and loose bytes ----------------
 * A value of up to 13 bits, as a binary tree, under NGEN contexts. `id` names
 * the field and picks the weights. */
static uint32_t code_val(model_t *m, uint32_t v, int nbits, int id,
                         const uint32_t ctx[NGEN]) {
    uint32_t node = 1;
    for (int b = nbits - 1; b >= 0; b--) {
        int bit = (int)((v >> b) & 1);
        int32_t x[NGEN + 1];
        cm_slot_t *s[NGEN];
        for (int k = 0; k < NGEN; k++) {
            uint32_t h = cm_hash(ctx[k] + (uint32_t)id * 0x10000001u, node * 8 + (uint32_t)k);
            s[k] = &m->gen[((size_t)k << GEN_BITS) + (h >> (32 - GEN_BITS))];
            x[k] = cm_slot_st(*s[k]);
        }
        x[NGEN] = 128;
        int32_t *w0 = m->wg[0][id * 16 + b], *w1 = m->wg[1][id];
        int st0 = cm_dot(x, w0, NGEN + 1), st1 = cm_dot(x, w1, NGEN + 1);
        int p0 = cm_squash(st0), p1 = cm_squash(st1);
        int p = cm_squash((st0 + st1) / 2);
        bit = cm_ac_code(&m->ac, bit, (uint32_t)p);
        STAT(m, p, bit);
        int t = bit ? 65535 : 0;
        cm_train(w0, x, NGEN + 1, (t - p0) >> 3);
        cm_train(w1, x, NGEN + 1, (t - p1) >> 5);
        for (int k = 0; k < NGEN; k++) cm_slot_update(s[k], bit, 60);
        node = node * 2 + (uint32_t)bit;
    }
    return node - (1u << nbits);
}

enum { F_KIND, F_LEN, F_BYTE, F_HDR, F_CRC, F_PRIV, F_MDB, F_SCFSI, F_BV, F_QUADS,
       F_GAIN, F_SFC, F_WIN, F_TSEL, F_SBG, F_REG, F_REG2, F_FLAGS, F_SF, F_TAIL, F_TBYTE,
       F_SIDE, F_OK, F_ZERO };

static uint32_t code_direct(model_t *m, uint32_t v, int nbits) {
    uint32_t r = 0;
    for (int b = nbits - 1; b >= 0; b--)
        r = r * 2 + (uint32_t)cm_ac_code(&m->ac, (int)((v >> b) & 1), 32768);
    return r;
}

/* A byte with no known structure, given the bytes before it. */
static uint8_t code_byte(model_t *m, uint8_t v, uint32_t before, int pos, int id) {
    uint32_t c[NGEN] = {
        0, before & 0xFF, (before & 0xFFFF) | 1u << 24, (before & 0xFFFFFF) | 2u << 24,
        before ^ 0x5bd1e995u, (uint32_t)cap(pos, 255) | 3u << 24,
        (uint32_t)(pos & 3) | (before >> 24) << 8 | 4u << 24,
    };
    return (uint8_t)code_val(m, v, 8, id, c);
}

/* ---------------- magnitudes ---------------- */

typedef struct {
    cm_slot_t *base[NCOEF];
    uint32_t   h[NCOEF];
    int        sel[NSETS];
    int        apmc[2];
    int        max;
    int        msym;           /* magnitude the match model expects, or -1 */
    int        mconf;
} mctx_t;

/* One binary decision. `node` is 0..15 within the line of slots that belongs to
 * this coefficient, so a decision costs no further cache misses. */
CM_INLINE int mag_bit(model_t *m, mctx_t *c, int bit, int node, int expect) {
    int32_t x[NIN];
    cm_slot_t *s[NCOEF];
    for (int k = 0; k < NCOEF; k++) {
        s[k] = c->base[k] + node;
        x[k] = cm_slot_st(*s[k]);
        /* a slot seen n times gets a say in proportion to what it has seen */
        x[k] = x[k] * m->trust[*s[k] & 255] / 4096;
    }
    x[NCOEF] = 256;
    x[NCOEF + 1] = expect < 0 ? 0 : expect ? c->mconf : -c->mconf;

    int32_t o[NSETS], *w[NSETS];
    int nn = node < 15 ? node : 15;
    for (int j = 0; j < NSETS; j++) {
        w[j] = m->w[j][c->sel[j] * 16 + nn];
        o[j] = cm_dot(x, w[j], NIN);
    }
    int32_t *wf = m->wf[c->sel[1] * 16 + nn];
    int st = cm_dot(o, wf, NSETS);
    int p = cm_squash(st);

    cm_apm_t a0, a1;
    int q0 = cm_apm_p(&a0, m->apm[0], st, c->apmc[0] * 16 + nn);
    int q1 = cm_apm_p(&a1, m->apm[1], st, c->apmc[1] * 16 + nn);
    int pf = (2 * p + q0 + q1 + 2) >> 2;
    if (pf < 1) pf = 1;
    if (pf > 65535) pf = 65535;

    bit = cm_ac_code(&m->ac, bit, (uint32_t)pf);
    STAT(m, pf, bit);

    int t = bit ? 65535 : 0;
    for (int j = 0; j < NSETS; j++) cm_train(w[j], x, NIN, (t - cm_squash(o[j])) >> 5);
    cm_train(wf, o, NSETS, (t - p) >> 7);
    cm_apm_update(&a0, bit, 6);
    cm_apm_update(&a1, bit, 6);
    for (int k = 0; k < NCOEF; k++) cm_slot_update(s[k], bit, 250);
    return bit;
}

/* Magnitudes go out as "more than 0?", "more than 1?", "more than 2?", then an
 * exponential bucket and the bits inside it. */
CM_INLINE int code_mag(model_t *m, mctx_t *c, int v) {
    int e = c->msym, node = 0;
    for (; node < 3; node++) {
        if (c->max <= node) return node;
        if (!mag_bit(m, c, v > node, node, e < node ? -1 : e > node)) return node;
    }
    int r = v - 3, k = 0;                /* bucket k covers [2^k - 1, 2^(k+1) - 2] */
    int er = e - 3;
    while (3 + (2 << k) - 1 <= c->max) {
        int past = (2 << k) - 2;
        int n = node < 7 ? node : 7;
        if (!mag_bit(m, c, r > past, n, er < (1 << k) - 1 ? -1 : er > past)) break;
        k++; node++;
    }
    /* bits inside the bucket: past the first two they are close to noise */
    int out = 0, lo = (1 << k) - 1, inb = er >= lo && er < 2 * lo + 1;
    for (int b = k - 1; b >= 0; b--) {
        int bit = ((r - lo) >> b) & 1, eb = inb ? ((er - lo) >> b) & 1 : -1, d = k - 1 - b;
        if (d < 2) {
            int n = d == 0 ? 8 + (k > 4 ? 3 : k - 1) : 12 + (k > 3 ? 2 : k - 2) + (out & 1);
            bit = mag_bit(m, c, bit, n > 15 ? 15 : n, eb);
            if (inb && bit != eb) inb = 0;
        } else {
            bit = cm_ac_code(&m->ac, bit, 32768);
            STAT(m, 32768, bit);
        }
        out = out * 2 + bit;
    }
    return 3 + lo + out;
}

/* ---------------- signs ---------------- */

CM_INLINE int code_sign(model_t *m, int bit, const uint32_t ctx[NSIGN],
                        int sel0, int sel1, int expect, int conf, int odds) {
    int32_t x[NSIGN + 2];
    cm_slot_t *s[NSIGN];
    for (int k = 0; k < NSIGN; k++) {
        uint32_t h = cm_hash(ctx[k], (uint32_t)k + 77);
        s[k] = &m->sign[((size_t)k << SIGN_BITS) + (h >> (32 - SIGN_BITS))];
        x[k] = cm_slot_st(*s[k]);
    }
    x[NSIGN] = expect < 0 ? 0 : expect ? conf : -conf;
    x[NSIGN + 1] = odds;
    int32_t *w0 = m->ws[0][sel0], *w1 = m->ws[1][sel1];
    int s0 = cm_dot(x, w0, NSIGN + 2), s1 = cm_dot(x, w1, NSIGN + 2);
    int p = cm_squash((s0 + s1) / 2);
    bit = cm_ac_code(&m->ac, bit, (uint32_t)p);
    STAT(m, p, bit);
    int t = bit ? 65535 : 0;
    cm_train(w0, x, NSIGN + 2, (t - cm_squash(s0)) >> 9);
    cm_train(w1, x, NSIGN + 2, (t - cm_squash(s1)) >> 9);
    for (int k = 0; k < NSIGN; k++) cm_slot_update(s[k], bit, 250);
    return bit;
}

/* ---------------- repeats ---------------- */

static int match_next(model_t *m, int c, int *conf) {
    uint32_t mask = (1u << MBUF_BITS) - 1;
    uint32_t h = (uint32_t)((m->mwin[c] * 0x9E3779B97F4A7C15ull) >> (64 - MTAB_BITS));
    if (!m->mrun[c]) {
        m->mref[c] = m->mtab[c][h];
        /* count how far back the candidate really agrees */
        if (m->mref[c]) {
            uint32_t r = m->mref[c], p = m->mptr[c], n = 0;
            if (p - r < mask - 64)
                while (n < 32 && n < r && m->mbuf[c][(r - 1 - n) & mask] == m->mbuf[c][(p - 1 - n) & mask]) n++;
            m->mrun[c] = n >= 8 ? n : 0;
        }
    }
    m->mtab[c][h] = m->mptr[c];
    if (!m->mrun[c]) { *conf = 0; return -1; }
    int r = (int)(m->mrun[c] > 400 ? 400 : m->mrun[c]);
    *conf = r < 16 ? r : r < 32 ? 16 + (r - 16) / 4 : r < 400 ? 20 + (r - 32) / 32 : 32;
    return m->mbuf[c][m->mref[c] & mask];
}

static void match_add(model_t *m, int c, int sym) {
    uint32_t mask = (1u << MBUF_BITS) - 1;
    if (m->mrun[c]) {
        if (m->mbuf[c][m->mref[c] & mask] == sym) { m->mref[c]++; m->mrun[c]++; }
        else m->mrun[c] = 0;
    }
    m->mwin[c] = (m->mwin[c] << 8) | (uint64_t)sym;
    m->mbuf[c][m->mptr[c]++ & mask] = (uint8_t)sym;
}

/* ---------------- repeats of the sound ---------------- */

/* Amplitude in eighths of an octave, 0 for silence, plus the sign on top. */
CM_INLINE uint8_t rec_level(int32_t v) {
    uint32_t a = (uint32_t)(v < 0 ? -v : v);
    if (a < 1 << 13) return 0;
    int l = 31 - __builtin_clz(a), q = (l - 13) * 8 + (int)((a >> (l - 3)) & 7) + 1;
    return (uint8_t)((q > 127 ? 127 : q) | (v < 0 ? 128 : 0));
}
CM_INLINE uint32_t rec_amp(int q) {
    if (!q) return 0;
    q--;
    return ((uint32_t)(2 * (8 + (q & 7)) + 1) << (q >> 3)) << 9;
}

/* The earlier granule whose lead-up sounds most like ours, or -1. */
static int rec_find(const model_t *m, int far, int ch, int cls, int *dist) {
    int n = m->rn[ch], best = -1, bd = 1 << 30;
    const uint16_t *d = m->rdis[far][ch], *d0 = m->rdis[far][0];
    int both = ch && m->rn[0] > n;       /* the left one is a granule ahead */
    for (int i = 1; i < n; i++) {
        int v = both ? (d[i - 1] + 2 * d0[i]) / 3 : d[i - 1];
        if (m->rcls[ch][i] != cls) v += 200;
        if (v <= bd) { bd = v; best = i; }
    }
    *dist = best < 0 ? 0 : bd;
    return best;
}

CM_HOT
static void rec_add(model_t *m, int ch, int cls, const int32_t *x) {
    static const uint16_t edge[NSIG + 1] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 19, 22, 26, 30,
        35, 41, 48, 56, 65, 76, 88, 102, 119, 138, 161, 187, 217, 252, 310, 400};
    int n = m->rn[ch];
    if (n >= m->rcap) return;
    uint8_t *lev = m->rlev[ch] + (size_t)n * 576, *sg = m->rsig[ch] + (size_t)n * NSIG;
    for (int j = 0; j < 576; j++) lev[j] = rec_level(x[j]);
    for (int b = 0; b < NSIG; b++) {
        int64_t e = 0;
        for (int j = edge[b]; j < edge[b + 1]; j++) e += x[j] < 0 ? -(int64_t)x[j] : x[j];
        e /= edge[b + 1] - edge[b];
        sg[b] = rec_level(e > INT32_MAX ? INT32_MAX : (int32_t)e);
    }
    uint16_t *d = m->rdis[0][ch], *f = m->rdis[1][ch];
    for (int i = n - 1; i >= 0; i--) {
        const uint8_t *o = m->rsig[ch] + (size_t)i * NSIG;
        int t = 0;
        for (int b = 0; b < NSIG; b++) t += o[b] > sg[b] ? o[b] - sg[b] : sg[b] - o[b];
        d[i] = (uint16_t)(t + (i ? d[i - 1] / 2 : 1000));
        f[i] = (uint16_t)(t + (i ? f[i - 1] * 7 / 8 : 6000));
    }
    d[n] = f[n] = 60000;
    m->rcls[ch][n] = (uint8_t)cls;
    m->rn[ch] = n + 1;
}

/* ---------------- one granule of one channel ---------------- */

/* The step size of every line, and where each bitstream position sits on the
 * frequency axis. Short blocks store three windows one after another; folding
 * them together puts equal frequencies next to each other, and roughly where a
 * long block would have them. */
static void line_layout(const mp3_hdr_t *h, const mp3_gr_t *g, const uint8_t *esf,
                        int32_t *step, int16_t *line, uint8_t *band) {
    static const uint8_t pre[22] = {0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,3,2,0};
    const uint8_t *bw = mp3_bands(h, g);
    int shift = g->sf_scale ? 2 : 1, at = 0;
    int nlong = g->block_type != 2 ? 22 : !g->mixed ? 0 : h->mpeg1 ? 8 : 6;
    for (int b = 0; bw[b]; b++) {
        int w = bw[b];
        if (b < nlong) {
            int sf = b < g->nsf ? esf[b] : 0;
            int st = g->gain - ((sf + (g->preflag ? pre[b < 22 ? b : 21] : 0)) << shift);
            for (int i = 0; i < w; i++, at++) {
                step[at] = st; line[at] = (int16_t)at; band[at] = (uint8_t)b;
            }
        } else {
            int win = (b - nlong) % 3, base = at - win * w;
            int sf = b < g->nsf ? esf[b] : 0;
            int st = g->gain - 8 * g->sbg[win] - (sf << shift);
            int bb = g->mixed ? 8 + (b - nlong) / 3 : (b - nlong) / 3 * 22 / 13;
            for (int i = 0; i < w; i++, at++) {
                int l = base + 3 * i + win;
                step[l] = st; line[at] = (int16_t)l; band[l] = (uint8_t)(bb > 21 ? 21 : bb);
            }
        }
    }
}

/* Finer steps for the learned estimate, which deserves them. */
CM_INLINE int qfine(int v) {
    if (v < 8) return v;
    int l = 31 - __builtin_clz((unsigned)v);
    int r = 8 + (l - 3) * 8 + ((v >> (l - 3)) & 7);
    return r > 95 ? 95 : r;
}

/* The stream switched between left/right and mid/side. Turn the history with it,
 * or the first granules afterwards are predicted from the wrong signal. */
static void toggle_ms(model_t *m) {
    mp3p_toggle_ms(&m->snd);
    for (int k = 0; k < 3; k++) {
        int a = (m->hpos[0] + k) % 3, b = (m->hpos[1] + k) % 3;
        mp3p_rotate(m->dq[0][a], m->dq[1][b], 576);
        for (int c = 0; c < 2; c++) {
            spec_t *h = &m->hist[c][c ? b : a];
            const int32_t *y = m->dq[c][c ? b : a];
            for (int j = 0; j < 576; j++) {
                int v = mp3p_requant((uint32_t)(y[j] < 0 ? -y[j] : y[j]), h->g[PAD + j]);
                h->m[PAD + j] = v < ZERO_Q4 ? ZERO_Q4 : v;
                h->s[PAD + j] = (int8_t)(v < 4 ? 0 : y[j] < 0 ? -1 : 1);
            }
        }
    }
    for (int c = 0; c < 2; c++) {
        const spec_t *h0 = &m->hist[c][m->hpos[c]];
        const spec_t *h1 = &m->hist[c][(m->hpos[c] + 1) % 3], *h2 = &m->hist[c][(m->hpos[c] + 2) % 3];
        for (int j = PAD; j < PAD + 576; j++) {
            int g = h0->g[j];
            m->avg[c][j] = (2 * h0->m[j] + rescale(m, h1->m[j], h1->g[j], g) +
                            rescale(m, h2->m[j], h2->g[j], g) + 2) >> 2;
            m->avgg[c][j] = g;
        }
    }
}

CM_INLINE int64_t clamp27(int64_t v) {
    return v > 1 << 27 ? 1 << 27 : v < -(1 << 27) ? -(1 << 27) : v;
}

CM_HOT
static void code_granule(model_t *m, const mp3_hdr_t *h, mp3_gr_t *g, int ch) {
    int32_t step[576];
    int16_t line[576];
    uint8_t band[576];
    line_layout(h, g, m->esf[ch], step, line, band);

    spec_t *prev = &m->hist[ch][m->hpos[ch]];
    spec_t *prev2 = &m->hist[ch][(m->hpos[ch] + 1) % 3];
    spec_t *cur = &m->hist[ch][(m->hpos[ch] + 2) % 3];
    int oc = h->nch == 2 ? 1 - ch : ch;
    spec_t *oth = &m->hist[oc][m->hpos[oc]];

    int32_t A_[LINES], B_[LINES], C_[LINES], R_[LINES];
    int32_t *A = A_ + PAD, *B = B_ + PAD, *C = C_ + PAD, *R = R_ + PAD;
    memset(A_, 0, sizeof A_); memset(B_, 0, sizeof B_);
    memset(C_, 0, sizeof C_); memset(R_, 0, sizeof R_);
    for (int j = 0; j < 576; j++) {
        A[j] = rescale(m, prev->m[PAD + j], prev->g[PAD + j], step[j]);
        B[j] = rescale(m, prev2->m[PAD + j], prev2->g[PAD + j], step[j]);
        C[j] = rescale(m, oth->m[PAD + j], oth->g[PAD + j], step[j]);
        R[j] = rescale(m, m->avg[ch][PAD + j], m->avgg[ch][PAD + j], step[j]);
    }

    /* and what followed the last time it sounded like this */
    int32_t Q_[2][LINES], *Q = Q_[0] + PAD, *F = Q_[1] + PAD;
    const uint8_t *rl[2];
    int rcls = g->block_type | h->ms << 2, rq[2], ragree[2] = {0, 0};
    memset(Q_, 0, sizeof Q_);
    for (int f = 0; f < 2; f++) {
        int dist, at = rec_find(m, f, ch, rcls, &dist);
        rl[f] = at < 0 ? NULL : m->rlev[ch] + (size_t)at * 576;
        rq[f] = at < 0 ? 31 : cap(qlog(dist) / 2, 31);
        if (rl[f]) for (int j = 0; j < 576; j++) Q_[f][PAD + j] = mp3p_requant(rec_amp(rl[f][j] & 127), step[j]);
    }

    /* what the sound so far says this granule should be */
    int32_t P[576], dqx[576];
    mp3p_predict(&m->snd, ch, g->block_type, g->end, P);
    if (ch) {
        for (int j = 0; j < 576; j++) {
            int64_t xx = m->sxx[band[j]];
            int64_t beta = xx ? m->sxy[band[j]] * 4096 / xx : 0;
            if (beta > 16384) beta = 16384;
            if (beta < -16384) beta = -16384;
            int64_t v = P[j] + beta * m->e0[PAD + j] / 4096;
            P[j] = v > (1 << 29) ? 1 << 29 : v < -(1 << 29) ? -(1 << 29) : (int32_t)v;
        }
    }
    int32_t *pe = m->perr[ch] + PAD;
    int32_t serr = 256, sexp = 256;              /* running accuracy above here */

    int32_t X_[LINES], raw_[LINES];
    int32_t *X = X_ + PAD, *raw = raw_ + PAD;      /* scaled Q4; plain values */
    memset(X_, 0, sizeof X_); memset(raw_, 0, sizeof raw_);
    memset(cur->s, 0, sizeof cur->s);
    int8_t *S = cur->s + PAD;
    const int8_t *Sp = prev->s + PAD, *Sq = prev2->s + PAD, *So = oth->s + PAD;

    /* limits per line, from the table each region uses */
    int bv = 2 * g->big_values, r1, r2, end = g->end;
    int16_t lim[576], pos_of[576];
    mp3_regions(mp3_bands(h, g), g, &r1, &r2);
    uint8_t tab[576];
    for (int i = 0; i < 576; i++) {
        int l = line[i], t = i < bv ? g->tsel[i < r1 ? 0 : i < r2 ? 1 : 2] : 32 + g->c1tab;
        tab[l] = (uint8_t)t;
        lim[l] = (int16_t)(i >= end ? 0 : t >= 32 ? 1 : mp3_table_max(t));
        pos_of[l] = (int16_t)i;
    }

    memset(dqx, 0, sizeof dqx);
    int top = 575;
    while (top >= 0 && lim[top] == 0) top--;
    int mode = ch + (h->nch == 1 ? 2 : h->ms ? 3 : 0);          /* 0..4 */
    int shortb = g->block_type == 2;
    int i_region = -1, rmax = 0, r1x = r1 < bv ? r1 : bv, r2x = r2 < bv ? r2 : bv;
    int agree = 0, lastg = top >= 0 ? step[top] : 0;

    for (int j = top; j >= 0; j--) {
        if (lim[j] == 0) { X[j] = ZERO_Q4; continue; }
        if (step[j] != lastg) {
            for (int t = 1; t <= 8; t++) X[j + t] = rescale(m, X[j + t], lastg, step[j]);
            lastg = step[j];
        }
        int n1 = X[j + 1], n2 = X[j + 2];
        int near = (2 * n1 + n2 + X[j + 3] + 2) >> 2;
        int wide = (n1 + n2 + X[j + 3] + X[j + 4] + X[j + 5] + X[j + 6] + X[j + 7] + X[j + 8] + 4) >> 3;
        int pa = (A[j - 1] + 2 * A[j] + A[j + 1] + 2) >> 2;
        int pb = (B[j - 1] + 2 * B[j] + B[j + 1] + 2) >> 2;
        int po = (C[j - 1] + 2 * C[j] + C[j + 1] + 2) >> 2;
        int pr = (R[j - 1] + 2 * R[j] + R[j + 1] + 2) >> 2;
        int wa = (A[j - 3] + A[j - 2] + A[j - 1] + A[j] + A[j + 1] + A[j + 2] + A[j + 3] + 3) / 7;
        int all = (2 * near + wide + 2 * pr + pa + wa + 4) / 7;
        int all2 = ch ? (3 * all + pb + 2 * po + 3) / 6 : (4 * all + pb + po + 3) / 6;

        int t = tab[j], b = band[j], bl = shortb;
        int qa = qlog(all), qa2 = qlog(all2), qn = qlog(near), qw = qlog(wide);
        int qp = qlog(pa), qr = qlog(pr), qo = qlog(po);
        int u1 = cap(raw[j + 1], 15), u2 = cap(raw[j + 2], 15), u3 = cap(raw[j + 3], 7);

        /* how well the other channel, and the previous granule, have been
         * predicting this one just above here */
        int eo = 0, ea = 0, bo = 0, eq = 0, ef = 0;
        for (int z = 1; z <= 4; z++) {
            int d1 = X[j + z] - C[j + z], d2 = X[j + z] - A[j + z];
            int d3 = X[j + z] - Q[j + z], d4 = X[j + z] - F[j + z];
            eq += d3 < 0 ? -d3 : d3; ef += d4 < 0 ? -d4 : d4;
            eo += d1 < 0 ? -d1 : d1; ea += d2 < 0 ? -d2 : d2; bo += d1;
        }
        int qeo = qlog(eo >> 1), qea = qlog(ea >> 1), qeq = qlog(eq >> 1), qef = qlog(ef >> 1);
        if (i_region != (j < r1x ? 0 : j < r2x ? 1 : j < bv ? 2 : 3)) {
            i_region = j < r1x ? 0 : j < r2x ? 1 : j < bv ? 2 : 3; rmax = 0;
        }
        int rleft = i_region == 0 ? j : i_region == 1 ? j - r1x : i_region == 2 ? j - r2x : j - bv;

        int32_t ft[NLMS] = {
            X[j + 1], X[j + 2], X[j + 3], X[j + 4], X[j + 5] + X[j + 6], A[j], A[j - 1], A[j + 1], A[j - 2] + A[j + 2],
            B[j], B[j - 1] + B[j + 1], R[j], R[j - 1], R[j + 1], R[j - 2] + R[j + 2], C[j], C[j - 1], C[j + 1], C[j - 2] + C[j + 2], 16,
            Q[j], Q[j - 1] + Q[j + 1], Q[j - 2] + Q[j + 2],
            F[j], F[j - 1] + F[j + 1] };
        int32_t *lw = m->lms[ch + 2 * shortb][b];
        int64_t acc = 0, pw = 256;
        for (int k = 0; k < NLMS; k++) {
            if (ft[k] > 4095) ft[k] = 4095;
            acc += (int64_t)ft[k] * lw[k];
            pw += ft[k] * ft[k];
        }
        int est = (int)(acc >> 16);
        if (est < 0) est = 0;
        if (est > 8191) est = 8191;
        int ql = qfine(est), qe = qlog(est);

        uint32_t pabs = (uint32_t)(P[j] < 0 ? -P[j] : P[j]);
        int32_t perr = (int32_t)(((int64_t)pe[j - 1] + 2 * (int64_t)pe[j] + pe[j + 1]) >> 2) + 1;
        int mp = mp3p_requant(pabs, step[j]), me = mp3p_requant((uint32_t)perr, step[j]);
        int64_t miss = (int64_t)serr * 64 / (sexp + 1);
        int trust = qlog(miss > 65535 ? 65535 : (int)miss);   /* below 64: better than usual */
        int qmp = qfine(mp), qme = qlog(me);

        mctx_t c;
        uint32_t cc[NCOEF], md = (uint32_t)mode;
#define K(a, b2, c2, d2) ((uint32_t)(a) | (uint32_t)(b2) << 8 | (uint32_t)(c2) << 16 | (uint32_t)(d2) << 24)
        cc[0]  = K(qp, qo, md, bl);
        cc[1]  = K(qa2, t, md, bl);
        cc[2]  = K(j & 255, j >> 8, ch, bl);
        cc[3]  = K(u1, u2, qlog(A[j]), u3);
        cc[4]  = K(qlog(A[j]), qlog(A[j - 1]), qlog(A[j + 1]), md);
        cc[5]  = K(qlog(C[j]), qlog(C[j - 1]), qlog(C[j + 1]), md);
        cc[6]  = K(t, qw, md, bl);
        cc[7]  = K(b, g->gain, ch, 0);
        cc[8]  = K(qlog(R[j]), qw, md, 0);
        cc[9]  = K(qlog(A[j]), qlog(B[j]), qo, 0);
        cc[10] = K(t, u1, u2, u3);
        cc[11] = K(b, qw, qr, 0);
        cc[12] = K(qa2, cap((t < 32 ? bv : end) - pos_of[j], 15), t, 0);
        cc[13] = K(qlog(R[j]), qlog(C[j]), qn, 0);
        cc[14] = K(j & 255, j >> 8, qa / 3, ch);
        int mconf = 0;
        int ms = match_next(m, ch, &mconf);
        cc[15] = K(ms < 0 ? 0 : cap(ms >> 1, 60) + 1, mconf, t, 0);
        cc[16] = K(t, cap(rmax, 15), qlog(rleft * 4), qa2 / 2);
        cc[17] = K(qeo, qea, qlog(C[j]), qlog(A[j]));
        cc[18] = K(ql, t, md, bl);
        cc[19] = K(ql, b, md, bl);
        cc[20] = K(qmp, qme, trust / 2, bl);
        cc[21] = K(qmp, qme, qe, 0);
        cc[22] = K(qmp, ql, md, bl);
        cc[23] = K(qlog(mp), qme, t, u1);
        int qq = qlog(Q[j]), qf = qlog(F[j]);
        cc[24] = K(qq, rq[0], qeq, bl);
        cc[25] = K(qq, qlog(Q[j - 1]), qlog(Q[j + 1]), qe / 2);
        cc[26] = K(qfine(Q[j]), ql / 2, qeq / 2, rq[0] / 2);
        cc[27] = K(qf, rq[1], qef, qe / 2);
        cc[28] = K(qf, qq, ql / 2, cap(qeq - qef + 8, 16));
        for (int k = 0; k < NCOEF; k++) {
            uint32_t hh = cm_hash(cc[k], (uint32_t)k * 31 + 5) >> (32 - m->cbits);
            c.base[k] = &m->coef[((size_t)k << m->cbits) + (hh & ~15u)];
        }
        c.msym = ms < 0 ? -1 : ms >> 1;
        if (c.msym > 120) c.msym = -1;
        c.mconf = mconf * 48;
        c.max = lim[j];
        c.sel[0] = cap(qeq / 5, 7) + 8 * cap(qef / 5, 7);
        c.sel[1] = cap(ql * 2 / 3, 63);
        c.sel[2] = b + 22 * bl;
        c.sel[3] = t;
        c.sel[4] = cap(u1, 3) + 4 * cap(u2, 3) + 16 * ch;
        c.sel[5] = mconf;
        c.apmc[0] = cap(ql * 2 / 3, 63);
        c.apmc[1] = cap(qn, 31) + 32 * (qp > qn);

        CAT(m, t >= 32 ? 1 : 0);
        int v = code_mag(m, &c, g->mag[pos_of[j]]);
        g->mag[pos_of[j]] = (uint16_t)v;
        raw[j] = v;
        if (v > rmax) rmax = v;
        X[j] = v ? (v > 4000 ? 64000 : v * 16) : ZERO_Q4;

        {
            int tg = v ? v * 16 : 5, er = tg - (int)(acc >> 16);
            if (er > 1024) er = 1024;
            if (er < -1024) er = -1024;
            int64_t g1 = ((int64_t)er * 65536) / pw;
            for (int k = 0; k < NLMS; k++) {
                int32_t nw = lw[k] + (int32_t)((g1 * ft[k]) >> 6);
                lw[k] = nw > 1 << 24 ? 1 << 24 : nw < -(1 << 24) ? -(1 << 24) : nw;
            }
        }

        int sg = 0;
        if (v) {
            CAT(m, 2); NNZ(m);
            int so = So[j] + 1, sp = Sp[j] + 1, sq = Sq[j] + 1;
            int s1 = S[j + 1] + 1, s2 = S[j + 2] + 1;
            int vq = cap(v, 3), oq = cap(qlog(C[j]), 31);
            /* log-odds of the predicted sign under a normal error */
            int32_t xa = mp3p_dequant(v, step[j]);
            int64_t r1 = ((int64_t)xa << 8) / perr, r2 = ((int64_t)P[j] * 256) / perr;
            if (r1 > 65535) r1 = 65535;
            int64_t odds = r1 * r2 * 5 / 1024;
            int lo = odds > 2047 ? 2047 : odds < -2047 ? -2047 : (int)odds;
            int ps = P[j] ? (P[j] < 0 ? 2 : 1) : 0, al = lo < 0 ? -lo : lo;
            int qlo = al < 4 ? al >> 1 : cap(qlog(al), 40);
            int rs[2];
            for (int f = 0; f < 2; f++) rs[f] = rl[f] && rl[f][j] & 127 ? 1 + (rl[f][j] >> 7) : 0;
            uint32_t sc[NSIGN] = {
                K(ps, qlo, md, 1),
                K(ps, qlo, trust, 2),
                K(ps, qlo / 2, so, md),
                K(so, md, cap(agree + 8, 16), 0),
                K(so, md, vq, oq),
                K(sp, sq, md, 0),
                K(s1, s2, md, 1),
                K(sp, sq, b, md),
                K(so, s1, So[j + 1] + 1, md),
                K(so, qeo, qlog(C[j]), vq),
                K(s1, sp, Sp[j + 1] + 1, md),
                K(so, qeo, cap(agree + 8, 16), md),
                K(s1, s2, sp, S[j + 3] + 1),
                K(rs[0], rq[0], cap(ragree[0] + 8, 16), 0),
                K(rs[0], qeq, cap(ragree[0] + 8, 16), vq),
                K(rs[1], qef, cap(ragree[1] + 8, 16), rs[0]),
            };
            int es = -1;
            if (ms > 0 && (ms >> 1) == cap(v, 127)) es = ms & 1;
            int neg = code_sign(m, g->neg[pos_of[j]], sc, cap(agree + 8, 16) + 17 * mode,
                                cap(qlo, 31) + 32 * cap(trust / 6, 5), es, mconf * 48, -lo);
            g->neg[pos_of[j]] = (uint8_t)neg;
            sg = neg ? -1 : 1;
            for (int f = 0; f < 2; f++)
                if (rs[f]) ragree[f] = ragree[f] * 7 / 8 + ((rs[f] == 2) == neg ? 2 : -2);
            if (So[j]) agree = (agree * 7) / 8 + (So[j] == sg ? 2 : -2);
        }
        S[j] = (int8_t)sg;
        {
            int32_t xv = v ? mp3p_dequant(v, step[j]) * sg : 0, d = xv - P[j];
            int32_t ad = d < 0 ? -d : d;
            dqx[j] = xv;
            /* a zero says little about the size of the miss */
            serr += (ad >> 4) - (serr >> 3); sexp += (perr >> 4) - (sexp >> 3);
            pe[j] += (ad - pe[j]) / 4;
        }
        match_add(m, ch, cap(v, 127) * 2 + (sg < 0));
    }
#undef K

    memset(cur->m, 0, sizeof cur->m);
    for (int j = 0; j < 576; j++) {
        int v = raw[j] ? (raw[j] > 4000 ? 64000 : raw[j] * 16) : ZERO_Q4;
        cur->m[PAD + j] = v;
        cur->g[PAD + j] = step[j];
        m->dq[ch][(m->hpos[ch] + 2) % 3][j] = dqx[j];
        m->avg[ch][PAD + j] = (R[j] * 3 + v + 2) >> 2;
        m->avgg[ch][PAD + j] = step[j];
    }
    m->hpos[ch] = (m->hpos[ch] + 2) % 3;
    rec_add(m, ch, rcls, dqx);

    if (h->nch == 2 && ch == 0)
        for (int j = 0; j < 576; j++) m->e0[PAD + j] = dqx[j] - P[j];
    if (ch) {
        /* learn the coupling from what the right channel did before coupling */
        int64_t xy[24] = {0}, xx[24] = {0};
        for (int j = 0; j < 576; j++) {
            int b = band[j];
            int64_t bt = m->sxx[b] ? m->sxy[b] * 4096 / m->sxx[b] : 0;
            if (bt > 16384) bt = 16384;
            if (bt < -16384) bt = -16384;
            int64_t e0 = clamp27(m->e0[PAD + j]);
            int64_t e1 = clamp27((int64_t)dqx[j] - P[j] + bt * m->e0[PAD + j] / 4096);
            xy[b] += (e0 * e1) / 65536; xx[b] += (e0 * e0) / 65536;
        }
        for (int b = 0; b < 24; b++) {
            m->sxy[b] += xy[b] - m->sxy[b] / 8; m->sxx[b] += xx[b] - m->sxx[b] / 8;
        }
    }
    mp3p_push(&m->snd, ch, g->block_type, g->mixed, dqx);
}

/* ---------------- side information of one granule ---------------- */

static void code_side(model_t *m, const mp3_hdr_t *h, mp3_frame_t *f, int gr, int ch) {
    mp3_gr_t *g = &f->g[gr][ch];
    const mp3_gr_t *p = gr ? &f->g[0][ch] : &m->last[h->ngr - 1][ch];
    const mp3_gr_t *q = gr ? &m->last[h->ngr - 1][ch] : &m->last[0][ch];
    const mp3_gr_t *o = ch ? &f->g[gr][0] : p;
    uint32_t cg = (uint32_t)(ch + 2 * gr + 4 * h->ms);
#define CTX(...) (const uint32_t[NGEN]){__VA_ARGS__}
#define H2(a, b) cm_hash((uint32_t)(a), (uint32_t)(b))
#define H3(a, b, c) cm_hash(H2(a, b), (uint32_t)(c))
#define H4(a, b, c, d) cm_hash(H2(a, b), H2(c, d))
    CAT(m, 3);
    /* window shape first: everything after depends on it */
    uint32_t win = (uint32_t)(g->win_switch | g->block_type << 1 | g->mixed << 3);
    uint32_t pw = (uint32_t)(p->win_switch | p->block_type << 1 | p->mixed << 3);
    uint32_t ow = (uint32_t)(o->win_switch | o->block_type << 1 | o->mixed << 3);
    uint32_t qw = (uint32_t)(q->win_switch | q->block_type << 1 | q->mixed << 3);
    win = code_val(m, win, 4, F_WIN, CTX(0, pw, H2(pw, ow), H3(pw, ow, cg), H2(pw, qw), cg, H3(pw, qw, ow)));
    g->win_switch = win & 1; g->block_type = (win >> 1) & 3; g->mixed = win >> 3;

    int dp = (int)p->gain - q->gain, dn = ch ? (int)o->gain - (gr ? f->g[0][0].gain : m->last[h->ngr - 1][0].gain) : 0;
    uint32_t d = (uint8_t)(g->gain - p->gain);
    d = code_val(m, d, 8, F_GAIN, CTX(cg, H2(dp, cg), H2(dn, cg), H3(dn, dp, win),
                                      H2((int)o->gain - p->gain, ch), H2(p->gain, ch), H2(win, pw)));
    g->gain = (uint8_t)(d + p->gain);

    g->sfc = (uint16_t)code_val(m, g->sfc, h->mpeg1 ? 4 : 9, F_SFC,
        CTX(cg, H2(p->sfc, ch), H2(o->sfc, cg), H3(p->sfc, q->sfc, ch), H3(p->sfc, o->sfc, ch),
            H2(win, p->sfc), H2(g->scfsi, p->sfc)));
    if (g->win_switch)
        for (int i = 0; i < 3; i++)
            g->sbg[i] = (uint8_t)code_val(m, g->sbg[i], 3, F_SBG,
                CTX(i, H2(i, p->sbg[i]), H2(i, o->sbg[i]), H3(i, i ? g->sbg[i - 1] : 8, win),
                    H2(win, i), ch, H2(i ? g->sbg[i - 1] : 8, i > 1 ? g->sbg[0] : 8)));

    /* counts, then the region split they are cut into. Where the spectrum should
     * run out at this step size, judging by the recent past: */
    int pe = 0, pb = 0;
    {
        const int32_t *a = m->avg[ch] + PAD, *ag = m->avgg[ch] + PAD;
        for (int j = 575; j > 0 && !pb; j--) {
            int v = rescale(m, (a[j] + a[j - 1] + 1) >> 1, ag[j], g->gain);
            if (!pe && v >= 8) pe = j;
            if (v >= 17) pb = j;
        }
        pb >>= 1;
    }
    int bvp = p->big_values >> 2, bvo = o->big_values >> 2;
    uint32_t dv = (uint32_t)(g->big_values - p->big_values) & 511;
    dv = code_val(m, dv, 9, F_BV, CTX(ch, H2(d, ch), H2(p->big_values - q->big_values, ch),
        H2(pb - p->big_values, ch), H3((pb - p->big_values) / 4, (bvo - bvp) / 2, ch), H2(pb, ch),
        H2((int)o->big_values - p->big_values, ch), H2(bvp, ch), H3(bvo - bvp, (int8_t)d / 2, ch), H2(win, pw)));
    g->big_values = (uint16_t)((dv + p->big_values) & 511);

    uint32_t dq = (uint32_t)(g->nquads - p->nquads) & 255;
    int endp = (p->end >> 4), de = 2 * p->big_values + 4 * p->nquads - 2 * g->big_values;
    dq = code_val(m, dq, 8, F_QUADS, CTX(ch, H2((pe - 2 * g->big_values) / 4 - p->nquads, ch), H3((pe - 2 * g->big_values) / 16 - p->nquads / 4, de / 16, ch), H2(de / 4, ch), H2((int)(int16_t)(dv << 7) >> 8, ch), H2(endp, g->big_values >> 3),
        H2(d, ch), H2(p->nquads, ch), H2((int)o->end - p->end, de / 8)));
    g->nquads = (uint8_t)(dq + p->nquads);
    g->end = (uint16_t)(2 * g->big_values + 4 * g->nquads);

    if (!g->win_switch) {
        g->r0 = (uint8_t)code_val(m, g->r0, 4, F_REG, CTX(ch, H2(p->r0, ch), H2(g->big_values, 0), H2(o->r0, ch),
            H2(p->r0, g->big_values >> 3), H2(p->r0, p->r1), H2(q->r0, p->r0)));
        g->r1 = (uint8_t)code_val(m, g->r1, 3, F_REG2, CTX(ch, H2(p->r1, ch), H2(g->big_values, g->r0), H2(o->r1, ch),
            H2(p->r1, g->r0), H3(p->r0, p->r1, g->r0), H2(g->r0, g->big_values >> 3)));
    } else g->r0 = g->r1 = 0;
    int nt = g->win_switch ? 2 : 3;
    if (nt == 2) g->tsel[2] = 0;
    for (int i = 0; i < nt; i++)
        g->tsel[i] = (uint8_t)code_val(m, g->tsel[i], 5, F_TSEL,
            CTX(H2(i, ch), H3(i, p->tsel[i], ch), H3(i, o->tsel[i], ch), H4(i, p->tsel[i], d, ch),
                H4(i, p->tsel[i], i ? g->tsel[i - 1] : 32, ch), H4(i, p->tsel[i], q->tsel[i], o->tsel[i]),
                H4(i, i ? g->tsel[i - 1] : 32, g->big_values >> 4, ch)));

    uint32_t fl = (uint32_t)(g->preflag << 2 | g->sf_scale << 1 | g->c1tab);
    uint32_t pf = (uint32_t)(p->preflag << 2 | p->sf_scale << 1 | p->c1tab);
    uint32_t of = (uint32_t)(o->preflag << 2 | o->sf_scale << 1 | o->c1tab);
    fl = code_val(m, fl, 3, F_FLAGS, CTX(cg, H2(pf, ch), H2(of, cg), H2(pf, g->sfc), H3(pf, g->nquads / 4, ch),
        H2(g->gain, ch), H3(pf, of, ch)));
    if (h->mpeg1) g->preflag = (uint8_t)(fl >> 2);
    else g->preflag = g->sfc >= 500;
    g->sf_scale = (fl >> 1) & 1; g->c1tab = fl & 1;

    /* scalefactors */
    CAT(m, 4);
    mp3_sf_layout(h, g, gr, ch);
    int reuse = h->mpeg1 && gr == 1 && g->block_type != 2 ? g->scfsi : 0;
    static const uint8_t part[4] = {6, 5, 5, 5};
    int bidx = 0, left = part[0];
    for (int i = 0; i < g->nsf; i++) {
        uint8_t *e = &m->esf[ch][i];
        int shared = 0;
        if (reuse) {
            while (left == 0 && bidx < 3) left = part[++bidx];
            left--;
            shared = (reuse >> (3 - bidx)) & 1;
        }
        if (!g->sf_bits[i]) {
            g->sf[i] = 0;
            if (!shared) *e = 0;
            continue;
        }
        int nb = g->sf_bits[i], w = g->block_type == 2 ? 3 : 1;
        int l1 = i >= w ? m->esf[ch][i - w] : 0, l2 = i >= 2 * w ? m->esf[ch][i - 2 * w] : 0;
        int was = *e, ot = m->esf[ch ^ 1][i];
        uint32_t id = (uint32_t)(nb | w << 3);
        /* bands tend to keep their step, so a change of global gain predicts the
         * opposite change here */
        int sh = g->sf_scale ? 4 : 2, sb = g->win_switch && g->block_type == 2 ? 8 * g->sbg[i % 3] : 0;
        int ex = cap((g->gain - sb - m->bstep[ch][i] + sh / 2 + 64 * sh) / sh - 64, 15);
        int lx = i >= w ? cap(l1 - m->exl + 8, 16) : 17;
        m->exl = ex;
        g->sf[i] = (uint8_t)code_val(m, g->sf[i], nb, F_SF, CTX(H4(ex, id, ch, lx), H4(ex, l1, id, 1), H4(ex, i, id, was),
            H2(i, id), H3(was, id, ch), H3(l1, was, id),
            H3(l1, l2, id), H4(i, was, id, ch), H4(ot, l1, id, ch), H4(was, i + 1 < 40 ? m->esf[ch][i + 1] : 0, l1, id)));
        *e = g->sf[i];
    }
    for (int i = 0; i < 40; i++)
        m->bstep[ch][i] = (int16_t)(g->gain - (g->win_switch && g->block_type == 2 ? 8 * g->sbg[i % 3] : 0) -
                                    (m->esf[ch][i] << (g->sf_scale ? 2 : 1)));
#undef CTX
#undef H2
#undef H3
#undef H4
}

/* ---------------- loose bits ---------------- */

/* Leftover bits: the padding an encoder leaves inside a granule, and whatever
 * sits between the end of one frame's data and the start of the next. */
typedef struct { uint32_t before; int run; } loose_t;

static void code_loose(model_t *m, loose_t *l, size_t nbits, int id,
                       mp3_br_t *r, mp3_bw_t *w) {
    int pos = 0;
    if (nbits > 16) {                     /* long padding is nearly always zeros */
        int zero = 1;
        if (r) {
            size_t keep = r->pos;
            for (size_t i = 0; i < nbits && zero; i += 8)
                if (mp3_get(r, nbits - i < 8 ? (int)(nbits - i) : 8)) zero = 0;
            r->pos = keep;
        }
        uint32_t c[NGEN] = {0, (uint32_t)l->run, 1, 2, 3, 4, 5};
        zero = (int)code_val(m, (uint32_t)zero, 1, F_ZERO, c);
        l->run = (l->run << 1 | zero) & 15;
        if (zero) {
            if (r) r->pos += nbits;
            else if (w->pos + nbits > w->cap) w->bad = 1;
            else w->pos += nbits;          /* the target is already zeroed */
            return;
        }
    }
    while (nbits > 0) {
        int off = (int)((r ? r->pos : w->pos) & 7);
        int nb = off ? 8 - off : 8;       /* realign, then whole bytes */
        if ((size_t)nb > nbits) nb = (int)nbits;
        uint32_t v = r ? mp3_get(r, nb) : 0;
        uint32_t b = l->before;
        uint32_t c[NGEN] = {
            (uint32_t)nb, (b & 0xFF) | (uint32_t)nb << 8, (b & 0xFFFF) | (uint32_t)nb << 24,
            (b & 0xFFFFFF) | (uint32_t)(nb + 8) << 24, b ^ 0x5bd1e995u,
            (uint32_t)cap(pos, 255) | 0x40000000u | (uint32_t)nb << 8,
            (b >> 24) | (b & 0xFF) << 8 | 0x50000000u,
        };
        v = code_val(m, v, nb, id, c);
        if (w) mp3_put(w, v, nb);
        l->before = l->before << 8 | v;
        nbits -= (size_t)nb; pos++;
    }
}

/* ---------------- block ---------------- */

typedef struct {
    size_t at;                            /* offset in the block */
    int    len;                           /* frame length, or bytes of other data */
    int    frame;
} item_t;

/* Finds the frames. Four header bytes are weak evidence, so a frame only counts
 * if another one of the same kind follows it, or it came directly after one. */
static size_t scan(const uint8_t *in, size_t n, item_t **out) {
    size_t cnt = 0, room = 1024, i = 0, loose = 0;
    item_t *it = malloc(room * sizeof *it);
    if (!it) return 0;
    int chained = 0;
    while (i < n) {
        mp3_hdr_t h, h2;
        int ok = i + 4 <= n && !mp3_parse_header(in + i, &h) && i + (size_t)h.frame_len <= n;
        if (ok) {
            size_t nx = i + (size_t)h.frame_len;
            if (nx + 4 <= n) {
                int next = !mp3_parse_header(in + nx, &h2) && h2.mpeg1 == h.mpeg1 &&
                           h2.sr_row == h.sr_row;
                ok = next || chained;
                if (!next) chained = 0; else chained = 1;
            } else ok = chained;
        }
        if (!ok) { i++; loose++; chained = 0; continue; }
        if (cnt + 2 > room) {
            item_t *t = realloc(it, (room *= 2) * sizeof *it);
            if (!t) { free(it); return 0; }
            it = t;
        }
        if (loose) it[cnt++] = (item_t){i - loose, (int)loose, 0};
        it[cnt++] = (item_t){i, h.frame_len, 1};
        loose = 0;
        i += (size_t)h.frame_len;
    }
    if (loose) {
        if (cnt + 1 > room) {
            item_t *t = realloc(it, (room + 1) * sizeof *it);
            if (!t) { free(it); return 0; }
            it = t;
        }
        it[cnt++] = (item_t){n - loose, (int)loose, 0};
    }
    *out = it;
    return cnt;
}

/* Takes a frame apart and proves that putting it back gives the same bits. A
 * frame that fails is carried as plain bytes, never dropped and never guessed. */
static int frame_usable(const uint8_t *side, const mp3_hdr_t *h, mp3_frame_t *f,
                        const uint8_t *M, size_t A, size_t Aend, size_t E) {
    uint8_t chk[32], tmp[520];
    if (mp3_read_side(side, h, f)) return 0;
    mp3_write_side(chk, h, f);
    if (memcmp(chk, side, (size_t)h->side_len)) return 0;
    if ((size_t)f->mdb > A || (A - (size_t)f->mdb) * 8 < E) return 0;
    mp3_br_t b = {M, (A - (size_t)f->mdb) * 8, Aend * 8, 0};
    for (int gr = 0; gr < h->ngr; gr++)
        for (int c = 0; c < h->nch; c++) {
            mp3_gr_t *g = &f->g[gr][c];
            size_t from = b.pos;
            if (mp3_read_main(&b, h, g, gr, c)) return 0;
            size_t used = b.pos - from;
            memset(tmp, 0, sizeof tmp);
            mp3_bw_t w = {tmp, 0, sizeof tmp * 8, 0};
            mp3_write_main(&w, h, g);
            if (w.bad || w.pos != used || w.pos + g->tail != g->part23) return 0;
            mp3_br_t x = {M, from, from + used, 0}, y = {tmp, 0, used, 0};
            for (size_t left = used; left; ) {
                int k = left > 24 ? 24 : (int)left;
                if (mp3_get(&x, k) != mp3_get(&y, k)) return 0;
                left -= (size_t)k;
            }
            b.pos = from + g->part23;
        }
    return 1;
}

/* Everything about one frame except the bytes of its main data area. The same
 * function runs in both directions. Returns -1 on a malformed stream. */
typedef struct {
    uint8_t h1[4], h2[4];                 /* the last two headers */
    uint32_t pads;
    int parsed, mdb, slack;
    loose_t gap, tail;
} seq_t;

static int code_frame(model_t *m, seq_t *q, const mp3_hdr_t *h, mp3_frame_t *f,
                      uint8_t *side, int usable, size_t A, size_t Aend,
                      mp3_br_t *r, mp3_bw_t *w) {
    uint32_t c0[NGEN] = {0, (uint32_t)q->parsed & 1, (uint32_t)q->parsed & 255, 1, 2, 3, 4};
    CAT(m, 5);
    usable = (int)code_val(m, (uint32_t)usable, 1, F_OK, c0);
    q->parsed = (q->parsed << 1 | usable) & 255;
    if (!usable) {
        uint32_t b = 0;
        for (int i = 0; i < h->side_len; i++) {
            side[i] = code_byte(m, side[i], b, i, F_SIDE);
            b = b << 8 | side[i];
        }
        return 0;
    }
    uint32_t c1[NGEN] = {0, (uint32_t)m->last[0][0].scfsi, 1, 2, 3, 4, 5};
    f->priv = (int)code_val(m, (uint32_t)f->priv, 5, F_PRIV, c1);
    for (int c = 0; c < h->nch && c < 2; c++) {
        uint32_t p = m->last[0][c].scfsi, o = c ? f->g[0][0].scfsi : 16u;
        uint32_t c2[NGEN] = {(uint32_t)c, p << 4 | (uint32_t)c, o << 8 | (uint32_t)c, p << 12 | o << 4,
                             (uint32_t)m->last[1][c].block_type | 0x10000u, 6, 7};
        int s = h->mpeg1 ? (int)code_val(m, f->g[0][c].scfsi, 4, F_SCFSI, c2) : 0;
        f->g[0][c].scfsi = f->g[1][c].scfsi = (uint8_t)s;
    }

    /* Where the data starts. Encoders pack frames back to back, so it nearly
     * always starts at the first whole byte after the previous frame's. */
    size_t E = r ? r->pos : w->pos;
    int most = h->mpeg1 ? 511 : 255;
    size_t tight = A - (E + 7) / 8;        /* E never exceeds A * 8 */
    int guess = tight > (size_t)most ? most : (int)tight;
    uint32_t c3[NGEN] = {0, (uint32_t)q->mdb & 1, (uint32_t)q->mdb & 255, 1, guess == most, 2, 3};
    int same = (int)code_val(m, f->mdb == guess, 1, F_MDB, c3);
    q->mdb = (q->mdb << 1 | same) & 255;
    if (same) f->mdb = guess;
    else {
        uint32_t c4[NGEN] = {0, (uint32_t)q->slack, (uint32_t)guess, (uint32_t)guess >> 5, 1, 2, 3};
        uint32_t s = code_val(m, (uint32_t)(guess - f->mdb) & 511, 9, F_MDB + 32, c4);
        q->slack = (int)s;
        f->mdb = guess - (int)s;
        if (f->mdb < 0) return -1;
    }
    size_t S = (A - (size_t)f->mdb) * 8;
    if (S < E || S > Aend * 8) return -1;
    code_loose(m, &q->gap, S - E, F_BYTE, r, w);

    if (h->nch == 2 && h->ms != m->ms) { toggle_ms(m); m->ms = h->ms; }
    for (int gr = 0; gr < h->ngr; gr++)
        for (int c = 0; c < h->nch; c++) {
            mp3_gr_t *g = &f->g[gr][c];
            code_side(m, h, f, gr, c);
            if (g->big_values > 288 || g->end > 576 || (g->win_switch && !g->block_type)) return -1;
            if (!g->win_switch && (g->block_type || g->mixed)) return -1;
            for (int i = 0; i < 3; i++)
                if (g->tsel[i] == 4 || g->tsel[i] == 14) {
                    int r1, r2, bv = 2 * g->big_values;
                    mp3_regions(mp3_bands(h, g), g, &r1, &r2);
                    if (i == 0 ? bv > 0 && r1 > 0 : i == 1 ? bv > r1 && r2 > r1 : bv > r2) return -1;
                }
            code_granule(m, h, g, c);
            int used = mp3_main_bits(h, g);
            CAT(m, 6);
            uint32_t pt = m->last[gr][c].tail;
            uint32_t c5[NGEN] = {0, pt != 0, pt, (uint32_t)(gr * 2 + c), (uint32_t)q->tail.run | 4096u, 1, 2};
            uint32_t t = code_val(m, g->tail != 0, 1, F_TAIL, c5);
            if (t) {
                uint32_t c6[NGEN] = {0, pt, (uint32_t)(4095 - used) | 4096u, (uint32_t)(used & 7) | 8192u,
                                     pt >> 4 | 16384u, (uint32_t)(gr * 2 + c) | 32768u, 1};
                t = code_val(m, g->tail, 12, F_TAIL + 32, c6);
            }
            g->tail = (uint16_t)t;
            if (used + (int)t > 4095) return -1;
            g->part23 = (uint16_t)(used + (int)t);
            if (r) r->pos += (size_t)used;
            else mp3_write_main(w, h, g);
            if (w && w->pos + t > Aend * 8) return -1;
            code_loose(m, &q->tail, t, F_TBYTE, r, w);
            if (m->ac.overflow) return -1;
        }
    memcpy(m->last, f->g, sizeof m->last);
    if (w) mp3_write_side(side, h, f);
    return 0;
}

/* Header bytes 1..3, and the CRC that follows them. */
static void code_header(model_t *m, seq_t *q, uint8_t *p) {
    CAT(m, 5);
    p[0] = 0xFF;
    for (int i = 1; i < 4; i++) {
        uint32_t a = q->h1[i], b = q->h2[i], id = (uint32_t)i << 28;
        uint32_t c[NGEN] = {id, id | a, id | a << 8 | b, id | a << 20 | (q->pads & 0xFF),
                            id ^ (q->pads & 0xFFFFFF) ^ a << 20, id | (uint32_t)p[i - 1] << 8 | a,
                            id | (uint32_t)(i == 3 ? p[2] : 0) << 8 | (uint32_t)m->last[0][1].block_type};
        p[i] = (uint8_t)code_val(m, p[i], 8, F_HDR, c);
    }
    q->pads = q->pads << 1 | ((p[2] >> 1) & 1);
    memcpy(q->h2, q->h1, 4); memcpy(q->h1, p, 4);
}

static void code_crc(model_t *m, uint8_t *p, const uint8_t *hdr, const uint8_t *side, int len) {
    uint16_t want = mp3_crc16(hdr, side, len);
    uint32_t c[NGEN] = {0, 1, 2, 3, 4, 5, 6};
    if (code_val(m, p[0] == want >> 8 && p[1] == (want & 255), 1, F_CRC, c)) {
        p[0] = (uint8_t)(want >> 8); p[1] = (uint8_t)want;
    } else {
        p[0] = (uint8_t)code_direct(m, p[0], 8);
        p[1] = (uint8_t)code_direct(m, p[1], 8);
    }
}

void mp3c_init(void) { cm_init(); mp3_init(); mp3p_init(); }

int mp3c_probe(const uint8_t *in, size_t n) {
    size_t i = 0;
    if (n > 10 && !memcmp(in, "ID3", 3))
        i = 10 + ((size_t)(in[6] & 127) << 21 | (size_t)(in[7] & 127) << 14 |
                  (size_t)(in[8] & 127) << 7 | (size_t)(in[9] & 127));
    /* a recording cut from a longer one starts inside a frame, and no frame is
     * longer than this */
    int best = 0;
    for (size_t skip = 0; skip < 2048 && best < 8; skip++) {
        int run = 0;
        mp3_hdr_t h;
        for (size_t at = i + skip; at + 4 <= n && !mp3_parse_header(in + at, &h); at += (size_t)h.frame_len) run++;
        if (run > best) best = run;
    }
    return best;
}

size_t mp3c_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap_) {
    mp3c_init();
    item_t *it = NULL;
    size_t ni = scan(in, n, &it), nf = 0;
    for (size_t i = 0; i < ni; i++) nf += (size_t)it[i].frame;
    if (nf < 4) { free(it); return 0; }

    model_t *m = model_new(n);
    uint8_t *M = calloc(n + 8, 1);
    mp3_frame_t *f = calloc(1, sizeof *f);
    size_t r = 0;
    if (!m || !M || !f) goto done;
    size_t mlen = 0;
    for (size_t i = 0; i < ni; i++) {
        mp3_hdr_t h;
        if (!it[i].frame) continue;
        mp3_parse_header(in + it[i].at, &h);
        int skip = 4 + 2 * h.crc + h.side_len;
        memcpy(M + mlen, in + it[i].at + skip, (size_t)(h.frame_len - skip));
        mlen += (size_t)(h.frame_len - skip);
    }

    cm_enc_init(&m->ac, out, cap_);
    seq_t q;
    memset(&q, 0, sizeof q);
    mp3_br_t rd = {M, 0, mlen * 8, 0};
    size_t A = 0;
    uint32_t kinds = 0;
    for (size_t i = 0; i < ni; i++) {
        uint32_t c[NGEN] = {0, kinds & 1, kinds & 255, 1, 2, 3, 4};
        CAT(m, 5);
        code_val(m, (uint32_t)it[i].frame, 1, F_KIND, c);
        kinds = kinds << 1 | (uint32_t)it[i].frame;
        const uint8_t *p = in + it[i].at;
        if (!it[i].frame) {
            code_direct(m, (uint32_t)it[i].len, 32);
            uint32_t b = 0;
            CAT(m, 7);
            for (int k = 0; k < it[i].len; k++) { code_byte(m, p[k], b, k, F_BYTE); b = b << 8 | p[k]; }
            continue;
        }
        mp3_hdr_t h;
        uint8_t hd[4], side[32], crc[2];
        memcpy(hd, p, 4);
        mp3_parse_header(p, &h);
        code_header(m, &q, hd);
        memcpy(side, p + 4 + 2 * h.crc, (size_t)h.side_len);
        size_t Aend = A + (size_t)(h.frame_len - 4 - 2 * h.crc - h.side_len);
        memset(f, 0, sizeof *f);          /* as the decoder does: contexts read it */
        int ok = frame_usable(side, &h, f, M, A, Aend, rd.pos);
        if (code_frame(m, &q, &h, f, side, ok, A, Aend, &rd, NULL)) goto done;
        if (h.crc) { memcpy(crc, p + 4, 2); code_crc(m, crc, hd, side, h.side_len); }
        A = Aend;
        if (m->ac.overflow) goto done;
    }
    CAT(m, 7);
    code_loose(m, &q.gap, mlen * 8 - rd.pos, F_BYTE, &rd, NULL);
    r = cm_enc_flush(&m->ac);
#ifdef MP3_STATS
    static const char *nm[8] = {"bigval", "count1", "sign", "side", "scalef", "header", "tail", "loose"};
    for (int i = 0; i < 8; i++) fprintf(stderr, "%s=%.0f ", nm[i], m->cost[i]);
    fprintf(stderr, "nnz=%ld total=%zu of %zu\n", m->nnz / 8, r, n);
#endif
done:
    model_free(m); free(M); free(f); free(it);
    return r;
}

int mp3c_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n) {
    mp3c_init();
    model_t *m = model_new(n);
    uint8_t *M = calloc(n + 8, 1);
    mp3_frame_t *f = calloc(1, sizeof *f);
    /* where each frame's main data area goes once the bit stream is whole */
    typedef struct { size_t at, len; } area_t;
    size_t room = 1024, na = 0;
    area_t *ar = malloc(room * sizeof *ar);
    int rc = -1;
    if (!m || !M || !f || !ar) goto done;

    cm_dec_init(&m->ac, in, inlen);
    seq_t q;
    memset(&q, 0, sizeof q);
    mp3_bw_t wr = {M, 0, n * 8, 0};
    size_t A = 0, at = 0;
    uint32_t kinds = 0;
    while (at < n) {
        uint32_t c[NGEN] = {0, kinds & 1, kinds & 255, 1, 2, 3, 4};
        int frame = (int)code_val(m, 0, 1, F_KIND, c);
        kinds = kinds << 1 | (uint32_t)frame;
        if (m->ac.overflow) goto done;
        if (!frame) {
            uint32_t len = code_direct(m, 0, 32), b = 0;
            if (len == 0 || len > n - at) goto done;
            for (uint32_t k = 0; k < len; k++) {
                out[at + k] = code_byte(m, 0, b, (int)k, F_BYTE);
                b = b << 8 | out[at + k];
                if (m->ac.overflow) goto done;
            }
            at += len;
            continue;
        }
        mp3_hdr_t h;
        uint8_t hd[4], side[32], crc[2] = {0, 0};
        memset(side, 0, sizeof side);
        code_header(m, &q, hd);
        if (mp3_parse_header(hd, &h) || (size_t)h.frame_len > n - at) goto done;
        size_t skip = (size_t)(4 + 2 * h.crc + h.side_len);
        size_t area = (size_t)h.frame_len - skip, Aend = A + area;
        memset(f, 0, sizeof *f);
        wr.cap = Aend * 8;
        if (code_frame(m, &q, &h, f, side, 0, A, Aend, NULL, &wr) || wr.bad) goto done;
        memcpy(out + at, hd, 4);
        if (h.crc) { code_crc(m, crc, hd, side, h.side_len); memcpy(out + at + 4, crc, 2); }
        memcpy(out + at + 4 + 2 * h.crc, side, (size_t)h.side_len);
        if (na == room) {
            area_t *t = realloc(ar, (room *= 2) * sizeof *ar);
            if (!t) goto done;
            ar = t;
        }
        ar[na++] = (area_t){at + skip, area};
        at += (size_t)h.frame_len;
        A = Aend;
    }
    wr.cap = A * 8;
    if (wr.pos > wr.cap) goto done;
    code_loose(m, &q.gap, A * 8 - wr.pos, F_BYTE, NULL, &wr);
    if (wr.bad || m->ac.overflow) goto done;
    A = 0;
    for (size_t i = 0; i < na; i++) { memcpy(out + ar[i].at, M + A, ar[i].len); A += ar[i].len; }
    rc = 0;
done:
    model_free(m); free(M); free(f); free(ar);
    return rc;
}
