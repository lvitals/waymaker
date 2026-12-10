/*
 * rasterizer.c -- paths flattened, stroked and rasterized (rasterizerP.h)
 *
 * Curves are flattened in device space into enough straight pieces to
 * stay within the tolerance. Strokes are built as pieces that all turn
 * the same way (a quadrilateral per segment, a wedge or a disc per join,
 * the caps), so that filling them nonzero joins them without seams. The
 * rasterizer walks SX_SUBSCANLINES lines a pixel row, finds where each
 * crosses the edges, and adds to every pixel the exact part of its width
 * that is inside.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterizerP.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* two points this close, device pixels, are one: no zero length edges */
#define SAME_POINT_DISTANCE 1e-9

#define CONTOUR_FIRST_CAPACITY 16	/* points */
#define PATH_FIRST_CAPACITY 8		/* contours */
#define EDGES_FIRST_CAPACITY 64

/*
 * A cubic flattened into n pieces strays from the curve by about its
 * control polygon length over n squared: n = sqrt(length / tolerance),
 * with a margin for the curvature the length misses. A ceiling bounds the
 * work for huge curves (a page-sized arc at a high zoom).
 */
#define CURVE_PIECES_MARGIN 1.5
#define CURVE_PIECES_MAX 200

/* round joins and caps: a polygon of one side per half pixel of radius, within bounds */
#define DISC_SIDES_PER_PIXEL 2
#define DISC_SIDES_MIN 8
#define DISC_SIDES_MAX 64
/* an angle this flat makes no miter: its tip would be at infinity */
#define MITER_FLAT_ANGLE 1e-6

/* ------------------------------------------------------------------ */
/* Matrices                                                           */
/* ------------------------------------------------------------------ */

double SX_MatrixScale(SXMatrix m)
{
	return sqrt(fabs(m.a * m.d - m.b * m.c));
}

double SX_MatrixMaxStretch(SXMatrix m)
{
	/* the larger singular value: the square root of the larger eigenvalue of the transpose times m */
	double p = m.a * m.a + m.b * m.b, q = m.c * m.c + m.d * m.d, r = m.a * m.c + m.b * m.d;
	double mean = (p + q) / 2, spread = hypot((p - q) / 2, r);

	return sqrt(mean + spread);
}

/* the coordinates each verb takes */
static const int verbCoordinates[] = { [SXVerbMove] = 2, [SXVerbLine] = 2, [SXVerbCubic] = 6, [SXVerbClose] = 0 };

/* ------------------------------------------------------------------ */
/* Flattening                                                         */
/* ------------------------------------------------------------------ */

void SX_InitFlatPath(SX_FlatPath *flat)
{
	memset(flat, 0, sizeof(*flat));
}

void SX_FreeFlatPath(SX_FlatPath *flat)
{
	for (int i = 0; i < flat->count; i++)
		free(flat->contours[i].points);
	free(flat->contours);
	SX_InitFlatPath(flat);
}

static void addPoint(SX_FlatPath *flat, SX_Contour *c, double x, double y)
{
	if (c->count > 0 && fabs(c->points[2 * c->count - 2] - x) < SAME_POINT_DISTANCE
	    && fabs(c->points[2 * c->count - 1] - y) < SAME_POINT_DISTANCE)
		return;
	if (c->count == c->capacity) {
		int capacity = c->capacity ? c->capacity * 2 : CONTOUR_FIRST_CAPACITY;
		double *grown = realloc(c->points, sizeof(double) * 2 * (size_t)capacity);

		if (grown == NULL) {
			flat->failed = 1;
			return;
		}
		c->points = grown;
		c->capacity = capacity;
	}
	c->points[2 * c->count] = x;
	c->points[2 * c->count + 1] = y;
	c->count++;
}

/* a new, empty contour at the end; NULL when out of memory */
static SX_Contour *newContour(SX_FlatPath *flat)
{
	if (flat->count == flat->capacity) {
		int capacity = flat->capacity ? flat->capacity * 2 : PATH_FIRST_CAPACITY;
		SX_Contour *grown = realloc(flat->contours, sizeof(SX_Contour) * (size_t)capacity);

		if (grown == NULL) {
			flat->failed = 1;
			return NULL;
		}
		flat->contours = grown;
		flat->capacity = capacity;
	}
	memset(&flat->contours[flat->count], 0, sizeof(SX_Contour));
	return &flat->contours[flat->count++];
}

