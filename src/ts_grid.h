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
#include "ts_join.h"

/* The first byte of a payload; codec_ts.c has its own below these. */
#define TSG_GRID 2
#define TSG_SAME 3

/* Returns the compressed size, or 0 if it does not fit. Any bits will do for
 * input, NaN and -0.0 included. */
size_t tsg_encode(const double *s, size_t n, uint8_t *out, size_t cap);

/* The same in steps, for a column that is to be coded in more ways than one:
 * finding its grid is half the work. NULL if it is one value from end to end, or
 * for lack of memory. */
typedef struct tsg_column tsg_column_t;
tsg_column_t *tsg_take(const double *s, size_t n);
size_t tsg_write(tsg_column_t *c, uint8_t *out, size_t cap);
double tsg_bits(const tsg_column_t *c);        /* about what it will take, a number */
void tsg_drop(tsg_column_t *c);

/* Decodes exactly n samples. 0 on success, -1 on malformed input. */
int tsg_decode(const uint8_t *in, size_t inlen, double *out, size_t n);

/* The same with the columns to the left at hand. Encoding gives 0 also when they
 * are of no use; how it compares with the above is for the caller to see, unless
 * it is so much smaller that there is no need (*sure). Where size is all that
 * counts sure is NULL. */
size_t tsg_write_joined(tsg_column_t *c, tsj_from_t *from, uint8_t *out, size_t cap, int *sure);
int tsg_decode_joined(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from);

/* The same by ts_mix.c, slowly. It goes by what tsg_write_joined() found, if that
 * was called; from may be NULL. */
size_t tsg_write_mixed(tsg_column_t *c, tsj_from_t *from, uint8_t *out, size_t cap);
int tsg_decode_mixed(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from);

#endif /* PP_TS_GRID_H */
