/* fuzz-block.c — libFuzzer entry for every block decoder.
 *
 * Input: selector, output length (u16), width, height, chroma, payload. The
 * payload and the output live in buffers of their exact size, so a single byte
 * read or written outside them stops the run. */
#include "../../src/block_max.h"
#include "../../src/codec_ts.h"
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc; (void)argv;
    lz_init(); vid_init(); bm_init();
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 6) return 0;
    int sel = data[0] % 7;
    size_t n = (size_t)data[1] | (size_t)data[2] << 8;
    vid_geom_t g = {data[3] % 80 + 1, data[4] % 80 + 1, 0, 0};
    if (data[5] & 1) g.cw = (g.w + 1) / 2;
    if (data[5] & 1) g.ch = (g.h + 1) / 2;
    if (data[5] & 2) { g.cw = g.w; g.ch = g.h; }
    if (sel == 4) n &= 1023;                /* slow under instrumentation */
    if (sel == 3) n &= 4095;                /* so is this, but ts_mix.c wants 128 rows */
    if (sel >= 5) n &= 2047;
    /* the lengths the container would let through */
    if (sel == 2 || sel == 5) n -= n % vid_frame_bytes(&g);
    if (sel == 0 || sel == 3) n -= n % 8;
    data += 6; size -= 6;
    uint8_t *in = malloc(size ? size : 1), *out = malloc(n ? n : 1);
    memcpy(in, data, size);
    switch (sel) {
    case 0: ts_decode_f64(in, size, (double *)(void *)out, n / 8); break;
    case 1: lz_decode(in, size, out, n); break;
    case 2: vid_decode(in, size, out, n, &g); break;
    case 3: bm_decode(CODEC_TS, in, size, out, n, &g, 1); break;
    case 4: bm_decode(CODEC_LZ, in, size, out, n, &g, 1); break;
    case 5: bm_decode(CODEC_VID, in, size, out, n, &g, 1); break;
    case 6: bm_decode(CODEC_MP3, in, size, out, n, &g, 1); break;
    }
    free(in); free(out);
    return 0;
}
