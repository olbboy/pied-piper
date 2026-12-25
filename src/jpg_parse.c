/* jpg_parse.c — see jpg_parse.h. */
#include "jpg_parse.h"
#include <stdlib.h>
#include <string.h>

const uint8_t jpg_zigzag[80] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63,
};

void jpg_put(jpg_buf_t *b, const uint8_t *p, size_t n) {
    if (b->bad || !n) return;
    if (n > b->cap - b->n) {
        size_t c = b->cap * 2 > b->n + n ? b->cap * 2 : b->n + n + 256;
        uint8_t *q = realloc(b->p, c);
        if (!q) { b->bad = 1; return; }
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
}

void jpg_put_num(jpg_buf_t *b, uint64_t v) {
    uint8_t t[10];
    int k = 0;
    while (v >= 128) { t[k++] = (uint8_t)(v | 128); v >>= 7; }
    t[k++] = (uint8_t)v;
    jpg_put(b, t, (size_t)k);
}

int jpg_get_num(const uint8_t **p, const uint8_t *end, uint64_t *v) {
    uint64_t r = 0;
    for (int s = 0; s < 63; s += 7) {
        if (*p >= end) return -1;
        uint8_t b = *(*p)++;
        r |= (uint64_t)(b & 127) << s;
        if (b < 128) { *v = r; return 0; }
    }
    return -1;
}

/* ---------------- segments ---------------- */

static int huff_build(jpg_huff_t *t, const uint8_t *cnt, const uint8_t *sym, int n) {
    memset(t, 0, sizeof *t);
    memcpy(t->sym, sym, (size_t)n);
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        t->delta[l] = k - code;
        for (int i = 0; i < cnt[l - 1]; i++, k++, code++) {
            if (code >= 1 << l) return -1;
            if (t->len[sym[k]]) return -1;           /* a symbol twice: not invertible */
            t->code[sym[k]] = (uint16_t)code;
            t->len[sym[k]] = (uint8_t)l;
            if (l <= 9)
                for (int f = 0; f < 1 << (9 - l); f++)
                    t->fast[(code << (9 - l)) + f] = (uint16_t)(l << 8 | sym[k]);
        }
        t->maxcode[l] = code << (16 - l);
        code <<= 1;
    }
    t->maxcode[17] = 1 << 30;
    t->ok = 1;
    return 0;
}

static int read_frame(jpg_t *j, int marker, const uint8_t *s, size_t n) {
    if (j->sof || n < 6 || s[0] != 8) return -1;
    j->sof = marker; j->prog = marker == 0xC2;
    j->h = s[1] << 8 | s[2]; j->w = s[3] << 8 | s[4]; j->nc = s[5];
    if (!j->h || !j->w || j->nc < 1 || j->nc > 4 || n != 6 + 3 * (size_t)j->nc) return -1;
    j->hmax = j->vmax = 1;
    for (int i = 0; i < j->nc; i++) {
        jpg_comp_t *c = &j->c[i];
        c->id = s[6 + 3 * i]; c->h = s[7 + 3 * i] >> 4; c->v = s[7 + 3 * i] & 15; c->tq = s[8 + 3 * i];
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4 || c->tq > 3) return -1;
        if (c->h > j->hmax) j->hmax = c->h;
        if (c->v > j->vmax) j->vmax = c->v;
    }
    j->mx = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
    j->my = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
    for (int i = 0; i < j->nc; i++) {
        jpg_comp_t *c = &j->c[i];
        c->bw = j->mx * c->h; c->bh = j->my * c->v;
        c->nw = ((j->w * c->h + j->hmax - 1) / j->hmax + 7) / 8;
        c->nh = ((j->h * c->v + j->vmax - 1) / j->vmax + 7) / 8;
    }
    return 0;
}

/* One marker segment, `s` pointing past its length. 0: carry on. 1: a scan
 * starts here. -1: not something this reader understands. */
