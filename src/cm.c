/* cm.c — the shared tables behind cm.h, built without floating point. */
#include "cm.h"
#include "cm_avx2.h"
#include <stdlib.h>

uint16_t cm_squash_tab[2 * CM_ST_MAX + 1];
int16_t  cm_stretch_tab[(1 << 15) + 1];              /* read four bytes at a time */
int32_t  cm_rate_tab[1024];
int      cm_avx2 = 0;
static int cm_ready = 0;

void cm_init(void) {
    if (cm_ready) return;
    /* e^(-1/256) in 0.32 fixed point. Repeated multiplication drifts by a few
     * parts in 10^7 over the table, which costs nothing: what matters is that
     * every machine drifts identically. */
    const uint64_t step = 4278222805u;
    uint64_t e = (uint64_t)1 << 32;                  /* e^0, 32 fraction bits */
    for (int i = 0; i <= CM_ST_MAX; i++) {
        /* P = 1 / (1 + e^-s) */
        uint64_t p = (((uint64_t)1 << 48)) / ((((uint64_t)1 << 32) + e));
        if (p > 65535) p = 65535;
        if (p < 1) p = 1;
        cm_squash_tab[CM_ST_MAX + i] = (uint16_t)p;
        uint64_t q = 65536 - p;
        cm_squash_tab[CM_ST_MAX - i] = (uint16_t)(q > 65535 ? 65535 : q);
        e = (e * step) >> 32;
    }
    int s = -CM_ST_MAX;
    for (int i = 0; i < (1 << 15); i++) {
        int p = i * 2 + 1;
        while (s < CM_ST_MAX && cm_squash_tab[s + CM_ST_MAX] < p) s++;
        cm_stretch_tab[i] = (int16_t)s;
    }
    for (int n = 0; n < 1024; n++) cm_rate_tab[n] = 131072 / (2 * n + 3);
#ifdef CM_AVX2
    __builtin_cpu_init();
    cm_avx2 = __builtin_cpu_supports("avx2") && !getenv("PP_PLAIN");      /* the tests compare */
#endif
    cm_ready = 1;
}
