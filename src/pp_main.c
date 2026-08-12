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
 * and patched by seeking back once the sizes are known, which keeps the
 * on-disk format identical to the in-memory version (PPMO v1).
 *
 * Container PPMO v1 (little-endian):
 *   u32 magic 'PPMO' | u8 version | u8 codec | u16 flags
 *   u64 orig_size | u32 crc32(original) | u32 block_bytes | u32 nblocks | u32 tail_len
 *   u32 comp_size[nblocks] | payloads... | tail raw bytes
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
#include "codec_lz.h"

#define PP_MAGIC   0x4F4D5050u /* "PPMO" */
#define PP_VERSION 1
#define CODEC_TS   1
#define CODEC_LZ   2
#define HDR_SIZE   32
#define MAX_THREADS 64

#define TS_BLOCK_BYTES (512u * 1024u)  /* 64Ki f64 samples */
#define LZ_BLOCK_BYTES (1024u * 1024u)

/* ---------------- wave: one batch of up to nthreads independent blocks ------ */

typedef struct {
    int      codec;
    int      nthreads;
    int      nslots;              /* slots actually filled this wave */
    uint32_t block_bytes;
    uint32_t slot_cap;            /* capacity of each compressed slot */

    uint8_t *plain;               /* nthreads * block_bytes */
    uint8_t *coded;               /* nthreads * slot_cap    */
    uint64_t plain_len[MAX_THREADS];
    uint32_t coded_len[MAX_THREADS];
    uint32_t crc[MAX_THREADS];    /* CRC of the PLAIN bytes, both directions */

    lz_scratch_t scratch[MAX_THREADS]; /* one per worker, allocated once per run */
    int      has_scratch;
    int      error;               /* sticky, set by any worker */
} wave_t;

static uint8_t *slot_plain(wave_t *w, int s) { return w->plain + (size_t)s * w->block_bytes; }
static uint8_t *slot_coded(wave_t *w, int s) { return w->coded + (size_t)s * w->slot_cap; }

typedef struct { wave_t *w; int tid; } warg_t;

static void *wave_compress(void *p) {
    warg_t *a = p; wave_t *w = a->w;
    for (int s = a->tid; s < w->nslots; s += w->nthreads) {
        const uint8_t *src = slot_plain(w, s);
        uint64_t len = w->plain_len[s];
        w->crc[s] = pp_crc32(0, src, len);
        size_t r = (w->codec == CODEC_TS)
            ? ts_encode_f64((const double *)src, len / 8, slot_coded(w, s), w->slot_cap)
            : lz_encode(&w->scratch[a->tid], src, len, slot_coded(w, s), w->slot_cap);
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
        int rc = (w->codec == CODEC_TS)
            ? ts_decode_f64(slot_coded(w, s), w->coded_len[s], (double *)dst, len / 8)
            : lz_decode(slot_coded(w, s), w->coded_len[s], dst, len);
        if (rc != 0) { w->error = 1; return NULL; }
        w->crc[s] = pp_crc32(0, dst, len);
    }
    return NULL;
}

static int wave_run(wave_t *w, void *(*fn)(void *)) {
    pthread_t th[MAX_THREADS];
    warg_t args[MAX_THREADS];
    int n = w->nthreads < w->nslots ? w->nthreads : w->nslots;
    for (int t = 0; t < n; t++) {
        args[t].w = w; args[t].tid = t;
        if (pthread_create(&th[t], NULL, fn, &args[t]) != 0) { n = t; break; }
    }
    if (n == 0) { /* no thread could start: run inline */
        args[0].w = w; args[0].tid = 0;
        w->nthreads = 1;
        fn(&args[0]);
    }
    for (int t = 0; t < n; t++) pthread_join(th[t], NULL);
    return w->error ? -1 : 0;
}

