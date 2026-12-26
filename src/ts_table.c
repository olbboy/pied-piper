/* ts_table.c — see ts_table.h.
 *
 * Payload: the number of columns, the size of each, and then the
 * columns, each what the coder of single columns makes of it, or a byte that says
 * otherwise and what ts_grid.c makes of it given the columns to the left. */
#include "ts_table.h"
#include "codec_ts.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* Columns are gathered and put back up to eight at a time: that many doubles
 * share a cache line, so a wide table is not walked end to end for each of them.
 * Fewer where the threads would otherwise run out of groups; the payload is the
 * same either way. */
#define GROUP 8
static int group_size(int cols, int threads) {
    int k = threads < 2 ? GROUP : cols / (2 * threads);
    return k < 1 ? 1 : k > GROUP ? GROUP : k;
}
#define MAXT 64

static inline size_t rows_of(size_t n, int cols, int c) { return (n + (size_t)(cols - 1 - c)) / (size_t)cols; }

static size_t put_num(uint8_t *p, uint64_t v) {
    size_t i = 0;
    while (v > 127) { p[i++] = (uint8_t)(v | 128); v >>= 7; }
    p[i++] = (uint8_t)v;
    return i;
}
static int get_num(const uint8_t *in, size_t len, size_t *at, uint64_t *v) {
    *v = 0;
    for (int s = 0; s < 35; s += 7) {
        if (*at >= len) return -1;
        uint8_t b = in[(*at)++];
        *v |= (uint64_t)(b & 127) << s;
        if (b < 128) return 0;
    }
    return -1;
}

/* ---------------- a job for several threads ---------------- */

typedef struct {
    const double *s; double *d;     /* the table: one of them */
    size_t n;
    int cols, width, ngroups, next, bad;
    const tst_coder_t *by;
    pthread_mutex_t lock;
    pthread_cond_t more;            /* decode: rows are done, or all is lost */
    size_t *done;                   /* decode: rows of each column that are in the table */
    int abreast;                    /* decode: columns are worked on side by side, a few rows apart */
    uint8_t **part;                 /* encode: what each group came to */
    const uint8_t **at;             /* decode: where each column is */
    size_t *len;                    /* of each column */
    tsj_seen_t **seen;              /* encode: what is known of each column, */
    uint8_t *over;                  /* the groups that are done, */
    int low, kept;                  /* the first that is not, and the first column still kept */
} job_t;

static int take(job_t *j) {
    pthread_mutex_lock(&j->lock);
    int g = j->bad || j->next >= j->ngroups ? -1 : j->next++;
    pthread_mutex_unlock(&j->lock);
    return g;
}
static void spoil(job_t *j) {
    pthread_mutex_lock(&j->lock);
    j->bad = 1;
    pthread_cond_broadcast(&j->more);
    pthread_mutex_unlock(&j->lock);
}

/* The columns to the left of one: those of its own group are in `col`, the
 * others in the table, once they have been put there. Groups are taken in order,
 * so whoever is waited for is at work. */
typedef struct { tsj_from_t from; job_t *j; const double *col; size_t rows, told; int first; } left_t;

static int wait_for(job_t *j, int c, size_t rows) {
    pthread_mutex_lock(&j->lock);
    while (!j->bad && j->done[c] < rows) pthread_cond_wait(&j->more, &j->lock);
    int bad = j->bad;
    pthread_mutex_unlock(&j->lock);
    return bad ? -1 : 0;
}
static void done_with(job_t *j, int c, size_t rows) {
    pthread_mutex_lock(&j->lock);
    j->done[c] = rows;
    pthread_cond_broadcast(&j->more);
    pthread_mutex_unlock(&j->lock);
}

/* Side by side: numbers go into the table as they come. */
static int left_wait(tsj_from_t *from, int back, size_t rows) {
    left_t *f = (left_t *)from;
    int c = f->from.left - back;
    size_t all = rows_of(f->j->n, f->j->cols, c);
    return wait_for(f->j, c, rows < all ? rows : all);
}
static void left_tell(tsj_from_t *from, size_t rows) {
    left_t *f = (left_t *)from;
    job_t *j = f->j;
    int c = f->from.left;
    if (rows <= f->told) return;
    for (size_t r = f->told; r < rows; r++) j->d[r * (size_t)j->cols + (size_t)c] = f->col[r];
    f->told = rows;
    done_with(j, c, rows);
}

