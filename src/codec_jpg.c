/* codec_jpg.c — see codec_jpg.h. */
#include "codec_jpg.h"
#include "cm_ols.h"
#include <stdlib.h>
#include <string.h>

#define NMAG    16             /* contexts per magnitude decision */
#define NSETS   6
#define SETMAX  1024
#define NIN     (2 * NMAG + 1)
#define NSIGN   12
#define NCNT    12             /* contexts per bit of a count */
#ifndef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
#define SIGNBITS 16
#define CNTBITS  16
#define MAGBITS  14            /* at least; more for larger files */
#else                          /* small tables: more tries a second */
#define SIGNBITS 8
#define CNTBITS  8
#define MAGBITS  8
#endif
#define NFIT    12             /* inputs of the fitted predictors */
#define NLEV    14             /* inputs of the magnitude estimate */

/* half a cosine, times 4096: basis[u][x] of an 8-point DCT, orthonormal */
static const int16_t basis[8][8] = {
    { 1448,  1448,  1448,  1448,  1448,  1448,  1448,  1448},
    { 2009,  1703,  1138,   400,  -400, -1138, -1703, -2009},
    { 1892,   784,  -784, -1892, -1892,  -784,   784,  1892},
    { 1703,  -400, -2009, -1138,  1138,  2009,   400, -1703},
    { 1448, -1448, -1448,  1448,  1448, -1448, -1448,  1448},
    { 1138, -2009,   400,  1703, -1703,  -400,  2009, -1138},
    {  784, -1892,  1892,  -784,  -784,  1892, -1892,   784},
    {  400, -1138,  1703, -2009,  2009, -1703,  1138,  -400},
};

struct jpgc_model {
    cm_slot_t *mag, *sign, *cnt;
    int        bits;
    int32_t    w[NSETS][SETMAX * 16][NIN];
    int32_t    wf[SETMAX * 16][NSETS];
    uint8_t    wn[NSETS][SETMAX * 16];     /* how often each weight set has been used */
    uint16_t   apm[2][1024 * 16 * CM_APM_N];
    int32_t    ws[3][1024][NSIGN + 3];
    int32_t    wc[2][4096][NCNT + 1];
    int32_t    trust[256];
    cm_ols_t   fit[3][64];     /* signed value from the surroundings */
    int32_t    lev[3][64][NLEV];
    int32_t    err[3][64];     /* how far off `fit` has been lately, Q8 */
    cm_ac_t   *ac;
#ifdef JPG_STATS
    double cost[8]; int cat;
#endif
};

#ifdef JPG_STATS
#include <math.h>
#include <stdio.h>
#define STAT(m, p, bit) ((m)->cost[(m)->cat] -= log2((bit) ? (p) / 65536.0 : 1 - (p) / 65536.0) / 8)
#define CAT(m, c) ((m)->cat = (c))
#else
#define STAT(m, p, bit) ((void)0)
#define CAT(m, c) ((void)0)
#endif

void jpgc_free(jpgc_model_t *m) {
    if (!m) return;
    free(m->mag); free(m->sign); free(m->cnt); free(m);
}

jpgc_model_t *jpgc_new(size_t bytes) {
    cm_init();
    jpgc_model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->bits = MAGBITS;
    while (m->bits < 20 && (size_t)1 << m->bits < bytes) m->bits++;
    size_t nm = (size_t)NMAG << m->bits, ns = (size_t)NSIGN << SIGNBITS, nc = (size_t)NCNT << CNTBITS;
    m->mag = malloc(nm * sizeof(cm_slot_t));
    m->sign = malloc(ns * sizeof(cm_slot_t));
    m->cnt = malloc(nc * sizeof(cm_slot_t));
    if (!m->mag || !m->sign || !m->cnt) { jpgc_free(m); return NULL; }
    cm_slots_init(m->mag, nm); cm_slots_init(m->sign, ns); cm_slots_init(m->cnt, nc);
    for (int k = 0; k < 256; k++) m->trust[k] = (2 * k + 1) * 4096 / (2 * k + 4);
    for (int s = 0; s < NSETS; s++)
        for (int i = 0; i < SETMAX * 16; i++) {
            for (int k = 0; k < NMAG; k++) m->w[s][i][k] = CM_W_ONE * 3 / 2 / NMAG;
        }
    for (int i = 0; i < SETMAX * 16; i++)
        for (int s = 0; s < NSETS; s++) m->wf[i][s] = CM_W_ONE / NSETS;
    for (int a = 0; a < 2; a++) cm_apm_init(m->apm[a], 1024 * 16);
    for (int s = 0; s < 3; s++)
        for (int i = 0; i < 1024; i++) {
            for (int k = 0; k < NSIGN; k++) m->ws[s][i][k] = CM_W_ONE / 6;
            m->ws[s][i][NSIGN] = CM_W_ONE / 2;
        }
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 4096; i++)
            for (int k = 0; k < NCNT; k++) m->wc[s][i][k] = CM_W_ONE * 3 / 2 / NCNT;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 64; i++) {
            m->fit[c][i].n = NFIT;
            m->err[c][i] = 256;
            for (int k = 0; k < NLEV; k++) m->lev[c][i][k] = 65536 / NLEV;
        }
    return m;
}

