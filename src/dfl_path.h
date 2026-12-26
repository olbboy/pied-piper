/* dfl_path.h — what an encoder that looks for the cheapest way through a block
 * would do: 7-Zip, Zopfli, libdeflate at its high levels.
 *
 * They weigh every match against the codes they expect to use. The codes of the
 * finished block are in the stream, so once those are known the same search can
 * be run again, and nearly every token lies on a cheapest path. Which of several
 * equally cheap ones is a matter of the order in which the search goes. */
#ifndef PP_DFL_PATH_H
#define PP_DFL_PATH_H

#include "deflate.h"

/* How ties are broken: searching from the front, the first or the last to reach
 * a place in as few bits keeps it; searching from the back, the shortest step.
 * DPT_FINE is DPT_FIRST with costs in fractions of a bit, from how often each
 * symbol is used, as Zopfli has them. The last three are DPT_FIRST too, but take
 * a match longer than 32, 64 or 128 at once, as 7-Zip does by level. */
enum { DPT_FIRST, DPT_LAST, DPT_SHORT, DPT_FINE, DPT_TAKE32, DPT_TAKE64, DPT_TAKE128, DPT_RULES };

#define DPT_MAX_BLOCK ((size_t)4 << 20)     /* bytes in a block, to bound memory */
#define DPT_FAR       (1 << 28)             /* cost of what the codes cannot say */

typedef struct dpt dpt_t;

/* One thing to do at a place: the bits it takes above the cheapest, rounded up,
 * and the token as in deflate.h. */
typedef struct { int32_t regret; uint32_t tok; } dpt_opt_t;
#define DPT_OPTS 257

dpt_t *dpt_new(void);
void   dpt_free(dpt_t *d);
void   dpt_begin(dpt_t *d, const uint8_t *p, size_t n, uint32_t wsize);
/* Finds the matches of the next `len` bytes. -1 if too many or out of memory. */
int    dpt_block(dpt_t *d, size_t len);
/* Solves that block for these code lengths; symbols of length 0 cost `unused` bits. */
void   dpt_solve(dpt_t *d, const uint8_t *lit, int nlit, const uint8_t *dist, int ndist, int unused, int rule);
/* How often each symbol occurs on the path found. */
void   dpt_count(const dpt_t *d, uint32_t *fl, uint32_t *fd);
/* The token expected `at` bytes into the block. */
uint32_t dpt_guess(const dpt_t *d, size_t at);
/* All that could be done there, cheapest first. Returns how many. */
int    dpt_options(const dpt_t *d, size_t at, dpt_opt_t o[DPT_OPTS]);

#endif /* PP_DFL_PATH_H */
