/* codec_cm.h — the slow, small end of the scale for data with no known type.
 *
 * Predicts every bit from about twenty contexts at once and lets a learned
 * vote decide which of them to believe (see cm.h). There is no match/literal
 * split and no choice of context to get wrong; the price is that decoding does
 * the same work as encoding. */
#ifndef PP_CODEC_CM_H
#define PP_CODEC_CM_H

#include <stdint.h>
#include <stddef.h>

/* Returns the compressed size, or 0 if it does not fit in cap. */
size_t cmc_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

/* Decodes exactly n bytes. 0 on success, -1 on malformed input. */
int cmc_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n);

#endif /* PP_CODEC_CM_H */
