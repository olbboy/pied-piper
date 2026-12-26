/* dfl_path.c — see dfl_path.h. */
#include "dfl_path.h"
#include <stdlib.h>
#include <string.h>

#define FINE  64                            /* parts of a bit, for DPT_FINE */
#define DEPTH 512                           /* earlier places looked at */
#define MATCHES ((size_t)16 << 20)          /* kept for a block; what comes after goes without */
#define RING  65535                         /* places remembered, less one */

struct dpt {
    const uint8_t *p;                       /* the stream's data */
    size_t    n, pos;
    uint32_t  wsize;
    const uint8_t *s;                       /* the block */
    size_t    len, cap;
    int       take;                         /* matches longer than this are not weighed */
    int       rule, unit;                   /* parts of a bit that costs are in */
    uint32_t *at;                           /* where in `match` those of a place begin */
    uint32_t *match;                        /* length | distance - 1 << 16, both growing */
    size_t    mcap;
    int32_t  *rest, *sofar;                 /* bits from a place to the end, from the start to it */
    uint16_t *came, *go;                    /* the path from the front: last step to, next step from */
    int32_t   lit[256], ln[259], dst[DFL_DIST];
    int32_t   head[1 << 16], son[RING + 1][2];
};

dpt_t *dpt_new(void) { return calloc(1, sizeof(dpt_t)); }

void dpt_free(dpt_t *d) {
    if (!d) return;
    free(d->at); free(d->match); free(d->rest); free(d->sofar); free(d->came); free(d->go);
    free(d);
}

static int grow(void *pp, size_t n, size_t size) {
    void **p = pp, *q = realloc(*p, n * size);
    if (!q) return -1;
    *p = q;
    return 0;
}

void dpt_begin(dpt_t *d, const uint8_t *p, size_t n, uint32_t wsize) {
    d->p = p; d->n = n; d->pos = 0; d->wsize = wsize;
    memset(d->head, 0xFF, sizeof d->head);
}

static uint32_t hash3(const uint8_t *p) {
    return ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16) * 0x9E3779B1u >> 16;
}

/* All that came before with the same hash hangs in a tree, ordered by what
 * follows, younger above older. The way down to where place i belongs meets the
 * nearest match of every length; i then goes on top. */
static size_t matches(dpt_t *d, size_t i, size_t end, uint32_t *out) {
    size_t left = d->n - i, max = left < 258 ? left : 258, best = 2, la = 0, lb = 0, n = 0;
    if (max < 3) return 0;
    const uint8_t *b = d->p + i;
    int32_t *top = &d->head[hash3(b)], *a_ = &d->son[i & RING][0], *b_ = &d->son[i & RING][1];
    int32_t k = *top;
    *top = (int32_t)i;
    for (int depth = 0; k >= 0 && i - (size_t)k <= d->wsize && depth < DEPTH; depth++) {
        const uint8_t *a = d->p + k;
        int32_t *son = d->son[k & RING];
        size_t l = la < lb ? la : lb;
        while (l < max && a[l] == b[l]) l++;
        if (l > best) {
            /* a match cannot leave the block */
            if (best < end - i) out[n++] = (uint32_t)(l < end - i ? l : end - i) | (uint32_t)(i - (size_t)k - 1) << 16;
            best = l;
            if (l == max) { *a_ = son[0]; *b_ = son[1]; return n; }
        }
        if (a[l] < b[l]) { *a_ = k; a_ = &son[1]; k = *a_; la = l; }
        else { *b_ = k; b_ = &son[0]; k = *b_; lb = l; }
    }
    *a_ = *b_ = -1;
    return n;
}

int dpt_block(dpt_t *d, size_t len) {
    size_t nm = 0;
    if (len > DPT_MAX_BLOCK || len > d->n - d->pos) return -1;
    d->s = d->p + d->pos; d->len = len;
    if (len + 1 > d->cap) {
        size_t c = len + 1;
        if (grow(&d->at, c + 1, sizeof *d->at) || grow(&d->rest, c, sizeof *d->rest) || grow(&d->sofar, c, sizeof *d->sofar) ||
            grow(&d->came, c, sizeof *d->came) || grow(&d->go, c, sizeof *d->go)) return -1;
        d->cap = c;
    }
    for (size_t i = 0; i < len; i++) {
        if (nm + 256 > d->mcap) {
            size_t c = d->mcap * 2 + 65536;
            if (grow(&d->match, c, sizeof *d->match)) return -1;
            d->mcap = c;
        }
        d->at[i] = (uint32_t)nm;
        size_t k = matches(d, d->pos + i, d->pos + len, d->match + nm);
        if (nm + k <= MATCHES) nm += k;
    }
    d->at[len] = (uint32_t)nm;
    d->pos += len;
    return 0;
}

