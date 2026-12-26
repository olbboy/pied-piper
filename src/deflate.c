/* deflate.c — see deflate.h. */
#include "deflate.h"
#include <stdlib.h>
#include <string.h>

const uint8_t dfl_bl_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                   67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10,
                                 11, 11, 12, 12, 13, 13};

int dfl_len_code(int len) {
    int c = 28;
    while (lbase[c] > len) c--;
    return c;
}
int dfl_dist_code(int dist) {
    int c = 29;
    while (dbase[c] > dist) c--;
    return c;
}

int dfl_len_extra(int code) { return lext[code]; }
int dfl_dist_extra(int code) { return dext[code]; }

void dfl_fixed(uint8_t lit[288], uint8_t dist[32]) {
    for (int i = 0; i < 288; i++) lit[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    memset(dist, 5, 32);
}

/* ---------------- reading ---------------- */

typedef struct { const uint8_t *in; size_t n, pos; uint64_t acc; int cnt; int bad; } rd_t;

static void fill(rd_t *r) {
    while (r->cnt <= 56 && r->pos < r->n) { r->acc |= (uint64_t)r->in[r->pos++] << r->cnt; r->cnt += 8; }
}
static unsigned get(rd_t *r, int k) {
    if (r->cnt < k) fill(r);
    if (r->cnt < k) { r->bad = 1; return 0; }
    unsigned v = (unsigned)(r->acc & (((uint64_t)1 << k) - 1));
    r->acc >>= k; r->cnt -= k;
    return v;
}

typedef struct { uint16_t fast[1024]; uint16_t cnt[16], sym[288]; } dec_t;

static unsigned flip(unsigned v, int n) {
    unsigned r = 0;
    while (n--) { r = r << 1 | (v & 1); v >>= 1; }
    return r;
}

/* Rejects codes that claim more than there is room for. Incomplete ones are
 * accepted: encoders write them for a lone distance. */
static int dec_build(dec_t *d, const uint8_t *len, int n) {
    memset(d, 0, sizeof *d);
    for (int i = 0; i < n; i++) d->cnt[len[i]]++;
    d->cnt[0] = 0;
    int left = 1, at[16] = {0}, code[16] = {0};
    for (int l = 1; l < 16; l++) {
        left = left * 2 - d->cnt[l];
        if (left < 0) return -1;
        code[l] = (code[l - 1] + d->cnt[l - 1]) << 1;
        at[l] = at[l - 1] + d->cnt[l - 1];
    }
    for (int i = 0; i < n; i++) {
        int l = len[i];
        if (!l) continue;
        d->sym[at[l]++] = (uint16_t)i;
        unsigned c = (unsigned)code[l]++;
        if (l <= 10)
            for (unsigned f = flip(c, l); f < 1024; f += 1u << l) d->fast[f] = (uint16_t)(l << 12 | i);
    }
    return 0;
}

static int dec_sym(rd_t *r, const dec_t *d) {
    if (r->cnt < 15) fill(r);
    unsigned f = d->fast[r->acc & 1023];
    if (f) {
        int l = (int)(f >> 12);
        if (l > r->cnt) { r->bad = 1; return -1; }
        r->acc >>= l; r->cnt -= l;
        return (int)(f & 4095);
    }
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        if (l > r->cnt) break;
        code |= (int)((r->acc >> (l - 1)) & 1);
        int c = d->cnt[l];
        if (code - c < first) {
            r->acc >>= l; r->cnt -= l;
            return d->sym[index + code - first];
        }
        index += c; first = (first + c) << 1; code <<= 1;
    }
    r->bad = 1;
    return -1;
}

void dfl_free(dfl_t *d) {
    free(d->plain); free(d->tok); free(d->blk);
    memset(d, 0, sizeof *d);
}

static int room(void **p, size_t *cap, size_t need, size_t size) {
    if (need <= *cap) return 0;
    size_t c = *cap * 2 > need ? *cap * 2 : need + 1024;
    void *q = realloc(*p, c * size);
    if (!q) return -1;
    *p = q; *cap = c;
    return 0;
}

