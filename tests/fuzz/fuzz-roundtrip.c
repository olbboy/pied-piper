/* fuzz-roundtrip.c — libFuzzer entry for the promise itself: whatever goes in
 * comes back, through every encoder. Input: selector, width, height, data. */
#include "../../src/block_max.h"
#include "../../src/codec_ts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lz_scratch_t lz;

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    lz_init(); vid_init(); bm_init();
    return lz_scratch_init(&lz, 1 << 20);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 4) return 0;
    int sel = data[0] % 7;
    vid_geom_t g = {data[1] % 40 + 1, data[2] % 40 + 1, 0, 0};
    if (data[0] & 128) { g.cw = (g.w + 1) / 2; g.ch = (g.h + 1) / 2; }
    int cols = data[1] % 20 + 1;                /* of ts, any number will do */
    data += 3; size -= 3;
    size_t fb = vid_frame_bytes(&g), n = size;
    if (sel == 0 || sel == 3) n -= n % 8;
    if (sel == 2 || sel == 5) n -= n % fb;
    if (n == 0) return 0;
    size_t cap = ts_max_comp_size(n / 8 + 1) + lz_max_comp_size(n) + vid_max_comp_size(n), c = 0;
    uint8_t *in = malloc(n), *enc = malloc(cap), *out = malloc(n);
    memcpy(in, data, n);
    vid_scratch_t vs;
    if ((sel == 2 || sel == 5) && vid_scratch_init(&vs, n, fb, n == fb)) abort();
    static const int codec[] = {0, 0, 0, CODEC_TS, CODEC_LZ, CODEC_VID, CODEC_MP3};
    if (sel == 0) c = ts_encode_rows((const double *)(void *)in, n / 8, cols, enc, cap, 1);
    if (sel == 1) c = lz_encode(&lz, in, n, enc, cap);
    if (sel == 2) c = vid_encode(&vs, in, n, &g, enc, cap);
    if (sel >= 3) c = bm_encode(codec[sel], in, n, &g, &vs, cols, enc, n + 1, 1);
    if (sel == 2 || sel == 5) vid_scratch_free(&vs);
    uint8_t *tight = malloc(c ? c : 1);
    memcpy(tight, enc, c);
    int rc = sel == 0 ? ts_decode_f64(tight, c, (double *)(void *)out, n / 8)
           : sel == 1 ? lz_decode(tight, c, out, n)
           : sel == 2 ? vid_decode(tight, c, out, n, &g)
                      : bm_decode(codec[sel], tight, c, out, n, &g, 1);
    if (!c || rc || memcmp(in, out, n)) {
        fprintf(stderr, "codec %d does not round-trip %zu bytes\n", sel, n);
        abort();
    }
    free(in); free(enc); free(out); free(tight);
    return 0;
}