static int32_t cap(int32_t v) { return v > DPT_FAR ? DPT_FAR : v; }

/* Goes through the matches at `i` as (length, bits), each length once, at the
 * smallest distance that offers it. */
#define EACH_MATCH(d, i, l, bits) \
    for (uint32_t m_ = (d)->at[i], l = 3; m_ < (d)->at[(i) + 1]; m_++) \
        for (int32_t far_ = dist_bits(d, (d)->match[m_]), bits; l <= ((d)->match[m_] & 0xFFFF) && (bits = far_ + (d)->ln[l], 1); l++)

static int32_t dist_bits(const dpt_t *d, uint32_t m) { return d->dst[dfl_dist_code((int)(m >> 16) + 1)]; }

/* log2(v) in parts of FINE, v > 0. */
static int32_t fine_log(uint32_t v) {
    int l = 31 - __builtin_clz(v);
    uint64_t m = ((uint64_t)v << 32 >> l) >> 1;      /* 1..2 with 31 bits behind the point */
    int32_t r = l;
    for (int f = FINE; f > 1; f /= 2) {
        m = m * m >> 31;
        r *= 2;
        if (m >> 32) { m >>= 1; r++; }
    }
    return r;
}

/* Costs by how often the path that was found uses each symbol. */
static void refine(dpt_t *d) {
    uint32_t fl[DFL_LIT], fd[DFL_DIST], nl = 0, nd = 0;
    dpt_count(d, fl, fd);
    for (int i = 0; i < DFL_LIT; i++) nl += fl[i];
    for (int i = 0; i < DFL_DIST; i++) nd += fd[i];
    int32_t ll = fine_log(nl), dl = nd ? fine_log(nd) : 0;
    d->unit = FINE;
    for (int i = 0; i < 256; i++) if (d->lit[i] < DPT_FAR) d->lit[i] = ll - (fl[i] ? fine_log(fl[i]) : 0);
    for (int l = 3; l < 259; l++) {
        int c = dfl_len_code(l);
        if (d->ln[l] < DPT_FAR) d->ln[l] = ll - (fl[257 + c] ? fine_log(fl[257 + c]) : 0) + dfl_len_extra(c) * FINE;
    }
    for (int i = 0; i < DFL_DIST; i++)
        if (d->dst[i] < DPT_FAR) d->dst[i] = dl - (fd[i] ? fine_log(fd[i]) : 0) + dfl_dist_extra(i) * FINE;
}

static void solve(dpt_t *d);

void dpt_solve(dpt_t *d, const uint8_t *lit, int nlit, const uint8_t *dist, int ndist, int unused, int rule) {
    d->rule = rule >= DPT_FINE ? DPT_FIRST : rule;
    d->take = rule >= DPT_TAKE32 ? 32 << (rule - DPT_TAKE32) : 258;
    d->unit = 1;
    for (int i = 0; i < 256; i++) d->lit[i] = i < nlit && lit[i] ? lit[i] : unused;
    for (int l = 3; l < 259; l++) {
        int c = dfl_len_code(l), s = 257 + c;
        d->ln[l] = (s < nlit && lit[s] ? lit[s] : unused) + dfl_len_extra(c);
    }
    for (int i = 0; i < DFL_DIST; i++) d->dst[i] = (i < ndist && dist[i] ? dist[i] : unused) + dfl_dist_extra(i);
    solve(d);
    if (rule == DPT_FINE) { refine(d); solve(d); }
}

