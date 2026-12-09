/*
 * path.c -- vector paths: built, stroked and rasterized (pathP.h)
 *
 * Curves are flattened as they are added, in device space, into enough
 * straight pieces to stay within the path's tolerance. Strokes are built
 * as pieces that all turn the same way (a quadrilateral per segment, a
 * wedge or a disc per join, the caps), so that filling them nonzero joins
 * them without seams. The rasterizer walks W_PATH_SUBSCANLINES lines a
 * pixel row, finds where each crosses the edges, and adds to every pixel
 * the exact part of its width that is inside.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WPath.h>

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* two points this close, device pixels, are one: no zero length edges */
#define SAME_POINT_DISTANCE 1e-9
/* a determinant this small: the matrix flattens the plane and has no inverse */
#define SINGULAR_DETERMINANT 1e-12

#define CONTOUR_FIRST_CAPACITY 16	/* coordinates, points */
#define PATH_FIRST_CAPACITY 8		/* verbs, contours */
#define EDGES_FIRST_CAPACITY 64

/*
 * A cubic flattened into n pieces strays from the curve by about its
 * control polygon length over n squared: n = sqrt(length / tolerance),
 * with a margin for the curvature the length misses. A ceiling bounds the
 * work for huge curves (a page-sized arc at a high zoom).
 */
#define CURVE_PIECES_MARGIN 1.5
#define CURVE_PIECES_MAX 200

/* elliptical arcs as cubics of at most a quarter turn, whose control points are 4/3 tan(angle / 4) out */
#define ARC_PIECE_ANGLE (M_PI / 2)
#define DEGREES_PER_HALF_TURN 180.0

/* round joins and caps: a polygon of one side per half pixel of radius, within bounds */
#define DISC_SIDES_PER_PIXEL 2
#define DISC_SIDES_MIN 8
#define DISC_SIDES_MAX 64
/* an angle this flat makes no miter: its tip would be at infinity */
#define MITER_FLAT_ANGLE 1e-6

/* ------------------------------------------------------------------ */
/* Matrices                                                           */
/* ------------------------------------------------------------------ */

const W_Matrix W_IdentityMatrix = { 1, 0, 0, 1, 0, 0 };

W_Matrix W_MatrixMultiply(W_Matrix m, W_Matrix n)
{
	W_Matrix r;

	r.a = m.a * n.a + m.c * n.b;
	r.b = m.b * n.a + m.d * n.b;
	r.c = m.a * n.c + m.c * n.d;
	r.d = m.b * n.c + m.d * n.d;
	r.e = m.a * n.e + m.c * n.f + m.e;
	r.f = m.b * n.e + m.d * n.f + m.f;
	return r;
}

W_Matrix W_MatrixInvert(W_Matrix m)
{
	double det = m.a * m.d - m.b * m.c;
	W_Matrix r;

	if (fabs(det) < SINGULAR_DETERMINANT)
		return W_IdentityMatrix;
	r.a = m.d / det;
	r.b = -m.b / det;
	r.c = -m.c / det;
	r.d = m.a / det;
	r.e = (m.c * m.f - m.d * m.e) / det;
	r.f = (m.b * m.e - m.a * m.f) / det;
	return r;
}

void W_MatrixApply(W_Matrix m, double x, double y, double *outX, double *outY)
{
	*outX = m.a * x + m.c * y + m.e;
	*outY = m.b * x + m.d * y + m.f;
}

double W_MatrixScale(W_Matrix m)
{
	return sqrt(fabs(m.a * m.d - m.b * m.c));
}

int W_MatrixInverse(W_Matrix m, W_Matrix *inverse)
{
	if (fabs(m.a * m.d - m.b * m.c) < SINGULAR_DETERMINANT)
		return 0;
	*inverse = W_MatrixInvert(m);
	return 1;
}

double W_MatrixMaxStretch(W_Matrix m)
{
	/* the larger singular value: the square root of the larger eigenvalue of the transpose times m */
	double p = m.a * m.a + m.b * m.b, q = m.c * m.c + m.d * m.d, r = m.a * m.c + m.b * m.d;
	double mean = (p + q) / 2, spread = hypot((p - q) / 2, r);

	return sqrt(mean + spread);
}

/* ------------------------------------------------------------------ */
/* Building                                                           */
/* ------------------------------------------------------------------ */

/* the coordinates each verb takes */
static const int verbCoordinates[] = {
	[W_VerbMove] = 2,
	[W_VerbLine] = 2,
	[W_VerbCubic] = 6,
	[W_VerbClose] = 0,
};