static int read_segment(jpg_t *j, int marker, const uint8_t *s, size_t n) {
    switch (marker) {
    case 0xC4:                                       /* Huffman tables */
        while (n) {
            if (n < 17 || (s[0] & 15) > 3 || s[0] >> 4 > 1) return -1;
            int total = 0;
            for (int i = 0; i < 16; i++) total += s[1 + i];
            if (total > 256 || n < 17 + (size_t)total) return -1;
            jpg_huff_t *t = s[0] >> 4 ? &j->ac[s[0] & 15] : &j->dc[s[0] & 15];
            if (huff_build(t, s + 1, s + 17, total)) return -1;
            s += 17 + total; n -= 17 + (size_t)total;
        }
        return 0;
    case 0xDB:                                       /* quantisers */
        while (n) {
            int wide = s[0] >> 4, id = s[0] & 15;
            size_t need = 1 + 64 * (size_t)(wide + 1);
            if (wide > 1 || id > 3 || n < need) return -1;
            for (int i = 0; i < 64; i++)
                j->qt[id][jpg_zigzag[i]] = wide ? (uint16_t)(s[1 + 2 * i] << 8 | s[2 + 2 * i]) : s[1 + i];
            j->qok[id] = 1;
            s += need; n -= need;
        }
        return 0;
    case 0xDD:
        if (n != 2) return -1;
        j->ri = s[0] << 8 | s[1];
        return 0;
    case 0xC0: case 0xC1: case 0xC2:
        return read_frame(j, marker, s, n);
    case 0xDA: {
        if (!j->sof || n < 1) return -1;
        j->ns = s[0];
        if (j->ns < 1 || j->ns > j->nc || n != 4 + 2 * (size_t)j->ns) return -1;
        int units = 0;
        for (int i = 0; i < j->ns; i++) {
            int k = 0;
            while (k < j->nc && j->c[k].id != s[1 + 2 * i]) k++;
            if (k == j->nc) return -1;
            for (int p = 0; p < i; p++) if (j->sc[p] == k) return -1;
            j->sc[i] = k; j->td[i] = s[2 + 2 * i] >> 4; j->ta[i] = s[2 + 2 * i] & 15;
            if (j->td[i] > 3 || j->ta[i] > 3) return -1;
            jpg_comp_t *c = &j->c[k];
            units += c->h * c->v;
            if (!c->hasq && j->qok[c->tq]) { memcpy(c->q, j->qt[c->tq], sizeof c->q); c->hasq = 1; }
        }
        if (j->ns > 1 && units > 10) return -1;
        const uint8_t *e = s + 1 + 2 * j->ns;
        j->ss = e[0]; j->se = e[1]; j->ah = e[2] >> 4; j->al = e[2] & 15;
        if (j->prog) {
            if (j->ss > j->se || j->se > 63 || j->al > 13 || j->ah > 13) return -1;
            if (j->ss == 0 ? j->se != 0 : j->ns != 1) return -1;
            if (j->ah && j->ah != j->al + 1) return -1;
        } else if (j->ss != 0 || j->se != 63 || j->ah || j->al) return -1;
        return 1;
    }
    }
    if (marker >= 0xC3 && marker <= 0xCF && marker != 0xC8) return -1;  /* other processes */
    if (marker == 0xDC || marker == 0xDE || marker == 0xDF) return -1;
    return 0;
}

/* Next marker at *at. Returns its code with the segment in s, n and *at moved
 * past it, or -1 if there is none. Fill bytes in front are allowed. */
static int next_marker(const uint8_t *in, size_t len, size_t *at, const uint8_t **s, size_t *n) {
    size_t p = *at;
    if (p + 2 > len || in[p] != 0xFF) return -1;
    while (p < len && in[p] == 0xFF) p++;
    if (p >= len) return -1;
    int m = in[p++];
    *s = in + p; *n = 0;
    if (m == 0xD8 || m == 0xD9 || m == 0x01) { *at = p; return m; }
    if (m == 0 || (m >= 0xD0 && m <= 0xD7)) return -1;
    if (p + 2 > len) return -1;
    size_t l = (size_t)in[p] << 8 | in[p + 1];
    if (l < 2 || l > len - p) return -1;
    *s = in + p + 2; *n = l - 2; *at = p + l;
    return m;
}

