/* codec_dfl.h — codes how a deflate stream was made, given what is in it.
 *
 * The decoder already has the data. It repeats what zlib would have done with
 * it, and only where the real encoder did something else is there anything to
 * say. A stream zlib wrote costs a few bytes in all; another encoder's costs
 * more, though far less than its matches did in the first place. */
#ifndef PP_CODEC_DFL_H
#define PP_CODEC_DFL_H

#include "cm.h"
#include "deflate.h"

typedef struct dflc_model dflc_model_t;

dflc_model_t *dflc_new(void);          /* serves any number of streams in turn */
void dflc_free(dflc_model_t *m);
/* Data that may still go through the slow search for the cheapest path. */
void dflc_limit(dflc_model_t *m, size_t most);

/* `wbits`: window size of the stream, from its zlib header, or 15. 0 on success. */
int dflc_encode(dflc_model_t *m, cm_ac_t *ac, const dfl_t *d, int wbits);

/* Rebuilds a stream of exactly `n` bytes from its data. 0 on success. */
int dflc_decode(dflc_model_t *m, cm_ac_t *ac, const uint8_t *plain, size_t nplain, int wbits,
                uint8_t *out, size_t n);

#endif /* PP_CODEC_DFL_H */
