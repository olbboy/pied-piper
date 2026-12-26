/* codec_cm.c — see codec_cm.h.
 *
 * Block payload: u16 record length, then one arithmetic-coded stream, eight
 * decisions a byte, most significant bit first.
 */
#include "codec_cm.h"
#include "cm_avx2.h"
#include "cm_lines.h"
#include "cm_xml.h"
#include <stdlib.h>

#define NCTX   20                  /* hashed contexts */
#define NIN    (3 * NCTX + 3)      /* three views of each, two for repeats, a bias */
#define NIN8   ((NIN + 7) / 8 * 8)
#define NCTX8  ((NCTX + 7) / 8 * 8)
#define NSETS  6
#define MM_MIN 6                   /* bytes that must agree before a repeat counts */
#define MAX_MISSES 8               /* that a repeat may have, in text, and go on */
#define JUMP_AT 1600               /* a repeat this long is followed to its end in one go */
#define MAX_STRIDE 4096             /* that cmc_stride looks for */

typedef struct {
    cm_ac_t ac;
    cm_slot_t *slot;
    uint32_t   lines;              /* power of two */
    int32_t    trust[256];

    int32_t  w[NSETS][2048][NIN8];
    int32_t  wf[256][NSETS];
    cm_slot_t rep[2][64];          /* how often a repeat of this length goes on */
    cm_slot_t run[NCTX][256];      /* how often a context's last byte comes again */
    uint16_t apm[2][65536 / 16 * CM_APM_N];

    uint32_t  met[4096], round;    /* see apart */

    uint32_t *mtab;
    int       mbits;

    int   text;                    /* read stretches without a row length as XML */
    xml_t xml;

    int       jump;                /* repeats may be followed in one go */
    void    (*tell)(void *arg, size_t done);
    void     *arg;
    size_t    left;                /* bytes that may still be coded one by one */
    cm_slot_t size[64], lead[32 * 8];
} model_t;

static void model_free(model_t *m) {
    if (!m) return;
    free(m->slot); free(m->mtab); free(m);
}

static model_t *model_new(size_t n) {
    cm_init();
    model_t *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    /* sized by the block, which the decoder knows too: small inputs start fast */
    m->lines = 1u << 12;
    while (m->lines < 1u << 20 && m->lines < n) m->lines *= 2;
    m->mbits = 12;
    while (m->mbits < 20 && ((size_t)1 << m->mbits) < n) m->mbits++;
    m->slot = malloc((size_t)m->lines * 16 * sizeof(cm_slot_t));
    m->mtab = calloc((size_t)1 << m->mbits, sizeof(uint32_t));
    if (!m->slot || !m->mtab) { model_free(m); return NULL; }
    cm_slots_init(m->slot, (size_t)m->lines * 16);
    cm_slots_init(&m->rep[0][0], 2 * 64);
    cm_slots_init(&m->run[0][0], NCTX * 256);
    cm_slots_init(m->size, 64); cm_slots_init(m->lead, 32 * 8);
    for (int k = 0; k < 256; k++) m->trust[k] = (2 * k + 1) * 4096 / (2 * k + 4);
    for (int s = 0; s < NSETS; s++)
        for (int i = 0; i < 2048; i++)
            for (int k = 0; k < NIN; k++) m->w[s][i][k] = k < NCTX ? CM_W_ONE / 14 : 0;
    for (int i = 0; i < 256; i++)
        for (int s = 0; s < NSETS; s++) m->wf[i][s] = CM_W_ONE / NSETS;
    cm_apm_init(m->apm[0], 4096);
    cm_apm_init(m->apm[1], 4096);
    return m;
}

/* The distance at which bytes most often equal themselves: a record length, an
 * image row, a sample frame. Harmless when wrong, so a cheap look will do. */
