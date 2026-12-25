/* mp3_predict.c — see mp3_predict.h. */
#include "mp3_predict.h"
#include "cm.h"
#include <string.h>

/* cos(pi * m / 72) in Q30; every angle in both transforms and all four windows
 * is a multiple of that step. */
static const int32_t cos72[37] = {
    1073741824, 1072719860, 1069655912, 1064555814, 1057429273, 1048289855,
    1037154959, 1024045778, 1008987269, 992008094, 973140576, 952420630,
    929887697, 905584669, 879557810, 851856663, 822533958, 791645512,
    759250125, 725409462, 690187940, 653652607, 615873009, 576921062,
    536870912, 495798798, 453782903, 410903207, 367241333, 322880394,
    277904834, 232400266, 186453311, 140151432, 93582766, 46835961,
    0};
/* the alias-reduction butterflies */
static const int32_t acs[8] = {
    920726018, 946763260, 1019655998, 1055826004, 1068929116, 1072840480,
    1073633586, 1073734474};
static const int32_t aca[8] = {
    -552435611, -506518344, -336486479, -195327811, -101548266, -43986460,
    -15245597, -3972818};
/* Amplitudes are Q26 and full scale is 1.0. Anything past this is not music, and
 * the arithmetic below relies on the bound. */
#define MP3P_MAX (1 << 28)
static int32_t sat(int64_t v) {
    return v > 2 * MP3P_MAX ? 2 * MP3P_MAX : v < -2 * MP3P_MAX ? -2 * MP3P_MAX : (int32_t)v;
}

static const int32_t root4[4] = {1073741824, 902905651, 759250125, 638450708};  /* 2^(-k/4), Q30 */

static int32_t basis[4][18][36];          /* window * cosine / 3, Q20 */
static uint32_t pow43[8207];              /* v^(4/3), Q13 */
static uint16_t log2_tab[257];            /* log2(1 + i/256), Q12 */
static uint32_t exp2_tab[257];            /* 2^(i/256), Q16 */
static int ready = 0;

static int64_t cosm(int m) {              /* cos(pi * m / 72) for any m >= 0 */
    m %= 144;
    if (m > 72) m = 144 - m;
    return m > 36 ? -(int64_t)cos72[72 - m] : cos72[m];
}
static int64_t sinm(int m) { return cosm(m >= 36 ? m - 36 : 36 - m); }

void mp3p_init(void) {
    if (ready) return;
    cm_init();
    for (int bt = 0; bt < 4; bt++)
        for (int k = 0; k < 18; k++)
            for (int i = 0; i < 36; i++) {
                int64_t w, c;
                if (bt == 2) {
                    int win = k % 3, f = k / 3, n = i - 6 - 6 * win;
                    if (n < 0 || n > 11) { basis[bt][k][i] = 0; continue; }
                    w = sinm(3 * (2 * n + 1));
                    c = cosm(3 * (2 * n + 7) * (2 * f + 1));
                } else {
                    w = sinm(2 * i + 1);
                    if (bt == 1 && i >= 18)
                        w = i < 24 ? 1 << 30 : i < 30 ? sinm(3 * (2 * (i - 18) + 1)) : 0;
                    if (bt == 3 && i < 18)
                        w = i < 6 ? 0 : i < 12 ? sinm(3 * (2 * (i - 6) + 1)) : 1 << 30;
                    c = cosm((2 * i + 19) * (2 * k + 1));
                }
                basis[bt][k][i] = (int32_t)((((w * c) / (1 << 30)) / 3) / 1024);
            }
    for (uint32_t v = 0; v < 8207; v++) {     /* v * cbrt(v) */
        uint64_t lo = 0, hi = 1u << 21;
        while (lo < hi) {
            uint64_t c = (lo + hi + 1) / 2;
            if (c * c * c <= (uint64_t)v << 48) lo = c; else hi = c - 1;
        }
        pow43[v] = (uint32_t)((lo * v) >> 3);
    }
    /* exp2 by repeated multiplication, log2 by inverting it */
    uint64_t e = (uint64_t)1 << 32;
    const uint64_t step = 4306612134u;        /* 2^(1/256), Q32 */
    for (int i = 0; i <= 256; i++) {
        exp2_tab[i] = (uint32_t)(e >> 16);
        e = ((e >> 16) * step) >> 16;
    }
    for (uint32_t i = 0; i <= 256; i++) {
        uint32_t target = 65536 + i * 256;
        int k = 0;
        while (k < 256 && exp2_tab[k + 1] <= target) k++;
        uint32_t frac = k < 256 ? (target - exp2_tab[k]) * 16 / (exp2_tab[k + 1] - exp2_tab[k]) : 0;
        log2_tab[i] = (uint16_t)(k * 16 + (int)frac);
    }
    ready = 1;
}

