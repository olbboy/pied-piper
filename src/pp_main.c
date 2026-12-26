/* pp_main.c — pied-piper CLI: container format + middle-out block-parallel
 * streaming pipeline.
 *
 * "Middle-out", honestly defined: every block is compressed with zero context
 * from its neighbours, so compression AND decompression can start at any block
 * boundary — in the middle, at both ends, everywhere at once. This buys
 * multi-core throughput and random-access decode; it costs a little ratio
 * (no cross-block matches). That trade-off is the product.
 *
 * Streaming: data moves in waves of `nthreads` blocks. Peak memory is
 * O(nthreads * block_bytes), independent of file size — a 100 GB file uses the
 * same RAM as a 100 MB one. The block-size table is written as a placeholder
 * and patched by seeking back once the sizes are known.
 *
 * Container PPMO v2 (little-endian):
 *   u32 magic 'PPMO' | u8 version | u8 codec | u16 flags
 *   u64 orig_size | u32 crc32(original) | u32 block_bytes | u32 nblocks | u32 tail_len
 *   u32 meta_len | meta bytes            (meta_len is 0 for the ts and lz codecs)
 *   u32 comp_size[nblocks] | payloads... | tail raw bytes
 *
 * The vid codec stores only pixel payloads in its blocks; the text header and
 * the per-frame "FRAME\n" markers of a Y4M file live in the meta section and
 * are regenerated on decode, so they cost nothing per frame.
 *
 * Version 3 is the same layout with one difference: every payload starts with a
 * byte naming its method (block_max.h). It is written only when -x or one of
 * the codecs mp3, jpg and zip asks for methods that version 2 readers do not know, so files made
 * without them are byte for byte what they always were.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/stat.h>

#include "crc32.h"
#include "codec_ts.h"
#include "ts_table.h"
#include "codec_lz.h"
#include "codec_vid.h"
#include "y4m.h"
#include "block_max.h"
#include "codec_mp3.h"
#include "codec_pack.h"

#define PP_MAGIC   0x4F4D5050u /* "PPMO" */
#define PP_VERSION 2
#define PP_VERSION_MAX 3   /* per-block methods: -x, mp3, jpg, zip */
#define CODEC_AUTO 0       /* never stored */
#define HDR_SIZE   32
#define MAX_THREADS 64

#define TS_BLOCK_BYTES  (512u * 1024u)  /* 64Ki f64 samples */
#define TS_TABLE_BYTES  (32u * 1024u * 1024u)   /* with columns: that much of each, up to this */
#define LZ_BLOCK_BYTES  (1024u * 1024u)
/* A model starts every block knowing nothing, and a mixing model has more to
 * learn, so its blocks are larger. -b trades the other way. */
#define MAX_BLOCK_BYTES (4u * 1024u * 1024u)
#define BLOCK_BYTES_LIMIT (64u * 1024u * 1024u)
/* A vid block is a group of frames. More frames per block means more of them
 * can use temporal prediction (only the first must be spatial), which on real
 * 1080p footage moved the ratio from 6.8x at one frame per block to 11.6x at
 * ten. It also scales the working set, so the wave holds fewer blocks at once
 * rather than shrinking the group: throughput is the cheaper thing to give up. */
#define VID_GOP_FRAMES   10
#define VID_WAVE_BUDGET  (768u * 1024u * 1024u)
/* Ten frames of 8K 4:4:4 fit. The limit binds both directions: the reader once
 * had a smaller one than the writer, and turned down every 4K archive. */
#define VID_BLOCK_LIMIT  (1024u * 1024u * 1024u)
#define VID_BYTES_PER_BLOCK 4   /* plain + coded + residual + staging */

/* ---------------- wave: one batch of up to nthreads independent blocks ------ */

typedef struct {
    int      codec;
    int      max;                 /* version 3 payloads */
    int      nthreads;
    int      share;               /* ts: threads to share out among the blocks of a wave */
    int      inner;               /* so many within each, where a codec can use them */
    int      cols;                /* ts: columns the numbers are rows of */
    int      nslots;              /* slots actually filled this wave */
    uint32_t block_bytes;
    uint32_t slot_cap;            /* capacity of each compressed slot */

    uint8_t *plain;               /* nthreads * block_bytes */
    uint8_t *coded;               /* nthreads * slot_cap    */
    uint64_t plain_len[MAX_THREADS];
    uint32_t coded_len[MAX_THREADS];
    uint32_t crc[MAX_THREADS];    /* CRC over the ORIGINAL bytes of this block */

    /* vid only: geometry and the marker bytes elided from the payload */
    vid_geom_t geom;
    uint32_t   frame_bytes;
    uint32_t   marker_len;

    lz_scratch_t  lz[MAX_THREADS];
    vid_scratch_t vid[MAX_THREADS];
    int      has_scratch;
    int      error;               /* sticky, set by any worker */
} wave_t;

static uint8_t *slot_plain(wave_t *w, int s) { return w->plain + (size_t)s * w->block_bytes; }
static uint8_t *slot_coded(wave_t *w, int s) { return w->coded + (size_t)s * w->slot_cap; }

/* Length in the ORIGINAL file of the bytes a block covers. For vid the stored
 * payload omits the per-frame markers, so the two differ. */
static uint64_t slot_orig_len(const wave_t *w, int s) {
    if (w->codec != CODEC_VID) return w->plain_len[s];
    return w->plain_len[s] / w->frame_bytes * (w->frame_bytes + w->marker_len);
}

/* CRC of those original bytes: each frame is a marker followed by its payload,
 * so fold the two per frame. */
static uint32_t vid_block_crc(const wave_t *w, const uint8_t *payload, uint64_t len) {
    uint32_t crc = 0;
    uint32_t mcrc = w->marker_len ? pp_crc32(0, Y4M_MARKER, w->marker_len) : 0;
    for (uint64_t off = 0; off < len; off += w->frame_bytes) {
        if (w->marker_len) crc = pp_crc32_combine(crc, mcrc, w->marker_len);
        crc = pp_crc32_combine(crc, pp_crc32(0, payload + off, w->frame_bytes),
                               w->frame_bytes);
    }
    return crc;
}

