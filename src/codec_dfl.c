/* codec_dfl.c — see codec_dfl.h. */
#include "codec_dfl.h"
#include "cm_tree.h"
#include "dfl_path.h"
#include <stdlib.h>
#include <string.h>

/* ---------------- zlib's search ----------------
 * One table of the last place each three-byte hash was seen, one of the place
 * before that. The limits on how hard to look are what a compression level is. */
typedef struct { uint16_t good, lazy, nice, chain; } level_t;
static const level_t levels[10] = {
    {0, 0, 0, 0}, {4, 4, 8, 4}, {4, 5, 16, 8}, {4, 6, 32, 32}, {4, 4, 16, 16}, {8, 16, 32, 32},
    {8, 16, 128, 128}, {8, 32, 128, 256}, {32, 128, 258, 1024}, {32, 258, 258, 4096},
};
#define FAST(l) ((l) <= 3)             /* takes the first match, never looks ahead */

typedef struct {
    const uint8_t *p;
    size_t   n, ins;                   /* everything before ins has been entered */
    int      level, filtered, hbits;
    uint32_t wsize, maxdist;
    int32_t *head, *prev;
} find_t;

typedef struct { int len, dist; } match_t;

static void find_reset(find_t *f) {
    memset(f->head, 0xFF, sizeof *f->head << 16);
    f->ins = 0;
}

static uint32_t hash3(const find_t *f, size_t at) {
    int s = (f->hbits + 2) / 3;
    const uint8_t *p = f->p + at;
    return (((uint32_t)p[0] << 2 * s) ^ ((uint32_t)p[1] << s) ^ p[2]) & ((1u << f->hbits) - 1);
}

/* Enters positions up to and including `to`. */
static void enter(find_t *f, size_t to) {
    for (; f->ins <= to && f->ins + 3 <= f->n; f->ins++) {
        uint32_t h = hash3(f, f->ins);
        f->prev[f->ins & (f->wsize - 1)] = f->head[h];
        f->head[h] = (int32_t)f->ins;
    }
    if (f->ins <= to) f->ins = to + 1;
}

static int match_len(const uint8_t *a, const uint8_t *b, int max) {
    int l = 0;
    while (l + 8 <= max) {
        uint64_t x, y;
        memcpy(&x, a + l, 8); memcpy(&y, b + l, 8);
        if (x != y) break;
        l += 8;
    }
    while (l < max && a[l] == b[l]) l++;
    return l;
}

/* The match zlib finds at `at`, having one of `had` bytes in hand. */
static match_t search(const find_t *f, size_t at, int had) {
    match_t r = {had, 0};
    if (at + 3 > f->n) return r;
    const level_t *lv = &levels[f->level];
    int32_t cur = f->prev[at & (f->wsize - 1)];
    int64_t limit = (int64_t)at - (int64_t)f->maxdist;
    if (limit < 0) limit = 0;
    int max = f->n - at < 258 ? (int)(f->n - at) : 258, nice = lv->nice < max ? lv->nice : max;
    int chain = had >= lv->good ? lv->chain >> 2 : lv->chain;
    const uint8_t *s = f->p + at;
    /* position 0 doubles as "none", so nothing ever matches there; the first
     * candidate may lie one step further back than the rest */
    if (cur <= 0 || (int64_t)at - cur > f->maxdist || had >= max) return r;
    do {
        const uint8_t *c = f->p + cur;
        if (c[r.len] == s[r.len] && c[0] == s[0] && c[1] == s[1]) {
            int l = match_len(c, s, max);
            if (l > r.len) {
                r.len = l; r.dist = (int)(at - (size_t)cur);
                if (l >= nice) break;
            }
        }
        cur = f->prev[(uint32_t)cur & (f->wsize - 1)];
    } while (cur > limit && --chain > 0);
    if (!FAST(f->level) && r.len <= 5 && r.dist && (f->filtered || (r.len == 3 && r.dist > 4096))) { r.len = 2; r.dist = 0; }
    return r;
}

/* What zlib does next at `at`. In lazy levels that depends on the byte after,
 * and whatever was found there is kept in `next` for the following call. */
typedef struct { match_t next; int ready; } look_t;

static match_t foresee(find_t *f, look_t *k, size_t at) {
    static const match_t literal = {0, 0};
    enter(f, at);
    if (FAST(f->level)) {
        match_t m = search(f, at, 2);
        return m.dist ? m : literal;
    }
    match_t m = k->ready ? k->next : search(f, at, 2);
    k->ready = 0;
    if (!m.dist) return literal;
    if (m.len < levels[f->level].lazy && at + 1 < f->n) {
        enter(f, at + 1);
        match_t q = search(f, at + 1, m.len);
        if (q.dist && q.len > m.len) { k->next = q; k->ready = 1; return literal; }
    }
    return m;
}