/* a cubic from the device point (p0x, p0y) as straight pieces within the tolerance */
static void flattenCubic(SX_FlatPath *flat, SX_Contour *c, double tolerance, double p0x, double p0y, double p1x,
			 double p1y, double p2x, double p2y, double p3x, double p3y)
{
	double length = hypot(p1x - p0x, p1y - p0y) + hypot(p2x - p1x, p2y - p1y) + hypot(p3x - p2x, p3y - p2y);
	int pieces = (int)(sqrt(length / tolerance) * CURVE_PIECES_MARGIN) + 1;

	if (pieces > CURVE_PIECES_MAX)
		pieces = CURVE_PIECES_MAX;
	for (int i = 1; i <= pieces; i++) {
		double t = (double)i / pieces, u = 1 - t;

		/* the Bernstein form of the cubic */
		addPoint(flat, c, u * u * u * p0x + 3 * u * u * t * p1x + 3 * u * t * t * p2x + t * t * t * p3x,
			 u * u * u * p0y + 3 * u * u * t * p1y + 3 * u * t * t * p2y + t * t * t * p3y);
	}
}

void SX_FlattenPath(const SXPath *path, SXMatrix toDevice, double tolerance, SX_FlatPath *flat)
{
	const double *p = path->coordinates;
	double x = 0, y = 0, startX = 0, startY = 0;	/* the current point and the subpath's start, user space */
	SX_Contour *c = NULL;

	SX_InitFlatPath(flat);
	for (int i = 0; i < path->verbCount; i++) {
		SXPathVerb verb = (SXPathVerb)path->verbs[i];
		double dx, dy;

		switch (verb) {
		case SXVerbMove:
			x = startX = p[0];
			y = startY = p[1];
			c = newContour(flat);
			if (c) {
				SXMatrixApply(toDevice, x, y, &dx, &dy);
				addPoint(flat, c, dx, dy);
			}
			break;
		case SXVerbLine:
			x = p[0];
			y = p[1];
			if (c) {
				SXMatrixApply(toDevice, x, y, &dx, &dy);
				addPoint(flat, c, dx, dy);
			}
			break;
		case SXVerbCubic:
			if (c) {
				double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;

				SXMatrixApply(toDevice, x, y, &p0x, &p0y);
				SXMatrixApply(toDevice, p[0], p[1], &p1x, &p1y);
				SXMatrixApply(toDevice, p[2], p[3], &p2x, &p2y);
				SXMatrixApply(toDevice, p[4], p[5], &p3x, &p3y);
				flattenCubic(flat, c, tolerance, p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y);
			}
			x = p[4];
			y = p[5];
			break;
		case SXVerbClose:
			/* the contour is closed; a segment after it, without a move, goes on from its start */
			if (c)
				c->closed = 1;
			x = startX;
			y = startY;
			break;
		}
		p += verbCoordinates[verb];
	}
}

void SX_TransformFlatPath(SX_FlatPath *flat, SXMatrix m)
{
	for (int i = 0; i < flat->count; i++) {
		SX_Contour *c = &flat->contours[i];

		for (int j = 0; j < c->count; j++)
			SXMatrixApply(m, c->points[2 * j], c->points[2 * j + 1], &c->points[2 * j], &c->points[2 * j + 1]);
	}
}

/* ------------------------------------------------------------------ */
/* Stroking                                                           */
/* ------------------------------------------------------------------ */

/* a closed polygon of device points, turned counterclockwise so that the pieces of a stroke add up */
static void orientedPolygon(SX_FlatPath *out, const double *xy, int n)
{
	SX_Contour *c = newContour(out);
	double area = 0;

	if (c == NULL)
		return;
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;

		area += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1];
	}
	if (area < 0)
		for (int i = n - 1; i >= 0; i--)
			addPoint(out, c, xy[2 * i], xy[2 * i + 1]);
	else
		for (int i = 0; i < n; i++)
			addPoint(out, c, xy[2 * i], xy[2 * i + 1]);
	c->closed = 1;
}

