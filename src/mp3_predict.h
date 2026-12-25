/* mp3_predict.h — guessing the next MP3 granule from the sound so far.
 *
 * Context models see magnitudes and leave the signs, a fifth of the file, at
 * one bit each. But a held note does not stop at a granule boundary. This runs
 * the hybrid filterbank backwards far enough to get 32 subband signals, fits a
 * high-order linear predictor to each, extrapolates them past the last known
 * sample and transforms the result forward again. What comes out is a signed
 * estimate of every coefficient about to be coded.
 *
 * The estimate only steers probabilities, so a wrong one costs bits and never
 * correctness. It does have to be the SAME wrong one on every machine, which is
 * why this is fixed point throughout. */
#ifndef PP_MP3_PREDICT_H
#define PP_MP3_PREDICT_H

#include <stdint.h>

#define MP3P_SUB    32
#define MP3P_SLOTS  24                   /* granules of history */
#define MP3P_HIST   (MP3P_SLOTS * 18)
#define MP3P_ORDER  32

typedef struct {
    int32_t hist[2][MP3P_SUB][MP3P_HIST]; /* subband samples, oldest first */
    int32_t tail[2][MP3P_SUB][18];        /* aliased second half of the last block */
    int     filled[2];
} mp3_pred_t;

void mp3p_init(void);                     /* idempotent; call before threads */

/* v^(4/3) * 2^((step - 210) / 4), the decoder's value, in Q26. */
int32_t mp3p_dequant(int v, int step);
/* The quantised magnitude (Q4) that a Q26 amplitude has at a step size. */
int mp3p_requant(uint32_t amp, int step);

/* Estimate of the coming granule, in frequency order, for the first `lines`
 * coefficients. block_type 2 (short)
 * yields zeros: transients are not predictable this way. */
void mp3p_predict(const mp3_pred_t *p, int ch, int block_type, int lines,
                  int32_t out[576]);
void mp3p_push(mp3_pred_t *p, int ch, int block_type, int mixed, const int32_t x[576]);

/* The stream switched between left/right and mid/side: follow it. */
void mp3p_rotate(int32_t *a, int32_t *b, int n);
void mp3p_toggle_ms(mp3_pred_t *p);

#endif /* PP_MP3_PREDICT_H */
