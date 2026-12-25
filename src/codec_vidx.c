/* codec_vidx.c — see codec_vidx.h.
 *
 * Block payload: one arithmetic-coded stream. Per frame after the first: one
 * bit for "has a motion field", the field, then the samples, plane by plane in
 * raster order.
 */
#include "codec_vidx.h"
#include "cm_num.h"
#include "cm_ols.h"

#define NC    20               /* contexts per decision */
#define NPRED 10
#define NLMS  23
#define PADX  4                /* guard columns, so neighbours need no edge tests */

typedef struct {
    cm_num_t *num;
    cm_slot_t mvp[2][3][512];
    cm_ols_t  ols[3];
    int32_t   lms[2][3][NLMS];
    int32_t   bias[3][4096], bcnt[3][4096];
} model_t;

CM_INLINE int clip8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
CM_INLINE int iabs(int v) { return v < 0 ? -v : v; }
CM_INLINE int med3(int a, int b, int c) {      /* c is the corner */
    int mx = a > b ? a : b, mn = a < b ? a : b;
    return c >= mx ? mn : c <= mn ? mx : a + b - c;
}

static int code_tree8(cm_ac_t *ac, cm_slot_t *t, int v) {
    int node = 1;
    for (int b = 7; b >= 0; b--) {
        int p = (int)(t[node] >> 16);
        p = p < 32 ? 32 : p > 65503 ? 65503 : p;
        int bit = cm_ac_code(ac, (v >> b) & 1, (uint32_t)p);
        cm_slot_update(&t[node], bit, 60);
        node = node * 2 + bit;
    }
    return node & 255;
}

static void code_field(model_t *m, vid_mv_t *mv, size_t mbs, int cols) {
    for (size_t k = 0; k < mbs; k++) {
        int l = k % (size_t)cols != 0, u = k >= (size_t)cols;
        vid_mv_t a = l ? mv[k - 1] : (vid_mv_t){0, 0}, b = u ? mv[k - (size_t)cols] : a;
        vid_mv_t c = l && u ? mv[k - (size_t)cols - 1] : a;
        int px = med3(a.dx, b.dx, c.dx), py = med3(a.dy, b.dy, c.dy);
        int calm = a.dx == b.dx && a.dy == b.dy;
        int sx = code_tree8(&m->num->ac, m->mvp[0][calm] , (uint8_t)(mv[k].dx - px));
        mv[k].dx = (int8_t)(uint8_t)(sx + px);
        int sy = code_tree8(&m->num->ac, m->mvp[1][calm + (sx == 0 && calm)], (uint8_t)(mv[k].dy - py));
        mv[k].dy = (int8_t)(uint8_t)(sy + py);
    }
}

/* The two samples a plane is predicted from: itself so far, and the previous
 * frame moved along the motion field, which is known in full and so may be
 * looked at below and to the right as well. */
typedef struct {
    int w, h, stride;
    uint8_t *x;                /* current plane, padded */
    uint8_t *m, *m2;           /* the last two planes, motion-compensated, padded */
    int16_t *r;                /* residuals of the current plane */
    int16_t *t;                /* residuals of the same plane one frame ago */
    uint16_t *e[NPRED];        /* error of each predictor, one plane */
} pp_t;

