/* mp3_parse.h — MPEG audio layer III, taken apart down to quantised
 * coefficients and put back together bit for bit.
 *
 * Covers MPEG-1, MPEG-2 and MPEG-2.5, any bitrate except free format. Nothing
 * here interprets sound: the only question is which field each bit belongs to,
 * because knowing that is what makes the bit predictable. */
#ifndef PP_MP3_PARSE_H
#define PP_MP3_PARSE_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    int mpeg1;            /* 1 for MPEG-1, 0 for the half-rate extensions */
    int nch, ngr;
    int crc;              /* 2 CRC bytes follow the header */
    int side_len;         /* side information bytes */
    int frame_len;        /* whole frame including header */
    int sr_row;           /* row into the band tables */
    int ms, intensity;    /* joint stereo tools in use */
} mp3_hdr_t;

/* One granule of one channel. Coefficients are magnitudes in bitstream order,
 * signs apart. */
typedef struct {
    uint16_t part23;      /* bits the frame claims for this granule */
    uint16_t big_values;
    uint16_t sfc;         /* scalefac_compress */
    uint8_t  gain, win_switch, block_type, mixed;
    uint8_t  tsel[3], sbg[3], r0, r1;
    uint8_t  preflag, sf_scale, c1tab, scfsi;

    uint8_t  sf[40];      /* scalefactors actually present in the stream */
    uint8_t  sf_bits[40]; /* width of each; 0 = not transmitted */
    int      nsf;

    uint16_t nquads;
    uint16_t end;         /* 2 * big_values + 4 * nquads */
    uint16_t tail;        /* claimed bits left over after the last quad */
    uint16_t mag[576];
    uint8_t  neg[576];
} mp3_gr_t;

typedef struct {
    int mdb;              /* main_data_begin: how far back the data starts */
    int priv;             /* private bits */
    mp3_gr_t g[2][2];     /* [granule][channel] */
} mp3_frame_t;

/* ---------------- bit access, MSB first ---------------- */
typedef struct { const uint8_t *p; size_t pos, end; int bad; } mp3_br_t;  /* bits */
typedef struct { uint8_t *p; size_t pos, cap; int bad; } mp3_bw_t;

static inline uint32_t mp3_get(mp3_br_t *b, int n) {
    uint32_t v = 0;
    if (b->pos + (size_t)n > b->end) { b->bad = 1; b->pos = b->end; return 0; }
    while (n > 0) {
        int off = (int)(b->pos & 7), take = 8 - off < n ? 8 - off : n;
        uint32_t byte = b->p[b->pos >> 3];
        v = (v << take) | ((byte >> (8 - off - take)) & ((1u << take) - 1));
        b->pos += (size_t)take; n -= take;
    }
    return v;
}
/* The target must start zeroed: bits are ORed in. */
static inline void mp3_put(mp3_bw_t *b, uint32_t v, int n) {
    if (b->pos + (size_t)n > b->cap) { b->bad = 1; return; }
    while (n > 0) {
        int off = (int)(b->pos & 7), take = 8 - off < n ? 8 - off : n;
        uint32_t part = (v >> (n - take)) & ((1u << take) - 1);
        b->p[b->pos >> 3] = (uint8_t)(b->p[b->pos >> 3] | (part << (8 - off - take)));
        b->pos += (size_t)take; n -= take;
    }
}

void mp3_init(void);      /* builds the decode trees; idempotent, before threads */

/* 0 if these four bytes start a frame this codec understands. */
int mp3_parse_header(const uint8_t *p, mp3_hdr_t *h);

/* Side information. The reader needs exactly side_len bytes. Returns 0 if the
 * fields are usable. */
int  mp3_read_side(const uint8_t *p, const mp3_hdr_t *h, mp3_frame_t *f);
void mp3_write_side(uint8_t *p, const mp3_hdr_t *h, const mp3_frame_t *f);

/* Derived layout: band widths, and the first coefficient of regions 1 and 2. */
const uint8_t *mp3_bands(const mp3_hdr_t *h, const mp3_gr_t *g);
void mp3_regions(const uint8_t *bands, const mp3_gr_t *g, int *r1, int *r2);

/* Which scalefactors are transmitted and how wide: fills nsf and sf_bits. */
void mp3_sf_layout(const mp3_hdr_t *h, mp3_gr_t *g, int gr, int ch);

/* Main data of one granule. read returns 0 on success; bits returns the length
 * that write would produce, not counting the tail. */
int  mp3_read_main(mp3_br_t *b, const mp3_hdr_t *h, mp3_gr_t *g, int gr, int ch);
void mp3_write_main(mp3_bw_t *b, const mp3_hdr_t *h, const mp3_gr_t *g);
int  mp3_main_bits(const mp3_hdr_t *h, const mp3_gr_t *g);

/* Largest magnitude coefficient i can hold, given the table of its region. */
int mp3_table_max(int table);

uint16_t mp3_crc16(const uint8_t *hdr, const uint8_t *side, int side_len);

#endif /* PP_MP3_PARSE_H */