static void solve(dpt_t *d) {
    const size_t n = d->len;
    const int rule = d->rule;
    d->rest[n] = 0;
    for (size_t i = n; i-- > 0; ) {
        int32_t best = d->lit[d->s[i]] + d->rest[i + 1];
        EACH_MATCH(d, i, l, b) if (b + d->rest[i + l] < best) best = b + d->rest[i + l];
        d->rest[i] = cap(best);
    }
    memset(d->go, 0, (n + 1) * sizeof *d->go);
    if (rule == DPT_SHORT) return;
    for (size_t i = 0; i <= n; i++) { d->sofar[i] = DPT_FAR; d->came[i] = 0; }
    d->sofar[0] = 0;
    const int32_t tie = rule == DPT_LAST;
    size_t from = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t b0 = d->sofar[i];
        if (b0 >= DPT_FAR) continue;
        int l1 = d->at[i] < d->at[i + 1] ? (int)(d->match[d->at[i + 1] - 1] & 0xFFFF) : 0;
        if (l1 > d->take) {                 /* the path so far ends here, and the next begins behind it */
            for (size_t k = i; k > from; k -= d->came[k]) d->go[k - d->came[k]] = d->came[k];
            d->go[i] = (uint16_t)l1;
            for (from = i + (size_t)l1; ++i < from; ) d->sofar[i] = DPT_FAR;
            for (size_t k = from; k <= n && k < from + 258; k++) d->sofar[k] = DPT_FAR;
            d->sofar[from] = 0;
            i--;
            continue;
        }
        if (b0 + d->lit[d->s[i]] < d->sofar[i + 1] + tie) { d->sofar[i + 1] = b0 + d->lit[d->s[i]]; d->came[i + 1] = 1; }
        EACH_MATCH(d, i, l, b) if (b0 + b < d->sofar[i + l] + tie) { d->sofar[i + l] = b0 + b; d->came[i + l] = (uint16_t)l; }
    }
    for (size_t i = n; i > from && d->came[i]; i -= d->came[i]) d->go[i - d->came[i]] = d->came[i];
}

static uint32_t at_length(const dpt_t *d, size_t i, uint32_t l) {
    uint32_t m = d->at[i];
    while (m < d->at[i + 1] && (d->match[m] & 0xFFFF) < l) m++;
    return m < d->at[i + 1] ? l | ((d->match[m] >> 16) + 1) << 16 : 0;
}

uint32_t dpt_guess(const dpt_t *d, size_t i) {
    if (d->go[i]) return d->go[i] == 1 ? 0 : at_length(d, i, d->go[i]);
    /* off the path, or searching from the back */
    uint32_t tok = 0;
    int32_t best = d->lit[d->s[i]] + d->rest[i + 1];
    const int32_t tie = d->rule == DPT_FIRST;
    EACH_MATCH(d, i, l, b)
        if (b + d->rest[i + l] < best + tie) { best = b + d->rest[i + l]; tok = l | ((d->match[m_] >> 16) + 1) << 16; }
    return tok;
}

void dpt_count(const dpt_t *d, uint32_t *fl, uint32_t *fd) {
    memset(fl, 0, DFL_LIT * sizeof *fl); memset(fd, 0, DFL_DIST * sizeof *fd);
    fl[256] = 1;
    for (size_t i = 0; i < d->len; ) {
        uint32_t t = dpt_guess(d, i);
        if (!t) { fl[d->s[i++]]++; continue; }
        fl[257 + dfl_len_code(DFL_LEN(t))]++; fd[dfl_dist_code(DFL_DST(t))]++;
        i += (size_t)DFL_LEN(t);
    }
}

int dpt_options(const dpt_t *d, size_t i, dpt_opt_t o[DPT_OPTS]) {
    int n = 0;
    o[n++] = (dpt_opt_t){d->lit[d->s[i]] + d->rest[i + 1] - d->rest[i], 0};
    EACH_MATCH(d, i, l, b) o[n++] = (dpt_opt_t){b + d->rest[i + l] - d->rest[i], l | ((d->match[m_] >> 16) + 1) << 16};
    for (int a = 1; a < n; a++) {           /* stable, and nearly sorted already */
        dpt_opt_t v = o[a];
        int b = a;
        for (; b && o[b - 1].regret > v.regret; b--) o[b] = o[b - 1];
        o[b] = v;
    }
    for (int a = 0; a < n; a++) o[a].regret = (o[a].regret + d->unit - 1) / d->unit;
    return n;
}
