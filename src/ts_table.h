/* ts_table.h — rows of several columns, one after the other, coded a column at
 * a time.
 *
 * A temperature says little about the voltage stored next to it. Taken apart,
 * each column gets its own grid, its own prediction and its own model, and comes
 * out as small as it would from a file of its own; smaller where the columns
 * before it do say something (ts_join.h). */
#ifndef PP_TS_TABLE_H
#define PP_TS_TABLE_H

#include "ts_grid.h"
#include <stdint.h>
#include <stddef.h>

#define TST_MAXCOLS 1024

/* How many columns the numbers seem to have, going by up to three stretches of
 * the file; 1 if they are better left alone. */
typedef struct { const double *s; size_t n; } tst_part_t;
int tst_columns(const tst_part_t *part, int nparts);

/* What codes one column: c is what tsg_take() says of it, and `out` may hold it
 * already, in len bytes, to be replaced if there is something smaller. `table` is
 * the first byte its payloads have when they are tables themselves, which a
 * column may not be, and `joined` one they never have: it marks a column coded
 * with the help of others. So are `parts`, for one that tst_encode_parts() made,
 * and `mixed`, for tsg_write_mixed(); 0 if that is not to be tried. */
typedef struct {
    size_t (*room)(size_t n);
    size_t (*encode)(const double *s, size_t n, tsg_column_t *c, size_t len, uint8_t *out, size_t cap);
    int    (*decode)(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from);     /* from: only to tell */
    uint8_t table, joined, parts, mixed;
} tst_coder_t;

/* A whole number of rows, except that the last block of a file may end inside
 * one. Returns the size, or 0 if it does not fit. */
size_t tst_encode(const tst_coder_t *by, const double *s, size_t n, int cols,
                  uint8_t *out, size_t cap, int threads);

/* 0 on success, -1 on malformed input. */
int tst_decode(const tst_coder_t *by, const uint8_t *in, size_t inlen, double *out, size_t n, int threads);

/* A long column in stretches of TST_PART numbers, each as a table coded without
 * -x would have it. The blocks of -x are longer than that, which suits its model
 * but not weights that stay what they are for a whole block. `from` may be NULL.
 * Returns the size, or 0 if the column is no longer than a stretch. */
#define TST_PART 65536
size_t tst_encode_parts(const double *s, size_t n, tsj_from_t *from, uint8_t *out, size_t cap);
int    tst_decode_parts(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from);

extern const tst_coder_t tst_plain;             /* in codec_ts.c */

#endif /* PP_TS_TABLE_H */
