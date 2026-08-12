/* codec_vid.c — lossless raw-video codec: prediction, context, entropy coding.
 *
 * The lz codec can only exploit an EXACT repeated byte string. Photographic
 * detail almost never repeats exactly, yet it is highly predictable: measured
 * on a frame of dense detail, the average lz match falls to ~8 bytes (3.83
 * bits/pixel) while a median predictor leaves residuals worth 2.02 bits/pixel.
 * This codec predicts instead of matching.
 *
 * Per frame, one of two modes, chosen by measured bit cost:
 *   SPATIAL   MED / LOCO-I predictor (the JPEG-LS and FFV1 predictor):
 *             a=left b=up c=up-left
 *             c >= max(a,b) -> min(a,b);  c <= min(a,b) -> max(a,b);  else a+b-c
 *   TEMPORAL  difference against the previous frame IN THE SAME BLOCK. Never
 *             across a block boundary, so block independence is preserved.
 *
 * Residuals are then coded against one of VID_NCTX contexts, each with its own
 * canonical Huffman table over 256 literals plus 40 zero-run codes. The context
 * is derived from the two neighbouring RESIDUALS rather than the neighbouring
 * pixels, which costs almost nothing in compression (measured 1.58 vs 1.55
 * bits/pixel on dense detail) and lets the decoder pick the table from data it
 * has already decoded, with no interleaved pixel reconstruction. Without
 * contexts the same residuals cost 2.20 bits.
 *
 * The zero-run codes matter separately: a Huffman symbol costs at least one
 * bit, so a static frame would otherwise cost 1 bit/pixel (57 KB per 640x480
 * frame) no matter how empty it is.
 *
 * Every block also gets compressed by the lz codec and the smaller of the two
 * wins, recorded in the block's type byte. Prediction and matching are good at
 * opposite things — measured on the same clips, prediction wins 3.23x to 2.58x
 * on dense detail while matching wins 295x to 225x on a static scene — and
 * because blocks are already independent, the choice can be made per block for
 * free at decode time.
 *
 * Block payload layout:
 *   [u8 type]  0 = raw (verbatim), 1 = predicted, 2 = lz
 *   type 1: [nframes mode bits][1 bit: contexts on/off]
 *           [1 or VID_NCTX sparse code-length tables]
 *           [token stream]
 */
#include "codec_vid.h"
#include "bitio.h"
#include "huffman.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define VID_NRUN    40
#define VID_NSYM    (256 + VID_NRUN)   /* 296, within HUF_MAX_SYMS */
#define VID_MIN_RUN 4                  /* shorter zero runs stay literals */
#define VID_NCTX    8

#define MODE_SPATIAL  0
#define MODE_TEMPORAL 1
#define MODE_MOTION   2
#define MODE_BITS     2

static uint32_t run_base[VID_NRUN];
static int      run_extra[VID_NRUN];
static uint32_t run_cap;
static uint8_t  cost_of[256];          /* approx bits to code a residual byte */
static int      vid_tables_ready = 0;

void vid_init(void) {
    if (vid_tables_ready) return;
    run_base[0] = VID_MIN_RUN;
    for (int c = 0; c < VID_NRUN; c++) {
        run_extra[c] = c < 8 ? 0 : (c >> 2) - 1;
        if (c) run_base[c] = run_base[c - 1] + (1u << run_extra[c - 1]);
    }
    run_cap = run_base[VID_NRUN - 1] + (1u << run_extra[VID_NRUN - 1]) - 1;

    /* Rice-like cost proxy for the mode decision: magnitude m costs about
     * 2*log2(m)+1 bits once entropy-coded. Only the comparison matters. */
    for (int r = 0; r < 256; r++) {
        int v = r < 128 ? r : r - 256;
        int m = v < 0 ? -v : v;
        int bits = 1;
        while (m > 0) { m >>= 1; bits += 2; }
        cost_of[r] = (uint8_t)bits;
    }
    vid_tables_ready = 1;
}

static inline int run_code_for(uint32_t v) {
    int c = VID_NRUN - 1;
    while (c > 0 && run_base[c] > v) c--;
    return c;
}

static inline int abs_res(uint8_t r) { int v = (int8_t)r; return v < 0 ? -v : v; }

/* Context from the two already-coded neighbouring residuals. */
static inline int ctx_of(int left, int up) {
    int act = left + up;
    return act == 0 ? 0 : act <= 2 ? 1 : act <= 5 ? 2 : act <= 11 ? 3
         : act <= 23 ? 4 : act <= 47 ? 5 : act <= 95 ? 6 : 7;
}

