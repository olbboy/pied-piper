/* verify-roundtrip.c - does a deflate stream survive parse and rebuild exactly?
 *
 * This directory holds a MEASURED NEGATIVE RESULT, kept because the measurement
 * is the useful part and because someone will otherwise try the same thing.
 *
 * The idea under test: a zip cannot be compressed (every tool lands on ~1.0x)
 * because deflate already entropy-coded it, but unwrapping the deflate streams
 * exposes the real data, which compresses. On a 7.5 MB docx archive that path
 * is worth 1.72x. To stay lossless the original deflate bytes must come back
 * exactly. Two ways to manage that were measured here.
 *
 *   Reproduce the encoder. Store "zlib level 6" and re-run it. Measured across
 *   240 streams in three real archives, every zlib level and strategy
 *   reproduced 2 of them. Real files come from encoders that are not zlib.
 *
 *   Transcode the stream. Keep deflate's own parse and recode its tokens with
 *   a stronger entropy coder. Exact by construction, and this program shows the
 *   parser handles real archives: 243 of 243 streams rebuilt byte for byte.
 *   But deflate's per-block Huffman tables are already fitted to each block,
 *   so a context-modelled range coder over the same tokens is worth 1.010x.
 *
 * Storing whole tokens therefore costs about what it saves, and the 1.72x would
 * need BOTH the tokens (7.4 MB) and the recompressed content (4.3 MB), which is
 * more than the 7.4 MB archive it started from.
 *
 * That closes these two routes, not the problem. A third one works: predict the
 * encoder and store only where it mispredicts. Measured with preflate-rs, the
 * corrections cost 2-12% of the deflate size, even for encoders zlib never
 * reproduced, and the net gain was 1.17x or better. Not implemented here; see
 * "Dữ liệu đã nén sẵn" in docs/pied-piper-compressor.md.
 *
 * Of the 1.72x, a 1.18x share is simply a 64 MB window against pp's 1 MB block,
 * which is the block-independence trade-off, not a deflate question.
 *
 * Build: cc -O2 -std=c99 -I. -o verify verify-roundtrip.c
 * Walks a zip via its central directory, because local headers carry csize=0
 * whenever a data descriptor is used. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "deflate_tokens.h"

static uint32_t rd32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static uint16_t rd16(const uint8_t *p){return (uint16_t)(p[0]|(p[1]<<8));}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 1; }
    fseek(f, 0, SEEK_END); long fsz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)fsz);
    if (fread(buf, 1, (size_t)fsz, f) != (size_t)fsz) return 1;
    fclose(f);

    /* end of central directory: scan back over the comment field */
    long eo = -1;
    for (long i = fsz - 22; i >= 0 && i > fsz - 70000; i--)
        if (memcmp(buf + i, "PK\x05\x06", 4) == 0) { eo = i; break; }
    if (eo < 0) { printf("%s: no EOCD\n", argv[1]); return 1; }
    uint32_t cdoff = rd32(buf + eo + 16);
    uint16_t nent  = rd16(buf + eo + 10);

    size_t p = cdoff, ok = 0, bad = 0, skip = 0;
    uint64_t bok = 0, bbad = 0, toks = 0;
    for (uint16_t i = 0; i < nent && p + 46 <= (size_t)fsz; i++) {
        if (memcmp(buf + p, "PK\x01\x02", 4) != 0) break;
        uint16_t method = rd16(buf + p + 10);
        uint32_t csize  = rd32(buf + p + 20);
        uint16_t nlen   = rd16(buf + p + 28);
        uint16_t elen   = rd16(buf + p + 30);
        uint16_t clen   = rd16(buf + p + 32);
        uint32_t lho    = rd32(buf + p + 42);
        p += 46 + nlen + elen + clen;

        if (method != 8 || csize == 0 || lho + 30 > (size_t)fsz) { skip++; continue; }
        uint16_t lnlen = rd16(buf + lho + 26), lelen = rd16(buf + lho + 28);
        size_t data = (size_t)lho + 30 + lnlen + lelen;
        if (data + csize > (size_t)fsz) { skip++; continue; }

        dfl_parse_t dp;
        if (dfl_parse(buf + data, csize, &dp) == 0) {
            uint8_t *re = malloc(csize + 64);
            size_t got = dfl_rebuild(&dp, buf + data, csize, re, csize + 64);
            if (got == csize && memcmp(re, buf + data, csize) == 0) { ok++; bok += csize; }
            else { bad++; bbad += csize; }
            toks += dp.ntoks;
            free(re);
        } else { bad++; bbad += csize; }
        dfl_parse_free(&dp);
    }
    double tot = (double)(bok + bbad);
    const char *nm = strrchr(argv[1],'/') ? strrchr(argv[1],'/')+1 : argv[1];
    printf("%-46.46s ok=%-4zu fail=%-3zu skip=%-3zu %6.2f%% byte đúng  %llu token\n",
           nm, ok, bad, skip, tot ? bok/tot*100 : 0.0, (unsigned long long)toks);
    free(buf);
    return 0;
}
