/*
 * test_path.c -- paths, strokes, the rasterizer and gradients (path.c)
 *
 * The coverage of simple figures adds up to their area, which geometry
 * gives exactly: that is what these tests check, within what the
 * rasterizer's vertical sampling and the flattening of curves allow.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include <WINGs/WPath.h>

#include <math.h>
#include <stdlib.h>

#define AREA 32			/* the pixels of the test area, each way */
#define TOLERANCE 0.15		/* the flattening tolerance of SVG icons */
#define PI 3.14159265358979323846

/* the total coverage of a flattened path: its area in pixels */
static double flatArea(const W_FlatPath *flat, W_FillRule rule)
{
	int rowMin, rowMax;
	float *coverage = W_FlatPathCoverage(flat, AREA, AREA, rule, &rowMin, &rowMax);
	double total = 0;

	if (coverage == NULL)
		return -1;
	for (int i = 0; i < AREA * AREA; i++)
		total += coverage[i] > 1 ? 1 : coverage[i];
	free(coverage);
	return total;
}

/* the area of a path through a matrix */
static double areaThrough(const W_Path *path, W_Matrix m, W_FillRule rule)
{
	W_FlatPath flat;
	double area;

	W_FlattenPath(path, m, TOLERANCE, &flat);
	area = flatArea(&flat, rule);
	W_FreeFlatPath(&flat);
	return area;
}

static double coveredArea(const W_Path *path, W_FillRule rule)
{
	return areaThrough(path, W_IdentityMatrix, rule);
}

static double coverageAt(const W_Path *path, W_FillRule rule, int x, int y)
{
	W_FlatPath flat;
	int rowMin, rowMax;
	float *coverage;
	double value;

	W_FlattenPath(path, W_IdentityMatrix, TOLERANCE, &flat);
	coverage = W_FlatPathCoverage(&flat, AREA, AREA, rule, &rowMin, &rowMax);
	value = coverage ? coverage[y * AREA + x] : -1;
	free(coverage);
	W_FreeFlatPath(&flat);
	return value;
}

static int near(double value, double expected, double allowed)
{
	if (fabs(value - expected) <= allowed)
		return 1;
	fprintf(stderr, "    %g, expected %g within %g\n", value, expected, allowed);
	return 0;
}

#define rectangle W_PathRectangle

static void testMatrices(void)
{
	W_Matrix m = { 2, 0.5, -1, 3, 7, -4 }, product = W_MatrixMultiply(m, W_MatrixInvert(m));
	double x, y;

	CHECK(near(product.a, 1, 1e-12) && near(product.d, 1, 1e-12));
	CHECK(near(product.b, 0, 1e-12) && near(product.c, 0, 1e-12));
	CHECK(near(product.e, 0, 1e-12) && near(product.f, 0, 1e-12));
	W_MatrixApply(m, 1, 1, &x, &y);
	CHECK(near(x, 8, 1e-12) && near(y, -0.5, 1e-12));
	CHECK(near(W_MatrixScale(m), sqrt(6.5), 1e-12));
	/* a matrix that flattens the plane has no inverse: the identity stands in */
	m = (W_Matrix){ 1, 2, 2, 4, 0, 0 };
	product = W_MatrixInvert(m);
	CHECK(product.a == 1 && product.d == 1 && product.b == 0 && product.c == 0);
}

static void testFill(void)
{
	W_Path p;

	/* pixel aligned and half pixel squares */
	W_InitPath(&p);
	rectangle(&p, 2, 2, 10, 5);
	CHECK(near(coveredArea(&p, W_FillNonZero), 50, 1e-4));
	CHECK(near(coverageAt(&p, W_FillNonZero, 5, 4), 1, 1e-6));
	CHECK(near(coverageAt(&p, W_FillNonZero, 1, 4), 0, 1e-6));
	W_FreePath(&p);

	W_InitPath(&p);
	rectangle(&p, 2.5, 2, 4, 4);
	CHECK(near(coverageAt(&p, W_FillNonZero, 2, 3), 0.5, 1e-6));
	CHECK(near(coveredArea(&p, W_FillNonZero), 16, 1e-4));
	W_FreePath(&p);

	/* through a matrix: scaled by 2, then moved */
	W_InitPath(&p);
	rectangle(&p, 0, 0, 5, 5);
	CHECK(near(areaThrough(&p, (W_Matrix){ 2, 0, 0, 2, 3, 3 }, W_FillNonZero), 100, 1e-4));
	CHECK(p.hasBounds && p.minX == 0 && p.maxX == 5);	/* the bounds stay in user space */
	W_FreePath(&p);

	/* a circle: pi r^2, within what flattening and sampling cost */
	W_InitPath(&p);
	W_PathEllipse(&p, 16, 16, 10, 10);
	CHECK(near(coveredArea(&p, W_FillNonZero), PI * 100, 1.0));
	W_FreePath(&p);
}

