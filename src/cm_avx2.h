/* cm_avx2.h — the inner loops of the mixing codecs, for processors with AVX2.
 *
 * Each does exactly what the plain C next to its caller does, bit for bit; the
 * tests hold the two against each other. Which one runs is decided once, by
 * cm_init, so one binary serves all processors. */
#ifndef PP_CM_AVX2_H
#define PP_CM_AVX2_H

#include "cm.h"

#if defined(__x86_64__) && defined(__GNUC__) && !defined(PP_NO_CLONES)
#define CM_AVX2 1
#include <immintrin.h>
#define CM_V static __attribute__((noinline, unused, target("avx2")))
#define CM_VI static inline __attribute__((always_inline, target("avx2")))

CM_VI __m256i v_load(const void *p) { return _mm256_loadu_si256((const __m256i *)p); }
CM_VI void v_store(void *p, __m256i v) { _mm256_storeu_si256((__m256i *)p, v); }

/* v / 2^s, towards zero */
CM_VI __m256i v_div(__m256i v, int s) {
    return _mm256_srai_epi32(_mm256_add_epi32(v, _mm256_srli_epi32(_mm256_srai_epi32(v, 31), 32 - s)), s);
}
CM_VI int32_t v_sum(__m256i v) {
    __m128i s = _mm_add_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, 0x4E));
    return _mm_cvtsi128_si32(_mm_add_epi32(s, _mm_shuffle_epi32(s, 0xB1)));
}
CM_VI int32_t v_st(int32_t s) {
    s >>= 10;
    return s > CM_ST_MAX ? CM_ST_MAX : s < -CM_ST_MAX ? -CM_ST_MAX : s;
}

/* cm_slot_update for eight. All move the same way, so it is done by size: that
 * is below 2^22, and a rate below 2^16. */
CM_VI __m256i v_update(__m256i s, __m256i rate, int bit, __m256i limit) {
    const __m256i n = _mm256_and_si256(s, _mm256_set1_epi32(1023)), p = _mm256_srli_epi32(s, 10);
    const __m256i m = bit ? _mm256_sub_epi32(_mm256_set1_epi32((1 << 22) - 1), p) : p;
    __m256i hi = _mm256_mullo_epi32(_mm256_srli_epi32(m, 8), rate);
    __m256i lo = _mm256_mullo_epi32(_mm256_and_si256(m, _mm256_set1_epi32(255)), rate);
    __m256i d = _mm256_srli_epi32(_mm256_add_epi32(hi, _mm256_srli_epi32(lo, 8)), 8);
    __m256i q = bit ? _mm256_add_epi32(p, d) : _mm256_sub_epi32(p, d);
    return _mm256_or_si256(_mm256_slli_epi32(q, 10), _mm256_sub_epi32(n, _mm256_cmpgt_epi32(limit, n)));
}

/* Eight terms of cm_dot, and cm_train for n a multiple of eight. */
CM_VI __m256i v_part(const int32_t *x, const int32_t *w) {
    return _mm256_srai_epi32(_mm256_mullo_epi32(v_load(x),
                                                v_load(w)), 6);
}
CM_VI void v_train(int32_t *w, const int32_t *x, int n, int32_t err) {
    const __m256i e = _mm256_set1_epi32(err), half = _mm256_set1_epi32(1 << 13);
    const __m256i top = _mm256_set1_epi32(CM_W_MAX), low = _mm256_set1_epi32(-CM_W_MAX);
    for (int i = 0; i < n; i += 8) {
        __m256i v = _mm256_mullo_epi32(v_load(x + i), e);
        v = _mm256_add_epi32(v_load(w + i), _mm256_srai_epi32(_mm256_add_epi32(v, half), 14));
        v_store(w + i, _mm256_max_epi32(_mm256_min_epi32(v, top), low));
    }
}
#endif

#endif /* PP_CM_AVX2_H */
