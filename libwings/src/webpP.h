/*
 * webpP.h -- WebP pictures decoded natively (private; webp.c, its tables
 * webpdata.c made by tools/genwebp from RFC 6386 and RFC 9649)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WRASTER_WEBPP_H
#define WRASTER_WEBPP_H

#include "wraster.h"

#include <stddef.h>

/* a WebP file in memory decoded: its first frame, RGBA when it has alpha; NULL and RErrorCode when it cannot be */
RImage *R_DecodeWebP(const unsigned char *data, size_t size);
/* its canvas size from its header; 0 when it is no WebP file */
int R_WebPSize(const unsigned char *data, size_t size, int *width, int *height);

/* ---- the tables of the specifications (webpdata.c) ---- */

extern const unsigned char W_VP8KeyYModeProbs[4];
extern const unsigned char W_VP8KeyUVModeProbs[3];
extern const unsigned char W_VP8KeyBModeProbs[10 * 10 * 9];	/* [above][left][node] */
extern const unsigned char W_VP8DefaultCoeffProbs[4 * 8 * 3 * 11];	/* [plane][band][context][node] */
extern const unsigned char W_VP8CoeffUpdateProbs[4 * 8 * 3 * 11];
extern const short W_VP8DCQuant[128];
extern const short W_VP8ACQuant[128];
extern const unsigned char W_VP8CoeffBands[16];
extern const unsigned char W_VP8Zigzag[16];
extern const unsigned char W_VP8Cat1[2], W_VP8Cat2[3], W_VP8Cat3[4], W_VP8Cat4[5], W_VP8Cat5[6], W_VP8Cat6[12];
extern const unsigned char W_VP8LCodeLengthOrder[19];
extern const signed char W_VP8LDistanceMap[120 * 2];	/* (xi, yi) of each distance code */

#endif
