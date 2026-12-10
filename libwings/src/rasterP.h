/*
 * rasterP.h -- private declarations of the raster library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RASTERP_H_
#define RASTERP_H_

#include <wraster.h>
#include <stddef.h>

typedef struct RNamedColor {
	const char *name;	/* lowercase, no spaces */
	unsigned char red, green, blue;
} RNamedColor;

extern const RNamedColor R_NamedColors[];
extern const int R_NamedColorCount;

#define R_BPP(img) ((img)->format == RRGBAFormat ? 4 : 3)

/* png.c */
RImage *R_LoadPNG(const char *file);
int R_SavePNG(RImage *image, const char *file);

/* jpeg.c */
/* a whole file, malloc'ed, *size bytes; NULL and RErrorCode (RERR_OPEN, RERR_READ) when it cannot be read */
unsigned char *R_ReadFile(const char *file, size_t *size);
RImage *R_LoadJPEG(const char *file, int maxW, int maxH);
RImage *R_DecodeJPEG(const unsigned char *data, size_t size, int maxW, int maxH);

/* jpegsave.c */
int R_SaveJPEG(RImage *image, const char *file, int quality);

/* jxl.c: RERR_BADFORMAT when the file is one it does not read (lossy) */
RImage *R_LoadJXL(const char *file);

/* convert.c */
RImage *R_LoadConverted(const char *file, const char *format);

/* gif.c, bmp.c, tiff.c: a picture in memory decoded (a GIF's first frame, a TIFF's first image); NULL and RErrorCode
 * (RERR_BADFORMAT: a TIFF of a kind not read natively). Their size from their headers; 0 when they are not one */
RImage *R_DecodeGIF(const unsigned char *data, size_t size);
RImage *R_DecodeBMP(const unsigned char *data, size_t size);
RImage *R_DecodeTIFF(const unsigned char *data, size_t size);
int R_GIFSize(const unsigned char *data, size_t size, int *width, int *height);
int R_BMPSize(const unsigned char *data, size_t size, int *width, int *height);
int R_TIFFSize(const unsigned char *data, size_t size, int *width, int *height);

/* load.c */
/* an RGBA image whose every pixel is opaque made RGB (the same image); NULL stays NULL */
RImage *R_OpaqueToRGB(RImage *image);
RImage *R_LoadPNM(const char *file);
RImage *R_LoadXPM(const char *file);
int R_SavePNM(RImage *image, const char *file);
int R_SaveXPM(RImage *image, const char *file);

#endif
