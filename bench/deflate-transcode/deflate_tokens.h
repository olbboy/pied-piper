/* deflate_tokens.h — a DEFLATE stream as a block list plus a token list, and
 * the inverse that rebuilds the original bytes.
 *
 * Correctness rests on one rule rather than on the parser being flawless: the
 * caller re-encodes what it parsed and compares against the input. A stream
 * that fails to reproduce is passed through untouched, so a gap in this code
 * costs ratio, never data. */
#ifndef PP_DEFLATE_TOKENS_H
#define PP_DEFLATE_TOKENS_H

#include "deflate.h"
#include <stdlib.h>

typedef struct {
    uint8_t  bfinal;
    uint8_t  btype;          /* 0 stored, 1 fixed, 2 dynamic */
    uint32_t tok_start;      /* index into the shared token array */
    uint32_t tok_count;
    uint32_t store_len;      /* btype 0: payload length */
    uint32_t store_off;      /* btype 0: offset into the original stream */
    uint16_t hdr_bits;       /* btype 2: captured header bit count */
    uint8_t  hdr[DFL_HDR_MAX];
} dfl_block_t;

/* A literal carries its byte; a match carries the SYMBOLS, never the decoded
 * length, because length 258 has two legal codings. */
typedef struct {
    uint16_t lit;            /* literal byte, or 0x100 when this is a match */
    uint8_t  lsym;           /* 0..28, the length symbol minus 257 */
    uint8_t  dsym;           /* 0..29 */
    uint16_t lextra, dextra;
} dfl_tok_t;

typedef struct {
    dfl_block_t *blocks;
    size_t       nblocks, block_cap;
    dfl_tok_t   *toks;
    size_t       ntoks, tok_cap;
    uint32_t     tail_bits;      /* padding bits after the final block */
    uint32_t     tail_value;
    uint32_t     trailing;       /* bytes after the deflate stream ends */
} dfl_parse_t;

static inline void dfl_parse_free(dfl_parse_t *p) {
    free(p->blocks); free(p->toks);
    memset(p, 0, sizeof *p);
}

static inline int dfl_grow_blocks(dfl_parse_t *p) {
    if (p->nblocks < p->block_cap) return 0;
    size_t nc = p->block_cap ? p->block_cap * 2 : 16;
    dfl_block_t *nb = realloc(p->blocks, nc * sizeof *nb);
    if (!nb) return -1;
    p->blocks = nb; p->block_cap = nc;
    return 0;
}

static inline int dfl_grow_toks(dfl_parse_t *p, size_t need) {
    if (p->ntoks + need <= p->tok_cap) return 0;
    size_t nc = p->tok_cap ? p->tok_cap * 2 : 4096;
    while (nc < p->ntoks + need) nc *= 2;
    dfl_tok_t *nt = realloc(p->toks, nc * sizeof *nt);
    if (!nt) return -1;
    p->toks = nt; p->tok_cap = nc;
    return 0;
}

/* Reads one dynamic-block header, leaving the reader at the first token and
 * filling both code-length tables. */
static inline int dfl_read_dynamic(dfl_br_t *b, uint8_t *litlen, uint8_t *distlen,
                                   int *nlit_out, int *ndist_out) {
    static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    int hlit = dfl_bits(b, 5) + 257;
    int hdist = dfl_bits(b, 5) + 1;
    int hclen = dfl_bits(b, 4) + 4;
    if (b->error || hlit > DFL_NLIT || hdist > DFL_NDIST) return -1;

    uint8_t clen[19] = {0};
    for (int i = 0; i < hclen; i++) clen[order[i]] = (uint8_t)dfl_bits(b, 3);
    if (b->error) return -1;

    dfl_huff_t ch;
    if (dfl_build(&ch, clen, 19) != 0) return -1;

    uint8_t lengths[DFL_NLIT + DFL_NDIST] = {0};
    int total = hlit + hdist, i = 0;
    while (i < total) {
        int sym = dfl_decode_sym(b, &ch);
        if (sym < 0) return -1;
        if (sym < 16) {
            lengths[i++] = (uint8_t)sym;
        } else if (sym == 16) {
            if (i == 0) return -1;
            uint8_t prev = lengths[i - 1];
            int rep = 3 + dfl_bits(b, 2);
            while (rep-- && i < total) lengths[i++] = prev;
        } else if (sym == 17) {
            int rep = 3 + dfl_bits(b, 3);
            while (rep-- && i < total) lengths[i++] = 0;
        } else {
            int rep = 11 + dfl_bits(b, 7);
            while (rep-- && i < total) lengths[i++] = 0;
        }
        if (b->error) return -1;
    }
    memset(litlen, 0, DFL_NLIT);
    memset(distlen, 0, DFL_NDIST);
    memcpy(litlen, lengths, (size_t)hlit);
    memcpy(distlen, lengths + hlit, (size_t)hdist);
    *nlit_out = hlit; *ndist_out = hdist;
    return 0;
}

