/* crc32.h — CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320), zlib-compatible.
 * Slice-by-8 kernel (~8x a bytewise loop) + crc32_combine so per-block CRCs
 * computed in parallel workers can be folded into the CRC of the whole
 * stream — removes the serial CRC term from the pipeline (Amdahl). */
#ifndef PP_CRC32_H
#define PP_CRC32_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

static uint32_t pp_crc_tab[8][256];
static int pp_crc_ready = 0;

static inline void pp_crc32_init_table(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        pp_crc_tab[0][i] = c;
    }
    for (uint32_t i = 0; i < 256; i++)
        for (int t = 1; t < 8; t++)
            pp_crc_tab[t][i] = pp_crc_tab[0][pp_crc_tab[t - 1][i] & 0xFF] ^
                               (pp_crc_tab[t - 1][i] >> 8);
    pp_crc_ready = 1;
}

static inline uint32_t pp_crc32(uint32_t crc, const void *data, size_t len) {
    if (!pp_crc_ready) pp_crc32_init_table();
    const uint8_t *p = (const uint8_t *)data;
    crc ^= 0xFFFFFFFFu;
    while (len >= 8) {
        uint32_t lo, hi;
        memcpy(&lo, p, 4);
        memcpy(&hi, p + 4, 4);
        lo ^= crc;
        crc = pp_crc_tab[7][lo & 0xFF] ^ pp_crc_tab[6][(lo >> 8) & 0xFF] ^
              pp_crc_tab[5][(lo >> 16) & 0xFF] ^ pp_crc_tab[4][lo >> 24] ^
              pp_crc_tab[3][hi & 0xFF] ^ pp_crc_tab[2][(hi >> 8) & 0xFF] ^
              pp_crc_tab[1][(hi >> 16) & 0xFF] ^ pp_crc_tab[0][hi >> 24];
        p += 8; len -= 8;
    }
    while (len--) crc = pp_crc_tab[0][(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

/* ---- crc32_combine (zlib algorithm): CRC(A||B) from CRC(A), CRC(B), len(B) ---- */

static inline uint32_t pp_gf2_times(const uint32_t *mat, uint32_t vec) {
    uint32_t sum = 0;
    while (vec) {
        if (vec & 1) sum ^= *mat;
        vec >>= 1;
        mat++;
    }
    return sum;
}

static inline void pp_gf2_square(uint32_t *sq, const uint32_t *mat) {
    for (int n = 0; n < 32; n++) sq[n] = pp_gf2_times(mat, mat[n]);
}

static inline uint32_t pp_crc32_combine(uint32_t crc1, uint32_t crc2, uint64_t len2) {
    uint32_t even[32], odd[32];
    if (len2 == 0) return crc1;

    odd[0] = 0xEDB88320u;               /* CRC polynomial */
    uint32_t row = 1;
    for (int n = 1; n < 32; n++) { odd[n] = row; row <<= 1; }
    pp_gf2_square(even, odd);           /* even = shift-by-2 */
    pp_gf2_square(odd, even);           /* odd  = shift-by-4 */

    do {                                /* apply len2 zero-bytes to crc1 */
        pp_gf2_square(even, odd);
        if (len2 & 1) crc1 = pp_gf2_times(even, crc1);
        len2 >>= 1;
        if (len2 == 0) break;
        pp_gf2_square(odd, even);
        if (len2 & 1) crc1 = pp_gf2_times(odd, crc1);
        len2 >>= 1;
    } while (len2);

    return crc1 ^ crc2;
}

#endif /* PP_CRC32_H */
