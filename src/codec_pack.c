/* codec_pack.c — see codec_pack.h.
 *
 * Block payload, all sizes seven bits a byte:
 *   size and coded size of the plan, the plan
 *   size and coded size of the text, the text
 *   size of the noise, the noise: bytes that no model would make smaller
 *   the rest: one arithmetic-coded stream of coefficients and deflate choices
 *
 * The plan lists the parts of text and noise in turn, then describes the block as a node: how
 * many plain bytes, then a piece, and so on to the end. A piece holds a node of
 * its own (a JPEG's markers, a stream's data), which is built before the piece. */
#include "codec_pack.h"
#include "codec_cm.h"
#include "codec_dfl.h"
#include "codec_jpg.h"
#include "crc32.h"
#include "pack_dict.h"
#include <stdlib.h>
#include <string.h>

enum { P_END, P_JPEG, P_DEFLATE, P_ZLIB, P_IDAT };   /* P_ZLIB: a checksum follows */

#define MAX_DEPTH  6
#define MAX_CHUNKS 65536
#define MIN_JPEG   128         /* smaller finds are not worth describing */
#define MIN_STREAM 40

/* How much a block of n bytes may unfold into. Both sides hold to it. */
static size_t text_limit(size_t n) {
    size_t m = (size_t)256 << 20;
    return n > m / 24 ? m : n * 24 + ((size_t)4 << 20);
}

typedef struct { int stride, unit; } shape_t;
static const shape_t plain = {4, 1};
#define NOISE 1                /* a stride no text has */

typedef struct {
    jpg_buf_t plan, text, noise;
    cmc_seg_t *seg;
    size_t     nseg, segcap;
    size_t     budget;         /* bytes that may still be unfolded */
    size_t     total;          /* size of the block, for sizing models */
    size_t     wasted;         /* bytes read in vain, looking for streams */
    cm_ac_t    ac;
    jpgc_model_t *jm;
    dflc_model_t *dm;
    int        pieces, bad;
    /* reading */
    const uint8_t *pp, *pend, *tp, *tend;
} pk_t;

