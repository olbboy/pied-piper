/* codec_jpg.h — codes the coefficients of a JPEG taken apart by jpg_parse.h.
 *
 * JPEG treats every 8x8 block as if nothing were known about it, except for the
 * average brightness of the block before. In truth its neighbours say a great
 * deal: the picture runs on across the block edge, detail comes where there was
 * detail, and the colour planes follow the brightness plane. */
#ifndef PP_CODEC_JPG_H
#define PP_CODEC_JPG_H

#include "cm.h"
#include "jpg_parse.h"

typedef struct jpgc_model jpgc_model_t;

/* `bytes`: size of the file or files, to size the tables. One model may serve
 * several images in turn and carries what it learned along. */
jpgc_model_t *jpgc_new(size_t bytes);
void jpgc_free(jpgc_model_t *m);

/* Writes all coefficients to `ac`, or reads them into j. 0 on success. */
int jpgc_code(jpgc_model_t *m, cm_ac_t *ac, jpg_t *j);

#endif /* PP_CODEC_JPG_H */
