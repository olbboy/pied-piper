/* cm_ols.h — least-squares prediction, refitted as the data goes by.
 *
 * Keeps running (exponentially fading) second moments of the inputs and solves
 * for the best linear weights every few samples. Slower to update than LMS and
 * far quicker to find a sharp answer, such as the interpolation filter that a
 * pan of 0.35 pixels per frame calls for.
 *
 * Fixed point from end to end, because encoder and decoder must agree on every
 * bit. A poorly conditioned fit gives a poor prediction, never a wrong file. */
#ifndef DREA_CM_OLS_H
#define DREA_CM_OLS_H

#include "cm.h"
#include "cm_avx2.h"

#define OLS_MAX 24
#define OLS_COLS (OLS_MAX + 4)

typedef struct {
    int     n, tick;
    int64_t a[OLS_MAX][OLS_COLS];        /* upper triangle in use; what is to be predicted is column n */
    int32_t w[OLS_MAX];                  /* Q16 */
} cm_ols_t;

CM_INLINE void cm_ols_add(cm_ols_t *o, const int32_t *x, int32_t y, int fade) {
    const int n = o->n;
    for (int i = 0; i < n; i++) {
        const int32_t xi = x[i];
        int64_t *a = o->a[i];
        for (int j = i; j < n; j++)          /* 32 x 32 bits, which vectorises */
            a[j] += (int64_t)xi * x[j] * 256 - (a[j] >> fade);
        a[n] += (int64_t)xi * y * 256 - (a[n] >> fade);
    }
}

#ifdef CM_AVX2
/* The same, four at a time. Rows start at a multiple of four: what that leaves below
 * the diagonal is never used. */
CM_V void cm_ols_add_v(cm_ols_t *o, const int32_t *x, int32_t y, int fade) {
    const int n = o->n;
    int64_t v[OLS_COLS] = {0};
    for (int i = 0; i < n; i++) v[i] = x[i];
    v[n] = y;
    /* the moments stay within 2^62; AVX2 shifts 64 bits without regard to signs only */
    const __m256i bias = _mm256_set1_epi64x((long long)1 << 62), back = _mm256_set1_epi64x((long long)1 << 62 >> fade);
    const __m128i by = _mm_cvtsi32_si128(fade);
    for (int i = 0; i < n; i++) {
        const __m256i xi = _mm256_set1_epi64x(v[i]);
        int64_t *a = o->a[i];
        for (int j = i & ~3; j <= n; j += 4) {
            const __m256i was = v_load(a + j);
            const __m256i gone = _mm256_sub_epi64(_mm256_srl_epi64(_mm256_add_epi64(was, bias), by), back);
            const __m256i more = _mm256_slli_epi64(_mm256_mul_epi32(xi, v_load(v + j)), 8);
            v_store(a + j, _mm256_add_epi64(was, _mm256_sub_epi64(more, gone)));
        }
    }
}
#endif

/* a * 65536 / d for |a| <= 2^33 and 16 <= d <= 2^33, given r = 2^62 / d: a
 * division is what the processor does slowest. */
CM_INLINE int64_t cm_ols_div(int64_t a, int64_t d, uint64_t r) {
#ifdef __SIZEOF_INT128__
    const uint64_t u = (a < 0 ? 0 - (uint64_t)a : (uint64_t)a) << 16;
    uint64_t q = (uint64_t)((__extension__ (unsigned __int128)u * r) >> 62);
    q += u - q * (uint64_t)d >= (uint64_t)d;             /* it is one short at most */
    return a < 0 ? -(int64_t)q : (int64_t)q;
#else
    (void)r;
    return a * 65536 / d;
#endif
}

/* LDL' with the moments scaled to 30 bits. The ridge keeps flat areas, where
 * every input is the same, from asking for the impossible. Works along rows of
 * the upper triangle, the last column with them, so that all but the divisions
 * vectorises. Products are l * c >> 16, l within 2^24 and c within 2^33: c is
 * kept as a high and a low half, for two products of 32 bits. */
