/* cm_tree.h — codes small numbers bit by bit under a handful of contexts, for
 * everything that is neither bulk data nor worth a model of its own. */
#ifndef PP_CM_TREE_H
#define PP_CM_TREE_H

#include "cm.h"

#define CT_N     8             /* contexts */
#define CT_BITS  14
#define CT_IDS   32            /* kinds of number, each with weights of its own */

typedef struct {
    cm_slot_t s[CT_N][1 << CT_BITS];
    int32_t   w0[CT_IDS][256][CT_N + 1], w1[CT_IDS][16][CT_N + 1];
} cm_tree_t;

static inline void cm_tree_init(cm_tree_t *t) {
    cm_slots_init(&t->s[0][0], (size_t)CT_N << CT_BITS);
    for (int i = 0; i < CT_IDS; i++)
        for (int k = 0; k < CT_N; k++) {
            for (int n = 0; n < 256; n++) t->w0[i][n][k] = CM_W_ONE / 4;
            for (int n = 0; n < 16; n++) t->w1[i][n][k] = CM_W_ONE / 4;
        }
}

/* `v` of `nbits` <= 16 bits, or returns the one decoded. */
static inline uint32_t cm_tree_code(cm_tree_t *t, cm_ac_t *ac, uint32_t v, int nbits, int id,
                                    const uint32_t ctx[CT_N]) {
    uint32_t node = 1;
    for (int b = nbits - 1; b >= 0; b--) {
        int bit = (int)(v >> b & 1), x[CT_N + 1];
        cm_slot_t *s[CT_N];
        for (int k = 0; k < CT_N; k++) {
            uint32_t h = cm_hash(cm_hash(ctx[k], (uint32_t)(id * CT_N + k)), node);
            s[k] = &t->s[k][h >> (32 - CT_BITS)];
            int n = (int)(*s[k] & 1023);
            x[k] = cm_slot_st(*s[k]) * (2 * n + 1) / (2 * n + 3);
        }
        x[CT_N] = 128;
        int32_t *w0 = t->w0[id][node & 255], *w1 = t->w1[id][b];
        int o0 = cm_dot(x, w0, CT_N + 1), o1 = cm_dot(x, w1, CT_N + 1);
        bit = cm_ac_code(ac, bit, (uint32_t)cm_squash((o0 + o1) / 2));
        int g = bit ? 65535 : 0;
        cm_train(w0, x, CT_N + 1, (g - cm_squash(o0)) >> 3);
        cm_train(w1, x, CT_N + 1, (g - cm_squash(o1)) >> 4);
        for (int k = 0; k < CT_N; k++) cm_slot_update(s[k], bit, 250);
        node = node * 2 + (uint32_t)bit;
    }
    return node - (1u << nbits);
}

/* Any size: the number of bits first, then the bits, unpredicted. */
static inline uint32_t cm_tree_big(cm_tree_t *t, cm_ac_t *ac, uint32_t v, int id, const uint32_t ctx[CT_N]) {
    uint32_t l = v ? 32 - (uint32_t)__builtin_clz(v) : 0, r = 1;
    l = cm_tree_code(t, ac, l, 6, id, ctx);
    if (!l || l > 32) return 0;
    for (int b = (int)l - 2; b >= 0; b--) r = r * 2 + (uint32_t)cm_ac_code(ac, (int)(v >> b & 1), 32768);
    return r;
}

#endif /* PP_CM_TREE_H */