static size_t dictionary(uint8_t **out) {
    static const struct { const void *p; size_t n; } part[] = {
        {dict_office, sizeof dict_office - 1}, {dict_jpeg_a, sizeof dict_jpeg_a}, {dict_dc0, sizeof dict_dc0},
        {dict_ac0, sizeof dict_ac0}, {dict_dc1, sizeof dict_dc1}, {dict_ac1, sizeof dict_ac1}, {dict_jpeg_b, sizeof dict_jpeg_b},
    };
    size_t n = 0, k = sizeof part / sizeof *part;
    for (size_t i = 0; i < k; i++) n += part[i].n;
    uint8_t *d = *out = malloc(n);
    if (!d) return 0;
    for (size_t i = 0; i < k; i++) { memcpy(d, part[i].p, part[i].n); d += part[i].n; }
    return n;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t adler32(const uint8_t *p, size_t n) {
    uint32_t a = 1, b = 0;
    while (n) {
        size_t m = n < 5552 ? n : 5552;              /* no overflow this far */
        n -= m;
        while (m--) { a += *p++; b += a; }
        a %= 65521; b %= 65521;
    }
    return b << 16 | a;
}
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void free_pk(pk_t *k) {
    free(k->plan.p); free(k->text.p); free(k->noise.p); free(k->seg);
    jpgc_free(k->jm); dflc_free(k->dm);
}

/* ---------------- taking apart ---------------- */

static void add_part(pk_t *k, const uint8_t *p, size_t n, shape_t s) {
    if (!n) return;
    int loud = s.stride == NOISE;
    jpg_put(loud ? &k->noise : &k->text, p, n);
    if (s.stride == plain.stride && s.unit == plain.unit && n >= 16384) s.stride = cmc_stride(p, n);
    if (k->nseg) {
        cmc_seg_t *l = &k->seg[k->nseg - 1];
        /* short stretches go along with what came before */
        if ((l->stride == s.stride && l->unit == s.unit) || (n < 256 && !loud && l->stride == plain.stride)) { l->len += n; return; }
    }
    if (k->nseg == k->segcap) {
        cmc_seg_t *q = realloc(k->seg, (k->segcap = k->segcap * 2 + 16) * sizeof *q);
        if (!q) { k->bad = 1; return; }
        k->seg = q;
    }
    k->seg[k->nseg++] = (cmc_seg_t){n, s.stride, s.unit};
}

/* Video, encrypted data, archives in formats unknown here: as many of one byte
 * as of any other. Trying hard on those takes minutes and gains nothing. */
#define NOISE_RUN 32768
static int is_noise(const uint8_t *p) {
    uint32_t c[256] = {0};
    for (int i = 0; i < NOISE_RUN; i++) c[p[i]]++;
    int64_t x = 0;                                   /* chi-squared; 255 +- 23 when random */
    for (int i = 0; i < 256; i++) { int64_t d = (int64_t)c[i] - NOISE_RUN / 256; x += d * d; }
    return x / (NOISE_RUN / 256) < 800;
}

static void add_text(pk_t *k, const uint8_t *p, size_t n, shape_t s) {
    size_t from = 0;
    if (s.stride == plain.stride)
        for (size_t i = 0; n - i >= NOISE_RUN; ) {
            if (!is_noise(p + i)) { i += NOISE_RUN; continue; }
            add_part(k, p + from, i - from, s);
            from = i;
            while (n - i >= NOISE_RUN && is_noise(p + i)) i += NOISE_RUN;
            add_part(k, p + from, i - from, (shape_t){NOISE, 1});
            from = i;
        }
    add_part(k, p + from, n - from, s);
}

static void take_apart(pk_t *k, const uint8_t *p, size_t n, int depth, shape_t shape);

/* Writes how many plain bytes lead up to a piece, and those bytes. */
static void lead_in(pk_t *k, const uint8_t *p, size_t from, size_t to, shape_t shape, int piece) {
    jpg_put_num(&k->plan, to - from);
    add_text(k, p + from, to - from, shape);
    jpg_put_num(&k->plan, (uint64_t)piece);
    k->pieces++;
}

static size_t try_jpeg(pk_t *k, const uint8_t *p, size_t from, size_t at, size_t n, int depth, shape_t shape) {
    jpg_t j;
    jpg_buf_t head = {0}, side = {0};
    size_t used = jpg_read(&j, p + at, n - at, &head, &side);
    if (used) {
        if (used < MIN_JPEG + head.n || head.n > k->budget) used = 0;
        else {
            k->budget -= head.n;
            lead_in(k, p, from, at, shape, P_JPEG);
            jpg_put_num(&k->plan, used); jpg_put_num(&k->plan, head.n); jpg_put_num(&k->plan, side.n);
            jpg_put(&k->plan, side.p, side.n);
            take_apart(k, head.p, head.n, depth + 1, plain);
            if (!k->jm) k->jm = jpgc_new(k->total);
            if (!k->jm || jpgc_code(k->jm, &k->ac, &j)) k->bad = 1;
        }
        jpg_free(&j);
    }
    free(head.p); free(side.p);
    return used;
}

/* A zlib header proves little, and data of any kind can pass for a stream with
 * the fixed codes. The checksum at the end is what tells. */
enum { SUM_NONE, SUM_MUST, SUM_MAY };

static size_t try_deflate(pk_t *k, const uint8_t *p, size_t from, size_t at, size_t n, int wbits, size_t min,
                          int depth, shape_t shape, shape_t inner, int sum) {
    dfl_t d;
    if (k->wasted > k->total * 8 + (1 << 24)) return 0;
    size_t used = dfl_read(&d, p + at, n - at, k->budget), work = d.work;
    int zlib = used && sum && n - at - used >= 4 && adler32(d.plain, d.n) == be32(p + at + used);
    if (sum == SUM_MUST && !zlib) used = 0;
    if (used < min || d.n < min) used = 0;
    /* a distance beyond the window the header promised */
    for (size_t i = 0; i < d.ntok && used; i++) if (DFL_DST(d.tok[i]) > 1 << wbits) used = 0;
    if (used) {
        k->budget -= d.n;
        lead_in(k, p, from, at, shape, zlib ? P_ZLIB : P_DEFLATE);
        jpg_put_num(&k->plan, used); jpg_put_num(&k->plan, d.n); jpg_put_num(&k->plan, (uint64_t)wbits);
        if (inner.stride > 4 && d.n % (size_t)inner.stride) inner = plain;
        take_apart(k, d.plain, d.n, depth + 1, inner);
        if (!k->dm) k->dm = dflc_new();
        if (!k->dm || dflc_encode(k->dm, &k->ac, &d, wbits)) k->bad = 1;
    } else k->wasted += work;
    dfl_free(&d);
    return used && zlib ? used + 4 : used;
}

static int zlib_header(const uint8_t *p) {
    return (p[0] & 15) == 8 && p[0] >> 4 <= 7 && p[0] >> 4 >= 1 && !(p[1] & 32) && (p[0] << 8 | p[1]) % 31 == 0;
}

/* The IDAT chunks of a PNG hold one zlib stream between them. */
static size_t try_idat(pk_t *k, const uint8_t *p, size_t from, size_t at, size_t n, int depth, shape_t shape, shape_t rows) {
    size_t q = at, sum = 0, count = 0;
    while (n - q >= 12 && !memcmp(p + q + 4, "IDAT", 4) && count < MAX_CHUNKS) {
        size_t l = be32(p + q);
        if (l > n - q - 12 || pp_crc32(0, p + q + 4, l + 4) != be32(p + q + 8 + l)) break;
        sum += l; q += l + 12; count++;
    }
    if (!count || sum < MIN_STREAM || sum > k->budget) return 0;
    uint8_t *z = malloc(sum);
    if (!z) return 0;
    size_t o = 0;
    for (size_t c = at; c < q; ) { size_t l = be32(p + c); memcpy(z + o, p + c + 8, l); o += l; c += l + 12; }
    dfl_t d;
    size_t used = 0;
    if (zlib_header(z)) { used = dfl_read(&d, z + 2, sum - 2, k->budget); if (used) dfl_free(&d); }
    if (used) {
        k->budget -= sum;
        lead_in(k, p, from, at, shape, P_IDAT);
        jpg_put_num(&k->plan, count);
        size_t prev = 0;
        for (size_t c = at; c < q; ) {               /* they tend to be of one size */
            size_t l = be32(p + c);
            jpg_put_num(&k->plan, l == prev ? 0 : l + 1);
            prev = l; c += l + 12;
        }
        take_apart(k, z, sum, depth + 1, rows);
    }
    free(z);
    return used ? q - at : 0;
}

static void take_apart(pk_t *k, const uint8_t *p, size_t n, int depth, shape_t shape) {
    size_t from = 0, i = 0;
    shape_t rows = plain;                            /* of the PNG we are in */
    shape_t inside = shape;                          /* what the zlib stream of IDAT holds */
    if (depth > 0 && n > 3 && p[0] == 0xFF && p[1] == 0xD8) i = 2;     /* markers: not again */
    int idat = shape.stride > 4 && n > 2 && zlib_header(p);
    if (idat) shape = plain;
    while (i + 16 < n && depth < MAX_DEPTH && !k->bad) {
        const uint8_t *s = p + i;
        size_t skip = 0, used = 0;
        switch (s[0]) {
        case 0xFF:
            if (s[1] == 0xD8 && s[2] == 0xFF) used = try_jpeg(k, p, from, i, n, depth, shape);
            break;
        case 'P':                                    /* zip, a local file header */
            if (s[1] == 'K' && s[2] == 3 && s[3] == 4 && n - i > 30 && s[8] == 8 && s[9] == 0) {
                skip = 30 + (size_t)(s[26] | s[27] << 8) + (size_t)(s[28] | s[29] << 8);
                if (skip < n - i) used = try_deflate(k, p, from, i + skip, n, 15, MIN_STREAM, depth, shape, plain, SUM_NONE);
            }
            break;
        case 0x1F:                                   /* gzip */
            if (s[1] == 0x8B && s[2] == 8 && !(s[3] & 0xE0)) {
                size_t q = i + 10;
                if (s[3] & 4) q = q + 2 < n ? q + 2 + (size_t)(p[q] | p[q + 1] << 8) : n;
                for (int f = 8; f <= 16; f += 8)
                    if (s[3] & f) { while (q < n && p[q]) q++; q++; }
                if (s[3] & 2) q += 2;
                skip = q - i;
                if (q < n) used = try_deflate(k, p, from, q, n, 15, MIN_STREAM, depth, shape, plain, SUM_NONE);
            }
            break;
        case 0x89:
            if (n - i > 33 && !memcmp(s, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)) {
                static const uint8_t chan[7] = {1, 0, 3, 1, 2, 0, 4};
                uint32_t w = be32(s + 16);
                int bits = s[24], type = s[25];
                rows = plain;
                if (w && w < 1 << 16 && type < 7 && chan[type] && bits <= 16 && !s[28]) {
                    size_t bytes = ((size_t)w * (size_t)(chan[type] * bits) + 7) / 8;
                    int u = chan[type] * bits / 8;
                    if (bytes > 8) rows = (shape_t){(int)bytes + 1, u ? u : 1};
                }
            }
            break;
        case 0:
            if (!memcmp(s + 4, "IDAT", 4)) used = try_idat(k, p, from, i, n, depth, shape, rows);
            break;
        default:
            if ((s[0] & 15) == 8 && zlib_header(s)) {
                skip = 2;
                used = try_deflate(k, p, from, i + 2, n, (s[0] >> 4) + 8, MIN_STREAM, depth, shape,
                                   idat && !i ? inside : plain, idat && !i ? SUM_MAY : SUM_MUST);
            }
        }
        if (used) { i += skip + used; from = i; }
        else i++;
    }
    jpg_put_num(&k->plan, n - from);
    add_text(k, p + from, n - from, shape);
    if (from < n) return;
    jpg_put_num(&k->plan, P_END);                    /* a node that ends in a piece */
}

/* Leaves the parts that are text, as codec_cm wants them. */
static size_t quiet(pk_t *k) {
    size_t n = 0;
    for (size_t i = 0; i < k->nseg; i++) if (k->seg[i].stride != NOISE) k->seg[n++] = k->seg[i];
    return n;
}

size_t pack_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap, int anyway) {
    pk_t k;
    memset(&k, 0, sizeof k);
    k.budget = text_limit(n); k.total = n;
    uint8_t *a = malloc(n + 65536), *dict = NULL;
    size_t r = 0;
    if (!a) return 0;
    cm_enc_init(&k.ac, a, n + 65536);
    take_apart(&k, in, n, 0, plain);
    if (!(k.pieces || anyway) || k.bad || k.plan.bad || k.text.bad || k.noise.bad) goto done;
    size_t na = cm_enc_flush(&k.ac), nd = dictionary(&dict);
    if (k.ac.overflow || !nd) goto done;

    /* the parts of the text go in front of the plan */
    jpg_buf_t plan = {0}, all = {0};
    jpg_put_num(&plan, k.nseg);
    for (size_t i = 0; i < k.nseg; i++) {
        jpg_put_num(&plan, k.seg[i].len); jpg_put_num(&plan, (uint64_t)k.seg[i].stride); jpg_put_num(&plan, (uint64_t)k.seg[i].unit);
    }
    jpg_put(&plan, k.plan.p, k.plan.n);
    size_t ns = quiet(&k);
    uint8_t *c = malloc(n + 65536);
    if (c && !plan.bad) {
        cmc_seg_t one = {plan.n, 4, 1};
        size_t nc = cmc_encode_segs(NULL, 0, plan.p, plan.n, &one, 1, c, n + 65536);
        jpg_put_num(&all, plan.n); jpg_put_num(&all, nc); jpg_put(&all, c, nc);
        size_t nt = k.text.n ? cmc_encode_segs(dict, nd, k.text.p, k.text.n, k.seg, ns, c, n + 65536) : 0;
        jpg_put_num(&all, k.text.n); jpg_put_num(&all, nt); jpg_put(&all, c, nt);
        jpg_put_num(&all, k.noise.n); jpg_put(&all, k.noise.p, k.noise.n);
        jpg_put(&all, a, na);
        if (nc && (nt || !k.text.n) && !all.bad && all.n <= cap) { memcpy(out, all.p, all.n); r = all.n; }
    }
    free(c); free(plan.p); free(all.p);
done:
    free_pk(&k); free(a); free(dict);
    return r;
}