/* a disc of radius r; pen->pixelsPerUnit sets how many sides it needs */
static void disc(SX_FlatPath *out, double x, double y, double r, const SX_Pen *pen)
{
	double pixelsPerUnit = pen->pixelsPerUnit > 0 ? pen->pixelsPerUnit : 1;
	double xy[2 * DISC_SIDES_MAX];
	int n = (int)(r * pixelsPerUnit * DISC_SIDES_PER_PIXEL) + DISC_SIDES_MIN;

	if (n > DISC_SIDES_MAX)
		n = DISC_SIDES_MAX;
	for (int i = 0; i < n; i++) {
		xy[2 * i] = x + r * cos(2 * M_PI * i / n);
		xy[2 * i + 1] = y + r * sin(2 * M_PI * i / n);
	}
	orientedPolygon(out, xy, n);
}

/* the rectangle of one segment; a square cap extends it by half the width at that end */
static void segment(SX_FlatPath *out, double x0, double y0, double x1, double y1, double hw, SXLineCap capStart,
		    SXLineCap capEnd)
{
	double dx = x1 - x0, dy = y1 - y0, len = hypot(dx, dy), nx, ny, ex0 = 0, ey0 = 0, ex1 = 0, ey1 = 0;
	double q[8];

	if (len < SAME_POINT_DISTANCE)
		return;
	nx = -dy / len * hw;
	ny = dx / len * hw;
	if (capStart == SXCapSquare) {
		ex0 = -dx / len * hw;
		ey0 = -dy / len * hw;
	}
	if (capEnd == SXCapSquare) {
		ex1 = dx / len * hw;
		ey1 = dy / len * hw;
	}
	q[0] = x0 + nx + ex0;
	q[1] = y0 + ny + ey0;
	q[2] = x1 + nx + ex1;
	q[3] = y1 + ny + ey1;
	q[4] = x1 - nx + ex1;
	q[5] = y1 - ny + ey1;
	q[6] = x0 - nx + ex0;
	q[7] = y0 - ny + ey0;
	orientedPolygon(out, q, 4);
}

/* what fills the outer side of the corner at b, between segments a-b and b-c */
static void join(SX_FlatPath *out, const double *a, const double *b, const double *c, double hw,
		 const SX_Pen *pen)
{
	SXLineJoin kind = pen->join;
	double miterLimit = pen->miterLimit;
	double d1x = b[0] - a[0], d1y = b[1] - a[1], d2x = c[0] - b[0], d2y = c[1] - b[1];
	double l1 = hypot(d1x, d1y), l2 = hypot(d2x, d2y), cross, n1x, n1y, n2x, n2y;
	double wedge[8];

	if (l1 < SAME_POINT_DISTANCE || l2 < SAME_POINT_DISTANCE)
		return;
	if (kind == SXJoinRound) {
		disc(out, b[0], b[1], hw, pen);
		return;
	}
	cross = d1x * d2y - d1y * d2x;
	n1x = -d1y / l1 * hw;
	n1y = d1x / l1 * hw;
	n2x = -d2y / l2 * hw;
	n2y = d2x / l2 * hw;
	if (cross > 0) {	/* the outer side is the other one */
		n1x = -n1x;
		n1y = -n1y;
		n2x = -n2x;
		n2y = -n2y;
	}
	wedge[0] = b[0];
	wedge[1] = b[1];
	wedge[2] = b[0] + n1x;
	wedge[3] = b[1] + n1y;
	if (kind == SXJoinMiter) {
		/* the tip where the outer edges meet, within the limit: the ratio of the miter's length to
		 * the width is 1 / sin(inner angle / 2) */
		double cosTurn = (d1x * d2x + d1y * d2y) / (l1 * l2), half = sqrt((1 + cosTurn) / 2);

		if (half > MITER_FLAT_ANGLE && 1 / half <= miterLimit) {
			double mx = n1x + n2x, my = n1y + n2y, ml = hypot(mx, my), len = hw / half;

			if (ml > SAME_POINT_DISTANCE) {
				wedge[4] = b[0] + mx / ml * len;
				wedge[5] = b[1] + my / ml * len;
				wedge[6] = b[0] + n2x;
				wedge[7] = b[1] + n2y;
				orientedPolygon(out, wedge, 4);
				return;
			}
		}
	}
	/* a bevel, and a miter past its limit */
	wedge[4] = b[0] + n2x;
	wedge[5] = b[1] + n2y;
	orientedPolygon(out, wedge, 3);
}

