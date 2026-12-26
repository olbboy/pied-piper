/* codec_csv.c — see codec_csv.h.
 *
 * Block payload: u8 separator, u8 flags, u32 rows, u16 columns, then one
 * arithmetic-coded stream: how many cells each row has, the first row, and the
 * other rows column by column. Before each column comes what the encoder found
 * out about it: numbers, times or text, the decimals, the two columns that move
 * with it most, and whether it is the product or the quotient of two others, as
 * power is volts times amperes. Decoding repeats the arithmetic, so all of it is
 * in integers.
 *
 * A cell is first asked whether it is the one expected: the cell above, or the
 * next step of a clock or a counter. If not, its bytes follow, ended by a line
 * feed, which no cell can contain.
 *
 * Cells are cut at separators outside quotes. Nothing depends on that being
 * right: the cells joined again are the input, whatever they are. */
#include "codec_csv.h"
#include "cm_lines.h"
#include "cm_num.h"
#include "cm_ols.h"
#include <stdlib.h>
#include <string.h>

#define HDR      8
#define MAX_COLS 4096
#define MAX_DEC  15
#define VAL_MAX  1000000000000000000        /* 10^18 */
#define SHIFT_MAX 43                        /* of col_t: 63 bits less the 20 kept */
#define END      '\n'
#define GUESS    64                         /* longest time or counter written out */

#define NCTX   17                           /* hashed contexts of a byte */
#define NIN    (3 * NCTX + 3)
#define NSETS  6
#define NSEL   2048
#define NQ     9                            /* contexts of "as expected?" */
#define QBITS  16
#define NOLS   10
#define NUMERIC 13                          /* contexts from here on are about numbers */

enum { T_TEXT, T_NUM, T_YMD, T_MDY, T_DMY, T_COMPACT, NTYPES };
#define IS_TIME(t) ((t) >= T_YMD)

static const int64_t P10[19] = {
    1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000,
    10000000000, 100000000000, 1000000000000, 10000000000000, 100000000000000,
    1000000000000000, 10000000000000000, 100000000000000000, 1000000000000000000};

CM_INLINE int is_digit(int c) { return c >= '0' && c <= '9'; }
CM_INLINE int ilog2(uint64_t v) { return v ? 63 - __builtin_clzll(v) : -1; }
CM_INLINE uint64_t mag(int64_t v) { return v < 0 ? 0 - (uint64_t)v : (uint64_t)v; }

/* ---------------- numbers and times inside a cell ---------------- */

/* The first number of a cell, as a multiple of 10^-dec. What stands in front of
 * it (a quote) and behind it does not matter. */