/* ---------------- scratch ---------------- */

int vid_scratch_init(vid_scratch_t *s, size_t max_block, size_t max_frame, int want_lz) {
    vid_init();
    memset(s, 0, sizeof *s);
    s->cap = max_block;
    s->res = malloc(max_block);
    s->alt = malloc(max_frame ? max_frame : 1);
    s->mcres = malloc(max_frame ? max_frame : 1);
    /* One vector per macroblock, plus slack for the partial blocks along the
     * right and bottom edges. Derived from VID_MB_SIZE so the two stay in step. */
    s->mv_cap = max_block / (VID_MB_SIZE * VID_MB_SIZE) + 4096;
    s->mvs = malloc(s->mv_cap * sizeof(vid_mv_t));
    /* The staging buffer only has to hold a form that beats raw; anything
     * larger trips the writer's overflow flag and falls back to a raw block. */
    s->tmp = malloc(max_block + 8192);
    if (!s->res || !s->alt || !s->tmp || !s->mcres || !s->mvs) {
        vid_scratch_free(s); return -1;
    }
    if (want_lz) {
        s->lzbuf = malloc(lz_max_comp_size(max_block));
        if (!s->lzbuf || lz_scratch_init(&s->lz, max_block) != 0) {
            vid_scratch_free(s); return -1;
        }
        s->has_lz = 1;
    }
    return 0;
}

void vid_scratch_free(vid_scratch_t *s) {
    free(s->res); free(s->alt); free(s->tmp); free(s->lzbuf);
    free(s->mcres); free(s->mvs);
    if (s->has_lz) lz_scratch_free(&s->lz);
    memset(s, 0, sizeof *s);
}

/* ---------------- planes ---------------- */

typedef struct { int w, h; size_t off; } plane_t;

static int frame_planes(const vid_geom_t *g, plane_t *p) {
    size_t ys = (size_t)g->w * g->h, cs = (size_t)g->cw * g->ch;
    p[0].w = g->w; p[0].h = g->h; p[0].off = 0;
    if (!cs) return 1;
    p[1].w = g->cw; p[1].h = g->ch; p[1].off = ys;
    p[2].w = g->cw; p[2].h = g->ch; p[2].off = ys + cs;
    return 3;
}

/* ---------------- prediction ---------------- */

static inline int med_pred(int a, int b, int c) {
    int mx = a > b ? a : b, mn = a < b ? a : b;
    if (c >= mx) return mn;
    if (c <= mn) return mx;
    return a + b - c;
}

static void plane_forward(const uint8_t *p, int w, int h, uint8_t *res) {
    for (int y = 0; y < h; y++) {
        const uint8_t *row = p + (size_t)y * w;
        const uint8_t *up  = y ? row - w : NULL;
        uint8_t *rr = res + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int pred;
            if (!up)         pred = x ? row[x - 1] : 128;
            else if (x == 0) pred = up[0];
            else             pred = med_pred(row[x - 1], up[x], up[x - 1]);
            rr[x] = (uint8_t)(row[x] - pred);
        }
    }
}

/* Must run in raster order: the predictor reads already-restored neighbours. */
static void plane_inverse(uint8_t *p, int w, int h, const uint8_t *res) {
    for (int y = 0; y < h; y++) {
        uint8_t *row = p + (size_t)y * w;
        const uint8_t *up = y ? row - w : NULL;
        const uint8_t *rr = res + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int pred;
            if (!up)         pred = x ? row[x - 1] : 128;
            else if (x == 0) pred = up[0];
            else             pred = med_pred(row[x - 1], up[x], up[x - 1]);
            row[x] = (uint8_t)(pred + rr[x]);
        }
    }
}

static void frame_spatial(const uint8_t *f, const vid_geom_t *g, uint8_t *res) {
    plane_t pl[3];
    int np = frame_planes(g, pl);
    for (int i = 0; i < np; i++)
        plane_forward(f + pl[i].off, pl[i].w, pl[i].h, res + pl[i].off);
}

static void frame_spatial_inv(uint8_t *f, const vid_geom_t *g, const uint8_t *res) {
    plane_t pl[3];
    int np = frame_planes(g, pl);
    for (int i = 0; i < np; i++)
        plane_inverse(f + pl[i].off, pl[i].w, pl[i].h, res + pl[i].off);
}