CM_INLINE int cap(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }
CM_INLINE int iabs(int v) { return v < 0 ? -v : v; }
CM_INLINE int clampi(int64_t v, int m) { return v > m ? m : v < -m ? -m : (int)v; }

/* Steps of a quarter octave. */
CM_INLINE int qlog(int v) {
    if (v < 4) return v < 0 ? 0 : v;
    int l = 31 - __builtin_clz((unsigned)v);
    return 4 * (l - 1) + ((v >> (l - 2)) & 3);
}
CM_INLINE int qsgn(int v) { return v < 0 ? 64 - qlog(-v) : 64 + qlog(v); }

/* ---------------- one decision about a magnitude ---------------- */

typedef struct {
    cm_slot_t *base[NMAG];
    int sel[NSETS], apmc[2];
} mctx_t;

CM_INLINE int mag_bit(jpgc_model_t *m, mctx_t *c, int bit, int node) {
    int32_t x[NIN], o[NSETS], *w[NSETS];
    for (int k = 0; k < NMAG; k++) {
        cm_slot_t s = c->base[k][node];
        int t = m->trust[s & 255];
        x[k] = cm_slot_st(s) * t / 4096;
        x[NMAG + k] = (((int32_t)(s >> 16) - 32768) / 64) * t / 4096;
    }
    x[2 * NMAG] = 256;
    for (int s = 0; s < NSETS; s++) {
        w[s] = m->w[s][c->sel[s] * 16 + node];
        o[s] = cm_dot(x, w[s], NIN);
    }
    int32_t *wf = m->wf[c->sel[0] * 16 + node];
    int st = cm_dot(o, wf, NSETS), p = cm_squash(st);
    cm_apm_t a0, a1;
    int q0 = cm_apm_p(&a0, m->apm[0], st, c->apmc[0] * 16 + node);
    int q1 = cm_apm_p(&a1, m->apm[1], st, c->apmc[1] * 16 + node);
    int pf = (2 * p + q0 + q1 + 2) >> 2;
    pf = pf < 1 ? 1 : pf > 65535 ? 65535 : pf;
    bit = cm_ac_code(m->ac, bit, (uint32_t)pf);
    STAT(m, pf, bit);
    int t = bit ? 65535 : 0;
    for (int s = 0; s < NSETS; s++) {
        /* bold at first, steadier with experience */
        uint8_t *n = &m->wn[s][c->sel[s] * 16 + node];
        cm_train(w[s], x, NIN, (t - cm_squash(o[s])) * (16 + 16 * 8 / (*n + 8)) / 64);
        if (*n < 255) ++*n;
    }
    cm_train(wf, o, NSETS, (t - p) >> 6);
    cm_apm_update(&a0, bit, 6);
    cm_apm_update(&a1, bit, 6);
    for (int k = 0; k < NMAG; k++) cm_slot_update(&c->base[k][node], bit, 250);
    return bit;
}

CM_INLINE void mag_lines(jpgc_model_t *m, mctx_t *c, const uint32_t *h) {
    for (int k = 0; k < NMAG; k++)
        c->base[k] = m->mag + ((size_t)k << m->bits) + ((cm_hash(h[k], (uint32_t)k) >> (32 - m->bits)) & ~15u);
}

/* Codes v >= `from`, which is all that is known about it. */
CM_INLINE int code_mag(jpgc_model_t *m, mctx_t *c, int v, int from) {
    int node = from;
    for (; node < 5; node++) if (!mag_bit(m, c, v > node, node)) return node;
    int r = v - 5, k = 0;                            /* bucket k: 2^k - 1 .. 2^(k+1) - 2 */
    while (k < 15 && mag_bit(m, c, r > (2 << k) - 2, node < 10 ? node : 10)) { k++; node++; }
    int lo = (1 << k) - 1, out = 0;
    for (int b = k - 1; b >= 0; b--) {
        int bit = ((r - lo) >> b) & 1, d = k - 1 - b;
        if (d < 2) bit = mag_bit(m, c, bit, d == 0 ? 11 + (k > 2) : 13 + (out & 1));
        else { bit = cm_ac_code(m->ac, bit, 32768); STAT(m, 32768, bit); }
        out = out * 2 + bit;
    }
    return 5 + lo + out;
}

/* ---------------- signs ---------------- */