int cmc_stride(const uint8_t *in, size_t n) {
    enum { WIN = 16384 };
    if (n < 1024) return 4;
    int maxs = n / 4 < MAX_STRIDE ? (int)(n / 4) : MAX_STRIDE;
    size_t at[3] = {(size_t)maxs, n / 2, n - WIN};
    uint32_t best = 0, sum = 0;
    int bs = 4;
    for (int s = 2; s <= maxs; s++) {
        uint32_t eq = 0;
        for (int k = 0; k < 3; k++) {
            size_t from = at[k] < (size_t)maxs || at[k] > n ? (size_t)maxs : at[k];
            size_t len = n - from < WIN ? n - from : WIN;
            const uint8_t *a = in + from, *b = a - s;
            for (size_t i = 0; i < len; i++) eq += a[i] == b[i];
        }
        sum += eq / 16;
        /* a multiple of the true length scores about the same: want a clear win */
        if (eq > best + best / 32) { best = eq; bs = s; }
    }
    return best > sum / (uint32_t)maxs * 16 * 5 / 4 ? bs : 4;
}

CM_INLINE int is_word(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 128;
}

static int jump_bit(model_t *m, cm_slot_t *s, int bit) {
    uint32_t p = *s >> 16;
    bit = cm_ac_code(&m->ac, bit, p < 256 ? 256 : p > 65280 ? 65280 : p);
    cm_slot_update(s, bit, 60);
    return bit;
}

/* How far a repeat goes on: the number of bits, the two behind the first, the rest. */
static size_t jump_size(model_t *m, size_t v) {
    uint32_t w = (uint32_t)v + 1, l = 31 - (uint32_t)__builtin_clz(w), n = 1, r = 1;
    for (int b = 4; b >= 0; b--) n = n * 2 + (uint32_t)jump_bit(m, &m->size[n], l >> b & 1);
    l = n & 31;
    for (uint32_t b = l; b-- > 0; )
        r = r * 2 + (uint32_t)(r < 4 ? jump_bit(m, &m->lead[l * 8 + r], w >> b & 1) : cm_ac_code(&m->ac, w >> b & 1, 32768));
    return (size_t)r - 1;
}

/* Where the contexts look for the bits of half a byte: the line of each, and what
 * byte it saw last, with a one in front, or 0; `seen` leads to how often that is right. */
typedef struct {
    cm_slot_t *line[NCTX8], *head[NCTX8];
    int32_t   byte[NCTX8], seen[NCTX8];
    int       apart;                                    /* no two share a line */
} say_t;

CM_INLINE void heads(say_t *y) {
    for (int k = 0; k < NCTX; k++) {
        uint32_t hd = y->head[k][0];
        int rc = (int)(hd >> 8 & 255);
        y->byte[k] = rc ? (int)(hd & 255) | 256 : 0;    /* 0 never fits */
        y->seen[k] = k * 256 + (rc > 31 ? 31 : rc) * 8;
    }
}

/* Two contexts may be sent to one line. Then what one of them learns is seen by
 * the next, and they cannot be taken eight at a time. */
CM_INLINE int apart(model_t *m, cm_slot_t *const *line) {
    const uint32_t now = ++m->round;
    int same = 0;
    for (int k = 0; k < NCTX; k++) {
        uint32_t *at = &m->met[(size_t)(line[k] - m->slot) / 16 % 4096];
        same |= *at == now;
        *at = now;
    }
    if (!same) return 1;
    for (int k = 1; k < NCTX; k++)
        for (int j = 0; j < k; j++) if (line[j] == line[k]) return 0;
    return 1;
}