/* the outline of a polyline of n points */
static void strokePolyline(SX_FlatPath *out, const double *p, int n, int closed, double hw, const SX_Pen *pen)
{
	int segs = closed ? n : n - 1;

	if (n == 1) {
		/* a zero length subpath: only round and square caps show it */
		if (pen->cap == SXCapRound) {
			disc(out, p[0], p[1], hw, pen);
		} else if (pen->cap == SXCapSquare) {
			double q[8] = { p[0] - hw, p[1] - hw, p[0] + hw, p[1] - hw, p[0] + hw, p[1] + hw, p[0] - hw, p[1] + hw };

			orientedPolygon(out, q, 4);
		}
		return;
	}
	for (int i = 0; i < segs; i++) {
		const double *a = p + 2 * i, *b = p + 2 * ((i + 1) % n);

		segment(out, a[0], a[1], b[0], b[1], hw, !closed && i == 0 ? pen->cap : SXCapButt,
			!closed && i == segs - 1 ? pen->cap : SXCapButt);
	}
	for (int i = closed ? 0 : 1; i < (closed ? n : n - 1); i++)
		join(out, p + 2 * ((i + n - 1) % n), p + 2 * i, p + 2 * ((i + 1) % n), hw, pen);
	if (!closed && pen->cap == SXCapRound) {
		disc(out, p[0], p[1], hw, pen);
		disc(out, p[2 * n - 2], p[2 * n - 1], hw, pen);
	}
}

/* a contour cut by the dash pattern, each dash stroked as an open polyline */
static void dashContour(SX_FlatPath *out, const SX_Contour *c, double hw, const SX_Pen *pen)
{
	const double *dash = pen->dash;
	int nDash = pen->dashCount, k = 0, segs = c->closed ? c->count : c->count - 1;
	/* a dash holds at most every point of the contour, twice around a closed one, and its two ends */
	size_t runCapacity = 2 * ((size_t)c->count + 2) * 2;
	double *run = malloc(sizeof(double) * runCapacity), total = 0, pos;
	size_t nr = 0;
	int on = 1;

	if (run == NULL) {
		out->failed = 1;
		return;
	}
	for (int i = 0; i < nDash; i++)
		total += dash[i];
	if (total <= 0) {	/* negative lengths: no pattern to follow */
		free(run);
		return;
	}
	pos = fmod(pen->dashOffset, total);
	if (pos < 0)
		pos += total;
	while (pos >= dash[k]) {
		pos -= dash[k];
		k = (k + 1) % nDash;
		on = !on;
	}
	pos = dash[k] - pos;	/* what is left of the current dash */
	if (on) {
		run[nr++] = c->points[0];
		run[nr++] = c->points[1];
	}
	for (int i = 0; i < segs; i++) {
		double x0 = c->points[2 * i], y0 = c->points[2 * i + 1];
		double x1 = c->points[2 * ((i + 1) % c->count)], y1 = c->points[2 * ((i + 1) % c->count) + 1];
		double len = hypot(x1 - x0, y1 - y0), done = 0;

		while (len - done > pos) {
			double t = (done + pos) / len, x = x0 + (x1 - x0) * t, y = y0 + (y1 - y0) * t;

			if (on) {
				run[nr++] = x;
				run[nr++] = y;
				strokePolyline(out, run, (int)(nr / 2), 0, hw, pen);
				nr = 0;
			} else {
				nr = 0;
				run[nr++] = x;
				run[nr++] = y;
			}
			done += pos;
			k = (k + 1) % nDash;
			on = !on;
			pos = dash[k];
		}
		pos -= len - done;
		if (on) {
			if (nr >= runCapacity - 2) {
				strokePolyline(out, run, (int)(nr / 2), 0, hw, pen);
				run[0] = run[nr - 2];
				run[1] = run[nr - 1];
				nr = 2;
			}
			run[nr++] = x1;
			run[nr++] = y1;
		}
	}
	if (on && nr >= 4)
		strokePolyline(out, run, (int)(nr / 2), 0, hw, pen);
	free(run);
}