void W_InitPath(W_Path *path)
{
	memset(path, 0, sizeof(*path));
}

void W_FreePath(W_Path *path)
{
	free(path->verbs);
	free(path->coordinates);
	W_InitPath(path);
}

static void includeInBounds(W_Path *path, double x, double y)
{
	if (!path->hasBounds) {
		path->minX = path->maxX = x;
		path->minY = path->maxY = y;
		path->hasBounds = 1;
		return;
	}
	if (x < path->minX)
		path->minX = x;
	if (x > path->maxX)
		path->maxX = x;
	if (y < path->minY)
		path->minY = y;
	if (y > path->maxY)
		path->maxY = y;
}

/* a verb and its coordinates recorded; 0 (and path->failed) when out of memory */
static int record(W_Path *path, W_PathVerb verb, const double *coordinates)
{
	int count = verbCoordinates[verb];

	if (path->failed)
		return 0;
	if (path->verbCount == path->verbCapacity) {
		int capacity = path->verbCapacity ? path->verbCapacity * 2 : PATH_FIRST_CAPACITY;
		unsigned char *grown = realloc(path->verbs, (size_t)capacity);

		if (grown == NULL) {
			path->failed = 1;
			return 0;
		}
		path->verbs = grown;
		path->verbCapacity = capacity;
	}
	if (path->coordinateCount + count > path->coordinateCapacity) {
		int capacity = path->coordinateCapacity ? path->coordinateCapacity : CONTOUR_FIRST_CAPACITY;
		double *grown;

		while (path->coordinateCount + count > capacity)
			capacity *= 2;
		if ((grown = realloc(path->coordinates, sizeof(double) * (size_t)capacity)) == NULL) {
			path->failed = 1;
			return 0;
		}
		path->coordinates = grown;
		path->coordinateCapacity = capacity;
	}
	path->verbs[path->verbCount++] = (unsigned char)verb;
	if (count > 0)
		memcpy(path->coordinates + path->coordinateCount, coordinates, sizeof(double) * (size_t)count);
	path->coordinateCount += count;
	return 1;
}

void W_PathMoveTo(W_Path *path, double x, double y)
{
	const double p[] = { x, y };

	record(path, W_VerbMove, p);
	path->x = path->startX = x;
	path->y = path->startY = y;
	includeInBounds(path, x, y);
}

/* a segment needs a subpath: a path that has none begins one at its current point */
static void beginIfEmpty(W_Path *path)
{
	if (path->verbCount == 0)
		W_PathMoveTo(path, path->x, path->y);
}

void W_PathLineTo(W_Path *path, double x, double y)
{
	const double p[] = { x, y };

	beginIfEmpty(path);
	record(path, W_VerbLine, p);
	path->x = x;
	path->y = y;
	includeInBounds(path, x, y);
}

void W_PathCubicTo(W_Path *path, double x1, double y1, double x2, double y2, double x3, double y3)
{
	const double p[] = { x1, y1, x2, y2, x3, y3 };

	beginIfEmpty(path);
	record(path, W_VerbCubic, p);
	includeInBounds(path, x1, y1);
	includeInBounds(path, x2, y2);
	includeInBounds(path, x3, y3);
	path->x = x3;
	path->y = y3;
}

void W_PathQuadTo(W_Path *path, double qx, double qy, double x, double y)
{
	/* the same curve as a cubic: each control point two thirds of the way to the quadratic's */
	const double elevation = 2.0 / 3.0;

	W_PathCubicTo(path, path->x + elevation * (qx - path->x), path->y + elevation * (qy - path->y),
		      x + elevation * (qx - x), y + elevation * (qy - y), x, y);
}

void W_PathClose(W_Path *path)
{
	if (path->verbCount == 0)
		return;
	record(path, W_VerbClose, NULL);
	path->x = path->startX;
	path->y = path->startY;
}