#ifdef CM_AVX2
/* The views of all contexts; returns how many of contexts 2 to 7 know something. */
CM_V int ask_v(model_t *m, const say_t *y, int node, int b, int c0, int32_t *x) {
    int32_t st[NCTX8] = {0}, tr[NCTX8] = {0}, rs[NCTX8] = {0};
    cm_slot_t s[NCTX8] = {0};
    int sure = 0;
    for (int k = 0; k < NCTX; k++) {
        cm_slot_t v = y->line[k][node];
        s[k] = v; st[k] = cm_slot_st(v); tr[k] = m->trust[v & 255];
        rs[k] = cm_slot_st(m->run[0][y->seen[k] + b]);
    }
    for (int k = 2; k <= 7; k++) sure += (s[k] & 255) != 0;
    const __m256i zero = _mm256_setzero_si256();
    const __m128i by = _mm_cvtsi32_si128(b + 1), one = _mm_cvtsi32_si128(b);
    __m256i v1[3], v2[3];
    for (int j = 0; j < 3; j++) {
        const __m256i t = v_load(tr + 8 * j), p = _mm256_sub_epi32(_mm256_srli_epi32(v_load(s + 8 * j), 16), _mm256_set1_epi32(32768));
        v_store(x + 8 * j, v_div(_mm256_mullo_epi32(v_load(st + 8 * j), t), 12));
        v1[j] = v_div(_mm256_mullo_epi32(v_div(p, 6), t), 12);
        const __m256i rb = v_load(y->byte + 8 * j), r = v_load(rs + 8 * j);
        const __m256i fit = _mm256_cmpeq_epi32(_mm256_srl_epi32(rb, by), _mm256_set1_epi32(c0));
        const __m256i no = _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_srl_epi32(rb, one), _mm256_set1_epi32(1)), zero);
        v2[j] = _mm256_and_si256(fit, _mm256_sub_epi32(_mm256_xor_si256(r, no), no));
    }
    for (int j = 0; j < 3; j++) v_store(x + NCTX + 8 * j, v1[j]);
    for (int j = 0; j < 3; j++) v_store(x + 2 * NCTX + 8 * j, v2[j]);
    return sure;
}
CM_V void sum_v(const int32_t *x, int32_t *const *w, int32_t *o) {
    for (int s = 0; s < NSETS; s++) {
        __m256i a = _mm256_setzero_si256();
        for (int i = 0; i < NIN8; i += 8) a = _mm256_add_epi32(a, v_part(x + i, w[s] + i));
        o[s] = v_st(v_sum(a));
    }
}
CM_V void learn_v(model_t *m, say_t *y, int node, int b, int c0, int bit, int32_t *const *w, const int32_t *x, const int32_t *err) {
    for (int s = 0; s < NSETS; s++) if (!cm_idle(err[s])) v_train(w[s], x, NIN8, err[s]);
    cm_slot_t s[NCTX8] = {0};
    int32_t rate[NCTX8] = {0};
    for (int k = 0; k < NCTX; k++) { s[k] = y->line[k][node]; rate[k] = cm_rate_tab[s[k] & 1023]; }
    const __m256i late = _mm256_set1_epi32(30), first = _mm256_setr_epi32(250, 250, 250, 30, 30, 30, 30, 30);
    for (int j = 0; j < 3; j++) v_store(s + 8 * j, v_update(v_load(s + 8 * j), v_load(rate + 8 * j), bit, j ? late : first));
    for (int k = 0; k < NCTX; k++) y->line[k][node] = s[k];
    for (int k = 0; k < NCTX; k++)
        if (y->byte[k] >> (b + 1) == c0) cm_slot_update(&m->run[0][y->seen[k] + b], bit == (y->byte[k] >> b & 1), 1000);
}
#endif