CM_INLINE int code_sign(jpgc_model_t *m, int bit, const uint32_t *ctx, int s0, int s1, int s2, int odds, int odds2) {
    int32_t x[NSIGN + 3], o[3];
    int sel[3] = {s0, s1, s2};
    cm_slot_t *s[NSIGN];
    for (int k = 0; k < NSIGN; k++) {
        s[k] = &m->sign[((size_t)k << SIGNBITS) + (cm_hash(ctx[k], (uint32_t)k + 77) >> (32 - SIGNBITS))];
        x[k] = cm_slot_st(*s[k]) * m->trust[*s[k] & 255] / 4096;
    }
    x[NSIGN] = odds; x[NSIGN + 1] = odds2; x[NSIGN + 2] = 128;
    int sum = 0;
    for (int i = 0; i < 3; i++) { o[i] = cm_dot(x, m->ws[i][sel[i]], NSIGN + 3); sum += o[i]; }
    int p = cm_squash(sum / 3);
    bit = cm_ac_code(m->ac, bit, (uint32_t)p);
    STAT(m, p, bit);
    int t = bit ? 65535 : 0;
    for (int i = 0; i < 3; i++) cm_train(m->ws[i][sel[i]], x, NSIGN + 3, (t - cm_squash(o[i])) >> 7);
    for (int k = 0; k < NSIGN; k++) cm_slot_update(s[k], bit, 250);
    return bit;
}

/* ---------------- counts ---------------- */

static int code_cnt(jpgc_model_t *m, int v, int nbits, int id, const uint32_t *ctx) {
    int node = 1;
    for (int b = nbits - 1; b >= 0; b--) {
        int bit = (v >> b) & 1;
        int32_t x[NCNT + 1], *w0 = m->wc[0][id * 64 + node], *w1 = m->wc[1][id * 64 + b];
        cm_slot_t *s[NCNT];
        for (int k = 0; k < NCNT; k++) {
            s[k] = &m->cnt[((size_t)k << CNTBITS) + (cm_hash(ctx[k] * 64 + (uint32_t)node, (uint32_t)(id * 64 + k)) >> (32 - CNTBITS))];
            x[k] = cm_slot_st(*s[k]) * m->trust[*s[k] & 255] / 4096;
        }
        x[NCNT] = 256;
        int o0 = cm_dot(x, w0, NCNT + 1), o1 = cm_dot(x, w1, NCNT + 1);
        int p = cm_squash((o0 + o1) / 2);
        bit = cm_ac_code(m->ac, bit, (uint32_t)p);
        STAT(m, p, bit);
        int t = bit ? 65535 : 0;
        cm_train(w0, x, NCNT + 1, (t - cm_squash(o0)) >> 5);
        cm_train(w1, x, NCNT + 1, (t - cm_squash(o1)) >> (5 + 1));
        for (int k = 0; k < NCNT; k++) cm_slot_update(s[k], bit, 250);
        node = node * 2 + bit;
    }
    return node - (1 << nbits);
}

/* ---------------- one plane ---------------- */

typedef struct {
    int bw, bh, cls;
    const uint16_t *q;
    int16_t *c;
    uint8_t *nz;               /* three counts per block: inside, top row, left column */
    int16_t *ed;               /* per block: 8 + 8 values along the bottom and right edge, two flavours, Q3 */
    int16_t *dce;              /* last DC surprise, per block */
    const int16_t *lum;        /* the brightness plane in this plane's grid and DCT, or NULL */
    const int16_t *other;      /* Cb while coding Cr */
    const uint16_t *oq;
} plane_t;

CM_INLINE int deq(int v, int q) { return clampi((int64_t)v * q, 4095); }

static void idct(const int32_t in[64], int32_t out[64]) {        /* out in Q4 */
    int32_t t[64];
    for (int v = 0; v < 8; v++)
        for (int x = 0; x < 8; x++) {
            int32_t s = 0;
            for (int u = 0; u < 8; u++) s += in[v * 8 + u] * basis[u][x];
            t[v * 8 + x] = s >> 9;                               /* Q3 */
        }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            int32_t s = 0;
            for (int v = 0; v < 8; v++) s += t[v * 8 + x] * basis[v][y];
            out[y * 8 + x] = s >> 11;
        }
}

/* weights that turn a column of coefficients into the value at its end: plainly
 * the last sample, and the straight line through the last two */
static int edge_w(int v, int far, int line) {
    int a = basis[v][far ? 7 : 0], b = basis[v][far ? 6 : 1];
    return line ? a + (a - b) / 2 : a;
}