static int wave_alloc(wave_t *w, int codec, int nthreads, uint32_t block_bytes) {
    memset(w, 0, sizeof *w);
    w->codec = codec;
    w->nthreads = nthreads;
    w->block_bytes = block_bytes;
    w->slot_cap = (uint32_t)(codec == CODEC_TS
        ? ts_max_comp_size(block_bytes / 8)
        : lz_max_comp_size(block_bytes));
    w->plain = malloc((size_t)nthreads * block_bytes);
    w->coded = malloc((size_t)nthreads * w->slot_cap);
    if (!w->plain || !w->coded) { free(w->plain); free(w->coded); return -1; }
    return 0;
}

/* LZ compression needs per-worker working buffers; decode and the ts codec
 * do not, so this is only called on the compress path. */
static int wave_alloc_scratch(wave_t *w) {
    if (w->codec != CODEC_LZ) return 0;
    for (int t = 0; t < w->nthreads; t++) {
        if (lz_scratch_init(&w->scratch[t], w->block_bytes) != 0) {
            for (int u = 0; u < t; u++) lz_scratch_free(&w->scratch[u]);
            return -1;
        }
    }
    w->has_scratch = 1;
    return 0;
}

static void wave_free(wave_t *w) {
    if (w->has_scratch)
        for (int t = 0; t < w->nthreads; t++) lz_scratch_free(&w->scratch[t]);
    free(w->plain); free(w->coded);
}

/* ---------------- small helpers ---------------- */

static double now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

static void put_u32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put_u64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint32_t get_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t get_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static int file_size(const char *path, uint64_t *out) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    *out = (uint64_t)st.st_size;
    return 0;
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

/* ---------------- compress ---------------- */