static void testRecorded(void)
{
	W_Path p;
	W_FlatPath flat;
	double worst = 0;

	/* curves stay curves until flattened: a quadratic becomes one cubic, a half turn arc two (a
	 * quarter turn at most each) */
	W_InitPath(&p);
	W_PathMoveTo(&p, 0, 0);
	W_PathQuadTo(&p, 5, 10, 10, 0);
	W_PathArcTo(&p, 5, 5, 0, 0, 1, 20, 0);
	W_PathClose(&p);
	CHECK_INT(p.verbCount, 5);
	for (int i = 1; i <= 3; i++)
		CHECK_INT(p.verbs[i], W_VerbCubic);
	CHECK_INT(p.verbs[4], W_VerbClose);
	CHECK(p.x == 0 && p.y == 0);	/* closing returns to the start */
	W_FreePath(&p);

	/* the flattened circle stays within the tolerance of the true one */
	W_InitPath(&p);
	W_PathEllipse(&p, 16, 16, 12, 12);
	W_FlattenPath(&p, W_IdentityMatrix, TOLERANCE, &flat);
	CHECK_INT(flat.count, 1);
	CHECK(flat.contours[0].closed);
	for (int i = 0; flat.count && i + 1 < flat.contours[0].count; i++) {
		/* the middle of each piece, the farthest from the circle */
		double *q = flat.contours[0].points + 2 * i;
		double mx = (q[0] + q[2]) / 2, my = (q[1] + q[3]) / 2;
		double off = 12 - hypot(mx - 16, my - 16);

		if (off > worst)
			worst = off;
	}
	CHECK(worst <= TOLERANCE);
	W_FreeFlatPath(&flat);
	W_FreePath(&p);
}

static void testFillRules(void)
{
	W_Path p;

	/* a square in a square, both turning the same way: nonzero fills the hole, even-odd does not */
	W_InitPath(&p);
	rectangle(&p, 2, 2, 20, 20);
	rectangle(&p, 7, 7, 10, 10);
	CHECK(near(coveredArea(&p, W_FillNonZero), 400, 1e-3));
	CHECK(near(coveredArea(&p, W_FillEvenOdd), 300, 1e-3));
	CHECK(near(coverageAt(&p, W_FillEvenOdd, 12, 12), 0, 1e-6));
	W_FreePath(&p);

	/* outside the area: clipped, nothing written out of bounds */
	W_InitPath(&p);
	rectangle(&p, -10, -10, 15, 100);
	CHECK(near(coveredArea(&p, W_FillNonZero), 5 * AREA, 1e-3));
	W_FreePath(&p);

	/* an empty path covers nothing */
	W_InitPath(&p);
	CHECK(near(coveredArea(&p, W_FillNonZero), 0, 0));
	W_FreePath(&p);
}

static double strokedArea(double length, double width, W_LineCap cap, const double *dash, int dashCount)
{
	W_Path line;
	W_FlatPath flat, outline;
	W_StrokeStyle style = { width, cap, W_JoinMiter, 4, dash, dashCount, 0, 0 };
	double area;

	W_InitPath(&line);
	W_PathMoveTo(&line, 8, 16);
	W_PathLineTo(&line, 8 + length, 16);
	W_FlattenPath(&line, W_IdentityMatrix, TOLERANCE, &flat);
	W_InitFlatPath(&outline);
	W_StrokeFlatPath(&flat, &style, &outline);
	area = flatArea(&outline, W_FillNonZero);
	W_FreePath(&line);
	W_FreeFlatPath(&flat);
	W_FreeFlatPath(&outline);
	return area;
}

