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
 * Residuals are then coded by an adaptive binary range coder against one of
 * VID_NCTX contexts. The context is derived from the two neighbouring RESIDUALS
 * rather than the neighbouring pixels, which costs almost nothing in
 * compression (measured 1.58 vs 1.55 bits/pixel on dense detail) and lets the
 * decoder pick the model from data it has already decoded, with no interleaved
 * pixel reconstruction. Without contexts the same residuals cost 2.20 bits.
 *
 * The range coder replaced canonical Huffman for two reasons. A Huffman symbol
 * costs at least one whole bit, and on predicted video the distribution is
 * sharp enough that this floor is the dominant loss. And an adaptive model
 * needs no code-length table in the stream at all, which used to cost a few
 * hundred bytes per block.
 *
 * Zero-run codes are kept on top of that: they turn a static frame from one
 * token per pixel into a handful of tokens, which no amount of entropy coding
 * can do on its own.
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
 *   type 1: one range-coded stream holding, in order, the per-frame modes, the
 *           motion vectors of every MOTION frame, then the residual tokens.
 */
#include "codec_vid.h"
#include "rangecoder.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define VID_NRUN    40   /* run codes; a 6-bit tree covers them */
#define VID_MIN_RUN 4                  /* shorter zero runs stay literals */

/* Past this ratio a block counts as flat, and two things become worth trying
 * that are dead weight anywhere else: the price-scored mode decision and the lz
 * candidate. Both are gated on the same measurement rather than on a guess
 * about what the content is. */
#define VID_FLAT_RATIO 64

/* And how close two candidates have to come, as a percentage of the runner-up,
 * before the choice between them is worth a second opinion. */
#define VID_TIE_MARGIN 20

#define MODE_SPATIAL  0
#define MODE_TEMPORAL 1
#define MODE_MOTION   2
#define MODE_BITS     2

static void model_reset(vid_model_t *m) {
    rc_prob_init((rc_prob_t *)m, sizeof *m / sizeof(rc_prob_t));
}

static uint32_t run_base[VID_NRUN];
static int      run_extra[VID_NRUN];
static uint32_t run_cap;
static uint8_t  cost_of[256];          /* approx bits to code a residual byte */
static int      vid_tables_ready = 0;

