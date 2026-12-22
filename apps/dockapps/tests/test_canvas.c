/*
 * test_canvas.c -- the seven segment digits and the
 * pictures of wayclock and wayeyes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../batteryface.h"
#include <WINGs/WCanvas.h>
#include "../clockface.h"
#include "../eyes.h"
#include "../look.h"
#include "test.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALPHA(p) ((int)((p) >> 24))
#define NEAR(a, b, tol) (fabs((double)(a) - (double)(b)) <= (tol))

static void testSegmentEncoding(void)
{
	CHECK_INT(segment_encoding(8), 0x7f);
	CHECK_INT(segment_encoding(1), 0x06);
	CHECK_INT(segment_encoding(0), 0x3f);
	CHECK_INT(segment_encoding(10), 0);
	/* the letters of the battery's display, either case, digits as digits */
	CHECK_INT(segment_char_encoding('F'), 0x71);
	CHECK_INT(segment_char_encoding('u'), 0x3e);
	CHECK_INT(segment_char_encoding('L'), segment_char_encoding('l'));
	CHECK_INT(segment_char_encoding('7'), segment_encoding(7));
	CHECK_INT(segment_char_encoding('-'), 0x40);
	CHECK_INT(segment_char_encoding(' '), 0);
	CHECK_INT(segment_char_encoding('K'), 0);
}

/* the 16x24 digits are large enough to sample the middle of each segment */
static void testSegmentDigits(void)
{
	const uint32_t on = 0xffc0c0ffu, off = 0xff202040u;
	const SegmentParam *p = &segment_param_16x24;
	Canvas *cv = canvas_create(16, 24);
	/* the middle of segment 0 (top), 6 (middle), 3 (bottom), 2 (right, lower) */
	const double ox = p->width / 2, oy = 24 - 2 * p->vlength - p->width / 2;
	const int top_x = (int)(ox + p->hlength / 2), top_y = (int)oy;
	const int mid_y = (int)(oy + p->vlength), bot_y = (int)(oy + 2 * p->vlength);
	const int right_x = (int)(ox + p->hlength), right_y = (int)(oy + 1.5 * p->vlength);

	segment_digit(cv, p, 0, 24, on, off, 8);
	CHECK_INT(canvas_get(cv, top_x, top_y), on);
	CHECK_INT(canvas_get(cv, top_x, mid_y), on);
	CHECK_INT(canvas_get(cv, top_x, bot_y), on);
	CHECK_INT(canvas_get(cv, right_x, right_y), on);

	canvas_clear(cv, 0);
	segment_digit(cv, p, 0, 24, on, off, 1);
	CHECK_INT(canvas_get(cv, top_x, top_y), off);
	CHECK_INT(canvas_get(cv, top_x, mid_y), off);
	CHECK_INT(canvas_get(cv, right_x, right_y), on);

	canvas_clear(cv, 0);
	segment_digit(cv, p, 0, 24, on, off, 0);
	CHECK_INT(canvas_get(cv, top_x, top_y), on);
	CHECK_INT(canvas_get(cv, top_x, mid_y), off);
	canvas_destroy(cv);
}

static void testClockFace(void)
{
	Canvas *cv = canvas_create(64, 64);
	int x, lit = 0;

	clockface_draw(cv, 12, 0, 0, 0, CLOCK_VIEW_BOTH);
	/* the dial and the display have their dark background */
	CHECK_INT(canvas_get(cv, 5, 5), CLOCK_COLOR_BACKGROUND);
	CHECK_INT(canvas_get(cv, 2, 63 - 2), CLOCK_COLOR_BACKGROUND);
	/* at noon the hands point up from the center */
	CHECK_INT(canvas_get(cv, 32, (int)(17 * 64 / 56) - 6), CLOCK_COLOR_LED);
	/* the bottom segments of 12:00 are lit */
	for (x = 0; x < 64; x++) {
		int y;

		for (y = 55; y < 61; y++)
			if ((canvas_get(cv, x, y) & 0xff) >= 0x90)
				lit++;
	}
	CHECK(lit > 4);

	/* the dial alone: centred on the canvas, its six o'clock tick near the bottom */
	canvas_clear(cv, 0);
	clockface_draw(cv, 12, 0, 0, 0, CLOCK_VIEW_DIAL);
	CHECK_INT(canvas_get(cv, 32, 32 - 8), CLOCK_COLOR_LED);
	CHECK_INT(canvas_get(cv, 32, 32 + 25), CLOCK_COLOR_LED);

	/* the digits alone: no dial, the digits lit across the middle */
	canvas_clear(cv, 0);
	clockface_draw(cv, 12, 0, 0, 1, CLOCK_VIEW_DIGITS);
	CHECK_INT(canvas_get(cv, 5, 5), CLOCK_COLOR_BACKGROUND);
	lit = 0;
	for (x = 0; x < 64; x++)
		if ((canvas_get(cv, x, 32) & 0xff) >= 0x90)
			lit++;
	CHECK(lit > 4);
	canvas_destroy(cv);
}