static void testStrokes(void)
{
	static const double dash[] = { 2, 2 };

	CHECK(near(strokedArea(10, 2, W_CapButt, NULL, 0), 20, 1e-3));
	CHECK(near(strokedArea(10, 2, W_CapSquare, NULL, 0), 24, 1e-3));
	CHECK(near(strokedArea(10, 4, W_CapRound, NULL, 0), 40 + PI * 4, 0.6));
	/* on 0-2, 4-6, 8-10 */
	CHECK(near(strokedArea(10, 2, W_CapButt, dash, 2), 12, 1e-3));
}

/* the area of the stroke of a right angle corner, 10 by 10, 4 wide */
static double cornerArea(W_LineJoin join, double miterLimit)
{
	W_Path corner;
	W_FlatPath flat, outline;
	W_StrokeStyle style = { 4, W_CapButt, join, miterLimit, NULL, 0, 0, 0 };
	double area;

	W_InitPath(&corner);
	W_PathMoveTo(&corner, 8, 8);
	W_PathLineTo(&corner, 18, 8);
	W_PathLineTo(&corner, 18, 18);
	W_FlattenPath(&corner, W_IdentityMatrix, TOLERANCE, &flat);
	W_InitFlatPath(&outline);
	W_StrokeFlatPath(&flat, &style, &outline);
	area = flatArea(&outline, W_FillNonZero);
	W_FreePath(&corner);
	W_FreeFlatPath(&flat);
	W_FreeFlatPath(&outline);
	return area;
}

static void testJoins(void)
{
	/* the two segments overlap in a 2 x 2 square; outside it the bevel adds a triangle of 2, the
	 * miter a square of 4, the round join a quarter disc of pi r^2 / 4 */
	double segments = 2 * 40 - 4;

	CHECK(near(cornerArea(W_JoinBevel, 4), segments + 2, 1e-3));
	CHECK(near(cornerArea(W_JoinMiter, 4), segments + 4, 1e-3));
	/* a right angle's miter is sqrt(2) times the width: a lower limit makes it a bevel */
	CHECK(near(cornerArea(W_JoinMiter, 1.2), segments + 2, 1e-3));
	CHECK(near(cornerArea(W_JoinRound, 4), segments + PI, 0.3));
}

static void testGradients(void)
{
	W_Gradient g = { 0 };
	W_Color c;

	g.x1 = 0;
	g.x2 = 10;
	g.stopCount = 2;
	g.stops[0] = (W_GradientStop){ 0, { 1, 0, 0, 1 } };
	g.stops[1] = (W_GradientStop){ 1, { 0, 0, 1, 1 } };
	c = W_GradientColorAt(&g, 5, 3);
	CHECK(near(c.r, 0.5, 1e-6) && near(c.b, 0.5, 1e-6));
	c = W_GradientColorAt(&g, -5, 0);
	CHECK(c.r == 1 && c.b == 0);	/* padded */
	g.spread = W_SpreadRepeat;
	c = W_GradientColorAt(&g, 12.5, 0);
	CHECK(near(c.r, 0.75, 1e-6));
	g.spread = W_SpreadReflect;
	c = W_GradientColorAt(&g, 12.5, 0);
	CHECK(near(c.r, 0.25, 1e-6));

	/* radial: the center takes the first color, the circle the last */
	g = (W_Gradient){ 0 };
	g.radial = 1;
	g.cx = g.fx = 5;
	g.cy = g.fy = 5;
	g.r = 4;
	g.stopCount = 2;
	g.stops[0] = (W_GradientStop){ 0, { 1, 1, 1, 1 } };
	g.stops[1] = (W_GradientStop){ 1, { 0, 0, 0, 1 } };
	CHECK(near(W_GradientColorAt(&g, 5, 5).r, 1, 1e-6));
	CHECK(near(W_GradientColorAt(&g, 7, 5).r, 0.5, 1e-6));
	CHECK(near(W_GradientColorAt(&g, 9, 5).r, 0, 1e-6));
}

int main(void)
{
	RUN(testMatrices);
	RUN(testFill);
	RUN(testRecorded);
	RUN(testFillRules);
	RUN(testStrokes);
	RUN(testJoins);
	RUN(testGradients);
	return testsDone();
}
