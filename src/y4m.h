/* y4m.h — minimal YUV4MPEG2 header parsing plus raw-geometry parsing.
 *
 * Y4M layout: one text header line, then for every frame the literal "FRAME\n"
 * followed by the Y, U and V planes. Frame markers may legally carry per-frame
 * parameters; this parser accepts only the plain 6-byte form and says so
 * clearly when it meets anything else, rather than guessing. */
#ifndef PP_Y4M_H
#define PP_Y4M_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "codec_vid.h"

#define Y4M_MARKER     "FRAME\n"
#define Y4M_MARKER_LEN 6
#define Y4M_MAX_HDR    512

typedef struct {
    vid_geom_t geom;
    uint32_t   marker_len;              /* 6 for Y4M, 0 for headerless raw */
    uint32_t   hdr_len;                 /* bytes of text header (0 for raw) */
    uint8_t    hdr[Y4M_MAX_HDR];
} y4m_info_t;

static inline void y4m_set_chroma(vid_geom_t *g, const char *tag) {
    if (!tag || strncmp(tag, "420", 3) == 0) {
        g->cw = (g->w + 1) / 2; g->ch = (g->h + 1) / 2;
    } else if (strncmp(tag, "422", 3) == 0) {
        g->cw = (g->w + 1) / 2; g->ch = g->h;
    } else if (strncmp(tag, "444", 3) == 0) {
        g->cw = g->w; g->ch = g->h;
    } else {                            /* mono and anything else planar-luma */
        g->cw = 0; g->ch = 0;
    }
}

/* Reads the header line from an open file positioned at byte 0.
 * Returns 0 on success, -1 if this is not a Y4M stream. */
static inline int y4m_parse(FILE *f, y4m_info_t *info) {
    memset(info, 0, sizeof *info);
    uint32_t n = 0;
    int c;
    while ((c = fgetc(f)) != EOF && n < Y4M_MAX_HDR) {
        info->hdr[n++] = (uint8_t)c;
        if (c == '\n') break;
    }
    if (n < 10 || info->hdr[n - 1] != '\n') return -1;
    if (memcmp(info->hdr, "YUV4MPEG2", 9) != 0) return -1;
    info->hdr_len = n;
    info->marker_len = Y4M_MARKER_LEN;

    char line[Y4M_MAX_HDR + 1];
    memcpy(line, info->hdr, n);
    line[n - 1] = '\0';

    const char *chroma = NULL;
    for (char *tok = strtok(line, " "); tok; tok = strtok(NULL, " ")) {
        if (tok[0] == 'W') info->geom.w = atoi(tok + 1);
        else if (tok[0] == 'H') info->geom.h = atoi(tok + 1);
        else if (tok[0] == 'C') chroma = tok + 1;
    }
    if (info->geom.w <= 0 || info->geom.h <= 0) return -1;
    y4m_set_chroma(&info->geom, chroma);
    return 0;
}

/* Parses "WxH" or "WxH:fmt" (fmt = 420 | 422 | 444 | mono) for headerless raw
 * planar files, the shape most sensors and capture cards dump.
 * Returns 0 on success, -1 on a malformed spec. */
static inline int y4m_parse_geometry(const char *spec, y4m_info_t *info) {
    memset(info, 0, sizeof *info);
    char buf[64];
    size_t len = strlen(spec);
    if (len == 0 || len >= sizeof buf) return -1;
    memcpy(buf, spec, len + 1);

    char *x = strchr(buf, 'x');
    if (!x) return -1;
    *x++ = '\0';
    char *fmt = strchr(x, ':');
    if (fmt) *fmt++ = '\0';

    info->geom.w = atoi(buf);
    info->geom.h = atoi(x);
    if (info->geom.w <= 0 || info->geom.h <= 0) return -1;
    y4m_set_chroma(&info->geom, fmt);
    return 0;
}

#endif /* PP_Y4M_H */
