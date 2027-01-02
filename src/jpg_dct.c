/* jpg_dct.c — see jpg_dct.h. */
#include "jpg_dct.h"
#include <stdlib.h>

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

void jpg_idct(const int32_t in[64], int32_t out[64]) {
    /* most coefficients are 0, and often whole rows */
    int32_t t[64], some[8] = {0};
    for (int v = 0; v < 8; v++) {
        int32_t s[8] = {0};
        for (int u = 0; u < 8; u++) {
            const int32_t c = in[v * 8 + u];
            if (!c) continue;
            some[v] = 1;
            for (int x = 0; x < 8; x++) s[x] += c * basis[u][x];
        }
        for (int x = 0; x < 8; x++) t[v * 8 + x] = s[x] >> 9;    /* Q3 */
    }
    for (int y = 0; y < 8; y++) {
        int32_t s[8] = {0};
        for (int v = 0; v < 8; v++) {
            if (!some[v]) continue;
            for (int x = 0; x < 8; x++) s[x] += t[v * 8 + x] * basis[v][y];
        }
        for (int x = 0; x < 8; x++) out[y * 8 + x] = s[x] >> 11;
    }
}

void jpg_fdct(const int32_t in[64], int32_t out[64]) {
    int32_t t[64];
    for (int y = 0; y < 8; y++)
        for (int u = 0; u < 8; u++) {
            int64_t s = 0;
            for (int x = 0; x < 8; x++) s += (int64_t)in[y * 8 + x] * basis[u][x];
            t[y * 8 + u] = (int32_t)(s >> 12);
        }
    for (int v = 0; v < 8; v++)
        for (int u = 0; u < 8; u++) {
            int64_t s = 0;
            for (int y = 0; y < 8; y++) s += (int64_t)t[y * 8 + u] * basis[v][y];
            out[v * 8 + u] = (int32_t)(s >> 12);
        }
}

int jpg_edge_w(int v, int far, int line) {
    int a = basis[v][far ? 7 : 0], b = basis[v][far ? 6 : 1];
    return line ? a + (a - b) / 2 : a;
}

int jpg_luma_like(const jpg_comp_t *y, const jpg_comp_t *c, int16_t **like) {
    *like = NULL;
    int sx = y->h / c->h, sy = y->v / c->v;
    if (sx < 1 || sy < 1 || sx * c->h != y->h || sy * c->v != y->v || y->bw != c->bw * sx || y->bh != c->bh * sy) return 0;
    size_t pw = (size_t)y->bw * 8, rows = (size_t)sy * 8;
    int16_t *out = malloc((size_t)c->bw * (size_t)c->bh * 64 * sizeof *out);
    int32_t *px = malloc(pw * rows * sizeof *px);
    if (!out || !px) { free(out); free(px); return -1; }
    for (int by = 0; by < c->bh; by++) {
        for (int r = 0; r < sy; r++)
            for (int bx = 0; bx < y->bw; bx++) {
                const int16_t *b = y->coef + ((size_t)(by * sy + r) * (size_t)y->bw + (size_t)bx) * 64;
                int32_t dq[64], o[64];
                for (int i = 0; i < 64; i++) dq[i] = jpg_deq(b[i], y->q[i]);
                jpg_idct(dq, o);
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
            jpg_fdct(s, t);
            int16_t *o = out + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
            for (int i = 0; i < 64; i++) o[i] = (int16_t)clampi(t[i] >> 4, 32767);
        }
    }
    free(px);
    *like = out;
    return 0;
}
