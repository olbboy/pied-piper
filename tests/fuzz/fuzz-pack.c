/* fuzz-pack.c — libFuzzer entry for the taking apart of JPEG, zip, gzip and PNG,
 * and the putting back together.
 *
 * The text model in between is slow and hides the plan from a fuzzer, so here it
 * is replaced by one that copies. The first byte says what the rest is:
 *   0      a file, which has to come back as it was
 *   even   a file whose compressed form gets damaged on the way
 *   odd    a compressed form, after three bytes of size
 * With PP_SEED_DIR set, the compressed form of each file is saved there, as a
 * starting point for the third kind. */
#include "../../src/codec_cm.h"
#include <string.h>
#include <stdio.h>

static size_t copy_encode(int how, size_t most, const uint8_t *dict, size_t nd, const uint8_t *in, size_t n,
                          const cmc_seg_t *seg, size_t nseg, uint8_t *out, size_t cap) {
    size_t sum = 0;
    (void)how; (void)most; (void)dict; (void)nd;
    for (size_t i = 0; i < nseg; i++) {
        if (seg[i].stride < 2 || seg[i].stride > CMC_MAX_STRIDE || seg[i].unit < 1 || seg[i].unit >= seg[i].stride) __builtin_trap();
        sum += seg[i].len;
    }
    if (sum != n) __builtin_trap();
    if (n > cap) return 0;
    memcpy(out, in, n);
    return n;
}
static int copy_decode(int how, size_t most, const uint8_t *dict, size_t nd, const uint8_t *in, size_t inlen,
                       const cmc_seg_t *seg, size_t nseg, uint8_t *out, size_t n) {
    (void)how; (void)most; (void)dict; (void)nd; (void)seg; (void)nseg;
    if (inlen != n) return -1;
    memcpy(out, in, n);
    return 0;
}
#define cmc_encode_segs copy_encode
#define cmc_decode_segs copy_decode
#include "../../src/codec_pack.c"

/* Both buffers are of their exact size, so that a byte too far is noticed. */
static int decode(const uint8_t *in, size_t c, uint8_t *out, size_t n) {
    uint8_t *tight = malloc(c ? c : 1);
    if (!tight) abort();
    memcpy(tight, in, c);
    int rc = pack_decode(tight, c, out, n);
    free(tight);
    return rc;
}

static void save(const uint8_t *enc, size_t c, size_t n) {
    static int count;
    const char *dir = getenv("PP_SEED_DIR");
    char name[512];
    if (!dir) return;
    snprintf(name, sizeof name, "%s/packed-%d", dir, count++);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    uint8_t h[4] = {1, (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16)};
    fwrite(h, 1, 4, f); fwrite(enc, 1, c, f);
    fclose(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 5) return 0;
    uint32_t how = data[0];
    if (how & 1) {
        size_t n = (size_t)(data[1] | data[2] << 8 | (data[3] & 1) << 16);
        uint8_t *out = malloc(n ? n : 1);
        if (out) decode(data + 4, size - 4, out, n);
        free(out);
        return 0;
    }
    const uint8_t *in = data + 1;
    size_t n = size - 1, cap = n * 3 + 65536;
    uint8_t *enc = malloc(cap), *out = malloc(n);
    if (!enc || !out) abort();
    size_t c = pack_encode(in, n, enc, cap, 1);
    if (!c) {                                        /* copied text may not fit; the real thing would */
        free(enc); free(out);
        return 0;
    }
    if (!how) {
        save(enc, c, n);
        if (decode(enc, c, out, n) || memcmp(in, out, n)) { fprintf(stderr, "came back different\n"); abort(); }
    } else {
        uint32_t r = how * 2654435761u;
        for (int i = 0; i < 1 + (int)(how >> 5); i++) {
            r = r * 1664525u + 1013904223u;
            enc[(r >> 8) % c] ^= (uint8_t)(1u << (r & 7));
        }
        decode(enc, c, out, n);
    }
    free(enc); free(out);
    return 0;
}
