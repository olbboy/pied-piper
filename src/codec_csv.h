/* codec_csv.h — tables written as text, one column at a time.
 *
 * Sensor logs mostly come as CSV. Turning them into numbers loses how they were
 * written ("0.50", "1e-3", an empty cell) and, measured on real logs, does not
 * even make them smaller. So the text stays text: every cell is coded as it
 * stands, but column by column, next to the cells above it and to the column
 * that moves with it most, and with a guess at the number or the time that
 * comes next. Whatever is odd about a file stays in it byte for byte. */
#ifndef PP_CODEC_CSV_H
#define PP_CODEC_CSV_H

#include <stdint.h>
#include <stddef.h>

/* 0: not a table. 1: a table, mostly of words. 2: mostly numbers and times. */
int csv_probe(const uint8_t *in, size_t n);

/* Returns the compressed size, or 0 if this is no table or does not fit. */
size_t csv_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

/* Decodes exactly n bytes. 0 on success, -1 on malformed input. */
int csv_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n);

#endif /* PP_CODEC_CSV_H */