/* Bits the entropy coder would actually spend on a candidate residual: order-0
 * entropy of the literals, with zero runs charged the way the run codes charge
 * them. A plain sum of magnitudes is not good enough here, because it ignores
 * both the run codes and how concentrated the distribution is; using it, the
 * mode decision picked motion compensation on flat and gradient content where
 * the coded result was measurably worse (gradient 22.8x fell to 13.8x). */
static uint64_t estimate_bits(const uint8_t *res, size_t n) {
    uint32_t freq[256] = {0};
    uint64_t runs = 0, lits = 0;
    size_t i = 0;
    while (i < n) {
        if (res[i] == 0) {
            size_t j = i;
            while (j < n && res[j] == 0) j++;
            if (j - i >= VID_MIN_RUN) { runs++; i = j; continue; }
        }
        freq[res[i]]++; lits++; i++;
    }
    double bits = 0;
    for (int k = 0; k < 256; k++)
        if (freq[k]) bits += (double)freq[k] * log2((double)lits / (double)freq[k]);
    return (uint64_t)bits + runs * 20;   /* ~20 bits a run token */
}

/* ---------------- motion compensation ----------------
 * A plain temporal difference only helps where the scene sits still. Panning,
 * scrolling and moving subjects break it completely, and that is most of the
 * gap against x264 -qp 0, which does have motion compensation. Each 16x16 luma
 * macroblock gets its own vector into the previous frame of the SAME block, so
 * block independence is untouched. */

static int mb_cols(int w) { return (w + VID_MB_SIZE - 1) / VID_MB_SIZE; }
static int mb_rows(int h) { return (h + VID_MB_SIZE - 1) / VID_MB_SIZE; }

static size_t mb_count(const vid_geom_t *g) {
    return (size_t)mb_cols(g->w) * mb_rows(g->h);
}

/* Chroma planes ride the same vectors, halved on whichever axis is subsampled. */
static void mv_scale(const vid_geom_t *g, int *xs, int *ys) {
    *xs = (g->cw && g->cw < g->w) ? 2 : 1;
    *ys = (g->ch && g->ch < g->h) ? 2 : 1;
}

static uint32_t sad_block(const uint8_t *a, const uint8_t *b, int stride,
                          int bw, int bh, uint32_t ceiling) {
    uint32_t s = 0;
    for (int y = 0; y < bh; y++) {
        const uint8_t *pa = a + (size_t)y * stride;
        const uint8_t *pb = b + (size_t)y * stride;
        for (int x = 0; x < bw; x++) {
            int d = (int)pa[x] - (int)pb[x];
            s += (uint32_t)(d < 0 ? -d : d);
        }
        if (s >= ceiling) return s;          /* abandon a losing candidate early */
    }
    return s;
}

/* Log search: try the zero vector and the neighbours' vectors, then refine with
 * a shrinking cross. Cheap, and on real footage it lands within a pixel of what
 * an exhaustive search finds. */
static vid_mv_t search_mb(const uint8_t *cur, const uint8_t *prev, int w, int h,
                          int x0, int y0, int bw, int bh,
                          vid_mv_t left, vid_mv_t up) {
    int lo_x = -x0, hi_x = w - bw - x0;
    int lo_y = -y0, hi_y = h - bh - y0;
    if (lo_x < -VID_MV_RANGE) lo_x = -VID_MV_RANGE;
    if (hi_x >  VID_MV_RANGE) hi_x =  VID_MV_RANGE;
    if (lo_y < -VID_MV_RANGE) lo_y = -VID_MV_RANGE;
    if (hi_y >  VID_MV_RANGE) hi_y =  VID_MV_RANGE;

    const uint8_t *c = cur + (size_t)y0 * w + x0;
    const uint8_t *p0 = prev + (size_t)y0 * w + x0;

    vid_mv_t best = {0, 0};
    uint32_t bestsad = sad_block(c, p0, w, bw, bh, UINT32_MAX);

    const vid_mv_t cand[2] = {left, up};
    for (int k = 0; k < 2; k++) {
        int dx = cand[k].dx, dy = cand[k].dy;
        if ((dx == 0 && dy == 0) || dx < lo_x || dx > hi_x || dy < lo_y || dy > hi_y)
            continue;
        uint32_t s = sad_block(c, p0 + (size_t)dy * w + dx, w, bw, bh, bestsad);
        if (s < bestsad) { bestsad = s; best.dx = (int8_t)dx; best.dy = (int8_t)dy; }
    }

    static const int ox[4] = {-1, 1, 0, 0}, oy[4] = {0, 0, -1, 1};
    for (int step = 8; step >= 1; step >>= 1) {
        for (int round = 0; round < 3; round++) {
            int moved = 0;
            for (int k = 0; k < 4; k++) {
                int dx = best.dx + ox[k] * step, dy = best.dy + oy[k] * step;
                if (dx < lo_x || dx > hi_x || dy < lo_y || dy > hi_y) continue;
                uint32_t s = sad_block(c, p0 + (size_t)dy * w + dx, w, bw, bh, bestsad);
                if (s < bestsad) {
                    bestsad = s; best.dx = (int8_t)dx; best.dy = (int8_t)dy; moved = 1;
                }
            }
            if (!moved) break;
        }
    }
    return best;
}