static inline void cm_ols_solve_c(cm_ols_t *o, int ridge_shift) {
    const int n = o->n;
    int64_t mx = 1, d[OLS_MAX], z[OLS_MAX], t[OLS_MAX + 1];
    int32_t l[OLS_MAX][OLS_MAX], hi[OLS_MAX][OLS_MAX + 1], lo[OLS_MAX][OLS_MAX + 1];     /* l: Q16 */
    for (int i = 0; i < n; i++) if (o->a[i][i] > mx) mx = o->a[i][i];
    int sh = 0;
    while ((mx >> sh) >= (int64_t)1 << 30) sh++;
    const int64_t LIM = (int64_t)1 << 33, LL = (int64_t)1 << 24;
#define CLAMP(v, m) ((v) > (m) ? (m) : (v) < -(m) ? -(m) : (v))
    for (int j = 0; j < n; j++) {
        for (int i = j; i <= n; i++) t[i] = o->a[j][i] >> sh;
        t[j] += (t[j] >> ridge_shift) + (mx >> sh >> 14) + 64;
        for (int k = 0; k < j; k++) {
            const int32_t by = l[k][j], *h = hi[k], *e = lo[k];
            for (int i = j; i <= n; i++) t[i] -= (int64_t)by * h[i] + (((int64_t)by * e[i]) >> 16);
        }
        for (int i = j; i <= n; i++) {
            t[i] = CLAMP(t[i], LIM);
            hi[j][i] = (int32_t)(t[i] >> 16);
            lo[j][i] = (int32_t)(t[i] & 65535);
        }
        d[j] = t[j] > 16 ? t[j] : 16;
        const uint64_t r = ((uint64_t)1 << 62) / (uint64_t)d[j];
        for (int i = j + 1; i < n; i++) {
            int64_t q = cm_ols_div(t[i], d[j], r);
            l[j][i] = (int32_t)CLAMP(q, LL);
        }
        z[j] = cm_ols_div(t[n], d[j], r);
    }
    for (int i = n - 1; i >= 0; i--) {
        int64_t s = 0;
        for (int k = i + 1; k < n; k++) s += ((int64_t)l[i][k] * o->w[k]) >> 16;
        int64_t q = z[i] - s;
        o->w[i] = (int32_t)CLAMP(q, (int64_t)1 << 22);
    }
#undef CLAMP
}

#ifdef CM_AVX2
/* The same. Quotients of whole numbers below 2^53 come out right from a division
 * of doubles that is then cut short, so the hardware does four at a time: a / d is
 * at least 1 / d away from the next whole number, and rounding moves it by less. */
