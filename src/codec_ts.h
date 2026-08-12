/* codec_ts.h — Phase 1: time-series float64 codec (Gorilla-style XOR).
 * Each block is self-contained (no inter-block context) — the "middle-out"
 * property: compression AND decompression can start at any block boundary. */
#ifndef PP_CODEC_TS_H
#define PP_CODEC_TS_H

#include <stdint.h>
#include <stddef.h>

/* Worst case: INT+huffman all-escape = 15-bit code + 69-bit varint = 84 bits
 * per sample, plus 128-byte table + headers. 11 B/sample covers it. */
static inline size_t ts_max_comp_size(size_t nsamples) {
    return 192 + nsamples * 11;
}

/* Encode n float64 samples. Returns compressed byte count, or 0 on overflow. */
size_t ts_encode_f64(const double *samples, size_t n, uint8_t *out, size_t cap);

/* Decode exactly n samples. Returns 0 on success, -1 on malformed input. */
int ts_decode_f64(const uint8_t *in, size_t inlen, double *out, size_t n);

#endif /* PP_CODEC_TS_H */
