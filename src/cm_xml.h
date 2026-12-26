/* cm_xml.h — where in a piece of XML the next byte is, for the byte model.
 *
 * Never wrong, only more or less useful: any bytes will do, and a file that is
 * not XML just gives contexts that say little. */
#ifndef PP_CM_XML_H
#define PP_CM_XML_H

#include "cm.h"

#define XML_MULT 0x2F0B4C47u

enum { XML_TEXT, XML_NAME, XML_GAP, XML_ATTR, XML_VALUE };

typedef struct {
    uint32_t tag[64];              /* names of the elements that are open, hashed */
    int      depth, kind, closing;
    uint32_t name, attr, sib;      /* being read; the element closed last */
    uint32_t key;                  /* what the bytes that come now belong to */
    uint32_t seen, last;           /* hash of what there is of it; that of the piece before */
    int      pos;                  /* bytes into it */
    uint32_t above;                /* where the same went on the last time, or 0 */
    uint32_t at[4096];             /* where each key was seen last */
} xml_t;

#define XML_TAG(x) ((x)->tag[(x)->depth & 63])

CM_INLINE void xml_begin(xml_t *x, uint32_t key, uint32_t i) {
    uint32_t *l = &x->at[cm_hash(key, 77) >> 20];
    x->key = key; x->seen = 0; x->pos = 0;
    x->above = *l; *l = i;
}

/* Takes in byte `c`, behind `before`, after which `i` bytes have gone by. */
CM_INLINE void xml_step(xml_t *x, int c, int before, uint32_t i) {
    x->pos++; x->seen = (x->seen + (uint32_t)c + 1) * XML_MULT;
    if (x->above) x->above++;
    if (x->kind == XML_VALUE) {
        if (c != '"') return;
        x->last = x->seen; x->kind = XML_GAP;
        xml_begin(x, cm_hash(XML_TAG(x), x->attr + 5), i);
    } else if (c == '<') {
        x->last = x->seen; x->kind = XML_NAME; x->name = 0; x->closing = 0;
        xml_begin(x, cm_hash(XML_TAG(x), x->sib), i);
    } else if (x->kind == XML_TEXT) {
        return;
    } else if (c == '>') {
        if (before == '/' || before == '?' || x->closing) { x->sib = XML_TAG(x); x->depth--; }
        else x->sib = 0;
        x->kind = XML_TEXT;
        xml_begin(x, cm_hash(XML_TAG(x), 0x55 + x->sib), i);
    } else if (x->kind == XML_NAME) {
        if (c == '/') x->closing |= before == '<';
        else if (c == ' ') { x->kind = XML_ATTR; x->attr = 0; xml_begin(x, cm_hash(XML_TAG(x), 3), i); }
        else if (!x->closing) {
            if (!x->name) x->depth++;
            x->name = (x->name + (uint32_t)c + 1) * XML_MULT;
            XML_TAG(x) = x->name;
        }
    } else if (x->kind == XML_GAP) {
        if (c != ' ') return;
        x->kind = XML_ATTR;
        xml_begin(x, cm_hash(XML_TAG(x), x->attr + 3), i);
        x->attr = 0;
    } else if (c == '"') {
        x->kind = XML_VALUE;
        xml_begin(x, cm_hash(XML_TAG(x), x->attr), i);
    } else if (c != '=') x->attr = (x->attr + (uint32_t)c + 1) * XML_MULT;
}

#endif /* PP_CM_XML_H */