static int read_num(const uint8_t *s, size_t n, int dec, int64_t *out, int *decimals) {
    size_t i = 0;
    while (i < n && i < 2 && !is_digit(s[i]) && s[i] != '-' && s[i] != '+' && s[i] != '.') i++;
    int neg = 0;
    if (i < n && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
    if (i >= n || !is_digit(s[i])) return 0;
    int64_t v = 0;
    int nd = 0;
    for (; i < n && is_digit(s[i]); i++) {
        if (v >= VAL_MAX / 10) return 0;
        v = v * 10 + (s[i] - '0');
    }
    if (dec && v >= VAL_MAX / P10[dec]) return 0;
    int64_t f = 0;
    if (i < n && s[i] == '.')
        for (i++; i < n && is_digit(s[i]); i++, nd++) if (nd < dec) f = f * 10 + (s[i] - '0');
    if (n - i > 40) return 0;
    if (decimals) *decimals = nd;
    v = v * P10[dec] + f * P10[nd < dec ? dec - nd : 0];
    *out = neg ? -v : v;
    return 1;
}

/* Days since 1970-01-01, and back. The usual shift of the year to March. */
static int64_t days_of(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = y / 400, yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static void date_of(int64_t z, int *y, int *m, int *d) {
    z += 719468;
    int64_t era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

typedef struct { int at[7], len[7], n; int32_t v[7]; } groups_t;

static void find_groups(const uint8_t *s, size_t n, groups_t *g) {
    g->n = 0;
    for (size_t i = 0; i < n && g->n < 7; i++) {
        if (!is_digit(s[i])) continue;
        size_t j = i;
        int32_t v = 0;
        for (; j < n && is_digit(s[j]); j++) if (j - i < 9) v = v * 10 + (s[j] - '0');
        g->at[g->n] = (int)i; g->len[g->n] = (int)(j - i); g->v[g->n++] = v;
        i = j;
    }
}

/* Seconds since 1970, times 10^dec, for a cell written in the given order. */
static int read_time(const uint8_t *s, size_t n, int type, int dec, int64_t *out) {
    groups_t g;
    if (n > GUESS - 8) return 0;
    find_groups(s, n, &g);
    int y, m, d, k = 3;
    if (type == T_COMPACT) {
        if (g.n < 1 || g.len[0] != 8) return 0;
        y = g.v[0] / 10000; m = g.v[0] / 100 % 100; d = g.v[0] % 100; k = 1;
    } else {
        if (g.n < 3) return 0;
        int iy = type == T_YMD ? 0 : 2, im = type == T_MDY ? 0 : 1, id = 3 - iy - im;
        if (g.len[iy] != 4 || g.len[im] > 2 || g.len[id] > 2) return 0;
        y = g.v[iy]; m = g.v[im]; d = g.v[id];
    }
    if (y < 1 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    int64_t t = days_of(y, m, d) * 86400;
    static const int unit[3] = {3600, 60, 1};
    for (int i = 0; i < 3 && k < g.n; i++, k++) {
        if (g.len[k] > 2) return 0;
        t += (int64_t)g.v[k] * unit[i];
    }
    t *= P10[dec];
    if (dec && k < g.n && g.len[k] == dec) t += g.v[k];
    *out = t;
    return 1;
}

static int put_group(uint8_t *o, int at, int64_t v, int len) {     /* len 0: as short as it goes */
    uint8_t b[20];
    int n = 0;
    do { b[n++] = (uint8_t)('0' + v % 10); v /= 10; } while (v && n < 19);
    while (n < len && n < 19) b[n++] = '0';
    for (int i = 0; i < n; i++) o[at + i] = b[n - 1 - i];
    return n;
}

/* Writes the time t the way the cell `s` is written. Returns the length, or 0. */
static int write_time(const uint8_t *s, size_t n, int type, int dec, int pad, int64_t t, uint8_t *o) {
    groups_t g;
    int64_t unused;
    if (!read_time(s, n, type, dec, &unused)) return 0;
    find_groups(s, n, &g);
    int64_t sec = t / P10[dec], frac = t % P10[dec];
    if (frac < 0) { frac += P10[dec]; sec--; }
    int64_t day = sec / 86400, rest = sec % 86400;
    if (rest < 0) { rest += 86400; day--; }
    if (day < -719000 || day > 2932000) return 0;                /* years 1 to 9997 */
    int y, m, d, k = 3;
    date_of(day, &y, &m, &d);
    int64_t v[7] = {0};
    int len[7] = {0};
    if (type == T_COMPACT) { v[0] = (int64_t)y * 10000 + m * 100 + d; len[0] = 8; k = 1; }
    else {
        int iy = type == T_YMD ? 0 : 2, im = type == T_MDY ? 0 : 1, id = 3 - iy - im;
        v[iy] = y; v[im] = m; v[id] = d;
        len[iy] = 4; len[im] = len[id] = pad ? 2 : 0;
    }
    int hms[3] = {(int)(rest / 3600), (int)(rest / 60 % 60), (int)(rest % 60)}, used = k;
    for (int i = 0; i < 3 && used < g.n; i++, used++) { v[used] = hms[i]; len[used] = i || pad ? 2 : 0; }
    if (dec && used < g.n && g.len[used] == dec) { v[used] = frac; len[used] = dec; used++; }
    int from = 0, w = 0;
    for (int i = 0; i < used; i++) {
        while (from < g.at[i]) o[w++] = s[from++];
        w += put_group(o, w, v[i], len[i]);
        from = g.at[i] + g.len[i];
    }
    while ((size_t)from < n) o[w++] = s[from++];
    return w;
}

/* ---------------- proportions ----------------
 * Power is volts times amperes, and a log often has all three. Numbers for that
 * have 32 bits and an exponent, in integers like everything a decoder repeats. */

typedef struct { uint32_t m; int e, neg; } flo_t;           /* m * 2^e, m >= 2^31 or 0 */

CM_INLINE flo_t flo(int64_t v) {
    uint64_t a = mag(v);
    flo_t f = {0, 0, v < 0};
    if (!a) return f;
    int l = ilog2(a);
    f.m = l > 31 ? (uint32_t)(a >> (l - 31)) : (uint32_t)a << (31 - l);
    f.e = l - 31;
    return f;
}
CM_INLINE flo_t flo_mul(flo_t a, flo_t b) {
    uint64_t p = (uint64_t)a.m * b.m;
    flo_t f = {0, 0, a.neg ^ b.neg};
    if (!p) return f;
    int up = p >> 63 ? 32 : 31;
    f.m = (uint32_t)(p >> up); f.e = a.e + b.e + up;
    return f;
}
CM_INLINE flo_t flo_div(flo_t a, flo_t b) {                  /* b is not 0 */
    flo_t f = {0, 0, a.neg ^ b.neg};
    if (!a.m) return f;
    int up = a.m >= b.m ? 31 : 32;
    f.m = (uint32_t)(((uint64_t)a.m << up) / b.m); f.e = a.e - b.e - up;
    return f;
}
CM_INLINE int64_t flo_int(flo_t a) {
    if (!a.m || a.e < -40) return 0;
    if (a.e > 27) return a.neg ? -VAL_MAX : VAL_MAX;
    int64_t v = a.e >= 0 ? (int64_t)((uint64_t)a.m << a.e) : (int64_t)((((uint64_t)a.m << 8) >> -a.e) + 128) >> 8;
    if (v > VAL_MAX) v = VAL_MAX;
    return a.neg ? -v : v;
}

typedef struct { flo_t k; int known; } law_t;                /* the constant in between */

CM_INLINE flo_t law_apply(int law, int64_t a, int64_t b) {
    flo_t none = {0, 0, 0};
    if (law == 1) return flo_mul(flo(a), flo(b));
    return b ? flo_div(flo(a), flo(b)) : none;
}
CM_INLINE void law_learn(law_t *l, flo_t x, int64_t v) {
    if (!x.m || !v) return;
    flo_t k = flo_div(flo(v), x);
    if (l->known && k.neg == l->k.neg) {
        flo_t q = flo_div(k, l->k);                          /* near 1 if the law holds */
        int64_t d = q.e == -31 ? (int64_t)q.m : q.e == -32 ? (int64_t)(q.m >> 1) : 0;
        if (d) {
            flo_t f = flo(((int64_t)1 << 31) + (d - ((int64_t)1 << 31)) / 8);
            f.e -= 31;
            l->k = flo_mul(l->k, f);
            return;
        }
    }
    l->k = k; l->known = 1;
}

/* ---------------- the table ---------------- */

typedef struct {
    uint32_t rows, cols;
    uint16_t *width;                /* cells of each row */
    uint32_t *off, *len;            /* where a cell's text is, by row and column */
    int64_t  *val;                  /* its number or time, or the last one above */
    uint8_t  *text;                 /* cells in coding order, each with END */
    size_t    pos, cap;
    uint32_t  day;                  /* rows in a day, or 0 */
} table_t;

#define AT(t, r, c) ((size_t)(r) * (t)->cols + (c))

/* Every cell but the last has a separator or a line feed of its own. What is
 * allowed on top of that is for rows with cells missing. */
static size_t max_cells(size_t n) { return n + n / 8 + 2; }

static void table_free(table_t *t) {
    free(t->width); free(t->off); free(t->len); free(t->val); free(t->text);
}

static int table_new(table_t *t, uint32_t rows, uint32_t cols, size_t n) {
    memset(t, 0, sizeof *t);
    size_t cells = (size_t)rows * cols;
    t->rows = rows; t->cols = cols;
    t->cap = n + 1;                 /* every cell gives one byte for its end */
    t->width = malloc(rows * sizeof *t->width);
    t->off = malloc(cells * sizeof *t->off);
    t->len = calloc(cells, sizeof *t->len);
    t->val = calloc(cells, sizeof *t->val);
    t->text = malloc(t->cap + 8);
    if (t->width && t->off && t->len && t->val && t->text) return 0;
    table_free(t);
    return -1;
}

typedef struct {
    int type, dec, pad, shift;
    uint32_t ref[2];                /* columns to compare with; cols if none */
    int law;                        /* 1: goes as arg[0] * arg[1], 2: as arg[0] / arg[1] */
    uint32_t arg[2];
} col_t;

typedef struct {
    cm_ac_t ac;
    cm_slot_t *slot;
    uint32_t   lines;
    int32_t    trust[256];
    int32_t    w[NSETS][NSEL][NIN];
    int32_t    wf[256][NSETS];
    cm_slot_t  rep[2][64];
    cm_slot_t  run[NCTX][256];
    uint16_t   apm[2][65536 / 16 * CM_APM_N];
    uint32_t  *mtab;
    int        mbits;
    /* "is it the cell expected?" */
    cm_slot_t  q[NQ][1 << QBITS];
    int32_t    qw[2][256][2 * NQ + 1];
    uint16_t   qapm[1024 * CM_APM_N];
    /* the model of the column at hand */
    cm_ols_t   ols;
} model_t;

static void model_free(model_t *m) {
    if (!m) return;
    free(m->slot); free(m->mtab); free(m);
}

static model_t *model_new(size_t n) {
    cm_init();
    model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->lines = 1u << 12;
    while (m->lines < 1u << 20 && m->lines < n) m->lines *= 2;
    m->mbits = 12;
    while (m->mbits < 20 && ((size_t)1 << m->mbits) < n) m->mbits++;
    m->slot = malloc((size_t)m->lines * 16 * sizeof(cm_slot_t));
    m->mtab = calloc((size_t)1 << m->mbits, sizeof(uint32_t));
    if (!m->slot || !m->mtab) { model_free(m); return NULL; }
    cm_slots_init(m->slot, (size_t)m->lines * 16);
    cm_slots_init(&m->rep[0][0], 2 * 64);
    cm_slots_init(&m->run[0][0], NCTX * 256);
    cm_slots_init(&m->q[0][0], (size_t)NQ << QBITS);
    for (int k = 0; k < 256; k++) m->trust[k] = (2 * k + 1) * 4096 / (2 * k + 4);
    for (int s = 0; s < NSETS; s++)
        for (int i = 0; i < NSEL; i++)
            for (int k = 0; k < NCTX; k++) m->w[s][i][k] = CM_W_ONE / 14;
    for (int i = 0; i < 256; i++)
        for (int s = 0; s < NSETS; s++) m->wf[i][s] = CM_W_ONE / NSETS;
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 256; i++)
            for (int k = 0; k < NQ; k++) m->qw[s][i][k] = CM_W_ONE / 4;
    cm_apm_init(m->apm[0], 4096);
    cm_apm_init(m->apm[1], 4096);
    cm_apm_init(m->qapm, 1024);
    return m;
}

/* One yes/no answer under NQ contexts. */
CM_HOT
static int code_expected(model_t *m, const uint32_t *ctx, int sel0, int sel1, int bit) {
    cm_slot_t *s[NQ];
    int32_t x[2 * NQ + 1];
    for (int k = 0; k < NQ; k++) {
        s[k] = &m->q[k][cm_hash(ctx[k], (uint32_t)k + 77) >> (32 - QBITS)];
        int t = m->trust[*s[k] & 255];
        x[k] = cm_slot_st(*s[k]) * t / 4096;
        x[NQ + k] = (((int32_t)(*s[k] >> 16) - 32768) / 64) * t / 4096;
    }
    x[2 * NQ] = 256;
    int32_t *w0 = m->qw[0][sel0], *w1 = m->qw[1][sel1];
    int o0 = cm_dot(x, w0, 2 * NQ + 1), o1 = cm_dot(x, w1, 2 * NQ + 1);
    int st = (o0 + o1) / 2, p = cm_squash(st);
    cm_apm_t a;
    int q = cm_apm_p(&a, m->qapm, st, (int)(ctx[0] & 1023));
    int pf = (p + q + 1) >> 1;
    if (pf < 1) pf = 1;
    if (pf > 65535) pf = 65535;
    bit = cm_ac_code(&m->ac, bit, (uint32_t)pf);
    int t = bit ? 65535 : 0;
    cm_train(w0, x, 2 * NQ + 1, (t - cm_squash(o0)) >> 2);
    cm_train(w1, x, 2 * NQ + 1, (t - cm_squash(o1)) >> 2);
    cm_apm_update(&a, bit, 6);
    for (int k = 0; k < NQ; k++) cm_slot_update(s[k], bit, k ? 250 : 60);
    return bit;
}

/* What is known about a cell before its bytes are coded. */
typedef struct {
    uint32_t col, row_key;
    const uint8_t *above, *side, *next;     /* cells to line up with */
    uint32_t nabove, nside, nnext;
    uint32_t habove, hside, hside2;         /* and their hashes */
    int      numeric, dec, padded;          /* padded: digits before the point, if fixed */
    int64_t  guess[3];                      /* as above, foreseen, by the law */
    int      spread[3];                     /* log2 of the usual error, times two */
} cell_t;

/* Where in a number the text has got to. */
typedef struct { int state, neg, ni, nd; int64_t v; } num_state_t;

CM_INLINE void num_step(num_state_t *s, int c) {
    if (is_digit(c)) {
        if (s->state == 0) s->state = 1;
        if (s->state == 3 || s->v >= VAL_MAX / 10) { s->state = 3; return; }
        s->v = s->v * 10 + (c - '0');
        if (s->state == 2) s->nd++; else s->ni++;
    } else if (s->state == 0) { if (c == '-') s->neg = 1; }
    else s->state = s->state == 1 && c == '.' ? 2 : 3;
}

/* What the guess g says about the next digit: how far it is from what has been
 * written so far, in quarters of that digit, and how sure that is. */
CM_INLINE uint32_t num_view(const num_state_t *s, int64_t g, int spread, const cell_t *c) {
    if (s->state == 3) return 1;
    uint64_t a = mag(g);
    int k;
    int64_t have;
    if (s->state == 2) {
        k = c->dec - s->nd - 1;
        if (k < 0) return 2;
    } else {
        int l = c->padded;
        if (!l) { uint64_t i = a / (uint64_t)P10[c->dec]; l = 1; while (l < 18 && i >= (uint64_t)P10[l]) l++; }
        k = c->dec + l - s->ni - 1;
        if (k < c->dec) return 3 + (uint32_t)(k + 1 == c->dec);
        if (k > 17) return 5;
    }
    have = s->v <= VAL_MAX / P10[k + 1] ? s->v * P10[k + 1] : VAL_MAX;
    int64_t d = (int64_t)a - have;
    if (s->state && s->neg != (g < 0)) d = -(int64_t)a - have;
    int64_t u = P10[k], f = d >= 12 * u || d <= -2 * u ? (d < 0 ? -8 : 48) : (d * 4 - (d < 0 ? u - 1 : 0)) / u;
    int e = spread / 2 - ilog2((uint64_t)u) + 5;
    e = e < 0 ? 0 : e > 9 ? 9 : e;
    return 16 + ((uint32_t)(f + 8) * 10 + (uint32_t)e) * 4 + (s->state == 0 ? 2u + (g < 0) : 0u);
}

CM_INLINE uint32_t text_hash(const uint8_t *s, size_t n) {
    uint32_t h = 0x9E3779B9u + (uint32_t)n;
    for (size_t i = 0; i < n; i++) h = (h ^ s[i]) * 0x01000193u + (h >> 15);
    return h;
}

CM_INLINE uint32_t *repeat_at(model_t *m, const uint8_t *buf, size_t i) {
    uint32_t a = buf[i - 1] | (uint32_t)buf[i - 2] << 8 | (uint32_t)buf[i - 3] << 16 | (uint32_t)buf[i - 4] << 24;
    return &m->mtab[cm_hash(a, buf[i - 5] | (uint32_t)buf[i - 6] << 8) >> (32 - m->mbits)];
}

/* The bytes of one cell, END included, appended to t->text. `src` is read when
 * encoding. Returns -1 when the room or the stream has run out. */
CM_HOT
static int code_cell(model_t *m, table_t *t, const cell_t *c, const uint8_t *src, uint32_t n) {
    uint8_t *buf = t->text;
    const int dec = m->ac.dec;
    const size_t start = t->pos;
    cm_slot_t *line[NCTX], *head[NCTX];
    uint32_t ctx[NCTX], prefix = 0, word = 0, mptr = 0, mlen = 0;
    num_state_t ns = {0, 0, 0, 0, 0};
    int same = 1, same_side = c->nside != 0;        /* so far like the cell above, like the one beside */

    for (size_t p = 0;; p++) {
        size_t i = t->pos;
        if (i >= t->cap) return -1;
#define B(k) (i >= (size_t)(k) ? (uint32_t)buf[i - (size_t)(k)] : 0u)
        uint32_t c4 = B(1) | B(2) << 8 | B(3) << 16 | B(4) << 24, c2 = B(5) | B(6) << 8;
        int c1 = (int)(c4 & 255);
        uint32_t up = p < c->nabove ? c->above[p] : END, up1 = p + 1 < c->nabove ? c->above[p + 1] : END;
        uint32_t si = p < c->nside ? c->side[p] : END, si1 = p + 1 < c->nside ? c->side[p + 1] : END;
        uint32_t nx = p < c->nnext ? c->next[p] : END;
        uint32_t v0 = 0, v1 = 0, v2 = 0, place = (uint32_t)(p < 31 ? p : 31);
        if (c->numeric) {
            v0 = num_view(&ns, c->guess[0], c->spread[0], c);
            v1 = num_view(&ns, c->guess[1], c->spread[1], c);
            v2 = num_view(&ns, c->guess[2], c->spread[2], c);
            place = (uint32_t)(ns.state * 32 + (ns.state == 2 ? ns.nd : ns.ni) % 32);
        }
        uint32_t cc = c->col * 0x10001u;
        uint32_t cx[NCTX] = {
            c4 & 0xFFFF, c4 & 0xFFFFFF, c4, cm_hash(c4, c2),
            cm_hash(prefix, cc), cm_hash(prefix, c->hside ^ cc), cm_hash(prefix, c->habove ^ cc),
            cm_hash(prefix, cm_hash(c->hside2, cc)),
            up | up1 << 8 | (uint32_t)same << 16 | (uint32_t)c1 << 17,
            word * 3 + (uint32_t)c1,
            si | si1 << 8 | (uint32_t)same_side << 16 | (uint32_t)c1 << 17,
            cm_hash(place << 8 | (uint32_t)c1, cc),
            nx | up << 8 | (uint32_t)same << 16 | place << 17,
            cm_hash(v0, cc), v1, cm_hash(v1, cc), v2,             /* NUMERIC and on */
        };
        for (int k = 0; k < NCTX; k++) ctx[k] = cm_hash(cx[k], (uint32_t)k * 0x3D4D51CBu + 5);

        if (!(mlen && mptr < i)) mlen = 0;
        if (i >= 6 && !mlen) {
            mptr = *repeat_at(m, buf, i);
            if (mptr) while (mlen < 400 && mlen < mptr && buf[mptr - 1 - mlen] == buf[i - 1 - mlen]) mlen++;
            if (mlen < 6) mlen = 0;
        }
        if (i >= 6) *repeat_at(m, buf, i) = (uint32_t)i;
        int want = mlen ? buf[mptr] : 0;
        int run = mlen == 0 ? 0 : mlen < 16 ? (int)mlen : mlen < 32 ? 16 + (int)(mlen - 16) / 4
                : mlen < 400 ? 20 + (int)(mlen - 32) / 16 : 43;

        int c0 = 1, byte = dec ? 0 : p < n ? src[p] : END;
        for (int b = 7; b >= 0; b--) {
            if (b == 7 || b == 3)
                for (int k = 0; k < NCTX; k++) {
                    uint32_t h = b == 7 ? ctx[k] : cm_hash(ctx[k], (uint32_t)c0);
                    line[k] = cm_line(m->slot, m->lines, h * 0x9E3779B1u >> 7, h);
                    if (b == 7) head[k] = line[k];
                }
            int node = b >= 4 ? c0 : (c0 & ((1 << (4 - 1 - b)) - 1)) | 1 << (3 - b);
            int32_t x[NIN];
            int sure = 0, rexp[NCTX];
            cm_slot_t *rslot[NCTX];
            for (int k = 0; k < NCTX; k++) {
                cm_slot_t s = line[k][node];
                int tr = m->trust[s & 255];
                x[k] = cm_slot_st(s) * tr / 4096;
                x[NCTX + k] = (((int32_t)(s >> 16) - 32768) / 64) * tr / 4096;
                uint32_t hd = head[k][0];
                int rb = (int)(hd & 255), rc = (int)(hd >> 8 & 255);
                x[2 * NCTX + k] = 0; rexp[k] = -1;
                if (rc && ((rb | 256) >> (b + 1)) == c0) {
                    rexp[k] = (rb >> b) & 1;
                    rslot[k] = &m->run[k][(rc > 31 ? 31 : rc) * 8 + b];
                    int v = cm_slot_st(*rslot[k]);
                    x[2 * NCTX + k] = rexp[k] ? v : -v;
                }
                sure += (s & 255) != 0 && k >= 4 && k <= 7;
            }
            int live = mlen && ((want | 256) >> (b + 1)) == c0;
            int eb = (want >> b) & 1;
            cm_slot_t *rs = &m->rep[0][run], *rn = &m->rep[1][live ? c1 >> 2 : 0];
            if (live) {
                int s1 = cm_slot_st(*rs), s2 = cm_slot_st(*rn);
                x[3 * NCTX] = eb ? s1 : -s1;
                x[3 * NCTX + 1] = eb ? s2 / 2 : -s2 / 2;
            } else x[3 * NCTX] = x[3 * NCTX + 1] = 0;
            x[3 * NCTX + 2] = 256;

            int sel[NSETS] = {
                c0 + (c->numeric ? 256 : 0), (int)(place & 127) * 8 + b, (live ? 1 + run : 0) * 8 + b,
                (sure * 2 + same) * 8 + b, (int)(c->col & 255) * 8 + b,
                (int)(c->numeric ? (v1 < 16 ? v1 : 16 + (v1 - 16) / 4 % 10 * 8 + (v1 - 16) / 40 % 8) : 200) * 8 + b,
            };
            int32_t o[NSETS], *w[NSETS];
            for (int s = 0; s < NSETS; s++) {
                w[s] = m->w[s][sel[s]];
                o[s] = cm_dot(x, w[s], NIN);
            }
            int32_t *wf = m->wf[c0];
            int st = cm_dot(o, wf, NSETS), pr = cm_squash(st);
            cm_apm_t a0, a1;
            int q0 = cm_apm_p(&a0, m->apm[0], st, (int)(cm_hash((uint32_t)c0 | (uint32_t)c1 << 8, 1) >> 20));
            int q1 = cm_apm_p(&a1, m->apm[1], st, (int)(cm_hash((uint32_t)c0 | v1 << 8, 2) >> 20));
            int pf = (2 * pr + q0 + q1 + 2) >> 2;
            if (pf < 1) pf = 1;
            if (pf > 65535) pf = 65535;

            int bit = cm_ac_code(&m->ac, (byte >> b) & 1, (uint32_t)pf);

            int tt = bit ? 65535 : 0;
            for (int s = 0; s < NSETS; s++) cm_train(w[s], x, NIN, (tt - cm_squash(o[s])) >> 1);
            cm_train(wf, o, NSETS, (tt - pr) >> 3);
            cm_apm_update(&a0, bit, 6);
            cm_apm_update(&a1, bit, 6);
            for (int k = 0; k < NCTX; k++) {
                cm_slot_update(&line[k][node], bit, k >= NUMERIC ? 250 : 30);
                if (rexp[k] >= 0) cm_slot_update(rslot[k], bit == rexp[k], 1000);
            }
            if (live) {
                cm_slot_update(rs, bit == eb, 250);
                cm_slot_update(rn, bit == eb, 250);
            }
            c0 = c0 * 2 + bit;
        }
        int got = c0 & 255;
        buf[i] = (uint8_t)got;
        for (int k = 0; k < NCTX; k++) cm_line_seen(head[k], (uint32_t)got);
        t->pos = i + 1;
        if (m->ac.overflow) return -1;
        if (mlen) {
            if (want == got) { mptr++; if (mlen < 65535) mlen++; }
            else mlen = 0;
        }
        if (got == END) return (int)(t->pos - 1 - start);
        prefix = (prefix ^ (uint32_t)got) * 0x2C9277B5u + 0x1234567u;
        same &= (uint32_t)got == up;
        same_side &= (uint32_t)got == si;
        word = (got >= 'a' && got <= 'z') || (got >= 'A' && got <= 'Z') || got >= 128
             ? (word + (uint32_t)(got | 32) + 1) * 0x2F0B4C47u : 0;
        num_step(&ns, got);
#undef B
    }
}

/* A cell that was the one expected: its text, without coding it. */
static int copy_cell(model_t *m, table_t *t, const uint8_t *s, uint32_t n) {
    if (n + 1 > t->cap - t->pos) return -1;
    memmove(t->text + t->pos, s, n);
    t->text[t->pos + n] = END;
    for (size_t i = t->pos; i < t->pos + n + 1; i++) if (i >= 6) *repeat_at(m, t->text, i) = (uint32_t)i;
    t->pos += n + 1;
    return 0;
}

/* `bits` plain bits, for the few numbers that describe a column. */
static uint32_t code_plain(model_t *m, uint32_t v, int bits) {
    uint32_t r = 0;
    for (int b = bits - 1; b >= 0; b--) r = r * 2 + (uint32_t)cm_ac_code(&m->ac, (int)(v >> b & 1), 32768);
    return r;
}

CM_INLINE int32_t squeeze(int64_t v, int shift) {
    v = v < 0 ? -(int64_t)(mag(v) >> shift) : v >> shift;
    return (int32_t)(v > 1 << 20 ? 1 << 20 : v < -(1 << 20) ? -(1 << 20) : v);
}

static int get_val(const uint8_t *s, uint32_t n, const col_t *k, int64_t *v) {
    if (k->type == T_NUM) return read_num(s, n, k->dec, v, NULL);
    return IS_TIME(k->type) ? read_time(s, n, k->type, k->dec, v) : 0;
}

/* Rows 1 and on of one column. `src`, `slen`: where in `in` its cells are, when
 * encoding. */
static int code_column(model_t *m, table_t *t, uint32_t c, const col_t *cols,
                       const uint8_t *in, const uint32_t *src, const uint32_t *slen) {
    const int dec = m->ac.dec;
    const col_t *k = &cols[c];
    const uint32_t r1 = k->ref[0], r2 = k->ref[1];
    const int s1 = r1 < t->cols ? cols[r1].shift : 0, s2 = r2 < t->cols ? cols[r2].shift : 0;
    uint32_t last = 0;                          /* the row above that has this cell */
    int have = t->width[0] > c;
    int64_t v1 = 0, v2 = 0, v3 = 0, step = 0;   /* the last values, and the usual step */
    law_t law = {{0, 0, 0}, 0};
    int votes = 0, err[3] = {0, 0, 0};          /* log2 of the usual error, times 32 */
    uint32_t hist = 0, run = 0;
    int hit_above = 0, hit_next = 0;            /* how often each would have been right */
    int64_t mean = 0;
    memset(&m->ols, 0, sizeof m->ols);
    m->ols.n = NOLS;
    if (have) { get_val(t->text + t->off[AT(t, 0, c)], t->len[AT(t, 0, c)], k, &v1); v2 = v3 = mean = v1; }
    t->val[AT(t, 0, c)] = v1;

    for (uint32_t r = 1; r < t->rows; r++) {
        size_t at = AT(t, r, c);
        if (t->width[r] <= c) { t->val[at] = v1; continue; }
        cell_t q;
        memset(&q, 0, sizeof q);
        q.col = c + 1;
        q.above = have ? t->text + t->off[AT(t, last, c)] : NULL;
        q.nabove = have ? t->len[AT(t, last, c)] : 0;
        q.habove = text_hash(q.above, q.nabove);
        uint32_t moved = 0, moved2 = 0, same_as_side = 0;
#define CELL(row, col) (t->text + t->off[AT(t, row, col)])
#define CLEN(row, col) (t->len[AT(t, row, col)])
#define SAME(row, col) (t->width[(row) - 1] > (col) && CLEN(row, col) == CLEN((row) - 1, col) && \
                        !memcmp(CELL(row, col), CELL((row) - 1, col), CLEN(row, col)))
        if (r1 < t->cols) {
            q.side = CELL(r, r1); q.nside = CLEN(r, r1);
            q.hside = text_hash(q.side, q.nside);
            moved = SAME(r, r1) ? 1 : 2;
            same_as_side = t->width[last] > r1 && q.nabove == CLEN(last, r1) && have &&
                           !memcmp(q.above, CELL(last, r1), q.nabove);
        }
        if (r2 < t->cols) {
            q.hside2 = text_hash(CELL(r, r2), CLEN(r, r2));
            moved2 = SAME(r, r2) ? 1 : 2;
        }

        /* what the numbers suggest */
        int32_t x[NOLS] = {0};
        uint8_t nxt[GUESS + 32];
        int nn = 0;
        if (k->type != T_TEXT) {
            const int sh = k->shift;
            x[0] = squeeze(v1 - v2, sh); x[1] = squeeze(v2 - v3, sh);
            x[2] = squeeze(mean - v1, sh);
#define DV(row, col) (t->val[AT(t, row, col)] - t->val[AT(t, (row) - 1, col)])
            if (r1 < t->cols) {
                x[3] = squeeze(DV(r, r1), s1);
                x[4] = r > 1 ? squeeze(DV(r - 1, r1), s1) : 0;
                x[5] = r + 1 < t->rows ? squeeze(DV(r + 1, r1), s1) : 0;
            }
            if (r2 < t->cols) {
                x[6] = squeeze(DV(r, r2), s2);
                x[7] = r > 1 ? squeeze(DV(r - 1, r2), s2) : 0;
            }
            if (t->day && r > t->day) {
                x[8] = squeeze(DV(r - t->day, c), sh);
                x[9] = squeeze(t->val[at - (size_t)t->day * t->cols] - v1, sh);
            }
            q.guess[0] = v1;
            int64_t d = cm_ols_predict(&m->ols, x), lim = VAL_MAX >> sh;
            d = d < 0 ? -(-d / 16) : d / 16;
            d = d > lim ? lim : d < -lim ? -lim : d;
            q.guess[1] = v1 + d * ((int64_t)1 << sh);
            q.guess[2] = k->law && law.known ? flo_int(flo_mul(law.k, law_apply(k->law, t->val[AT(t, r, k->arg[0])],
                                                                                 t->val[AT(t, r, k->arg[1])]))) : q.guess[1];
            for (int i = 0; i < 3; i++) {
                if (q.guess[i] > VAL_MAX || q.guess[i] < -VAL_MAX) q.guess[i] = v1;
                q.spread[i] = err[i] / 16;
            }
            if (k->type == T_NUM) {
                q.numeric = 1; q.dec = k->dec;
                /* a leading zero says that the width is fixed */
                uint32_t i = 0, j;
                while (i < q.nabove && !is_digit(q.above[i])) i++;
                for (j = i; j < q.nabove && is_digit(q.above[j]); j++) {}
                if (j > i + 1 && q.above[i] == '0') q.padded = (int)(j - i > 18 ? 18 : j - i);
            }
            if (have && step) {
                if (IS_TIME(k->type)) nn = write_time(q.above, q.nabove, k->type, k->dec, k->pad, v1 + step, nxt);
                else if (k->dec == 0 && v1 + step >= 0 && q.nabove && q.nabove < 19 && is_digit(q.above[0]) &&
                         is_digit(q.above[q.nabove - 1])) nn = put_group(nxt, 0, v1 + step, q.padded);
            }
        }
        q.next = nxt; q.nnext = (uint32_t)nn;

        /* as expected? */
        int by_step = nn && hit_next >= hit_above, hit = 0;
        const uint8_t *e = by_step ? nxt : q.above;
        uint32_t en = by_step ? (uint32_t)nn : q.nabove;
        const uint8_t *s = dec ? NULL : in + src[at];
        uint32_t sn = dec ? 0 : slen[at];
        if (have) {
            uint32_t rb = run < 4 ? run : 3 + (uint32_t)ilog2(run);
            uint32_t base = (c + 1) << 1 | (uint32_t)by_step, side = moved | moved2 << 2 | same_as_side << 4;
            uint32_t cx[NQ] = {
                cm_hash(base, hist & 15), cm_hash(base, hist & 255), side << 8 | (hist & 3) << 1 | (uint32_t)by_step,
                cm_hash(base, side << 8 | (hist & 3)), cm_hash(base, rb), cm_hash(base, q.habove),
                cm_hash(base, q.hside ^ 0x55u), cm_hash(q.habove, q.hside), rb << 8 | side << 1 | (uint32_t)by_step,
            };
            hit = code_expected(m, cx, (int)((c & 127) << 1 | (uint32_t)by_step), (int)(side << 3 | (hist & 7)),
                                !dec && sn == en && !memcmp(s, e, en));
            if (m->ac.overflow) return -1;
        }
        hist = hist << 1 | (uint32_t)hit;
        run = hit ? run + 1 : 0;
        t->off[at] = (uint32_t)t->pos;
        if (hit) {
            if (copy_cell(m, t, e, en)) return -1;
            t->len[at] = en;
        } else {
            int got = code_cell(m, t, &q, s, sn);
            if (got < 0) return -1;
            t->len[at] = (uint32_t)got;
        }

        /* learn from it */
        const uint8_t *z = t->text + t->off[at];
        uint32_t zn = t->len[at];
        int was_above = have && zn == q.nabove && !memcmp(z, q.above, zn);
        int was_next = nn && zn == (uint32_t)nn && !memcmp(z, nxt, zn);
        hit_above += ((was_above ? 65536 : 0) - hit_above) / 16;
        hit_next += ((was_next ? 65536 : 0) - hit_next) / 16;
        int64_t v;
        if (k->type != T_TEXT && get_val(z, zn, k, &v)) {
            if (k->law) law_learn(&law, law_apply(k->law, t->val[AT(t, r, k->arg[0])], t->val[AT(t, r, k->arg[1])]), v);
            for (int i = 0; i < 3; i++)
                err[i] += ((ilog2(mag(v - q.guess[i])) + 1) * 32 - err[i]) / 8;
            cm_ols_add(&m->ols, x, squeeze(v - v1, k->shift), 7);
            if (++m->ols.tick % 8 == 0 || m->ols.tick < 32) cm_ols_solve(&m->ols, 12);
            if (v - v1 == step) votes += votes < 8;
            else if (votes) votes--;
            else step = v - v1;
            v3 = v2; v2 = v1; v1 = v;
            mean += (v - mean) / 32;
        }
        t->val[at] = v1;
        last = r; have = 1;
    }
    return 0;
}

/* ---------------- shape of the file ---------------- */

/* Calls back for nothing: walks one row and counts, or notes, its cells. Beyond
 * `cols` cells the rest of the row belongs to the last one. */
static uint32_t cut_row(const uint8_t *in, size_t from, size_t end, int sep, uint32_t cols,
                        uint32_t *cell, uint32_t *len) {
    uint32_t c = 0;
    int quoted = 0;
    size_t a = from;
    for (size_t i = from; i <= end; i++) {
        if (i < end) {
            if (in[i] == '"') { quoted ^= 1; continue; }
            if (in[i] != sep || quoted || c + 1 >= cols) continue;
        }
        if (cell) { cell[c] = (uint32_t)a; len[c] = (uint32_t)(i - a); }
        c++; a = i + 1;
    }
    return c;
}

/* The separator and the number of columns that most rows agree on. */
static int shape(const uint8_t *in, size_t n, int *sep_out, uint32_t *cols_out, int *numbers) {
    static const uint8_t seps[4] = {',', ';', '\t', '|'};
    enum { LOOK = 1 << 18 };
    size_t end = n < LOOK ? n : LOOK, best = 0;
    for (int s = 0; s < 4; s++) {
        /* a majority vote, then a count */
        uint32_t cols = 0, rows = 0;
        size_t votes = 0, agree = 0;
        for (int pass = 0; pass < 2; pass++) {
            rows = 0;
            for (size_t a = 0; a < end;) {
                const uint8_t *z = memchr(in + a, END, n - a);
                size_t e = z ? (size_t)(z - in) : n;
                uint32_t c = cut_row(in, a, e, seps[s], MAX_COLS + 1, NULL, NULL);
                if (pass) agree += c == cols;
                else if (votes == 0) { cols = c; votes = 1; }
                else if (c == cols) votes++;
                else votes--;
                rows++;
                a = e + 1;
            }
        }
        if (cols < 2 || cols > MAX_COLS || rows < 8 || agree * 10 < (size_t)rows * 9) continue;
        if (agree * cols > best) { best = agree * cols; *sep_out = seps[s]; *cols_out = cols; }
    }
    if (!best) return 0;
    /* how much of it begins like a number? */
    size_t num = 0, all = 0;
    int fresh = 1;
    for (size_t i = 0; i < end; i++) {
        if (in[i] == *sep_out || in[i] == END) { fresh = 1; continue; }
        if (!fresh || in[i] == '"') continue;
        fresh = 0; all++;
        num += is_digit(in[i]) || in[i] == '-' || in[i] == '+' || in[i] == '.';
    }
    *numbers = num * 2 >= all;
    return 1;
}

int csv_probe(const uint8_t *in, size_t n) {
    int sep, numbers;
    uint32_t cols;
    return shape(in, n, &sep, &cols, &numbers) ? 1 + numbers : 0;
}

/* ---------------- describing columns (encoder only) ---------------- */

static void describe(const table_t *t, uint32_t c, const uint8_t *in, const uint32_t *cell, const uint32_t *len, col_t *k) {
    uint32_t filled = 0, count[NTYPES] = {0}, decs[41] = {0}, bare = 0;
    memset(k, 0, sizeof *k);
    k->ref[0] = k->ref[1] = t->cols;
    uint32_t stride = t->rows / 4096 + 1;
    for (uint32_t r = 1; r < t->rows; r += stride) {
        size_t at = AT(t, r, c);
        int64_t v;
        int d = 0;
        if (t->width[r] <= c || !len[at]) continue;
        filled++;
        if (read_num(in + cell[at], len[at], 0, &v, &d)) { count[T_NUM]++; decs[d > 40 ? 40 : d]++; }
        for (int y = T_YMD; y < NTYPES; y++) count[y] += (uint32_t)read_time(in + cell[at], len[at], y, 0, &v);
        groups_t g;
        find_groups(in + cell[at], len[at], &g);
        for (int i = 0; i < g.n && i < 4; i++) bare += g.len[i] == 1;
    }
    if (!filled) return;
    int best = T_NUM;
    for (int y = T_YMD; y < NTYPES; y++) if (count[y] * 10 >= filled * 9 && (best == T_NUM || count[y] > count[best])) best = y;
    if (count[best] * 2 < filled) return;
    k->type = best;
    k->pad = !bare;
    if (best == T_NUM) {
        uint32_t sum = 0;
        int d = 0;
        for (; d < MAX_DEC; d++) if ((sum += decs[d]) * 50 >= count[T_NUM] * 49) break;
        /* leave room for the digits before the point */
        uint32_t fits = 0;
        for (;; d--) {
            fits = 0;
            for (uint32_t r = 1; r < t->rows; r += stride) {
                int64_t v;
                if (t->width[r] > c) fits += (uint32_t)read_num(in + cell[AT(t, r, c)], len[AT(t, r, c)], d, &v, NULL);
            }
            if (d == 0 || fits * 50 >= count[T_NUM] * 49) break;
        }
        k->dec = d;
    } else {
        /* a fraction of a second, if there is one */
        for (uint32_t r = 1; r < t->rows; r++) {
            groups_t g;
            if (t->width[r] <= c || !len[AT(t, r, c)]) continue;
            find_groups(in + cell[AT(t, r, c)], len[AT(t, r, c)], &g);
            int i = best == T_COMPACT ? 4 : 6;
            if (g.n > i && g.len[i] <= 6 && g.at[i] > 0 && in[cell[AT(t, r, c)] + (uint32_t)g.at[i] - 1] == '.') k->dec = g.len[i];
            break;
        }
    }
}

/* How a column moves, one small number a row, for finding those that move
 * together. */
static void movement(const table_t *t, uint32_t c, const uint8_t *in, const uint32_t *cell, const uint32_t *len,
                     col_t *k, int8_t *mv, uint32_t nmv, uint32_t stride) {
    uint32_t bits[64] = {0}, all = 0;
    for (uint32_t i = 0; i < nmv; i++) {
        uint32_t r = 2 + i * stride;
        size_t a = AT(t, r, c), b = AT(t, r - 1, c);
        int64_t v, u;
        mv[i] = 0;
        if (t->width[r] <= c || t->width[r - 1] <= c) continue;
        if (k->type != T_TEXT && get_val(in + cell[a], len[a], k, &v) && get_val(in + cell[b], len[b], k, &u)) {
            mv[i] = (int8_t)(num_qsgn(v - u) - 128 > 127 ? 127 : num_qsgn(v - u) - 128);
            bits[ilog2(mag(v - u)) + 1]++; all++;
        } else if (len[a] != len[b] || memcmp(in + cell[a], in + cell[b], len[a])) mv[i] = 20;
    }
    /* so that all but the rarest steps keep their full precision or 20 bits */
    uint32_t sum = 0;
    int b = 0;
    for (; b < 63 && all; b++) if ((sum += bits[b]) * 50 >= all * 49) break;
    k->shift = b > 20 ? b - 20 : 0;
}

static void find_refs(uint32_t cols, const int8_t *mv, uint32_t nmv, uint32_t c, col_t *k) {
    uint64_t best[2] = {0, 0};
    const int8_t *a = mv + (size_t)c * nmv;
    if (c) k->ref[0] = c - 1;
    if (c > 1) k->ref[1] = c - 2;
    (void)cols;
    for (uint32_t j = c; j-- > 0;) {
        const int8_t *b = mv + (size_t)j * nmv;
        int32_t ab = 0, bb = 0;
        for (uint32_t i = 0; i < nmv; i++) { ab += a[i] * b[i]; bb += b[i] * b[i]; }
        if (!bb) continue;
        uint64_t s = (uint64_t)((int64_t)ab * ab) / (uint64_t)bb;
        if (s > best[0]) { best[1] = best[0]; k->ref[1] = k->ref[0]; best[0] = s; k->ref[0] = j; }
        else if (s > best[1]) { best[1] = s; k->ref[1] = j; }
    }
    if (c > 1 && k->ref[1] == k->ref[0]) k->ref[1] = k->ref[0] == c - 1 ? c - 2 : c - 1;
}

/* Is this column the product or the quotient of two before it? `val` holds the
 * numbers of the sampled rows, a column after the other. */
static void find_law(const int64_t *val, uint32_t nr, uint32_t c, const col_t *cols, col_t *k) {
    enum { NEAR = 16 };
    uint32_t pick[NEAR], np = 0;
    if (k->type != T_NUM || nr < 16) return;
    for (uint32_t j = c; j-- > 0 && np < NEAR;) if (cols[j].type == T_NUM) pick[np++] = j;
    const int64_t *v = val + (size_t)c * nr;
    uint32_t plain = 0;
    for (uint32_t r = 1; r < nr; r++) plain += (uint32_t)ilog2(mag(v[r] - v[r - 1])) + 1;
    uint32_t best = plain > nr ? plain - nr : 0;             /* has to save a bit a cell */
    for (uint32_t i = 0; i < np; i++)
        for (uint32_t j = 0; j < np; j++)
            for (int law = j > i ? 1 : 2; law < 3; law++) {
                if (i == j) continue;
                const int64_t *a = val + (size_t)pick[i] * nr, *b = val + (size_t)pick[j] * nr;
                law_t l = {{0, 0, 0}, 0};
                uint32_t sum = 0;
                for (uint32_t r = 0; r < nr && sum < best; r++) {
                    flo_t x = law_apply(law, a[r], b[r]);
                    if (r) sum += (uint32_t)ilog2(mag(v[r] - (l.known ? flo_int(flo_mul(l.k, x)) : v[r - 1]))) + 1;
                    law_learn(&l, x, v[r]);
                }
                if (sum < best) { best = sum; k->law = law; k->arg[0] = pick[i]; k->arg[1] = pick[j]; }
            }
}

/* By the clock in the first column that has one: the usual step, by majority. */
static uint32_t rows_per_day(const table_t *t, const uint8_t *in, const uint32_t *cell, const uint32_t *len, const col_t *k) {
    for (uint32_t c = 0; c < t->cols; c++) {
        if (!IS_TIME(k[c].type)) continue;
        int64_t v, last = 0, step = 0;
        int votes = 0;
        for (uint32_t r = 1; r < t->rows; r++) {
            size_t at = AT(t, r, c);
            if (t->width[r] <= c || !get_val(in + cell[at], len[at], &k[c], &v)) continue;
            if (v - last == step) votes++;
            else if (votes) votes--;
            else step = v - last;
            last = v;
        }
        if (step <= 0) return 0;
        int64_t n = 86400 * P10[k[c].dec] / step;
        return n >= 8 && n < 65536 && n * 2 < t->rows ? (uint32_t)n : 0;
    }
    return 0;
}

/* ---------------- both directions ---------------- */

/* Everything after the header. `in`, `src` and `slen` are NULL when decoding. */
static int code_table(model_t *m, table_t *t, col_t *cols, const uint8_t *in, const uint32_t *src, const uint32_t *slen) {
    const int dec = m->ac.dec;
    cm_slot_t shorter[2] = {CM_SLOT_INIT, CM_SLOT_INIT};
    size_t cells = 0;
    int was = 0;
    for (uint32_t r = 0; r < t->rows; r++) {
        uint32_t p = shorter[was] >> 16;
        int bit = cm_ac_code(&m->ac, !dec && t->width[r] < t->cols, p < 1 ? 1 : p);
        cm_slot_update(&shorter[was], bit, 1000);
        was = bit;
        uint32_t w = bit ? code_plain(m, t->width[r], 12) : t->cols;
        if (w < 1 || w > t->cols || m->ac.overflow) return -1;
        t->width[r] = (uint16_t)w;
        cells += w;
    }
    if (cells > t->cap) return -1;
    t->day = code_plain(m, t->day, 16);
    /* the first row, which usually names the columns */
    for (uint32_t c = 0; c < t->width[0]; c++) {
        cell_t q;
        memset(&q, 0, sizeof q);
        if (c) { q.above = t->text + t->off[c - 1]; q.nabove = t->len[c - 1]; }
        q.habove = text_hash(q.above, q.nabove);
        t->off[c] = (uint32_t)t->pos;
        int got = code_cell(m, t, &q, dec ? NULL : in + src[c], dec ? 0 : slen[c]);
        if (got < 0) return -1;
        t->len[c] = (uint32_t)got;
    }
    for (uint32_t c = 0; c < t->cols; c++) {
        col_t *k = &cols[c];
        k->type = (int)code_plain(m, (uint32_t)k->type, 3);
        k->dec = (int)code_plain(m, (uint32_t)k->dec, 4);
        k->pad = (int)code_plain(m, (uint32_t)k->pad, 1);
        k->shift = (int)code_plain(m, (uint32_t)k->shift, 6);
        if (k->shift > SHIFT_MAX) return -1;
        if (k->type >= NTYPES || (IS_TIME(k->type) && k->dec > 6)) return -1;
        for (int i = 0; i < 2; i++) {
            if (c > (uint32_t)i) k->ref[i] = code_plain(m, k->ref[i], 12);
            else k->ref[i] = t->cols;
            if (c > (uint32_t)i && k->ref[i] >= c) return -1;
        }
        k->law = (int)code_plain(m, (uint32_t)k->law, 2);
        if (k->law > 2) return -1;
        for (int i = 0; k->law && i < 2; i++)
            if ((k->arg[i] = code_plain(m, k->arg[i], 12)) >= c) return -1;
        if (code_column(m, t, c, cols, in, src, slen)) return -1;
    }
    return m->ac.overflow ? -1 : 0;
}

size_t csv_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    int sep = 0, numbers;
    uint32_t cols = 0, rows = 0;
    if (cap < HDR || n > UINT32_MAX / 2 || !shape(in, n, &sep, &cols, &numbers)) return 0;
    for (const uint8_t *p = in, *e; p < in + n; p = e + 1) {
        rows++;
        if (!(e = memchr(p, END, (size_t)(in + n - p)))) break;
    }
    int open = in[n - 1] != END;                   /* the last row has no line feed */
    size_t cells = (size_t)rows * cols, r = 0;
    if (rows < 8 || cells > max_cells(n)) return 0;

    table_t t;
    if (table_new(&t, rows, cols, n)) return 0;
    uint32_t *src = malloc(cells * sizeof *src);
    uint32_t *slen = calloc(cells, sizeof *slen);
    col_t *k = calloc(cols, sizeof *k);
    uint32_t stride = rows / 2048 + 1, nmv = rows > 2 ? (rows - 2 + stride - 1) / stride : 0;
    int8_t *mv = malloc((size_t)cols * nmv + 1);
    model_t *m = model_new(n);
    if (src && slen && k && mv && m) {
        size_t a = 0;
        for (uint32_t i = 0; i < rows; i++) {
            const uint8_t *z = memchr(in + a, END, n - a);
            size_t e = z ? (size_t)(z - in) : n;
            t.width[i] = (uint16_t)cut_row(in, a, e, sep, cols, src + AT(&t, i, 0), slen + AT(&t, i, 0));
            a = e + 1;
        }
        for (uint32_t c = 0; c < cols; c++) {
            describe(&t, c, in, src, slen, &k[c]);
            movement(&t, c, in, src, slen, &k[c], mv + (size_t)c * nmv, nmv, stride);
            find_refs(cols, mv, nmv, c, &k[c]);
        }
        /* a stretch from the middle, where a plant is likelier to be running */
        uint32_t nr = rows < 257 ? rows - 1 : 256, r0 = (rows - nr + 1) / 2;
        int64_t *val = calloc((size_t)cols * nr, sizeof *val);
        for (uint32_t c = 0; c < cols && val; c++) {
            int64_t v = 0;
            for (uint32_t i = 0; i < nr; i++) {
                size_t at = AT(&t, r0 + i, c);
                if (t.width[r0 + i] > c) (void)get_val(in + src[at], slen[at], &k[c], &v);
                val[(size_t)c * nr + i] = v;
            }
            find_law(val, nr, c, k, &k[c]);
        }
        free(val);
        t.day = rows_per_day(&t, in, src, slen, k);
        out[0] = (uint8_t)sep; out[1] = (uint8_t)open;
        for (int i = 0; i < 4; i++) out[2 + i] = (uint8_t)(rows >> (8 * i));
        out[6] = (uint8_t)cols; out[7] = (uint8_t)(cols >> 8);
        cm_enc_init(&m->ac, out + HDR, cap - HDR);
        if (!code_table(m, &t, k, in, src, slen)) r = cm_enc_flush(&m->ac);
        if (r) r += HDR;
    }
    model_free(m); free(mv); free(k); free(slen); free(src);
    table_free(&t);
    return r;
}

int csv_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n) {
    if (inlen < HDR) return -1;
    uint32_t rows = in[2] | (uint32_t)in[3] << 8 | (uint32_t)in[4] << 16 | (uint32_t)in[5] << 24;
    uint32_t cols = in[6] | (uint32_t)in[7] << 8;
    int sep = in[0], open = in[1];
    if (rows < 1 || cols < 2 || cols > MAX_COLS || open > 1 || (uint64_t)rows * cols > max_cells(n)) return -1;
    table_t t;
    if (table_new(&t, rows, cols, n)) return -1;
    col_t *k = calloc(cols, sizeof *k);
    model_t *m = model_new(n);
    int rc = -1;
    if (k && m) {
        cm_dec_init(&m->ac, in + HDR, inlen - HDR);
        rc = code_table(m, &t, k, NULL, NULL, NULL);
        /* every cell brought one END, and every separator and line feed is one */
        if (t.pos != n + (size_t)open) rc = -1;
    }
    if (!rc) {
        size_t w = 0;
        for (uint32_t r = 0; r < rows; r++)
            for (uint32_t c = 0; c < t.width[r]; c++) {
                size_t at = AT(&t, r, c);
                memcpy(out + w, t.text + t.off[at], t.len[at]);
                w += t.len[at];
                if (w < n) out[w++] = (uint8_t)(c + 1 < t.width[r] ? sep : END);
            }
    }
    model_free(m); free(k);
    table_free(&t);
    return rc;
}