static int alloc_coefs(jpg_t *j, size_t limit) {
    uint64_t total = 0;
    for (int i = 0; i < j->nc; i++) total += (uint64_t)j->c[i].bw * j->c[i].bh;
    if (total > limit) return -1;
    for (int i = 0; i < j->nc; i++) {
        j->c[i].coef = calloc((size_t)j->c[i].bw * j->c[i].bh, 64 * sizeof(int16_t));
        if (!j->c[i].coef) return -1;
    }
    return 0;
}

void jpg_free(jpg_t *j) {
    for (int i = 0; i < 4; i++) { free(j->c[i].coef); j->c[i].coef = NULL; }
}

int jpg_layout(jpg_t *j, const uint8_t *head, size_t nhead, size_t limit) {
    memset(j, 0, sizeof *j);
    size_t at = 0, n;
    const uint8_t *s;
    int m;
    while (at < nhead && (m = next_marker(head, nhead, &at, &s, &n)) >= 0)
        if (read_segment(j, m, s, n) < 0) return -1;
    if (!j->sof) return -1;
    return alloc_coefs(j, limit);
}

/* ---------------- reading a scan ---------------- */

typedef struct {
    const uint8_t *in;
    size_t   n, pos;           /* pos: next byte to load */
    uint64_t acc;              /* bits in hand, at the top */
    int      cnt;
    int      over;             /* bits invented past the end */
    int      pad;              /* padding seen: -1 none yet, 0, 1 */
} rd_t;

static void rd_fill(rd_t *r) {
    while (r->cnt <= 48) {
        unsigned b = 0;
        if (r->pos < r->n && (r->in[r->pos] != 0xFF || (r->pos + 1 < r->n && r->in[r->pos + 1] == 0))) {
            b = r->in[r->pos];
            r->pos += b == 0xFF ? 2 : 1;
        } else r->over += 8;
        r->acc |= (uint64_t)b << (56 - r->cnt);
        r->cnt += 8;
    }
}
/* True once more bits have been used than there were. */
static int rd_spent(const rd_t *r) { return r->over > r->cnt; }

static unsigned rd_bits(rd_t *r, int n) {
    if (!n) return 0;
    if (r->cnt < n) rd_fill(r);
    unsigned v = (unsigned)(r->acc >> (64 - n));
    r->acc <<= n; r->cnt -= n;
    return v;
}

static int rd_sym(rd_t *r, const jpg_huff_t *t) {
    if (r->cnt < 16) rd_fill(r);
    unsigned f = t->fast[r->acc >> 55];
    if (f) { r->acc <<= f >> 8; r->cnt -= (int)(f >> 8); return (int)(f & 255); }
    int32_t v = (int32_t)(r->acc >> 48);
    int l = 1;
    while (l <= 16 && v >= t->maxcode[l]) l++;
    if (l > 16) return -1;
    int k = (v >> (16 - l)) + t->delta[l];
    r->acc <<= l; r->cnt -= l;
    return t->sym[k & 255];
}

static int rd_value(rd_t *r, int size) {
    if (!size) return 0;
    int v = (int)rd_bits(r, size);
    return v < 1 << (size - 1) ? v - (1 << size) + 1 : v;
}

/* Drop to a byte boundary, noting what the padding was made of. */
static void rd_align(rd_t *r) {
    int k = (r->cnt - (r->over < r->cnt ? r->over : r->cnt)) & 7;
    if (k && r->pad < 0) r->pad = (int)(r->acc >> 63);
    r->acc <<= k; r->cnt -= k;
}

