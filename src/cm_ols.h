/* cm_ols.h — least-squares prediction, refitted as the data goes by.
 *
 * Keeps running (exponentially fading) second moments of the inputs and solves
 * for the best linear weights every few samples. Slower to update than LMS and
 * far quicker to find a sharp answer, such as the interpolation filter that a
 * pan of 0.35 pixels per frame calls for.
 *
 * Fixed point from end to end, because encoder and decoder must agree on every
 * bit. A poorly conditioned fit gives a poor prediction, never a wrong file. */
#ifndef PP_CM_OLS_H
#define PP_CM_OLS_H

#include "cm.h"

#define OLS_MAX 24

typedef struct {
    int     n, tick;
    int64_t a[OLS_MAX][OLS_MAX];         /* lower triangle in use */
    int64_t v[OLS_MAX];
    int32_t w[OLS_MAX];                  /* Q16 */
} cm_ols_t;

CM_INLINE void cm_ols_add(cm_ols_t *o, const int32_t *x, int32_t y, int fade) {
    const int n = o->n;
    for (int i = 0; i < n; i++) {
        int32_t xi = x[i];
        for (int j = 0; j <= i; j++)         /* 32 x 32 bits, which vectorises */
            o->a[i][j] += (int64_t)xi * x[j] * 256 - (o->a[i][j] >> fade);
        o->v[i] += (int64_t)xi * y * 256 - (o->v[i] >> fade);
    }
}

/* LDL' with the moments scaled to 30 bits. The ridge keeps flat areas, where
 * every input is the same, from asking for the impossible. */
static inline void cm_ols_solve(cm_ols_t *o, int ridge_shift) {
    const int n = o->n;
    int64_t mx = 1, c[OLS_MAX][OLS_MAX], d[OLS_MAX], z[OLS_MAX];
    int64_t l[OLS_MAX][OLS_MAX];         /* Q16 */
    for (int i = 0; i < n; i++) if (o->a[i][i] > mx) mx = o->a[i][i];
    int sh = 0;
    while ((mx >> sh) >= (int64_t)1 << 30) sh++;
    const int64_t LIM = (int64_t)1 << 33, LL = (int64_t)1 << 24;
#define CLAMP(v, m) ((v) > (m) ? (m) : (v) < -(m) ? -(m) : (v))
    for (int i = 0; i < n; i++) {
        for (int j = 0; j <= i; j++) {
            int64_t s = o->a[i][j] >> sh;
            if (i == j) s += (s >> ridge_shift) + (mx >> sh >> 14) + 64;
            int64_t t = 0;
            for (int k = 0; k < j; k++) t += (l[j][k] * c[i][k]) >> 16;
            c[i][j] = CLAMP(s - t, LIM);
            if (j < i) {                 /* the diagonal below needs this row */
                int64_t q = c[i][j] * 65536 / d[j];
                l[i][j] = CLAMP(q, LL);
            }
        }
        d[i] = c[i][i] > 16 ? c[i][i] : 16;
    }
    for (int i = 0; i < n; i++) {
        int64_t t = 0;
        for (int k = 0; k < i; k++) t += (l[i][k] * z[k]) >> 16;
        z[i] = CLAMP((o->v[i] >> sh) - t, LIM);
    }
    int64_t w[OLS_MAX];
    for (int i = n - 1; i >= 0; i--) {
        int64_t t = 0;
        for (int k = i + 1; k < n; k++) t += (l[k][i] * w[k]) >> 16;
        int64_t q = z[i] * 65536 / d[i] - t;
        w[i] = CLAMP(q, (int64_t)1 << 22);
        o->w[i] = (int32_t)w[i];
    }
#undef CLAMP
}

/* Prediction in the units of x, times 16. */
CM_INLINE int64_t cm_ols_predict(const cm_ols_t *o, const int32_t *x) {
    int64_t s = 0;
    for (int i = 0; i < o->n; i++) s += (int64_t)x[i] * o->w[i];
    return s >> 12;
}

#endif /* PP_CM_OLS_H */