static int cmd_compress(const char *inp, const char *outp, int codec, int nthreads, int quiet) {
    uint64_t orig = 0;
    if (file_size(inp, &orig) != 0) { fprintf(stderr, "pp: cannot stat %s\n", inp); return 1; }

    uint32_t block_bytes = codec == CODEC_TS ? TS_BLOCK_BYTES : LZ_BLOCK_BYTES;
    uint32_t tail = codec == CODEC_TS ? (uint32_t)(orig % 8) : 0;
    uint64_t usable = orig - tail;
    uint64_t nblocks64 = (usable + block_bytes - 1) / block_bytes;
    if (nblocks64 > 0xFFFFFFFFull) { fprintf(stderr, "pp: file too large for this block size\n"); return 1; }
    uint32_t nblocks = (uint32_t)nblocks64;

    FILE *fi = fopen(inp, "rb");
    if (!fi) { fprintf(stderr, "pp: cannot open %s\n", inp); return 1; }
    FILE *fo = fopen(outp, "wb+");
    if (!fo) { fprintf(stderr, "pp: cannot write %s\n", outp); fclose(fi); return 1; }

    wave_t w;
    if (wave_alloc(&w, codec, nthreads, block_bytes) != 0 ||
        wave_alloc_scratch(&w) != 0) {
        fprintf(stderr, "pp: out of memory for wave buffers\n");
        wave_free(&w);
        fclose(fi); fclose(fo); remove(outp); return 1;
    }

    /* header + placeholder size table (patched after the payloads are known) */
    uint8_t hdr[HDR_SIZE] = {0};
    put_u32(hdr + 0, PP_MAGIC);
    hdr[4] = PP_VERSION; hdr[5] = (uint8_t)codec;
    put_u64(hdr + 8, orig);
    put_u32(hdr + 20, block_bytes);
    put_u32(hdr + 24, nblocks);
    put_u32(hdr + 28, tail);
    fwrite(hdr, 1, HDR_SIZE, fo);

    uint32_t *table = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    if (!table) { fprintf(stderr, "pp: out of memory\n"); goto fail; }
    if (nblocks) fwrite(table, sizeof(uint32_t), nblocks, fo);

    double t0 = now_ms();
    uint32_t crc = 0;
    uint64_t written = HDR_SIZE + 4ull * nblocks;
    uint32_t bi = 0;

    while (bi < nblocks) {
        /* fill the wave */
        int slots = 0;
        while (slots < nthreads && bi + (uint32_t)slots < nblocks) {
            uint64_t start = (uint64_t)(bi + slots) * block_bytes;
            uint64_t want = usable - start;
            if (want > block_bytes) want = block_bytes;
            size_t got = fread(slot_plain(&w, slots), 1, (size_t)want, fi);
            if (got != want) { fprintf(stderr, "pp: short read on %s\n", inp); goto fail_table; }
            w.plain_len[slots] = want;
            slots++;
        }
        w.nslots = slots;
        if (wave_run(&w, wave_compress) != 0) { fprintf(stderr, "pp: compression failed\n"); goto fail_table; }

        /* emit in block order; fold CRCs in the same order */
        for (int s = 0; s < slots; s++) {
            table[bi + s] = w.coded_len[s];
            crc = pp_crc32_combine(crc, w.crc[s], w.plain_len[s]);
            if (fwrite(slot_coded(&w, s), 1, w.coded_len[s], fo) != w.coded_len[s]) {
                fprintf(stderr, "pp: write failed on %s\n", outp); goto fail_table;
            }
            written += w.coded_len[s];
        }
        bi += (uint32_t)slots;
    }

    if (tail) {                       /* trailing bytes that do not fill a sample */
        uint8_t tbuf[8];
        if (fread(tbuf, 1, tail, fi) != tail) { fprintf(stderr, "pp: short read on tail\n"); goto fail_table; }
        crc = pp_crc32(crc, tbuf, tail);
        fwrite(tbuf, 1, tail, fo);
        written += tail;
    }

    /* patch CRC + size table */
    put_u32(hdr + 16, crc);
    if (fseek(fo, 0, SEEK_SET) != 0) { fprintf(stderr, "pp: output not seekable\n"); goto fail_table; }
    fwrite(hdr, 1, HDR_SIZE, fo);
    if (nblocks) fwrite(table, sizeof(uint32_t), nblocks, fo);
    double t1 = now_ms();

    if (fclose(fo) != 0) { fprintf(stderr, "pp: write error on %s\n", outp); free(table); fclose(fi); wave_free(&w); return 1; }
    fclose(fi);
    free(table);
    wave_free(&w);

    if (!quiet) {
        char extra[96];
        snprintf(extra, sizeof extra, " | codec=%s blocks=%u threads=%d",
                 codec == CODEC_TS ? "ts" : "lz", nblocks, nthreads);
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

/* ---------------- decompress ---------------- */

static int cmd_decompress(const char *inp, const char *outp, int nthreads, int quiet) {
    FILE *fi = fopen(inp, "rb");
    if (!fi) { fprintf(stderr, "pp: cannot open %s\n", inp); return 1; }

    uint8_t hdr[HDR_SIZE];
    if (fread(hdr, 1, HDR_SIZE, fi) != HDR_SIZE || get_u32(hdr) != PP_MAGIC || hdr[4] != PP_VERSION) {
        fprintf(stderr, "pp: %s is not a PPMO v1 file\n", inp);
        fclose(fi); return 1;
    }
    int codec = hdr[5];
    uint64_t orig = get_u64(hdr + 8);
    uint32_t crc_expect = get_u32(hdr + 16);
    uint32_t block_bytes = get_u32(hdr + 20);
    uint32_t nblocks = get_u32(hdr + 24);
    uint32_t tail = get_u32(hdr + 28);

    if ((codec != CODEC_TS && codec != CODEC_LZ) || block_bytes == 0 ||
        block_bytes > 64u * 1024 * 1024 || tail > 8 || tail > orig) {
        fprintf(stderr, "pp: corrupt header in %s\n", inp);
        fclose(fi); return 1;
    }
    uint64_t usable = orig - tail;
    if ((uint64_t)nblocks * block_bytes < usable ||
        (nblocks && (uint64_t)(nblocks - 1) * block_bytes >= usable)) {
        fprintf(stderr, "pp: header block count inconsistent with size\n");
        fclose(fi); return 1;
    }

    uint32_t *table = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    if (!table) { fclose(fi); return 1; }
    if (nblocks && fread(table, sizeof(uint32_t), nblocks, fi) != nblocks) {
        fprintf(stderr, "pp: truncated size table in %s\n", inp);
        free(table); fclose(fi); return 1;
    }

    wave_t w;
    if (wave_alloc(&w, codec, nthreads, block_bytes) != 0) {
        fprintf(stderr, "pp: out of memory for wave buffers\n");
        free(table); fclose(fi); return 1;
    }
    for (uint32_t i = 0; i < nblocks; i++) {
        if (table[i] > w.slot_cap) {
            fprintf(stderr, "pp: corrupt size table in %s\n", inp);
            wave_free(&w); free(table); fclose(fi); return 1;
        }
    }

    FILE *fo = fopen(outp, "wb");
    if (!fo) { fprintf(stderr, "pp: cannot write %s\n", outp); wave_free(&w); free(table); fclose(fi); return 1; }

    double t0 = now_ms();
    uint32_t crc = 0;
    uint32_t bi = 0;
    int failed = 0;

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
            crc = pp_crc32_combine(crc, w.crc[s], w.plain_len[s]);
            if (fwrite(slot_plain(&w, s), 1, w.plain_len[s], fo) != w.plain_len[s]) {
                fprintf(stderr, "pp: write failed on %s\n", outp);
                failed = 1; break;
            }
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
            fwrite(tbuf, 1, tail, fo);
        }
    }
    double t1 = now_ms();

    if (!failed && crc != crc_expect) {
        fprintf(stderr, "pp: CRC mismatch, output discarded\n");
        failed = 1;
    }
    if (fclose(fo) != 0) { fprintf(stderr, "pp: write error on %s\n", outp); failed = 1; }
    fclose(fi);
    wave_free(&w);
    free(table);

    if (failed) { remove(outp); return 1; }

    if (!quiet) {
        char extra[64];
        snprintf(extra, sizeof extra, " | CRC OK threads=%d", nthreads);
        report("d", inp, outp, orig, orig, t1 - t0, extra);
    }
    return 0;
}