/* What really happened; keeps the tables as the encoder's would be. */
static void advance(find_t *f, look_t *k, size_t at, int len) {
    if (len <= 1) return;
    k->ready = 0;
    if (FAST(f->level) && len > levels[f->level].lazy) { enter(f, at); f->ins = at + (size_t)len; }
    else enter(f, at + (size_t)len - 1);
}

/* ---------------- describing one token ---------------- */

enum { F_HIT, F_LIT, F_BEST, F_LEN, F_RANK, F_RANKX, F_DIST, F_LAST, F_TYPE, F_END, F_SAME, F_COUNT,
       F_ZTREE, F_NLIT, F_NDIST, F_CLEN, F_ZRUN, F_RUN, F_EX, F_ZBL, F_BL, F_NBL, F_PAD, F_PARAM, F_BAD,
       F_PHIT, F_PRANK, F_PLIT, F_PCOVER };

struct dflc_model {
    cm_tree_t t;
    find_t    f;
    dpt_t    *path;            /* NULL until a stream needs it */
    size_t    room;            /* data it may still be used on */
    uint32_t  hist;            /* one bit a token: did it go as foreseen? */
    int       lastkind, lastrank;
};

dflc_model_t *dflc_new(void) {
    cm_init();
    dflc_model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->f.head = malloc(sizeof(int32_t) << 16);
    m->f.prev = malloc(sizeof(int32_t) << 15);
    if (!m->f.head || !m->f.prev) { dflc_free(m); return NULL; }
    cm_tree_init(&m->t);
    return m;
}

void dflc_free(dflc_model_t *m) {
    if (!m) return;
    free(m->f.head); free(m->f.prev); dpt_free(m->path); free(m);
}

void dflc_limit(dflc_model_t *m, size_t most) { m->room = most; }

static uint32_t flag(dflc_model_t *m, cm_ac_t *ac, uint32_t v, int id, uint32_t c) {
    const uint32_t x[CT_N] = {0, c, c + 1000, m->hist & 1};
    return cm_tree_code(&m->t, ac, v, 1, id, x);
}

static int lg(int v) { return v ? 32 - __builtin_clz((unsigned)v) : 0; }

#define DEEP 512               /* candidates considered when zlib's guess was wrong */