CM_V void cm_ols_solve_v(cm_ols_t *o, int ridge_shift) {
    enum { W = OLS_COLS };
    const int n = o->n;
    int64_t mx = 1, t[W] = {0}, hi[OLS_MAX][W], lo[OLS_MAX][W];
    int64_t l[OLS_MAX][W], z[OLS_MAX];
    for (int i = 0; i < n; i++) if (o->a[i][i] > mx) mx = o->a[i][i];
    int sh = 0;
    while ((mx >> sh) >= (int64_t)1 << 30) sh++;
    const __m256i top = _mm256_set1_epi64x((long long)1 << 33), low = _mm256_set1_epi64x(-((long long)1 << 33));
    const __m256i bias = _mm256_set1_epi64x((long long)1 << 41), half = _mm256_set1_epi64x(65535);
    const __m256i magic = _mm256_castpd_si256(_mm256_set1_pd(6755399441055744.0));      /* 3 * 2^51 */
    const __m256d ll = _mm256_set1_pd(16777216.0), nl = _mm256_set1_pd(-16777216.0), up = _mm256_set1_pd(65536.0);
    for (int j = 0; j < n; j++) {
        const int from = j & ~3;
        const int64_t ridge = (o->a[j][j] >> sh >> ridge_shift) + (mx >> sh >> 14) + 64;
        const __m256i back = _mm256_set1_epi64x((long long)j << 25);      /* what the bias comes to */
        for (int i = from; i <= n; i += 4) {
            /* the moments stay within 2^62 */
            __m256i s = _mm256_srl_epi64(_mm256_add_epi64(v_load(o->a[j] + i), _mm256_set1_epi64x((long long)1 << 62)), _mm_cvtsi32_si128(sh));
            s = _mm256_sub_epi64(s, _mm256_set1_epi64x((long long)1 << 62 >> sh));
            if (i == from) s = _mm256_add_epi64(s, _mm256_and_si256(_mm256_set1_epi64x(ridge), _mm256_cmpeq_epi64(_mm256_setr_epi64x(0, 1, 2, 3), _mm256_set1_epi64x(j & 3))));
            s = _mm256_add_epi64(s, back);
            for (int k = 0; k < j; k++) {
                const __m256i by = _mm256_set1_epi64x(l[k][j]);
                s = _mm256_sub_epi64(s, _mm256_mul_epi32(by, v_load(hi[k] + i)));
                s = _mm256_sub_epi64(s, _mm256_srli_epi64(_mm256_add_epi64(_mm256_mul_epi32(by, v_load(lo[k] + i)), bias), 16));
            }
            s = _mm256_blendv_epi8(s, top, _mm256_cmpgt_epi64(s, top));
            s = _mm256_blendv_epi8(s, low, _mm256_cmpgt_epi64(low, s));
            v_store(t + i, s);
            /* only the low 32 bits of these count, so the shift need not know of signs */
            v_store(hi[j] + i, _mm256_srli_epi64(s, 16));
            v_store(lo[j] + i, _mm256_and_si256(s, half));
        }
        const double d = (double)(t[j] > 16 ? t[j] : 16);
        const __m256d by = _mm256_set1_pd(d);
        for (int i = from; i < n; i += 4) {
            __m256d q = _mm256_sub_pd(_mm256_castsi256_pd(_mm256_add_epi64(v_load(t + i), magic)), _mm256_castsi256_pd(magic));
            q = _mm256_div_pd(_mm256_mul_pd(q, up), by);
            q = _mm256_max_pd(_mm256_min_pd(q, ll), nl);
            v_store(l[j] + i, _mm256_cvtepi32_epi64(_mm256_cvttpd_epi32(q)));
        }
        z[j] = (int64_t)((double)t[n] * 65536.0 / d);
    }
    int64_t w[W] = {0};
    for (int i = n - 1; i >= 0; i--) {
        __m256i s = _mm256_setzero_si256();
        const int from = (i + 1) & ~3;
        int m = 0;
        /* 2^24 times 2^22: the sum may be biased as above, by 2^47 */
        const __m256i b = _mm256_set1_epi64x((long long)1 << 47);
        for (int k = from; k < n; k += 4, m += 4)
            s = _mm256_add_epi64(s, _mm256_srli_epi64(_mm256_add_epi64(_mm256_mul_epi32(v_load(l[i] + k), v_load(w + k)), b), 16));
        int64_t p[4];
        v_store(p, s);
        int64_t q = z[i] - (p[0] + p[1] + p[2] + p[3] - ((int64_t)m << 31));
        w[i] = q > (int64_t)1 << 22 ? (int64_t)1 << 22 : q < -((int64_t)1 << 22) ? -((int64_t)1 << 22) : q;
        o->w[i] = (int32_t)w[i];
    }
}
#endif
static inline void cm_ols_solve(cm_ols_t *o, int ridge_shift) {
#ifdef CM_AVX2
    if (cm_avx2) { cm_ols_solve_v(o, ridge_shift); return; }
#endif
    cm_ols_solve_c(o, ridge_shift);
}

/* Prediction in the units of x, times 16. */
CM_INLINE int64_t cm_ols_predict(const cm_ols_t *o, const int32_t *x) {
    int64_t s = 0;
    for (int i = 0; i < o->n; i++) s += (int64_t)x[i] * o->w[i];
    return s >> 12;
}

#endif /* DREA_CM_OLS_H */