CM_HOT
static int code_plane(model_t *m, const pp_t *p, uint8_t *pix, int comp, int inter,
                      const int16_t *l1, int l1s, int xs, int ys) {
    const int st = p->stride, chroma = comp > 0;
    cm_num_t *num = m->num;
    cm_ols_t *ols = &m->ols[comp];
    const int dec = num->ac.dec;
    for (int y = 0; y < p->h; y++) {
        uint8_t *x = p->x + (size_t)(y + 2) * st + PADX;
        const uint8_t *mc = p->m + (size_t)(y + 2) * st + PADX;
        const uint8_t *mb = p->m2 + (size_t)(y + 2) * st + PADX;
        int16_t *r = p->r + (size_t)(y + 2) * st + PADX;
        const int16_t *t = p->t + (size_t)(y + 2) * st + PADX;
        /* samples outside the plane repeat the nearest known one */
        if (y == 0) {
            int v = inter ? mc[0] : 128;
            for (int i = -PADX; i < p->w + PADX; i++) x[i - st] = x[i - 2 * st] = (uint8_t)v;
        } else {
            for (int i = 0; i < PADX; i++) x[p->w + i - st] = x[p->w - 1 - st];
        }
        for (int i = 1; i <= PADX; i++) x[-i] = x[-st];
        for (int i = 0; i < p->w; i++, x++, mc++, mb++, r++, t++) {
            size_t at = (size_t)(y + 2) * st + PADX + (size_t)i;
            int W = x[-1], N = x[-st], NW = x[-st - 1], NE = x[-st + 1], WW = x[-2], NN = x[-2 * st];
            int M = mc[0], Mw = mc[-1], Mn = mc[-st], Mnw = mc[-st - 1], Mne = mc[-st + 1];
            int Me = mc[1], Ms = mc[st];

            int32_t f[NLMS] = {W, N, NW, NE, WW, NN, M, Mw, Mn, Me, Ms, Mnw, Mne, mc[st + 1], mc[st - 1],
                           x[-st - 2], x[-2 * st + 1], x[-st + 2],
                               mb[0], mb[-1], mb[1], mb[-st], mb[st]};
            int mu = inter ? (W + N + 2 * M + 2) >> 2 : (W + N + 1) >> 1;
            int nl = NLMS, pr[NPRED];
            int64_t a1 = 0, a2 = 0, pw = 64;
            int32_t *w1 = m->lms[0][comp], *w2 = m->lms[1][comp];
            for (int k = 0; k < nl; k++) {
                f[k] = (f[k] - mu) * (inter || k < 6 || (k > 14 && k < 18));
                a1 += (int64_t)f[k] * w1[k]; a2 += (int64_t)f[k] * w2[k];
                pw += f[k] * f[k];
            }
            /* predictions in sixteenths */
            int q1 = mu * 16 + (int)(a1 >> 14), q2 = mu * 16 + (int)(a2 >> 14);
            pr[0] = q1 < 0 ? 0 : q1 > 4080 ? 4080 : q1;
            pr[1] = q2 < 0 ? 0 : q2 > 4080 ? 4080 : q2;
            pr[2] = med3(W, N, NW) * 16;
            pr[3] = clip8(W + ((NE - NW) >> 1)) * 16;
            if (inter) {
                pr[4] = M * 16;
                pr[5] = clip8(M + med3(W - Mw, N - Mn, NW - Mnw)) * 16;
                pr[6] = clip8(M + ((W - Mw + N - Mn) >> 1)) * 16;
            } else {
                pr[4] = W * 16; pr[5] = N * 16;
                pr[6] = clip8((3 * (W + N) - 2 * NW + 2) >> 2) * 16;
            }
            if (inter) {
                pr[8] = mb[0] * 16;
                pr[9] = clip8(mb[0] + med3(W - mb[-1], N - mb[-st], NW - mb[-st - 1])) * 16;
            } else pr[8] = pr[9] = pr[2];
            int64_t q3 = cm_ols_predict(ols, f);
            q3 = mu * 16 + (q3 > 65535 ? 65535 : q3 < -65535 ? -65535 : q3);
            pr[7] = q3 < 0 ? 0 : q3 > 4080 ? 4080 : (int)q3;
            /* blend by recent local accuracy, squared */
            uint64_t sw = 0, sp = 0;
            uint32_t emin = ~0u; int arg = 0;
            for (int k = 0; k < NPRED; k++) {
                const uint16_t *e = p->e[k] + at;
                uint32_t s = 2u * e[-1] + 2u * e[-st] + e[-st - 1] + e[-st + 1] + e[-2] + e[-2 * st] + 2;
                uint64_t w = ((uint64_t)1 << 34) / ((uint64_t)s * s);
                sw += w; sp += w * (uint64_t)pr[k];
                if (s < emin) { emin = s; arg = k; }
            }
            int blend = (int)((sp + sw / 2) / sw);

            int rW = r[-1], rN = r[-st], rNW = r[-st - 1], rNE = r[-st + 1];
            int act = 2 * iabs(rW) + 2 * iabs(rN) + iabs(rNW) + iabs(rNE) + iabs(r[-2]) + iabs(r[-2 * st]);
            int tact = inter ? 2 * iabs(t[0]) + iabs(t[-1]) + iabs(t[1]) + iabs(t[-st]) + iabs(t[st]) : 0;
            int qa = num_qmag((uint64_t)act), qt = num_qmag((uint64_t)tact), qe = num_qmag(emin);

            /* a steady lean in a familiar situation gets taken out */
            uint32_t bc = cm_hash((uint32_t)((W > N) | (W > M) << 1 | (N > M) << 2 | (NW > N) << 3 | (NE > N) << 4 |
                          (NW > W) << 5), (uint32_t)(qa > 12 ? 12 : qa)) >> 20;
            int corr = m->bcnt[comp][bc] ? m->bias[comp][bc] / m->bcnt[comp][bc] : 0;
            int fp = blend + corr;
            fp = fp < 0 ? 0 : fp > 4080 ? 4080 : fp;
            int base = (fp + 8) >> 4, frac = (fp & 15) >> 2;

            int lum = 0, lact = 0;
            if (chroma) {
                const int16_t *q = l1 + (size_t)(y * ys + 2) * l1s + PADX + i * xs;
                lum = xs > 1 || ys > 1 ? q[0] + q[xs - 1] + q[(ys - 1) * l1s] + q[(ys - 1) * l1s + xs - 1] : 4 * q[0];
                lact = iabs(q[0]) + iabs(q[xs - 1]) + iabs(q[(ys - 1) * l1s]) + iabs(q[(ys - 1) * l1s + xs - 1]);
            }
            int ce = chroma, ql = num_qsgn(lum), qla = num_qmag((uint64_t)lact);
#define K(a, b, c, d) ((uint32_t)((a) & 255) | (uint32_t)((b) & 255) << 8 | (uint32_t)((c) & 255) << 16 | (uint32_t)((d) & 255) << 24)
            const uint32_t c[NC] = {
                K(qa, ce, frac, inter), K(num_qmag((uint64_t)iabs(rW)), num_qmag((uint64_t)iabs(rN)), num_qmag((uint64_t)iabs(rNE)), ce),
                K(qa / 2, qt, frac, ce), K(num_qsgn(rW), num_qsgn(rN), ce, 0), K(rW, rN, rNW, rNE),
                K(num_qsgn(M - base), num_qsgn(med3(W, N, NW) - base), ce, qa / 3),
                K(num_qsgn(pr[5] / 16 - base), qe, ce, 1), K(num_qsgn(W - base), num_qsgn(N - base), qa / 2, ce),
                K(M - base, W - base, N - base, ce), K(base, qe / 2, comp, 2), K(W, N, base, comp),
                cm_hash(K(W, N, NW, NE), K(M, WW, NN, comp)), K(qe, frac, ce, arg),
                K(ql, qla, qe / 2, comp), K(num_qsgn(t[0]), num_qsgn(rW + rN), qe / 2, ce),
                K(num_qsgn(Me - M), num_qsgn(Ms - M), num_qsgn(M - base), qe / 3),
                K(qe, num_qmag((uint64_t)iabs((pr[0] - pr[5]) / 4)), ce, 3), K(M, mb[0], base, comp),
                K(fp & 15, qe, ce, 4), K(W - Mw, N - Mn, M - base, ce),
            };
#undef K
            int c3 = comp * 2 + inter;
            const int sel[NUM_SETS] = {
                (qe > 31 ? 31 : qe) * 6 + c3, (qa > 31 ? 31 : qa) * 4 + frac,
                (qt > 15 ? 15 : qt) * 16 + (qe > 15 ? 15 : qe), arg * 4 + frac + 32 * (qla > 7 ? 7 : qla),
            };
            int v = dec ? 0 : pix[(size_t)y * p->w + i] - base;
            int64_t got = cm_num_code(num, NC, c, sel, v, 250);
            if (got < -base || got > 255 - base) return -1;    /* cannot happen to an honest stream */
            v = (int)got;
            int px = base + v;
            x[0] = (uint8_t)px;
            r[0] = (int16_t)v;
            if (dec) pix[(size_t)y * p->w + i] = (uint8_t)px;

            for (int k = 0; k < NPRED; k++) p->e[k][at] = (uint16_t)iabs(px * 16 - pr[k]);
            cm_ols_add(ols, f, px - mu, 8);
            if (++ols->tick >= 8) { ols->tick = 0; cm_ols_solve(ols, 11); }
            int d1 = px * 16 - q1, d2 = px * 16 - q2;
            d1 = d1 > 2047 ? 2047 : d1 < -2047 ? -2047 : d1; d2 = d2 > 2047 ? 2047 : d2 < -2047 ? -2047 : d2;
            int32_t g1 = (int32_t)(((int64_t)d1 * 65536) / pw), g2 = (int32_t)(((int64_t)d2 * 65536) / pw);
            for (int k = 0; k < nl; k++) {
                int64_t u1 = w1[k] + (((int64_t)g1 * f[k]) >> 9), u2 = w2[k] + (((int64_t)g2 * f[k]) >> 13);
                w1[k] = (int32_t)(u1 > 1 << 22 ? 1 << 22 : u1 < -(1 << 22) ? -(1 << 22) : u1);
                w2[k] = (int32_t)(u2 > 1 << 22 ? 1 << 22 : u2 < -(1 << 22) ? -(1 << 22) : u2);
            }
            m->bias[comp][bc] += px * 16 - blend;
            if (++m->bcnt[comp][bc] == 64) { m->bcnt[comp][bc] = 32; m->bias[comp][bc] /= 2; }
        }
        if (num->ac.overflow) return -1;
    }
    return 0;
}

