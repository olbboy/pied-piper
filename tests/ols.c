/* ols.c — cm_ols_add and cm_ols_solve in their two forms against each other, on moments of all
 * kinds: tame, collinear, stuck, sudden, as large as they get. The archive tests
 * would only find a difference in what they happen to contain. */
#include "../src/cm_ols.h"
#include <stdio.h>

int main(void) {
    cm_init();
#ifdef CM_AVX2
    if (!cm_avx2) { puts("0"); return 0; }
    uint64_t s = 88172645463325252u;
#define R (s ^= s << 13, s ^= s >> 7, s ^= s << 17, s)
    int solved = 0;
    for (int c = 0; c < 6000; c++) {
        static cm_ols_t a, b;
        static const int ridges[4] = {10, 11, 12, 16};
        const int n = 1 + (int)(R % OLS_MAX), fade = 7 + (int)(R % 4), ridge = ridges[R % 4], kind = (int)(R % 6), bits = 1 + (int)(R % 20);
        memset(&a, 0, sizeof a);
        a.n = n;
        for (int t = 0; t < 200; t++) {
            int32_t x[OLS_MAX] = {0}, y = (int32_t)(R % (2u << bits)) - (1 << bits);
            for (int i = 0; i < n; i++) {
                x[i] = (int32_t)(R % (2u << bits)) - (1 << bits);
                if (kind == 1) x[i] = 1 << 20;
                if (kind == 2 && i) x[i] = x[0];
                if (kind == 3 && t > 100) x[i] = 0;
                if (kind == 4) x[i] = R % 2 ? 1 << 20 : -(1 << 20);
                if (kind == 5 && R % 50) x[i] = 0;
            }
            if (kind == 4) y = R % 2 ? 1 << 20 : -(1 << 20);
            b = a;
            cm_ols_add(&a, x, y, fade);
            cm_ols_add_v(&b, x, y, fade);
            for (int i = 0; i < n; i++)
                if (memcmp(a.a[i] + i, b.a[i] + i, (size_t)(n + 1 - i) * sizeof a.a[i][i])) { fprintf(stderr, "case %d, row %d: the moments differ\n", c, t); return 1; }
            if (t % 2) a = b;                     /* with what it left below the diagonal */
            if (t % 8 != 7) continue;
            b = a;
            cm_ols_solve_c(&a, ridge);
            cm_ols_solve_v(&b, ridge);
            if (memcmp(a.w, b.w, sizeof a.w)) { fprintf(stderr, "case %d, row %d: the two differ\n", c, t); return 1; }
            solved++;
        }
    }
    printf("%d\n", solved);
#else
    puts("0");
#endif
    return 0;
}
