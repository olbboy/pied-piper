/* mp3_parse.c — see mp3_parse.h. */
#include "mp3_parse.h"
#include "mp3_tables.h"
#include <string.h>

/* ---------------- Huffman trees ----------------
 * Children are node indices; a negative child is a leaf holding ~symbol. The
 * walk is bit by bit, which is plenty: the model behind it costs a hundred
 * times more per symbol. */
#define TREE_NODES 256
static int16_t tree[17][TREE_NODES][2];     /* 1..15 pair books, 16 = quad A */
static int16_t tree24[TREE_NODES][2];
static int mp3_ready = 0;

static void tree_add(int16_t (*t)[2], int *used, uint32_t entry, int sym) {
    int len = (int)(entry >> 24), node = 0;
    uint32_t code = entry & 0xFFFFFF;
    for (int i = len - 1; i > 0; i--) {
        int b = (int)((code >> i) & 1);
        if (t[node][b] == 0) t[node][b] = (int16_t)(*used)++;
        node = t[node][b];
    }
    t[node][code & 1] = (int16_t)~sym;
}

static int16_t (*book_tree(int table))[2] {
    if (table < 16) return tree[table];
    return table < 24 ? tree[0] : tree24;
}

void mp3_init(void) {
    if (mp3_ready) return;
    static const int first[] = {1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 24};
    for (size_t k = 0; k < sizeof first / sizeof first[0]; k++) {
        const mp3_book_t *b = &mp3_books[first[k]];
        int used = 1;
        for (int s = 0; s < b->n * b->n; s++)
            tree_add(book_tree(first[k]), &used, b->code[s], s);
    }
    int used = 1;
    for (int s = 0; s < 16; s++) tree_add(tree[16], &used, hb_quad_a[s], s);
    mp3_ready = 1;
}

