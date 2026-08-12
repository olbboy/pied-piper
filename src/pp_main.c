/* pp_main.c — pied-piper CLI: container format + middle-out block-parallel pipeline.
 *
 * "Middle-out", honestly defined: every block is compressed with zero context
 * from its neighbours, so compression AND decompression can start at any block
 * boundary — in the middle, at both ends, everywhere at once. This buys
 * multi-core throughput and random-access decode; it costs a little ratio
 * (no cross-block matches). That trade-off is the product.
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

#include "crc32.h"
#include "codec_ts.h"
#include "codec_lz.h"

#define PP_MAGIC   0x4F4D5050u /* "PPMO" */
#define PP_VERSION 1
#define CODEC_TS   1
#define CODEC_LZ   2

#define TS_BLOCK_BYTES (512u * 1024u)  /* 64Ki f64 samples */
#define LZ_BLOCK_BYTES (1024u * 1024u)

typedef struct {
    int codec;
    const uint8_t *in;       /* original data (compress) or payload base (decompress) */
    uint8_t *out;            /* decompress target */
    uint32_t block_bytes;
    uint32_t nblocks;
    uint64_t usable;         /* bytes covered by blocks */
    /* compress side */
    uint8_t **cbuf;
    uint32_t *csize;
    uint32_t *bcrc;          /* per-block CRC of ORIGINAL bytes (both directions) */
    /* decompress side */
    const uint32_t *dsize;
    uint64_t *doffset;       /* payload offset per block */
    int nthreads;
    int error;               /* sticky, set by any worker */
} job_t;

static double now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

static uint64_t block_size_at(const job_t *j, uint32_t i) {
    uint64_t start = (uint64_t)i * j->block_bytes;
    uint64_t left = j->usable - start;
    return left < j->block_bytes ? left : j->block_bytes;
}

/* ---------------- workers ---------------- */

typedef struct { job_t *job; int tid; } warg_t;

static void *compress_worker(void *p) {
    warg_t *a = p; job_t *j = a->job;
    for (uint32_t i = a->tid; i < j->nblocks; i += j->nthreads) {
        uint64_t bsz = block_size_at(j, i);
        const uint8_t *src = j->in + (uint64_t)i * j->block_bytes;
        j->bcrc[i] = pp_crc32(0, src, bsz);
        size_t r;
        if (j->codec == CODEC_TS) {
            size_t nsamp = bsz / 8;
            size_t cap = ts_max_comp_size(nsamp);
            j->cbuf[i] = malloc(cap);
            if (!j->cbuf[i]) { j->error = 1; return NULL; }
            r = ts_encode_f64((const double *)src, nsamp, j->cbuf[i], cap);
        } else {
            size_t cap = lz_max_comp_size(bsz);
            j->cbuf[i] = malloc(cap);
            if (!j->cbuf[i]) { j->error = 1; return NULL; }
            r = lz_encode(src, bsz, j->cbuf[i], cap);
        }
        if (r == 0 && bsz > 0) { j->error = 1; return NULL; }
        j->csize[i] = (uint32_t)r;
    }
    return NULL;
}

static void *decompress_worker(void *p) {
    warg_t *a = p; job_t *j = a->job;
    for (uint32_t i = a->tid; i < j->nblocks; i += j->nthreads) {
        uint64_t bsz = block_size_at(j, i);
        uint8_t *dst = j->out + (uint64_t)i * j->block_bytes;
        const uint8_t *src = j->in + j->doffset[i];
        int rc;
        if (j->codec == CODEC_TS)
            rc = ts_decode_f64(src, j->dsize[i], (double *)dst, bsz / 8);
        else
            rc = lz_decode(src, j->dsize[i], dst, bsz);
        if (rc != 0) { j->error = 1; return NULL; }
        j->bcrc[i] = pp_crc32(0, dst, bsz);
    }
    return NULL;
}

static int run_workers(job_t *j, void *(*fn)(void *)) {
    pthread_t th[64];
    warg_t args[64];
    int n = j->nthreads;
    for (int t = 0; t < n; t++) {
        args[t].job = j; args[t].tid = t;
        if (pthread_create(&th[t], NULL, fn, &args[t]) != 0) { n = t; break; }
    }
    for (int t = 0; t < n; t++) pthread_join(th[t], NULL);
    return j->error ? -1 : 0;
}

/* ---------------- file I/O helpers ---------------- */

static uint8_t *read_file(const char *path, uint64_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "pp: cannot open %s\n", path); return NULL; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    uint8_t *buf = malloc(sz ? (size_t)sz : 1);
    if (!buf) { fclose(f); return NULL; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "pp: short read on %s\n", path);
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    *out_len = (uint64_t)sz;
    return buf;
}