/* Codes the token at `at` given the guess `g`. Returns it, or ~0 on nonsense. */
static uint32_t code_token(dflc_model_t *m, cm_ac_t *ac, size_t at, match_t g, uint32_t tok) {
    find_t *f = &m->f;
    const uint8_t *s = f->p + at;
    uint32_t want = g.dist ? (uint32_t)g.len | (uint32_t)g.dist << 16 : 0;
    uint32_t gl = (uint32_t)g.len, gd = (uint32_t)lg(g.dist), h = m->hist;
    const uint32_t c0[CT_N] = {
        gl != 0, h & 0xFFFF, (h & 15) | (gl > 15 ? 15 : gl) << 8, (h & 7) | gd << 8 | (uint32_t)(gl > 6 ? 6 : gl) << 16,
        (uint32_t)__builtin_popcount(h) | (uint32_t)(gl != 0) << 8, gl << 8 | (uint32_t)m->lastkind,
        (gl ? 256u : s[0]) | (h & 3) << 16, (uint32_t)(f->n - at < 4 ? f->n - at : 4) | gl << 8,
    };
    int hit = (int)cm_tree_code(&m->t, ac, tok == want, 1, F_HIT, c0);
    m->hist = h << 1 | (uint32_t)hit;
    if (hit) return want;
    size_t left = f->n - at;
    int max = left < 258 ? (int)left : 258;
    if (max < 3) return ~0u;
    if (want) {
        const uint32_t c1[CT_N] = {0, gl, gd | (h & 1) << 8, (uint32_t)m->lastkind, gl << 8 | gd, h & 255, s[0], gl | (h & 7) << 16};
        if (cm_tree_code(&m->t, ac, !tok, 1, F_LIT, c1)) { m->lastkind = 1; return 0; }
    }
    /* another match: how long, compared with the longest there is? */
    int32_t cand[DEEP];
    uint16_t cl[DEEP];
    int nc = 0, best = 0;
    enter(f, at);
    for (int32_t c = f->prev[at & (f->wsize - 1)]; c >= 0 && (size_t)c < at && at - (size_t)c <= f->wsize && nc < DEEP; ) {
        int l = match_len(f->p + c, s, max);
        cand[nc] = c; cl[nc++] = (uint16_t)l;
        if (l > best) best = l;
        int32_t q = f->prev[(uint32_t)c & (f->wsize - 1)];
        if (q >= c) break;
        c = q;
    }
    int len = DFL_LEN(tok), dst = DFL_DST(tok);
    uint32_t b = (uint32_t)best;
    const uint32_t c2[CT_N] = {0, b, gl, b << 8 | gl, h & 15, (uint32_t)m->lastkind | (b > 8) << 8, b == gl, (uint32_t)max};
    if (best >= 3 && cm_tree_code(&m->t, ac, len == best, 1, F_BEST, c2)) len = best;
    else {
        len = (int)cm_tree_code(&m->t, ac, (uint32_t)(len - 3), 8, F_LEN, c2) + 3;
        if (len > max) return ~0u;
    }
    /* and which of the places that offer as much? usually the nearest */
    int rank = 0, i;
    for (i = 0; i < nc; i++) {
        if (cl[i] < len) continue;
        if (at - (size_t)cand[i] == (size_t)dst && !ac->dec) break;
        rank++;
    }
    if (!ac->dec && i == nc) rank = 255;
    if (rank > 255) rank = 255;
    const uint32_t c3[CT_N] = {0, (uint32_t)(len > 20 ? 20 : len), len == best, (uint32_t)m->lastrank, (uint32_t)lg(nc), h & 7, gl == (uint32_t)len, b};
    rank = (int)cm_tree_code(&m->t, ac, (uint32_t)rank, 8, F_RANK, c3);
    m->lastrank = rank > 3 ? 3 : rank;
    m->lastkind = 2 + (len == best) + 2 * (rank == 0);
    if (rank == 255) {
        const uint32_t c4[CT_N] = {0};
        dst = (int)cm_tree_code(&m->t, ac, (uint32_t)(dst - 1), 15, F_DIST, c4) + 1;
        if ((size_t)dst > at || match_len(s - dst, s, len) < len) return ~0u;
    } else if (ac->dec) {
        for (i = 0; i < nc; i++) if (cl[i] >= len && !rank--) break;
        if (i == nc) return ~0u;
        dst = (int)(at - (size_t)cand[i]);
    }
    return (uint32_t)len | (uint32_t)dst << 16;
}

/* ---------------- describing the codes of a block ---------------- */

