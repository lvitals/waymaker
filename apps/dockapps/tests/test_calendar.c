/*
 * test_calendar.c -- waycalendar's dates and pictures, waymatrix's rain
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../calface.h"
#include "../clockface.h"
#include "../matrixrain.h"
#include "../segment.h"
#include "../../../libwings/tests/test.h"

#include <string.h>

static void testWeekday(void)
{
	CHECK_INT(cal_weekday(1970, 1, 1), 4);	/* Thursday */
	CHECK_INT(cal_weekday(2026, 11, 16), 1);	/* Monday */
	CHECK_INT(cal_weekday(2000, 2, 29), 2);
	CHECK_INT(cal_weekday(1969, 12, 31), 3);	/* before the epoch */
	CHECK_INT(cal_weekday(1900, 1, 1), 1);
}

static void testMonths(void)
{
	CalDate d = { 2024, 1, 31 }, e;

	CHECK_INT(cal_days_in_month(2024, 2), 29);
	CHECK_INT(cal_days_in_month(2100, 2), 28);
	CHECK_INT(cal_days_in_month(2000, 2), 29);
	e = cal_add_months(d, 1);	/* 31 January: the last of February */
	CHECK(e.year == 2024 && e.month == 2 && e.day == 29);
	e = cal_add_months(d, -1);
	CHECK(e.year == 2023 && e.month == 12 && e.day == 31);
	e = cal_add_months(d, -13);
	CHECK(e.year == 2022 && e.month == 12);
	e = cal_add_months(d, 24);
	CHECK(e.year == 2026 && e.month == 1);
}

static void testIsoWeek(void)
{
	CHECK_INT(cal_iso_week(2026, 11, 16), 47);
	CHECK_INT(cal_iso_week(2021, 1, 3), 53);	/* belongs to 2020 */
	CHECK_INT(cal_iso_week(2024, 12, 30), 1);	/* belongs to 2025 */
	CHECK_INT(cal_iso_week(2026, 1, 1), 1);
}

static void testGrid(void)
{
	CalDate g[42];

	/* November 2026 starts on a Sunday */
	cal_month_grid(2026, 11, 0, g);
	CHECK(g[0].month == 11 && g[0].day == 1);
	CHECK(g[29].month == 11 && g[29].day == 30);
	CHECK(g[30].month == 12 && g[30].day == 1);
	/* weeks from Monday: the last Monday of October first */
	cal_month_grid(2026, 11, 1, g);
	CHECK(g[0].month == 10 && g[0].day == 26);
	CHECK(g[6].month == 11 && g[6].day == 1);
}

static void testNames(void)
{
	CalNames n;

	calnames_english(&n);
	CHECK_STR(n.wday[0], "SUN");
	CHECK_STR(n.month[10], "NOV");
	/* in the C locale strftime gives the English ones too */
	calnames_locale(&n);
	CHECK_STR(n.wday[6], "SAT");
	CHECK_STR(n.month[0], "JAN");
}

static void testHits(void)
{
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, 20, 20), CAL_HIT_PREV_YEAR);
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, 50, 20), CAL_HIT_PREV_MONTH);
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, CALFACE_MONTH_WIDTH / 2, 20), CAL_HIT_TODAY);
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, CALFACE_MONTH_WIDTH - 50, 20), CAL_HIT_NEXT_MONTH);
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, CALFACE_MONTH_WIDTH - 20, 20), CAL_HIT_NEXT_YEAR);
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, 100, 150), CAL_HIT_NONE);
}

static void testPictures(void)
{
	Canvas *tile = canvas_create(56, 56);
	Canvas *month = canvas_create(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT);
	CalDate today = { 2026, 11, 16 };
	CalNames n;
	int x, y, lit = 0;

	calnames_english(&n);
	calface_tile_draw(tile, today, &n);
	CHECK_INT(canvas_get(tile, 3, 3), CLOCK_COLOR_BACKGROUND);
	for (y = 14; y < 39; y++)
		for (x = 0; x < 56; x++)
			lit += canvas_get(tile, x, y) == CLOCK_COLOR_LED;
	CHECK(lit > 40);	/* the day, large */

	/* today a lit block: November 16th 2026 on the third row, second column */
	calface_month_draw(month, today, today, 0, &n);
	lit = 0;
	for (y = 0; y < CALFACE_MONTH_HEIGHT; y++)
		for (x = 0; x < CALFACE_MONTH_WIDTH; x++)
			lit += canvas_get(month, x, y) == CLOCK_COLOR_LED;
	CHECK(lit > 300);
	CHECK_INT(canvas_get(month, 80, 133), CLOCK_COLOR_LED);
	canvas_destroy(month);

	/* maximized: the grid fills the window, today's block where its cell went */
	month = canvas_create(1200, 760);
	calface_month_draw(month, today, today, 0, &n);
	CHECK_INT(canvas_get(month, 1200 - 40, 760 - 40), CLOCK_COLOR_BACKGROUND);
	CHECK_INT(calface_month_hit(1200, 760, 1200 - 40, 40), CAL_HIT_NEXT_YEAR);
	CHECK_INT(calface_month_hit(1200, 760, 600, 40), CAL_HIT_TODAY);
	canvas_destroy(tile);
	canvas_destroy(month);
}

