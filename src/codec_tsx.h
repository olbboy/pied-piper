/* codec_tsx.h — the slow, small form of a time-series block.
 *
 * Finds the same integers behind the decimals as codec_ts.c, then predicts each
 * from its own past and from the other columns of its row, and codes what is
 * left under about twenty contexts at once. */
#ifndef PP_CODEC_TSX_H
#define PP_CODEC_TSX_H

#include <stdint.h>
#include <stddef.h>

/* Returns compressed bytes, or 0 if the samples are not decimal-quantised or
 * the result does not fit; the caller then uses another codec. */
size_t tsx_encode_f64(const double *s, size_t n, uint8_t *out, size_t cap);

/* Decodes exactly n samples. 0 on success, -1 on malformed input. */
int tsx_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n);
/* The same, but calls `tell` now and then with how many numbers are done. */
int tsx_decode_told(const uint8_t *in, size_t inlen, double *out, size_t n, void (*tell)(void *arg, size_t done), void *arg);

#endif /* PP_CODEC_TSX_H */
