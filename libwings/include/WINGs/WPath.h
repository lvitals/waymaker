/*
 * WPath.h -- vector paths: built, stroked and rasterized (path.c)
 *
 * The geometry every vector format shares: the SVG icons of libwings,
 * and the engines built on it, which reach it only through this header:
 * the graphics context of the web engine (Sextant) and the formats of the
 * document engine (Quill: PDF, PostScript, XPS, fonts).
 *
 * A W_Path keeps the segments as they were drawn, in user space, curves
 * as cubics: what a device that writes vectors (PDF, PostScript) needs.
 * W_FlattenPath turns it into a W_FlatPath, contours of straight pieces
 * through a matrix and within a tolerance in device pixels, which is what
 * strokes and the rasterizer work on. The bounding box stays in user
 * space, for what is sized by it (gradients in objectBoundingBox units).
 * Stroking turns a flattened path into the outline of its stroke, filled
 * by the nonzero rule. The rasterizer gives the coverage of each pixel, 0
 * to 1, with exact horizontal coverage and W_PATH_SUBSCANLINES samples a
 * pixel vertically.
 *
 * Gradients are evaluated at a point of their own space: the caller maps
 * device pixels there with the inverse of its transformation.
 *
 * Memory: a path that cannot grow sets `failed`; its later segments are
 * dropped, the flattened path inherits the flag, and W_FlatPathCoverage
 * gives NULL for it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WPATH_H_
#define _WPATH_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

/* ------------------------------------------------------------------ */
/* Affine transformations                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	double a, b, c, d, e, f;	/* x' = a x + c y + e, y' = b x + d y + f */
} W_Matrix;

extern const W_Matrix W_IdentityMatrix;

/* m * n: the transformation that applies n first, then m */
W_Matrix W_MatrixMultiply(W_Matrix m, W_Matrix n);
/* the inverse; the identity for a matrix that has none */
W_Matrix W_MatrixInvert(W_Matrix m);
void W_MatrixApply(W_Matrix m, double x, double y, double *outX, double *outY);
/* how much the matrix scales areas, as a length: sqrt(|det|) (stroke widths, dashes) */
double W_MatrixScale(W_Matrix m);
/* m inverted into *inverse; 0 when m flattens the plane */
int W_MatrixInverse(W_Matrix m, W_Matrix *inverse);
/* the most m lengthens a segment: the larger of its singular values */
double W_MatrixMaxStretch(W_Matrix m);

/* ------------------------------------------------------------------ */
/* Paths                                                              */
/* ------------------------------------------------------------------ */

typedef enum {
	W_VerbMove,		/* x, y */
	W_VerbLine,		/* x, y */
	W_VerbCubic,		/* x1, y1, x2, y2, x3, y3 */
	W_VerbClose
} W_PathVerb;

/* a path as it was drawn: its segments in its own (user) space, curves kept as curves */
typedef struct {
	unsigned char *verbs;	/* W_PathVerb */
	int verbCount, verbCapacity;
	double *coordinates;	/* each verb's, in order */
	int coordinateCount, coordinateCapacity;
	double x, y;		/* the current point */
	double startX, startY;	/* where the current subpath began */
	double minX, minY, maxX, maxY;	/* the bounding box of every point given, control points too */
	int hasBounds;
	int failed;		/* out of memory: segments were dropped */
} W_Path;

void W_InitPath(W_Path *path);
void W_FreePath(W_Path *path);

void W_PathMoveTo(W_Path *path, double x, double y);
/* lines and curves begin at the current point (a path without one begins at 0,0) */
void W_PathLineTo(W_Path *path, double x, double y);
void W_PathCubicTo(W_Path *path, double x1, double y1, double x2, double y2, double x3, double y3);
/* kept as the cubic that draws the same curve */
void W_PathQuadTo(W_Path *path, double qx, double qy, double x, double y);
/* the endpoint elliptical arc of SVG (SVG 1.1, appendix F.6): radii, rotation in degrees, flags; kept as cubics */
void W_PathArcTo(W_Path *path, double rx, double ry, double rotation, int largeArc, int sweep, double x, double y);
void W_PathClose(W_Path *path);
/* a closed ellipse, drawn clockwise (y down) from its rightmost point */
void W_PathEllipse(W_Path *path, double cx, double cy, double rx, double ry);
/* a closed rectangle, drawn clockwise (y down) from (x, y) */
void W_PathRectangle(W_Path *path, double x, double y, double width, double height);

/* a path flattened: closed or open contours of straight pieces, in device space */
typedef struct {
	double *points;		/* x, y pairs */
	int count, capacity;
	int closed;
} W_Contour;

typedef struct {
	W_Contour *contours;
	int count, capacity;
	double minX, minY, maxX, maxY;	/* the user space bounding box of the path it was made from */
	int hasBounds;
	int failed;		/* out of memory: points were dropped */
} W_FlatPath;

void W_InitFlatPath(W_FlatPath *flat);
void W_FreeFlatPath(W_FlatPath *flat);
/*
 * path through toDevice as straight pieces, the curves within tolerance
 * device pixels of the true ones; flat is initialized here.
 */