static void testAlpha(void)
{
	CHECK_INT(segment_alpha_encoding('0'), 0x3f);
	CHECK_INT(segment_alpha_encoding('8'), 0xff);	/* the middle in two halves */
	CHECK_INT(segment_alpha_encoding('m'), segment_alpha_encoding('M'));
	CHECK(segment_alpha_encoding('M') != segment_alpha_encoding('N'));
	CHECK_INT(segment_alpha_encoding(' '), 0);
}

static void testRain(void)
{
	MatrixRain *a = matrix_create(56, 56, 0.75, 42), *b = matrix_create(56, 56, 0.75, 42);
	Canvas *cv = canvas_create(56, 56);
	int i, glyphs = 0, heads = 0;

	CHECK(a != NULL && b != NULL);
	if (a == NULL || b == NULL)
		return;
	CHECK_INT(a->cols, 6);
	CHECK_INT(a->lines, 8);
	for (i = 0; i < 200; i++) {
		matrix_step(a);
		matrix_step(b);
	}
	/* the same seed, the same rain; and some of it is falling */
	CHECK(memcmp(a->cells, b->cells, sizeof(MatrixCell) * (size_t)((a->lines + 1) * a->cols)) == 0);
	for (i = a->cols; i < (a->lines + 1) * a->cols; i++) {
		glyphs += a->cells[i].val != MATRIX_EMPTY && a->cells[i].val != ' ';
		heads += a->cells[i].is_head;
	}
	CHECK(glyphs > 0);
	CHECK(heads > 0);	/* the streams have their bright heads */
	matrix_draw(a, cv);
	CHECK_INT(canvas_get(cv, 0, 0) != 0, 1);	/* the bezel */
	matrix_destroy(a);
	matrix_destroy(b);
	canvas_destroy(cv);
}


/* Ctrl +: the header and the text larger in the same window, the buttons with them */
static void testZoom(void)
{
	Canvas *a = canvas_create(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT);
	Canvas *b = canvas_create(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT);
	CalNames names;
	CalDate d = { 2026, 11, 18 };
	int x, y, differ = 0;

	calnames_locale(&names);
	/* under the header at 1, inside the taller header zoomed */
	CHECK_INT(calface_month_hit(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, 20, 41), CAL_HIT_NONE);
	CHECK_INT(calface_month_hit_zoomed(CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, 1.25, 20, 41), CAL_HIT_PREV_YEAR);
	calface_month_draw(a, d, d, 0, &names);
	b->zoom = 1.25;
	calface_month_draw(b, d, d, 0, &names);
	for (y = 0; y < (int)a->height; y++)
		for (x = 0; x < (int)a->width; x++)
			differ += canvas_get(a, x, y) != canvas_get(b, x, y);
	CHECK(differ > 1000);
	canvas_destroy(a);
	canvas_destroy(b);
}

/* past the largest zoom the month does not grow: Ctrl + stops there, not at a picture that never changes */
static void testZoomLimit(void)
{
	static const unsigned sizes[][2] = { { CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT }, { 1366, 768 },
		{ 3840, 2160 }, { 600, 1200 } };
	CalNames names;
	CalDate d = { 2026, 11, 18 };
	size_t i;

	calnames_english(&names);
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned w = sizes[i][0], h = sizes[i][1];
		double max = calface_month_max_zoom(w, h);
		Canvas *a = canvas_create(w, h), *b = canvas_create(w, h), *c = canvas_create(w, h);
		int same, differ = 0;
		size_t n = (size_t)w * h;

		CHECK(max >= 1.0 && max < 1.5);
		a->zoom = max;
		b->zoom = 4.0;
		c->zoom = 1.0;
		calface_month_draw(a, d, d, 0, &names);
		calface_month_draw(b, d, d, 0, &names);
		calface_month_draw(c, d, d, 0, &names);
		same = memcmp(a->pixels, b->pixels, n * sizeof(uint32_t)) == 0;
		differ = memcmp(a->pixels, c->pixels, n * sizeof(uint32_t)) != 0;
		CHECK(same);
		CHECK(differ || max == 1.0);
		canvas_destroy(a);
		canvas_destroy(b);
		canvas_destroy(c);
	}
}
int main(void)
{
	RUN(testWeekday);
	RUN(testMonths);
	RUN(testIsoWeek);
	RUN(testGrid);
	RUN(testNames);
	RUN(testHits);
	RUN(testZoom);
	RUN(testZoomLimit);
	RUN(testPictures);
	RUN(testAlpha);
	RUN(testRain);
	return testsDone();
}
