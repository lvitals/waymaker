/*
 * wraster.h -- raster image library of libwings
 *
 * Part of Waymaker, derived from wrlib of Window Maker.
 * Copyright (c) 1997-2003 Alfredo K. Kojima
 * Copyright (c) 2026 Waymaker contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The X specific half of wrlib (RContext, Pixmap conversion) is gone.
 * Images are plain RGB or RGBA byte buffers. Loaders and writers for PNG,
 * XPM and PPM/PGM/PAM are built in (PNG uses an internal inflate).
 */
#ifndef RLRASTER_H_
#define RLRASTER_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WRASTER_HEADER_VERSION 30

typedef struct RColor {
	unsigned char red;
	unsigned char green;
	unsigned char blue;
	unsigned char alpha;
} RColor;

typedef struct RHSVColor {
	unsigned short hue;	/* 0-359 */
	unsigned char saturation;	/* 0-255 */
	unsigned char value;	/* 0-255 */
} RHSVColor;

typedef struct RPoint {
	int x, y;
} RPoint;

typedef struct RSegment {
	int x1, y1, x2, y2;
} RSegment;

enum RImageFormat {
	RRGBFormat,
	RRGBAFormat
};

typedef struct RImage {
	unsigned char *data;	/* row-major, 3 or 4 bytes per pixel, no padding */
	int width, height;
	enum RImageFormat format;
	RColor background;	/* used to flatten alpha when needed */
	int refCount;
} RImage;

/* gradient styles */
enum {
	RHorizontalGradient = 2,
	RVerticalGradient = 3,
	RDiagonalGradient = 4
};
#define RGRD_HORIZONTAL RHorizontalGradient
#define RGRD_VERTICAL RVerticalGradient
#define RGRD_DIAGONAL RDiagonalGradient

/* pixel operations */
enum {
	RClearOperation,	/* set the pixel */
	RCopyOperation,	/* blend with alpha */
	RNormalOperation,	/* same as copy */
	RAddOperation,
	RSubtractOperation
};

/* scaling filters */
enum {
	RBoxFilter,
	RTriangleFilter,
	RBellFilter,
	RBSplineFilter,
	RLanczos3Filter,
	RMitchellFilter
};

/* flip */
enum {
	RVerticalFlip = 1,
	RHorizontalFlip = 2
};

/* error codes */
enum {
	RERR_NONE = 0,
	RERR_OPEN = 1,
	RERR_READ = 2,
	RERR_WRITE = 3,
	RERR_NOMEMORY = 4,
	RERR_BADIMAGEFILE = 6,
	RERR_BADFORMAT = 7,
	RERR_BADINDEX = 8,
	RERR_INTERNAL = 128
};

/*
 * The error of the last call that failed, on the thread that called it:
 * pictures may be decoded on any thread (RDecodeImageData and the
 * readers it uses keep no state), each thread with its own error.
 */
#if defined(__GNUC__)
extern __thread int RErrorCode;
#else
extern int RErrorCode;
#endif
const char *RMessageForError(int errorCode);

/* --- creation / lifetime ------------------------------------------ */
RImage *RCreateImage(unsigned width, unsigned height, int alpha);
RImage *RCreateImageFromData(unsigned width, unsigned height, int alpha,
			     const unsigned char *data);	/* copies */
/* data (malloc'ed, width x height x 3 or 4 bytes) taken, not copied: freed with the image; NULL (data freed) when
 * the size is not one an image has or memory runs out */
RImage *RCreateImageWithData(unsigned width, unsigned height, int alpha, unsigned char *data);
/* the image released, its pixels kept and given (malloc'ed, the caller frees them): without a copy when nothing
 * else holds the image, copied when something does; NULL when memory runs out */
unsigned char *RReleaseImageTakingData(RImage *image);
RImage *RRetainImage(RImage *image);
void RReleaseImage(RImage *image);
RImage *RCloneImage(RImage *image);
RImage *RGetSubImage(RImage *image, int x, int y, unsigned width, unsigned height);
int RImageHasAlpha(const RImage *image);
void RSetImageBackground(RImage *image, const RColor *color);