static int run(model_t *m, uint8_t *buf, size_t n, const vid_geom_t *g) {
    size_t fb = vid_frame_bytes(g), nf = n / fb, mbs = vid_mb_count(g);
    int W = g->w > g->cw ? g->w : g->cw, H = g->h > g->ch ? g->h : g->ch, rc = -1;
    int st = W + 2 * PADX, np = g->cw && g->ch ? 3 : 1;
    size_t area = (size_t)st * (size_t)(H + 4);
    uint8_t *x = malloc(area), *mc = malloc(area * 2), *pred = malloc(fb * 2);
    int16_t *res = calloc(area * 6, sizeof *res);
    uint16_t *err = malloc(area * NPRED * sizeof *err);
    vid_mv_t *mv = calloc(mbs + 1, sizeof *mv);
    if (!x || !mc || !pred || !res || !err || !mv) goto done;
    int dec = m->num->ac.dec;
    cm_slot_t has = CM_SLOT_INIT;
    for (size_t f = 0; f < nf; f++) {
        uint8_t *cur = buf + f * fb;
        int inter = f > 0;
        for (size_t d = 1; d <= 2 && inter; d++) {
            const uint8_t *ref = cur - d * fb;
            uint8_t *to = pred + (d - 1) * fb;
            int moving = 0;
            if (d > f) { memcpy(to, pred, fb); break; }
            if (!dec) {
                vid_motion_field(cur, ref, g, mv);
                for (size_t k = 0; k < mbs; k++) moving |= mv[k].dx || mv[k].dy;
            }
            int p = (int)(has >> 16);
            moving = cm_ac_code(&m->num->ac, moving, (uint32_t)(p < 32 ? 32 : p > 65503 ? 65503 : p));
            cm_slot_update(&has, moving, 30);
            if (moving) {
                code_field(m, mv, mbs, vid_mb_cols(g));
                vid_motion_predict(to, ref, g, mv);
            } else memcpy(to, ref, fb);
        }
        size_t off = 0;
        for (int c = 0; c < np; c++) {
            pp_t p;
            p.w = c ? g->cw : g->w; p.h = c ? g->ch : g->h; p.stride = st;
            p.x = x; p.m = mc; p.m2 = mc + area;
            p.r = res + area * (size_t)(c + 3 * (int)(f & 1));
            p.t = res + area * (size_t)(c + 3 * (int)(~f & 1));
            memset(p.r, 0, area * sizeof *res);
            memset(err, 0, area * NPRED * sizeof *err);
            for (int k = 0; k < NPRED; k++) p.e[k] = err + area * (size_t)k;
            if (inter) {
                for (int z = 0; z < 2 * (p.h + 4); z++) {
                    int k = z >= p.h + 4, y = z - k * (p.h + 4) - 2;
                    int sy = y < 0 ? 0 : y >= p.h ? p.h - 1 : y;
                    const uint8_t *s = pred + (size_t)k * fb + off + (size_t)sy * p.w;
                    uint8_t *d = (k ? p.m2 : p.m) + (size_t)(y + 2) * st + PADX;
                    memcpy(d, s, (size_t)p.w);
                    memset(d - PADX, s[0], PADX);
                    memset(d + p.w, s[p.w - 1], PADX);
                }
            } else memset(mc, 128, area * 2);
            int xs = c && g->cw < g->w ? 2 : 1, ys = c && g->ch < g->h ? 2 : 1;
            const int16_t *ref = res + area * (size_t)((c ? c - 1 : 0) + 3 * (int)(f & 1));
            if (c == 2) xs = ys = 1;
            if (code_plane(m, &p, cur + off, c, inter, ref, st, xs, ys)) goto done;
            off += (size_t)p.w * p.h;
        }
    }
    rc = 0;
done:
    free(x); free(mc); free(pred); free(res); free(err); free(mv);
    return rc;
}