/* Dimensions are stored in 16 bits, and one frame has to fit in a block. */
static int vid_storable(const vid_geom_t *g) {
    uint64_t fb = g->w > 65535 || g->h > 65535 ? 0 : vid_frame_bytes(g);
    return fb > 0 && fb <= VID_BLOCK_LIMIT;
}

/* As many blocks at once as the memory budget allows, at least one. */
static int vid_threads(int nthreads, uint32_t block_bytes) {
    int fit = (int)(VID_WAVE_BUDGET / ((uint64_t)block_bytes * VID_BYTES_PER_BLOCK));
    return fit < 1 ? 1 : nthreads > fit ? fit : nthreads;
}

/* Whole archives in one block unfold to several times their size. */
#define IS_PACK(c) ((c) == CODEC_JPG || (c) == CODEC_ZIP)
#define IS_SLOW(c) ((c) == CODEC_MP3 || IS_PACK(c))      /* version 3 without -x */
static int pack_threads(int codec, int nthreads, uint32_t block_bytes) {
    int fit = (int)((1024u * 1024u * 1024u) / 8 / block_bytes);
    return !IS_PACK(codec) || nthreads <= fit ? nthreads : fit < 1 ? 1 : fit;
}

/* A table is one large block, and its columns are what can be shared out. So few
 * blocks at a time, and what threads are left over go inside them, see wave_run. */
static int ts_threads(int nthreads, uint32_t block_bytes, int max, uint64_t nblocks) {
    int n = nthreads, fit = (int)(2 * TS_TABLE_BYTES / block_bytes);
    if (block_bytes > (max ? MAX_BLOCK_BYTES : TS_BLOCK_BYTES)) {
        if (n > fit) n = fit < 1 ? 1 : fit;
        if ((uint64_t)n > nblocks) n = nblocks ? (int)nblocks : 1;
    }
    return n;
}

typedef struct { wave_t *w; int tid; } warg_t;

static void *wave_compress(void *p) {
    warg_t *a = p; wave_t *w = a->w;
    for (int s = a->tid; s < w->nslots; s += w->nthreads) {
        const uint8_t *src = slot_plain(w, s);
        uint64_t len = w->plain_len[s];
        size_t r;
        if (w->max) {
            w->crc[s] = w->codec == CODEC_VID ? vid_block_crc(w, src, len)
                                              : pp_crc32(0, src, len);
            r = bm_encode(w->codec, src, len, &w->geom, &w->vid[a->tid],
                          w->cols, slot_coded(w, s), w->slot_cap, w->inner);
        } else if (w->codec == CODEC_TS) {
            w->crc[s] = pp_crc32(0, src, len);
            r = ts_encode_rows((const double *)src, len / 8, w->cols, slot_coded(w, s), w->slot_cap, w->inner);
        } else if (w->codec == CODEC_LZ) {
            w->crc[s] = pp_crc32(0, src, len);
            r = lz_encode(&w->lz[a->tid], src, len, slot_coded(w, s), w->slot_cap);
        } else {
            w->crc[s] = vid_block_crc(w, src, len);
            r = vid_encode(&w->vid[a->tid], src, len, &w->geom,
                           slot_coded(w, s), w->slot_cap);
        }
        if (r == 0 && len > 0) { w->error = 1; return NULL; }
        w->coded_len[s] = (uint32_t)r;
    }
    return NULL;
}

static void *wave_decompress(void *p) {
    warg_t *a = p; wave_t *w = a->w;
    for (int s = a->tid; s < w->nslots; s += w->nthreads) {
        uint8_t *dst = slot_plain(w, s);
        uint64_t len = w->plain_len[s];
        int rc;
        if (w->max)
            rc = bm_decode(w->codec, slot_coded(w, s), w->coded_len[s], dst, len, &w->geom, w->inner);
        else if (w->codec == CODEC_TS)
            rc = ts_decode_rows(slot_coded(w, s), w->coded_len[s], (double *)dst, len / 8, w->inner);
        else if (w->codec == CODEC_LZ)
            rc = lz_decode(slot_coded(w, s), w->coded_len[s], dst, len);
        else
            rc = vid_decode(slot_coded(w, s), w->coded_len[s], dst, len, &w->geom);
        if (rc != 0) { w->error = 1; return NULL; }
        w->crc[s] = (w->codec == CODEC_VID) ? vid_block_crc(w, dst, len)
                                            : pp_crc32(0, dst, len);
    }
    return NULL;
}

static int wave_run(wave_t *w, void *(*fn)(void *)) {
    pthread_t th[MAX_THREADS];
    warg_t args[MAX_THREADS];
    int n = w->nthreads < w->nslots ? w->nthreads : w->nslots;
    w->inner = n && w->share > n ? (w->share + n - 1) / n : 1;
    if (n == 1) {                       /* nothing to run beside */
        args[0].w = w; args[0].tid = 0;
        fn(&args[0]);
        return w->error ? -1 : 0;
    }
    for (int t = 0; t < n; t++) {
        args[t].w = w; args[t].tid = t;
        if (pthread_create(&th[t], NULL, fn, &args[t]) != 0) { n = t; break; }
    }
    if (n == 0) {                     /* no thread could start: run inline */
        args[0].w = w; args[0].tid = 0;
        w->nthreads = 1;
        fn(&args[0]);
    }
    for (int t = 0; t < n; t++) pthread_join(th[t], NULL);
    return w->error ? -1 : 0;
}

static int wave_alloc(wave_t *w, int codec, int max, int nthreads, uint32_t block_bytes) {
    memset(w, 0, sizeof *w);
    w->codec = codec;
    w->max = max;
    w->nthreads = nthreads;
    w->inner = w->cols = 1;
    w->block_bytes = block_bytes;
    w->slot_cap = (uint32_t)(max ? bm_max_size(block_bytes)
                           : codec == CODEC_TS  ? ts_max_comp_size(block_bytes / 8)
                           : codec == CODEC_VID ? vid_max_comp_size(block_bytes)
                                                : lz_max_comp_size(block_bytes));
    w->plain = malloc((size_t)nthreads * block_bytes);
    w->coded = malloc((size_t)nthreads * w->slot_cap);
    if (!w->plain || !w->coded) { free(w->plain); free(w->coded); return -1; }
    return 0;
}

