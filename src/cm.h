/* cm.h — context mixing: many small models, one learned vote.
 *
 * The range coder in rangecoder.h asks one context for one probability. That
 * forces a choice: a finer context predicts better once trained and worse until
 * then, which is why growing the vid codec from 32 contexts to 96 lost ratio.
 * Mixing removes the choice. Every context keeps its own estimate, the
 * estimates are combined in the logistic domain with weights learned online,
 * and a context that has seen too little to be useful simply earns no weight.
 *
 * Everything here is integer arithmetic, tables included. Encoder and decoder
 * run this model in lockstep, so one differently rounded bit on another
 * compiler or another machine is not an inaccuracy, it is a corrupt file.
 * Floating point is banned from this header for that reason, and so is signed
 * overflow.
 */
#ifndef PP_CM_H
#define PP_CM_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* The mixer's inner loops are plain C over int32 arrays. Where the toolchain
 * supports it, the coders are also compiled for AVX2 and picked at load time.
 * Integer code gives the same answer either way, so this is speed only. */
#if defined(__x86_64__) && defined(__linux__) && defined(__GNUC__) && \
    !defined(__clang__) && !defined(__SANITIZE_ADDRESS__) && !defined(PP_NO_CLONES)
#define CM_CLONES 1
#define CM_HOT __attribute__((target_clones("avx2", "default"), optimize("O3")))
#else
#define CM_HOT
#endif
/* For shifts by all sorts of amounts and for counting bits, later processors have
 * better instructions. Whole numbers only: they can also multiply and add
 * doubles in one go, which does not give the same. */
#ifdef CM_CLONES
#define CM_BITS __attribute__((target_clones("arch=haswell", "default")))
#else
#define CM_BITS
#endif
#if defined(__GNUC__)
#define CM_INLINE static inline __attribute__((always_inline))
#else
#define CM_INLINE static inline
#endif

/* ---------------- logistic tables ----------------
 * Log-odds are carried in 1/256ths of a nat, clamped to +-CM_ST_MAX. That
 * reaches probabilities of 1/60000, which a static scene or a resting sensor
 * genuinely needs. */
#define CM_ST_MAX 2815

extern uint16_t cm_squash_tab[2 * CM_ST_MAX + 1];   /* log-odds -> P, 16 bit */
extern int16_t  cm_stretch_tab[(1 << 15) + 1];            /* P, 15 bit -> log-odds */
extern int32_t  cm_rate_tab[1024];                  /* 65536 / (n + 1.5) */
extern int      cm_avx2;                            /* may cm_avx2.h be used here? */

void cm_init(void);                                 /* idempotent; call before threads */

CM_INLINE int cm_squash(int s) {
    if (s > CM_ST_MAX) s = CM_ST_MAX;
    if (s < -CM_ST_MAX) s = -CM_ST_MAX;
    return cm_squash_tab[s + CM_ST_MAX];
}

/* ---------------- binary arithmetic coder ----------------
 * Carryless, 32-bit interval, 16-bit probabilities. One struct serves both
 * directions, so a model is written once and cannot drift apart from its own
 * decoder. */
typedef struct {
    int      dec;
    uint32_t lo, hi, x;
    const uint8_t *in;
    uint8_t *out;
    size_t   cap, pos;
    size_t   past;       /* decoder: bytes requested beyond the end */
    int      overflow;
} cm_ac_t;

static inline void cm_enc_init(cm_ac_t *a, uint8_t *out, size_t cap) {
    memset(a, 0, sizeof *a);
    a->hi = 0xFFFFFFFFu; a->out = out; a->cap = cap;
}

static inline uint32_t cm_ac_byte(cm_ac_t *a) {
    if (a->pos < a->cap) return a->in[a->pos++];
    /* The flush drops trailing bytes the decoder can assume, so a few reads
     * past the end are normal. More than that is a truncated stream. */
    if (++a->past > 4) a->overflow = 1;
    return 0;
}

static inline void cm_dec_init(cm_ac_t *a, const uint8_t *in, size_t len) {
    memset(a, 0, sizeof *a);
    a->dec = 1; a->hi = 0xFFFFFFFFu; a->in = in; a->cap = len;
    for (int i = 0; i < 4; i++) a->x = (a->x << 8) | cm_ac_byte(a);
}

/* p1 is P(bit = 1) in 1..65535. Codes `bit`, or ignores it and returns the
 * decoded one. */
CM_INLINE int cm_ac_code(cm_ac_t *a, int bit, uint32_t p1) {
    uint32_t mid = a->lo + (uint32_t)(((uint64_t)(a->hi - a->lo) * p1) >> 16);
    if (a->dec) bit = a->x <= mid;
    if (bit) a->hi = mid; else a->lo = mid + 1;
    while (((a->lo ^ a->hi) & 0xFF000000u) == 0) {
        if (a->dec) a->x = (a->x << 8) | cm_ac_byte(a);
        else if (a->pos < a->cap) a->out[a->pos++] = (uint8_t)(a->hi >> 24);
        else a->overflow = 1;
        a->lo <<= 8;
        a->hi = (a->hi << 8) | 255;
    }
    return bit;
}

/* `n` bits, the highest first, that nothing is known about: cm_ac_code with a
 * probability of a half each, without asking the processor to guess them. */