typedef struct {
    int pred[4];
    int run;                   /* blocks left in a run of empty ones */
    int was;                   /* the previous block ended inside such a run */
    int cut;                   /* this block opened a new run right behind another */
} rs_t;

static int in_range(int v) { return v >= -32767 && v <= 32767; }

/* One block. 0, or -1 if the data makes no sense. */
static int read_block(jpg_t *j, rd_t *r, rs_t *s, int i, int16_t *b) {
    const jpg_huff_t *dc = &j->dc[j->td[i]], *ac = &j->ac[j->ta[i]];
    s->cut = 0;
    if (!j->prog || j->ss == 0) {
        if (j->ah) {                                 /* one more bit of a DC value */
            if (rd_bits(r, 1)) b[0] = (int16_t)(b[0] | 1 << j->al);
            return rd_spent(r) ? -1 : 0;
        }
        int z = rd_sym(r, dc);
        if (z < 0 || z > 15) return -1;
        s->pred[i] += rd_value(r, z);
        int v = s->pred[i] * (1 << j->al);
        if (s->pred[i] < -32767 || s->pred[i] > 32767 || !in_range(v)) return -1;
        b[0] = (int16_t)v;
        if (j->prog) return rd_spent(r) ? -1 : 0;
    }
    int k = j->prog ? j->ss : 1, se = j->prog ? j->se : 63, al = j->al;
    if (!j->ah) {
        if (s->run) { s->run--; s->was = 1; return 0; }
        int first = k;
        for (; k <= se; k++) {
            int rs = rd_sym(r, ac), z = rs & 15, run = rs >> 4;
            if (rs < 0) return -1;
            if (!z) {
                if (run == 15) { k += 15; if (k > se) return -1; continue; }
                if (run && !j->prog) return -1;
                s->cut = k == first && s->was;
                s->run = (1 << run) - 1 + (int)rd_bits(r, run);
                s->was = 1;
                return rd_spent(r) ? -1 : 0;
            }
            k += run;
            if (k > se) return -1;
            int v = rd_value(r, z) * (1 << al);
            if (!in_range(v)) return -1;
            b[jpg_zigzag[k]] = (int16_t)v;
        }
        s->was = 0;
        return rd_spent(r) ? -1 : 0;
    }
    /* a further bit of coefficients already begun, and a few new ones */
    int bit = 1 << al, first = k;
    if (!s->run) {
        for (; k <= se; k++) {
            int rs = rd_sym(r, ac), z = rs & 15, run = rs >> 4, v = 0;
            if (rs < 0 || z > 1) return -1;
            if (z) v = rd_bits(r, 1) ? bit : -bit;
            else if (run < 15) {
                s->cut = k == first && s->was;
                s->run = (1 << run) + (int)rd_bits(r, run);
                break;
            }
            for (; k <= se; k++) {
                int16_t *c = &b[jpg_zigzag[k]];
                if (*c) {
                    if (rd_bits(r, 1)) *c = (int16_t)(*c < 0 ? -(-*c | bit) : *c | bit);
                } else if (run-- == 0) { if (v) *c = (int16_t)v; break; }
            }
            if (k > se && (v || run >= 0)) return -1;
            if (rd_spent(r)) return -1;
        }
    }
    s->was = s->run > 0;
    if (s->run) {
        for (; k <= se; k++) {
            int16_t *c = &b[jpg_zigzag[k]];
            if (*c && rd_bits(r, 1)) *c = (int16_t)(*c < 0 ? -(-*c | bit) : *c | bit);
        }
        s->run--;
    }
    return rd_spent(r) ? -1 : 0;
}

/* ---------------- walking the blocks of a scan ----------------
 * Interleaved scans go MCU by MCU and include padding blocks; a scan of one
 * component goes row by row over the blocks that carry image. */
typedef struct { uint32_t units; int single, x, y; const jpg_comp_t *c; } walk_t;