CM_HOT
static int code_plane(jpgc_model_t *m, plane_t *p) {
    const int cls = p->cls, bw = p->bw, dec = m->ac->dec;
    int ew[2][2][8];
    for (int f = 0; f < 2; f++) for (int l = 0; l < 2; l++) for (int v = 0; v < 8; v++) ew[f][l][v] = edge_w(v, f, l);
    static const int16_t none[64] = {0};
    static const uint8_t none3[3] = {0};
    static const int16_t noed[32] = {0};
    /* order of coding: inside by rising frequency, then the two edges */
    uint8_t order[63]; int no = 0;
    for (int i = 0; i < 64; i++) { int z = jpg_zigzag[i]; if ((z & 7) && (z >> 3)) order[no++] = (uint8_t)z; }
    for (int i = 1; i < 8; i++) order[no++] = (uint8_t)i;
    for (int i = 1; i < 8; i++) order[no++] = (uint8_t)(i * 8);

    for (int by = 0; by < p->bh; by++)
        for (int bx = 0; bx < bw; bx++) {
            size_t at = (size_t)by * (size_t)bw + (size_t)bx;
            int16_t *c = p->c + at * 64;
            int hl = bx > 0, ha = by > 0, hr = ha && bx + 1 < bw;
            const int16_t *L = hl ? c - 64 : ha ? c - 64 * bw : none, *A = ha ? c - 64 * bw : L;
            const int16_t *D = hl && ha ? c - 64 * bw - 64 : A, *R = hr ? c - 64 * bw + 64 : A;
            const int16_t *LL = bx > 1 ? c - 128 : L, *AA = by > 1 ? c - 128 * bw : A;
            const uint8_t *nl = hl ? p->nz + 3 * (at - 1) : ha ? p->nz + 3 * (at - bw) : none3;
            const uint8_t *na = ha ? p->nz + 3 * (at - bw) : nl;
            const uint8_t *nd = hl && ha ? p->nz + 3 * (at - bw - 1) : na, *nr = hr ? p->nz + 3 * (at - bw + 1) : na;
            const int16_t *el = hl ? p->ed + 32 * (at - 1) + 16 : noed, *ea = ha ? p->ed + 32 * (at - bw) : noed;
            const int16_t *lum = p->lum ? p->lum + at * 64 : none, *oth = p->other ? p->other + at * 64 : none;
            int edge = (hl ? 0 : 1) | (ha ? 0 : 2);

            int lumz = 0, othz = 0;
            for (int i = 1; i < 64; i++) { lumz += iabs(lum[i]) * 2 > p->q[i]; othz += oth[i] != 0; }

            /* what is known so far of this block's own edges, in Q3 */
            int32_t top[2][8] = {{0}}, left[2][8] = {{0}};
            int count[3] = {0}, sumabs = 0, seen = 0;
            uint8_t *nz = p->nz + 3 * at;
            int32_t f[64][NFIT];
            uint8_t idle[64];
            int last1 = 0, last2 = 0;

            for (int part = 0, k = 0; part < 3; part++) {
                int len = part ? 7 : 49;
                if (!dec) for (int i = 0; i < len; i++) count[part] += c[order[k + i]] != 0;
                CAT(m, 0);
                int sum = nl[part] + na[part], mean = (3 * (nl[part] + na[part]) + nd[part] + nr[part]);
                int got = part == 2 ? count[1] : 0, in = part ? count[0] : 0;
#define K(a, b, c, d) ((uint32_t)((a) & 255) | (uint32_t)((b) & 255) << 8 | (uint32_t)((c) & 255) << 16 | (uint32_t)((d) & 255) << 24)
                const uint32_t cc[NCNT] = {
                    K(cls, 1, edge, 0), K(sum, in, 0, cls), K(nl[part], na[part], cls, 0), K(mean / 2, cls, in / 2, got),
                    K(mean / 4, nd[part], cls, in / 4), K(lumz, cls, sum / 2, 1), K(othz, cls, sum / 2, 2),
                    K(nl[part], na[part], nr[part], cls), K(in, got, cls, 3), K(in, nl[part], na[part], got),
                    K(lumz, othz, cls, 4), K((nl[0] + na[0]) / 4, (nl[1] + na[1]), (nl[2] + na[2]), cls),
                };
                count[part] = code_cnt(m, count[part], part ? 3 : 6, part * 4 + cls, cc);
                if (count[part] > len) return -1;
                int rem = count[part];
                nz[part] = (uint8_t)rem;

                for (int i = 0; i < len; i++, k++) {
                    int z = order[k], u = z & 7, v = z >> 3, q = p->q[z] ? p->q[z] : 1;
                    int32_t *x = f[z];
                    int n = 0;
                    /* past the last coefficient, with none next door either */
                    idle[z] = !rem && !(A[z] | L[z] | D[z] | R[z]);
                    if (idle[z]) continue;
                    /* what the neighbours' edges leave for this coefficient, Q5 steps */
                    for (int l = 0; l < 2; l++) {
                        x[n++] = ha ? clampi((int64_t)(ea[l * 8 + u] - top[l][u]) * (32 * 512) / (ew[0][l][v] * q), 1 << 15) : 0;
                        x[n++] = hl ? clampi((int64_t)(el[l * 8 + v] - left[l][v]) * (32 * 512) / (ew[0][l][u] * q), 1 << 15) : 0;
                    }
                    x[n++] = A[z] * 32; x[n++] = L[z] * 32; x[n++] = D[z] * 32; x[n++] = R[z] * 32;
                    x[n++] = clampi((int64_t)lum[z] * 32 / q, 1 << 15);
                    x[n++] = p->other ? clampi((int64_t)oth[z] * p->oq[z] * 32 / q, 1 << 15) : 0;
                    x[n++] = LL[z] * 32; x[n++] = AA[z] * 32;
                    for (int a = 0; a < n; a++) x[a] = clampi(x[a], 1 << 15);
                    if (!rem) continue;

                    int fit = clampi(cm_ols_predict(&m->fit[cls][z], x) >> 4, 1 << 15);     /* Q5 */
                    int an = iabs(A[z]), ln = iabs(L[z]), dn = iabs(D[z]), rn = iabs(R[z]);
                    int near = 13 * (an + ln) + 6 * (dn + rn);                              /* Q5-ish */
                    int i1 = u > 1 || !v ? iabs(c[z - 1]) * (u > 0) : 0, i2 = v > 1 || !u ? iabs(c[z - 8 * (v > 0)]) * (v > 0) : 0;
                    if (part && u == 1) i1 = 0;
                    if (part && v == 1 && !u) i2 = 0;
                    int i3 = u > 1 && v > 1 ? iabs(c[z - 9]) : part == 1 ? iabs(c[z + 8]) : part == 2 ? iabs(c[z + 1]) : 0;
                    int far = 0;                                         /* same detail, one step finer */
                    if (u < 7) far += iabs(A[z + 1]) + iabs(L[z + 1]);
                    if (v < 7) far += iabs(A[z + 8]) + iabs(L[z + 8]);
                    int lm = iabs(x[8]), om = iabs(x[9]);
                    const int32_t lx[NLEV] = {
                        an * 32, ln * 32, dn * 32, rn * 32, i1 * 32, i2 * 32, i3 * 32, far * 8, lm, om, iabs(fit),
                        iabs(LL[z]) * 32, iabs(AA[z]) * 32, 16,
                    };
                    int64_t lv = 0;
                    for (int a = 0; a < NLEV; a++) lv += (int64_t)lx[a] * m->lev[cls][z][a];
                    int lev = (int)(lv < 0 ? 0 : lv >> 16 > 1 << 15 ? 1 << 15 : lv >> 16);

                    int qn = qlog(near), qf = qlog(iabs(fit)), ql = qlog(lev), left_ = len - i;
                    int id = z + 64 * cls, e1 = qsgn(x[0]), e2 = qsgn(x[1]);
                    int inb = qlog(4 * (2 * (i1 + i2) + i3)), qe = qlog(m->err[cls][z] >> 2);
                    const uint32_t h[NMAG] = {
                        K(id, rem, id >> 8, 0), K(id, qf, 2, 0), K(id, ql, 3, 0),
                        K(id, cap(an, 15) | cap(ln, 15) << 4, 5, dn > 2 ? 2 : dn),
                        K(id, cap(i1, 15) | cap(i2, 15) << 4, cap(i3, 7), 6), K(qf, qn, ql, 8), K(id, rem, qf, 9),
                        cm_hash(K(e1, e2, z, 10), (uint32_t)cls), K(qlog(4 * sumabs), rem, left_, 13),
                        K(qlog(q), ql, cls, 16), K(cap(last1, 15), cap(last2, 15), rem, 18 + 32 * part),
                        K(ql, cls, part, 19), K(qf, ql, z, 20), K(rem, left_, ql, 21), K(qe, qf, ql / 2, 22),
                        K(inb, ql, rem, 23),
                    };
                    mctx_t mc;
                    mag_lines(m, &mc, h);
                    mc.sel[0] = z + 64 * cls; mc.sel[1] = cap(ql, 63) + 64 * cls; mc.sel[2] = cap(rem, 31) * 16 + cap(left_ / 4, 15);
                    mc.sel[3] = cap(qn, 63) + 64 * cls; mc.sel[4] = cap(qf, 63) + 64 * part; mc.sel[5] = cap(inb, 31) * 4 + cap(cls, 3) + 128 * part;
                    mc.apmc[0] = z + 64 * cls; mc.apmc[1] = cap(ql, 63) + 64 * part;
                    CAT(m, 1 + part);
                    int val = iabs(c[z]);
                    val = code_mag(m, &mc, val, rem == left_);
                    if (val > 32767) return -1;
                    last2 = last1; last1 = val;
                    if (val) {
                        rem--;
                        sumabs += val;
                        CAT(m, 4);
                        int s1 = (x[0] > 0) - (x[0] < 0), s2 = (x[1] > 0) - (x[1] < 0);
                        int sa = (A[z] > 0) - (A[z] < 0), sl = (L[z] > 0) - (L[z] < 0);
                        int so = (x[9] > 0) - (x[9] < 0), sm = (x[8] > 0) - (x[8] < 0);
                        int qfs = qsgn(fit), v1 = val > 3 ? 3 : val;
                        const uint32_t sc[NSIGN] = {
                            K(id, 0, 0, 0), K(qfs, v1, 1, 0), K(qfs, id, 2, 0), K(e1, id, v1, 3), K(e2, id, v1, 4),
                            K(e1, e2, v1, 5), K(s1 + 1, s2 + 1, (sa + 1) * 3 + sl + 1, id), K(qsgn(x[8]), id, 7, 0),
                            K(qsgn(x[9]), id, 8, 0), K(so + 1, sm + 1, qfs, 9), K(qsgn(x[2]), qsgn(x[3]), part, 10),
                            K(qfs, qe, v1, 11),
                        };
                        int sg = c[z] < 0, od = clampi(-(int64_t)fit * val * 2048 / (m->err[cls][z] + 64) / 2, 2047);
                        sg = code_sign(m, sg, sc, id, qlog(iabs(fit)) + 64 * v1, part * 9 + (s1 + 1) * 3 + s2 + 1, od,
                                       clampi(-(int64_t)fit * 16, 2047));
                        if (dec) c[z] = (int16_t)(sg ? -val : val);
                        int d = deq(c[z], q);
                        for (int l = 0; l < 2; l++) {
                            top[l][u] += (d * ew[0][l][v]) >> 9;
                            left[l][v] += (d * ew[0][l][u]) >> 9;
                        }
                    } else if (dec) c[z] = 0;
                    seen++;
                    /* the estimate learns from what came */
                    int64_t pw = 1024;
                    for (int a = 0; a < NLEV; a++) pw += (int64_t)lx[a] * lx[a];
                    int64_t g = (int64_t)(val * 32 - lev) * (1 << 26) / pw;
                    for (int a = 0; a < NLEV; a++) {
                        int64_t nw = m->lev[cls][z][a] + ((g * lx[a]) >> 17);
                        m->lev[cls][z][a] = clampi(nw, 1 << 18);
                    }
                }
#undef K
                /* learn the fit for the whole part, zeros beyond the last one included */
                for (int i = k - len; i < k; i++) {
                    int z = order[i], any = c[z];
                    if (idle[z]) continue;
                    /* nothing there and nothing expected: no lesson in that */
                    for (int a = 0; a < NFIT; a++) any |= iabs(f[z][a]) > 24;
                    if (!any) continue;
                    cm_ols_t *o = &m->fit[cls][z];
                    int pr = clampi(cm_ols_predict(o, f[z]) >> 4, 1 << 15), y = c[z] * 32;
                    m->err[cls][z] += (iabs(y - pr) * 8 - m->err[cls][z]) / 64;
                    cm_ols_add(o, f[z], y, 9);
                    if (++o->tick >= 16) { o->tick = 0; cm_ols_solve(o, 10); }
                }
            }

            /* the average brightness last: by now everything else is known */
            CAT(m, 5);
            int q0 = p->q[0] ? p->q[0] : 1;
            {
                /* the two edges in coefficient form carry u = 0 as their first value */
                int32_t x[NFIT] = {0};
                int base = hl ? L[0] : ha ? A[0] : 0;
                int n = 0;
                for (int l = 0; l < 2; l++) {
                    x[n++] = ha ? clampi((int64_t)(ea[l * 8] - top[l][0]) * (32 * 512) / (ew[0][l][0] * q0) - base * 32, 1 << 16) : 0;
                    x[n++] = hl ? clampi((int64_t)(el[l * 8] - left[l][0]) * (32 * 512) / (ew[0][l][0] * q0) - base * 32, 1 << 16) : 0;
                }
                x[n++] = (A[0] - base) * 32; x[n++] = (R[0] - base) * 32; x[n++] = (D[0] - base) * 32;
                x[n++] = p->lum ? clampi((int64_t)(lum[0] - (hl ? lum[-64] : ha ? lum[-64 * bw] : 0)) * 32 / q0, 1 << 15) : 0;
                x[n++] = p->lum && ha ? clampi((int64_t)(lum[0] - lum[-64 * bw]) * 32 / q0, 1 << 15) + (A[0] - base) * 32 : 0;
                x[n++] = p->other ? clampi((int64_t)(oth[0] - (hl ? oth[-64] : ha ? oth[-64 * bw] : 0)) * p->oq[0] * 32 / q0, 1 << 15) : 0;
                x[n++] = (LL[0] - base) * 32;
                for (int a = 0; a < n; a++) x[a] = clampi(x[a], 1 << 16);
                cm_ols_t *o = &m->fit[cls][0];
                int fit = clampi(cm_ols_predict(o, x) >> 4, 1 << 20);
                int guess = base + ((fit + 16) >> 5), frac = (fit & 31) >> 3;
                guess = clampi(guess, 32767);
                int spread = 0;
                for (int a = 0; a < 4; a++) spread += iabs(x[a] - fit);
                int el_ = hl ? p->dce[at - 1] : 0, ea_ = ha ? p->dce[at - bw] : 0, ed_ = hl && ha ? p->dce[at - bw - 1] : 0;
                int er_ = hr ? p->dce[at - bw + 1] : 0;
                int near = 2 * (iabs(el_) + iabs(ea_)) + iabs(ed_) + iabs(er_);
                int qs = qlog(spread / 4), qn = qlog(near * 2), qe = qlog(m->err[cls][0] >> 2), tot = count[0] + count[1] + count[2];
                int d1 = qsgn((x[0] - fit) / 4), d2 = qsgn((x[1] - fit) / 4), oe = p->other ? qlog(iabs(x[9] - fit) / 4) : 0;
#define K(a, b, c, d) ((uint32_t)((a) & 255) | (uint32_t)((b) & 255) << 8 | (uint32_t)((c) & 255) << 16 | (uint32_t)((d) & 255) << 24)
                const uint32_t h[NMAG] = {
                    K(cls, 0, 0, 100), K(cls, qs, frac, 101), K(cls, qn, frac, 102), K(cls, qe, qs, 104),
                    K(cls, tot, qs, 105), K(cls, qlog(sumabs * 4), qn, 106), K(cls, d1, d2, 107),
                    K(qsgn(el_), qsgn(ea_), cls, 108), K(cls, oe, qs, 109), K(cls, oe, qn, 110),
                    K(cls, qlog(iabs(x[2] - x[3]) / 4), qn, 111), K(cls, qe, qn, 113), K(count[1], count[2], qs, 115),
                    K(cls, d1, qn, 117), K(cls, qlog(iabs(x[7] - fit) / 4), qs, 120), K(qs, qn, qe, 123),
                };
                mctx_t mc;
                mag_lines(m, &mc, h);
                mc.sel[0] = 64 * cls; mc.sel[1] = cap(qs, 63) + 64 * cls + 256; mc.sel[2] = 512 + cap(qn, 63); mc.sel[3] = cap(qn, 63) + 64 * cls + 256;
                mc.sel[4] = cap(qe, 63) + 256; mc.sel[5] = 512 + cap(tot, 63); mc.apmc[0] = 256 + cap(qn, 63); mc.apmc[1] = 256 + cap(qs, 63);
                int d = dec ? 0 : c[0] - guess;
                int a = code_mag(m, &mc, iabs(d), 0), sg = 0;
                if (a) {
                    int fr = (fit & 31) - 16;
                    const uint32_t sc[NSIGN] = {
                        K(cls, a > 3 ? 3 : a, 0, 100), K(fr, a > 3 ? 3 : a, cls, 101), K(d1, cls, 0, 102), K(d2, cls, 0, 103), K(d1, d2, 0, 104),
                        K(qsgn(el_), qsgn(ea_), 0, 105), K(oe, fr, 0, 106), K(qsgn((x[4] - fit) / 4), cls, 0, 107), K(qsgn((x[7] - fit) / 4), cls, 0, 108),
                        K(qsgn((x[9] - fit) / 4), cls, 0, 109), K(qsgn((x[2] - fit) / 4), qsgn((x[3] - fit) / 4), 0, 110), K(qsgn(el_ + ea_), fr, cls, 111),
                    };
                    sg = code_sign(m, d < 0, sc, 256 + cls, 512 + (fr + 16), 512 + (a > 3 ? 3 : a) * 4 + cls, 0, 0);
                }
#undef K
                d = sg ? -a : a;
                if (dec) {
                    int v = guess + d;
                    if (v < -32767 || v > 32767) return -1;
                    c[0] = (int16_t)v;
                }
                p->dce[at] = (int16_t)clampi(c[0] * 32 - (base * 32 + fit) >= 0 ? (c[0] * 32 - (base * 32 + fit) + 4) >> 3 : -((base * 32 + fit - c[0] * 32 + 4) >> 3), 32767);
                m->err[cls][0] += (clampi(iabs((c[0] - base) * 32 - fit), 1 << 16) * 8 - m->err[cls][0]) / 64;
                cm_ols_add(o, x, clampi((c[0] - base) * 32, 1 << 16), 9);
                if (++o->tick >= 4) { o->tick = 0; cm_ols_solve(o, 12); }
            }

            /* leave the edges behind for the blocks to come */
            int16_t *me = p->ed + 32 * at;
            for (int l = 0; l < 2; l++)
                for (int i = 0; i < 8; i++) {
                    int32_t b = 0, r = 0;
                    for (int j = 0; j < 8; j++) {
                        b += deq(c[j * 8 + i], p->q[j * 8 + i]) * ew[1][l][j];
                        r += deq(c[i * 8 + j], p->q[i * 8 + j]) * ew[1][l][j];
                    }
                    me[l * 8 + i] = (int16_t)clampi(b >> 9, 32767);
                    me[16 + l * 8 + i] = (int16_t)clampi(r >> 9, 32767);
                }
            if (m->ac->overflow) return -1;
        }
    return 0;
}

