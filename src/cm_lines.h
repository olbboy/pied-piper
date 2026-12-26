/* cm_lines.h — the hashed table of contexts that the byte models share.
 *
 * Slots come in lines of sixteen: one nibble of one context, so a nibble costs
 * one cache miss per context. Slot 0 tells contexts apart: a 16-bit tag, and on
 * the line of a byte's first nibble also the last byte seen here and how many
 * times running it was that one. */
#ifndef PP_CM_LINES_H
#define PP_CM_LINES_H

#include "cm.h"

/* The line for a context, looking in two places and evicting the one that has
 * learned less. `lines` is a power of two. */
CM_INLINE cm_slot_t *cm_line(cm_slot_t *slot, uint32_t lines, uint32_t h, uint32_t tag) {
    tag &= 0xFFFF0000u;
    cm_slot_t *a = slot + (size_t)(h & (lines - 1)) * 16;
    if ((a[0] & 0xFFFF0000u) == tag) return a;
    cm_slot_t *b = slot + (size_t)((h ^ 1) & (lines - 1)) * 16;
    if ((b[0] & 0xFFFF0000u) == tag) return b;
    if ((b[1] & 1023) < (a[1] & 1023)) a = b;
    a[0] = tag;
    for (int i = 1; i < 16; i++) a[i] = CM_SLOT_INIT;
    return a;
}

/* Notes in the head of a line that its context was followed by `byte`. */
CM_INLINE void cm_line_seen(cm_slot_t *head, uint32_t byte) {
    uint32_t hd = head[0], rc = hd >> 8 & 255;
    if (rc && (hd & 255) == byte) rc += rc < 255;
    else rc = 1;
    head[0] = (hd & 0xFFFF0000u) | rc << 8 | byte;
}

#endif /* PP_CM_LINES_H */