void W_PathArcTo(W_Path *path, double rx, double ry, double rotation, int largeArc, int sweep, double x, double y)
{
	double x0 = path->x, y0 = path->y, phi = rotation * M_PI / DEGREES_PER_HALF_TURN;
	double cp = cos(phi), sp = sin(phi);
	double dx = (x0 - x) / 2, dy = (y0 - y) / 2;
	double x1p = cp * dx + sp * dy, y1p = -sp * dx + cp * dy;
	double lambda, coef, cxp, cyp, cx, cy, startAngle, sweepAngle;
	int pieces;

	/* the conversion from endpoints to center of F.6.5, the radii scaled up when too small (F.6.6) */
	rx = fabs(rx);
	ry = fabs(ry);
	if (rx < SAME_POINT_DISTANCE || ry < SAME_POINT_DISTANCE || (x0 == x && y0 == y)) {
		W_PathLineTo(path, x, y);
		return;
	}
	lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
	if (lambda > 1) {
		rx *= sqrt(lambda);
		ry *= sqrt(lambda);
	}
	{
		double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
		double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;

		coef = den > 0 && num > 0 ? sqrt(num / den) : 0;
		if (largeArc == sweep)
			coef = -coef;
	}
	cxp = coef * rx * y1p / ry;
	cyp = -coef * ry * x1p / rx;
	cx = cp * cxp - sp * cyp + (x0 + x) / 2;
	cy = sp * cxp + cp * cyp + (y0 + y) / 2;
	startAngle = atan2((y1p - cyp) / ry, (x1p - cxp) / rx);
	sweepAngle = atan2((-y1p - cyp) / ry, (-x1p - cxp) / rx) - startAngle;
	if (sweep && sweepAngle < 0)
		sweepAngle += 2 * M_PI;
	else if (!sweep && sweepAngle > 0)
		sweepAngle -= 2 * M_PI;
	pieces = (int)ceil(fabs(sweepAngle) / ARC_PIECE_ANGLE);
	if (pieces < 1)
		pieces = 1;
	for (int i = 0; i < pieces; i++) {
		double a0 = startAngle + sweepAngle * i / pieces, a1 = startAngle + sweepAngle * (i + 1) / pieces;
		double k = 4.0 / 3.0 * tan((a1 - a0) / 4);
		double c0 = cos(a0), s0 = sin(a0), c1 = cos(a1), s1 = sin(a1);
		double e0x = rx * c0, e0y = ry * s0, e1x = rx * c1, e1y = ry * s1;
		double q1x = e0x - k * rx * s0, q1y = e0y + k * ry * c0;
		double q2x = e1x + k * rx * s1, q2y = e1y - k * ry * c1;

		W_PathCubicTo(path, cx + cp * q1x - sp * q1y, cy + sp * q1x + cp * q1y, cx + cp * q2x - sp * q2y,
			      cy + sp * q2x + cp * q2y, cx + cp * e1x - sp * e1y, cy + sp * e1x + cp * e1y);
	}
	path->x = x;
	path->y = y;
}

void W_PathEllipse(W_Path *path, double cx, double cy, double rx, double ry)
{
	if (rx <= 0 || ry <= 0)
		return;
	W_PathMoveTo(path, cx + rx, cy);
	W_PathArcTo(path, rx, ry, 0, 0, 1, cx, cy + ry);
	W_PathArcTo(path, rx, ry, 0, 0, 1, cx - rx, cy);
	W_PathArcTo(path, rx, ry, 0, 0, 1, cx, cy - ry);
	W_PathArcTo(path, rx, ry, 0, 0, 1, cx + rx, cy);
	W_PathClose(path);
}

void W_PathRectangle(W_Path *path, double x, double y, double width, double height)
{
	W_PathMoveTo(path, x, y);
	W_PathLineTo(path, x + width, y);
	W_PathLineTo(path, x + width, y + height);
	W_PathLineTo(path, x, y + height);
	W_PathClose(path);
}

/* ------------------------------------------------------------------ */
/* Flattening                                                         */
/* ------------------------------------------------------------------ */

void W_InitFlatPath(W_FlatPath *flat)
{
	memset(flat, 0, sizeof(*flat));
}

void W_FreeFlatPath(W_FlatPath *flat)
{
	for (int i = 0; i < flat->count; i++)
		free(flat->contours[i].points);
	free(flat->contours);
	W_InitFlatPath(flat);
}

static void addPoint(W_FlatPath *flat, W_Contour *c, double x, double y)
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
static W_Contour *newContour(W_FlatPath *flat)
{
	if (flat->count == flat->capacity) {
		int capacity = flat->capacity ? flat->capacity * 2 : PATH_FIRST_CAPACITY;
		W_Contour *grown = realloc(flat->contours, sizeof(W_Contour) * (size_t)capacity);

		if (grown == NULL) {
			flat->failed = 1;
			return NULL;
		}
		flat->contours = grown;
		flat->capacity = capacity;
	}
	memset(&flat->contours[flat->count], 0, sizeof(W_Contour));
	return &flat->contours[flat->count++];
}

