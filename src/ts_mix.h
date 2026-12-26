/* ts_mix.h — a column on its grid, coded under many contexts at once.
 *
 * ts_grid.c asks one guess what a number will be and one small context how far
 * off that is. Here there are five guesses, two of them fitted anew every few
 * rows, and a few dozen contexts that vote (cm_num.h). It takes some ten times
 * as long and is for -x alone. Which number comes when, and what is a hole or a
 * correction, stays with ts_grid.c, which calls this once a row. */
#ifndef PP_TS_MIX_H
#define PP_TS_MIX_H

#include "ts_join.h"
#include <stdint.h>
#include <stddef.h>

typedef struct tsm tsm_t;

/* bits: the column is made of bare doubles, which are also looked at as numbers. */
tsm_t *tsm_new(size_t n, int bits);
void tsm_free(tsm_t *m);

/* Encoder. First tsm_plan(), then all rows once to see how good the guesses are,
 * then tsm_settle(), which finds one or two ways to go on. For each of them:
 * tsm_begin(), all rows again, tsm_end(). from may be NULL. */
int    tsm_plan(tsm_t *m, const double *s, const int64_t *nn, const uint8_t *hole, tsj_from_t *from);
int    tsm_settle(tsm_t *m, const int64_t *nn, const uint8_t *hole, int ruled);
int    tsm_begin(tsm_t *m, int way, uint8_t *out, size_t cap);
size_t tsm_end(tsm_t *m);                       /* the size, which may be 0; see tsm_bad() */

/* What the decoder has to know before the first row. */
#define TSM_HDR 128
size_t tsm_put(const tsm_t *m, uint8_t *out);
int    tsm_get(tsm_t *m, const uint8_t *in, size_t inlen, size_t *at, tsj_from_t *from);
/* The columns to the left are needed up to this row: 0, or -1 if they never come. */
int    tsm_more(tsm_t *m, size_t upto);
int    tsm_open(tsm_t *m, const uint8_t *in, size_t inlen);

/* One row: codes x, or decodes and returns it. known is what the other columns
 * say, usual the guess of the block, lean how lively those columns are. Then its
 * value as a double, once that is known. */
int64_t tsm_row(tsm_t *m, int64_t known, int64_t usual, int lean, int64_t x);
void    tsm_next(tsm_t *m, int64_t x, double v);
void    tsm_hole(tsm_t *m);
int     tsm_bad(const tsm_t *m);

#endif /* PP_TS_MIX_H */