static int tree_read(mp3_br_t *b, int16_t (*t)[2]) {
    int node = 0;
    for (;;) {
        if (b->pos >= b->end) { b->bad = 1; return 0; }
        int bit = (b->p[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
        b->pos++;
        node = t[node][bit];
        if (node < 0) return ~node;
    }
}

/* ---------------- header ---------------- */

int mp3_parse_header(const uint8_t *p, mp3_hdr_t *h) {
    static const uint8_t kbps1[15] = {0, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40}; /* x8 */
    static const uint8_t kbps2[15] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20};
    static const int rate[3] = {44100, 48000, 32000};
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return -1;
    int ver = (p[1] >> 3) & 3;                  /* 0 = 2.5, 2 = 2, 3 = 1 */
    if (ver == 1 || ((p[1] >> 1) & 3) != 1) return -1;
    int br = p[2] >> 4, sr = (p[2] >> 2) & 3;
    if (br == 0 || br == 15 || sr == 3 || (p[3] & 3) == 2) return -1;
    memset(h, 0, sizeof *h);
    h->mpeg1 = ver == 3;
    h->crc = !(p[1] & 1);
    int mode = p[3] >> 6, ext = (p[3] >> 4) & 3;
    h->nch = mode == 3 ? 1 : 2;
    h->ngr = h->mpeg1 ? 2 : 1;
    h->ms = mode == 1 && (ext & 2);
    h->intensity = mode == 1 && (ext & 1);
    h->side_len = h->mpeg1 ? (h->nch == 1 ? 17 : 32) : (h->nch == 1 ? 9 : 17);
    int hz = rate[sr] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
    int bps = 8000 * (h->mpeg1 ? kbps1[br] : kbps2[br]);
    h->frame_len = (h->mpeg1 ? 144 : 72) * bps / hz + ((p[2] >> 1) & 1);
    int row = sr + (ver == 3 ? 6 : ver == 2 ? 3 : 0);
    h->sr_row = row ? row - 1 : 0;
    return h->frame_len < 4 + 2 * h->crc + h->side_len ? -1 : 0;
}

uint16_t mp3_crc16(const uint8_t *hdr, const uint8_t *side, int side_len) {
    uint32_t c = 0xFFFF;
    for (int i = 0; i < side_len + 2; i++) {
        c ^= (uint32_t)(i < 2 ? hdr[2 + i] : side[i - 2]) << 8;
        for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1;
        c &= 0xFFFF;
    }
    return (uint16_t)c;
}

/* ---------------- side information ---------------- */

int mp3_read_side(const uint8_t *p, const mp3_hdr_t *h, mp3_frame_t *f) {
    mp3_br_t b = {p, 0, (size_t)h->side_len * 8, 0};
    int ok = 1;
    f->mdb = (int)mp3_get(&b, h->mpeg1 ? 9 : 8);
    f->priv = (int)mp3_get(&b, h->mpeg1 ? (h->nch == 1 ? 5 : 3) : (h->nch == 1 ? 1 : 2));
    int scfsi[2] = {0, 0};
    if (h->mpeg1)
        for (int c = 0; c < h->nch; c++) scfsi[c] = (int)mp3_get(&b, 4);
    for (int gr = 0; gr < h->ngr; gr++)
        for (int c = 0; c < h->nch; c++) {
            mp3_gr_t *g = &f->g[gr][c];
            g->scfsi      = (uint8_t)scfsi[c];
            g->part23     = (uint16_t)mp3_get(&b, 12);
            g->big_values = (uint16_t)mp3_get(&b, 9);
            g->gain       = (uint8_t)mp3_get(&b, 8);
            g->sfc        = (uint16_t)mp3_get(&b, h->mpeg1 ? 4 : 9);
            g->win_switch = (uint8_t)mp3_get(&b, 1);
            g->block_type = g->mixed = g->r0 = g->r1 = g->tsel[2] = 0;
            memset(g->sbg, 0, sizeof g->sbg);
            if (g->win_switch) {
                g->block_type = (uint8_t)mp3_get(&b, 2);
                g->mixed      = (uint8_t)mp3_get(&b, 1);
                for (int i = 0; i < 2; i++) g->tsel[i] = (uint8_t)mp3_get(&b, 5);
                for (int i = 0; i < 3; i++) g->sbg[i] = (uint8_t)mp3_get(&b, 3);
                if (!g->block_type) ok = 0;
            } else {
                for (int i = 0; i < 3; i++) g->tsel[i] = (uint8_t)mp3_get(&b, 5);
                g->r0 = (uint8_t)mp3_get(&b, 4);
                g->r1 = (uint8_t)mp3_get(&b, 3);
            }
            g->preflag  = h->mpeg1 ? (uint8_t)mp3_get(&b, 1) : (uint8_t)(g->sfc >= 500);
            g->sf_scale = (uint8_t)mp3_get(&b, 1);
            g->c1tab    = (uint8_t)mp3_get(&b, 1);
            if (g->big_values > 288) ok = 0;
        }
    return ok && !b.bad ? 0 : -1;
}

void mp3_write_side(uint8_t *p, const mp3_hdr_t *h, const mp3_frame_t *f) {
    memset(p, 0, (size_t)h->side_len);
    mp3_bw_t b = {p, 0, (size_t)h->side_len * 8, 0};
    mp3_put(&b, (uint32_t)f->mdb, h->mpeg1 ? 9 : 8);
    mp3_put(&b, (uint32_t)f->priv, h->mpeg1 ? (h->nch == 1 ? 5 : 3) : (h->nch == 1 ? 1 : 2));
    if (h->mpeg1)
        for (int c = 0; c < h->nch; c++) mp3_put(&b, f->g[0][c].scfsi, 4);
    for (int gr = 0; gr < h->ngr; gr++)
        for (int c = 0; c < h->nch; c++) {
            const mp3_gr_t *g = &f->g[gr][c];
            mp3_put(&b, g->part23, 12);
            mp3_put(&b, g->big_values, 9);
            mp3_put(&b, g->gain, 8);
            mp3_put(&b, g->sfc, h->mpeg1 ? 4 : 9);
            mp3_put(&b, g->win_switch, 1);
            if (g->win_switch) {
                mp3_put(&b, g->block_type, 2);
                mp3_put(&b, g->mixed, 1);
                for (int i = 0; i < 2; i++) mp3_put(&b, g->tsel[i], 5);
                for (int i = 0; i < 3; i++) mp3_put(&b, g->sbg[i], 3);
            } else {
                for (int i = 0; i < 3; i++) mp3_put(&b, g->tsel[i], 5);
                mp3_put(&b, g->r0, 4);
                mp3_put(&b, g->r1, 3);
            }
            if (h->mpeg1) mp3_put(&b, g->preflag, 1);
            mp3_put(&b, g->sf_scale, 1);
            mp3_put(&b, g->c1tab, 1);
        }
}

/* ---------------- layout ---------------- */

const uint8_t *mp3_bands(const mp3_hdr_t *h, const mp3_gr_t *g) {
    if (g->block_type != 2) return mp3_sfb_long[h->sr_row];
    return g->mixed ? mp3_sfb_mixed[h->sr_row] : mp3_sfb_short[h->sr_row];
}

void mp3_regions(const uint8_t *bands, const mp3_gr_t *g, int *r1, int *r2) {
    int n0, n1;
    if (g->win_switch) {
        n0 = g->block_type == 2 && !g->mixed ? 9 : 8;
        n1 = 40;
    } else {
        n0 = g->r0 + 1;
        n1 = g->r1 + 1;
    }
    int at = 0, i = 0;
    for (; i < n0 && bands[i]; i++) at += bands[i];
    *r1 = at;
    for (int k = 0; k < n1 && bands[i]; k++, i++) at += bands[i];
    *r2 = at;
}

void mp3_sf_layout(const mp3_hdr_t *h, mp3_gr_t *g, int gr, int ch) {
    const uint8_t *part = mp3_scf_partitions[g->block_type != 2 ? 0 : g->mixed ? 2 : 1];
    int width[4], reuse = 0;
    if (h->mpeg1) {
        static const uint8_t w0[16] = {0,0,0,0,3,1,1,1,2,2,2,3,3,3,4,4};
        static const uint8_t w1[16] = {0,1,2,3,0,1,2,3,1,2,3,1,2,3,2,3};
        width[0] = width[1] = w0[g->sfc & 15];
        width[2] = width[3] = w1[g->sfc & 15];
        /* granule 1 may reuse groups from granule 0, but never with short blocks */
        if (gr == 1 && g->block_type != 2) reuse = g->scfsi;
    } else {
        static const uint8_t mod[24] = {5,5,4,4, 5,5,4,1, 4,3,1,1, 5,6,6,1, 4,4,4,1, 4,3,1,1};
        int ist = h->intensity && ch, k = ist * 12, sfc = g->sfc >> ist, prod;
        do {
            prod = 1;
            for (int i = 3; i >= 0; i--) {
                width[i] = sfc / prod % mod[k + i];
                prod *= mod[k + i];
            }
            sfc -= prod; k += 4;
        } while (sfc >= 0 && k < 24);
        part += k;
    }
    int n = 0;
    memset(g->sf_bits, 0, sizeof g->sf_bits);
    for (int i = 0; i < 4 && part[i]; i++)
        for (int j = 0; j < part[i] && n < 40; j++, n++)
            g->sf_bits[n] = (uint8_t)((reuse & (8 >> i)) ? 0 : width[i]);
    g->nsf = n;
}

int mp3_table_max(int table) {
    const mp3_book_t *b = &mp3_books[table];
    return b->n - 1 + (b->linbits ? (1 << b->linbits) - 1 : 0);
}

/* ---------------- main data ---------------- */

int mp3_read_main(mp3_br_t *b, const mp3_hdr_t *h, mp3_gr_t *g, int gr, int ch) {
    size_t end_all = b->end, stop = b->pos + g->part23;
    if (stop > end_all) return -1;
    b->end = stop;                               /* no field may cross this */
    b->bad = 0;

    mp3_sf_layout(h, g, gr, ch);
    for (int i = 0; i < g->nsf; i++) g->sf[i] = (uint8_t)mp3_get(b, g->sf_bits[i]);

    memset(g->mag, 0, sizeof g->mag);
    memset(g->neg, 0, sizeof g->neg);
    int r1, r2, bv = 2 * g->big_values;
    mp3_regions(mp3_bands(h, g), g, &r1, &r2);
    for (int i = 0; i < bv; i += 2) {
        int t = g->tsel[i < r1 ? 0 : i < r2 ? 1 : 2];
        const mp3_book_t *bk = &mp3_books[t];
        if (!bk->n) return -1;                   /* tables 4 and 14 do not exist */
        if (bk->n == 1) continue;
        int s = tree_read(b, book_tree(t));
        int v[2] = {s / bk->n, s % bk->n};
        for (int k = 0; k < 2; k++) {
            if (bk->linbits && v[k] == 15) v[k] += (int)mp3_get(b, bk->linbits);
            if (v[k]) g->neg[i + k] = (uint8_t)mp3_get(b, 1);
            g->mag[i + k] = (uint16_t)v[k];
        }
        if (b->bad) return -1;
    }

    int at = bv;
    g->nquads = 0;
    while (at + 4 <= 576 && b->pos < stop) {
        size_t keep = b->pos;
        int s = g->c1tab ? 15 ^ (int)mp3_get(b, 4) : tree_read(b, tree[16]);
        for (int k = 0; k < 4; k++) {
            g->mag[at + k] = (uint16_t)((s >> (3 - k)) & 1);
            if (g->mag[at + k]) g->neg[at + k] = (uint8_t)mp3_get(b, 1);
        }
        if (b->bad) {                            /* a cut quad is just leftover bits */
            for (int k = 0; k < 4; k++) g->mag[at + k] = g->neg[at + k] = 0;
            b->pos = keep; b->bad = 0;
            break;
        }
        at += 4; g->nquads++;
    }
    g->end = (uint16_t)at;
    g->tail = (uint16_t)(stop - b->pos);
    b->end = end_all;
    return 0;
}

/* One walk serves both writing and measuring: with b == NULL it only counts. */
static int emit(mp3_bw_t *b, const mp3_hdr_t *h, const mp3_gr_t *g) {
    int bits = 0;
#define PUT(v, n) do { int n_ = (n); bits += n_; if (b) mp3_put(b, (uint32_t)(v), n_); } while (0)
    for (int i = 0; i < g->nsf; i++) PUT(g->sf[i], g->sf_bits[i]);
    int r1, r2, bv = 2 * g->big_values;
    mp3_regions(mp3_bands(h, g), g, &r1, &r2);
    for (int i = 0; i < bv; i += 2) {
        const mp3_book_t *bk = &mp3_books[g->tsel[i < r1 ? 0 : i < r2 ? 1 : 2]];
        if (bk->n <= 1) continue;
        int v[2], lim = bk->n - 1;
        for (int k = 0; k < 2; k++) v[k] = g->mag[i + k] < lim ? g->mag[i + k] : lim;
        uint32_t c = bk->code[v[0] * bk->n + v[1]];
        PUT(c & 0xFFFFFF, (int)(c >> 24));
        for (int k = 0; k < 2; k++) {
            if (bk->linbits && v[k] == 15) PUT(g->mag[i + k] - 15, bk->linbits);
            if (v[k]) PUT(g->neg[i + k], 1);
        }
    }
    for (int q = 0, at = bv; q < g->nquads; q++, at += 4) {
        int s = 0;
        for (int k = 0; k < 4; k++) s = s * 2 + g->mag[at + k];
        if (g->c1tab) PUT(15 ^ s, 4);
        else PUT(hb_quad_a[s] & 0xFFFFFF, (int)(hb_quad_a[s] >> 24));
        for (int k = 0; k < 4; k++) if (g->mag[at + k]) PUT(g->neg[at + k], 1);
    }
#undef PUT
    return bits;
}

void mp3_write_main(mp3_bw_t *b, const mp3_hdr_t *h, const mp3_gr_t *g) { emit(b, h, g); }
int mp3_main_bits(const mp3_hdr_t *h, const mp3_gr_t *g) { return emit(NULL, h, g); }