static void estimate_motion(const uint8_t *cur, const uint8_t *prev,
                            const vid_geom_t *g, vid_mv_t *mvs) {
    int cols = mb_cols(g->w), rows = mb_rows(g->h);
    for (int my = 0; my < rows; my++) {
        for (int mx = 0; mx < cols; mx++) {
            int x0 = mx * VID_MB_SIZE, y0 = my * VID_MB_SIZE;
            int bw = g->w - x0 < VID_MB_SIZE ? g->w - x0 : VID_MB_SIZE;
            int bh = g->h - y0 < VID_MB_SIZE ? g->h - y0 : VID_MB_SIZE;
            vid_mv_t left = mx ? mvs[my * cols + mx - 1] : (vid_mv_t){0, 0};
            vid_mv_t up   = my ? mvs[(my - 1) * cols + mx] : (vid_mv_t){0, 0};
            mvs[my * cols + mx] = search_mb(cur, prev, g->w, g->h, x0, y0, bw, bh,
                                            left, up);
        }
    }
}

/* Walk the macroblock grid on one plane, applying the (possibly scaled) vector.
 * `forward` builds the residual, otherwise the frame is restored from it. */
static void plane_motion(uint8_t *cur, const uint8_t *prev, int w, int h,
                         uint8_t *res, const vid_mv_t *mvs, int cols,
                         int mb, int xs, int ys, int forward) {
    int rows = (h + mb - 1) / mb;
    int mcols = (w + mb - 1) / mb;
    for (int my = 0; my < rows; my++) {
        for (int mx = 0; mx < mcols; mx++) {
            int x0 = mx * mb, y0 = my * mb;
            int bw = w - x0 < mb ? w - x0 : mb;
            int bh = h - y0 < mb ? h - y0 : mb;
            vid_mv_t v = mvs[my * cols + mx];
            int dx = v.dx / xs, dy = v.dy / ys;
            if (x0 + dx < 0) dx = -x0;
            if (y0 + dy < 0) dy = -y0;
            if (x0 + dx + bw > w) dx = w - bw - x0;
            if (y0 + dy + bh > h) dy = h - bh - y0;
            for (int y = 0; y < bh; y++) {
                size_t co = (size_t)(y0 + y) * w + x0;
                size_t po = (size_t)(y0 + y + dy) * w + x0 + dx;
                if (forward)
                    for (int x = 0; x < bw; x++)
                        res[co + x] = (uint8_t)(cur[co + x] - prev[po + x]);
                else
                    for (int x = 0; x < bw; x++)
                        cur[co + x] = (uint8_t)(prev[po + x] + res[co + x]);
            }
        }
    }
}

static void frame_motion(uint8_t *cur, const uint8_t *prev, const vid_geom_t *g,
                         uint8_t *res, const vid_mv_t *mvs, int forward) {
    plane_t pl[3];
    int np = frame_planes(g, pl);
    int cols = mb_cols(g->w), xs, ys;
    mv_scale(g, &xs, &ys);
    plane_motion(cur, prev, g->w, g->h, res, mvs, cols, VID_MB_SIZE, 1, 1, forward);
    for (int i = 1; i < np; i++)
        plane_motion(cur + pl[i].off, prev + pl[i].off, pl[i].w, pl[i].h,
                     res + pl[i].off, mvs, cols, VID_MB_SIZE / xs, xs, ys, forward);
}

/* Vectors are coded as a difference against the left neighbour, zigzagged into
 * one shared 256-symbol table. Neighbouring blocks in real footage move
 * together, so the differences cluster hard on zero. */
static inline uint8_t mv_sym(int v) { return (uint8_t)((v << 1) ^ (v >> 7)); }
static inline int mv_unsym(uint8_t s) { return (int)(s >> 1) ^ -(int)(s & 1); }

/* ---------------- token scan over one plane ----------------
 * Emits one token per step: either a zero run or a literal residual, always
 * against the context of the two already-coded neighbours. Runs never cross a
 * plane boundary, so the neighbour offsets stay valid. */