static int code_tables(dflc_model_t *m, cm_ac_t *ac, dfl_block_t *b, const uint32_t *fl, const uint32_t *fd) {
    dfl_block_t z;             /* the header zlib would write */
    memset(&z, 0, sizeof z);
    uint8_t ld[DFL_DIST];
    z.nlit = dfl_tree(fl, DFL_LIT, 15, z.len);
    z.ndist = dfl_tree(fd, DFL_DIST, 15, ld);
    memcpy(z.len + z.nlit, ld, (size_t)z.ndist);
    int dec = ac->dec, same = 0;
    if (!dec) same = b->nlit == z.nlit && b->ndist == z.ndist && !memcmp(b->len, z.len, (size_t)(z.nlit + z.ndist));
    same = (int)flag(m, ac, (uint32_t)same, F_ZTREE, 0);
    if (same) { b->nlit = z.nlit; b->ndist = z.ndist; memcpy(b->len, z.len, sizeof z.len); }
    else {
        const uint32_t c0[CT_N] = {0, (uint32_t)z.nlit}, c1[CT_N] = {0, (uint32_t)z.ndist};
        b->nlit = (int)cm_tree_code(&m->t, ac, (uint32_t)(b->nlit - 257), 5, F_NLIT, c0) + 257;
        b->ndist = (int)cm_tree_code(&m->t, ac, (uint32_t)(b->ndist - 1), 5, F_NDIST, c1) + 1;
        if (b->nlit > DFL_LIT || b->ndist > DFL_DIST) return -1;
        int d1 = 0, d2 = 0, prev = 0;
        for (int i = 0; i < b->nlit + b->ndist; i++) {
            int in = i < b->nlit, k = in ? i : i - b->nlit;
            int g = in ? (k < z.nlit ? z.len[k] : 0) : (k < z.ndist ? ld[k] : 0);
            uint32_t fr = in ? fl[k] : fd[k], q = (uint32_t)(lg((int)fr) > 15 ? 15 : lg((int)fr)), G = (uint32_t)g;
            const uint32_t c[CT_N] = {G | (uint32_t)in << 8, G | (uint32_t)(d1 + 16) << 8, G | (uint32_t)(d1 + 16) << 8 | (uint32_t)(d2 + 16) << 16,
                                      G | q << 8, G | (uint32_t)prev << 8, q | (uint32_t)in << 8, G | (fr > 15 ? 15 : fr) << 8 | 1u << 20,
                                      (uint32_t)prev | (fr != 0) << 8};
            int l = (int)cm_tree_code(&m->t, ac, b->len[i], 4, F_CLEN, c);
            b->len[i] = (uint8_t)l;
            if (g && l) { d2 = d1; d1 = l - g; }
            prev = l;
        }
    }
    if (!b->len[256]) return -1;

    uint16_t run[2][DFL_LIT + DFL_DIST + 4];
    int all = b->nlit + b->ndist, nr[2], how = 2;
    for (int j = 0; j < 2; j++) nr[j] = dfl_runs(b->len, b->nlit, b->ndist, j, run[j]);
    if (!dec)
        for (int j = 1; j >= 0; j--)
            if (nr[j] == b->nrle && !memcmp(run[j], b->rle, (size_t)nr[j] * sizeof **run)) how = j;
    const uint32_t c2[CT_N] = {0, (uint32_t)same};
    how = (int)cm_tree_code(&m->t, ac, (uint32_t)how, 2, F_ZRUN, c2);
    if (how < 2) { b->nrle = nr[how]; memcpy(b->rle, run[how], (size_t)nr[how] * sizeof **run); }
    else {
        /* step by step: how much of the run ahead does each symbol take? */
        int at = 0, k = 0;
        while (at < all) {
            int v = b->len[at], ahead = 1;
            while (at + ahead < all && b->len[at + ahead] == v && ahead < 138) ahead++;
            int back = at && b->len[at - 1] == v;
            int s = dec ? 0 : b->rle[k] & 255, ex = dec ? 0 : b->rle[k] >> 8;
            const uint32_t c[CT_N] = {(uint32_t)!v, (uint32_t)(ahead | !v << 8), (uint32_t)(ahead | back << 8 | !v << 9), (uint32_t)(back | !v << 1)};
            int kind = (int)cm_tree_code(&m->t, ac, (uint32_t)(s < 16 ? 0 : s - 15), 2, F_RUN, c);
            if (kind == 0) { s = v; ex = 0; at++; }
            else {
                s = 15 + kind;
                int nb = s == 16 ? 2 : s == 17 ? 3 : 7;
                ex = (int)cm_tree_code(&m->t, ac, (uint32_t)ex, nb, F_EX, c);
                int take = (s == 18 ? 11 : 3) + ex;
                if (take > all - at || (s == 16 ? !at : v != 0)) return -1;
                for (int i = 0; i < take; i++) if (b->len[at + i] != (s == 16 ? b->len[at - 1] : 0)) return -1;
                at += take;
            }
            b->rle[k++] = (uint16_t)(s | ex << 8);
        }
        b->nrle = k;
    }
    uint32_t fb[19] = {0};
    for (int i = 0; i < b->nrle; i++) fb[b->rle[i] & 255]++;
    dfl_tree(fb, 19, 7, z.bl);
    same = !dec && !memcmp(z.bl, b->bl, 19);
    if (flag(m, ac, (uint32_t)same, F_ZBL, 0)) memcpy(b->bl, z.bl, 19);
    else for (int i = 0; i < 19; i++) {
        const uint32_t c[CT_N] = {z.bl[i], fb[i] > 7 ? 7 : fb[i], (uint32_t)i, z.bl[i] | (fb[i] != 0) << 8};
        b->bl[i] = (uint8_t)cm_tree_code(&m->t, ac, b->bl[i], 3, F_BL, c);
    }
    int nbl = 19;
    while (nbl > 4 && !b->bl[dfl_bl_order[nbl - 1]]) nbl--;
    const uint32_t c3[CT_N] = {0};
    b->nbl = nbl + (int)cm_tree_code(&m->t, ac, (uint32_t)(b->nbl - nbl), 4, F_NBL, c3);
    return b->nbl > 19 ? -1 : 0;
}

/* ---------------- a whole stream ---------------- */