static void walk_init(walk_t *w, const jpg_t *j) {
    w->single = j->ns == 1;
    w->c = &j->c[j->sc[0]];
    w->units = w->single ? (uint32_t)w->c->nw * (uint32_t)w->c->nh : (uint32_t)j->mx * (uint32_t)j->my;
}

/* ---------------- writing a scan ---------------- */

typedef struct {
    uint8_t *out;
    size_t   n, pos;
    uint64_t acc;
    int      cnt;
    int      full;             /* the length asked for has been reached */
    int      bad;              /* a symbol the table cannot express */
    int      pad;
    /* pending empty blocks, and the correction bits that go behind their code */
    uint32_t run;
    int      be;
    uint8_t  corr[1024 + 64];
    const jpg_huff_t *ac;
} wr_t;

static void wr_bits(wr_t *w, unsigned v, int n) {
    w->acc = w->acc << n | v; w->cnt += n;
    while (w->cnt >= 8) {
        uint8_t b = (uint8_t)(w->acc >> (w->cnt - 8));
        w->cnt -= 8;
        if (w->pos >= w->n) { w->full = 1; continue; }
        w->out[w->pos++] = b;
        if (b == 0xFF) { if (w->pos >= w->n) w->full = 1; else w->out[w->pos++] = 0; }
    }
}
static void wr_align(wr_t *w) {
    int k = -w->cnt & 7;
    if (k) wr_bits(w, w->pad ? (1u << k) - 1 : 0, k);
}
static void wr_sym(wr_t *w, const jpg_huff_t *t, int s) {
    if (!t->len[s]) { w->bad = 1; return; }
    wr_bits(w, t->code[s], t->len[s]);
}
static void wr_value(wr_t *w, int v, int size) {
    if (size) wr_bits(w, (unsigned)(v < 0 ? v + (1 << size) - 1 : v), size);
}
static int bitlen(int a) { return a ? 32 - __builtin_clz((unsigned)a) : 0; }

static void wr_corr(wr_t *w, const uint8_t *c, int n) {
    for (int i = 0; i < n; i++) wr_bits(w, c[i], 1);
}
static void wr_run(wr_t *w) {
    if (!w->run) return;
    int l = bitlen((int)w->run) - 1;
    wr_sym(w, w->ac, l << 4);
    if (l) wr_bits(w, w->run - (1u << l), l);
    w->run = 0;
    wr_corr(w, w->corr, w->be);
    w->be = 0;
}

static void write_block(jpg_t *j, wr_t *w, int pred[4], int i, const int16_t *b) {
    const jpg_huff_t *dc = &j->dc[j->td[i]], *ac = &j->ac[j->ta[i]];
    int al = j->al;
    if (!j->prog || j->ss == 0) {
        int v = b[0] >> al;
        if (j->ah) { wr_bits(w, (unsigned)v & 1, 1); return; }
        int d = v - pred[i], z = bitlen(d < 0 ? -d : d);
        pred[i] = v;
        if (z > 15) { w->bad = 1; return; }
        wr_sym(w, dc, z);
        wr_value(w, d, z);
        if (j->prog) return;
    }
    w->ac = ac;
    int k = j->prog ? j->ss : 1, se = j->prog ? j->se : 63, zeros = 0;
    if (!j->ah) {
        for (; k <= se; k++) {
            int v = b[jpg_zigzag[k]], a = (v < 0 ? -v : v) >> al;
            if (!a) { zeros++; continue; }
            wr_run(w);
            for (; zeros > 15; zeros -= 16) wr_sym(w, ac, 0xF0);
            int z = bitlen(a);
            if (z > 15) { w->bad = 1; return; }
            wr_sym(w, ac, zeros << 4 | z);
            wr_value(w, v < 0 ? -a : a, z);
            zeros = 0;
        }
        if (zeros) {
            if (j->prog) w->run++;
            else wr_sym(w, ac, 0);
        }
        return;
    }
    int last = 0;                                    /* last coefficient new in this scan */
    for (int q = k; q <= se; q++) {
        int v = b[jpg_zigzag[q]];
        if ((v < 0 ? -v : v) >> al == 1) last = q;
    }
    uint8_t *br = w->corr + w->be;
    int nb = 0;
    for (; k <= se; k++) {
        int v = b[jpg_zigzag[k]], a = (v < 0 ? -v : v) >> al;
        if (!a) { zeros++; continue; }
        while (zeros > 15 && k <= last) {
            wr_run(w);
            wr_sym(w, ac, 0xF0);
            zeros -= 16;
            wr_corr(w, br, nb);
            br = w->corr; nb = 0;
        }
        if (a > 1) { br[nb++] = (uint8_t)(a & 1); continue; }
        wr_run(w);
        wr_sym(w, ac, zeros << 4 | 1);
        wr_bits(w, v >= 0, 1);
        wr_corr(w, br, nb);
        br = w->corr; nb = 0;
        zeros = 0;
    }
    if (zeros || nb) { w->run++; w->be += nb; }
}