static void scan_plane(const uint8_t *res, int w, int h, int nctx, uint32_t *freq,
                       bw_t *bw, const uint32_t *code, const int *len) {
    size_t n = (size_t)w * h;
    size_t i = 0;
    int x = 0, y = 0;
    while (i < n) {
        int c = (nctx == 1 || x == 0 || y == 0)
              ? 0 : ctx_of(abs_res(res[i - 1]), abs_res(res[i - w]));
        uint32_t *f = freq ? freq + (size_t)c * VID_NSYM : NULL;
        const uint32_t *cd = code ? code + (size_t)c * VID_NSYM : NULL;
        const int *ln = len ? len + (size_t)c * VID_NSYM : NULL;

        if (res[i] == 0) {
            size_t j = i;
            while (j < n && res[j] == 0) j++;
            size_t run = j - i;
            if (run >= VID_MIN_RUN) {
                uint32_t take = run > run_cap ? run_cap : (uint32_t)run;
                int rc = run_code_for(take);
                if (f) f[256 + rc]++;
                else {
                    bw_put(bw, cd[256 + rc], ln[256 + rc]);
                    bw_put(bw, take - run_base[rc], run_extra[rc]);
                }
                i += take;
                size_t adv = (size_t)x + take;
                x = (int)(adv % w);
                y += (int)(adv / w);
                continue;
            }
        }
        if (f) f[res[i]]++;
        else bw_put(bw, cd[res[i]], ln[res[i]]);
        i++;
        if (++x == w) { x = 0; y++; }
    }
}

static void scan_block(const uint8_t *res, size_t nframes, size_t fb,
                       const vid_geom_t *g, int nctx, uint32_t *freq,
                       bw_t *bw, const uint32_t *code, const int *len) {
    plane_t pl[3];
    int np = frame_planes(g, pl);
    for (size_t f = 0; f < nframes; f++)
        for (int i = 0; i < np; i++)
            scan_plane(res + f * fb + pl[i].off, pl[i].w, pl[i].h, nctx,
                       freq, bw, code, len);
}

/* ---------------- code-length tables ----------------
 * Most symbols in a context go unused, so a flat 4 bits each wastes space that
 * matters on small blocks. One presence bit plus 4 bits when present cuts a
 * typical table by about three times. */

static uint64_t table_bits(const int *len) {
    uint64_t bits = VID_NSYM;                 /* one presence bit per symbol */
    for (int i = 0; i < VID_NSYM; i++) if (len[i]) bits += 4;
    return bits;
}

static void put_table(bw_t *w, const int *len) {
    for (int i = 0; i < VID_NSYM; i++) {
        if (!len[i]) { bw_putbit(w, 0); continue; }
        bw_putbit(w, 1);
        bw_put(w, (uint64_t)len[i], 4);
    }
}

static void get_table(br_t *r, int *len) {
    for (int i = 0; i < VID_NSYM; i++)
        len[i] = br_getbit(r) ? (int)br_get(r, 4) : 0;
}

/* Bits the token stream costs with a given set of tables. Run extra bits are
 * identical under every table set, so they cancel and are left out. */
static uint64_t stream_bits(const uint32_t *freq, const int *len, int nctx) {
    uint64_t bits = 0;
    for (int c = 0; c < nctx; c++)
        for (int i = 0; i < VID_NSYM; i++)
            bits += (uint64_t)freq[(size_t)c * VID_NSYM + i] * (uint64_t)len[(size_t)c * VID_NSYM + i];
    return bits;
}

/* ---------------- encode ---------------- */