CM_INLINE uint64_t cm_ac_raw(cm_ac_t *a, uint64_t v, int n) {
    if (!a->dec) {
        for (int k = n - 1; k >= 0; k--) cm_ac_code(a, (int)(v >> k & 1), 32768);
        return v;
    }
    uint64_t u = 0;
    while (n--) {
        const uint32_t mid = a->lo + ((a->hi - a->lo) >> 1), no = 0 - (uint32_t)(a->x > mid);
        a->lo += (mid + 1 - a->lo) & no;
        a->hi = mid + ((a->hi - mid) & no);
        u = u << 1 | (no + 1);
        while (((a->lo ^ a->hi) & 0xFF000000u) == 0) {
            a->x = (a->x << 8) | cm_ac_byte(a);
            a->lo <<= 8;
            a->hi = (a->hi << 8) | 255;
        }
    }
    return u;
}

static inline size_t cm_enc_flush(cm_ac_t *a) {
    /* one byte whose zero-extension lies inside the interval, or four */
    uint32_t v = a->lo;
    for (int k = 3; k >= 0; k--) {
        uint32_t m = k ? (0xFFFFFFFFu << (8 * k)) : 0xFFFFFFFFu;
        uint64_t r = ((uint64_t)a->lo + ~m) & m;
        if (r <= a->hi) { v = (uint32_t)r; break; }
    }
    for (int i = 0; i < 4 && v; i++, v <<= 8) {
        if (a->pos < a->cap) a->out[a->pos++] = (uint8_t)(v >> 24);
        else a->overflow = 1;
    }
    return a->overflow ? 0 : a->pos;
}

/* ---------------- adaptive probability slot ----------------
 * High 22 bits: P(1). Low 10 bits: how often it has been seen. The first few
 * observations move it a lot, later ones less, down to 1/limit. */
typedef uint32_t cm_slot_t;
#define CM_SLOT_INIT 0x80000000u

CM_INLINE int cm_slot_st(cm_slot_t s) { return cm_stretch_tab[s >> 17]; }

CM_INLINE void cm_slot_update(cm_slot_t *s, int bit, int limit) {
    uint32_t v = *s;
    int n = (int)(v & 1023);
    int32_t p = (int32_t)(v >> 10);
    int32_t t = bit ? (1 << 22) - 1 : 0;
    p += (int32_t)(((int64_t)(t - p) * cm_rate_tab[n]) / 65536);
    *s = ((uint32_t)p << 10) | (uint32_t)(n < limit ? n + 1 : n);
}

static inline void cm_slots_init(cm_slot_t *s, size_t n) {
    for (size_t i = 0; i < n; i++) s[i] = CM_SLOT_INIT;
}

CM_INLINE uint32_t cm_hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ b * 0x85EBCA77u;
    h ^= h >> 15; h *= 0xC2B2AE3Du;
    return h ^ (h >> 13);
}

/* ---------------- mixer ----------------
 * Several weight sets, each chosen by a different small context, each trained
 * on its own error; a final set blends their outputs. */
#define CM_W_ONE   65536
#define CM_W_MAX   (8 * CM_W_ONE - 1)   /* keeps |x * w| inside int32 */

CM_INLINE int cm_dot(const int32_t *x, const int32_t *w, int n) {
    int32_t s = 0;
    for (int i = 0; i < n; i++) s += (x[i] * w[i]) >> 6;   /* < 2^25 each */
    s >>= 10;
    return s > CM_ST_MAX ? CM_ST_MAX : s < -CM_ST_MAX ? -CM_ST_MAX : s;
}

/* err is (bit - p) in 16-bit probability units, scaled by the learning rate. */
CM_INLINE void cm_train(int32_t *w, const int32_t *x, int n, int32_t err) {
    for (int i = 0; i < n; i++) {
        int32_t v = w[i] + ((x[i] * err + (1 << 13)) >> 14);
        w[i] = v > CM_W_MAX ? CM_W_MAX : v < -CM_W_MAX ? -CM_W_MAX : v;
    }
}

/* Whether cm_train would leave the weights as they are, for inputs that are
 * log-odds: 2 * CM_ST_MAX is less than the half that rounds up. Of the bits of a
 * column of doubles most are as good as certain, so this is the usual case. */
CM_INLINE int cm_idle(int32_t err) { return (uint32_t)(err + 2) <= 4; }

/* ---------------- final correction ----------------
 * Interpolated map from (small context, mixed estimate) to the probability that
 * was actually observed there. */
#define CM_APM_N 33
typedef struct { uint16_t *t; int idx, w; } cm_apm_t;

static inline void cm_apm_init(uint16_t *t, int nctx) {
    for (int c = 0; c < nctx; c++)
        for (int j = 0; j < CM_APM_N; j++) {
            int s = (j - 16) * 176;
            t[c * CM_APM_N + j] = (uint16_t)cm_squash(s);
        }
}
CM_INLINE int cm_apm_p(cm_apm_t *a, uint16_t *t, int st, int ctx) {
    int pos = st + 16 * 176;                       /* 0..5631 */
    int j = pos / 176, f = pos - j * 176;
    if (j > 31) { j = 31; f = 176; }
    a->t = t; a->idx = ctx * CM_APM_N + j; a->w = f;
    return (t[a->idx] * (176 - f) + t[a->idx + 1] * f) / 176;
}
CM_INLINE void cm_apm_update(cm_apm_t *a, int bit, int rate) {
    int k = a->idx + (a->w >= 88);
    int v = a->t[k], g = bit ? 65535 : 0;
    a->t[k] = (uint16_t)(v + (g - v) / (1 << rate));
}

#endif /* PP_CM_H */