/* Where the usual encoder (libjpeg) cuts a run of empty blocks: when its
 * counter or its buffer of correction bits is full. */
static int usual_cut(const wr_t *w) { return w->run == 0x7FFF || w->be > 1000 - 63; }
#define RUN_HARD(w) ((w)->run == 0x7FFF || (w)->be > 1024)   /* cannot be exceeded */

/* `cuts`: blocks at which the decision differs from the usual one, ascending. */
static void write_scan(jpg_t *j, wr_t *w, const uint32_t *cuts, size_t ncuts) {
    walk_t k;
    walk_init(&k, j);
    int pred[4] = {0}, rst = 0;
    size_t ci = 0;
    uint32_t left = (uint32_t)j->ri;
    for (uint32_t u = 0; u < k.units && !w->full && !w->bad; u++) {
        if (j->ri) {
            if (!left) {
                wr_run(w);
                wr_align(w);
                if (w->pos + 2 > w->n) {
                    if (w->pos < w->n) w->out[w->pos++] = 0xFF;
                    w->full = 1;
                    break;
                }
                w->out[w->pos++] = 0xFF; w->out[w->pos++] = (uint8_t)(0xD0 + rst);
                rst = (rst + 1) & 7;
                memset(pred, 0, sizeof pred);
                left = (uint32_t)j->ri;
            }
            left--;
        }
        if (k.single) {
            const jpg_comp_t *c = k.c;
            size_t x = u % (uint32_t)c->nw, y = u / (uint32_t)c->nw;
            int cut = usual_cut(w);
            if (ci < ncuts && cuts[ci] == u) { cut = !cut; ci++; }
            if (cut || RUN_HARD(w)) wr_run(w);
            write_block(j, w, pred, 0, c->coef + (y * (size_t)c->bw + x) * 64);
        } else {
            int mx = (int)(u % (uint32_t)j->mx), my = (int)(u / (uint32_t)j->mx);
            for (int i = 0; i < j->ns; i++) {
                const jpg_comp_t *c = &j->c[j->sc[i]];
                for (int v = 0; v < c->v; v++)
                    for (int h = 0; h < c->h; h++)
                        write_block(j, w, pred, i, c->coef +
                            ((size_t)(my * c->v + v) * (size_t)c->bw + (size_t)(mx * c->h + h)) * 64);
            }
        }
    }
    if (w->full || w->bad) return;
    wr_run(w);
    wr_align(w);
}