size_t vid_encode(vid_scratch_t *s, const uint8_t *in, size_t n,
                  const vid_geom_t *g, uint8_t *out, size_t cap) {
    size_t fb = vid_frame_bytes(g);
    if (fb == 0 || n == 0 || n % fb != 0 || n > s->cap || cap < n + 1) return 0;
    size_t nframes = n / fb;
    if (nframes > VID_MAX_FRAMES) return 0;

    uint8_t modes[VID_MAX_FRAMES];
    uint8_t *res = s->res;
    size_t mbs = mb_count(g);
    size_t nmotion = 0;
    if (mbs * (nframes ? nframes : 1) > s->mv_cap) return 0;

    for (size_t f = 0; f < nframes; f++) {
        const uint8_t *cur = in + f * fb;
        uint8_t *dst = res + f * fb;
        frame_spatial(cur, g, dst);
        modes[f] = MODE_SPATIAL;
        if (f == 0) continue;

        const uint8_t *prev = in + (f - 1) * fb;
        uint64_t best = estimate_bits(dst, fb);

        for (size_t i = 0; i < fb; i++) s->alt[i] = (uint8_t)(cur[i] - prev[i]);
        uint64_t tcost = estimate_bits(s->alt, fb);
        if (tcost < best) {
            best = tcost;
            memcpy(dst, s->alt, fb);
            modes[f] = MODE_TEMPORAL;
        }

        /* Motion search is the expensive step. Skip it when the frame already
         * codes cheaply, since nothing there is worth chasing. */
        if (best > fb / 2) {
            vid_mv_t *mv = s->mvs + f * mbs;
            estimate_motion(cur, prev, g, mv);
            frame_motion((uint8_t *)cur, prev, g, s->mcres, mv, 1);
            /* the vectors themselves, plus a share of the table they need */
            uint64_t mcost = estimate_bits(s->mcres, fb) + mbs * 8 + 512;
            if (mcost < best) {
                best = mcost;
                memcpy(dst, s->mcres, fb);
                modes[f] = MODE_MOTION;
                nmotion++;
            }
        }
    }

    uint32_t *freq = calloc((size_t)VID_NCTX * VID_NSYM, sizeof(uint32_t));
    int      *len  = calloc((size_t)VID_NCTX * VID_NSYM, sizeof(int));
    uint32_t *code = calloc((size_t)VID_NCTX * VID_NSYM, sizeof(uint32_t));
    uint32_t *mfreq = calloc(VID_NSYM, sizeof(uint32_t));
    int      *mlen  = calloc(VID_NSYM, sizeof(int));
    uint32_t *mcode = calloc(VID_NSYM, sizeof(uint32_t));
    if (!freq || !len || !code || !mfreq || !mlen || !mcode) {
        free(freq); free(len); free(code); free(mfreq); free(mlen); free(mcode);
        return 0;
    }

    scan_block(res, nframes, fb, g, VID_NCTX, freq, NULL, NULL, NULL);

    /* Contexts pay for themselves on detailed content and lose on flat content,
     * where one table would do and eight headers are dead weight. Build both and
     * keep whichever actually costs fewer bits on this block. */
    int used[VID_NCTX];
    uint64_t ctx_bits = VID_NCTX;             /* the presence bits */
    for (int c = 0; c < VID_NCTX; c++) {
        int *lc = len + (size_t)c * VID_NSYM;
        uint32_t *fc = freq + (size_t)c * VID_NSYM;
        used[c] = 0;
        for (int i = 0; i < VID_NSYM; i++) if (fc[i]) { used[c] = 1; break; }
        if (!used[c]) continue;
        uint32_t save[VID_NSYM];
        memcpy(save, fc, sizeof save);
        huf_lengths(fc, VID_NSYM, lc);
        memcpy(fc, save, sizeof save);        /* huf_lengths may halve freqs */
        huf_codes(lc, VID_NSYM, code + (size_t)c * VID_NSYM);
        ctx_bits += table_bits(lc);
    }
    ctx_bits += stream_bits(freq, len, VID_NCTX);

    for (int c = 0; c < VID_NCTX; c++)
        for (int i = 0; i < VID_NSYM; i++) mfreq[i] += freq[(size_t)c * VID_NSYM + i];
    uint32_t msave[VID_NSYM];
    memcpy(msave, mfreq, sizeof msave);
    huf_lengths(mfreq, VID_NSYM, mlen);
    memcpy(mfreq, msave, sizeof msave);
    huf_codes(mlen, VID_NSYM, mcode);
    uint64_t flat_bits = VID_NCTX + table_bits(mlen) + stream_bits(mfreq, mlen, 1);

    int nctx = ctx_bits <= flat_bits ? VID_NCTX : 1;
    const int *use_len = nctx == 1 ? mlen : len;
    const uint32_t *use_code = nctx == 1 ? mcode : code;

    s->tmp[0] = 1;
    bw_t w;
    bw_init(&w, s->tmp + 1, s->cap + 8192 - 1);
    for (size_t f = 0; f < nframes; f++) bw_put(&w, modes[f], MODE_BITS);
    bw_putbit(&w, nctx == VID_NCTX);
    if (nctx == 1) {
        put_table(&w, mlen);
    } else {
        for (int c = 0; c < VID_NCTX; c++) {
            bw_putbit(&w, used[c]);
            if (used[c]) put_table(&w, len + (size_t)c * VID_NSYM);
        }
    }
    if (nmotion) {
        uint32_t mfq[256] = {0};
        int mvlen[256];
        uint32_t mvcode[256];
        int cols = mb_cols(g->w);
        for (size_t f = 1; f < nframes; f++) {
            if (modes[f] != MODE_MOTION) continue;
            const vid_mv_t *mv = s->mvs + f * mbs;
            for (size_t k = 0; k < mbs; k++) {
                int px = (k % (size_t)cols) ? mv[k - 1].dx : 0;
                int py = (k % (size_t)cols) ? mv[k - 1].dy : 0;
                mfq[mv_sym(mv[k].dx - px)]++;
                mfq[mv_sym(mv[k].dy - py)]++;
            }
        }
        uint32_t msave2[256];
        memcpy(msave2, mfq, sizeof msave2);
        huf_lengths(mfq, 256, mvlen);
        memcpy(mfq, msave2, sizeof msave2);
        huf_codes(mvlen, 256, mvcode);
        for (int i = 0; i < 256; i++) {
            if (!mvlen[i]) { bw_putbit(&w, 0); continue; }
            bw_putbit(&w, 1);
            bw_put(&w, (uint64_t)mvlen[i], 4);
        }
        for (size_t f = 1; f < nframes; f++) {
            if (modes[f] != MODE_MOTION) continue;
            const vid_mv_t *mv = s->mvs + f * mbs;
            for (size_t k = 0; k < mbs; k++) {
                int px = (k % (size_t)cols) ? mv[k - 1].dx : 0;
                int py = (k % (size_t)cols) ? mv[k - 1].dy : 0;
                uint8_t sx = mv_sym(mv[k].dx - px), sy = mv_sym(mv[k].dy - py);
                bw_put(&w, mvcode[sx], mvlen[sx]);
                bw_put(&w, mvcode[sy], mvlen[sy]);
            }
        }
    }
    scan_block(res, nframes, fb, g, nctx, NULL, &w, use_code, use_len);
    size_t comp = bw_flush(&w);
    int overflow = w.overflow;

    free(freq); free(len); free(code); free(mfreq); free(mlen); free(mcode);

    size_t predicted = (comp == 0 || overflow) ? 0 : comp + 1;

    /* Race the general matcher, but only where it could plausibly win. lz beats
     * prediction on flat or static blocks, which prediction already squeezes
     * very hard; on detailed or noisy blocks it has no long exact matches to
     * find and the search is pure cost. Gating on the predicted size keeps the
     * ratio and drops encode time by roughly half on camera-like content. */
    size_t lzsize = 0;
    if (s->has_lz && (predicted == 0 || predicted < n / 64))
        lzsize = lz_encode(&s->lz, in, n, s->lzbuf, lz_max_comp_size(n));
    if (lzsize && s->lzbuf[0] == 1 && (predicted == 0 || lzsize < predicted)) {
        if (lzsize + 1 < n + 1) {
            out[0] = 2;
            memcpy(out + 1, s->lzbuf, lzsize);
            return lzsize + 1;
        }
    }
    if (predicted == 0 || predicted >= n + 1) {
        out[0] = 0;                       /* raw fallback bounds expansion */
        memcpy(out + 1, in, n);
        return n + 1;
    }
    memcpy(out, s->tmp, predicted);
    return predicted;
}