/* Captures `nbits` bits starting at absolute bit offset `from` of the stream. */
static inline void dfl_capture_bits(const uint8_t *src, size_t from, size_t nbits,
                                    uint8_t *dst) {
    memset(dst, 0, (nbits + 7) / 8);
    for (size_t i = 0; i < nbits; i++) {
        size_t bit = from + i;
        int v = (src[bit >> 3] >> (bit & 7)) & 1;
        dst[i >> 3] |= (uint8_t)(v << (i & 7));
    }
}

/* Parses a whole deflate stream. Returns 0 on success. */
static inline int dfl_parse(const uint8_t *in, size_t n, dfl_parse_t *p) {
    memset(p, 0, sizeof *p);
    dfl_br_t br;
    dfl_br_init(&br, in, n);

    for (;;) {
        if (dfl_grow_blocks(p) != 0) return -1;
        dfl_block_t *blk = &p->blocks[p->nblocks];
        memset(blk, 0, sizeof *blk);

        blk->bfinal = (uint8_t)dfl_bits(&br, 1);
        blk->btype  = (uint8_t)dfl_bits(&br, 2);
        if (br.error || blk->btype == 3) return -1;

        if (blk->btype == 0) {
            br.bitbuf = 0; br.bitcnt = 0;               /* stored blocks byte-align */
            if (br.pos + 4 > br.len) return -1;
            uint32_t len  = (uint32_t)in[br.pos] | ((uint32_t)in[br.pos + 1] << 8);
            uint32_t nlen = (uint32_t)in[br.pos + 2] | ((uint32_t)in[br.pos + 3] << 8);
            if ((len ^ 0xFFFF) != nlen) return -1;      /* keep the simple case only */
            br.pos += 4;
            if (br.pos + len > br.len) return -1;
            blk->store_len = len;
            blk->store_off = (uint32_t)br.pos;
            br.pos += len;
        } else {
            uint8_t litlen[DFL_NLIT], distlen[DFL_NDIST];
            int nlit = DFL_NLIT, ndist = DFL_NDIST;
            size_t hdr_from = dfl_br_bitpos(&br);
            if (blk->btype == 1) {
                dfl_fixed_lengths(litlen, distlen);
            } else {
                if (dfl_read_dynamic(&br, litlen, distlen, &nlit, &ndist) != 0) return -1;
                size_t hbits = dfl_br_bitpos(&br) - hdr_from;
                if (hbits > DFL_HDR_MAX * 8) return -1;
                blk->hdr_bits = (uint16_t)hbits;
                dfl_capture_bits(in, hdr_from, hbits, blk->hdr);
            }
            dfl_huff_t lh, dh;
            if (dfl_build(&lh, litlen, nlit) != 0) return -1;
            int have_dist = dfl_build(&dh, distlen, ndist) == 0;

            blk->tok_start = (uint32_t)p->ntoks;
            for (;;) {
                int sym = dfl_decode_sym(&br, &lh);
                if (sym < 0) return -1;
                if (sym == 256) break;
                if (dfl_grow_toks(p, 1) != 0) return -1;
                dfl_tok_t *t = &p->toks[p->ntoks++];
                if (sym < 256) {
                    t->lit = (uint16_t)sym;
                    t->lsym = t->dsym = 0; t->lextra = t->dextra = 0;
                } else {
                    int ls = sym - 257;
                    if (ls >= 29 || !have_dist) return -1;
                    t->lit = 0x100;
                    t->lsym = (uint8_t)ls;
                    t->lextra = (uint16_t)dfl_bits(&br, dfl_len_extra[ls]);
                    int ds = dfl_decode_sym(&br, &dh);
                    if (ds < 0 || ds >= DFL_NDIST) return -1;
                    t->dsym = (uint8_t)ds;
                    t->dextra = (uint16_t)dfl_bits(&br, dfl_dist_extra[ds]);
                }
                if (br.error) return -1;
            }
            blk->tok_count = (uint32_t)p->ntoks - blk->tok_start;
        }
        p->nblocks++;
        if (blk->bfinal) break;
        if (p->nblocks > (1u << 20)) return -1;
    }

    p->tail_bits = (uint32_t)br.bitcnt;
    p->tail_value = br.bitbuf & ((1u << br.bitcnt) - 1);
    p->trailing = (uint32_t)(br.len - br.pos);
    return 0;
}