size_t jpg_write(jpg_t *j, const uint8_t *head, size_t nhead,
                 const uint8_t *side, size_t nside, uint8_t *out, size_t n) {
    /* tables change between scans: replay the markers from the start */
    j->sof = j->ri = 0;
    memset(j->qok, 0, sizeof j->qok);
    for (int i = 0; i < 4; i++) { j->dc[i].ok = j->ac[i].ok = 0; j->c[i].hasq = 0; }
    const uint8_t *send = side + nside;
    size_t at = 0;
    wr_t w;
    memset(&w, 0, sizeof w);
    w.out = out; w.n = n;
    uint32_t *cuts = NULL;
    while (at < nhead && w.pos < n) {
        size_t from = at, len;
        const uint8_t *s;
        int m = next_marker(head, nhead, &at, &s, &len);
        if (m < 0) goto done;
        size_t c = at - from < n - w.pos ? at - from : n - w.pos;
        memcpy(out + w.pos, head + from, c);
        w.pos += c;
        int k = read_segment(j, m, s, len);
        if (k < 0) goto done;
        if (!k || w.pos >= n) continue;
        uint64_t pad, nc, v;
        if (jpg_get_num(&side, send, &pad) || jpg_get_num(&side, send, &nc) ||
            nc > (uint64_t)(send - side)) goto done;
        free(cuts);
        cuts = malloc((size_t)(nc + 1) * sizeof *cuts);
        if (!cuts) goto done;
        uint64_t b = 0;
        for (size_t i = 0; i < nc; i++) {
            if (jpg_get_num(&side, send, &v) || (b += v) > 0xFFFFFFFFu) goto done;
            cuts[i] = (uint32_t)b;
        }
        for (int i = 0; i < j->ns; i++) {
            int dc = !j->prog || (j->ss == 0 && !j->ah), ac = !j->prog || j->ss > 0;
            if ((dc && !j->dc[j->td[i]].ok) || (ac && !j->ac[j->ta[i]].ok)) goto done;
        }
        w.pad = pad & 1;
        w.acc = 0; w.cnt = 0; w.run = 0; w.be = 0;
        write_scan(j, &w, cuts, (size_t)nc);
        if (w.bad) goto done;
    }
done:
    free(cuts);
    return w.pos;
}

/* Decodes one scan starting at in[*at]; moves *at behind it. Returns 0, or -1 if
 * it broke off, in which case the coefficients hold what there was. */