int32_t mp3p_dequant(int v, int step) {
    int d = step - 210;                       /* quarter powers of two */
    int up = (d + 1024 + 3) / 4 - 256, r = 4 * up - d;     /* d = 4 * up - r */
    uint64_t y = ((uint64_t)pow43[v > 8206 ? 8206 : v] * (uint32_t)root4[r]) >> 17;  /* Q26 */
    if (up < -40) return 0;
    if (up <= 0) y >>= -up;
    else if (up > 20 || y > ((uint64_t)MP3P_MAX >> up)) y = MP3P_MAX;
    else y <<= up;
    return y > MP3P_MAX ? MP3P_MAX : (int32_t)y;
}

int mp3p_requant(uint32_t amp, int step) {
    if (amp == 0) return 0;
    int l = 31 - __builtin_clz(amp);
    uint32_t mant = l >= 16 ? amp >> (l - 16) : amp << (16 - l);     /* 1.16 */
    uint32_t i = (mant - 65536) >> 8, f = (mant - 65536) & 255;
    int lg = l * 4096 + log2_tab[i] + (int)(((log2_tab[i + 1] - log2_tab[i]) * f) >> 8);
    lg -= 26 * 4096 + (step - 210) * 1024;    /* log2 of the value in steps, Q12 */
    int e = lg * 3 / 4 + 4 * 4096;            /* ^(3/4), then Q4 */
    if (e < 0) return 0;
    if (e >= 15 * 4096) return 32767;
    return (int)(exp2_tab[(e >> 4) & 255] >> (16 - (e >> 12)));
}

/* ---------------- filterbank ---------------- */

static void alias(int32_t *x, int nb, int forward) {
    for (int sb = 1; sb < nb; sb++)
        for (int i = 0; i < 8; i++) {
            int64_t u = x[18 * sb - 1 - i], d = x[18 * sb + i];
            int64_t s = forward ? -(int64_t)aca[i] : aca[i];
            x[18 * sb - 1 - i] = (int32_t)((u * acs[i] - d * s) / (1 << 30));
            x[18 * sb + i]     = (int32_t)((d * acs[i] + u * s) / (1 << 30));
        }
}

CM_HOT
void mp3p_push(mp3_pred_t *p, int ch, int block_type, int mixed, const int32_t x[576]) {
    int32_t y[576];
    memcpy(y, x, sizeof y);
    if (block_type != 2) alias(y, 32, 0);
    else if (mixed) alias(y, 2, 0);
    for (int sb = 0; sb < MP3P_SUB; sb++) {
        int32_t (*b)[36] = basis[block_type == 2 && mixed && sb < 2 ? 0 : block_type];
        const int32_t *c = y + 18 * sb;
        int64_t acc[36] = {0};
        int any = 0;
        for (int k = 0; k < 18; k++) {
            if (!c[k]) continue;
            any = 1;
            for (int i = 0; i < 36; i++) acc[i] += (int64_t)c[k] * b[k][i];
        }
        int32_t *h = p->hist[ch][sb], *t = p->tail[ch][sb];
        memmove(h, h + 18, (MP3P_HIST - 18) * sizeof *h);
        for (int i = 0; i < 18; i++) {
            h[MP3P_HIST - 18 + i] = sat(t[i] + (any ? acc[i] / (1 << 20) : 0));
            t[i] = any ? sat(acc[18 + i] / (1 << 20)) : 0;
        }
    }
    if (p->filled[ch] < MP3P_SLOTS) p->filled[ch]++;
}

/* ---------------- extrapolation ----------------
 * Burg's method: reflection coefficients that are below one by construction, so
 * the predictor cannot blow up, and its lattice state is exactly what the
 * extrapolation starts from. Everything is normalised to 12 bits first. */

CM_INLINE int32_t clamp(int32_t v, int32_t m) { return v > m ? m : v < -m ? -m : v; }

#define CHUNK 108           /* so that a sum of products fits 32 bits */

CM_INLINE int64_t dot16(const int16_t *a, const int16_t *b, int n) {
    int64_t s = 0;
    while (n > 0) {
        uint32_t t = 0;     /* unsigned: a wrap on absurd input stays defined */
        int c = n < CHUNK ? n : CHUNK;
        for (int i = 0; i < c; i++) t += (uint32_t)(a[i] * b[i]);
        s += (int32_t)t; a += c; b += c; n -= c;
    }
    return s;
}

/* Residuals shrink from stage to stage, so 16 bits hold them. If a freak input
 * ever wraps one, the estimate gets worse, identically on both sides. */