/* ---------------- decode ---------------- */

/* Mirror of scan_plane: same context, same run rule, same order. */
static int unscan_plane(uint8_t *res, int w, int h, int nctx, br_t *r,
                        const huf_dec_t *dec, const int *present) {
    size_t n = (size_t)w * h;
    size_t i = 0;
    int x = 0, y = 0;
    while (i < n) {
        int c = (nctx == 1 || x == 0 || y == 0)
              ? 0 : ctx_of(abs_res(res[i - 1]), abs_res(res[i - w]));
        if (!present[c]) return -1;
        int sym = huf_dec_sym(r, &dec[c]);
        if (sym < 0) return -1;
        if (r->pos > r->len + 8) return -1;

        if (sym < 256) {
            res[i++] = (uint8_t)sym;
            if (++x == w) { x = 0; y++; }
        } else {
            int rc = sym - 256;
            size_t run = run_base[rc] + (size_t)br_get(r, run_extra[rc]);
            if (run == 0 || i + run > n) return -1;
            memset(res + i, 0, run);
            i += run;
            size_t adv = (size_t)x + run;
            x = (int)(adv % w);
            y += (int)(adv / w);
        }
    }
    return 0;
}

int vid_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n,
               const vid_geom_t *g) {
    vid_init();
    size_t fb = vid_frame_bytes(g);
    if (fb == 0 || n % fb != 0) return -1;
    if (inlen < 1) return n == 0 ? 0 : -1;

    if (in[0] == 0) {
        if (inlen - 1 < n) return -1;
        memcpy(out, in + 1, n);
        return 0;
    }
    if (in[0] == 2) return lz_decode(in + 1, inlen - 1, out, n);
    if (in[0] != 1) return -1;

    size_t nframes = n / fb;
    if (nframes > VID_MAX_FRAMES) return -1;

    br_t r;
    br_init(&r, in + 1, inlen - 1);

    uint8_t modes[VID_MAX_FRAMES];
    size_t nmotion = 0;
    for (size_t f = 0; f < nframes; f++) {
        modes[f] = (uint8_t)br_get(&r, MODE_BITS);
        if (modes[f] > MODE_MOTION) return -1;
        if (modes[f] == MODE_MOTION) nmotion++;
    }

    huf_dec_t dec[VID_NCTX];
    int present[VID_NCTX] = {0};
    int len[VID_NSYM];
    int nctx = br_getbit(&r) ? VID_NCTX : 1;
    if (nctx == 1) {
        get_table(&r, len);
        huf_dec_init(len, VID_NSYM, &dec[0]);
        present[0] = 1;
    } else {
        for (int c = 0; c < VID_NCTX; c++) {
            present[c] = br_getbit(&r);
            if (!present[c]) continue;
            get_table(&r, len);
            huf_dec_init(len, VID_NSYM, &dec[c]);
        }
    }

    /* Vectors come before the residual stream so that reconstruction, which
     * runs after every residual is decoded, already has them. */
    size_t mbs = mb_count(g);
    vid_mv_t *mvs = NULL;
    if (nmotion) {
        int mvlen[256];
        for (int i = 0; i < 256; i++)
            mvlen[i] = br_getbit(&r) ? (int)br_get(&r, 4) : 0;
        huf_dec_t mvdec;
        huf_dec_init(mvlen, 256, &mvdec);

        mvs = calloc(nframes * (mbs ? mbs : 1), sizeof(vid_mv_t));
        if (!mvs) return -1;
        int cols = mb_cols(g->w);
        for (size_t f = 1; f < nframes; f++) {
            if (modes[f] != MODE_MOTION) continue;
            vid_mv_t *mv = mvs + f * mbs;
            for (size_t k = 0; k < mbs; k++) {
                int sx = huf_dec_sym(&r, &mvdec);
                int sy = huf_dec_sym(&r, &mvdec);
                if (sx < 0 || sy < 0 || r.pos > r.len + 8) { free(mvs); return -1; }
                int px = (k % (size_t)cols) ? mv[k - 1].dx : 0;
                int py = (k % (size_t)cols) ? mv[k - 1].dy : 0;
                mv[k].dx = (int8_t)(mv_unsym((uint8_t)sx) + px);
                mv[k].dy = (int8_t)(mv_unsym((uint8_t)sy) + py);
            }
        }
    }

    /* Residuals land in `out`, then each frame is restored in place. A frame
     * is fully rebuilt before the next one reads it, so no extra buffer is
     * needed beyond one frame of scratch. */
    plane_t pl[3];
    int np = frame_planes(g, pl);
    for (size_t f = 0; f < nframes; f++)
        for (int i = 0; i < np; i++)
            if (unscan_plane(out + f * fb + pl[i].off, pl[i].w, pl[i].h, nctx,
                             &r, dec, present) != 0) { free(mvs); return -1; }

    uint8_t *frame_res = malloc(fb);
    if (!frame_res) { free(mvs); return -1; }
    for (size_t f = 0; f < nframes; f++) {
        uint8_t *cur = out + f * fb;
        memcpy(frame_res, cur, fb);
        if (modes[f] == MODE_SPATIAL) {
            frame_spatial_inv(cur, g, frame_res);
            continue;
        }
        if (f == 0) { free(frame_res); free(mvs); return -1; } /* no previous frame */
        const uint8_t *prev = out + (f - 1) * fb;
        if (modes[f] == MODE_TEMPORAL) {
            for (size_t i = 0; i < fb; i++)
                cur[i] = (uint8_t)(prev[i] + frame_res[i]);
        } else {
            if (!mvs) { free(frame_res); return -1; }
            frame_motion(cur, prev, g, frame_res, mvs + f * mbs, 0);
        }
    }
    free(frame_res);
    free(mvs);
    return 0;
}