void W_FlattenPath(const W_Path *path, W_Matrix toDevice, double tolerance, W_FlatPath *flat);
/* every point of flat through m (a stroke built in user space, taken to the device) */
void W_TransformFlatPath(W_FlatPath *flat, W_Matrix m);

/* ------------------------------------------------------------------ */
/* Stroking                                                           */
/* ------------------------------------------------------------------ */

typedef enum {
	W_CapButt,
	W_CapRound,
	W_CapSquare
} W_LineCap;

typedef enum {
	W_JoinMiter,
	W_JoinRound,
	W_JoinBevel
} W_LineJoin;

/* lengths are in the units of the flattened path stroked: device pixels, or user space for a stroke taken to the
 * device afterwards */
typedef struct {
	double width;
	W_LineCap cap;
	W_LineJoin join;
	double miterLimit;	/* the longest miter, as a multiple of the width */
	const double *dash;	/* on and off lengths; NULL or all zero: solid */
	int dashCount;
	double dashOffset;
	double pixelsPerUnit;	/* the device pixels a unit spans at most, for round shapes; 0 counts as 1 */
} W_StrokeStyle;

/*
 * The outline of the stroke of a flattened path, added to outline
 * (initialized by the caller), to be filled by the nonzero rule. The
 * style's lengths are in the flattened path's space. The outline gets the
 * path's bounding box.
 */
void W_StrokeFlatPath(const W_FlatPath *path, const W_StrokeStyle *style, W_FlatPath *outline);

/* ------------------------------------------------------------------ */
/* Rasterizing                                                        */
/* ------------------------------------------------------------------ */

#define W_PATH_SUBSCANLINES 5	/* vertical samples a pixel row */

typedef enum {
	W_FillNonZero,
	W_FillEvenOdd
} W_FillRule;

/*
 * The coverage of every pixel of a width x height area by the path, each
 * contour closed: a malloc'ed array of width * height floats, row by row,
 * from 0 up (overlapping contours may add past 1: clamp when painting).
 * Rows outside [*rowMin, *rowMax) are all zero. NULL when memory runs out.
 */
float *W_FlatPathCoverage(const W_FlatPath *path, int width, int height, W_FillRule rule, int *rowMin, int *rowMax);
/* the same for the rectangle of device pixels from (left, top): coverage[0] is pixel (left, top); the rows are
 * the rectangle's */
float *W_FlatPathCoverageIn(const W_FlatPath *path, int left, int top, int width, int height, W_FillRule rule,
			    int *rowMin, int *rowMax);
/* the device pixels the path reaches: [x0, x1) x [y0, y1); 0 for an empty path */
int W_FlatPathPixelBounds(const W_FlatPath *path, int *x0, int *y0, int *x1, int *y1);

/* ------------------------------------------------------------------ */
/* Clips                                                              */
/* ------------------------------------------------------------------ */

#define W_CLIP_OPAQUE 255	/* a pixel that passes whole */

/*
 * A clip: how much of each device pixel of a rectangle passes, 0 to
 * W_CLIP_OPAQUE; nothing passes outside the rectangle. coverage NULL:
 * the whole rectangle passes. Clips of every vector format are made of
 * these: PDF and PostScript intersect each path with the clip before it,
 * SVG's <clipPath> is the union of its shapes, each by its own rule.
 */
typedef struct {
	int x0, y0, x1, y1;
	unsigned char *coverage;	/* (x1 - x0) * (y1 - y0), row by row */
} W_ClipMask;

/* a clip of the rectangle through which nothing passes yet; 0 when memory runs out */
int W_InitClipMask(W_ClipMask *clip, int x0, int y0, int x1, int y1);
void W_FreeClipMask(W_ClipMask *clip);
/* what the path covers (in device pixels) passes too: the union of the clip and the path; 0 out of memory */
int W_ClipMaskAddPath(W_ClipMask *clip, const W_FlatPath *path, W_FillRule rule);
/* only what passes outer too passes: the intersection (clip made by W_InitClipMask; outer may have no
 * coverage: its rectangle passes) */
void W_ClipMaskIntersect(W_ClipMask *clip, const W_ClipMask *outer);
/* how much of the pixel passes, 0 to 1 */
float W_ClipMaskAt(const W_ClipMask *clip, int x, int y);

/* ------------------------------------------------------------------ */
/* Gradients                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	float r, g, b, a;	/* 0 to 1, alpha not premultiplied */
} W_Color;

typedef enum {
	W_SpreadPad,		/* the end colors go on */
	W_SpreadReflect,	/* the gradient goes back and forth */
	W_SpreadRepeat		/* the gradient starts again */
} W_GradientSpread;

#define W_GRADIENT_STOPS_MAX 64

typedef struct {
	double offset;		/* 0 to 1, never below the previous stop's */
	W_Color color;
} W_GradientStop;

typedef struct {
	int radial;
	double x1, y1, x2, y2;		/* linear: from (x1, y1) to (x2, y2) */
	double cx, cy, r, fx, fy;	/* radial: the end circle and the focal point */
	W_GradientSpread spread;
	W_GradientStop stops[W_GRADIENT_STOPS_MAX];
	int stopCount;			/* at least one */
} W_Gradient;

/* the gradient's color at a point of its own space */
W_Color W_GradientColorAt(const W_Gradient *gradient, double x, double y);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