static int dashed(const SX_Pen *pen)
{
	if (pen->dash == NULL)
		return 0;
	for (int i = 0; i < pen->dashCount; i++)
		if (pen->dash[i] > 0)
			return 1;
	return 0;
}

void SX_StrokeFlatPath(const SX_FlatPath *path, const SX_Pen *pen, SX_FlatPath *outline)
{
	double hw = pen->width / 2;

	for (int i = 0; i < path->count; i++) {
		const SX_Contour *c = &path->contours[i];

		if (c->count == 0)
			continue;
		if (dashed(pen))
			dashContour(outline, c, hw, pen);
		else
			strokePolyline(outline, c->points, c->count, c->closed, hw, pen);
	}
	if (path->failed)
		outline->failed = 1;
}

/* ------------------------------------------------------------------ */
/* Rasterizing                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
	double x0, y0, x1, y1;	/* y0 < y1 */
	int direction;		/* +1 drawn downward, -1 upward */
} Edge;

/* every edge of the path that is not horizontal, top to bottom; NULL when out of memory */
static Edge *collectEdges(const SX_FlatPath *path, int *count, double *top, double *bottom)
{
	int capacity = EDGES_FIRST_CAPACITY, n = 0;
	Edge *edges = malloc(sizeof(Edge) * (size_t)capacity);

	*top = HUGE_VAL;
	*bottom = -HUGE_VAL;
	for (int i = 0; edges && i < path->count; i++) {
		const SX_Contour *c = &path->contours[i];

		if (c->count < 2)
			continue;
		for (int j = 0; j < c->count; j++) {
			/* filling closes every contour */
			double x0 = c->points[2 * j], y0 = c->points[2 * j + 1];
			double x1 = c->points[2 * ((j + 1) % c->count)], y1 = c->points[2 * ((j + 1) % c->count) + 1];
			Edge *e;

			if (y0 == y1)
				continue;
			if (n == capacity) {
				Edge *grown = realloc(edges, sizeof(Edge) * (size_t)capacity * 2);

				if (grown == NULL) {
					free(edges);
					return NULL;
				}
				edges = grown;
				capacity *= 2;
			}
			e = &edges[n++];
			if (y0 < y1) {
				*e = (Edge){ x0, y0, x1, y1, 1 };
			} else {
				*e = (Edge){ x1, y1, x0, y0, -1 };
			}
			if (e->y0 < *top)
				*top = e->y0;
			if (e->y1 > *bottom)
				*bottom = e->y1;
		}
	}
	*count = n;
	return edges;
}

/* the crossings of a scanline sorted left to right, with their directions (insertion sort: few a line) */
static void sortCrossings(double *xs, int *directions, int n)
{
	for (int a = 1; a < n; a++)
		for (int b = a; b > 0 && xs[b - 1] > xs[b]; b--) {
			double t = xs[b];
			int td = directions[b];

			xs[b] = xs[b - 1];
			xs[b - 1] = t;
			directions[b] = directions[b - 1];
			directions[b - 1] = td;
		}
}

/* the span [xa, xb) of one scanline added to a row, each pixel by the part of its width it covers */
static void addSpan(float *row, int width, double xa, double xb)
{
	int pa, pb;

	if (xa < 0)
		xa = 0;
	if (xb > width)
		xb = width;
	if (xb <= xa)
		return;
	pa = (int)xa;
	pb = (int)xb;
	if (pa == pb) {
		row[pa] += (float)((xb - xa) / SX_SUBSCANLINES);
		return;
	}
	row[pa] += (float)((pa + 1 - xa) / SX_SUBSCANLINES);
	for (int p = pa + 1; p < pb; p++)
		row[p] += 1.0f / SX_SUBSCANLINES;
	if (pb < width)
		row[pb] += (float)((xb - pb) / SX_SUBSCANLINES);
}