static void set_find(dflc_model_t *m, const uint8_t *p, size_t n, int wbits, int param) {
    find_t *f = &m->f;
    f->p = p; f->n = n;
    f->level = param % 10; f->filtered = param / 10 & 1; f->hbits = param >= 20 ? 16 : 15;
    f->wsize = 1u << wbits;
    f->maxdist = f->wsize - 262;
    find_reset(f);
    m->hist = ~0u; m->lastkind = m->lastrank = 0;
}

/* The bits behind the last code, with which the stream is complete. */
static int code_pad(dflc_model_t *m, cm_ac_t *ac, const dfl_t *d, dfl_wr_t *w) {
    const uint32_t c[CT_N] = {0};
    int pad = (int)cm_tree_code(&m->t, ac, ac->dec ? 0 : (uint32_t)d->pad, 7, F_PAD, c);
    if (ac->dec) { dfl_finish(w, pad); if (w->bad || w->pos != w->n) return -1; }
    return ac->overflow ? -1 : 0;
}

/* How often a setting guesses wrong over the first tokens. */
static size_t misses(dflc_model_t *m, const dfl_t *d, int wbits, int param, size_t sample, size_t giveup) {
    set_find(m, d->plain, d->n, wbits, param);
    look_t k = {{0, 0}, 0};
    size_t at = 0, bad = 0, seen = 0;
    for (size_t b = 0; b < d->nblk; b++) {
        const dfl_block_t *q = &d->blk[b];
        if (!q->type) { at += q->count; k.ready = 0; continue; }
        for (size_t i = 0; i < q->count; i++) {
            if (seen++ >= sample) return bad;
            uint32_t t = d->tok[q->from + i];
            match_t g = foresee(&m->f, &k, at);
            if (t != (g.dist ? (uint32_t)g.len | (uint32_t)g.dist << 16 : 0)) { if (++bad >= giveup) return bad; }
            int len = t ? DFL_LEN(t) : 1;
            advance(&m->f, &k, at, len);
            at += (size_t)len;
        }
    }
    return bad;
}

/* ---------------- encoders that search for the cheapest path ---------------- */

#define RULE0 40               /* first of the settings that stand for a rule */

static void lengths_of(const dfl_block_t *b, uint8_t *lit, uint8_t *dist) {
    if (b->type == 1) { dfl_fixed(lit, dist); return; }
    memset(lit, 0, 288); memset(dist, 0, 32);
    memcpy(lit, b->len, (size_t)b->nlit);
    memcpy(dist, b->len + b->nlit, (size_t)b->ndist);
}

static size_t covers(const dfl_t *d, const dfl_block_t *b) {
    size_t n = 0;
    if (!b->type) return b->count;
    for (size_t i = 0; i < b->count; i++) n += d->tok[b->from + i] ? (size_t)DFL_LEN(d->tok[b->from + i]) : 1;
    return n;
}

/* The rule that guesses best over the first tokens, or -1 if none comes near a
 * search that is `bad` times wrong. */
static int find_rule(dflc_model_t *m, const dfl_t *d, int wbits, size_t sample, size_t bad) {
    size_t seen = 0, wrong[DPT_RULES] = {0};
    int best = 0;
    dpt_begin(m->path, d->plain, d->n, 1u << wbits);
    for (size_t b = 0; b < d->nblk && seen < sample; b++) {
        const dfl_block_t *q = &d->blk[b];
        size_t n = covers(d, q);
        uint8_t lit[288], dist[32];
        if (dpt_block(m->path, n)) return -1;
        if (q->type) lengths_of(q, lit, dist);
        for (int r = 0; r < DPT_RULES && q->type; r++) {
            dpt_solve(m->path, lit, 288, dist, 32, DPT_FAR, r);
            for (size_t i = 0, k = 0; i < q->count && seen + i < sample; i++) {
                uint32_t t = d->tok[q->from + i];
                wrong[r] += t != dpt_guess(m->path, k);
                k += t ? (size_t)DFL_LEN(t) : 1;
            }
        }
        if (q->type) seen += q->count;
    }
    for (int r = 1; r < DPT_RULES; r++) if (wrong[r] < wrong[best]) best = r;
    return wrong[best] < bad * 2 ? best : -1;
}

