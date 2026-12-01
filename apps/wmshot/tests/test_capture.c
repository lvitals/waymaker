/*
 * test_capture.c -- the pixels of a monitor turned upright, the boxes, the geometry
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCapture.h>
#include "../../../libwings/tests/test.h"

#include <stdint.h>
#include <stdlib.h>

#define XRGB8888 1u
#define ABGR8888 0x34324241u

/* a 3x2 buffer of XRGB8888, pixel i holding red = 10 * (i + 1) */
static unsigned char buffer[2 * 3 * 4];

static void fill(void)
{
	int i;

	for (i = 0; i < 6; i++) {
		buffer[4 * i + 0] = 0;	/* blue */
		buffer[4 * i + 1] = 0;	/* green */
		buffer[4 * i + 2] = (unsigned char)(10 * (i + 1));	/* red */
		buffer[4 * i + 3] = 0;	/* X */
	}
}

/* the red of the pixel at x, y of an RGBA image: which buffer pixel went there */
static int at(RImage *img, int x, int y)
{
	return img->data[((size_t)y * (size_t)img->width + (size_t)x) * 4] / 10 - 1;
}

/*
 * buffer:  0 1 2
 *          3 4 5
 */
static void testNormal(void)
{
	RImage *img;

	fill();
	img = shot_orient(buffer, 3, 2, 12, XRGB8888, 0, 0);
	CHECK(img != NULL);
	CHECK_INT(img->width, 3);
	CHECK_INT(img->height, 2);
	CHECK_INT(at(img, 0, 0), 0);
	CHECK_INT(at(img, 2, 1), 5);
	CHECK_INT(img->data[3], 255);	/* X: opaque */
	RReleaseImage(img);
}

static void testYInvert(void)
{
	RImage *img;

	fill();
	img = shot_orient(buffer, 3, 2, 12, XRGB8888, 0, 1);
	CHECK_INT(at(img, 0, 0), 3);
	CHECK_INT(at(img, 2, 0), 5);
	CHECK_INT(at(img, 0, 1), 0);
	RReleaseImage(img);
}

/* as grim: 90 turns the buffer clockwise as it shows (3 0 / 4 1 / 5 2) */
static void testRotate90(void)
{
	RImage *img;

	fill();
	img = shot_orient(buffer, 3, 2, 12, XRGB8888, 1, 0);
	CHECK_INT(img->width, 2);
	CHECK_INT(img->height, 3);
	CHECK_INT(at(img, 0, 0), 3);
	CHECK_INT(at(img, 1, 0), 0);
	CHECK_INT(at(img, 0, 2), 5);
	CHECK_INT(at(img, 1, 2), 2);
	RReleaseImage(img);
}

static void testRotate180And270(void)
{
	RImage *img;

	fill();
	img = shot_orient(buffer, 3, 2, 12, XRGB8888, 2, 0);
	CHECK_INT(at(img, 0, 0), 5);
	CHECK_INT(at(img, 2, 1), 0);
	RReleaseImage(img);
	img = shot_orient(buffer, 3, 2, 12, XRGB8888, 3, 0);
	CHECK_INT(img->width, 2);
	CHECK_INT(at(img, 0, 0), 2);
	CHECK_INT(at(img, 1, 0), 5);
	CHECK_INT(at(img, 0, 2), 0);
	RReleaseImage(img);
}

static void testFlipped(void)
{
	RImage *img;

	fill();
	img = shot_orient(buffer, 3, 2, 12, XRGB8888, 4, 0);
	CHECK_INT(at(img, 0, 0), 2);
	CHECK_INT(at(img, 2, 0), 0);
	CHECK_INT(at(img, 0, 1), 5);
	RReleaseImage(img);
}

static void testFormats(void)
{
	unsigned char px[4] = { 0x11, 0x22, 0x33, 0x80 };	/* ABGR8888 in memory: R G B A */
	RImage *img = shot_orient(px, 1, 1, 4, ABGR8888, 0, 0);

	CHECK(img != NULL);
	CHECK_INT(img->data[0], 0x11);
	CHECK_INT(img->data[1], 0x22);
	CHECK_INT(img->data[2], 0x33);
	CHECK_INT(img->data[3], 0x80);
	RReleaseImage(img);
	CHECK(shot_orient(px, 1, 1, 4, 0x12345678u, 0, 0) == NULL);	/* unknown */
}

static void testBoxes(void)
{
	ShotBox a = { 0, 0, 100, 50 }, b = { 80, 40, 100, 100 }, c = { 200, 0, 10, 10 }, out;

	CHECK(shot_box_intersect(a, b, &out));
	CHECK_INT(out.x, 80);
	CHECK_INT(out.y, 40);
	CHECK_INT(out.width, 20);
	CHECK_INT(out.height, 10);
	CHECK(!shot_box_intersect(a, c, &out));
}

static void testGeometry(void)
{
	ShotBox box;

	CHECK(shot_parse_geometry("10,-20 300x200", &box));
	CHECK_INT(box.x, 10);
	CHECK_INT(box.y, -20);
	CHECK_INT(box.width, 300);
	CHECK_INT(box.height, 200);
	CHECK(!shot_parse_geometry("10,20 0x200", &box));
	CHECK(!shot_parse_geometry("10 20 300x200", &box));
	CHECK(!shot_parse_geometry("10,20 300x200 junk", &box));
}

int main(void)
{
	RUN(testNormal);
	RUN(testYInvert);
	RUN(testRotate90);
	RUN(testRotate180And270);
	RUN(testFlipped);
	RUN(testFormats);
	RUN(testBoxes);
	RUN(testGeometry);
	return testsDone();
}
