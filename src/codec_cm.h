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
/* The same, but calls `tell` now and then with how many bytes are done. */
int cmc_decode_told(const uint8_t *in, size_t inlen, uint8_t *out, size_t n, void (*tell)(void *arg, size_t done), void *arg);

/* The same for data made of parts with rows of different lengths, such as the
 * contents of an archive, starting from what `dict` teaches. `unit` is the
 * distance to the byte on the left, which is a pixel in an image. Returns 0 if
 * the result does not fit; an empty input takes no bytes and must not be passed. */
int cmc_stride(const uint8_t *in, size_t n);       /* a likely row length */
#define CMC_MAX_STRIDE (1 << 20)
typedef struct { size_t len; int stride, unit; } cmc_seg_t;
/* `how`, part of the format. XML: stretches of stride 4 are read as such, unless
 * their unit says that they are DATA of some other kind. JUMP: long repeats are
 * followed to their end at once, and at most `most` bytes are coded one by one,
 * which is what takes the time. */
#define CMC_XML  1
#define CMC_JUMP 2
#define CMC_DATA 2
size_t cmc_encode_segs(int how, size_t most, const uint8_t *dict, size_t nd, const uint8_t *in, size_t n,
                       const cmc_seg_t *seg, size_t nseg, uint8_t *out, size_t cap);
int cmc_decode_segs(int how, size_t most, const uint8_t *dict, size_t nd, const uint8_t *in, size_t inlen,
                    const cmc_seg_t *seg, size_t nseg, uint8_t *out, size_t n);

#endif /* PP_CODEC_CM_H */
