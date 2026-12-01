/*
 * test_canvas.c -- the rasterizer of the dockapp API (WCanvas.h): coverage
 * of rectangles and partial pixels, blending, circles, rings, lines, the
 * bezel and the RGBA export
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCanvas.h>

#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define ALPHA(p) ((int)((p) >> 24))
#define NEAR(a, b, tol) (fabs((double)(a) - (double)(b)) <= (tol))

/* the sum of the alpha of every pixel, in pixels */
static double area(const Canvas *cv)
{
	double sum = 0;
	unsigned i;

	for (i = 0; i < cv->width * cv->height; i++)
		sum += (cv->pixels[i] >> 24) / 255.0;
	return sum;
}

static void testRectangleCoverage(void)
{
	Canvas *cv = canvas_create(8, 8);

	CHECK(cv != NULL);
	canvas_fill_rect(cv, 2, 2, 3, 2, 0xffff0000u);
	CHECK_INT(canvas_get(cv, 2, 2), 0xffff0000u);
	CHECK_INT(canvas_get(cv, 4, 3), 0xffff0000u);
	CHECK_INT(canvas_get(cv, 1, 2), 0);
	CHECK_INT(canvas_get(cv, 5, 2), 0);
	CHECK_INT(canvas_get(cv, 2, 4), 0);
	CHECK(NEAR(area(cv), 6.0, 0.01));
	canvas_destroy(cv);
}

static void testPartialPixels(void)
{
	Canvas *cv = canvas_create(4, 4);

	/* half a pixel across, a quarter down */
	canvas_fill_rect(cv, 1.5, 0, 1, 1, 0xff00ff00u);
	CHECK(NEAR(ALPHA(canvas_get(cv, 1, 0)), 128, 2));
	CHECK(NEAR(ALPHA(canvas_get(cv, 2, 0)), 128, 2));
	canvas_clear(cv, 0);
	canvas_fill_rect(cv, 0, 0.75, 1, 1, 0xff00ff00u);
	CHECK(NEAR(ALPHA(canvas_get(cv, 0, 0)), 64, 3));
	CHECK(NEAR(ALPHA(canvas_get(cv, 0, 1)), 191, 3));
	canvas_destroy(cv);
}

static void testBlending(void)
{
	Canvas *cv = canvas_create(2, 1);
	uint32_t p;

	canvas_clear(cv, 0xff0000ffu);
	canvas_fill_rect(cv, 0, 0, 1, 1, 0x80ff0000u);	/* half red over blue */
	p = canvas_get(cv, 0, 0);
	CHECK_INT(ALPHA(p), 255);
	CHECK(NEAR((p >> 16) & 0xff, 128, 2));
	CHECK(NEAR(p & 0xff, 127, 2));
	CHECK_INT(canvas_get(cv, 1, 0), 0xff0000ffu);
	canvas_destroy(cv);
}

static void testCircleArea(void)
{
	Canvas *cv = canvas_create(40, 40);

	canvas_ellipse(cv, 20, 20, 10, 10, 0);
	canvas_fill(cv, 0xffffffffu);
	CHECK(NEAR(area(cv), M_PI * 100, M_PI * 100 * 0.01));
	CHECK_INT(ALPHA(canvas_get(cv, 20, 20)), 255);
	CHECK_INT(ALPHA(canvas_get(cv, 5, 5)), 0);
	canvas_destroy(cv);
}

static void testRingHasHole(void)
{
	Canvas *cv = canvas_create(40, 40);

	canvas_ellipse_ring(cv, 20, 20, 15, 15, 4, 4, 0xff000000u);
	CHECK_INT(ALPHA(canvas_get(cv, 20, 20)), 0);
	CHECK_INT(ALPHA(canvas_get(cv, 35, 20)), 255);	/* on the outline */
	CHECK(NEAR(area(cv), M_PI * (17 * 17 - 13 * 13), 4));
	canvas_destroy(cv);
}

static void testLine(void)
{
	Canvas *cv = canvas_create(10, 10);

	/* a horizontal line 2 wide along y = 5: rows 4 and 5 */
	canvas_line(cv, 1, 5, 9, 5, 2, 0xff112233u);
	CHECK_INT(canvas_get(cv, 5, 4), 0xff112233u);
	CHECK_INT(canvas_get(cv, 5, 5), 0xff112233u);
	CHECK_INT(canvas_get(cv, 5, 3), 0);
	CHECK_INT(canvas_get(cv, 0, 5), 0);	/* butt ends */
	CHECK(NEAR(area(cv), 16, 0.01));
	/* nothing for a zero length line */
	canvas_clear(cv, 0);
	canvas_line(cv, 3, 3, 3, 3, 2, 0xffffffffu);
	CHECK(area(cv) == 0);
	canvas_destroy(cv);
}

static void testBezel(void)
{
	Canvas *cv = canvas_create(10, 10);
	uint32_t top, bottom;

	canvas_clear(cv, 0xff808080u);
	canvas_bezel(cv, 0, 0, 10, 10, 1, 0);	/* sunken: dark top left */
	top = canvas_get(cv, 5, 0);
	bottom = canvas_get(cv, 5, 9);
	CHECK(((top >> 16) & 0xff) < 0x80);
	CHECK(((bottom >> 16) & 0xff) > 0x80);
	CHECK_INT(canvas_get(cv, 5, 5), 0xff808080u);
	canvas_destroy(cv);
}

static void testRgba(void)
{
	Canvas *cv = canvas_create(1, 1);
	unsigned char rgba[4];

	canvas_clear(cv, 0x80402010u);
	canvas_to_rgba(cv, rgba);
	CHECK(NEAR(rgba[0], 0x40, 1));
	CHECK(NEAR(rgba[1], 0x20, 1));
	CHECK(NEAR(rgba[2], 0x10, 1));
	CHECK_INT(rgba[3], 0x80);
	canvas_destroy(cv);
}

int main(void)
{
	RUN(testRectangleCoverage);
	RUN(testPartialPixels);
	RUN(testBlending);
	RUN(testCircleArea);
	RUN(testRingHasHole);
	RUN(testLine);
	RUN(testBezel);
	RUN(testRgba);
	return testsDone();
}