static void put_u32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put_u64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint32_t get_u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t get_u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

#define HDR_SIZE 32

/* fold per-block CRCs (parallel) + raw tail into the stream CRC */
static uint32_t combine_crc(const job_t *j, const uint8_t *tail_ptr, uint32_t tail) {
    uint32_t crc = 0;
    for (uint32_t i = 0; i < j->nblocks; i++)
        crc = pp_crc32_combine(crc, j->bcrc[i], block_size_at(j, i));
    if (tail) crc = pp_crc32(crc, tail_ptr, tail);
    return crc;
}

/* ---------------- compress ---------------- */

static int cmd_compress(const char *inp, const char *outp, int codec, int nthreads, int quiet) {
    uint64_t orig = 0;
    uint8_t *data = read_file(inp, &orig);
    if (!data) return 1;

    uint32_t block_bytes = codec == CODEC_TS ? TS_BLOCK_BYTES : LZ_BLOCK_BYTES;
    uint32_t tail = codec == CODEC_TS ? (uint32_t)(orig % 8) : 0;
    uint64_t usable = orig - tail;
    uint32_t nblocks = (uint32_t)((usable + block_bytes - 1) / block_bytes);

    job_t j = {0};
    j.codec = codec; j.in = data; j.block_bytes = block_bytes;
    j.nblocks = nblocks; j.usable = usable;
    j.cbuf = calloc(nblocks ? nblocks : 1, sizeof(uint8_t *));
    j.csize = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    j.bcrc = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    j.nthreads = nthreads > (int)nblocks && nblocks > 0 ? (int)nblocks : nthreads;
    if (j.nthreads < 1) j.nthreads = 1;
    if (!j.cbuf || !j.csize || !j.bcrc) { free(data); return 1; }

    double t0 = now_ms();
    if (nblocks > 0 && run_workers(&j, compress_worker) != 0) {
        fprintf(stderr, "pp: compression failed\n");
        return 1;
    }
    uint32_t crc = combine_crc(&j, data + usable, tail);
    double t1 = now_ms();

    FILE *f = fopen(outp, "wb");
    if (!f) { fprintf(stderr, "pp: cannot write %s\n", outp); return 1; }
    uint8_t hdr[HDR_SIZE];
    put_u32(hdr + 0, PP_MAGIC);
    hdr[4] = PP_VERSION; hdr[5] = (uint8_t)codec; hdr[6] = 0; hdr[7] = 0;
    put_u64(hdr + 8, orig);
    put_u32(hdr + 16, crc);
    put_u32(hdr + 20, block_bytes);
    put_u32(hdr + 24, nblocks);
    put_u32(hdr + 28, tail);
    fwrite(hdr, 1, HDR_SIZE, f);
    for (uint32_t i = 0; i < nblocks; i++) fwrite(&j.csize[i], 4, 1, f);
    uint64_t total = HDR_SIZE + 4ull * nblocks + tail;
    for (uint32_t i = 0; i < nblocks; i++) {
        fwrite(j.cbuf[i], 1, j.csize[i], f);
        total += j.csize[i];
        free(j.cbuf[i]);
    }
    if (tail) fwrite(data + usable, 1, tail, f);
    fclose(f);

    if (!quiet) {
        double secs = (t1 - t0) / 1000.0;
        fprintf(stderr,
            "pp: %s -> %s | codec=%s blocks=%u threads=%d\n"
            "pp: %llu -> %llu bytes  ratio=%.3fx  %.1f MB/s  %.1f ms\n",
            inp, outp, codec == CODEC_TS ? "ts" : "lz", nblocks, j.nthreads,
            (unsigned long long)orig, (unsigned long long)total,
            total ? (double)orig / (double)total : 0.0,
            secs > 0 ? orig / 1e6 / secs : 0.0, t1 - t0);
    }
    free(j.cbuf); free(j.csize); free(j.bcrc); free(data);
    return 0;
}

/* ---------------- decompress ---------------- */