static tsj_col_t left_of(tsj_from_t *from, int back) {
    left_t *f = (left_t *)from;
    job_t *j = f->j;
    int c = f->from.left - back;
    tsj_col_t r = {NULL, 1};
    if (!j->abreast && c >= f->first) { r.v = f->col + (size_t)(c - f->first) * f->rows; return r; }
    if (j->done && !j->abreast && wait_for(j, c, rows_of(j->n, j->cols, c))) return r;
    r.v = (j->done ? j->d : j->s) + c;
    r.step = (size_t)j->cols;
    return r;
}

/* Encoder: a column is looked at once, whoever is the first to ask for it. */
static const tsj_seen_t *seen_of(tsj_from_t *from, int back, size_t n) {
    left_t *f = (left_t *)from;
    job_t *j = f->j;
    int c = f->from.left - back;
    if (rows_of(j->n, j->cols, c) != n) return NULL;
    pthread_mutex_lock(&j->lock);
    tsj_seen_t *s = j->seen[c], *mine = NULL;
    pthread_mutex_unlock(&j->lock);
    if (s || !(mine = tsj_look(left_of(from, back), n))) return s;
    pthread_mutex_lock(&j->lock);
    if ((s = j->seen[c]) == NULL) { s = j->seen[c] = mine; mine = NULL; }
    pthread_mutex_unlock(&j->lock);
    tsj_forget(mine);
    return s;
}
/* A group is done. Groups are taken in order, so once all up to one are, nobody
 * asks for columns that are far enough to the left of the next. */
static void forget_up_to(job_t *j, int group) {
    pthread_mutex_lock(&j->lock);
    j->over[group] = 1;
    while (j->low < j->ngroups && j->over[j->low]) j->low++;
    for (; j->kept < j->cols && j->kept < j->low * j->width - TSJ_NEAR; j->kept++) {
        tsj_forget(j->seen[j->kept]);
        j->seen[j->kept] = NULL;
    }
    pthread_mutex_unlock(&j->lock);
}

/* The smaller of a column by itself and with the help of others. `other` has
 * room for one more. -x is `careful`: it tries everything. */
static size_t encode_column(const tst_coder_t *by, int careful, const double *s, size_t n, tsj_from_t *from,
                            uint8_t *other, uint8_t *out, size_t room) {
    tsg_column_t *c = tsg_take(s, n);
    size_t len = 0, with = 0;
    int sure = 0, use = from && c;
    /* If others help a good deal, there is no need to see what it is like without. */
    if (use && !careful && tsg_bits(c) * (double)n > 1024) {
        with = tsg_write_joined(c, from, other, room - 1, &sure);
        use = 0;
        if (with && sure) {
            out[0] = by->joined;
            memcpy(out + 1, other, with);
            len = with + 1;
            with = 0;
        }
    }
    len = by->encode(s, n, c, len, out, room);
    if (use && len > 32) with = tsg_write_joined(c, from, other, room - 1, careful ? NULL : &sure);
    if (with && with + 1 < len) {
        out[0] = by->joined;
        memcpy(out + 1, other, with);
        len = with + 1;
    }
    if (use && by->mixed && len > 32) {
        with = tsg_write_mixed(c, from, other, room - 1);
        if (with && with + 1 < len) {
            out[0] = by->mixed;
            memcpy(out + 1, other, with);
            len = with + 1;
        }
    }
    tsg_drop(c);
    if (from && by->parts && len > 32) {
        with = tst_encode_parts(s, n, from, other, room);
        if (with && with + 1 < len) {
            out[0] = by->parts;
            memcpy(out + 1, other, with);
            len = with + 1;
        }
    }
    return len;
}

