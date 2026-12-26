/* block_max.c — see block_max.h. */
#include "block_max.h"
#include "cm.h"
#include "codec_cm.h"
#include "codec_csv.h"
#include "codec_mp3.h"
#include "codec_pack.h"
#include "codec_ts.h"
#include "ts_table.h"
#include "codec_tsx.h"
#include "codec_vidx.h"
#include <stdlib.h>
#include <string.h>

/* On disk: never renumber. */
enum { M_RAW, M_TS, M_CM, M_TSX, M_VID, M_VIDX, M_MP3, M_PACK, M_CSV, M_TABLE,
       M_JOINED /* a column in a table, see ts_table.h */, M_PARTS, M_MIXED };

void bm_init(void) { cm_init(); mp3c_init(); }

typedef struct { uint8_t *best, *spare; size_t len; } race_t;

static void offer(race_t *r, int method, size_t len) {
    if (len == 0 || len + 1 >= r->len) return;
    r->spare[0] = (uint8_t)method;
    uint8_t *t = r->best; r->best = r->spare; r->spare = t;
    r->len = len + 1;
}

/* One column of a table goes through here again, by itself: 0 columns. */
static size_t col_room(size_t n) { return bm_max_size(n * 8); }
static size_t col_encode(const double *s, size_t n, tsg_column_t *c, size_t len, uint8_t *out, size_t cap) {
    (void)c; (void)len;
    return bm_encode(CODEC_TS, (const uint8_t *)s, n * 8, NULL, NULL, 0, out, cap, 1);
}
static void tell_bytes(void *arg, size_t done) { tsj_from_t *from = arg; from->tell(from, done / 8); }
static void tell_numbers(void *arg, size_t done) { tsj_from_t *from = arg; from->tell(from, done); }
static int col_decode(const uint8_t *in, size_t inlen, double *out, size_t n, tsj_from_t *from) {
    /* the slow ones, if someone may be waiting for them */
    if (from && from->tell && inlen && in[0] == M_CM) return cmc_decode_told(in + 1, inlen - 1, (uint8_t *)out, n * 8, tell_bytes, from);
    if (from && from->tell && inlen && in[0] == M_TSX) return tsx_decode_told(in + 1, inlen - 1, out, n, tell_numbers, from);
    return bm_decode(CODEC_TS, in, inlen, (uint8_t *)out, n * 8, NULL, 1);
}
/* One that is all there is. */
static size_t mix_encode(const double *s, size_t n, uint8_t *out, size_t cap) {
    tsg_column_t *c = tsg_take(s, n);
    size_t r = c ? tsg_write_mixed(c, NULL, out, cap) : 0;
    tsg_drop(c);
    return r;
}
static const tst_coder_t one_column = {col_room, col_encode, col_decode, M_TABLE, M_JOINED, M_PARTS, M_MIXED};

size_t bm_encode(int codec, const uint8_t *in, size_t n, const vid_geom_t *g,
                 vid_scratch_t *vs, int cols, uint8_t *out, size_t cap, int threads) {
    if (cap < n + 1) return 0;
    /* A codec's own fallback may need a few bytes more than the block. */
    size_t room = n + 64;
    uint8_t *a = malloc(room + 1), *b = malloc(room + 1);
    if (!a || !b) { free(a); free(b); return 0; }
    race_t r = {a, b, n + 1};
    int stored = 1;                           /* until something beats it */
#define TRY(method, call) do { size_t was = r.len; uint8_t *to = r.spare + 1; \
        offer(&r, method, (call)); if (r.len < was) stored = 0; } while (0)
    switch (codec) {
    case CODEC_TS:
        if (cols > 1) TRY(M_TABLE, tst_encode(&one_column, (const double *)(const void *)in, n / 8, cols, to, room, threads));
        if (cols > 1 && !stored) break;
        TRY(M_TS, ts_encode_f64((const double *)(const void *)in, n / 8, to, room));
        TRY(M_TS, ts_encode_v1((const double *)(const void *)in, n / 8, to, room));
        TRY(M_TSX, tsx_encode_f64((const double *)(const void *)in, n / 8, to, room));
        if (cols) TRY(M_PARTS, tst_encode_parts((const double *)(const void *)in, n / 8, NULL, to, room));
        if (cols) TRY(M_MIXED, mix_encode((const double *)(const void *)in, n / 8, to, room));
        /* not decimal underneath: bytes with a period of eight, then */
        if (stored || r.best[0] != M_TSX) TRY(M_CM, cmc_encode(in, n, to, room));
        break;
    case CODEC_VID:
        TRY(M_VID, vid_encode(vs, in, n, g, to, room));
        TRY(M_VIDX, vidx_encode(in, n, g, to, room));
        break;
    case CODEC_MP3:
        TRY(M_MP3, mp3c_encode(in, n, to, room));
        if (stored) TRY(M_CM, cmc_encode(in, n, to, room));
        break;
    case CODEC_JPG: case CODEC_ZIP:
        TRY(M_PACK, pack_encode(in, n, to, room, 1));
        break;
    default:
        /* whatever lies around the finds goes through the same model */
        TRY(M_PACK, pack_encode(in, n, to, room, 0));
        if (stored) {
            int table = csv_probe(in, n);
            if (table) TRY(M_CSV, csv_encode(in, n, to, room));
            if (stored || table < 2) TRY(M_CM, cmc_encode(in, n, to, room));
        }
    }
#undef TRY
    if (stored) { out[0] = M_RAW; memcpy(out + 1, in, n); }
    else memcpy(out, r.best, r.len);
    free(a); free(b);
    return r.len;
}

int bm_decode(int codec, const uint8_t *in, size_t inlen, uint8_t *out, size_t n,
              const vid_geom_t *g, int threads) {
    if (inlen < 1) return n == 0 ? 0 : -1;
    int method = in[0];
    in++; inlen--;
    if (codec == CODEC_TS && n % 8) return -1;
    switch (method) {
    case M_RAW:
        if (inlen != n) return -1;
        memcpy(out, in, n);
        return 0;
    case M_CM:   return cmc_decode(in, inlen, out, n);
    case M_PACK: return pack_decode(in, inlen, out, n);
    case M_CSV:  return csv_decode(in, inlen, out, n);
    case M_TS:   return codec == CODEC_TS ? ts_decode_f64(in, inlen, (double *)(void *)out, n / 8) : -1;
    case M_TABLE: return codec == CODEC_TS ? tst_decode(&one_column, in, inlen, (double *)(void *)out, n / 8, threads) : -1;
    case M_PARTS: return codec == CODEC_TS ? tst_decode_parts(in, inlen, (double *)(void *)out, n / 8, NULL) : -1;
    case M_MIXED: return codec == CODEC_TS ? tsg_decode_mixed(in, inlen, (double *)(void *)out, n / 8, NULL) : -1;
    case M_TSX:  return codec == CODEC_TS ? tsx_decode_f64(in, inlen, (double *)(void *)out, n / 8) : -1;
    case M_VID:  return codec == CODEC_VID ? vid_decode(in, inlen, out, n, g) : -1;
    case M_VIDX: return codec == CODEC_VID ? vidx_decode(in, inlen, out, n, g) : -1;
    case M_MP3:  return codec == CODEC_MP3 ? mp3c_decode(in, inlen, out, n) : -1;
    }
    return -1;
}