/* Rebuilds the deflate bytes. `orig` supplies stored-block payloads and any
 * trailing bytes, both of which are copied rather than modelled. */
static inline size_t dfl_rebuild(const dfl_parse_t *p, const uint8_t *orig,
                                 size_t orig_len, uint8_t *out, size_t cap) {
    dfl_bw_t w;
    dfl_bw_init(&w, out, cap);

    for (size_t bi = 0; bi < p->nblocks; bi++) {
        const dfl_block_t *blk = &p->blocks[bi];
        dfl_put(&w, blk->bfinal, 1);
        dfl_put(&w, blk->btype, 2);

        if (blk->btype == 0) {
            if (w.bitcnt) { dfl_put(&w, 0, 8 - w.bitcnt); }   /* byte-align */
            dfl_put(&w, blk->store_len & 0xFF, 8);
            dfl_put(&w, (blk->store_len >> 8) & 0xFF, 8);
            uint32_t nlen = blk->store_len ^ 0xFFFF;
            dfl_put(&w, nlen & 0xFF, 8);
            dfl_put(&w, (nlen >> 8) & 0xFF, 8);
            for (uint32_t i = 0; i < blk->store_len; i++) {
                if (blk->store_off + i >= orig_len) return 0;
                dfl_put(&w, orig[blk->store_off + i], 8);
            }
            continue;
        }

        uint8_t litlen[DFL_NLIT], distlen[DFL_NDIST];
        int nlit = DFL_NLIT, ndist = DFL_NDIST;
        if (blk->btype == 1) {
            dfl_fixed_lengths(litlen, distlen);
        } else {
            for (uint16_t i = 0; i < blk->hdr_bits; i++)
                dfl_put(&w, (uint32_t)((blk->hdr[i >> 3] >> (i & 7)) & 1), 1);
            /* re-derive the tables from the header we just replayed */
            dfl_br_t hb;
            dfl_br_init(&hb, blk->hdr, (size_t)(blk->hdr_bits + 7) / 8);
            if (dfl_read_dynamic(&hb, litlen, distlen, &nlit, &ndist) != 0) return 0;
        }

        uint16_t lcode[DFL_NLIT], dcode[DFL_NDIST];
        dfl_gen_codes(litlen, nlit, lcode);
        dfl_gen_codes(distlen, ndist, dcode);

        for (uint32_t i = 0; i < blk->tok_count; i++) {
            const dfl_tok_t *t = &p->toks[blk->tok_start + i];
            if (t->lit < 256) {
                dfl_put_code(&w, lcode[t->lit], litlen[t->lit]);
            } else {
                int sym = 257 + t->lsym;
                dfl_put_code(&w, lcode[sym], litlen[sym]);
                dfl_put(&w, t->lextra, dfl_len_extra[t->lsym]);
                dfl_put_code(&w, dcode[t->dsym], distlen[t->dsym]);
                dfl_put(&w, t->dextra, dfl_dist_extra[t->dsym]);
            }
        }
        dfl_put_code(&w, lcode[256], litlen[256]);
    }

    if (p->tail_bits) dfl_put(&w, p->tail_value, (int)p->tail_bits);
    size_t len = dfl_bw_flush(&w);
    if (w.overflow) return 0;

    for (uint32_t i = 0; i < p->trailing; i++) {
        size_t src = orig_len - p->trailing + i;
        if (len >= cap || src >= orig_len) return 0;
        out[len++] = orig[src];
    }
    return len;
}

#endif /* PP_DEFLATE_TOKENS_H */