static int read_scan(jpg_t *j, const uint8_t *in, size_t n, size_t *at, jpg_buf_t *side) {
    for (int i = 0; i < j->ns; i++) {
        int dc = !j->prog || (j->ss == 0 && !j->ah), ac = !j->prog || j->ss > 0;
        if ((dc && !j->dc[j->td[i]].ok) || (ac && !j->ac[j->ta[i]].ok)) return -2;
    }
    rd_t r = {in, n, *at, 0, 0, 0, -1};
    rs_t s;
    memset(&s, 0, sizeof s);
    walk_t k;
    walk_init(&k, j);
    jpg_buf_t cuts = {0};
    uint64_t ncut = 0, prev = 0;
    /* the state the usual encoder would be in, to tell its cuts from others */
    uint32_t urun = 0, left = (uint32_t)j->ri;
    int ube = 0, rst = 0, rc = 0;
    for (uint32_t u = 0; u < k.units; u++) {
        if (j->ri) {
            if (!left) {
                rd_align(&r);
                /* everything loaded so far must have been used */
                if (r.cnt - r.over > 0 || r.pos + 2 > n || in[r.pos] != 0xFF ||
                    in[r.pos + 1] != 0xD0 + rst || s.run) { rc = -1; break; }
                r.pos += 2; r.acc = 0; r.cnt = r.over = 0;
                rst = (rst + 1) & 7;
                int pad = r.pad;
                memset(&s, 0, sizeof s);
                r.pad = pad;
                urun = 0; ube = 0;
                left = (uint32_t)j->ri;
            }
            left--;
        }
        if (k.single) {
            const jpg_comp_t *c = k.c;
            size_t x = u % (uint32_t)c->nw, y = u / (uint32_t)c->nw;
            int16_t *b = c->coef + (y * (size_t)c->bw + x) * 64;
            int nz = 0;
            if (j->prog && j->ss && j->ah)
                for (int q = j->ss; q <= j->se; q++) nz += b[jpg_zigzag[q]] != 0;
            if (read_block(j, &r, &s, 0, b)) { rc = -1; break; }
            if (j->prog && j->ss) {
                int usual = urun == 0x7FFF || ube > 1000 - 63;
                if (urun && usual != s.cut) {
                    /* only a matter of choice if the run went on */
                    if (s.was || s.cut) {
                        int whole = 1;               /* did this block add anything new? */
                        if (!s.cut) {
                            for (int q = j->ss; q <= j->se && whole; q++) {
                                int v = b[jpg_zigzag[q]];
                                if ((v < 0 ? -v : v) >> j->al == 1 && j->ah) whole = 0;
                                if (v && !j->ah) whole = 0;
                            }
                        }
                        if (whole) { jpg_put_num(&cuts, u - prev); prev = u; ncut++; }
                    }
                }
                /* follow the writer: does this block end inside a run? */
                if (s.was) {
                    int fresh = 0, after = 0;
                    for (int q = j->ss; q <= j->se; q++) {
                        int v = b[jpg_zigzag[q]], a = (v < 0 ? -v : v) >> j->al;
                        if (a == 1 || (a && !j->ah)) { fresh = 1; after = 0; }
                        else if (a > 1) after++;
                    }
                    if (fresh || s.cut) { urun = 1; ube = after; }
                    else { urun++; ube += nz; }
                } else { urun = 0; ube = 0; }
            }
        } else {
            int mx = (int)(u % (uint32_t)j->mx), my = (int)(u / (uint32_t)j->mx);
            for (int i = 0; i < j->ns && !rc; i++) {
                const jpg_comp_t *c = &j->c[j->sc[i]];
                for (int v = 0; v < c->v && !rc; v++)
                    for (int h = 0; h < c->h && !rc; h++)
                        if (read_block(j, &r, &s, i, c->coef +
                            ((size_t)(my * c->v + v) * (size_t)c->bw + (size_t)(mx * c->h + h)) * 64)) rc = -1;
            }
            if (rc) break;
        }
    }
    if (!rc) {
        rd_align(&r);
        if (r.cnt - r.over > 0 || s.run) rc = -1;    /* data left over */
    }
    *at = r.pos;
    jpg_put_num(side, r.pad < 0 ? 1 : (uint64_t)r.pad);
    jpg_put_num(side, ncut);
    jpg_put(side, cuts.p, cuts.n);
    if (cuts.bad) side->bad = 1;
    free(cuts.p);
    return rc;
}

size_t jpg_read(jpg_t *j, const uint8_t *in, size_t n, jpg_buf_t *head, jpg_buf_t *side) {
    memset(j, 0, sizeof *j);
    if (n < 100 || in[0] != 0xFF || in[1] != 0xD8 || in[2] != 0xFF) return 0;
    size_t at = 0, scans = 0, h0 = head->n, s0 = side->n;
    for (;;) {
        size_t from = at, len;
        const uint8_t *s;
        int m = next_marker(in, n, &at, &s, &len);
        if (m < 0 || (m == 0xD8 && from)) break;
        int had = j->sof, k = read_segment(j, m, s, len);
        if (k < 0) break;
        if (!had && j->sof && alloc_coefs(j, jpg_block_limit(n))) break;
        jpg_put(head, in + from, at - from);
        if (m == 0xD9) break;
        if (k) {
            int rc = read_scan(j, in, n, &at, side);
            scans++;
            if (rc) break;
        }
    }
    size_t same = 0;
    if (scans && side->n > s0 && !head->bad && !side->bad) {
        uint8_t *t = malloc(at ? at : 1);
        if (t) {
            /* keep what comes out right; a damaged file may be right for a while */
            size_t made = jpg_write(j, head->p + h0, head->n - h0, side->p + s0, side->n - s0, t, at);
            while (same < made && t[same] == in[same]) same++;
            free(t);
        }
    }
    if (!same) { jpg_free(j); head->n = h0; side->n = s0; }
    return same;
}
