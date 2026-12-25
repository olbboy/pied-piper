/* codec_pack.h — looks inside data that is already compressed.
 *
 * A zip, a docx, a PNG or a JPEG looks like noise from outside. This finds the
 * JPEG images and deflate streams in a block, wherever they are, undoes their
 * last stage, and codes what comes out: coefficients with codec_jpg, the
 * choices of the deflate encoder with codec_dfl, and everything else, the
 * bytes in between included, with codec_cm as one text. What comes out of a
 * deflate stream is searched again, so a photo in a docx is found too. */
#ifndef PP_CODEC_PACK_H
#define PP_CODEC_PACK_H

#include <stdint.h>
#include <stddef.h>

/* Returns the compressed size, or 0 if there was nothing to find (unless
 * `anyway` is set) or the result does not fit in cap. */
size_t pack_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap, int anyway);

/* Decodes exactly n bytes. 0 on success, -1 on malformed input. */
int pack_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n);

enum { PACK_NONE, PACK_JPG, PACK_ZIP };
/* Does the file start like something this codec is for? */
int pack_probe(const uint8_t *in, size_t n);

#endif /* PP_CODEC_PACK_H */
