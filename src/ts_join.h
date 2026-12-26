/* ts_join.h — a column guessed from the columns to its left.
 *
 * Power is voltage times current, wind speed is the length of a vector, three
 * axes of one accelerometer shake together. What the encoder finds of that it
 * writes down as a few whole-number weights; the decoder has only to multiply
 * and add. */
#ifndef PP_TS_JOIN_H
#define PP_TS_JOIN_H

#include <stdint.h>
#include <stddef.h>

/* Number i of a column is v[i * step]. */
typedef struct { const double *v; size_t step; } tsj_col_t;

/* Where the columns to the left are found. get(from, 1) is the nearest; it may
 * have to wait for it, and gives v = NULL if there is none to be had.
 *
 * A decoder that runs beside those of the other columns also has the other two,
 * which are NULL elsewhere. The first `rows` numbers that get() leads to can be
 * read after wait(from, back, rows), or never if that is not 0; and who waits for
 * this column wants to be told, every TSJ_PACE numbers, how many there are. */
#define TSJ_PACE 4096
typedef struct tsj_seen tsj_seen_t;
typedef struct tsj_from {
    int left;
    tsj_col_t (*get)(struct tsj_from *from, int back);
    int  (*wait)(struct tsj_from *from, int back, size_t rows);
    void (*tell)(struct tsj_from *from, size_t rows);
    const tsj_seen_t *(*seen)(struct tsj_from *from, int back, size_t n);
} tsj_from_t;

/* What an encoder wants to know of a column to the left does not depend on who
 * asks. A table may keep it, for as long as there are columns less than TSJ_NEAR
 * away to come; seen() is NULL, or gives NULL, where it does not. */
#define TSJ_NEAR 64
tsj_seen_t *tsj_look(tsj_col_t c, size_t n);
void tsj_forget(tsj_seen_t *s);

/* What is known of each number before it is read. */
#define TSJ_LAGS 16
enum { TSJ_USUAL, TSJ_SUM, TSJ_SAME };
typedef struct {
    int kind;                       /* the block's usual guess, a sum, or known[] itself */
    int bits;                       /* the column is made of bare doubles */
    int shift, nlag, lag[TSJ_LAGS];
    int64_t level, w[TSJ_LAGS];     /* weights of its own last number and differences */
    double fix, unfix;              /* bits: from doubles to whole numbers and back */
    int64_t *known;                 /* from the other columns, a number a row */
    int16_t *lean;                  /* how much livelier than usual they are just now, or NULL */
    int32_t *live; int nlive;       /* encoder: the same before it is weighed */
    struct tsj_work *work;          /* how to go on with known[] and lean[] */
} tsj_rule_t;
void tsj_free(tsj_rule_t *r);

#define TSJ_HDR 1024
typedef struct { uint8_t b[TSJ_HDR]; size_t len; } tsj_head_t;

/* Reads what tsj_find wrote, at *at, and works out known[] and lean[] for n
 * rows. Encoder and decoder both get their rule from here. 0, or -1. If there may
 * be a wait for some of it, tsj_more has to be called for the first `upto` rows
 * before they are used. */
int tsj_load(tsj_rule_t *r, const uint8_t *in, size_t inlen, size_t *at, int bits, tsj_from_t *from, size_t n);
int tsj_more(tsj_rule_t *r, size_t upto);

/* Encoder: adds to a rule the "lean on these" at the start of a head, or weighs
 * it anew; 0 takes it away. */
int tsj_add_lean(tsj_rule_t *r, const tsj_head_t *h, tsj_from_t *from, size_t n);
void tsj_weigh_lean(tsj_rule_t *r, int by, size_t n);

/* Encoder: candidates, each the start of a payload. `own` is the column as the
 * sum sees it, `usual` what the usual guess misses by. */
#define TSJ_NPAIR 3
typedef struct { double miss; int op, a, b; } tsj_pair_t;
typedef struct {
    const double *s; const int64_t *own, *usual; const uint8_t *hole;
    size_t n;
    int bits, scale;                /* bits: own is s times 2^scale, rounded */
    int npair;                      /* pairs of columns that fit, once looked for; -1 before */
    tsj_pair_t pair[TSJ_NPAIR];
    tsj_seen_t *mine[TSJ_NEAR + 1]; /* what nobody else keeps */
} tsj_job_t;
void tsj_done(tsj_job_t *j);
int tsj_find_sum(tsj_job_t *j, tsj_from_t *from, tsj_head_t *h);
int tsj_find_same(tsj_job_t *j, tsj_from_t *from, tsj_head_t *h);
/* Puts "lean on these" before a head, which may be empty; `miss` is what is left
 * to be coded. The strength is the byte at 1. */
int tsj_find_lean(tsj_job_t *j, const int64_t *miss, tsj_from_t *from, const tsj_head_t *was, tsj_head_t *h);

/* Whole numbers for a column of bare doubles: v times `by`, or what was there. */
static inline int64_t tsj_fixed(double v, double by, double most, int64_t held) {
    v *= by;
    return v > -most && v < most ? (int64_t)v : held;
}
#define TSJ_WIDE 4.0e18

#endif /* PP_TS_JOIN_H */