/* ---------------- main ---------------- */

static void usage(void) {
    fprintf(stderr,
        "pied-piper (pp) — lossless middle-out block-parallel compressor\n"
        "usage: pp c [-k ts|lz] [-t threads] [-q] <in> <out>   compress\n"
        "       pp d [-t threads] [-q] <in> <out>              decompress\n"
        "  -k   codec: ts = float64 time-series (delta/XOR), lz = general bytes (default)\n"
        "  -t   worker threads (default: online CPU count, max %d)\n"
        "  -q   quiet\n"
        "streaming: peak RAM is O(threads x block size), independent of file size.\n"
        "honesty note: no universal ratio is claimed or possible (pigeonhole).\n"
        "already-compressed input (mp4, jpeg, zip) stays at ~1.0x by information theory.\n",
        MAX_THREADS);
}

int main(int argc, char **argv) {
    pp_crc32_init_table(); /* before worker threads (avoid racy lazy init) */
    lz_init();
    if (argc < 2) { usage(); return 2; }
    const char *mode = argv[1];
    int codec = CODEC_LZ;
    int nthreads = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (nthreads < 1) nthreads = 1;
    if (nthreads > MAX_THREADS) nthreads = MAX_THREADS;
    int quiet = 0;

    int ai = 2;
    while (ai < argc && argv[ai][0] == '-') {
        if (strcmp(argv[ai], "-k") == 0 && ai + 1 < argc) {
            codec = strcmp(argv[ai + 1], "ts") == 0 ? CODEC_TS : CODEC_LZ;
            ai += 2;
        } else if (strcmp(argv[ai], "-t") == 0 && ai + 1 < argc) {
            nthreads = atoi(argv[ai + 1]);
            if (nthreads < 1) nthreads = 1;
            if (nthreads > MAX_THREADS) nthreads = MAX_THREADS;
            ai += 2;
        } else if (strcmp(argv[ai], "-q") == 0) {
            quiet = 1; ai++;
        } else { usage(); return 2; }
    }
    if (ai + 2 != argc) { usage(); return 2; }

    if (strcmp(mode, "c") == 0)
        return cmd_compress(argv[ai], argv[ai + 1], codec, nthreads, quiet);
    if (strcmp(mode, "d") == 0)
        return cmd_decompress(argv[ai], argv[ai + 1], nthreads, quiet);
    usage();
    return 2;
}
