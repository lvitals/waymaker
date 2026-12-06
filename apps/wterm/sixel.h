/*
 * sixel.h -- the decoder of sixel images (DCS P1 ; P2 ; P3 q ... ST)
 *
 * Fed the bytes after the q one at a time, as they come: an image of
 * megabytes is never held as text. No user interface code.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WTERM_SIXEL_H
#define WTERM_SIXEL_H

#include <stdint.h>

typedef struct SixelDecoder SixelDecoder;

/*
 * transparent: P2 = 1, the pixels never drawn stay transparent; else they
 * take background (premultiplied ARGB). The image is never larger than
 * maxWidth x maxHeight: what is beyond is dropped.
 */
SixelDecoder *sixel_new(int transparent, uint32_t background, int maxWidth, int maxHeight);
void sixel_put(SixelDecoder *d, unsigned char c);
/* the image, premultiplied ARGB, width x height (malloc'd; NULL when empty); the decoder freed */
uint32_t *sixel_finish(SixelDecoder *d, int *width, int *height);
void sixel_free(SixelDecoder *d);

#endif