/* Codes the token `at` bytes into the block under way, which ends `left` on. */
static uint32_t code_step(dflc_model_t *m, cm_ac_t *ac, const uint8_t *s, size_t at, size_t from, size_t left, uint32_t tok) {
    dpt_opt_t o[DPT_OPTS];
    uint32_t want = dpt_guess(m->path, at), gl = want ? (uint32_t)DFL_LEN(want) : 1, h = m->hist;
    int n = dpt_options(m->path, at, o), ties = 0, near = 0;
    while (ties < n && ties < 3 && !o[ties].regret) ties++;
    near = ties < n && ties < 3 ? (o[ties].regret > 15 ? 15 : (int)o[ties].regret) : 0;
    uint32_t T = (uint32_t)ties, kind = gl > 6 ? 6 : gl, N = (uint32_t)near | T << 4;
    const uint32_t c0[CT_N] = {T, T | kind << 2, T | (h & 255) << 2, N, N | kind << 8, T | (h & 7) << 2 | gl << 8,
                               T | (uint32_t)__builtin_popcount(h) << 2, N | (h & 15) << 8};
    int hit = (int)cm_tree_code(&m->t, ac, tok == want, 1, F_PHIT, c0);
    m->hist = h << 1 | (uint32_t)hit;
    if (hit) return want;
    /* else one of the others, or a match farther away than it needed to be */
    int r = 0, k = 0;
    if (!ac->dec) {
        for (; k < n && o[k].tok != tok; k++) r += o[k].tok != want;
        if (k == n || r > 255) r = 255;
    }
    const uint32_t c1[CT_N] = {0, T, N, kind, T | kind << 2, gl, (uint32_t)m->lastrank, h & 15};
    r = (int)cm_tree_code(&m->t, ac, (uint32_t)r, 8, F_PRANK, c1);
    m->lastrank = r > 7 ? 7 : r;
    if (r < 255) {
        if (!ac->dec) return tok;
        for (k = 0; k < n; k++) if (o[k].tok != want && !r--) return o[k].tok;
        return ~0u;
    }
    const uint32_t c2[CT_N] = {0, gl};
    if (cm_tree_code(&m->t, ac, !tok, 1, F_PLIT, c2)) return 0;
    uint32_t len = cm_tree_code(&m->t, ac, (uint32_t)(DFL_LEN(tok) - 3), 8, F_LEN, c2) + 3;
    uint32_t dst = cm_tree_code(&m->t, ac, (uint32_t)(DFL_DST(tok) - 1), 15, F_DIST, c2) + 1;
    if (len > left || dst > from + at || match_len(s + at - dst, s + at, (int)len) < (int)len) return ~0u;
    return len | dst << 16;
}

/* Tables come before the tokens here. To foresee them, solve the block with the
 * codes of the last one, and once more with those that would have suited it. */
static void foresee_codes(dpt_t *p, const uint8_t *lit, const uint8_t *dist, uint32_t *fl, uint32_t *fd) {
    uint8_t l[288] = {0}, q[32] = {0};
    dpt_solve(p, lit, 288, dist, 32, 13, DPT_SHORT);
    dpt_count(p, fl, fd);
    dfl_tree(fl, DFL_LIT, 15, l); dfl_tree(fd, DFL_DIST, 15, q);
    dpt_solve(p, l, 288, q, 32, 13, DPT_SHORT);
    dpt_count(p, fl, fd);
}