static int read_tables(rd_t *r, dfl_block_t *b) {
    b->nlit = (int)get(r, 5) + 257; b->ndist = (int)get(r, 5) + 1; b->nbl = (int)get(r, 4) + 4;
    if (r->bad || b->nlit > DFL_LIT || b->ndist > DFL_DIST) return -1;
    memset(b->bl, 0, sizeof b->bl);
    for (int i = 0; i < b->nbl; i++) b->bl[dfl_bl_order[i]] = (uint8_t)get(r, 3);
    dec_t d;
    if (r->bad || dec_build(&d, b->bl, 19)) return -1;
    int at = 0, all = b->nlit + b->ndist;
    b->nrle = 0;
    while (at < all) {
        int s = dec_sym(r, &d), ex = 0, run = 1, v = s;
        if (s < 0) return -1;
        if (s == 16) { if (!at) return -1; ex = (int)get(r, 2); run = 3 + ex; v = b->len[at - 1]; }
        else if (s == 17) { ex = (int)get(r, 3); run = 3 + ex; v = 0; }
        else if (s == 18) { ex = (int)get(r, 7); run = 11 + ex; v = 0; }
        if (r->bad || at + run > all) return -1;
        b->rle[b->nrle++] = (uint16_t)(s | ex << 8);
        while (run--) b->len[at++] = (uint8_t)v;
    }
    return b->len[256] ? 0 : -1;
}

static int read_block(dfl_t *d, rd_t *r, size_t limit) {
    if (d->nblk >= 1 << 16 || room((void **)&d->blk, &d->bcap, d->nblk + 1, sizeof *d->blk)) return -1;
    dfl_block_t *b = &d->blk[d->nblk++];
    memset(b, 0, sizeof *b);
    b->last = (uint8_t)get(r, 1); b->type = (uint8_t)get(r, 2);
    b->from = d->ntok;
    if (r->bad || b->type > 2) return -1;
    if (b->type == 0) {
        if (get(r, r->cnt & 7)) return -1;           /* filler that is not zero */
        unsigned len = get(r, 16), inv = get(r, 16);
        if (r->bad || (len ^ inv) != 0xFFFF) return -1;
        while (r->cnt >= 8) { r->cnt -= 8; r->pos--; }    /* give loaded bytes back */
        r->acc = 0; r->cnt = 0;
        if (len > r->n - r->pos || d->n + len > limit || room((void **)&d->plain, &d->cap, d->n + len, 1)) return -1;
        memcpy(d->plain + d->n, r->in + r->pos, len);
        r->pos += len; d->n += len;
        b->count = len;
        return 0;
    }
    dec_t lit, dist;
    if (b->type == 1) {
        uint8_t l[288], q[32];
        dfl_fixed(l, q);
        if (dec_build(&lit, l, 288) || dec_build(&dist, q, 32)) return -1;
    } else if (read_tables(r, b) || dec_build(&lit, b->len, b->nlit) || dec_build(&dist, b->len + b->nlit, b->ndist)) return -1;
    for (;;) {
        int s = dec_sym(r, &lit);
        if (s < 0) return -1;
        if (s == 256) break;
        if (room((void **)&d->tok, &d->tcap, d->ntok + 1, sizeof *d->tok) ||
            room((void **)&d->plain, &d->cap, d->n + 258, 1)) return -1;
        if (s < 256) { d->plain[d->n++] = (uint8_t)s; d->tok[d->ntok++] = 0; }
        else {
            s -= 257;
            if (s > 28) return -1;
            int len = lbase[s] + (int)get(r, lext[s]);
            if (s == 27 && len == 258) return -1;    /* the odd way to write 258 */
            int q = dec_sym(r, &dist);
            if (q < 0 || q > 29) return -1;
            int dst = dbase[q] + (int)get(r, dext[q]);
            if (r->bad || (size_t)dst > d->n) return -1;
            for (int i = 0; i < len; i++, d->n++) d->plain[d->n] = d->plain[d->n - (size_t)dst];
            d->tok[d->ntok++] = (uint32_t)len | (uint32_t)dst << 16;
        }
        if (d->n > limit) return -1;
    }
    b->count = d->ntok - b->from;
    return 0;
}

