/* fuzz-decode.c — hands damaged version 3 blocks to the decoder.
 *
 * usage: fuzz-decode <rounds> <ts|ts1|mixed|lz|mp3|zip|WxH> <file> [<codec> <file> ...]
 *
 * ts1 is ts without -x, behind the same method byte; mixed is ts with -x, told
 * that the numbers are one column. For each file: the block must round-trip, and
 * then `rounds` damaged copies of it (flipped bits, cut ends, random stretches, a
 * wrong method byte) must each come back as an error or as some output of the
 * right length. Which of the two
 * is the CRC's business; what this looks for is a crash, a hang, or a read or
 * write outside a buffer, so build it with -fsanitize=address,undefined. Every
 * buffer is allocated at its exact size for the same reason. */
#include "../src/block_max.h"
#include "../src/codec_ts.h"
#include "../src/ts_table.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rng = 2463534242u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    int rounds = atoi(argv[1]), refused = 0, total = 0;
    lz_init(); vid_init(); bm_init();
    for (int a = 2; a + 1 < argc; a += 2) {
        const char *k = argv[a];
        vid_geom_t g = {0, 0, 0, 0};
        int codec = !strcmp(k, "ts") || !strcmp(k, "ts1") || !strcmp(k, "mixed") ? CODEC_TS : !strcmp(k, "lz") ? CODEC_LZ
                  : !strcmp(k, "mp3") ? CODEC_MP3 : !strcmp(k, "zip") ? CODEC_ZIP : CODEC_VID;
        FILE *f = fopen(argv[a + 1], "rb");
        if (!f) { perror(argv[a + 1]); return 2; }
        fseek(f, 0, SEEK_END);
        size_t n = (size_t)ftell(f);
        rewind(f);
        size_t fb = 0;
        if (codec == CODEC_VID) {                 /* headerless 4:2:0 */
            if (sscanf(k, "%dx%d", &g.w, &g.h) != 2) return 2;
            g.cw = (g.w + 1) / 2; g.ch = (g.h + 1) / 2;
            fb = vid_frame_bytes(&g);
            n -= n % fb;
        }
        if (codec == CODEC_TS) n -= n % 8;
        uint8_t *in = malloc(n), *enc = malloc(n * 2 + 300), *out = malloc(n);
        if (!in || !enc || !out || fread(in, 1, n, f) != n) return 2;
        fclose(f);
        vid_scratch_t vs;
        if (codec == CODEC_VID && vid_scratch_init(&vs, n, fb, 0)) return 2;
        size_t c;
        tst_part_t all = {(const double *)(void *)in, n / 8};
        int cols = codec == CODEC_TS && strcmp(k, "mixed") ? tst_columns(&all, 1) : 1;
        if (!strcmp(k, "ts1")) {
            enc[0] = 1;
            c = 1 + ts_encode_rows((const double *)(void *)in, n / 8, cols, enc + 1, n * 2 + 299, 1);
        } else c = bm_encode(codec, in, n, &g, &vs, cols, enc, n + 1, 1);
        if (codec == CODEC_VID) vid_scratch_free(&vs);
        if (!c || bm_decode(codec, enc, c, out, n, &g, 1) || memcmp(in, out, n)) {
            fprintf(stderr, "FAIL: %s does not round-trip\n", argv[a + 1]);
            return 1;
        }
        printf("  %s: method %d, %d column%s, %zu -> %zu\n", argv[a + 1], enc[0], cols, cols > 1 ? "s" : "", n, c);
        for (int r = 0; r < rounds; r++) {
            size_t len = c;
            if (r % 4 == 1) len = rnd() % c;
            uint8_t *bad = malloc(len ? len : 1);
            if (!bad) return 2;
            memcpy(bad, enc, len);
            if (r % 4 == 0 && c > 1) bad[1 + rnd() % (c - 1)] ^= (uint8_t)(1u << (rnd() & 7));
            if (r % 4 == 2 && c > 1) {
                size_t at = 1 + rnd() % (c - 1), m = 1 + rnd() % 64;
                for (size_t i = at; i < len && i < at + m; i++) bad[i] = (uint8_t)rnd();
            }
            /* early bytes steer the most, so aim there too */
            if (r % 4 == 3) bad[rnd() % (len < 24 ? len : 24)] = r % 8 == 3 ? (uint8_t)(rnd() % 9) : (uint8_t)rnd();
            refused += bm_decode(codec, bad, len, out, n, &g, 1) != 0;
            total++;
            free(bad);
        }
        free(in); free(enc); free(out);
    }
    printf("fuzz: %d damaged blocks, %d refused outright, no crash\n", total, refused);
    return 0;
}