static int run_paths(dflc_model_t *m, cm_ac_t *ac, const dfl_t *d, const uint8_t *p, size_t n, int wbits, int rule, dfl_wr_t *w) {
    const int dec = ac->dec;
    uint8_t lit[288], dist[32];
    uint32_t *tb = NULL;
    size_t at = 0, tcap = 0;
    int rc = -1, last = 0;
    dfl_fixed(lit, dist);
    dpt_begin(m->path, p, n, 1u << wbits);
    m->hist = ~0u; m->lastkind = m->lastrank = 0;
    for (size_t bi = 0; !last; bi++) {
        dfl_block_t mine, *b = &mine;
        if (dec) memset(b, 0, sizeof *b); else *b = d->blk[bi];
        size_t left = n - at, len = dec ? 0 : covers(d, b);
        const uint32_t ct[CT_N] = {0, left == 0};
        b->type = (uint8_t)cm_tree_code(&m->t, ac, b->type, 2, F_TYPE, ct);
        if (b->type > 2) goto done;
        int all = (int)flag(m, ac, len == left, F_END, 64 | b->type);
        b->last = (uint8_t)flag(m, ac, b->last, F_LAST, 64 | (uint32_t)all);
        last = b->last;
        if (last && !all) goto done;
        len = all ? left : cm_tree_big(&m->t, ac, (uint32_t)len, F_PCOVER, ct);
        if (len > left || (b->type ? len > DPT_MAX_BLOCK : len > 65535)) goto done;
        if (dpt_block(m->path, len)) goto done;
        if (b->type) {
            uint32_t fl[DFL_LIT], fd[DFL_DIST];
            if (b->type == 2) {
                foresee_codes(m->path, lit, dist, fl, fd);
                if (code_tables(m, ac, b, fl, fd)) goto done;
            }
            uint8_t now[288], dnow[32];
            lengths_of(b, now, dnow);
            dpt_solve(m->path, now, 288, dnow, 32, DPT_FAR, rule);
            if (b->type == 2) { memcpy(lit, now, sizeof lit); memcpy(dist, dnow, sizeof dist); }
            size_t i = 0;
            for (size_t k = 0; k < len; i++) {
                uint32_t t = code_step(m, ac, p + at, k, at, len - k, dec ? 0 : d->tok[b->from + i]);
                if (t == ~0u || ac->overflow) goto done;
                if (dec) {
                    if (i == tcap) {
                        uint32_t *q = realloc(tb, (tcap = tcap * 2 + 4096) * sizeof *tb);
                        if (!q) goto done;
                        tb = q;
                    }
                    tb[i] = t;
                }
                k += t ? (size_t)DFL_LEN(t) : 1;
            }
            b->count = i;
        } else b->count = len;
        if (ac->overflow) goto done;
        if (dec) {
            dfl_write(w, b, tb, p + at);
            if (w->bad) goto done;
        }
        at += len;
    }
    if (at == n) rc = code_pad(m, ac, d, w);
done:
    free(tb);
    return rc;
}

static int run(dflc_model_t *m, cm_ac_t *ac, const dfl_t *d, const uint8_t *p, size_t n, int wbits, int param, dfl_wr_t *w) {
    const int dec = ac->dec;
    set_find(m, p, n, wbits, param);
    look_t k = {{0, 0}, 0};
    size_t at = 0, tcap = 0, expect = param >= 20 ? 32767 : 16383;
    uint32_t *tb = NULL;
    int rc = -1, last = 0, ptype = 2;
    for (size_t bi = 0; !last; bi++) {
        dfl_block_t mine, *b = &mine;
        if (dec) memset(b, 0, sizeof *b); else *b = d->blk[bi];
        size_t start = at;
        /* does it hold all that is left? if not, how much? */
        size_t left = n - at, cover = 0;
        if (!dec) {
            if (b->type) for (size_t i = 0; i < b->count; i++) cover += d->tok[b->from + i] ? (size_t)DFL_LEN(d->tok[b->from + i]) : 1;
            else cover = b->count;
        }
        const uint32_t ct[CT_N] = {0, (uint32_t)ptype, left == 0, (uint32_t)ptype | (left == 0) << 4};
        b->type = (uint8_t)cm_tree_code(&m->t, ac, b->type, 2, F_TYPE, ct);
        if (b->type > 2) goto done;
        int all = (int)flag(m, ac, cover == left, F_END, (uint32_t)(b->type | (left == 0) << 2 | (left < 20000) << 3));
        b->last = (uint8_t)flag(m, ac, b->last, F_LAST, (uint32_t)(all | b->type << 1));
        last = b->last;
        if (last && !all) goto done;         /* the stream ends with its data */
        if (!all) {
            if (flag(m, ac, b->count == expect, F_SAME, (uint32_t)b->type)) b->count = expect;
            else {
                const uint32_t c[CT_N] = {0, b->type};
                b->count = cm_tree_big(&m->t, ac, (uint32_t)b->count, F_COUNT, c);
            }
            expect = b->count;
        } else if (dec) b->count = b->type ? ~(size_t)0 : left;
        if (b->type) {
            uint32_t fl[DFL_LIT] = {0}, fd[DFL_DIST] = {0};
            size_t i = 0;
            for (; i < b->count && !(all && at >= n); i++) {
                if (at >= n) goto done;
                uint32_t t = code_token(m, ac, at, foresee(&m->f, &k, at), dec ? 0 : d->tok[b->from + i]);
                if (t == ~0u || ac->overflow) goto done;
                int len = 1;
                if (t) {
                    len = DFL_LEN(t);
                    fl[257 + dfl_len_code(len)]++; fd[dfl_dist_code(DFL_DST(t))]++;
                } else fl[p[at]]++;
                if (dec) {
                    if (i == tcap) {
                        uint32_t *q = realloc(tb, (tcap = tcap * 2 + 4096) * sizeof *tb);
                        if (!q) goto done;
                        tb = q;
                    }
                    tb[i] = t;
                }
                advance(&m->f, &k, at, len);
                at += (size_t)len;
            }
            b->count = i;
            fl[256] = 1;
            if (b->type == 2 && code_tables(m, ac, b, fl, fd)) goto done;
        } else {
            if (b->count > left || b->count > 65535) goto done;
            at += b->count;
            if (at) enter(&m->f, at - 1);
            k.ready = 0;
        }
        ptype = b->type;
        if (ac->overflow) goto done;
        if (dec) {
            dfl_write(w, b, tb, p + start);
            if (w->bad) goto done;
        }
    }
    if (at == n) rc = code_pad(m, ac, d, w);
done:
    free(tb);
    return rc;
}