static void model_free(model_t *m) { if (m) { cm_num_free(m->num); free(m); } }

static model_t *model_new(size_t n) {
    model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    int bits = 14;
    while (bits < 20 && (size_t)1 << bits < n) bits++;
    m->num = cm_num_new(NC, bits);
    if (!m->num) { free(m); return NULL; }
    cm_slots_init(&m->mvp[0][0][0], 2 * 3 * 512);
    static const int init[NLMS] = {4, 4, -3, 1, 0, 0, 4, -1, -1, 1, 1, 0, 0, 0, 0, 0, 0, 0,
                                   0, 0, 0, 0, 0};
    for (int c = 0; c < 3; c++) m->ols[c].n = NLMS;
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < NLMS; k++) m->lms[0][c][k] = m->lms[1][c][k] = init[k] * 32768;
    return m;
}

size_t vidx_encode(const uint8_t *in, size_t n, const vid_geom_t *g, uint8_t *out, size_t cap) {
    size_t fb = vid_frame_bytes(g), r = 0;
    if (!fb || !n || n % fb) return 0;
    vid_init();
    model_t *m = model_new(n);
    if (!m) return 0;
    cm_enc_init(&m->num->ac, out, cap);
    /* read only in this direction; one function serves both */
    if (!run(m, (uint8_t *)in, n, g)) r = cm_enc_flush(&m->num->ac);
    model_free(m);
    return r;
}

int vidx_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n, const vid_geom_t *g) {
    size_t fb = vid_frame_bytes(g);
    if (!fb || n % fb) return -1;
    vid_init();
    model_t *m = model_new(n);
    if (!m) return -1;
    cm_dec_init(&m->num->ac, in, inlen);
    int rc = run(m, out, n, g);
    model_free(m);
    return rc;
}
