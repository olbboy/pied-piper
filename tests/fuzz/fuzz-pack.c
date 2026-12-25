/* fuzz-pack.c — the taking apart of JPEG, zip, gzip and PNG, and the putting
 * back together, without the slow text model that stands between a fuzzer and
 * either of them.
 *
 * First byte even: the rest is a file. It must come back as it was.
 * First byte odd: what a decoder would have on its desk after the text model:
 * size of the block (3 bytes), of the plan (2) and of the text (2), then plan,
 * text and arithmetic code. Any answer will do, but no crash. */
#include "../../src/codec_pack.c"

static void ruin(const char *what) {
    (void)what;
    __builtin_trap();
}

static int rebuild(const uint8_t *plan, size_t np, const uint8_t *text, size_t nt,
                   const uint8_t *code, size_t nc, uint8_t *out, size_t n) {
    pk_t k;
    memset(&k, 0, sizeof k);
    k.budget = text_limit(n); k.total = n;
    if (k.budget > (size_t)4 << 20) k.budget = (size_t)4 << 20;
    k.pp = plan; k.pend = plan + np; k.tp = text; k.tend = text + nt;
    cm_dec_init(&k.ac, code, nc);
    int rc = put_together(&k, out, n, 0);
    if (!rc && (k.pp != k.pend || k.tp != k.tend)) rc = -1;
    free_pk(&k);
    return rc;
}

static void there_and_back(const uint8_t *in, size_t n) {
    pk_t k;
    memset(&k, 0, sizeof k);
    k.budget = text_limit(n); k.total = n;
    size_t cap = n * 2 + 65536;
    uint8_t *a = malloc(cap), *out = malloc(n ? n : 1);
    if (!a || !out) abort();
    cm_enc_init(&k.ac, a, cap);
    take_apart(&k, in, n, 0, plain);
    size_t na = cm_enc_flush(&k.ac);
    if (k.bad || k.plan.bad || k.text.bad || k.noise.bad) ruin("could not take it apart");
    /* the text model never sees noise, but the order is the same without it */
    if (!k.ac.overflow && !k.noise.n) {
        uint8_t *exact = malloc(na ? na : 1);
        if (!exact) abort();
        memcpy(exact, a, na);
        if (rebuild(k.plan.p, k.plan.n, k.text.p, k.text.n, exact, na, out, n) || memcmp(out, in, n)) ruin("came back different");
        free(exact);
    }
    free_pk(&k); free(a); free(out);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    if (!(data[0] & 1)) { there_and_back(data + 1, size - 1); return 0; }
    if (size < 8) return 0;
    size_t n = (size_t)(data[1] | data[2] << 8 | (data[3] & 1) << 16);
    size_t np = (size_t)(data[4] | data[5] << 8), nt = (size_t)(data[6] | data[7] << 8);
    data += 8; size -= 8;
    if (np > size) np = size;
    if (nt > size - np) nt = size - np;
    uint8_t *out = malloc(n ? n : 1);
    if (!out) return 0;
    rebuild(data, np, data + np, nt, data + np + nt, size - np - nt, out, n);
    free(out);
    return 0;
}

#ifdef MAKE_SEED
/* usage: <file> <out>: the second kind of input, from a real file */
#include <stdio.h>
int main(int argc, char **argv) {
    static uint8_t in[65535], a[1 << 20];
    FILE *f = argc == 3 ? fopen(argv[1], "rb") : NULL;
    if (!f) return 2;
    size_t n = fread(in, 1, sizeof in, f);
    fclose(f);
    pk_t k;
    memset(&k, 0, sizeof k);
    k.budget = text_limit(n); k.total = n;
    cm_enc_init(&k.ac, a, sizeof a);
    take_apart(&k, in, n, 0, plain);
    size_t na = cm_enc_flush(&k.ac);
    if (!k.pieces || k.noise.n || k.text.n > 65535 || k.plan.n > 65535) return 0;
    uint8_t h[8] = {1, (uint8_t)n, (uint8_t)(n >> 8), 0, (uint8_t)k.plan.n, (uint8_t)(k.plan.n >> 8),
                    (uint8_t)k.text.n, (uint8_t)(k.text.n >> 8)};
    f = fopen(argv[2], "wb");
    if (!f) return 2;
    fwrite(h, 1, 8, f); fwrite(k.plan.p, 1, k.plan.n, f); fwrite(k.text.p, 1, k.text.n, f); fwrite(a, 1, na, f);
    return fclose(f) ? 2 : 0;
}
#endif