static int run_either(dflc_model_t *m, cm_ac_t *ac, const dfl_t *d, int wbits, int param) {
    const uint32_t c[CT_N] = {0};
    cm_tree_code(&m->t, ac, (uint32_t)param, 6, F_PARAM, c);
    if (param >= RULE0) return run_paths(m, ac, d, d->plain, d->n, wbits, param - RULE0, NULL);
    return run(m, ac, d, d->plain, d->n, wbits, param, NULL);
}

/* The size a stream comes to with a setting, leaving the model as it was. */
static size_t trial(dflc_model_t *m, const dfl_t *d, int wbits, int param, const cm_tree_t *was, uint8_t *sink, size_t cap) {
    cm_ac_t ac;
    cm_enc_init(&ac, sink, cap);
    int rc = run_either(m, &ac, d, wbits, param);
    size_t n = rc ? 0 : cm_enc_flush(&ac);
    m->t = *was;
    return n ? n : ~(size_t)0;
}

int dflc_encode(dflc_model_t *m, cm_ac_t *ac, const dfl_t *d, int wbits) {
    /* the setting that explains the beginning best */
    size_t bad = ~(size_t)0;
    int param = 6;
    static const uint8_t order[9] = {6, 9, 1, 5, 8, 7, 4, 3, 2};
    for (int i = 0; i < 9 && bad; i++) {
        size_t b = misses(m, d, wbits, order[i], 6000, bad);
        if (b < bad) { bad = b; param = order[i]; }
    }
    for (int v = 10; v <= 30 && bad; v += 10) {
        size_t b = misses(m, d, wbits, param % 10 + v, 6000, bad);
        if (b < bad) { bad = b; param = param % 10 + v; }
    }
    if (param < 20 && d->nblk > 1 && d->blk[0].count == 32767) param += 20;
    /* worth a look unless zlib explains nearly all of it */
    size_t few = d->ntok < 6000 ? d->ntok : 6000;
    int fits = bad > 8 && bad * 400 > few && d->n <= m->room && (m->path || (m->path = dpt_new()) != NULL);
    for (size_t b = 0; b < d->nblk && fits; b++) fits = covers(d, &d->blk[b]) <= DPT_MAX_BLOCK;
    int rule = -1;
    if (fits) rule = find_rule(m, d, wbits, 30000, misses(m, d, wbits, param, 30000, ~(size_t)0));
    if (rule >= 0) {
        size_t cap = d->ntok * 4 + 65536;
        cm_tree_t *was = malloc(sizeof *was);
        uint8_t *sink = malloc(cap);
        if (was && sink) {
            *was = m->t;
            size_t a = trial(m, d, wbits, param, was, sink, cap);
            if (trial(m, d, wbits, RULE0 + rule, was, sink, cap) < a) param = RULE0 + rule;
        }
        free(was); free(sink);
        if (!was || !sink) return -1;
    }
    if (param >= RULE0) m->room -= d->n;
    return run_either(m, ac, d, wbits, param);
}

int dflc_decode(dflc_model_t *m, cm_ac_t *ac, const uint8_t *plain, size_t nplain, int wbits,
                uint8_t *out, size_t n) {
    const uint32_t c[CT_N] = {0};
    int param = (int)cm_tree_code(&m->t, ac, 0, 6, F_PARAM, c);
    dfl_wr_t w = {out, n, 0, 0, 0, 0};
    if (param >= RULE0 && param < RULE0 + DPT_RULES) {
        if (nplain > m->room || (!m->path && !(m->path = dpt_new()))) return -1;
        m->room -= nplain;
        return run_paths(m, ac, NULL, plain, nplain, wbits, param - RULE0, &w);
    }
    if (param >= RULE0 || param % 10 == 0) return -1;
    return run(m, ac, NULL, plain, nplain, wbits, param, &w);
}