float *SX_FlatPathCoverageIn(const SX_FlatPath *path, int left, int top, int width, int height, SXFillRule rule,
			    int *rowMin, int *rowMax)
{
	float *coverage;
	double *xs, upper, lower;
	int *directions, edgeCount = 0;
	Edge *edges;

	if (path->failed || width <= 0 || height <= 0)
		return NULL;
	coverage = calloc((size_t)width * (size_t)height, sizeof(float));
	edges = collectEdges(path, &edgeCount, &upper, &lower);
	xs = malloc(sizeof(double) * (size_t)(edgeCount + 1));
	directions = malloc(sizeof(int) * (size_t)(edgeCount + 1));
	if (!coverage || !edges || !xs || !directions) {
		free(coverage);
		free(edges);
		free(xs);
		free(directions);
		return NULL;
	}
	/* the rows the edges reach, within the rectangle, in device rows (clamped before they are ints: an edge may
	 * be far off) */
	*rowMin = edgeCount ? (int)fmin(fmax(floor(upper), top), (double)top + height) : top;
	*rowMax = edgeCount ? (int)fmin(fmax(ceil(lower), top), (double)top + height) : top;
	for (int y = *rowMin; y < *rowMax; y++) {
		float *row = coverage + (size_t)(y - top) * (size_t)width;

		for (int k = 0; k < SX_SUBSCANLINES; k++) {
			double sy = y + (k + 0.5) / SX_SUBSCANLINES;
			int n = 0, winding = 0;

			for (int i = 0; i < edgeCount; i++) {
				const Edge *e = &edges[i];

				if (sy < e->y0 || sy >= e->y1)
					continue;
				xs[n] = e->x0 + (e->x1 - e->x0) * (sy - e->y0) / (e->y1 - e->y0);
				directions[n] = e->direction;
				n++;
			}
			sortCrossings(xs, directions, n);
			for (int a = 0; a + 1 < n; a++) {
				int inside;

				winding += directions[a];
				inside = rule == SXFillEvenOdd ? (winding & 1) != 0 : winding != 0;
				if (inside)
					addSpan(row, width, xs[a] - left, xs[a + 1] - left);
			}
		}
	}
	*rowMin -= top;
	*rowMax -= top;
	free(xs);
	free(directions);
	free(edges);
	return coverage;
}