static int decode_column(const tst_coder_t *by, const uint8_t *in, size_t len, double *out, size_t n, tsj_from_t *from) {
    if (!len || in[0] == by->table) return -1;          /* no table within a table */
    if (in[0] == by->joined) return from ? tsg_decode_joined(in + 1, len - 1, out, n, from) : -1;
    if (by->mixed && in[0] == by->mixed) return tsg_decode_mixed(in + 1, len - 1, out, n, from);
    if (by->parts && in[0] == by->parts) return tst_decode_parts(in + 1, len - 1, out, n, from);
    return by->decode(in, len, out, n, from);
}

/* The columns to the left, from some row on. */
typedef struct { tsj_from_t from, *of; size_t skip; } later_t;
static tsj_col_t left_later(tsj_from_t *from, int back) {
    later_t *f = (later_t *)from;
    tsj_col_t r = f->of->get(f->of, back);
    if (r.v) r.v += f->skip * r.step;
    return r;
}
static int later_wait(tsj_from_t *from, int back, size_t rows) {
    later_t *f = (later_t *)from;
    return f->of->wait(f->of, back, f->skip + rows);
}
static void later_tell(tsj_from_t *from, size_t rows) {
    later_t *f = (later_t *)from;
    f->of->tell(f->of, f->skip + rows);
}

/* The size of each part, and the part. */
size_t tst_encode_parts(const double *s, size_t n, tsj_from_t *from, uint8_t *out, size_t cap) {
    if (n <= TST_PART) return 0;
    size_t room = tst_plain.room(TST_PART), at = 0;
    uint8_t *a = malloc(room), *b = malloc(room);
    for (size_t i = 0; a && b && i < n; i += TST_PART) {
        later_t f = {{from ? from->left : 0, left_later, NULL, NULL, NULL}, from, i};
        size_t len = encode_column(&tst_plain, 1, s + i, n - i < TST_PART ? n - i : TST_PART, from ? &f.from : NULL, b, a, room);
        if (!len || cap < 5 || at > cap - 5 || len > cap - 5 - at) { at = 0; break; }
        at += put_num(out + at, len);
        memcpy(out + at, a, len);
        at += len;
    }
    free(a); free(b);
    return at;
}

int tst_decode_parts(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from) {
    size_t at = 0;
    for (size_t i = 0; i < n; i += TST_PART) {
        uint64_t len;
        later_t f = {{from ? from->left : 0, left_later, from && from->wait ? later_wait : NULL, from && from->tell ? later_tell : NULL, NULL}, from, i};
        if (get_num(in, inlen, &at, &len) || len > inlen - at) return -1;
        if (decode_column(&tst_plain, in + at, (size_t)len, out + i, n - i < TST_PART ? n - i : TST_PART, from ? &f.from : NULL)) return -1;
        at += (size_t)len;
        if (f.from.tell) f.from.tell(&f.from, n - i < TST_PART ? n - i : TST_PART);
    }
    return at == inlen ? 0 : -1;
}

static void *encode_groups(void *arg) {
    job_t *j = arg;
    size_t rows = rows_of(j->n, j->cols, 0), room = j->by->room(rows);
    double *col = malloc((size_t)j->width * rows * sizeof *col);
    uint8_t *buf = malloc((size_t)j->width * room);
    uint8_t *other = malloc(room);
    if (!col || !buf || !other) spoil(j);
    for (int g; (g = take(j)) >= 0; ) {
        int first = g * j->width, k = j->cols - first < j->width ? j->cols - first : j->width;
        for (size_t r = 0; r < rows; r++) {
            const double *row = j->s + r * (size_t)j->cols + first;
            size_t left = j->n - r * (size_t)j->cols;
            for (int c = 0; c < k && (size_t)(first + c) < left; c++) col[(size_t)c * rows + r] = row[c];
        }
        size_t used = 0;
        for (int c = 0; c < k; c++) {
            left_t f = {{first + c, left_of, NULL, NULL, seen_of}, j, col, rows, 0, first};
            size_t len = encode_column(j->by, j->by->parts != 0, col + (size_t)c * rows, rows_of(j->n, j->cols, first + c), &f.from, other, buf + used, room);
            if (!len) { spoil(j); break; }
            j->len[first + c] = len;
            used += len;
        }
        if (!(j->part[g] = malloc(used + 1))) { spoil(j); break; }
        memcpy(j->part[g], buf, used);
        forget_up_to(j, g);
    }
    free(col); free(buf); free(other);
    return NULL;
}