CM_INLINE void burg(const int32_t *h, int sh, int32_t *kc, int32_t *st) {
    int16_t fa[MP3P_HIST], b[MP3P_HIST];
    int16_t *f = fa + 1;
    int n = MP3P_HIST - 1;
    for (int i = 0; i < MP3P_HIST; i++) fa[i] = b[i] = (int16_t)(h[i] / (1 << sh));
    st[0] = b[MP3P_HIST - 1];
    int64_t den = dot16(f, f, n) + dot16(b, b, n);
    for (int m = 0; m < MP3P_ORDER; m++) {
        int64_t num = 2 * dot16(f, b, n), d = den + den / 8192 + 64;
        int64_t q = num * 32768 / d;
        int32_t k = q > 32700 ? 32700 : q < -32700 ? -32700 : (int32_t)q;
        kc[m] = k;
        int16_t ks = (int16_t)k;
        for (int i = 0; i < n; i++) {
            int16_t u = f[i], v = b[i];
            f[i] = (int16_t)(u - (int16_t)((ks * v + 16384) >> 15));
            b[i] = (int16_t)(v - (int16_t)((ks * u + 16384) >> 15));
        }
        st[(m + 1) * MP3P_SUB] = b[n - 1];
        /* both energies follow from the last stage, less the two ends */
        den -= (den * ((int64_t)k * k >> 15)) >> 15;
        den -= (int64_t)f[0] * f[0] + (int64_t)b[n - 1] * b[n - 1];
        if (den < 0) den = 0;
        f++; n--;
    }
}

CM_HOT
void mp3p_predict(const mp3_pred_t *p, int ch, int block_type, int lines,
                  int32_t out[576]) {
    memset(out, 0, 576 * sizeof *out);
    if (block_type == 2 || p->filled[ch] < 4) return;
    int32_t k[MP3P_SUB][MP3P_ORDER], ks[MP3P_ORDER][MP3P_SUB];
    int32_t st[MP3P_ORDER + 1][MP3P_SUB], e[36][MP3P_SUB];
    int sh[MP3P_SUB], on[MP3P_SUB];
    memset(st, 0, sizeof st);
    int nsb = (lines + 8 + 17) / 18;
    if (nsb > MP3P_SUB) nsb = MP3P_SUB;
    for (int sb = 0; sb < MP3P_SUB; sb++) {
        const int32_t *h = p->hist[ch][sb];
        uint32_t mx = 0;
        for (int i = 0; i < MP3P_HIST; i++) mx |= (uint32_t)(h[i] < 0 ? -h[i] : h[i]);
        on[sb] = mx > 255 && sb < nsb;
        sh[sb] = 0;
        while ((mx >> sh[sb]) >= 4096) sh[sb]++;
        memset(k[sb], 0, sizeof k[sb]);
        if (on[sb]) burg(h, sh[sb], k[sb], &st[0][sb]);
        for (int m = 0; m < MP3P_ORDER; m++) ks[m][sb] = k[sb][m];
    }
    for (int n = 0; n < 36; n++) {
        int32_t f[MP3P_SUB] = {0};
        for (int m = MP3P_ORDER - 1; m >= 0; m--)
            for (int sb = 0; sb < MP3P_SUB; sb++) {
                int32_t b = st[m][sb];
                f[sb] = clamp(f[sb] + ((ks[m][sb] * b) >> 15), 65535);
                st[m + 1][sb] = clamp(b - ((ks[m][sb] * f[sb]) >> 15), 65535);
            }
        for (int sb = 0; sb < MP3P_SUB; sb++) st[0][sb] = e[n][sb] = f[sb];
    }
    for (int sb = 0; sb < MP3P_SUB; sb++) {
        if (!on[sb]) continue;
        int32_t x[36];
        for (int i = 0; i < 36; i++) x[i] = e[i][sb];
        for (int c = 0; c < 18; c++) {
            const int32_t *b = basis[block_type][c];
            int64_t acc = 0;
            for (int i = 0; i < 36; i++) acc += (int64_t)x[i] * b[i];
            out[18 * sb + c] = sat(acc * ((int64_t)1 << sh[sb]) / (1 << 20));
        }
    }
    alias(out, 32, 1);
}

void mp3p_rotate(int32_t *a, int32_t *b, int n) {
    for (int i = 0; i < n; i++) {             /* 1/sqrt(2), Q30 */
        int64_t s = ((int64_t)a[i] + b[i]) * 759250125 / (1 << 30);
        int64_t d = ((int64_t)a[i] - b[i]) * 759250125 / (1 << 30);
        a[i] = (int32_t)s; b[i] = (int32_t)d;
    }
}

void mp3p_toggle_ms(mp3_pred_t *p) {
    mp3p_rotate(p->hist[0][0], p->hist[1][0], MP3P_SUB * MP3P_HIST);
    mp3p_rotate(p->tail[0][0], p->tail[1][0], MP3P_SUB * 18);
}