int SX_FlatPathPixelBounds(const SX_FlatPath *path, int *x0, int *y0, int *x1, int *y1)
{
	double minX = HUGE_VAL, minY = HUGE_VAL, maxX = -HUGE_VAL, maxY = -HUGE_VAL;

	for (int i = 0; i < path->count; i++) {
		const SX_Contour *c = &path->contours[i];

		for (int j = 0; j < c->count; j++) {
			minX = fmin(minX, c->points[2 * j]);
			maxX = fmax(maxX, c->points[2 * j]);
			minY = fmin(minY, c->points[2 * j + 1]);
			maxY = fmax(maxY, c->points[2 * j + 1]);
		}
	}
	if (minX > maxX)
		return 0;
	/* the bounds of a page are in int: farther points are clamped (the rasterizer clips them anyway) */
	*x0 = (int)fmax(floor(minX), -INT_MAX);
	*y0 = (int)fmax(floor(minY), -INT_MAX);
	*x1 = (int)fmin(ceil(maxX), INT_MAX);
	*y1 = (int)fmin(ceil(maxY), INT_MAX);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Clips                                                              */
/* ------------------------------------------------------------------ */

int SX_InitClipMask(SX_ClipMask *clip, int x0, int y0, int x1, int y1)
{
	size_t size;

	clip->x0 = x0;
	clip->y0 = y0;
	clip->x1 = x1 > x0 ? x1 : x0;
	clip->y1 = y1 > y0 ? y1 : y0;
	clip->left = clip->x0;
	clip->top = clip->y0;
	clip->right = clip->x1;
	clip->bottom = clip->y1;
	size = (size_t)(clip->x1 - clip->x0) * (size_t)(clip->y1 - clip->y0);
	clip->coverage = calloc(size ? size : 1, 1);
	return clip->coverage != NULL;
}

void SX_FreeClipMask(SX_ClipMask *clip)
{
	free(clip->coverage);
	clip->coverage = NULL;
}

int SX_ClipMaskAddPath(SX_ClipMask *clip, const SX_FlatPath *path, SXFillRule rule)
{
	int width = clip->x1 - clip->x0, height = clip->y1 - clip->y0, rowMin, rowMax;
	float *coverage;

	if (width <= 0 || height <= 0 || path->count == 0)
		return !path->failed;
	coverage = SX_FlatPathCoverageIn(path, clip->x0, clip->y0, width, height, rule, &rowMin, &rowMax);
	if (coverage == NULL)
		return 0;
	for (int y = rowMin; y < rowMax; y++) {
		for (int x = 0; x < width; x++) {
			size_t i = (size_t)y * (size_t)width + (size_t)x;
			float c = coverage[i] > 1 ? 1 : coverage[i];
			/* rounded to the nearest (c is not negative: as lroundf, without its call) */
			unsigned char v = (unsigned char)(c * SX_CLIP_OPAQUE + 0.5f);

			if (v > clip->coverage[i])
				clip->coverage[i] = v;
		}
	}
	free(coverage);
	return 1;
}

/* how much of the pixel at x, y a clip without a mask lets through: the part of it inside its rectangle */
static float rectanglePass(const SX_ClipMask *clip, int x, int y)
{
	double w = fmin(x + 1, clip->right) - fmax(x, clip->left), h = fmin(y + 1, clip->bottom) - fmax(y, clip->top);

	return w <= 0 || h <= 0 ? 0 : (float)(w * h);
}

float SX_ClipMaskAt(const SX_ClipMask *clip, int x, int y)
{
	if (x < clip->x0 || x >= clip->x1 || y < clip->y0 || y >= clip->y1)
		return 0;
	if (clip->coverage == NULL)
		return rectanglePass(clip, x, y);
	return clip->coverage[(size_t)(y - clip->y0) * (size_t)(clip->x1 - clip->x0) + (size_t)(x - clip->x0)]
	       / (float)SX_CLIP_OPAQUE;
}

void SX_ClipMaskIntersect(SX_ClipMask *clip, const SX_ClipMask *outer)
{
	int width = clip->x1 - clip->x0;

	for (int y = clip->y0; y < clip->y1; y++) {
		unsigned char *row = clip->coverage + (size_t)(y - clip->y0) * (size_t)width;

		for (int x = clip->x0; x < clip->x1; x++) {
			unsigned pass;

			if (x < outer->x0 || x >= outer->x1 || y < outer->y0 || y >= outer->y1) {
				row[x - clip->x0] = 0;
				continue;
			}
			if (outer->coverage == NULL) {
				/* a rectangle: its edge pixels in part, the rest wholly (nothing to take away) */
				float part = rectanglePass(outer, x, y);

				if (part < 1)
					row[x - clip->x0] = (unsigned char)(row[x - clip->x0] * part + 0.5f);
				continue;
			}
			pass = outer->coverage[(size_t)(y - outer->y0) * (size_t)(outer->x1 - outer->x0)
					       + (size_t)(x - outer->x0)];
			/* the product of two fractions of SX_CLIP_OPAQUE, rounded to the nearest */
			row[x - clip->x0] = (unsigned char)((row[x - clip->x0] * pass + SX_CLIP_OPAQUE / 2) / SX_CLIP_OPAQUE);
		}
	}
}

int SX_FlatPathRectangle(const SX_FlatPath *path, double *left, double *top, double *right, double *bottom)
{
	const SX_Contour *c;
	int corners;

	if (path->count != 1)
		return 0;
	c = &path->contours[0];
	corners = c->count;
	/* a closing point on the first one: the same four corners */
	if (corners == 5 && c->points[8] == c->points[0] && c->points[9] == c->points[1])
		corners = 4;
	if (corners != 4)
		return 0;
	*left = *right = c->points[0];
	*top = *bottom = c->points[1];
	for (int i = 1; i < 4; i++) {
		*left = fmin(*left, c->points[2 * i]);
		*right = fmax(*right, c->points[2 * i]);
		*top = fmin(*top, c->points[2 * i + 1]);
		*bottom = fmax(*bottom, c->points[2 * i + 1]);
	}
	/* each corner one of the rectangle's, each edge along an axis */
	for (int i = 0; i < 4; i++) {
		double x = c->points[2 * i], y = c->points[2 * i + 1];
		double nx = c->points[2 * ((i + 1) % 4)], ny = c->points[2 * ((i + 1) % 4) + 1];

		if ((x != *left && x != *right) || (y != *top && y != *bottom) || (x != nx && y != ny))
			return 0;
	}
	return *left < *right && *top < *bottom;
}

/* ------------------------------------------------------------------ */
/* Gradients                                                          */
/* ------------------------------------------------------------------ */

/*
 * A focal point on or past the end circle makes the gradient a cone with
 * undefined parts (SVG 1.1, 13.2.3 says to move it inside): it is moved
 * to this fraction of the radius from the center.
 */
#define FOCAL_INSIDE_FRACTION 0.998
/* a point this close to the focal point takes the first color */
#define AT_FOCAL_POINT 1e-12

/* where the point lies on the gradient: 0 at its start, 1 at its end */
static double gradientPosition(const SXGradient *g, double x, double y)
{
	double fx = g->fx, fy = g->fy, cdx, cdy, pdx, pdy, r = g->r, a, b, c, discriminant, s;

	if (!g->radial) {
		double dx = g->x2 - g->x1, dy = g->y2 - g->y1, l2 = dx * dx + dy * dy;

		return l2 > 0 ? ((x - g->x1) * dx + (y - g->y1) * dy) / l2 : 0;
	}
	/* the circle through the point, from the focal point toward it */
	cdx = g->cx - fx;
	cdy = g->cy - fy;
	pdx = x - fx;
	pdy = y - fy;
	if (r <= 0)
		return 1;
	if (cdx * cdx + cdy * cdy > r * r * FOCAL_INSIDE_FRACTION) {
		double k = r * FOCAL_INSIDE_FRACTION / sqrt(cdx * cdx + cdy * cdy);

		fx = g->cx - cdx * k;
		fy = g->cy - cdy * k;
		cdx = g->cx - fx;
		cdy = g->cy - fy;
		pdx = x - fx;
		pdy = y - fy;
	}
	a = pdx * pdx + pdy * pdy;
	if (a < AT_FOCAL_POINT)
		return 0;
	b = -2 * (pdx * cdx + pdy * cdy);
	c = cdx * cdx + cdy * cdy - r * r;
	discriminant = b * b - 4 * a * c;
	if (discriminant < 0)
		discriminant = 0;
	s = (-b + sqrt(discriminant)) / (2 * a);	/* the point is 1/s of the way to the circle */
	return s > 0 ? 1 / s : 1;
}

SXColor SX_GradientColorAt(const SXGradient *g, double x, double y)
{
	double t = gradientPosition(g, x, y);

	if (g->spread == SXSpreadRepeat) {
		t = t - floor(t);
	} else if (g->spread == SXSpreadReflect) {
		t = fmod(fabs(t), 2.0);
		if (t > 1)
			t = 2 - t;
	}
	if (t <= g->stops[0].offset)
		return g->stops[0].color;
	for (int i = 1; i < g->stopCount; i++) {
		if (t <= g->stops[i].offset) {
			const SXGradientStop *a = &g->stops[i - 1], *b = &g->stops[i];
			double span = b->offset - a->offset, f = span > 0 ? (t - a->offset) / span : 1;
			SXColor c;

			c.r = (float)(a->color.r + (b->color.r - a->color.r) * f);
			c.g = (float)(a->color.g + (b->color.g - a->color.g) * f);
			c.b = (float)(a->color.b + (b->color.b - a->color.b) * f);
			c.a = (float)(a->color.a + (b->color.a - a->color.a) * f);
			return c;
		}
	}
	return g->stops[g->stopCount - 1].color;
}