/* Only the compress path needs per-worker working buffers. */
static int wave_alloc_scratch(wave_t *w) {
    if (w->codec == CODEC_TS || (w->max && w->codec != CODEC_VID)) return 0;
    for (int t = 0; t < w->nthreads; t++) {
        int rc = (w->codec == CODEC_LZ)
               ? lz_scratch_init(&w->lz[t], w->block_bytes)
               : vid_scratch_init(&w->vid[t], w->block_bytes, w->frame_bytes,
                                  w->block_bytes == w->frame_bytes);
        if (rc != 0) {
            for (int u = 0; u < t; u++) {
                if (w->codec == CODEC_LZ) lz_scratch_free(&w->lz[u]);
                else                      vid_scratch_free(&w->vid[u]);
            }
            return -1;
        }
    }
    w->has_scratch = 1;
    return 0;
}

static void wave_free(wave_t *w) {
    if (w->has_scratch) {
        for (int t = 0; t < w->nthreads; t++) {
            if (w->codec == CODEC_LZ)       lz_scratch_free(&w->lz[t]);
            else if (w->codec == CODEC_VID) vid_scratch_free(&w->vid[t]);
        }
    }
    free(w->plain); free(w->coded);
}

/* ---------------- small helpers ---------------- */

static double now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

static void put_u16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void put_u32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put_u64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint16_t get_u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint32_t get_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t get_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static int file_size(const char *path, uint64_t *out) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    *out = (uint64_t)st.st_size;
    return 0;
}