void vid_init(void) {
    rc_price_init();               /* idempotent; the mode decision prices frames */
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

/* Activity level from the two already-coded neighbouring residuals. */
static inline int act_of(int left, int up) {
    int a = left + up;
    return a == 0 ? 0 : a == 1 ? 1 : a == 2 ? 2 : a == 3 ? 3
         : a <= 5 ? 4 : a <= 7 ? 5 : a <= 11 ? 6 : a <= 15 ? 7
         : a <= 23 ? 8 : a <= 31 ? 9 : a <= 47 ? 10 : a <= 63 ? 11
         : a <= 95 ? 12 : a <= 127 ? 13 : a <= 191 ? 14 : 15;
}

/* ---------------- scratch ---------------- */

int vid_scratch_init(vid_scratch_t *s, size_t max_block, size_t max_frame, int want_lz) {
    vid_init();
    memset(s, 0, sizeof *s);
    s->cap = max_block;
    s->res = malloc(max_block);
    s->alt = malloc(max_frame ? max_frame : 1);
    s->mcres = malloc(max_frame ? max_frame : 1);
    s->model = malloc(sizeof *s->model);
    s->pmodel = malloc(sizeof *s->pmodel);
    /* One vector per macroblock, plus slack for the partial blocks along the
     * right and bottom edges. Derived from VID_MB_SIZE so the two stay in step. */
    s->mv_cap = max_block / (VID_MB_SIZE * VID_MB_SIZE) + 4096;
    s->mvs = malloc(s->mv_cap * sizeof(vid_mv_t));
    /* The staging buffer only has to hold a form that beats raw; anything
     * larger trips the writer's overflow flag and falls back to a raw block. */
    s->tmp = malloc(max_block + 8192);
    if (!s->res || !s->alt || !s->tmp || !s->mcres || !s->mvs || !s->model || !s->pmodel) {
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
    free(s->mcres); free(s->mvs); free(s->model); free(s->pmodel);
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
 * the coded result was measurably worse (gradient 22.8x fell to 13.8x).
 *
 * This is the default scorer because it wins where it matters most. Scoring
 * with the range coder's own prices instead (price_frame below) was tried in
 * four forms: against the live model, against a fresh model with adaptation,
 * the same with the vector field charged flat, and against a copy of the live
 * model with adaptation. All four landed on 14.30x for 5.21 GB of real 1080p
 * footage where this estimate reaches 14.54x, and cost 62% more encode time.
 *
 * The lesson is that a MODE decision and a PARSE decision are different
 * problems. The lz parser compares many small alternatives under a model that
 * barely moves between them, and live prices are exactly right there. A mode
 * decision compares whole frames whose statistics differ wildly, and a
 * self-contained measure of a candidate's own statistics turns out to be the
 * more robust signal.
 *
 * Except on flat content, where prices did win: one static scene went 246x to
 * 252x. So prices are kept, gated on the regime where they earned it — see the
 * second attempt in vid_encode. */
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

/* Chroma planes ride the same vectors, halved on whichever axis is subsampled.
 * Vectors are in half-pel units, so the halving lands chroma on its own
 * half-pel grid rather than losing precision. */
static void mv_scale(const vid_geom_t *g, int *xs, int *ys) {
    *xs = (g->cw && g->cw < g->w) ? 2 : 1;
    *ys = (g->ch && g->ch < g->h) ? 2 : 1;
}

/* Half-pel sample from the reference. Bilinear with fixed integer rounding, so
 * encoder and decoder land on the same byte: real motion rarely falls on a
 * whole pixel, and a half-pel vector cuts the residual where a whole-pixel one
 * leaves an edge behind.
 *
 * A sharper H.264-style 6-tap filter was tried here and came out slightly
 * worse (14.516x against 14.544x) and 17% slower. Bilinear smooths, and so did
 * the lossy encoder that produced the frames being coded; the sharper filter
 * fights that, and its wider reach also shrinks the usable vector range near
 * the frame edges. On genuinely raw camera footage the balance may differ. */
static inline int mc_sample(const uint8_t *p, int stride, int fx, int fy) {
    if (!fx) return fy ? (p[0] + p[stride] + 1) >> 1 : p[0];
    if (!fy) return (p[0] + p[1] + 1) >> 1;
    return (p[0] + p[1] + p[stride] + p[stride + 1] + 2) >> 2;
}

/* Split a half-pel vector into a whole-pixel origin and a phase, clamped so
 * every read (including the +1 neighbour a phase needs) stays inside the plane.
 * Encoder and decoder both go through here, so a clamp can never desynchronise
 * them. */
static void mv_split(int dh, int origin, int span, int limit, int *base, int *frac) {
    int b = origin + (dh >> 1);     /* arithmetic shift floors, which is wanted */
    int f = dh & 1;
    if (b < 0) { b = 0; f = 0; }
    if (b + span + f > limit) { b = limit - span; f = 0; }
    if (b < 0) { b = 0; f = 0; }
    *base = b; *frac = f;
}

static int mv_fits(int dh, int origin, int span, int limit) {
    int b = origin + (dh >> 1), f = dh & 1;
    return b >= 0 && b + span + f <= limit;
}

/* SAD against a possibly half-pel reference position. */
static uint32_t sad_at(const uint8_t *cur, const uint8_t *prev, int w,
                       int x0, int y0, int bw, int bh, int dxh, int dyh,
                       uint32_t ceiling) {
    int xi = x0 + (dxh >> 1), fx = dxh & 1;
    int yi = y0 + (dyh >> 1), fy = dyh & 1;
    uint32_t s = 0;
    for (int y = 0; y < bh; y++) {
        const uint8_t *pc = cur + (size_t)(y0 + y) * w + x0;
        const uint8_t *pp = prev + (size_t)(yi + y) * w + xi;
        for (int x = 0; x < bw; x++) {
            int d = (int)pc[x] - mc_sample(pp + x, w, fx, fy);
            s += (uint32_t)(d < 0 ? -d : d);
        }
        if (s >= ceiling) return s;          /* abandon a losing candidate early */
    }
    return s;
}

/* Whole-pixel log search seeded from the zero vector and the neighbours', then
 * one pass over the eight surrounding half-pel positions. Vectors are returned
 * and stored in HALF-PEL units throughout. */
static vid_mv_t search_mb(const uint8_t *cur, const uint8_t *prev, int w, int h,
                          int x0, int y0, int bw, int bh,
                          vid_mv_t left, vid_mv_t up) {
    int lim = 2 * VID_MV_RANGE;              /* search range in half-pel units */

    int bx = 0, by = 0;                      /* whole-pixel stage, in pixels */
    uint32_t bestsad = sad_at(cur, prev, w, x0, y0, bw, bh, 0, 0, UINT32_MAX);

    const vid_mv_t cand[2] = {left, up};
    for (int k = 0; k < 2; k++) {
        int dx = cand[k].dx / 2, dy = cand[k].dy / 2;   /* neighbours are half-pel */
        if ((dx == 0 && dy == 0) || dx * 2 < -lim || dx * 2 > lim ||
            dy * 2 < -lim || dy * 2 > lim) continue;
        if (!mv_fits(dx * 2, x0, bw, w) || !mv_fits(dy * 2, y0, bh, h)) continue;
        uint32_t s = sad_at(cur, prev, w, x0, y0, bw, bh, dx * 2, dy * 2, bestsad);
        if (s < bestsad) { bestsad = s; bx = dx; by = dy; }
    }

    static const int ox[4] = {-1, 1, 0, 0}, oy[4] = {0, 0, -1, 1};
    for (int step = 8; step >= 1; step >>= 1) {
        for (int round = 0; round < 3; round++) {
            int moved = 0;
            for (int k = 0; k < 4; k++) {
                int dx = bx + ox[k] * step, dy = by + oy[k] * step;
                if (dx * 2 < -lim || dx * 2 > lim || dy * 2 < -lim || dy * 2 > lim)
                    continue;
                if (!mv_fits(dx * 2, x0, bw, w) || !mv_fits(dy * 2, y0, bh, h)) continue;
                uint32_t s = sad_at(cur, prev, w, x0, y0, bw, bh, dx * 2, dy * 2, bestsad);
                if (s < bestsad) { bestsad = s; bx = dx; by = dy; moved = 1; }
            }
            if (!moved) break;
        }
    }

    int hx = bx * 2, hy = by * 2;
    for (int j = -1; j <= 1; j++) {
        for (int i = -1; i <= 1; i++) {
            if (!i && !j) continue;
            int dxh = hx + i, dyh = hy + j;
            if (dxh < -lim || dxh > lim || dyh < -lim || dyh > lim) continue;
            if (!mv_fits(dxh, x0, bw, w) || !mv_fits(dyh, y0, bh, h)) continue;
            uint32_t s = sad_at(cur, prev, w, x0, y0, bw, bh, dxh, dyh, bestsad);
            if (s < bestsad) { bestsad = s; hx = dxh; hy = dyh; }
        }
    }

    vid_mv_t out = { (int8_t)hx, (int8_t)hy };
    return out;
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
            /* Chroma inherits the luma vector scaled by its subsampling factor.
             * Both stay in half-pel units of their own plane, so 4:2:0 chroma
             * ends up with the same effective precision as the luma. */
            int xi, yi, fx, fy;
            mv_split(v.dx / xs, x0, bw, w, &xi, &fx);
            mv_split(v.dy / ys, y0, bh, h, &yi, &fy);
            for (int y = 0; y < bh; y++) {
                size_t co = (size_t)(y0 + y) * w + x0;
                const uint8_t *pp = prev + (size_t)(yi + y) * w + xi;
                if (forward)
                    for (int x = 0; x < bw; x++)
                        res[co + x] = (uint8_t)(cur[co + x] - mc_sample(pp + x, w, fx, fy));
                else
                    for (int x = 0; x < bw; x++)
                        cur[co + x] = (uint8_t)(mc_sample(pp + x, w, fx, fy) + res[co + x]);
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

int vid_mb_cols(const vid_geom_t *g) { return mb_cols(g->w); }
size_t vid_mb_count(const vid_geom_t *g) { return mb_count(g); }
void vid_motion_field(const uint8_t *cur, const uint8_t *prev,
                      const vid_geom_t *g, vid_mv_t *mvs) {
    estimate_motion(cur, prev, g, mvs);
}
void vid_motion_predict(uint8_t *out, const uint8_t *prev,
                        const vid_geom_t *g, const vid_mv_t *mvs) {
    plane_t pl[3];
    int np = frame_planes(g, pl), cols = mb_cols(g->w), xs, ys;
    mv_scale(g, &xs, &ys);
    for (int i = 0; i < np; i++) {
        int sx = i ? xs : 1, sy = i ? ys : 1, mbw = VID_MB_SIZE / sx, mbh = VID_MB_SIZE / sy;
        const uint8_t *src = prev + pl[i].off;
        uint8_t *dst = out + pl[i].off;
        int w = pl[i].w, h = pl[i].h;
        for (int y0 = 0; y0 < h; y0 += mbh)
            for (int x0 = 0; x0 < w; x0 += mbw) {
                int bw = w - x0 < mbw ? w - x0 : mbw, bh = h - y0 < mbh ? h - y0 : mbh;
                vid_mv_t v = mvs[(y0 / mbh) * cols + x0 / mbw];
                int xi, yi, fx, fy;
                mv_split(v.dx / sx, x0, bw, w, &xi, &fx);
                mv_split(v.dy / sy, y0, bh, h, &yi, &fy);
                for (int y = 0; y < bh; y++) {
                    const uint8_t *pp = src + (size_t)(yi + y) * w + xi;
                    uint8_t *d = dst + (size_t)(y0 + y) * w + x0;
                    for (int x = 0; x < bw; x++) d[x] = (uint8_t)mc_sample(pp + x, w, fx, fy);
                }
            }
    }
}

/* Vectors are coded as a difference against the left neighbour, zigzagged so
 * that 0, -1, 1, -2, 2 map to 0, 1, 2, 3, 4. Neighbouring blocks in real
 * footage move together, so those differences cluster hard on zero.
 * Residual bytes are coded raw: zigzagging them too was tried and came out
 * 0.1% worse, because each node of an adaptive tree learns its own split and
 * does not need the symbols pre-ordered by magnitude. */
static inline uint8_t mv_sym(int v) { return (uint8_t)((v << 1) ^ (v >> 7)); }
static inline int mv_unsym(uint8_t s) { return (int)(s >> 1) ^ -(int)(s & 1); }

/* ---------------- residual coding over one plane ----------------
 * One token per step: either a zero run or a literal residual, always against
 * the model of the two already-coded neighbours. Runs never cross a plane
 * boundary, so the neighbour offsets stay valid. Encoder and decoder walk the
 * plane in exactly the same order and adapt the same models, so the two stay
 * in step without anything being transmitted. */

static void code_plane(uint8_t *res, int w, int h, int chroma,
                       vid_model_t *m, rc_enc_t *e, rc_dec_t *d) {
    int base = chroma * VID_NACT;
    size_t n = (size_t)w * h;
    size_t i = 0;
    int x = 0, y = 0;
    while (i < n) {
        int c = base + ((x == 0 || y == 0)
                        ? 0 : act_of(abs_res(res[i - 1]), abs_res(res[i - w])));

        if (e) {
            size_t run = 0;
            if (res[i] == 0) {
                size_t j = i;
                while (j < n && res[j] == 0) j++;
                if (j - i >= VID_MIN_RUN) run = j - i;
            }
            if (run) {
                uint32_t take = run > run_cap ? run_cap : (uint32_t)run;
                int rc = run_code_for(take);
                rc_encode_bit(e, &m->is_run[c], 1);
                rc_encode_tree(e, m->runc[c], 6, (uint32_t)rc);
                rc_encode_direct(e, take - run_base[rc], run_extra[rc]);
                i += take;
                size_t adv = (size_t)x + take;
                x = (int)(adv % w);
                y += (int)(adv / w);
                continue;
            }
            rc_encode_bit(e, &m->is_run[c], 0);
            rc_encode_tree(e, m->lit[c], 8, res[i]);
        } else {
            if (rc_decode_bit(d, &m->is_run[c])) {
                int rc = (int)rc_decode_tree(d, m->runc[c], 6);
                if (rc >= VID_NRUN) { d->overflow = 1; return; }
                size_t run = run_base[rc] + (size_t)rc_decode_direct(d, run_extra[rc]);
                if (run == 0 || i + run > n) { d->overflow = 1; return; }
                memset(res + i, 0, run);
                i += run;
                size_t adv = (size_t)x + run;
                x = (int)(adv % w);
                y += (int)(adv / w);
                continue;
            }
            res[i] = (uint8_t)rc_decode_tree(d, m->lit[c], 8);
            if (d->overflow) return;
        }
        i++;
        if (++x == w) { x = 0; y++; }
    }
}

static void code_block(uint8_t *res, size_t nframes, size_t fb,
                       const vid_geom_t *g, vid_model_t *m,
                       rc_enc_t *e, rc_dec_t *d) {
    plane_t pl[3];
    int np = frame_planes(g, pl);
    for (size_t f = 0; f < nframes; f++)
        for (int i = 0; i < np; i++)
            code_plane(res + f * fb + pl[i].off, pl[i].w, pl[i].h, i > 0, m, e, d);
}

/* What the coder above would actually charge for this residual, in sixteenths
 * of a bit. It has to walk in the same order and take the same decisions as the
 * encoder branch of code_plane, or it is pricing a different stream; the two
 * are kept adjacent for that reason. The model passed in adapts along the walk
 * and is thrown away afterwards. */
static uint64_t price_plane(const uint8_t *res, int w, int h, int chroma,
                            vid_model_t *m) {
    int base = chroma * VID_NACT;
    size_t n = (size_t)w * h;
    size_t i = 0;
    int x = 0, y = 0;
    uint64_t price = 0;
    while (i < n) {
        int c = base + ((x == 0 || y == 0)
                        ? 0 : act_of(abs_res(res[i - 1]), abs_res(res[i - w])));

        size_t run = 0;
        if (res[i] == 0) {
            size_t j = i;
            while (j < n && res[j] == 0) j++;
            if (j - i >= VID_MIN_RUN) run = j - i;
        }
        if (run) {
            uint32_t take = run > run_cap ? run_cap : (uint32_t)run;
            int rc = run_code_for(take);
            price += rc_bit_price_adapt(&m->is_run[c], 1);
            price += rc_tree_price_adapt(m->runc[c], 6, (uint32_t)rc);
            price += rc_direct_price(run_extra[rc]);
            i += take;
            size_t adv = (size_t)x + take;
            x = (int)(adv % w);
            y += (int)(adv / w);
            continue;
        }
        price += rc_bit_price_adapt(&m->is_run[c], 0);
        price += rc_tree_price_adapt(m->lit[c], 8, res[i]);
        i++;
        if (++x == w) { x = 0; y++; }
    }
    return price;
}

static uint64_t price_frame(const uint8_t *res, const vid_geom_t *g,
                            vid_model_t *m) {
    plane_t pl[3];
    int np = frame_planes(g, pl);
    uint64_t price = 0;
    for (int i = 0; i < np; i++)
        price += price_plane(res + pl[i].off, pl[i].w, pl[i].h, i > 0, m);
    return price;
}

/* Vectors ride the same stream, differenced against the left neighbour. */
static void code_motion_field(vid_mv_t *mv, size_t mbs, int cols,
                              vid_model_t *m, rc_enc_t *e, rc_dec_t *d) {
    for (size_t k = 0; k < mbs; k++) {
        int px = (k % (size_t)cols) ? mv[k - 1].dx : 0;
        int py = (k % (size_t)cols) ? mv[k - 1].dy : 0;
        if (e) {
            rc_encode_tree(e, m->mv, 8, mv_sym(mv[k].dx - px));
            rc_encode_tree(e, m->mv, 8, mv_sym(mv[k].dy - py));
        } else {
            mv[k].dx = (int8_t)(mv_unsym((uint8_t)rc_decode_tree(d, m->mv, 8)) + px);
            mv[k].dy = (int8_t)(mv_unsym((uint8_t)rc_decode_tree(d, m->mv, 8)) + py);
        }
    }
}

/* ---------------- mode decision ----------------
 * Both scorers answer the same question — what will this candidate residual
 * cost — and the walk around them is identical. Which one to believe is the
 * whole subject of the comment on estimate_bits. Fills modes[] and the residual
 * buffer, and returns how many frames chose MOTION. */

static uint64_t score_frame(vid_scratch_t *s, const uint8_t *res, size_t fb,
                            const vid_geom_t *g, int use_price) {
    if (!use_price) return estimate_bits(res, fb);
    model_reset(s->pmodel);          /* a clean model, adapting along the walk */
    return price_frame(res, g, s->pmodel);
}

/* How close the two best candidates for a frame came, as a percentage of the
 * runner-up. Zero means the scorer could not separate them. */
static unsigned margin_pct(uint64_t best, uint64_t second) {
    if (second == UINT64_MAX || second == 0) return 100;
    return (unsigned)(((second - best) * 100) / second);
}

static size_t choose_modes(vid_scratch_t *s, const uint8_t *in, size_t nframes,
                           size_t fb, const vid_geom_t *g, size_t mbs,
                           uint8_t *modes, int use_price, unsigned *closest) {
    uint8_t *res = s->res;
    size_t nmotion = 0;
    /* The overheads charged below are in whole bits; prices count sixteenths. */
    uint64_t unit = use_price ? (1u << RC_PRICE_SHIFT) : 1;
    unsigned tie = 100;

    for (size_t f = 0; f < nframes; f++) {
        const uint8_t *cur = in + f * fb;
        uint8_t *dst = res + f * fb;
        frame_spatial(cur, g, dst);
        modes[f] = MODE_SPATIAL;
        if (f == 0) continue;

        const uint8_t *prev = in + (f - 1) * fb;
        uint64_t best = score_frame(s, dst, fb, g, use_price);
        uint64_t second = UINT64_MAX;

        for (size_t i = 0; i < fb; i++) s->alt[i] = (uint8_t)(cur[i] - prev[i]);
        uint64_t tcost = score_frame(s, s->alt, fb, g, use_price);
        if (tcost < best) {
            second = best;
            best = tcost;
            memcpy(dst, s->alt, fb);
            modes[f] = MODE_TEMPORAL;
        } else second = tcost;

        /* Motion search is the expensive step. Skip it when the frame already
         * codes cheaply, since nothing there is worth chasing. */
        if (best > (uint64_t)(fb / 2) * unit) {
            vid_mv_t *mv = s->mvs + f * mbs;
            estimate_motion(cur, prev, g, mv);
            frame_motion((uint8_t *)cur, prev, g, s->mcres, mv, 1);
            /* the vectors themselves, plus a share of the table they need */
            uint64_t mcost = score_frame(s, s->mcres, fb, g, use_price)
                           + ((uint64_t)mbs * 8 + 512) * unit;
            if (mcost < best) {
                second = best;
                best = mcost;
                memcpy(dst, s->mcres, fb);
                modes[f] = MODE_MOTION;
                nmotion++;
            } else if (mcost < second) second = mcost;
        }

        unsigned m = margin_pct(best, second);
        if (m < tie) tie = m;
    }
    if (closest) *closest = tie;
    return nmotion;
}

/* ---------------- encode ---------------- */

/* One adaptive stream into the staging buffer: modes, then the vectors of every
 * MOTION frame, then the residual tokens. Nothing else needs to be
 * transmitted. Returns the staged size, or 0 if it did not fit. */
static size_t encode_predicted(vid_scratch_t *s, size_t nframes, size_t fb,
                               const vid_geom_t *g, size_t mbs,
                               const uint8_t *modes, size_t nmotion) {
    vid_model_t *m = s->model;
    model_reset(m);
    s->tmp[0] = 1;
    rc_enc_t e;
    rc_enc_init(&e, s->tmp + 1, s->cap + 8192 - 1);

    for (size_t f = 0; f < nframes; f++)
        rc_encode_tree(&e, m->mode, MODE_BITS, modes[f]);

    if (nmotion) {
        int cols = mb_cols(g->w);
        for (size_t f = 1; f < nframes; f++)
            if (modes[f] == MODE_MOTION)
                code_motion_field(s->mvs + f * mbs, mbs, cols, m, &e, NULL);
    }

    code_block(s->res, nframes, fb, g, m, &e, NULL);
    size_t comp = rc_enc_flush(&e);
    return comp ? comp + 1 : 0;
}

size_t vid_encode(vid_scratch_t *s, const uint8_t *in, size_t n,
                  const vid_geom_t *g, uint8_t *out, size_t cap) {
    size_t fb = vid_frame_bytes(g);
    if (fb == 0 || n == 0 || n % fb != 0 || n > s->cap || cap < n + 1) return 0;
    size_t nframes = n / fb;
    if (nframes > VID_MAX_FRAMES) return 0;

    uint8_t modes[VID_MAX_FRAMES];
    size_t mbs = mb_count(g);
    if (mbs * (nframes ? nframes : 1) > s->mv_cap) return 0;

    unsigned closest;
    size_t nmotion = choose_modes(s, in, nframes, fb, g, mbs, modes, 0, &closest);
    size_t predicted = encode_predicted(s, nframes, fb, g, mbs, modes, nmotion);
    const uint8_t *staged = s->tmp;

    /* Then the same block again, scored by the coder's own prices. Prices lose
     * on photographic footage and win on flat content, and the attempt above
     * has just measured which of the two this block is: past VID_FLAT_RATIO it
     * is flat. Whichever attempt comes out smaller is the one that ships, so
     * this can only cost time, never bytes.
     *
     * It still costs time on the wrong blocks without the second condition. A
     * blank block sails past VID_FLAT_RATIO, but temporal beats the field there
     * by such a distance that no scorer would call it differently, and pricing
     * it is pure waste — measured at 4s a block on a 1080p clip whose blank
     * stretches doubled the whole encode.
     *
     * VID_TIE_MARGIN is where that waste stops, and it is a trade rather than
     * a law. Below 20% the gate gives back bytes on promo footage. Above it,
     * one class does pay: a static scene under a large, slowly drifting
     * gradient wins on prices out at margins of 20 to 31, worth up to 1.06% of
     * the block. Those stay unclaimed because no scalar threshold can take them
     * without also admitting the waste they sit among — the same promo footage
     * idles at 22 to 41, and widening the gate to 35 costs 60% more encode time
     * there for no bytes at all. Waste that is cheap to exclude is excluded by
     * a mile: screen capture sits at 57 to 98, blank gameplay at 97 to 99.
     *
     * Which is why the second attempt exists in this shape. Every one of these
     * gates is an economy on time, never on correctness: the smaller output
     * always ships. A single-frame block has no mode to choose at all. */
    if (predicted && nframes > 1 && closest < VID_TIE_MARGIN
        && predicted < n / VID_FLAT_RATIO) {
        memcpy(out, s->tmp, predicted);        /* park the first attempt */
        staged = out;
        size_t nm = choose_modes(s, in, nframes, fb, g, mbs, modes, 1, NULL);
        size_t priced = encode_predicted(s, nframes, fb, g, mbs, modes, nm);
        if (priced && priced < predicted) { predicted = priced; staged = s->tmp; }
    }

    /* Race the general matcher, but only where it could plausibly win: a single
     * frame per block (no temporal mode available) and a predicted form already
     * in the flat regime lz is good at. */
    size_t lzsize = 0;
    if (s->has_lz && (predicted == 0 || predicted < n / VID_FLAT_RATIO))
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
    if (staged != out) memcpy(out, staged, predicted);
    return predicted;
}

/* ---------------- decode ---------------- */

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

    vid_model_t *m = malloc(sizeof *m);
    if (!m) return -1;
    model_reset(m);

    rc_dec_t d;
    rc_dec_init(&d, in + 1, inlen - 1);

    uint8_t modes[VID_MAX_FRAMES];
    size_t nmotion = 0;
    for (size_t f = 0; f < nframes; f++) {
        modes[f] = (uint8_t)rc_decode_tree(&d, m->mode, MODE_BITS);
        if (modes[f] > MODE_MOTION || (f == 0 && modes[f] != MODE_SPATIAL)) {
            free(m); return -1;
        }
        if (modes[f] == MODE_MOTION) nmotion++;
    }

    size_t mbs = mb_count(g);
    vid_mv_t *mvs = NULL;
    if (nmotion) {
        mvs = calloc(nframes * (mbs ? mbs : 1), sizeof(vid_mv_t));
        if (!mvs) { free(m); return -1; }
        int cols = mb_cols(g->w);
        for (size_t f = 1; f < nframes; f++)
            if (modes[f] == MODE_MOTION)
                code_motion_field(mvs + f * mbs, mbs, cols, m, NULL, &d);
    }

    code_block(out, nframes, fb, g, m, NULL, &d);
    int bad = d.overflow;
    free(m);
    if (bad) { free(mvs); return -1; }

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