/* The brightness plane as one of the colour planes would have stored it: shrunk
 * to its grid and transformed, so that equal positions mean equal detail. */
static int16_t *luma_like(const jpg_comp_t *y, const jpg_comp_t *c) {
    int sx = y->h / c->h, sy = y->v / c->v;
    if (sx < 1 || sy < 1 || sx * c->h != y->h || sy * c->v != y->v || y->bw != c->bw * sx || y->bh != c->bh * sy) return NULL;
    size_t pw = (size_t)y->bw * 8, rows = (size_t)sy * 8;
    int16_t *out = malloc((size_t)c->bw * (size_t)c->bh * 64 * sizeof *out);
    int32_t *px = malloc(pw * rows * sizeof *px);
    if (!out || !px) { free(out); free(px); return NULL; }
    for (int by = 0; by < c->bh; by++) {
        for (int r = 0; r < sy; r++)
            for (int bx = 0; bx < y->bw; bx++) {
                const int16_t *b = y->coef + ((size_t)(by * sy + r) * (size_t)y->bw + (size_t)bx) * 64;
                int32_t dq[64], o[64];
                for (int i = 0; i < 64; i++) dq[i] = deq(b[i], y->q[i]);
                idct(dq, o);
                for (int i = 0; i < 8; i++) memcpy(px + ((size_t)(r * 8 + i)) * pw + (size_t)bx * 8, o + i * 8, 8 * sizeof *o);
            }
        for (int bx = 0; bx < c->bw; bx++) {
            int32_t s[64], t[64];
            for (int i = 0; i < 8; i++)
                for (int k = 0; k < 8; k++) {
                    int32_t a = 0;
                    for (int v = 0; v < sy; v++)
                        for (int h = 0; h < sx; h++)
                            a += px[(size_t)(i * sy + v) * pw + (size_t)((bx * 8 + k) * sx + h)];
                    s[i * 8 + k] = a / (sx * sy);            /* Q4 */
                }
            for (int i = 0; i < 8; i++)
                for (int u = 0; u < 8; u++) {
                    int64_t a = 0;
                    for (int k = 0; k < 8; k++) a += (int64_t)s[i * 8 + k] * basis[u][k];
                    t[i * 8 + u] = (int32_t)(a >> 12);
                }
            int16_t *o = out + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
            for (int v = 0; v < 8; v++)
                for (int u = 0; u < 8; u++) {
                    int64_t a = 0;
                    for (int k = 0; k < 8; k++) a += (int64_t)t[k * 8 + u] * basis[v][k];
                    o[v * 8 + u] = (int16_t)clampi(a >> 16, 32767);
                }
        }
    }
    free(px);
    return out;
}