/* --- loading / saving --------------------------------------------- */
char **RSupportedFileFormats(void);	/* NULL terminated, static */
char *RGetImageFileFormat(const char *file);	/* static string or NULL */
/* the format of an image in memory, by its first bytes: "PNG", "JPEG"... (static) or NULL */
char *RGetImageDataFormat(const void *data, size_t size);
/* the size in pixels of an image in memory, from its header when it has one (PNG, JPEG); 0 when unknown */
int RGetImageDataSize(const void *data, size_t size, int *width, int *height);
/* an image in memory decoded: PNG, JPEG, WebP, GIF, BMP, TIFF and SVG; NULL and RErrorCode (RERR_BADFORMAT for another format) */
RImage *RDecodeImageData(const void *data, size_t size);
/* the formats RDecodeImageData decodes, by RGetImageDataFormat's names; NULL terminated, static */
char **RSupportedDataFormats(void);
RImage *RLoadImage(const char *file, int index);
/* SVG documents at a size (0, 0: their own; one 0: keep the aspect ratio) */
RImage *RLoadSVG(const char *file, int width, int height);
RImage *RRenderSVG(const char *data, size_t length, int width, int height);
/* the natural width, height (below 0: none) and ratio (0: none) of an SVG document as an image; 0 when not one */
int RGetSVGDataSize(const char *data, size_t length, double *width, double *height, double *ratio);
/* any format; scalable ones (SVG) are rendered at width x height, others loaded as they are */
RImage *RLoadImageAtSize(const char *file, int width, int height);

/*
 * The colors of the place an icon is drawn on. Icon themes made for KDE
 * (Breeze and the many derived from it) paint with currentColor under the
 * classes of a style sheet whose id is "current-color-scheme"
 * (.ColorScheme-Text, -Background, -Highlight...): the program drawing
 * the icon gives that sheet its own colors, so the icon has the ink of the
 * text beside it. The classes not named here (-PositiveText,
 * -NegativeText...) keep the values of the file.
 */
typedef struct RIconColors {
	RColor text;	/* .ColorScheme-Text */
	RColor background;	/* .ColorScheme-Background */
	RColor highlight;	/* .ColorScheme-Highlight */
	RColor highlightedText;	/* .ColorScheme-HighlightedText */
	RColor accent;	/* .ColorScheme-Accent */
} RIconColors;

RImage *RRenderSVGWithColors(const char *data, size_t length, int width, int height, const RIconColors *colors);
RImage *RLoadSVGWithColors(const char *file, int width, int height, const RIconColors *colors);
/* RLoadImageAtSize, an SVG document drawn with the colors given (NULL: its own) */
RImage *RLoadIconAtSize(const char *file, int width, int height, const RIconColors *colors);
/*
 * The same, and *inInk (when not NULL) 1 when all that the document drew
 * is in colors->text: a monochrome icon that follows the text (KDE's
 * current-color-scheme), drawn as text is; 0 for any other color, a
 * gradient, a picture (not SVG) or no colors given
 */
RImage *RRenderSVGInColors(const char *data, size_t length, int width, int height, const RIconColors *colors, int *inInk);
RImage *RLoadSVGInColors(const char *file, int width, int height, const RIconColors *colors, int *inInk);
RImage *RLoadIconInColors(const char *file, int width, int height, const RIconColors *colors, int *inInk);
RImage *RCreateImageFromXPMData(char **xpmData);
RImage *RCreateImageFromPNGData(const unsigned char *data, size_t size);
/* a zlib stream (RFC 1950) decoded, maxOut bytes at most (0: no limit): malloc'd, NULL when bad or longer */
unsigned char *RZlibDecode(const unsigned char *in, size_t inLen, size_t *outLen, size_t maxOut);
int RSaveImage(RImage *image, const char *filename, const char *format);
/* Encodes as PNG in memory; *size receives the length. Free with free(). */
unsigned char *RSavePNGToMemory(RImage *image, size_t *size);
/* a PNG with tEXt chunks (keys and values NULL ended); the text of one of a PNG file, new (free) or NULL */
int RSavePNGWithText(RImage *image, const char *file, const char *const *keys, const char *const *values);
char *RPNGText(const char *file, const char *key);
/* Baseline JPEG (quality 1-100, libjpeg's scale; RSaveImage's "JPEG" is 90), translucent
 * pixels over black. In memory: free with free(). */