CM_HOT
static int code_block(model_t *m, uint8_t *buf, size_t from, size_t n, int stride, int unit) {
    say_t y;
    memset(&y, 0, sizeof y);
    cm_slot_t **const line = y.line, **const head = y.head;
    const int fast = cm_avx2;
    uint32_t ctx[NCTX], word = 0, word1 = 0, num = 0;
    uint32_t mptr = 0, mlen = 0, word2 = 0;
    int misses = 0, again = 0, wrong = 0;
    const int dec = m->ac.dec, text = m->text && stride == 4 && unit == 1, data = m->text && stride == 4 && unit == CMC_DATA;
    if (data) unit = 1;
    xml_t *xml = &m->xml;

    for (size_t i = from; i < n; i++) {
        if (m->tell && i && i % 32768 == 0) m->tell(m->arg, i);
#define B(k) (i >= (size_t)(k) ? (uint32_t)buf[i - (size_t)(k)] : 0u)
        uint32_t c4 = B(1) | B(2) << 8 | B(3) << 16 | B(4) << 24;
        uint32_t c8 = B(5) | B(6) << 8 | B(7) << 16 | B(8) << 24;
        int c1 = (int)(c4 & 255);
        if (again) ;
        else if (is_word(c1)) word = (word + (uint32_t)(c1 >= 'A' && c1 <= 'Z' ? c1 + 32 : c1) + 1) * 0x2F0B4C47u;
        else if (word) { word2 = word1; word1 = word; word = 0; }
        if (m->text && i && !again) xml_step(xml, c1, (int)(c4 >> 8 & 255), (uint32_t)i);
        if (!again) num = c1 >= '0' && c1 <= '9' ? num + 1 : 0;
        uint32_t up = B(stride), upup = B(2 * stride), upl = B(stride + unit), upr = B(stride - unit);
        uint32_t col = (uint32_t)((i - from) % (size_t)stride);
        uint32_t left = B(unit), grad = left + up - upl;
        uint32_t c[NCTX] = {
            0, c4 & 0xFF, c4 & 0xFFFF, c4 & 0xFFFFFF, c4,
            c4 * 31 + (c8 & 0xFF) * 0x01000193u + 1, cm_hash(c4, c8 & 0xFFFF), cm_hash(c4, c8),
            word * 3 + (uint32_t)c1, cm_hash(word, word1), cm_hash(word, c4 & 0xFFFF) + 7,
            c4 & 0xFF00, c4 & 0xFFFF00, c4 & 0xF0F0F0F0u,
            up | left << 8, up | upup << 8 | (uint32_t)(num > 3 ? 3 : num) << 16, col | 1u << 31,
            (grad & 255) | up << 8, up | upl << 8 | upr << 16, col << 8 | left | 1u << 30,
        };
        if (text) {
            /* contexts that look for rows give way to those that know XML */
            uint32_t was = xml->above ? buf[xml->above] | (uint32_t)buf[xml->above + 1 < i ? xml->above + 1 : i - 1] << 8 | 1u << 16 : 0;
            c[14] = cm_hash(xml->key, xml->seen);
            c[15] = cm_hash(was, (uint32_t)(c1 | xml->kind << 8));
            c[16] = cm_hash(xml->key, was & 0xFFFF) + (uint32_t)c1;
            c[17] = cm_hash(xml->key + xml->last, xml->seen);
            c[18] = cm_hash(cm_hash(word, word1), word2);
            c[19] = cm_hash(xml->key, (uint32_t)(xml->pos < 40 ? xml->pos : 40)) + 1;
            col = (uint32_t)(xml->kind * 16 + (xml->pos < 15 ? xml->pos : 15));
            up = was & 255;
        } else if (data) col += 128;
        for (int k = 0; k < NCTX; k++) ctx[k] = cm_hash(c[k], (uint32_t)k * 0x3D4D51CBu + 1);

        /* the last place these MM_MIN bytes were seen, if they really agree; one
         * that was wrong of late is followed until there is a better */
        const int late = misses && mptr < i;
        if (!late && !(mlen && mptr < i)) mlen = 0;
        if (i >= MM_MIN) {
            uint32_t h = cm_hash(c4, c8 & 0xFFFF) >> (32 - m->mbits);
            if (late ? mlen < 8 : !mlen) {
                uint32_t q = m->mtab[h], l = 0;
                if (q && q < i)                    /* a jump of no bytes has been here already */
                    while (l < 400 && l < q && buf[q - 1 - l] == buf[i - 1 - l]) l++;
                if (l >= MM_MIN && (!late || l > mlen)) { mptr = q; mlen = l; misses = 0; }
            }
            m->mtab[h] = (uint32_t)i;
        }
        if (mlen >= JUMP_AT && m->jump && !again) {
            /* no byte of it is modelled; the state moves on as if they had been */
            size_t len = 0;
            if (!dec) while (len < n - i && buf[mptr + len] == buf[i + len]) len++;
            len = jump_size(m, len);
            if (len > n - i || m->ac.overflow) return -1;
            for (size_t k = 0; k < len; k++) {
                int c = buf[i++] = buf[mptr++], before = buf[i - 2];
                if (is_word(c)) word = (word + (uint32_t)(c >= 'A' && c <= 'Z' ? c + 32 : c) + 1) * 0x2F0B4C47u;
                else if (word) { word2 = word1; word1 = word; word = 0; }
                if (m->text && i < n) xml_step(xml, c, before, (uint32_t)i);     /* or the next stretch does */
                num = c >= '0' && c <= '9' ? num + 1 : 0;
                if (k + 1 < len) m->mtab[cm_hash(B(1) | B(2) << 8 | B(3) << 16 | B(4) << 24, B(5) | B(6) << 8) >> (32 - m->mbits)] = (uint32_t)i;
            }
            mlen = 0; misses = 0;
            again = 1; wrong = buf[mptr];
            i--;                            /* the byte after it, which is another */
            continue;
        }
        const int mute = again && !(mlen && buf[mptr] != wrong);
        again = 0;
        const int have = !mute && (mlen || (misses && mptr < i));
        if (!m->left--) return -1;
        int want = have ? buf[mptr] : 0;
        int run = misses && mlen < 16 ? 44 + (int)(mlen < 8 ? mlen : 7 + (mlen - 7) / 8) + 10 * (misses > 1)
                : mlen == 0 ? 0 : mlen < 16 ? (int)mlen : mlen < 32 ? 16 + (int)(mlen - 16) / 4
                : mlen < 400 ? 20 + (int)(mlen - 32) / 16 : 43;

        int c0 = 1, byte = dec ? 0 : buf[i];
        for (int b = 7; b >= 0; b--) {
            if (b == 7 || b == 3)
                for (int k = 0; k < NCTX; k++) {
                    uint32_t h = b == 7 ? ctx[k] : cm_hash(ctx[k], (uint32_t)c0);
                    line[k] = cm_line(m->slot, m->lines, h * 0x9E3779B1u >> 7, h);
                    if (b == 7) head[k] = line[k];
                }
            if (fast && (b == 7 || b == 3)) { heads(&y); y.apart = apart(m, line); }
            int node = b >= 4 ? c0 : (c0 & ((1 << (4 - 1 - b)) - 1)) | 1 << (3 - b);
            int32_t x[NIN8 + 8];
            int sure = 0, rexp[NCTX];
            cm_slot_t *rslot[NCTX];
            const int v8 = fast && y.apart;
#ifdef CM_AVX2
            if (v8) sure = ask_v(m, &y, node, b, c0, x);
#endif
            if (!v8) for (int k = 0; k < NCTX; k++) {
                cm_slot_t s = line[k][node];
                int t = m->trust[s & 255];
                x[k] = cm_slot_st(s) * t / 4096;
                x[NCTX + k] = (((int32_t)(s >> 16) - 32768) / 64) * t / 4096;
                /* the last byte seen here, as long as it still fits */
                uint32_t hd = head[k][0];
                int rb = (int)(hd & 255), rc = (int)(hd >> 8 & 255);
                x[2 * NCTX + k] = 0; rexp[k] = -1;
                if (rc && ((rb | 256) >> (b + 1)) == c0) {
                    rexp[k] = (rb >> b) & 1;
                    rslot[k] = &m->run[k][(rc > 31 ? 31 : rc) * 8 + b];
                    int v = cm_slot_st(*rslot[k]);
                    x[2 * NCTX + k] = rexp[k] ? v : -v;
                }
                sure += (s & 255) != 0 && k >= 2 && k <= 7;
            }
            /* a repeat predicts the next bit until it is caught out */
            int live = have && ((want | 256) >> (b + 1)) == c0;
            int eb = (want >> b) & 1, ms = 0;
            cm_slot_t *rs = &m->rep[0][run], *rn = &m->rep[1][live ? c1 >> 2 : 0];
            if (live) {
                ms = cm_slot_st(*rs);
                x[3 * NCTX] = eb ? ms : -ms;
                int s2 = cm_slot_st(*rn);
                x[3 * NCTX + 1] = eb ? s2 / 2 : -s2 / 2;
            } else x[3 * NCTX] = x[3 * NCTX + 1] = 0;
            x[3 * NCTX + 2] = 256;
            for (int k = NIN; k < NIN8; k++) x[k] = 0;

            int sel[NSETS] = {
                c0, 256 + c1, live ? 1 + run : 0, sure * 8 + b,
                (int)(col < 255 ? col : 255) * 8 + b, (int)(up >> 1) * 8 + b,
            };
            if (sel[1] > 2047) sel[1] = 2047;
            sel[2] = sel[2] * 8 + b;
            int32_t o[NSETS], *w[NSETS];
            for (int s = 0; s < NSETS; s++) {
                w[s] = m->w[s][sel[s]];
                if (!v8) o[s] = cm_dot(x, w[s], NIN);
            }
#ifdef CM_AVX2
            if (v8) sum_v(x, w, o);
#endif
            int32_t *wf = m->wf[c0];
            int st = cm_dot(o, wf, NSETS), p = cm_squash(st);
            cm_apm_t a0, a1;
            int q0 = cm_apm_p(&a0, m->apm[0], st, (int)(cm_hash((uint32_t)c0 | (uint32_t)c1 << 8, 1) >> 20));
            int q1 = cm_apm_p(&a1, m->apm[1], st, (int)(cm_hash((uint32_t)c0 | (c4 & 0xFFFF) << 8, 2) >> 20));
            int pf = (2 * p + q0 + q1 + 2) >> 2;
            if (pf < 1) pf = 1;
            if (pf > 65535) pf = 65535;

            int bit = cm_ac_code(&m->ac, (byte >> b) & 1, (uint32_t)pf);

            int t = bit ? 65535 : 0;
            int32_t err[NSETS];
            for (int s = 0; s < NSETS; s++) err[s] = (t - cm_squash(o[s])) >> 1;
            cm_train(wf, o, NSETS, (t - p) >> 3);
            cm_apm_update(&a0, bit, 6);
            cm_apm_update(&a1, bit, 6);
#ifdef CM_AVX2
            if (v8) learn_v(m, &y, node, b, c0, bit, w, x, err);
#endif
            if (!v8) {
                for (int s = 0; s < NSETS; s++) if (!cm_idle(err[s])) cm_train(w[s], x, NIN, err[s]);
                for (int k = 0; k < NCTX; k++) {
                    cm_slot_update(&line[k][node], bit, k < 3 ? 250 : 30);
                    if (rexp[k] >= 0) cm_slot_update(rslot[k], bit == rexp[k], 1000);
                }
            }
            if (live) {
                cm_slot_update(rs, bit == eb, 250);
                cm_slot_update(rn, bit == eb, 250);
            }
            c0 = c0 * 2 + bit;
        }
        buf[i] = (uint8_t)c0;
        for (int k = 0; k < NCTX; k++) cm_line_seen(head[k], (uint32_t)(c0 & 255));
        if (m->ac.overflow) return -1;
        if (mute) { mptr++; misses = text; mlen = 0; }
        if (have) {
            if (want == (c0 & 255)) { mptr++; if (mlen < 65535) mlen++; if (mlen > 15) misses = 0; }
            else { misses = text && misses < MAX_MISSES ? misses + 1 : 0; mptr++; mlen = 0; }
        }
#undef B
    }
    return 0;
}