/* ---------------- putting back ---------------- */

static int num(pk_t *k, size_t *v, size_t max) {
    uint64_t x;
    if (jpg_get_num(&k->pp, k->pend, &x) || x > max) return -1;
    *v = (size_t)x;
    return 0;
}

static uint8_t *build(pk_t *k, size_t n, int depth);

static int put_together(pk_t *k, uint8_t *out, size_t n, int depth) {
    size_t at = 0, raw, kind, used, inner;
    if (depth > MAX_DEPTH) return -1;
    for (;;) {
        if (num(k, &raw, n - at) || raw > (size_t)(k->tend - k->tp)) return -1;
        if (raw) memcpy(out + at, k->tp, raw);
        k->tp += raw; at += raw;
        if (at == n && raw) return 0;
        if (num(k, &kind, P_IDAT)) return -1;
        if (kind == P_END) return at == n ? 0 : -1;
        uint8_t *t = NULL;
        int rc = -1;
        if (kind == P_JPEG) {
            size_t ns;
            if (num(k, &used, n - at) || num(k, &inner, k->budget) || num(k, &ns, (size_t)(k->pend - k->pp))) return -1;
            const uint8_t *side = k->pp;
            k->pp += ns;
            if (!(t = build(k, inner, depth + 1))) return -1;
            jpg_t j;
            if (!k->jm) k->jm = jpgc_new(k->total);
            if (k->jm && !jpg_layout(&j, t, inner, jpg_block_limit(n - at)) && !jpgc_code(k->jm, &k->ac, &j))
                rc = jpg_write(&j, t, inner, side, ns, out + at, used) == used ? 0 : -1;
            jpg_free(&j);
        } else if (kind == P_DEFLATE || kind == P_ZLIB) {
            size_t wbits;
            if (num(k, &used, n - at) || num(k, &inner, k->budget) || num(k, &wbits, 15) || wbits < 9) return -1;
            if (!(t = build(k, inner, depth + 1))) return -1;
            if (!k->dm) k->dm = dflc_new();
            if (k->dm) rc = dflc_decode(k->dm, &k->ac, t, inner, (int)wbits, out + at, used);
            if (!rc && kind == P_ZLIB) {
                if (n - at - used < 4) rc = -1;
                else { put_be32(out + at + used, adler32(t, inner)); used += 4; }
            }
        } else {
            size_t count, l = 0;
            if (num(k, &count, MAX_CHUNKS) || !count || count > (n - at) / 12) return -1;
            uint32_t *size = malloc(count * sizeof *size);
            if (!size) return -1;
            inner = 0;
            int bad = 0;
            for (size_t i = 0; i < count && !bad; i++) {
                size_t v;
                if (num(k, &v, n - at)) { bad = 1; break; }
                l = v ? v - 1 : l;
                size[i] = (uint32_t)l; inner += l;
                if (inner > n - at) bad = 1;
            }
            used = inner + 12 * count;
            if (!bad && used <= n - at && inner <= k->budget && (t = build(k, inner, depth + 1))) {
                uint8_t *o = out + at;
                size_t f = 0;
                for (size_t i = 0; i < count; i++) {
                    put_be32(o, size[i]);
                    memcpy(o + 4, "IDAT", 4);
                    memcpy(o + 8, t + f, size[i]);
                    put_be32(o + 8 + size[i], pp_crc32(0, o + 4, size[i] + 4));
                    o += size[i] + 12; f += size[i];
                }
                rc = 0;
            }
            free(size);
        }
        free(t);
        if (rc) return -1;
        at += used;
    }
}

