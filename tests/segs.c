/* segs.c — the text model of codec_cm on made-up parts full of long repeats,
 * read back into memory that holds anything but the answer: a decoder that looks
 * at a byte before it is there gives itself away. Run by test-pack.sh. */
#include "../src/codec_cm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed;
static size_t below(size_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

int main(void) {
    enum { N = 40000, ROUNDS = 60 };
    static const char *kind[3] = {"abc <>\"=/x", "<a b=\"1\"> </a>", "\0\1\2xyz<>\"q"};
    static const int stride[6] = {4, 4, 4, 4, 31, 961};
    static uint8_t in[N], enc[N * 2];
    int bad = 0;
    for (uint32_t t = 0; t < ROUNDS; t++) {
        cmc_seg_t s[40];
        size_t ns = 0, i = 0;
        seed = t * 77777;
        while (i < N) {
            size_t l = below(below(4) ? 200 : 9000) + 1;
            if (i > 200 && below(3)) for (size_t d = below(below(2) ? i : 200) + 1; l-- && i < N; i++) in[i] = in[i - d];
            else for (l %= 60; l-- && i < N; i++) in[i] = (uint8_t)kind[t % 3][below(10)];
        }
        for (i = 0; i < N; i += s[ns++].len) {
            size_t l = below(6000) + 1, k = below(6);
            s[ns] = (cmc_seg_t){ns == 39 || l > N - i ? N - i : l, stride[k], k == 3 ? CMC_DATA : 1};
        }
        int how = CMC_JUMP | (t & 1 ? CMC_XML : 0);
        size_t nd = t & 2 ? 300 : 0, n = cmc_encode_segs(how, N, in, nd, in, N, s, ns, enc, sizeof enc);
        uint8_t *out = malloc(N);
        if (!out) return 2;
        memset(out, 0xA5, N);
        if (!n || cmc_decode_segs(how, N, in, nd, enc, n, s, ns, out, N) || memcmp(in, out, N)) bad++;
        /* and what would take longer than allowed is refused by both */
        if (cmc_encode_segs(how, 500, in, nd, in, N, s, ns, enc, sizeof enc)) bad++;
        free(out);
    }
    printf("   %d rounds, %d bad\n", (int)ROUNDS, bad);
    return bad != 0;
}