static void testBatteryFace(void)
{
	Battery bat;
	PowerAdapter ac = { "AC", "", ADAPTER_ONLINE };
	PowerSupply ps = { &bat, 1, &ac, 1 };
	Canvas *cv = canvas_create(56, 56);

	memset(&bat, 0, sizeof(bat));
	bat.name = "BAT0";
	bat.capacity = 100;
	bat.status = BATTERY_FULL;
	bat.remaining_min = -1;

	/* full on mains: the charge lit across the battery, the panels dark */
	batteryface_draw(cv, &ps);
	CHECK_INT(canvas_get(cv, 13, 12), CLOCK_COLOR_LED);
	CHECK_INT(canvas_get(cv, 39, 12), CLOCK_COLOR_LED);
	CHECK_INT(canvas_get(cv, 3, 3), CLOCK_COLOR_BACKGROUND);
	CHECK_INT(canvas_get(cv, 2, 53), CLOCK_COLOR_BACKGROUND);

	/* low and discharging: amber, the empty part dimmed */
	bat.capacity = 9;
	bat.status = BATTERY_DISCHARGING;
	bat.remaining_min = 25;
	ac.status = ADAPTER_OFFLINE;
	canvas_clear(cv, 0);
	batteryface_draw(cv, &ps);
	CHECK_INT(canvas_get(cv, 11, 12), BATTERY_COLOR_LOW);
	CHECK_INT(canvas_get(cv, 39, 12), BATTERY_COLOR_LOW_OFF);

	/* no battery at all: nothing lit in the charge */
	ps.nbatteries = 0;
	canvas_clear(cv, 0);
	batteryface_draw(cv, &ps);
	CHECK_INT(canvas_get(cv, 13, 8), CLOCK_COLOR_OFF);
	canvas_destroy(cv);
}

static void testEyes(void)
{
	Canvas *cv = canvas_create(100, 80);
	double x, y;

	/* inside the range: the pupil goes where the pointer is */
	eyes_pupil(0.3, 0.5, 0.25, 0.5, 0.13, 0.3, &x, &y);
	CHECK(NEAR(x, 0.3, 1e-9) && NEAR(y, 0.5, 1e-9));
	/* far away: pulled back onto the ellipse */
	eyes_pupil(1.0, 0.5, 0.25, 0.5, 0.13, 0.3, &x, &y);
	CHECK(NEAR(x, 0.25 + 0.13, 1e-9) && NEAR(y, 0.5, 1e-9));

	eyes_draw(cv, 0.25, 0.5);
	/* the pupil black at the center of the left eye, white around it */
	CHECK_INT(canvas_get(cv, 25, 40), 0xff000000u);
	CHECK_INT(canvas_get(cv, 25, 40 - 20), 0xffffffffu);
	CHECK_INT(ALPHA(canvas_get(cv, 50, 40)), 0);	/* between the eyes */
	canvas_destroy(cv);
}

static long rssAnonKB(void)
{
	char line[256];
	long kb = -1;
	FILE *f = fopen("/proc/self/status", "r");

	if (f == NULL)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (strncmp(line, "RssAnon:", 8) == 0)
			kb = atol(line + 8);
	fclose(f);
	return kb;
}

/* a window's pixels go back to the system when its canvas goes, every time
 * (from the heap, the second 1080p canvas stayed: the mmap threshold rises
 * to the largest block freed); measured where the system has Linux's /proc */
static void testCanvasReturnsPixels(void)
{
	long before = rssAnonKB();
	int i;

	for (i = 0; i < 3; i++) {
		Canvas *cv = canvas_create(1920, 1080);

		CHECK(cv != NULL);
		canvas_fill_rect(cv, 0, 0, 1920, 1080, 0xff00ff00u);
		CHECK(before < 0 || rssAnonKB() - before > 7000);
		CHECK_INT(cv->pixels[1920 * 1080 - 1], 0xff00ff00u);
		canvas_destroy(cv);
		CHECK(before < 0 || rssAnonKB() - before < 1024);
	}
}

int main(void)
{
	RUN(testSegmentEncoding);
	RUN(testSegmentDigits);
	RUN(testClockFace);
	RUN(testBatteryFace);
	RUN(testEyes);
	RUN(testCanvasReturnsPixels);
	return testsDone();
}
