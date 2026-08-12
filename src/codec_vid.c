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

#define VID_NRUN    40
#define VID_NSYM    (256 + VID_NRUN)   /* 296, within HUF_MAX_SYMS */
#define VID_MIN_RUN 4                  /* shorter zero runs stay literals */
#define VID_NCTX    8

#define MODE_SPATIAL  0
#define MODE_TEMPORAL 1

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
    /* The staging buffer only has to hold a form that beats raw; anything
     * larger trips the writer's overflow flag and falls back to a raw block. */
    s->tmp = malloc(max_block + 8192);
    if (!s->res || !s->alt || !s->tmp) { vid_scratch_free(s); return -1; }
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

static uint64_t residual_cost(const uint8_t *res, size_t n) {
    uint64_t sum = 0;
    for (size_t i = 0; i < n; i++) sum += cost_of[res[i]];
    return sum;
}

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

    for (size_t f = 0; f < nframes; f++) {
        const uint8_t *cur = in + f * fb;
        uint8_t *dst = res + f * fb;
        frame_spatial(cur, g, dst);
        modes[f] = MODE_SPATIAL;
        if (f == 0) continue;

        const uint8_t *prev = in + (f - 1) * fb;
        for (size_t i = 0; i < fb; i++) s->alt[i] = (uint8_t)(cur[i] - prev[i]);
        if (residual_cost(s->alt, fb) < residual_cost(dst, fb)) {
            memcpy(dst, s->alt, fb);
            modes[f] = MODE_TEMPORAL;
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
    for (size_t f = 0; f < nframes; f++) bw_putbit(&w, modes[f]);
    bw_putbit(&w, nctx == VID_NCTX);
    if (nctx == 1) {
        put_table(&w, mlen);
    } else {
        for (int c = 0; c < VID_NCTX; c++) {
            bw_putbit(&w, used[c]);
            if (used[c]) put_table(&w, len + (size_t)c * VID_NSYM);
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
    for (size_t f = 0; f < nframes; f++) modes[f] = (uint8_t)br_getbit(&r);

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

    /* Residuals land in `out`, then each frame is restored in place. A frame
     * is fully rebuilt before the next one reads it, so no extra buffer is
     * needed beyond one frame of scratch. */
    plane_t pl[3];
    int np = frame_planes(g, pl);
    for (size_t f = 0; f < nframes; f++)
        for (int i = 0; i < np; i++)
            if (unscan_plane(out + f * fb + pl[i].off, pl[i].w, pl[i].h, nctx,
                             &r, dec, present) != 0)
                return -1;

    uint8_t *frame_res = malloc(fb);
    if (!frame_res) return -1;
    for (size_t f = 0; f < nframes; f++) {
        uint8_t *cur = out + f * fb;
        memcpy(frame_res, cur, fb);
        if (modes[f] == MODE_SPATIAL) {
            frame_spatial_inv(cur, g, frame_res);
        } else if (f == 0) {
            free(frame_res);
            return -1;                    /* frame 0 has no previous frame */
        } else {
            const uint8_t *prev = out + (f - 1) * fb;
            for (size_t i = 0; i < fb; i++)
                cur[i] = (uint8_t)(prev[i] + frame_res[i]);
        }
    }
    free(frame_res);
    return 0;
}