static uint8_t *build(pk_t *k, size_t n, int depth) {
    if (n > k->budget) return NULL;
    k->budget -= n;
    uint8_t *t = calloc(n ? n : 1, 1);
    if (t && put_together(k, t, n, depth)) { free(t); t = NULL; }
    return t;
}

int pack_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n) {
    pk_t k;
    memset(&k, 0, sizeof k);
    k.budget = text_limit(n); k.total = n;
    const uint8_t *end = in + inlen;
    uint8_t *plan = NULL, *text = NULL, *both = NULL, *dict = NULL;
    cmc_seg_t *order = NULL;
    uint64_t np, nc, nt, ntc, nz;
    int rc = -1;
    if (jpg_get_num(&in, end, &np) || jpg_get_num(&in, end, &nc) || nc > (uint64_t)(end - in) ||
        !np || np > n * 4 + (1 << 20)) return -1;
    plan = malloc((size_t)np);
    if (!plan) return -1;
    cmc_seg_t one = {(size_t)np, 4, 1};
    if (cmc_decode_segs(NULL, 0, in, (size_t)nc, &one, 1, plan, (size_t)np)) goto done;
    in += nc;
    if (jpg_get_num(&in, end, &nt) || jpg_get_num(&in, end, &ntc) || ntc > (uint64_t)(end - in) ||
        nt > n + text_limit(n)) goto done;
    k.pp = plan; k.pend = plan + np;
    if (num(&k, &k.nseg, (size_t)np)) goto done;
    k.seg = malloc((k.nseg + 1) * sizeof *k.seg);
    text = malloc((size_t)nt + 1);
    size_t nd = dictionary(&dict);
    if (!k.seg || !text || !nd) goto done;
    for (size_t i = 0; i < k.nseg; i++) {
        size_t s, u;
        if (num(&k, &k.seg[i].len, n + text_limit(n)) || num(&k, &s, CMC_MAX_STRIDE) || num(&k, &u, 64)) goto done;
        k.seg[i].stride = (int)s; k.seg[i].unit = (int)u;
    }
    order = malloc((k.nseg + 1) * sizeof *order);
    if (!order) goto done;
    memcpy(order, k.seg, k.nseg * sizeof *order);
    size_t no = k.nseg, ns = quiet(&k);
    if (nt && cmc_decode_segs(dict, nd, in, (size_t)ntc, k.seg, ns, text, (size_t)nt)) goto done;
    in += ntc;
    if (jpg_get_num(&in, end, &nz) || nz > (uint64_t)(end - in)) goto done;
    if (nz) {                                        /* shuffle the two together again */
        const uint8_t *t = text, *z = in, *te = text + nt, *ze = in + nz;
        uint8_t *o = both = malloc((size_t)(nt + nz));
        if (!both) goto done;
        for (size_t i = 0; i < no; i++) {
            const uint8_t **s = order[i].stride == NOISE ? &z : &t;
            if (order[i].len > (size_t)((order[i].stride == NOISE ? ze : te) - *s)) goto done;
            memcpy(o, *s, order[i].len);
            o += order[i].len; *s += order[i].len;
        }
        if (t != te || z != ze) goto done;
        in += nz;
    }
    k.tp = both ? both : text; k.tend = k.tp + nt + nz;
    cm_dec_init(&k.ac, in, (size_t)(end - in));
    rc = put_together(&k, out, n, 0);
    if (k.tp != k.tend || k.pp != k.pend) rc = -1;
done:
    free_pk(&k); free(plan); free(text); free(both); free(order); free(dict);
    return rc;
}

int pack_probe(const uint8_t *in, size_t n) {
    if (n > 4 && in[0] == 0xFF && in[1] == 0xD8 && in[2] == 0xFF) return PACK_JPG;
    if (n > 30 && !memcmp(in, "PK\3\4", 4)) return PACK_ZIP;
    if (n > 18 && in[0] == 0x1F && in[1] == 0x8B && in[2] == 8) return PACK_ZIP;
    if (n > 33 && !memcmp(in, "\x89PNG\r\n\x1a\n", 8)) return PACK_ZIP;
    return PACK_NONE;
}
