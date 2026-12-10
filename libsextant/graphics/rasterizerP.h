/*
 * rasterizerP.h -- paths flattened, stroked and turned into the coverage of pixels (rasterizer.c)
 *
 * What the raster device (rasterdevice.c) draws with. A path of the
 * graphics context (SXPath, user space, curves kept as cubics) is
 * flattened through a matrix into an SX_FlatPath: contours of straight
 * pieces, the curves within a tolerance in device pixels. Strokes are
 * built from a flattened path as the outline of the stroke, filled by the
 * nonzero rule. The rasterizer gives the coverage of each pixel, 0 to 1,
 * with exact horizontal coverage and SX_SUBSCANLINES samples a pixel
 * vertically. Clips are masks of that coverage; gradients are evaluated
 * at a point of their own space.
 *
 * Memory: a flattened path that cannot grow sets `failed`; its later
 * points are dropped, and its coverage is NULL.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_RASTERIZERP_H
#define SEXTANT_RASTERIZERP_H

#include <Sextant/SXGraphics.h>

/* how much the matrix scales areas, as a length: sqrt(|det|) (stroke widths) */
double SX_MatrixScale(SXMatrix m);
/* the most m lengthens a segment: the larger of its singular values */
double SX_MatrixMaxStretch(SXMatrix m);

/* ------------------------------------------------------------------ */
/* Flattened paths                                                    */
/* ------------------------------------------------------------------ */

/* closed or open contours of straight pieces, in device space */
typedef struct {
	double *points;		/* x, y pairs */
	int count, capacity;
	int closed;
} SX_Contour;

typedef struct {
	SX_Contour *contours;
	int count, capacity;
	int failed;		/* out of memory: points were dropped */
} SX_FlatPath;

void SX_InitFlatPath(SX_FlatPath *flat);
void SX_FreeFlatPath(SX_FlatPath *flat);
/* path through toDevice as straight pieces, the curves within tolerance device pixels of the true ones; flat is
 * initialized here */
void SX_FlattenPath(const SXPath *path, SXMatrix toDevice, double tolerance, SX_FlatPath *flat);
/* every point of flat through m (a stroke built in user space, taken to the device) */
void SX_TransformFlatPath(SX_FlatPath *flat, SXMatrix m);

/* ------------------------------------------------------------------ */
/* Stroking                                                           */
/* ------------------------------------------------------------------ */

/* a stroke style (SXStrokeStyle's), its lengths in the units of the flattened path stroked */
typedef struct {
	double width;
	SXLineCap cap;
	SXLineJoin join;
	double miterLimit;
	const double *dash;
	int dashCount;
	double dashOffset;
	double pixelsPerUnit;	/* the device pixels a unit spans at most, for round shapes; 0 counts as 1 */
} SX_Pen;

/* the outline of the stroke of a flattened path, added to outline (initialized by the caller), to be filled by the
 * nonzero rule */
void SX_StrokeFlatPath(const SX_FlatPath *path, const SX_Pen *pen, SX_FlatPath *outline);

/* ------------------------------------------------------------------ */
/* Rasterizing                                                        */
/* ------------------------------------------------------------------ */

#define SX_SUBSCANLINES 5	/* vertical samples a pixel row */

/*
 * The coverage by the path of the rectangle of device pixels from (left,
 * top), width x height, each contour closed: a malloc'ed array of floats,
 * row by row, coverage[0] pixel (left, top), from 0 up (overlapping
 * contours may add past 1: clamp when painting). Rows outside [*rowMin,
 * *rowMax) of the rectangle are all zero. NULL when memory runs out.
 */
float *SX_FlatPathCoverageIn(const SX_FlatPath *path, int left, int top, int width, int height, SXFillRule rule,
			     int *rowMin, int *rowMax);
/* the device pixels the path reaches: [x0, x1) x [y0, y1); 0 for an empty path */
int SX_FlatPathPixelBounds(const SX_FlatPath *path, int *x0, int *y0, int *x1, int *y1);
/* whether the path is one axis-aligned rectangle (edges anywhere): its edges then, in device pixels */
int SX_FlatPathRectangle(const SX_FlatPath *path, double *left, double *top, double *right, double *bottom);

/* ------------------------------------------------------------------ */
/* Clips                                                              */
/* ------------------------------------------------------------------ */

#define SX_CLIP_OPAQUE 255	/* a pixel that passes whole */

/* how much of each device pixel of a rectangle passes, 0 to SX_CLIP_OPAQUE; nothing outside it. coverage NULL:
 * the rectangle left, top, right, bottom passes (in device pixels, edges maybe within a pixel: that pixel passes
 * in the part it covers), [x0, x1) x [y0, y1) the pixels it reaches */
typedef struct {
	int x0, y0, x1, y1;
	unsigned char *coverage;	/* (x1 - x0) * (y1 - y0), row by row */
	double left, top, right, bottom;
} SX_ClipMask;

/* a clip of the rectangle through which nothing passes yet; 0 when memory runs out */
int SX_InitClipMask(SX_ClipMask *clip, int x0, int y0, int x1, int y1);
void SX_FreeClipMask(SX_ClipMask *clip);
/* what the path covers passes too: the union of the clip and the path; 0 out of memory */
int SX_ClipMaskAddPath(SX_ClipMask *clip, const SX_FlatPath *path, SXFillRule rule);
/* only what passes outer too passes: the intersection (outer may have no coverage: its rectangle passes) */
void SX_ClipMaskIntersect(SX_ClipMask *clip, const SX_ClipMask *outer);
/* how much of the pixel passes, 0 to 1 */
float SX_ClipMaskAt(const SX_ClipMask *clip, int x, int y);

/* ------------------------------------------------------------------ */
/* Gradients                                                          */
/* ------------------------------------------------------------------ */

/* the gradient's color at a point of its own space */
SXColor SX_GradientColorAt(const SXGradient *gradient, double x, double y);

#endif
