/* ts_grid.h — a column of doubles as whole steps of something.
 *
 * What a sensor sends is a count: of 1/256 g, of 0.4029304 microvolts, of five
 * minutes. By the time it is a double it has been multiplied, shifted, rounded
 * to some decimals and rounded again to 53 bits. Undoing that leaves the count,
 * which is small and moves little, and now and then a correction. */
#ifndef PP_TS_GRID_H
#define PP_TS_GRID_H

#include <stdint.h>
#include <stddef.h>

/* The first byte of a payload; codec_ts.c has its own below these. */
#define TSG_GRID 2
#define TSG_SAME 3

/* Returns the compressed size, or 0 if it does not fit. Any bits will do for
 * input, NaN and -0.0 included. */
size_t tsg_encode(const double *s, size_t n, uint8_t *out, size_t cap);

/* Decodes exactly n samples. 0 on success, -1 on malformed input. */
int tsg_decode(const uint8_t *in, size_t inlen, double *out, size_t n);

#endif /* PP_TS_GRID_H */