size_t dfl_read(dfl_t *d, const uint8_t *in, size_t n, size_t limit) {
    memset(d, 0, sizeof *d);
    rd_t r = {in, n, 0, 0, 0, 0};
    do {
        if (read_block(d, &r, limit)) {
            size_t work = r.pos + d->n;
            dfl_free(d);
            d->work = work;
            return 0;
        }
    } while (!d->blk[d->nblk - 1].last);
    d->pad = (int)get(&r, r.cnt & 7);
    d->work = r.pos + d->n;
    return r.pos - (size_t)(r.cnt / 8);
}

/* ---------------- writing ---------------- */

static void put(dfl_wr_t *w, unsigned v, int k) {
    w->acc |= (uint64_t)v << w->cnt; w->cnt += k;
    while (w->cnt >= 8) {
        if (w->pos < w->n) w->out[w->pos++] = (uint8_t)w->acc; else w->bad = 1;
        w->acc >>= 8; w->cnt -= 8;
    }
}

static void make_codes(const uint8_t *len, int n, uint16_t *code) {
    int cnt[17] = {0}, next[17] = {0};
    for (int i = 0; i < n; i++) cnt[len[i]]++;
    cnt[0] = 0;
    for (int l = 1; l < 16; l++) next[l] = (next[l - 1] + cnt[l - 1]) << 1;
    for (int i = 0; i < n; i++) code[i] = len[i] ? (uint16_t)flip((unsigned)next[len[i]]++, len[i]) : 0;
}

void dfl_write(dfl_wr_t *w, const dfl_block_t *b, const uint32_t *tok, const uint8_t *data) {
    put(w, b->last, 1); put(w, b->type, 2);
    if (b->type == 0) {
        put(w, 0, -w->cnt & 7);
        put(w, (unsigned)b->count, 16); put(w, (unsigned)b->count ^ 0xFFFF, 16);
        if (w->bad || b->count > w->n - w->pos) { w->bad = 1; return; }
        memcpy(w->out + w->pos, data, b->count);
        w->pos += b->count;
        return;
    }
    uint8_t ll[288] = {0}, dl[32] = {0};
    uint16_t lc[288], dc[32];
    if (b->type == 1) dfl_fixed(ll, dl);
    else {
        memcpy(ll, b->len, (size_t)b->nlit);
        memcpy(dl, b->len + b->nlit, (size_t)b->ndist);
        uint16_t bc[19];
        make_codes(b->bl, 19, bc);
        put(w, (unsigned)(b->nlit - 257), 5); put(w, (unsigned)(b->ndist - 1), 5); put(w, (unsigned)(b->nbl - 4), 4);
        for (int i = 0; i < b->nbl; i++) put(w, b->bl[dfl_bl_order[i]], 3);
        for (int i = 0; i < b->nrle; i++) {
            int s = b->rle[i] & 255, ex = b->rle[i] >> 8;
            if (s > 18 || !b->bl[s]) { w->bad = 1; return; }
            put(w, bc[s], b->bl[s]);
            if (s >= 16) put(w, (unsigned)ex, s == 16 ? 2 : s == 17 ? 3 : 7);
        }
    }
    make_codes(ll, 288, lc);
    make_codes(dl, 32, dc);
    for (size_t i = 0; i < b->count && !w->bad; i++) {
        uint32_t t = tok[i];
        if (!t) {
            if (!ll[*data]) { w->bad = 1; return; }
            put(w, lc[*data], ll[*data]);
            data++;
            continue;
        }
        int len = DFL_LEN(t), dst = DFL_DST(t), c = dfl_len_code(len), q = dfl_dist_code(dst);
        if (!ll[257 + c] || !dl[q]) { w->bad = 1; return; }
        put(w, lc[257 + c], ll[257 + c]); put(w, (unsigned)(len - lbase[c]), lext[c]);
        put(w, dc[q], dl[q]); put(w, (unsigned)(dst - dbase[q]), dext[q]);
        data += len;
    }
    if (!ll[256]) { w->bad = 1; return; }
    put(w, lc[256], ll[256]);
}

void dfl_finish(dfl_wr_t *w, int pad) {
    if (w->cnt) put(w, (unsigned)pad & ((1u << (8 - w->cnt)) - 1), 8 - w->cnt);
}

/* ---------------- what zlib does ---------------- */

#define TREE_MAX (2 * 288 + 1)

typedef struct { uint32_t f[TREE_MAX]; uint8_t depth[TREE_MAX]; int heap[TREE_MAX], n; } heap_t;

