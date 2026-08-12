/* huffman.h — canonical Huffman shared by codec_lz (384 syms) and
 * codec_ts INT-mode residuals (256 syms). Length-limited to 15 bits via
 * frequency-halving rebuild. Header-only, static inline. */
#ifndef PP_HUFFMAN_H
#define PP_HUFFMAN_H

#include <stdint.h>
#include <string.h>
#include "bitio.h"

#define HUF_MAX_CODELEN 15
#define HUF_MAX_SYMS    384

/* Optimal prefix-code lengths via sorted two-queue merge. freq is read-only. */
static inline void huf_lengths_once(const uint32_t *freq, int nsym, int *len) {
    int order[HUF_MAX_SYMS], nlive = 0;
    for (int i = 0; i < nsym; i++) { len[i] = 0; if (freq[i]) order[nlive++] = i; }
    if (nlive == 0) return;
    if (nlive == 1) { len[order[0]] = 1; return; }

    for (int i = 1; i < nlive; i++) {           /* insertion sort by freq asc */
        int v = order[i], j = i - 1;
        while (j >= 0 && freq[order[j]] > freq[v]) { order[j + 1] = order[j]; j--; }
        order[j + 1] = v;
    }

    struct { uint32_t freq; int parent; } nodes[2 * HUF_MAX_SYMS];
    for (int i = 0; i < nlive; i++) { nodes[i].freq = freq[order[i]]; nodes[i].parent = -1; }
    int iA = 0, iB = nlive, nB = nlive;
    for (int m = 0; m < nlive - 1; m++) {
        int picks[2];
        for (int t = 0; t < 2; t++) {
            if (iA < nlive && (iB >= nB || nodes[iA].freq <= nodes[iB].freq))
                picks[t] = iA++;
            else
                picks[t] = iB++;
        }
        nodes[nB].freq = nodes[picks[0]].freq + nodes[picks[1]].freq;
        nodes[nB].parent = -1;
        nodes[picks[0]].parent = nB;
        nodes[picks[1]].parent = nB;
        nB++;
    }
    for (int i = 0; i < nlive; i++) {
        int d = 0, node = i;
        while (nodes[node].parent >= 0) { node = nodes[node].parent; d++; }
        len[order[i]] = d > 0 ? d : 1;
    }
}

/* Enforce HUF_MAX_CODELEN; clobbers freq (halving rebuild, converges fast). */
static inline void huf_lengths(uint32_t *freq, int nsym, int *len) {
    for (;;) {
        huf_lengths_once(freq, nsym, len);
        int maxd = 0;
        for (int i = 0; i < nsym; i++) if (len[i] > maxd) maxd = len[i];
        if (maxd <= HUF_MAX_CODELEN) return;
        for (int i = 0; i < nsym; i++) if (freq[i] > 1) freq[i] = (freq[i] + 1) >> 1;
    }
}

static inline void huf_codes(const int *len, int nsym, uint32_t *code) {
    int cnt[HUF_MAX_CODELEN + 1] = {0};
    uint32_t next[HUF_MAX_CODELEN + 2] = {0};
    for (int i = 0; i < nsym; i++) if (len[i]) cnt[len[i]]++;
    uint32_t c = 0;
    for (int l = 1; l <= HUF_MAX_CODELEN; l++) { next[l] = c; c = (c + (uint32_t)cnt[l]) << 1; }
    for (int i = 0; i < nsym; i++)
        code[i] = len[i] ? next[len[i]]++ : 0;
}

typedef struct {
    int      cnt[HUF_MAX_CODELEN + 1];
    uint32_t first[HUF_MAX_CODELEN + 1];
    int      base[HUF_MAX_CODELEN + 1];
    uint16_t sym[HUF_MAX_SYMS];
} huf_dec_t;

static inline void huf_dec_init(const int *len, int nsym, huf_dec_t *d) {
    memset(d->cnt, 0, sizeof d->cnt);
    for (int i = 0; i < nsym; i++) if (len[i]) d->cnt[len[i]]++;
    uint32_t c = 0; int b = 0;
    for (int l = 1; l <= HUF_MAX_CODELEN; l++) {
        d->first[l] = c; d->base[l] = b;
        c = (c + (uint32_t)d->cnt[l]) << 1;
        b += d->cnt[l];
    }
    int idx[HUF_MAX_CODELEN + 1];
    memcpy(idx, d->base, sizeof idx);
    for (int i = 0; i < nsym; i++)
        if (len[i]) d->sym[idx[len[i]]++] = (uint16_t)i;
}

/* Returns symbol, or -1 on invalid code. */
static inline int huf_dec_sym(br_t *r, const huf_dec_t *d) {
    uint32_t code = 0;
    for (int l = 1; l <= HUF_MAX_CODELEN; l++) {
        code = (code << 1) | (uint32_t)br_getbit(r);
        if (d->cnt[l] && code >= d->first[l] &&
            code - d->first[l] < (uint32_t)d->cnt[l])
            return d->sym[d->base[l] + (int)(code - d->first[l])];
    }
    return -1;
}

#endif /* PP_HUFFMAN_H */