static int same_file(const char *a, const char *b) {
    struct stat x, y;
    return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

static void report(const char *what, const char *inp, const char *outp,
                   uint64_t in_bytes, uint64_t out_bytes, double ms,
                   const char *extra) {
    double secs = ms / 1000.0;
    fprintf(stderr, "pp: %s %s -> %s | %llu -> %llu bytes  ratio=%.3fx  %.1f MB/s  %.1f ms%s\n",
            what, inp, outp,
            (unsigned long long)in_bytes, (unsigned long long)out_bytes,
            out_bytes ? (double)in_bytes / (double)out_bytes : 0.0,
            secs > 0 ? in_bytes / 1e6 / secs : 0.0, ms, extra ? extra : "");
}

/* ---------------- vid meta section ---------------- */

#define VID_META_FIXED 12   /* w, h, cw, ch, marker_len, hdr_len */

static uint32_t vid_meta_write(const y4m_info_t *y, uint8_t *buf) {
    put_u16(buf + 0, (uint16_t)y->geom.w);
    put_u16(buf + 2, (uint16_t)y->geom.h);
    put_u16(buf + 4, (uint16_t)y->geom.cw);
    put_u16(buf + 6, (uint16_t)y->geom.ch);
    put_u16(buf + 8, (uint16_t)y->marker_len);
    put_u16(buf + 10, (uint16_t)y->hdr_len);
    memcpy(buf + VID_META_FIXED, y->hdr, y->hdr_len);
    return VID_META_FIXED + y->hdr_len;
}

static int vid_meta_read(const uint8_t *buf, uint32_t len, y4m_info_t *y) {
    if (len < VID_META_FIXED) return -1;
    memset(y, 0, sizeof *y);
    y->geom.w  = get_u16(buf + 0);
    y->geom.h  = get_u16(buf + 2);
    y->geom.cw = get_u16(buf + 4);
    y->geom.ch = get_u16(buf + 6);
    y->marker_len = get_u16(buf + 8);
    y->hdr_len    = get_u16(buf + 10);
    if (y->geom.w <= 0 || y->geom.h <= 0) return -1;
    if (y->marker_len > Y4M_MARKER_LEN) return -1;
    if (y->hdr_len > Y4M_MAX_HDR || VID_META_FIXED + y->hdr_len != len) return -1;
    memcpy(y->hdr, buf + VID_META_FIXED, y->hdr_len);
    return 0;
}

/* ---------------- compress ---------------- */

/* Columns in the first `bytes` of a file of doubles, from its start, middle and
 * end. 1 also when it cannot be read; whoever reads it next will notice. */
static int count_columns(FILE *f, uint64_t bytes) {
    enum { PART = 327680 };                /* numbers; 320 rows of the widest table */
    uint64_t n = bytes / 8;
    int parts = n <= 65536 ? 1 : 3, cols = 1;
    size_t len = (size_t)(parts == 1 ? n : n / 3 < PART ? n / 3 : PART);
    double *b = malloc((size_t)parts * len * 8 + 8);
    tst_part_t part[3];
    int ok = b != NULL;
    for (int i = 0; ok && i < parts; i++) {
        uint64_t at = parts == 1 ? 0 : (n - len) / 2 * (uint64_t)i;
        part[i].s = b + (size_t)i * len; part[i].n = len;
        ok = fseek(f, (long)(at * 8), SEEK_SET) == 0 && fread(b + (size_t)i * len, 8, len, f) == len;
    }
    if (ok) cols = tst_columns(part, parts);
    free(b);
    rewind(f);
    return cols;
}

static const char *codec_name(int codec) {
    return codec == CODEC_TS ? "ts" : codec == CODEC_LZ ? "lz"
         : codec == CODEC_VID ? "vid" : codec == CODEC_MP3 ? "mp3"
         : codec == CODEC_JPG ? "jpg" : "zip";
}

/* No -k given: look at the file. Content decides where content can tell, and a
 * bare array of doubles, which looks like nothing, goes by its name. */
/* A JPEG or a zip takes ten seconds or more per MB of what is in it. Beyond this
 * size that is for the user to ask for. */
#define PACK_AUTO_LIMIT (8u * 1024u * 1024u)

static int detect_codec(FILE *f, const char *path, int quiet) {
    uint8_t *b = malloc(1 << 20);
    size_t n = b ? fread(b, 1, 1 << 20, f) : 0;
    int codec = CODEC_LZ;
    y4m_info_t y;
    rewind(f);
    if (n >= 9 && !memcmp(b, "YUV4MPEG2", 9)) {
        uint64_t size = 0;
        if (y4m_parse(f, &y) == 0 && vid_storable(&y.geom) && file_size(path, &size) == 0) {
            uint64_t stride = vid_frame_bytes(&y.geom) + y.marker_len;
            uint64_t body = size - y.hdr_len;
            /* anything the vid codec would refuse stays with lz */
            if (body && body % stride == 0 && n >= y.hdr_len + Y4M_MARKER_LEN &&
                !memcmp(b + y.hdr_len, Y4M_MARKER, Y4M_MARKER_LEN)) codec = CODEC_VID;
        }
        rewind(f);
    } else if (mp3c_probe(b, n) >= 8) {
        codec = CODEC_MP3;
    } else if (pack_probe(b, n)) {
        uint64_t size = 0;
        int k = pack_probe(b, n) == PACK_JPG ? CODEC_JPG : CODEC_ZIP;
        if (file_size(path, &size) == 0 && size <= PACK_AUTO_LIMIT) codec = k;
        else if (!quiet) fprintf(stderr, "pp: -k %s would make this smaller, but take long; using lz\n", codec_name(k));
    } else {
        const char *dot = strrchr(path, '.');
        if (dot && !strcmp(dot, ".f64")) codec = CODEC_TS;
    }
    free(b);
    return codec;
}

typedef struct {
    int codec;                  /* CODEC_*, or CODEC_AUTO */
    int max;                    /* -x: smallest output, slowly */
    int verify;                 /* read the result back; -1 = the codec's default */
    uint32_t block_bytes;       /* -b, or 0 */
    const char *geom_spec;
    int nthreads, quiet;
} opts_t;

static int read_archive(const char *inp, const char *outp, const char *refp,
                        int nthreads, int quiet, const char *what);

static int cmd_compress(const char *inp, const char *outp, const opts_t *o) {
    int codec = o->codec, max = o->max, nthreads = o->nthreads;
    const char *geom_spec = o->geom_spec;
    uint64_t orig = 0;
    if (file_size(inp, &orig) != 0) { fprintf(stderr, "pp: cannot stat %s\n", inp); return 1; }

    FILE *fi = fopen(inp, "rb");
    if (!fi) { fprintf(stderr, "pp: cannot open %s\n", inp); return 1; }

    if (codec == CODEC_AUTO) codec = detect_codec(fi, inp, o->quiet);
    if (IS_SLOW(codec)) max = 1;
    if (o->block_bytes && (!max || codec == CODEC_VID)) {
        fprintf(stderr, "pp: -b applies to -x and to -k mp3, jpg or zip, and not to video\n");
        fclose(fi); return 2;
    }

    y4m_info_t y4m;
    uint8_t meta[VID_META_FIXED + Y4M_MAX_HDR];
    uint32_t meta_len = 0;
    uint32_t block_bytes, tail = 0;
    int cols = 1;
    uint64_t usable, nframes = 0;

    memset(&y4m, 0, sizeof y4m);
    if (codec == CODEC_VID) {
        if (geom_spec) {
            if (y4m_parse_geometry(geom_spec, &y4m) != 0) {
                fprintf(stderr, "pp: bad geometry '%s', expected WxH or WxH:420|422|444|mono\n",
                        geom_spec);
                fclose(fi); return 1;
            }
        } else if (y4m_parse(fi, &y4m) != 0) {
            fprintf(stderr, "pp: %s is not a Y4M stream. Pass -g WxH for headerless raw "
                            "planar video, or use -k lz.\n", inp);
            fclose(fi); return 1;
        }
        if (!vid_storable(&y4m.geom)) {
            fprintf(stderr, "pp: %dx%d frames are too large for the video codec. Use -k lz.\n",
                    y4m.geom.w, y4m.geom.h);
            fclose(fi); return 1;
        }
        uint64_t fb = vid_frame_bytes(&y4m.geom);
        uint64_t stride = fb + y4m.marker_len;
        uint64_t body = orig - y4m.hdr_len;
        if (fb == 0 || body == 0 || body % stride != 0) {
            fprintf(stderr, "pp: %s is not a whole number of %dx%d frames. Use -k lz.\n",
                    inp, y4m.geom.w, y4m.geom.h);
            fclose(fi); return 1;
        }
        nframes = body / stride;
        uint64_t per_block = VID_GOP_FRAMES;
        if (per_block > nframes) per_block = nframes;
        if (per_block > VID_MAX_FRAMES) per_block = VID_MAX_FRAMES;
        if (per_block * fb > VID_BLOCK_LIMIT) per_block = VID_BLOCK_LIMIT / fb;
        if (per_block < 1) per_block = 1;
        block_bytes = (uint32_t)(per_block * fb);
        /* keep the wave inside its memory budget by running fewer blocks at
         * once, rather than by shortening the group and losing temporal frames */
        nthreads = vid_threads(nthreads, block_bytes);
        usable = nframes * fb;                     /* payload only, markers elided */
        meta_len = vid_meta_write(&y4m, meta);
    } else {
        block_bytes = o->block_bytes ? o->block_bytes : IS_PACK(codec) ? BLOCK_BYTES_LIMIT
                    : max ? MAX_BLOCK_BYTES
                    : codec == CODEC_TS ? TS_BLOCK_BYTES : LZ_BLOCK_BYTES;
        if (codec == CODEC_TS && (cols = count_columns(fi, orig)) > 1) {
            uint32_t row = (uint32_t)cols * 8, most = max ? 2 * TS_TABLE_BYTES : TS_TABLE_BYTES;
            if (!o->block_bytes) block_bytes = block_bytes < most / (uint32_t)cols ? block_bytes * (uint32_t)cols : most;
            block_bytes = block_bytes < row ? row : block_bytes / row * row;
        }
        /* one short block instead of a buffer nobody fills */
        if (max && orig < block_bytes) block_bytes = orig < 8 ? 8 : (uint32_t)((orig + 7) / 8 * 8);
        nthreads = pack_threads(codec, nthreads, block_bytes);
        tail = codec == CODEC_TS ? (uint32_t)(orig % 8) : 0;
        usable = orig - tail;
        if (codec == CODEC_TS)
            nthreads = ts_threads(nthreads, block_bytes, max, (usable + block_bytes - 1) / block_bytes);
    }

    uint64_t nblocks64 = (usable + block_bytes - 1) / block_bytes;
    if (nblocks64 > 0xFFFFFFFFull) {
        fprintf(stderr, "pp: file too large for this block size\n");
        fclose(fi); return 1;
    }
    uint32_t nblocks = (uint32_t)nblocks64;

    uint64_t probe;
    if (file_size(outp, &probe) == 0 && same_file(inp, outp)) {
        fprintf(stderr, "pp: input and output are the same file\n");
        fclose(fi); return 1;
    }
    FILE *fo = fopen(outp, "wb+");
    if (!fo) { fprintf(stderr, "pp: cannot write %s\n", outp); fclose(fi); return 1; }

    wave_t w;
    if (wave_alloc(&w, codec, max, nthreads, block_bytes) != 0) {
        fprintf(stderr, "pp: out of memory for wave buffers\n");
        fclose(fi); fclose(fo); remove(outp); return 1;
    }
    w.cols = cols; w.share = codec == CODEC_TS ? o->nthreads : 1;
    if (codec == CODEC_VID) {
        w.geom = y4m.geom;
        w.frame_bytes = (uint32_t)vid_frame_bytes(&y4m.geom);
        w.marker_len = y4m.marker_len;
    }
    if (wave_alloc_scratch(&w) != 0) {
        fprintf(stderr, "pp: out of memory for codec buffers\n");
        wave_free(&w); fclose(fi); fclose(fo); remove(outp); return 1;
    }

    uint8_t hdr[HDR_SIZE] = {0};
    put_u32(hdr + 0, PP_MAGIC);
    hdr[4] = max ? PP_VERSION_MAX : PP_VERSION; hdr[5] = (uint8_t)codec;
    put_u64(hdr + 8, orig);
    put_u32(hdr + 20, block_bytes);
    put_u32(hdr + 24, nblocks);
    put_u32(hdr + 28, tail);
    fwrite(hdr, 1, HDR_SIZE, fo);
    uint8_t mlen[4]; put_u32(mlen, meta_len);
    fwrite(mlen, 1, 4, fo);
    if (meta_len) fwrite(meta, 1, meta_len, fo);

    uint32_t *table = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    if (!table) { fprintf(stderr, "pp: out of memory\n"); goto fail; }
    if (nblocks) fwrite(table, sizeof(uint32_t), nblocks, fo);

    double t0 = now_ms();
    uint32_t crc = (codec == CODEC_VID && y4m.hdr_len)
                 ? pp_crc32(0, y4m.hdr, y4m.hdr_len) : 0;
    uint64_t written = HDR_SIZE + 4 + meta_len + 4ull * nblocks;
    uint32_t bi = 0;

    while (bi < nblocks) {
        int slots = 0;
        while (slots < nthreads && bi + (uint32_t)slots < nblocks) {
            uint64_t start = (uint64_t)(bi + slots) * block_bytes;
            uint64_t want = usable - start;
            if (want > block_bytes) want = block_bytes;
            uint8_t *dst = slot_plain(&w, slots);
            if (codec == CODEC_VID) {
                /* strip the per-frame marker as we read, checking each one */
                for (uint64_t off = 0; off < want; off += w.frame_bytes) {
                    if (w.marker_len) {
                        uint8_t m[Y4M_MARKER_LEN];
                        if (fread(m, 1, w.marker_len, fi) != w.marker_len ||
                            memcmp(m, Y4M_MARKER, w.marker_len) != 0) {
                            fprintf(stderr, "pp: unexpected frame marker in %s "
                                            "(parameterised FRAME lines are not "
                                            "supported). Use -k lz.\n", inp);
                            goto fail_table;
                        }
                    }
                    if (fread(dst + off, 1, w.frame_bytes, fi) != w.frame_bytes) {
                        fprintf(stderr, "pp: short read on %s\n", inp); goto fail_table;
                    }
                }
            } else if (fread(dst, 1, (size_t)want, fi) != want) {
                fprintf(stderr, "pp: short read on %s\n", inp); goto fail_table;
            }
            w.plain_len[slots] = want;
            slots++;
        }
        w.nslots = slots;
        if (wave_run(&w, wave_compress) != 0) {
            fprintf(stderr, "pp: compression failed\n"); goto fail_table;
        }

        for (int s = 0; s < slots; s++) {
            table[bi + s] = w.coded_len[s];
            crc = pp_crc32_combine(crc, w.crc[s], slot_orig_len(&w, s));
            if (fwrite(slot_coded(&w, s), 1, w.coded_len[s], fo) != w.coded_len[s]) {
                fprintf(stderr, "pp: write failed on %s\n", outp); goto fail_table;
            }
            written += w.coded_len[s];
        }
        bi += (uint32_t)slots;
    }

    if (tail) {
        uint8_t tbuf[8];
        if (fread(tbuf, 1, tail, fi) != tail) {
            fprintf(stderr, "pp: short read on tail\n"); goto fail_table;
        }
        crc = pp_crc32(crc, tbuf, tail);
        fwrite(tbuf, 1, tail, fo);
        written += tail;
    }

    /* patch the CRC and the placeholder size table now that both are known */
    put_u32(hdr + 16, crc);
    if (fseek(fo, 0, SEEK_SET) != 0) {
        fprintf(stderr, "pp: output not seekable\n"); goto fail_table;
    }
    fwrite(hdr, 1, HDR_SIZE, fo);
    if (fseek(fo, (long)(HDR_SIZE + 4 + meta_len), SEEK_SET) != 0) {
        fprintf(stderr, "pp: output not seekable\n"); goto fail_table;
    }
    if (nblocks && fwrite(table, sizeof(uint32_t), nblocks, fo) != nblocks) {
        fprintf(stderr, "pp: write failed on %s\n", outp); goto fail_table;
    }
    double t1 = now_ms();

    if (fclose(fo) != 0) {
        fprintf(stderr, "pp: write error on %s\n", outp);
        free(table); fclose(fi); wave_free(&w); return 1;
    }
    fclose(fi);
    free(table);
    wave_free(&w);

    int verify = o->verify < 0 ? max || codec == CODEC_TS : o->verify;
    if (verify && read_archive(outp, NULL, inp, o->nthreads, 1, "v") != 0) {
        fprintf(stderr, "pp: %s did not read back as %s, removed. Please report this.\n",
                outp, inp);
        remove(outp);
        return 1;
    }

    t1 = now_ms();                     /* reading back is part of the cost */
    if (!o->quiet) {
        char extra[200];
        if (codec == CODEC_VID)
            snprintf(extra, sizeof extra, " | codec=vid%s %dx%d %llu frames blocks=%u threads=%d%s",
                     max ? "+max" : "",
                     y4m.geom.w, y4m.geom.h, (unsigned long long)nframes, nblocks, nthreads,
                     verify ? " verified" : "");
        else {
            char table[24] = "";
            if (cols > 1) snprintf(table, sizeof table, " columns=%d", cols);
            snprintf(extra, sizeof extra, " | codec=%s%s%s blocks=%u threads=%d%s",
                     codec_name(codec), max && !IS_SLOW(codec) ? "+max" : "", table,
                     nblocks, cols > 1 ? o->nthreads : nthreads, verify ? " verified" : "");
        }
        report("c", inp, outp, orig, written, t1 - t0, extra);
    }
    return 0;

fail_table:
    free(table);
fail:
    wave_free(&w);
    fclose(fi); fclose(fo);
    remove(outp);
    return 1;
}

/* ---------------- decompress, test, verify ----------------
 * One reader, three things to do with what comes out: write it to `outp`, throw
 * it away after the CRC, or compare it with the file `refp`. */

typedef struct { FILE *out, *ref; const char *name; } sink_t;

static int sink_put(const sink_t *k, const uint8_t *p, size_t n) {
    if (k->out && fwrite(p, 1, n, k->out) != n) {
        fprintf(stderr, "pp: write failed on %s\n", k->name);
        return -1;
    }
    while (k->ref && n) {
        uint8_t buf[65536];
        size_t c = n < sizeof buf ? n : sizeof buf;
        if (fread(buf, 1, c, k->ref) != c || memcmp(buf, p, c) != 0) {
            fprintf(stderr, "pp: contents differ from %s\n", k->name);
            return -1;
        }
        p += c; n -= c;
    }
    return 0;
}

static int read_archive(const char *inp, const char *outp, const char *refp,
                        int nthreads, int quiet, const char *what) {
    FILE *fi = fopen(inp, "rb");
    if (!fi) { fprintf(stderr, "pp: cannot open %s\n", inp); return 1; }

    uint8_t hdr[HDR_SIZE];
    if (fread(hdr, 1, HDR_SIZE, fi) != HDR_SIZE || get_u32(hdr) != PP_MAGIC ||
        (hdr[4] != PP_VERSION && hdr[4] != PP_VERSION_MAX)) {
        fprintf(stderr, "pp: %s is not a PPMO v%d or v%d file\n",
                inp, PP_VERSION, PP_VERSION_MAX);
        fclose(fi); return 1;
    }
    int codec = hdr[5], max = hdr[4] == PP_VERSION_MAX;
    uint64_t orig = get_u64(hdr + 8);
    uint32_t crc_expect = get_u32(hdr + 16);
    uint32_t block_bytes = get_u32(hdr + 20);
    uint32_t nblocks = get_u32(hdr + 24);
    uint32_t tail = get_u32(hdr + 28);

    if ((codec != CODEC_TS && codec != CODEC_LZ && codec != CODEC_VID &&
         !(max && IS_SLOW(codec))) ||
        block_bytes == 0 ||
        block_bytes > (codec == CODEC_VID ? VID_BLOCK_LIMIT : BLOCK_BYTES_LIMIT) || tail > 8 || tail > orig) {
        fprintf(stderr, "pp: corrupt header in %s\n", inp);
        fclose(fi); return 1;
    }

    uint8_t mbuf[4];
    if (fread(mbuf, 1, 4, fi) != 4) {
        fprintf(stderr, "pp: truncated meta in %s\n", inp); fclose(fi); return 1;
    }
    uint32_t meta_len = get_u32(mbuf);
    y4m_info_t y4m;
    memset(&y4m, 0, sizeof y4m);
    if (meta_len) {
        if (meta_len > VID_META_FIXED + Y4M_MAX_HDR) {
            fprintf(stderr, "pp: corrupt meta in %s\n", inp); fclose(fi); return 1;
        }
        uint8_t meta[VID_META_FIXED + Y4M_MAX_HDR];
        if (fread(meta, 1, meta_len, fi) != meta_len ||
            vid_meta_read(meta, meta_len, &y4m) != 0) {
            fprintf(stderr, "pp: corrupt meta in %s\n", inp); fclose(fi); return 1;
        }
    }
    if ((codec == CODEC_VID) != (meta_len != 0)) {
        fprintf(stderr, "pp: meta section does not match codec in %s\n", inp);
        fclose(fi); return 1;
    }

    uint64_t usable, frame_bytes = 0;
    const int share = nthreads;
    if (codec == CODEC_VID) {
        frame_bytes = vid_frame_bytes(&y4m.geom);
        uint64_t stride = frame_bytes + y4m.marker_len;
        if (frame_bytes == 0 || block_bytes % frame_bytes != 0 || orig < y4m.hdr_len) {
            fprintf(stderr, "pp: corrupt geometry in %s\n", inp); fclose(fi); return 1;
        }
        uint64_t body = orig - y4m.hdr_len;
        if (body == 0 || body % stride != 0) {
            fprintf(stderr, "pp: corrupt frame count in %s\n", inp); fclose(fi); return 1;
        }
        usable = body / stride * frame_bytes;
        nthreads = vid_threads(nthreads, block_bytes);
    } else {
        usable = orig - tail;
        nthreads = codec == CODEC_TS ? ts_threads(nthreads, block_bytes, max, nblocks)
                                     : pack_threads(codec, nthreads, block_bytes);
    }
    if ((uint64_t)nblocks * block_bytes < usable ||
        (nblocks && (uint64_t)(nblocks - 1) * block_bytes >= usable)) {
        fprintf(stderr, "pp: header block count inconsistent with size\n");
        fclose(fi); return 1;
    }
    uint64_t have = 0;             /* before reserving a table for four billion */
    if (file_size(inp, &have) != 0 || (uint64_t)nblocks * 4 > have) {
        fprintf(stderr, "pp: truncated size table in %s\n", inp);
        fclose(fi); return 1;
    }

    uint32_t *table = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    if (!table) { fclose(fi); return 1; }
    if (nblocks && fread(table, sizeof(uint32_t), nblocks, fi) != nblocks) {
        fprintf(stderr, "pp: truncated size table in %s\n", inp);
        free(table); fclose(fi); return 1;
    }

    wave_t w;
    if (wave_alloc(&w, codec, max, nthreads, block_bytes) != 0) {
        fprintf(stderr, "pp: out of memory for wave buffers\n");
        free(table); fclose(fi); return 1;
    }
    w.share = codec == CODEC_TS ? share : 1;
    if (codec == CODEC_VID) {
        w.geom = y4m.geom;
        w.frame_bytes = (uint32_t)frame_bytes;
        w.marker_len = y4m.marker_len;
    }
    for (uint32_t i = 0; i < nblocks; i++) {
        if (table[i] > w.slot_cap) {
            fprintf(stderr, "pp: corrupt size table in %s\n", inp);
            wave_free(&w); free(table); fclose(fi); return 1;
        }
    }

    sink_t sink = {NULL, NULL, outp ? outp : refp};
    if (outp && same_file(inp, outp)) {
        fprintf(stderr, "pp: input and output are the same file\n");
        wave_free(&w); free(table); fclose(fi); return 1;
    }
    if (outp) sink.out = fopen(outp, "wb");
    if (refp) sink.ref = fopen(refp, "rb");
    if ((outp && !sink.out) || (refp && !sink.ref)) {
        fprintf(stderr, "pp: cannot open %s\n", sink.name);
        wave_free(&w); free(table); fclose(fi); return 1;
    }

    double t0 = now_ms();
    uint32_t crc = 0;
    uint32_t bi = 0;
    int failed = 0;

    if (codec == CODEC_VID && y4m.hdr_len) {
        if (sink_put(&sink, y4m.hdr, y4m.hdr_len)) failed = 1;
        crc = pp_crc32(0, y4m.hdr, y4m.hdr_len);
    }

    while (bi < nblocks && !failed) {
        int slots = 0;
        while (slots < nthreads && bi + (uint32_t)slots < nblocks) {
            uint32_t clen = table[bi + slots];
            if (fread(slot_coded(&w, slots), 1, clen, fi) != clen) {
                fprintf(stderr, "pp: truncated payload in %s\n", inp);
                failed = 1; break;
            }
            uint64_t start = (uint64_t)(bi + slots) * block_bytes;
            uint64_t plen = usable - start;
            if (plen > block_bytes) plen = block_bytes;
            w.coded_len[slots] = clen;
            w.plain_len[slots] = plen;
            slots++;
        }
        if (failed) break;
        w.nslots = slots;
        if (wave_run(&w, wave_decompress) != 0) {
            fprintf(stderr, "pp: decompression failed (corrupt stream)\n");
            failed = 1; break;
        }
        for (int s = 0; s < slots; s++) {
            crc = pp_crc32_combine(crc, w.crc[s], slot_orig_len(&w, s));
            const uint8_t *src = slot_plain(&w, s);
            if (codec == CODEC_VID) {
                for (uint64_t off = 0; off < w.plain_len[s]; off += w.frame_bytes) {
                    if ((w.marker_len && sink_put(&sink, (const uint8_t *)Y4M_MARKER,
                                                  w.marker_len)) ||
                        sink_put(&sink, src + off, w.frame_bytes)) { failed = 1; break; }
                }
                if (failed) break;
            } else if (sink_put(&sink, src, w.plain_len[s])) { failed = 1; break; }
        }
        bi += (uint32_t)slots;
    }

    if (!failed && tail) {
        uint8_t tbuf[8];
        if (fread(tbuf, 1, tail, fi) != tail) {
            fprintf(stderr, "pp: truncated tail in %s\n", inp);
            failed = 1;
        } else {
            crc = pp_crc32(crc, tbuf, tail);
            if (sink_put(&sink, tbuf, tail)) failed = 1;
        }
    }
    double t1 = now_ms();

    if (!failed && crc != crc_expect) {
        fprintf(stderr, outp ? "pp: CRC mismatch, output discarded\n" : "pp: CRC mismatch\n");
        failed = 1;
    }
    /* the original may go on where the archive stops, and so may the archive */
    if (!failed && sink.ref && fgetc(sink.ref) != EOF) {
        fprintf(stderr, "pp: %s is longer than the archived file\n", refp);
        failed = 1;
    }
    if (!failed && !outp && fgetc(fi) != EOF) {
        fprintf(stderr, "pp: unexpected data after the end of %s\n", inp);
        failed = 1;
    }
    if (sink.ref) fclose(sink.ref);
    if (sink.out && fclose(sink.out) != 0) {
        fprintf(stderr, "pp: write error on %s\n", outp); failed = 1;
    }
    fclose(fi);
    wave_free(&w);
    free(table);

    if (failed) { if (outp) remove(outp); return 1; }

    if (!quiet) {
        char extra[64];
        snprintf(extra, sizeof extra, " | %s threads=%d",
                 refp ? "IDENTICAL, CRC OK" : "CRC OK", nthreads);
        report(what, inp, outp ? outp : refp ? refp : "(nothing)", orig, orig, t1 - t0, extra);
    }
    return 0;
}

/* ---------------- main ---------------- */

static void usage(void) {
    fprintf(stderr,
        "pied-piper (pp) — lossless middle-out block-parallel compressor\n"
        "usage: pp c [-k ts|lz|vid|mp3|jpg|zip] [-x] [-b MB] [-g WxH[:fmt]] [-t threads]\n"
        "            [--verify|--no-verify] [-q] <in> <out>\n"
        "       pp d [-t threads] [-q] <in> <out>      restore\n"
        "       pp t [-t threads] [-q] <in>            check an archive, write nothing\n"
        "       pp v [-t threads] [-q] <in> <original> compare it with the original\n"
        "  -k   ts  = float64 time-series, one column or rows of several\n"
        "       lz  = general bytes (LZSS + entropy-coded length and distance)\n"
        "       vid = raw planar video (MED spatial, temporal or motion prediction)\n"
        "       mp3 = MP3, rebuilt bit for bit on restore (slow, like -x)\n"
        "       jpg = JPEG, likewise\n"
        "       zip = zip, docx, xlsx, jar, gzip, PNG: opened, and rebuilt bit for bit\n"
        "       omitted: Y4M, MP3, JPEG and zip are recognised by content (the last two\n"
        "       up to 8 MB), .f64 by name, everything else is lz\n"
        "  -x   smallest output: context mixing, some 0.2 to 1 MB/s a thread, both ways\n"
        "       (tables as text, such as CSV, go column by column)\n"
        "  -b   block size in MB for -x and mp3 (1 to 64, default 4; jpg and zip take\n"
        "       the whole file if they can). Larger is\n"
        "       smaller output, fewer blocks to run in parallel, and more memory\n"
        "  -g   geometry for headerless raw video, e.g. 1920x1080 or 640x480:422\n"
        "       (fmt = 420 | 422 | 444 | mono; omit for Y4M, which self-describes)\n"
        "  -t   worker threads (default: online CPU count, max %d)\n"
        "  --verify     read the archive back and compare before reporting success\n"
        "               (always on for ts, -x, mp3, jpg and zip unless --no-verify)\n"
        "  -q   quiet\n"
        "\n"
        "streaming: peak RAM is O(threads x block size), independent of file size.\n"
        "honesty notes:\n"
        "  no universal ratio is claimed or possible (pigeonhole principle).\n"
        "  already-compressed input stays at ~1.0x unless pp can take it apart, as it\n"
        "  can MP3, JPEG and deflate (zip, docx, gzip, PNG). -k vid is for RAW video.\n",
        MAX_THREADS);
}

int main(int argc, char **argv) {
    pp_crc32_init_table(); /* before worker threads (avoid racy lazy init) */
    lz_init();
    vid_init();
    bm_init();
    if (argc < 2) { usage(); return 2; }
    const char *mode = argv[1];
    opts_t o = {0};
    o.verify = -1;
    o.nthreads = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (o.nthreads < 1) o.nthreads = 1;
    if (o.nthreads > MAX_THREADS) o.nthreads = MAX_THREADS;

    int ai = 2;
    while (ai < argc && argv[ai][0] == '-') {
        const char *a = argv[ai], *v = ai + 1 < argc ? argv[ai + 1] : NULL;
        if (strcmp(a, "-k") == 0 && v) {
            o.codec = strcmp(v, "ts") == 0  ? CODEC_TS
                    : strcmp(v, "lz") == 0  ? CODEC_LZ
                    : strcmp(v, "vid") == 0 ? CODEC_VID
                    : strcmp(v, "mp3") == 0 ? CODEC_MP3
                    : strcmp(v, "jpg") == 0 ? CODEC_JPG
                    : strcmp(v, "zip") == 0 ? CODEC_ZIP : -1;
            if (o.codec < 0) { fprintf(stderr, "pp: unknown codec '%s'\n", v); return 2; }
            ai += 2;
        } else if (strcmp(a, "-g") == 0 && v) {
            o.geom_spec = v;
            o.codec = CODEC_VID;
            ai += 2;
        } else if (strcmp(a, "-t") == 0 && v) {
            o.nthreads = atoi(v);
            if (o.nthreads < 1) o.nthreads = 1;
            if (o.nthreads > MAX_THREADS) o.nthreads = MAX_THREADS;
            ai += 2;
        } else if (strcmp(a, "-b") == 0 && v) {
            int mb = atoi(v);
            if (mb < 1 || mb > 64) { fprintf(stderr, "pp: -b takes 1 to 64\n"); return 2; }
            o.block_bytes = (uint32_t)mb * 1024u * 1024u;
            ai += 2;
        } else if (strcmp(a, "-x") == 0) { o.max = 1; ai++;
        } else if (strcmp(a, "--verify") == 0) { o.verify = 1; ai++;
        } else if (strcmp(a, "--no-verify") == 0) { o.verify = 0; ai++;
        } else if (strcmp(a, "-q") == 0) { o.quiet = 1; ai++;
        } else { usage(); return 2; }
    }
    int left = argc - ai;
    char **f = argv + ai;

    if (strcmp(mode, "c") == 0 && left == 2) return cmd_compress(f[0], f[1], &o);
    if (strcmp(mode, "d") == 0 && left == 2)
        return read_archive(f[0], f[1], NULL, o.nthreads, o.quiet, "d");
    if (strcmp(mode, "t") == 0 && left == 1)
        return read_archive(f[0], NULL, NULL, o.nthreads, o.quiet, "t");
    if (strcmp(mode, "v") == 0 && left == 2)
        return read_archive(f[0], NULL, f[1], o.nthreads, o.quiet, "v");
    usage();
    return 2;
}