static int before(const heap_t *h, int a, int b) {
    return h->f[a] < h->f[b] || (h->f[a] == h->f[b] && h->depth[a] <= h->depth[b]);
}
static void sift(heap_t *h, int k) {
    int v = h->heap[k];
    for (int j = 2 * k; j <= h->n; j *= 2) {
        if (j < h->n && before(h, h->heap[j + 1], h->heap[j])) j++;
        if (before(h, v, h->heap[j])) break;
        h->heap[k] = h->heap[j];
        k = j;
    }
    h->heap[k] = v;
}

int dfl_tree(const uint32_t *freq, int n, int maxbits, uint8_t *len) {
    heap_t h;
    int max = -1, dad[TREE_MAX] = {0}, bits[TREE_MAX] = {0}, order[TREE_MAX], no = TREE_MAX;
    h.n = 0;
    for (int i = 0; i < n; i++) {
        h.f[i] = freq[i]; h.depth[i] = 0; len[i] = 0;
        if (freq[i]) { h.heap[++h.n] = i; max = i; }
    }
    /* at least two codes, even if one of them is never used */
    while (h.n < 2) {
        int k = max < 2 ? ++max : 0;
        h.f[k] = 1; h.depth[k] = 0;
        h.heap[++h.n] = k;
    }
    for (int i = h.n / 2; i >= 1; i--) sift(&h, i);
    int node = n;
    do {
        int a = h.heap[1];
        h.heap[1] = h.heap[h.n--];
        sift(&h, 1);
        int b = h.heap[1];
        order[--no] = a; order[--no] = b;
        h.f[node] = h.f[a] + h.f[b];
        h.depth[node] = (uint8_t)((h.depth[a] >= h.depth[b] ? h.depth[a] : h.depth[b]) + 1);
        dad[a] = dad[b] = node;
        h.heap[1] = node++;
        sift(&h, 1);
    } while (h.n >= 2);
    order[--no] = h.heap[1];

    int cnt[17] = {0}, over = 0, i;
    bits[order[no]] = 0;
    for (i = no + 1; i < TREE_MAX; i++) {
        int k = order[i], b = bits[dad[k]] + 1;
        if (b > maxbits) { b = maxbits; over++; }
        bits[k] = b;
        if (k < n) cnt[b]++;
    }
    if (over) {
        do {
            int b = maxbits - 1;
            while (!cnt[b]) b--;
            cnt[b]--; cnt[b + 1] += 2; cnt[maxbits]--;
            over -= 2;
        } while (over > 0);
        for (int b = maxbits, at = TREE_MAX; b; b--)
            for (int k = cnt[b]; k; ) {
                int m = order[--at];
                if (m >= n) continue;
                bits[m] = b; k--;
            }
    }
    for (i = 0; i < n; i++) len[i] = i <= max && (freq[i] || h.f[i]) ? (uint8_t)bits[i] : 0;
    return max + 1;
}

static int runs(const uint8_t *len, int n, uint16_t *rle) {
    int k = 0, prev = -1, next = len[0], count = 0, max = next ? 7 : 138, min = next ? 4 : 3;
    for (int i = 0; i < n; i++) {
        int cur = next;
        next = i + 1 < n ? len[i + 1] : 0xFFFF;
        if (++count < max && cur == next) continue;
        if (count < min) while (count--) rle[k++] = (uint16_t)cur;
        else if (cur) {
            if (cur != prev) { rle[k++] = (uint16_t)cur; count--; }
            rle[k++] = (uint16_t)(16 | (count - 3) << 8);
        } else if (count <= 10) rle[k++] = (uint16_t)(17 | (count - 3) << 8);
        else rle[k++] = (uint16_t)(18 | (count - 11) << 8);
        count = 0; prev = cur;
        if (!next) { max = 138; min = 3; }
        else if (cur == next) { max = 6; min = 3; }
        else { max = 7; min = 4; }
    }
    return k;
}

int dfl_runs(const uint8_t *len, int nlit, int ndist, int joined, uint16_t *rle) {
    if (joined) return runs(len, nlit + ndist, rle);
    int k = runs(len, nlit, rle);
    return k + runs(len + nlit, ndist, rle + k);
}
