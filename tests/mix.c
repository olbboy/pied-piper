/* mix.c — every column of the given files through ts_mix.c and back, whether or
 * not -x would have kept it so. Also cut off, and with a byte changed: that may
 * fail or give other numbers, but not read or write out of place.
 * Usage: mix FILE:COLUMNS...
 *
 * With a directory in MIX_SEEDS it writes there what fuzz-block starts from: the
 * front of each first column, and of a table of the first two. */
#include "../src/block_max.h"
#include "../src/ts_grid.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 6000
#define COLS 8

typedef struct { tsj_from_t from; const double *col; size_t rows; } left_t;
static tsj_col_t left_of(tsj_from_t *from, int back) {
    left_t *f = (left_t *)from;
    tsj_col_t r = {f->col + (size_t)(from->left - back) * f->rows, 1};
    return r;
}

/* Another buffer each time, of the very size, for a sanitizer to watch. */
static int back(const uint8_t *in, size_t len, double *out, size_t n, tsj_from_t *from) {
    uint8_t *t = malloc(len + 1);
    if (!t) return -1;
    memcpy(t, in, len);
    int rc = tsg_decode_mixed(t, len, out, n, from);
    free(t);
    return rc;
}

static size_t put_num(uint8_t *p, size_t v) {
    size_t i = 0;
    while (v > 127) { p[i++] = (uint8_t)(v | 128); v >>= 7; }
    p[i++] = (uint8_t)v;
    return i;
}
/* As fuzz-block.c and block_max.c would have it: method 12, or a table of such. */
static int seed(const char *name, const uint8_t *a, size_t na, const uint8_t *b, size_t nb, size_t rows) {
    uint8_t h[32] = {3, 0, 0, 0, 0, 1};
    size_t n = rows * (b ? 16 : 8), l = 6;
    const char *base = strrchr(name, '/');
    char path[4096];
    h[1] = (uint8_t)n; h[2] = (uint8_t)(n >> 8);
    if (b) { h[l++] = 9; h[l++] = 2; l += put_num(h + l, na + 1); l += put_num(h + l, nb + 1); }
    h[l++] = 12;
    snprintf(path, sizeof path, "%s/%s-mix%d", getenv("MIX_SEEDS"), base ? base + 1 : name, b ? 2 : 1);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); return -1; }
    fwrite(h, 1, l, f); fwrite(a, 1, na, f);
    if (b) { fputc(12, f); fwrite(b, 1, nb, f); }
    return fclose(f);
}

int main(int argc, char **argv) {
    static double row[1024], col[COLS * ROWS], got[ROWS];
    const size_t cap = ROWS * 40;
    uint8_t *out = malloc(cap), *other = malloc(cap), *first = malloc(cap);
    const size_t rows = getenv("MIX_SEEDS") ? 240 : ROWS;
    size_t nfirst = 0;
    size_t in = 0, all = 0;
    uint32_t r = 1;
    bm_init();
    if (!out || !other || !first) return 1;
    for (int a = 1; a < argc; a++) {
        char *sep = strrchr(argv[a], ':');
        size_t cols = sep ? (size_t)atoi(sep + 1) : 1, n = 0, k = cols < COLS ? cols : COLS;
        if (sep) *sep = 0;
        FILE *f = fopen(argv[a], "rb");
        if (!f || cols < 1 || cols > 1024) { fprintf(stderr, "cannot read %s\n", argv[a]); return 1; }
        for (; n < rows && fread(row, 8, cols, f) == cols; n++)
            for (size_t c = 0; c < k; c++) col[c * ROWS + n] = row[c];
        fclose(f);
        for (size_t c = 0; c < k; c++) for (int lone = 0; lone < (c ? 2 : 1); lone++) {
            const double *s = col + c * ROWS;
            left_t l = {{(int)c, left_of, NULL, NULL, NULL}, col, ROWS};
            tsj_from_t *from = lone ? NULL : &l.from;
            tsg_column_t *t = tsg_take(s, n);
            size_t some = 0;
            for (size_t i = 0; i < n; i++) some += s[i] - s[i] == 0;
            if (!t || !some || n < 128) { tsg_drop(t); continue; }   /* not for this */
            if (from) tsg_write_joined(t, from, other, cap, NULL);
            size_t len = tsg_write_mixed(t, from, out, cap);
            tsg_drop(t);
            in++; all += len;
            if (rows < ROWS && c == 0) { memcpy(first, out, len); nfirst = len; }
            if (rows < ROWS && c < 2 && !lone && seed(argv[a], first, nfirst, c ? out : NULL, len, n)) return 1;
            memset(got, 1, n * 8);
            if (!len || back(out, len, got, n, from) || memcmp(s, got, n * 8)) {
                fprintf(stderr, "%s: column %d is not what it was\n", argv[a], (int)c);
                return 1;
            }
            for (int i = 0; i < 6; i++) {
                r = r * 1103515245 + 12345;
                size_t at = (r >> 8) % (i & 1 ? len : len < 40 ? len : 40);
                if (i == 5) { back(out, at, got, n, from); continue; }
                memcpy(other, out, len);
                other[at] ^= (uint8_t)(1 << (r >> 4 & 7));
                back(other, len, got, n, from);
            }
        }
    }
    printf("%d columns, %d bytes\n", (int)in, (int)all);
    free(out); free(other); free(first);
    return 0;
}