size_t cmc_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    if (cap < 3) return 0;
    model_t *m = model_new(n);
    uint8_t *buf = malloc(n ? n : 1);
    size_t r = 0;
    if (m && buf) {
        memcpy(buf, in, n);
        int stride = cmc_stride(in, n);
        m->left = ~(size_t)0;
        out[0] = (uint8_t)stride; out[1] = (uint8_t)(stride >> 8);
        cm_enc_init(&m->ac, out + 2, cap - 2);
        if (!code_block(m, buf, 0, n, stride, 1)) r = cm_enc_flush(&m->ac);
        if (r) r += 2;
    }
    model_free(m); free(buf);
    return r;
}

int cmc_decode(const uint8_t *in, size_t inlen, uint8_t *out, size_t n) { return cmc_decode_told(in, inlen, out, n, NULL, NULL); }

int cmc_decode_told(const uint8_t *in, size_t inlen, uint8_t *out, size_t n, void (*tell)(void *arg, size_t done), void *arg) {
    if (inlen < 2) return -1;
    int stride = in[0] | in[1] << 8, rc = -1;
    if (stride < 2 || stride > MAX_STRIDE) return -1;
    model_t *m = model_new(n);
    if (m) {
        m->left = ~(size_t)0;
        m->tell = tell; m->arg = arg;
        cm_dec_init(&m->ac, in + 2, inlen - 2);
        rc = code_block(m, out, 0, n, stride, 1);
    }
    model_free(m);
    return rc;
}