static void *decode_groups(void *arg) {
    job_t *j = arg;
    size_t rows = rows_of(j->n, j->cols, 0);
    double *col = malloc((size_t)j->width * rows * sizeof *col);
    if (!col) spoil(j);
    for (int g; (g = take(j)) >= 0; ) {
        int first = g * j->width, k = j->cols - first < j->width ? j->cols - first : j->width;
        for (int c = 0; c < k; c++) {
            left_t f = {{first + c, left_of, j->abreast ? left_wait : NULL, j->abreast ? left_tell : NULL, NULL}, j, col, rows, 0, first};
            if (decode_column(j->by, j->at[first + c], j->len[first + c], col + (size_t)c * rows,
                              rows_of(j->n, j->cols, first + c), &f.from)) {
                spoil(j); goto done;
            }
            if (j->abreast) left_tell(&f.from, rows_of(j->n, j->cols, first));
        }
        if (j->abreast) continue;
        for (size_t r = 0; r < rows; r++) {
            double *row = j->d + r * (size_t)j->cols + first;
            size_t left = j->n - r * (size_t)j->cols;
            for (int c = 0; c < k && (size_t)(first + c) < left; c++) row[c] = col[(size_t)c * rows + r];
        }
        for (int c = 0; c < k; c++) done_with(j, first + c, rows_of(j->n, j->cols, first + c));
    }
done:
    free(col);
    return NULL;
}

/* 0, or -1 if any part of it failed. */
static int run(job_t *j, void *(*fn)(void *), int threads) {
    pthread_t th[MAXT];
    int n = 0;
    if (threads > j->ngroups) threads = j->ngroups;
    if (threads > MAXT) threads = MAXT;
    pthread_mutex_init(&j->lock, NULL);
    pthread_cond_init(&j->more, NULL);
    while (n < threads - 1 && pthread_create(&th[n], NULL, fn, j) == 0) n++;
    fn(j);
    while (n) pthread_join(th[--n], NULL);
    pthread_cond_destroy(&j->more);
    pthread_mutex_destroy(&j->lock);
    return j->bad ? -1 : 0;
}

/* ---------------- encode and decode ---------------- */

size_t tst_encode(const tst_coder_t *by, const double *s, size_t n, int cols,
                  uint8_t *out, size_t cap, int threads) {
    if (cols < 2 || cols > TST_MAXCOLS || (size_t)cols > n) return 0;
    job_t j;
    memset(&j, 0, sizeof j);
    j.by = by; j.s = s; j.n = n; j.cols = cols; j.width = group_size(cols, threads); j.ngroups = (cols + j.width - 1) / j.width;
    size_t r = 0;
    uint8_t *head = malloc(8 + 5 * (size_t)cols);
    j.len = calloc((size_t)cols, sizeof *j.len);
    j.part = calloc((size_t)j.ngroups, sizeof *j.part);
    j.seen = calloc((size_t)cols, sizeof *j.seen);
    j.over = calloc((size_t)j.ngroups, 1);
    if (head && j.len && j.part && j.seen && j.over && run(&j, encode_groups, threads) == 0) {
        size_t h = 0, all = 0;
        h += put_num(head + h, (uint64_t)cols);
        for (int c = 0; c < cols; c++) { h += put_num(head + h, j.len[c]); all += j.len[c]; }
        if (h + all <= cap) {
            memcpy(out, head, h);
            r = h;
            for (int g = 0; g < j.ngroups; g++) {
                size_t len = 0;
                for (int c = g * j.width; c < cols && c < (g + 1) * j.width; c++) len += j.len[c];
                memcpy(out + r, j.part[g], len);
                r += len;
            }
        }
    }
    if (j.part) for (int g = 0; g < j.ngroups; g++) free(j.part[g]);
    if (j.seen) for (int c = 0; c < cols; c++) tsj_forget(j.seen[c]);
    free(j.seen); free(j.over); free(j.part); free(j.len); free(head);
    return r;
}

