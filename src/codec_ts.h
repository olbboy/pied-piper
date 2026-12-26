/* codec_ts.h — time-series float64 codec.
 * Each block is self-contained (no inter-block context) — the "middle-out"
 * property: compression AND decompression can start at any block boundary. */
#ifndef PP_CODEC_TS_H
#define PP_CODEC_TS_H

#include <stdint.h>
#include <stddef.h>
#include "rangecoder.h"

/* Strides the encoder will try. Telemetry is frequently dumped with the columns
 * interleaved, and differencing against the immediately previous sample is then
 * meaningless: it subtracts voltage from temperature. Differencing against the
 * same column one row back is what the data actually supports. */
#define TS_NSTRIDE 10
#define TS_MAXBUCK 65      /* magnitude buckets: 0, then 1..64 significant bits */
#define TS_NCTX    16      /* context = previous bucket, capped */

/* Almost every telemetry residual is small, so the common path codes the exact
 * zigzagged value through one 8-bit tree and never touches the magnitude
 * machinery. Routing everything through a bucket first was tried and lost 2.5%
 * on a grid-frequency trace: a bucket tree charges seven binary decisions to
 * say "this is a small number", which is most of what a small number costs.
 *
 * A zero gets its own flag ahead of that tree. A resting sensor emits nothing
 * else, and walking eight tree levels to spell out "zero" cost 4% on a
 * battery state-of-charge trace even with every level well adapted. */
#define TS_ESCAPE 255

/* Values that cannot join the integer stream: NaN, an infinity, or anything
 * that will not survive the round trip through the chosen scale. One of them
 * used to force the whole block into XOR mode, which on a trace with 5% NaN
 * gaps meant 1.11x where gzip managed 5.27x. They now travel in a side channel
 * and the integer stream holds the previous value across them, so the residuals
 * either side stay small. */
/* Every level of a binary tree carries its own estimation error, and they
 * compound along the path. Measured on a grid-frequency trace, an 8-level walk
 * spent 2.496 bits where the symbol's own entropy was 2.374, a 5% surcharge
 * bought entirely by tree depth. Small values take a 4-level tree instead and
 * escape into the wide one only when they have to. */
#define TS_SMALL 15                 /* 4-bit tree covers 1..14, 15 escapes */

typedef struct {
    rc_prob_t is_exc[2];            /* this sample is an exception */
    rc_prob_t sym4[TS_NCTX][16];    /* 4-bit tree over the common small values */
    rc_prob_t excb[8][256];         /* its raw bits, one tree per byte position */
    rc_prob_t zero[TS_NCTX];        /* residual is exactly zero */
    rc_prob_t sym[TS_NCTX][256];    /* 8-bit tree; 255 escapes to the bucket path */
    rc_prob_t buck[128];            /* 7-bit tree over the magnitude bucket */
    rc_prob_t low[16];              /* the bit just under the leading one */
    rc_prob_t xzero[2];             /* XOR mode: value repeated */
    rc_prob_t xsame[2];             /* XOR mode: window reused */
    rc_prob_t xlead[32];            /* XOR mode: leading-zero count */
    rc_prob_t xwidth[64];           /* XOR mode: significant width */
} ts_model_t;

/* Worst case is the raw fallback: every sample verbatim plus a small header. */
static inline size_t ts_max_comp_size(size_t nsamples) {
    return 256 + nsamples * 9;
}

/* Encode n float64 samples. Returns compressed byte count, or 0 on overflow. */
size_t ts_encode_f64(const double *samples, size_t n, uint8_t *out, size_t cap);

/* The same with the first version of the format only. */
size_t ts_encode_v1(const double *samples, size_t n, uint8_t *out, size_t cap);

/* Rows of `cols` columns, each column on its own; see ts_table.h. */
size_t ts_encode_rows(const double *samples, size_t n, int cols, uint8_t *out, size_t cap, int threads);

/* Decode exactly n samples. Returns 0 on success, -1 on malformed input. */
int ts_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n);
int ts_decode_rows(const uint8_t *in, size_t inlen, double *out, size_t n, int threads);

/* The integer behind each decimal sample, for codec_tsx.c. exc[i] marks the
 * samples that have none at the chosen scale 10^k; q[i] then repeats the last
 * good value. Returns 0 if the data is not decimal-quantised. */
int    ts_to_int(const double *s, size_t n, int64_t *q, uint8_t *exc, int *k, size_t *nexc);
double ts_from_int(int64_t q, int k);

#endif /* PP_CODEC_TS_H */