/* ---------------- several kinds of data in one stream ---------------- */

static int bad_seg(const cmc_seg_t *s) {
    return s->stride < 2 || s->stride > CMC_MAX_STRIDE || s->unit < 1 || s->unit >= s->stride;
}

/* Reads the dictionary as if it had been coded, into nowhere. */
static int learn(model_t *m, uint8_t *buf, size_t nd) {
    size_t cap = nd * 2 + 64;
    uint8_t *sink = malloc(cap);
    if (!sink) return -1;
    cm_enc_init(&m->ac, sink, cap);
    int rc = code_block(m, buf, 0, nd, 4, 1);
    free(sink);
    return rc;
}

static int code_segs(model_t *m, uint8_t *buf, size_t at, size_t end, const cmc_seg_t *seg, size_t nseg) {
    for (size_t i = 0; i < nseg; i++) {
        if (bad_seg(&seg[i]) || seg[i].len > end - at) return -1;
        if (code_block(m, buf, at, at + seg[i].len, seg[i].stride, seg[i].unit)) return -1;
        at += seg[i].len;
    }
    return at == end ? 0 : -1;
}

size_t cmc_encode_segs(int how, size_t most, const uint8_t *dict, size_t nd, const uint8_t *in, size_t n,
                       const cmc_seg_t *seg, size_t nseg, uint8_t *out, size_t cap) {
    model_t *m = model_new(n + nd);
    uint8_t *buf = malloc(n + nd + 1);
    size_t r = 0;
    if (m && buf) {
        m->text = how & CMC_XML; m->left = ~(size_t)0;
        if (nd) memcpy(buf, dict, nd);
        if (n) memcpy(buf + nd, in, n);
        if (!learn(m, buf, nd)) {
            cm_enc_init(&m->ac, out, cap);
            if (how & CMC_JUMP) { m->jump = 1; m->left = most; }
            if (!code_segs(m, buf, nd, nd + n, seg, nseg)) r = cm_enc_flush(&m->ac);
        }
    }
    model_free(m); free(buf);
    return r;
}

int cmc_decode_segs(int how, size_t most, const uint8_t *dict, size_t nd, const uint8_t *in, size_t inlen,
                    const cmc_seg_t *seg, size_t nseg, uint8_t *out, size_t n) {
    model_t *m = model_new(n + nd);
    uint8_t *buf = malloc(n + nd + 1);
    int rc = -1;
    if (m && buf) {
        m->text = how & CMC_XML; m->left = ~(size_t)0;
        if (nd) memcpy(buf, dict, nd);
        if (!learn(m, buf, nd)) {
            cm_dec_init(&m->ac, in, inlen);
            if (how & CMC_JUMP) { m->jump = 1; m->left = most; }
            rc = code_segs(m, buf, nd, nd + n, seg, nseg);
            if (!rc && n) memcpy(out, buf + nd, n);
        }
    }
    model_free(m); free(buf);
    return rc;
}