/* a cubic from the device point (p0x, p0y) as straight pieces within the tolerance */
static void flattenCubic(W_FlatPath *flat, W_Contour *c, double tolerance, double p0x, double p0y, double p1x,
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

void W_FlattenPath(const W_Path *path, W_Matrix toDevice, double tolerance, W_FlatPath *flat)
{
	const double *p = path->coordinates;
	double x = 0, y = 0, startX = 0, startY = 0;	/* the current point and the subpath's start, user space */
	W_Contour *c = NULL;

	W_InitFlatPath(flat);
	flat->failed = path->failed;
	flat->minX = path->minX;
	flat->minY = path->minY;
	flat->maxX = path->maxX;
	flat->maxY = path->maxY;
	flat->hasBounds = path->hasBounds;
	for (int i = 0; i < path->verbCount; i++) {
		W_PathVerb verb = (W_PathVerb)path->verbs[i];
		double dx, dy;

		switch (verb) {
		case W_VerbMove:
			x = startX = p[0];
			y = startY = p[1];
			c = newContour(flat);
			if (c) {
				W_MatrixApply(toDevice, x, y, &dx, &dy);
				addPoint(flat, c, dx, dy);
			}
			break;
		case W_VerbLine:
			x = p[0];
			y = p[1];
			if (c) {
				W_MatrixApply(toDevice, x, y, &dx, &dy);
				addPoint(flat, c, dx, dy);
			}
			break;
		case W_VerbCubic:
			if (c) {
				double p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y;

				W_MatrixApply(toDevice, x, y, &p0x, &p0y);
				W_MatrixApply(toDevice, p[0], p[1], &p1x, &p1y);
				W_MatrixApply(toDevice, p[2], p[3], &p2x, &p2y);
				W_MatrixApply(toDevice, p[4], p[5], &p3x, &p3y);
				flattenCubic(flat, c, tolerance, p0x, p0y, p1x, p1y, p2x, p2y, p3x, p3y);
			}
			x = p[4];
			y = p[5];
			break;
		case W_VerbClose:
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

void W_TransformFlatPath(W_FlatPath *flat, W_Matrix m)
{
	for (int i = 0; i < flat->count; i++) {
		W_Contour *c = &flat->contours[i];

		for (int j = 0; j < c->count; j++)
			W_MatrixApply(m, c->points[2 * j], c->points[2 * j + 1], &c->points[2 * j], &c->points[2 * j + 1]);
	}
}

/* ------------------------------------------------------------------ */
/* Stroking                                                           */
/* ------------------------------------------------------------------ */

/* a closed polygon of device points, turned counterclockwise so that the pieces of a stroke add up */
static void orientedPolygon(W_FlatPath *out, const double *xy, int n)
{
	W_Contour *c = newContour(out);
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

/* a disc of radius r; style->pixelsPerUnit sets how many sides it needs */
static void disc(W_FlatPath *out, double x, double y, double r, const W_StrokeStyle *style)
{
	double pixelsPerUnit = style->pixelsPerUnit > 0 ? style->pixelsPerUnit : 1;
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
static void segment(W_FlatPath *out, double x0, double y0, double x1, double y1, double hw, W_LineCap capStart,
		    W_LineCap capEnd)
{
	double dx = x1 - x0, dy = y1 - y0, len = hypot(dx, dy), nx, ny, ex0 = 0, ey0 = 0, ex1 = 0, ey1 = 0;
	double q[8];

	if (len < SAME_POINT_DISTANCE)
		return;
	nx = -dy / len * hw;
	ny = dx / len * hw;
	if (capStart == W_CapSquare) {
		ex0 = -dx / len * hw;
		ey0 = -dy / len * hw;
	}
	if (capEnd == W_CapSquare) {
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
static void join(W_FlatPath *out, const double *a, const double *b, const double *c, double hw,
		 const W_StrokeStyle *style)
{
	W_LineJoin kind = style->join;
	double miterLimit = style->miterLimit;
	double d1x = b[0] - a[0], d1y = b[1] - a[1], d2x = c[0] - b[0], d2y = c[1] - b[1];
	double l1 = hypot(d1x, d1y), l2 = hypot(d2x, d2y), cross, n1x, n1y, n2x, n2y;
	double wedge[8];

	if (l1 < SAME_POINT_DISTANCE || l2 < SAME_POINT_DISTANCE)
		return;
	if (kind == W_JoinRound) {
		disc(out, b[0], b[1], hw, style);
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
	if (kind == W_JoinMiter) {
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
static void strokePolyline(W_FlatPath *out, const double *p, int n, int closed, double hw, const W_StrokeStyle *style)
{
	int segs = closed ? n : n - 1;

	if (n == 1) {
		/* a zero length subpath: only round and square caps show it */
		if (style->cap == W_CapRound) {
			disc(out, p[0], p[1], hw, style);
		} else if (style->cap == W_CapSquare) {
			double q[8] = { p[0] - hw, p[1] - hw, p[0] + hw, p[1] - hw, p[0] + hw, p[1] + hw, p[0] - hw, p[1] + hw };

			orientedPolygon(out, q, 4);
		}
		return;
	}
	for (int i = 0; i < segs; i++) {
		const double *a = p + 2 * i, *b = p + 2 * ((i + 1) % n);

		segment(out, a[0], a[1], b[0], b[1], hw, !closed && i == 0 ? style->cap : W_CapButt,
			!closed && i == segs - 1 ? style->cap : W_CapButt);
	}
	for (int i = closed ? 0 : 1; i < (closed ? n : n - 1); i++)
		join(out, p + 2 * ((i + n - 1) % n), p + 2 * i, p + 2 * ((i + 1) % n), hw, style);
	if (!closed && style->cap == W_CapRound) {
		disc(out, p[0], p[1], hw, style);
		disc(out, p[2 * n - 2], p[2 * n - 1], hw, style);
	}
}

/* a contour cut by the dash pattern, each dash stroked as an open polyline */
static void dashContour(W_FlatPath *out, const W_Contour *c, double hw, const W_StrokeStyle *style)
{
	const double *dash = style->dash;
	int nDash = style->dashCount, k = 0, segs = c->closed ? c->count : c->count - 1;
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
	pos = fmod(style->dashOffset, total);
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
				strokePolyline(out, run, (int)(nr / 2), 0, hw, style);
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
				strokePolyline(out, run, (int)(nr / 2), 0, hw, style);
				run[0] = run[nr - 2];
				run[1] = run[nr - 1];
				nr = 2;
			}
			run[nr++] = x1;
			run[nr++] = y1;
		}
	}
	if (on && nr >= 4)
		strokePolyline(out, run, (int)(nr / 2), 0, hw, style);
	free(run);
}

static int dashed(const W_StrokeStyle *style)
{
	if (style->dash == NULL)
		return 0;
	for (int i = 0; i < style->dashCount; i++)
		if (style->dash[i] > 0)
			return 1;
	return 0;
}

void W_StrokeFlatPath(const W_FlatPath *path, const W_StrokeStyle *style, W_FlatPath *outline)
{
	double hw = style->width / 2;

	for (int i = 0; i < path->count; i++) {
		const W_Contour *c = &path->contours[i];

		if (c->count == 0)
			continue;
		if (dashed(style))
			dashContour(outline, c, hw, style);
		else
			strokePolyline(outline, c->points, c->count, c->closed, hw, style);
	}
	outline->minX = path->minX;
	outline->minY = path->minY;
	outline->maxX = path->maxX;
	outline->maxY = path->maxY;
	outline->hasBounds = path->hasBounds;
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
static Edge *collectEdges(const W_FlatPath *path, int *count, double *top, double *bottom)
{
	int capacity = EDGES_FIRST_CAPACITY, n = 0;
	Edge *edges = malloc(sizeof(Edge) * (size_t)capacity);

	*top = HUGE_VAL;
	*bottom = -HUGE_VAL;
	for (int i = 0; edges && i < path->count; i++) {
		const W_Contour *c = &path->contours[i];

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
		row[pa] += (float)((xb - xa) / W_PATH_SUBSCANLINES);
		return;
	}
	row[pa] += (float)((pa + 1 - xa) / W_PATH_SUBSCANLINES);
	for (int p = pa + 1; p < pb; p++)
		row[p] += 1.0f / W_PATH_SUBSCANLINES;
	if (pb < width)
		row[pb] += (float)((xb - pb) / W_PATH_SUBSCANLINES);
}

float *W_FlatPathCoverageIn(const W_FlatPath *path, int left, int top, int width, int height, W_FillRule rule,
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

		for (int k = 0; k < W_PATH_SUBSCANLINES; k++) {
			double sy = y + (k + 0.5) / W_PATH_SUBSCANLINES;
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
				inside = rule == W_FillEvenOdd ? (winding & 1) != 0 : winding != 0;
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

float *W_FlatPathCoverage(const W_FlatPath *path, int width, int height, W_FillRule rule, int *rowMin, int *rowMax)
{
	return W_FlatPathCoverageIn(path, 0, 0, width, height, rule, rowMin, rowMax);
}

int W_FlatPathPixelBounds(const W_FlatPath *path, int *x0, int *y0, int *x1, int *y1)
{
	double minX = HUGE_VAL, minY = HUGE_VAL, maxX = -HUGE_VAL, maxY = -HUGE_VAL;

	for (int i = 0; i < path->count; i++) {
		const W_Contour *c = &path->contours[i];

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

int W_InitClipMask(W_ClipMask *clip, int x0, int y0, int x1, int y1)
{
	size_t size;

	clip->x0 = x0;
	clip->y0 = y0;
	clip->x1 = x1 > x0 ? x1 : x0;
	clip->y1 = y1 > y0 ? y1 : y0;
	size = (size_t)(clip->x1 - clip->x0) * (size_t)(clip->y1 - clip->y0);
	clip->coverage = calloc(size ? size : 1, 1);
	return clip->coverage != NULL;
}

void W_FreeClipMask(W_ClipMask *clip)
{
	free(clip->coverage);
	clip->coverage = NULL;
}

int W_ClipMaskAddPath(W_ClipMask *clip, const W_FlatPath *path, W_FillRule rule)
{
	int width = clip->x1 - clip->x0, height = clip->y1 - clip->y0, rowMin, rowMax;
	float *coverage;

	if (width <= 0 || height <= 0 || path->count == 0)
		return !path->failed;
	coverage = W_FlatPathCoverageIn(path, clip->x0, clip->y0, width, height, rule, &rowMin, &rowMax);
	if (coverage == NULL)
		return 0;
	for (int y = rowMin; y < rowMax; y++) {
		for (int x = 0; x < width; x++) {
			size_t i = (size_t)y * (size_t)width + (size_t)x;
			float c = coverage[i] > 1 ? 1 : coverage[i];
			unsigned char v = (unsigned char)lroundf(c * W_CLIP_OPAQUE);

			if (v > clip->coverage[i])
				clip->coverage[i] = v;
		}
	}
	free(coverage);
	return 1;
}

float W_ClipMaskAt(const W_ClipMask *clip, int x, int y)
{
	if (x < clip->x0 || x >= clip->x1 || y < clip->y0 || y >= clip->y1)
		return 0;
	if (clip->coverage == NULL)
		return 1;
	return clip->coverage[(size_t)(y - clip->y0) * (size_t)(clip->x1 - clip->x0) + (size_t)(x - clip->x0)]
	       / (float)W_CLIP_OPAQUE;
}

void W_ClipMaskIntersect(W_ClipMask *clip, const W_ClipMask *outer)
{
	for (int y = clip->y0; y < clip->y1; y++) {
		for (int x = clip->x0; x < clip->x1; x++) {
			size_t i = (size_t)(y - clip->y0) * (size_t)(clip->x1 - clip->x0) + (size_t)(x - clip->x0);
			float pass = W_ClipMaskAt(outer, x, y);

			clip->coverage[i] = (unsigned char)lroundf(clip->coverage[i] * pass);
		}
	}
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
static double gradientPosition(const W_Gradient *g, double x, double y)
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

W_Color W_GradientColorAt(const W_Gradient *g, double x, double y)
{
	double t = gradientPosition(g, x, y);

	if (g->spread == W_SpreadRepeat) {
		t = t - floor(t);
	} else if (g->spread == W_SpreadReflect) {
		t = fmod(fabs(t), 2.0);
		if (t > 1)
			t = 2 - t;
	}
	if (t <= g->stops[0].offset)
		return g->stops[0].color;
	for (int i = 1; i < g->stopCount; i++) {
		if (t <= g->stops[i].offset) {
			const W_GradientStop *a = &g->stops[i - 1], *b = &g->stops[i];
			double span = b->offset - a->offset, f = span > 0 ? (t - a->offset) / span : 1;
			W_Color c;

			c.r = (float)(a->color.r + (b->color.r - a->color.r) * f);
			c.g = (float)(a->color.g + (b->color.g - a->color.g) * f);
			c.b = (float)(a->color.b + (b->color.b - a->color.b) * f);
			c.a = (float)(a->color.a + (b->color.a - a->color.a) * f);
			return c;
		}
	}
	return g->stops[g->stopCount - 1].color;
}