int tst_decode(const tst_coder_t *by, const uint8_t *in, size_t inlen, double *out, size_t n, int threads) {
    uint64_t v;
    size_t h = 0;
    if (get_num(in, inlen, &h, &v)) return -1;
    if (v < 2 || v > TST_MAXCOLS || v > n) return -1;
    job_t j;
    memset(&j, 0, sizeof j);
    j.by = by; j.d = out; j.n = n; j.cols = (int)v; j.width = by->parts && threads > 1 ? 1 : group_size(j.cols, threads);
    j.ngroups = (j.cols + j.width - 1) / j.width;
    /* A column mostly needs those next to it, so it is not worth much to have
     * threads that wait for whole ones. Slow columns are taken one by one. */
    j.abreast = threads > 1 && j.width == 1;
    int rc = -1;
    j.len = malloc((size_t)j.cols * sizeof *j.len);
    j.at = malloc((size_t)j.cols * sizeof *j.at);
    j.done = calloc((size_t)j.cols, sizeof *j.done);
    if (!j.len || !j.at || !j.done) goto done;
    size_t all = 0;
    for (int c = 0; c < j.cols; c++) {
        if (get_num(in, inlen, &h, &v) || v > inlen) goto done;
        j.len[c] = (size_t)v;
        all += (size_t)v;                       /* 1024 of at most inlen each */
    }
    if (all != inlen - h) goto done;
    for (int c = 0; c < j.cols; c++) { j.at[c] = in + h; h += j.len[c]; }
    rc = run(&j, decode_groups, threads);
done:
    free(j.len); free(j.at); free(j.done);
    return rc;
}

/* ---------------- how many columns ---------------- */

/* The first look: over all distances up to TST_MAXCOLS, how far apart are two
 * numbers so far apart in the file? Numbers of one column are near each other;
 * distance is counted in bits, on the doubles in order, so that no scale is
 * needed. That names a few candidates, and also favours any multiple or, where
 * columns come in threes, a divisor. So the second look codes a few columns of
 * each candidate and compares sizes. A single column hardly ever gets that far:
 * its neighbours are as near as anything (0.06 bits on a daily cycle, against 7
 * and more in every real table tried). */
#define PROBES 3072                 /* numbers looked at in the first look */
#define NCAND 6
#define STREAMS 12                  /* columns coded in the second */
#define STREAM 2048                 /* and rows of each, if there are that many */
#define APART 0.25                  /* bits by which neighbours must be further apart */

static inline int64_t order_of(double v) {
    int64_t i;
    memcpy(&i, &v, 8);
    return i < 0 ? INT64_MIN - i : i;
}

/* Bits a number, with the data taken as rows of p. The columns looked at are
 * spread over the row, and where each starts is spread over the part. p is a
 * multiple of q, and the columns are those that q alone would have picked. More
 * than `most` is NONE: whether it is enough more does not take all of them. */
#define NONE 1e9
static double try_cols(const tst_part_t *part, int nparts, int p, int q, double most, double *col, uint8_t *buf, size_t room) {
    size_t bytes = 0, got = 0, all = 0;
    for (int i = 0; i < nparts; i++) {
        size_t rows = part[i].n / (size_t)p;
        int k = STREAMS / nparts;
        all += (rows < STREAM ? rows : STREAM) * (size_t)(q > 1 && k > q ? q : k);
    }
    for (int i = 0; i < nparts; i++) {
        size_t rows = part[i].n / (size_t)p;
        size_t take = rows < STREAM ? rows : STREAM;
        int k = STREAMS / nparts;
        if (q > 1 && k > q) k = q;
        for (int j = 0; j < k; j++) {
            int c = (j * q / k + i) % q + q * (j % (p / q));
            const double *s = part[i].s + c + (rows - take) / (size_t)k * (size_t)j * (size_t)p;
            for (size_t r = 0; r < take; r++) col[r] = s[r * (size_t)p];
            bytes += ts_encode_f64(col, take, buf, room);
            got += take;
            if (8.0 * (double)bytes > most * (double)all) return NONE;
        }
    }
    return got ? 8.0 * (double)bytes / (double)got : 64;
}