unsigned char *RSaveJPEGToMemory(RImage *image, int quality, size_t *size);
int RSaveJPEG(RImage *image, const char *filename, int quality);

/* --- pixel access and drawing ------------------------------------- */
int RGetPixel(RImage *image, int x, int y, RColor *color);
void RPutPixel(RImage *image, int x, int y, const RColor *color);
void ROperatePixel(RImage *image, int operation, int x, int y, const RColor *color);
void RPutPixels(RImage *image, const RPoint *points, int npoints, int mode, const RColor *color);
void ROperatePixels(RImage *image, int operation, const RPoint *points, int npoints,
		    int mode, const RColor *color);
int RDrawLine(RImage *image, int x0, int y0, int x1, int y1, const RColor *color);
int ROperateLine(RImage *image, int operation, int x0, int y0, int x1, int y1,
		 const RColor *color);
void RDrawLines(RImage *image, const RPoint *points, int npoints, int mode, const RColor *color);
void ROperateLines(RImage *image, int operation, const RPoint *points, int npoints,
		   int mode, const RColor *color);
void RDrawSegments(RImage *image, const RSegment *segs, int nsegs, const RColor *color);
void ROperateRectangle(RImage *image, int operation, int x0, int y0, int x1, int y1,
		       const RColor *color);
void RFillRectangle(RImage *image, int x, int y, unsigned width, unsigned height,
		    const RColor *color);
void RClearImage(RImage *image, const RColor *color);
void RFillImage(RImage *image, const RColor *color);	/* alpha blended */
#define RCoordinatesFromPrevious 1	/* mode for the poly functions */
#define RAbsoluteCoordinates 0

/* --- compositing ---------------------------------------------------- */
void RCombineImages(RImage *image, RImage *src);
void RCombineImagesWithOpaqueness(RImage *image, RImage *src, int opaqueness);
void RCombineArea(RImage *image, RImage *src, int sx, int sy, unsigned width,
		  unsigned height, int dx, int dy);
void RCopyArea(RImage *image, RImage *src, int sx, int sy, unsigned width,
	       unsigned height, int dx, int dy);
void RCombineAreaWithOpaqueness(RImage *image, RImage *src, int sx, int sy,
				unsigned width, unsigned height, int dx, int dy, int opaqueness);
void RCombineImageWithColor(RImage *image, const RColor *color);
int RBevelImage(RImage *image, int bevel_type);
void RLightImage(RImage *image, const RColor *color);
void RDimImage(RImage *image, float amount);	/* toward gray, 0..1 */
#define RBEV_SUNKEN (-1)
#define RBEV_RAISED 1
#define RBEV_RAISED2 2
#define RBEV_RAISED3 3

/* --- geometry -------------------------------------------------------- */
RImage *RScaleImage(RImage *image, unsigned newWidth, unsigned newHeight);
RImage *RSmoothScaleImage(RImage *src, unsigned newWidth, unsigned newHeight);
void RSetSmoothScaleFilter(int type);
RImage *RRotateImage(RImage *image, float angle);
RImage *RFlipImage(RImage *source, int mode);
RImage *RMakeTiledImage(RImage *tile, unsigned width, unsigned height);
RImage *RMakeCenteredImage(RImage *image, unsigned width, unsigned height, const RColor *color);

/* --- gradients ------------------------------------------------------- */
RImage *RRenderGradient(unsigned width, unsigned height, const RColor *from,
			const RColor *to, int style);
RImage *RRenderMultiGradient(unsigned width, unsigned height, RColor **colors, int style);
RImage *RRenderInterwovenGradient(unsigned width, unsigned height, RColor colors1[2],
				  int thickness1, RColor colors2[2], int thickness2);

/* --- color conversion ----------------------------------------------- */
void RRGBtoHSV(const RColor *color, RHSVColor *hsv);
void RHSVtoRGB(const RHSVColor *hsv, RColor *rgb);
/* Parses "#rgb", "#rrggbb", "#rrrrggggbbbb", "rgb:r/g/b" or an X11 color
 * name ("gray80", "dark slate blue"). Returns 1 on success. */
int RParseColor(const char *spec, RColor *color);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