static int cmd_decompress(const char *inp, const char *outp, int nthreads, int quiet) {
    uint64_t flen = 0;
    uint8_t *file = read_file(inp, &flen);
    if (!file) return 1;
    if (flen < HDR_SIZE || get_u32(file) != PP_MAGIC || file[4] != PP_VERSION) {
        fprintf(stderr, "pp: %s is not a PPMO v1 file\n", inp);
        free(file); return 1;
    }
    int codec = file[5];
    uint64_t orig = get_u64(file + 8);
    uint32_t crc_expect = get_u32(file + 16);
    uint32_t block_bytes = get_u32(file + 20);
    uint32_t nblocks = get_u32(file + 24);
    uint32_t tail = get_u32(file + 28);
    uint64_t usable = orig - tail;

    if ((codec != CODEC_TS && codec != CODEC_LZ) || block_bytes == 0 ||
        HDR_SIZE + 4ull * nblocks > flen) {
        fprintf(stderr, "pp: corrupt header in %s\n", inp);
        free(file); return 1;
    }

    const uint32_t *sizes = (const uint32_t *)(file + HDR_SIZE);
    uint64_t *offs = malloc((nblocks ? nblocks : 1) * sizeof(uint64_t));
    uint64_t off = HDR_SIZE + 4ull * nblocks;
    for (uint32_t i = 0; i < nblocks; i++) { offs[i] = off; off += sizes[i]; }
    if (off + tail > flen) {
        fprintf(stderr, "pp: truncated payload in %s\n", inp);
        free(offs); free(file); return 1;
    }

    uint8_t *out = malloc(orig ? orig : 1);
    if (!out) { free(offs); free(file); return 1; }

    job_t j = {0};
    j.codec = codec; j.in = file; j.out = out;
    j.block_bytes = block_bytes; j.nblocks = nblocks; j.usable = usable;
    j.dsize = sizes; j.doffset = offs;
    j.bcrc = calloc(nblocks ? nblocks : 1, sizeof(uint32_t));
    if (!j.bcrc) { free(out); free(offs); free(file); return 1; }
    j.nthreads = nthreads > (int)nblocks && nblocks > 0 ? (int)nblocks : nthreads;
    if (j.nthreads < 1) j.nthreads = 1;

    double t0 = now_ms();
    if (nblocks > 0 && run_workers(&j, decompress_worker) != 0) {
        fprintf(stderr, "pp: decompression failed (corrupt stream)\n");
        return 1;
    }
    if (tail) memcpy(out + usable, file + off, tail);
    uint32_t crc = combine_crc(&j, out + usable, tail);
    double t1 = now_ms();

    if (crc != crc_expect) {
        fprintf(stderr, "pp: CRC mismatch — refusing to write output\n");
        free(out); free(offs); free(j.bcrc); free(file); return 1;
    }

    FILE *f = fopen(outp, "wb");
    if (!f) { fprintf(stderr, "pp: cannot write %s\n", outp); return 1; }
    fwrite(out, 1, orig, f);
    fclose(f);

    if (!quiet) {
        double secs = (t1 - t0) / 1000.0;
        fprintf(stderr, "pp: %s -> %s | %llu bytes, CRC OK, %.1f MB/s, %.1f ms\n",
            inp, outp, (unsigned long long)orig,
            secs > 0 ? orig / 1e6 / secs : 0.0, t1 - t0);
    }
    free(out); free(offs); free(j.bcrc); free(file);
    return 0;
}

/* ---------------- main ---------------- */

static void usage(void) {
    fprintf(stderr,
        "pied-piper (pp) — lossless middle-out block-parallel compressor\n"
        "usage: pp c [-k ts|lz] [-t threads] [-q] <in> <out>   compress\n"
        "       pp d [-t threads] [-q] <in> <out>              decompress\n"
        "  -k   codec: ts = float64 time-series (XOR), lz = general bytes (default)\n"
        "  -t   worker threads (default: online CPU count)\n"
        "  -q   quiet\n"
        "honesty note: no universal ratio is claimed or possible (pigeonhole).\n");
}

int main(int argc, char **argv) {
    pp_crc32_init_table(); /* before worker threads (avoid racy lazy init) */
    if (argc < 2) { usage(); return 2; }
    const char *mode = argv[1];
    int codec = CODEC_LZ;
    int nthreads = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (nthreads < 1) nthreads = 1;
    if (nthreads > 64) nthreads = 64;
    int quiet = 0;

    int ai = 2;
    while (ai < argc && argv[ai][0] == '-') {
        if (strcmp(argv[ai], "-k") == 0 && ai + 1 < argc) {
            codec = strcmp(argv[ai + 1], "ts") == 0 ? CODEC_TS : CODEC_LZ;
            ai += 2;
        } else if (strcmp(argv[ai], "-t") == 0 && ai + 1 < argc) {
            nthreads = atoi(argv[ai + 1]);
            if (nthreads < 1) nthreads = 1;
            if (nthreads > 64) nthreads = 64;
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