int tst_columns(const tst_part_t *part, int nparts) {
    size_t least = (size_t)-1;
    for (int i = 0; i < nparts; i++) if (part[i].n < least) least = part[i].n;
    if (nparts < 1 || least < 32) return 1;
    int maxp = least / 8 < TST_MAXCOLS ? (int)(least / 8) : TST_MAXCOLS;

    double *near = calloc((size_t)maxp + 1, sizeof *near);
    int64_t *order = malloc((PROBES + (size_t)maxp) * sizeof *order);
    uint32_t *apart = calloc((size_t)maxp + 1, sizeof *apart);     /* 64 times PROBES at most */
    double *col = malloc(STREAM * sizeof *col);
    size_t room = ts_max_comp_size(STREAM);
    uint8_t *buf = malloc(room);
    int best = 1;
    if (!near || !order || !apart || !col || !buf) goto done;

    for (int i = 0; i < nparts; i++) {
        /* in runs: every column has to be met, whatever their number */
        size_t of = part[i].n - (size_t)maxp, want = PROBES / (size_t)nparts;
        size_t runs = 4, len = want / runs;
        if (len * runs > of) { runs = 1; len = of < want ? of : want; }
        for (size_t r = 0; r < runs; r++) {
            size_t from = (size_t)maxp + (runs > 1 ? (of - len) / (runs - 1) * r : 0);
            for (size_t t = 0; t < len + (size_t)maxp; t++) order[t] = order_of(part[i].s[from - (size_t)maxp + t]);
            for (size_t t = (size_t)maxp; t < len + (size_t)maxp; t++) {
                const uint64_t v = (uint64_t)order[t];
                for (int p = 1; p <= maxp; p++) {
                    uint64_t d = v - (uint64_t)order[t - (size_t)p], sign = 0 - (d >> 63);
                    d = (d ^ sign) - sign;
                    apart[p] += d ? 64 - (uint32_t)__builtin_clzll(d) : 0;
                }
            }
            near[0] += (double)len;
        }
    }
    for (int p = 1; p <= maxp; p++) near[p] = apart[p] / near[0];

    /* the smallest distance within so much of the least, for several so much */
    static const double slack[NCAND] = {0, 0.1, 0.3, 0.8, 2, 4};
    int cand[NCAND], nc = 0;
    double low = 64;
    for (int p = 1; p <= maxp; p++) if (near[p] < low) low = near[p];
    if (near[1] < low + APART) goto done;
    for (int c = 0; c < NCAND; c++) {
        int p = 1;
        while (near[p] > low + slack[c]) p++;
        int seen = p == 1;
        for (int k = 0; k < nc; k++) seen |= cand[k] == p;
        if (!seen) cand[nc++] = p;
    }
    if (!nc) goto done;
    /* No table at all is mostly far worse than the first of them. */
    double b = try_cols(part, nparts, cand[nc - 1], cand[nc - 1], NONE, col, buf, room);
    double bits = try_cols(part, nparts, 1, 1, b / 0.96, col, buf, room) * 0.97;
    int own = 1;                                     /* bits are of columns picked for `best` */
    if (b < bits * 0.995) { bits = b; best = cand[nc - 1]; }
    for (int c = nc - 2; c >= 0; c--) {              /* fewest columns first */
        int again = best > 1 && cand[c] % best == 0;       /* the same table, two rows as one? */
        if (again && !own) bits = try_cols(part, nparts, best, best, NONE, col, buf, room);
        const double most = bits * (again ? 0.98 : 0.995);
        b = try_cols(part, nparts, cand[c], again ? best : cand[c], most, col, buf, room);
        if (b < most) { bits = b; best = cand[c]; own = !again; }
        else if (again) own = 1;
    }
done:
    free(near); free(order); free(apart); free(col); free(buf);
    return best;
}