int jpgc_code(jpgc_model_t *m, cm_ac_t *ac, jpg_t *j) {
    m->ac = ac;
    for (int i = 0; i < j->nc; i++) {
        jpg_comp_t *c = &j->c[i];
        size_t nb = (size_t)c->bw * (size_t)c->bh;
        plane_t p;
        memset(&p, 0, sizeof p);
        int16_t *lum = NULL;
        p.bw = c->bw; p.bh = c->bh; p.q = c->q; p.c = c->coef;
        p.cls = i == 0 || i == 3 ? 0 : i;
        p.nz = calloc(nb, 3);
        p.ed = calloc(nb, 32 * sizeof *p.ed);
        p.dce = calloc(nb, sizeof *p.dce);
        if (i) p.lum = lum = luma_like(&j->c[0], c);
        if (i == 2 && j->c[1].bw == c->bw && j->c[1].bh == c->bh) { p.other = j->c[1].coef; p.oq = j->c[1].q; }
        int rc = p.nz && p.ed && p.dce ? code_plane(m, &p) : -1;
        free(p.nz); free(p.ed); free(p.dce); free(lum);
        if (rc) return -1;
    }
#ifdef JPG_STATS
    fprintf(stderr, "counts %.0f | mag inside %.0f row %.0f col %.0f | signs %.0f | dc %.0f\n", m->cost[0], m->cost[1], m->cost[2], m->cost[3], m->cost[4], m->cost[5]);
#endif
    return 0;
}
