/* codec_mp3.h — lossless recompression of MP3.
 *
 * An MP3 file looks like noise to a general compressor because its last stage
 * is already an entropy coder. That coder is 1991 Huffman with a table picked
 * per region, and the coefficients under it are nowhere near independent. This
 * codec undoes the Huffman stage, predicts each coefficient from its
 * neighbours in frequency, in time and in the other channel, and rebuilds the
 * original bytes exactly, tags and padding included.
 *
 * A block holds everything it needs, as every block in this program does. */
#ifndef PP_CODEC_MP3_H
#define PP_CODEC_MP3_H

#include <stdint.h>
#include <stddef.h>

void mp3c_init(void);     /* idempotent; call before worker threads */

/* Returns the compressed size, or 0 if the block holds no usable MP3 frames or
 * does not get smaller; the caller then falls back to another codec. */
size_t mp3c_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

/* Decodes exactly n bytes. 0 on success, -1 on malformed input. */
int mp3c_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n);

/* Length of a run of valid frames at the start of a buffer (after any ID3v2
 * tag). Used to recognise MP3 input. */
int mp3c_probe(const uint8_t *in, size_t n);

#endif /* PP_CODEC_MP3_H */
