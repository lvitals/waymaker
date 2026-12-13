/*
 * calface.c -- the pictures of waycalendar
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "calface.h"
#include "clockface.h"
#include "look.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define DIM LOOK_DIM	/* labels: between the lit and the unlit segments */
#define SUNDAY LOOK_ACCENT	/* the Sundays, as the red days of a paper calendar */
#define OTHER_MONTH LOOK_FAINT	/* the days of the months around: dim, still legible */

/* --- dates ------------------------------------------------------------------- */

/* days since 1970-01-01 of a day of the proleptic Gregorian calendar */
static long days_from_civil(int y, int m, int d)
{
	long era, yoe, doy, doe;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static CalDate civil_from_days(long z)
{
	long era, doe, yoe, doy, mp;
	CalDate d;

	z += 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d.day = (int)(doy - (153 * mp + 2) / 5 + 1);
	d.month = (int)(mp < 10 ? mp + 3 : mp - 9);
	d.year = (int)(yoe + era * 400 + (d.month <= 2));
	return d;
}

int cal_weekday(int year, int month, int day)
{
	long z = days_from_civil(year, month, day);

	long r = (z + 4) % 7;	/* 1970-01-01 was a Thursday */

	return (int)(r < 0 ? r + 7 : r);
}

int cal_days_in_month(int year, int month)
{
	static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

	if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
		return 29;
	return days[(month - 1) % 12];
}

int cal_iso_week(int year, int month, int day)
{
	long z = days_from_civil(year, month, day);
	int iso_wday = (cal_weekday(year, month, day) + 6) % 7;	/* Monday 0 */
	CalDate thursday = civil_from_days(z - iso_wday + 3);

	return (int)((z - iso_wday + 3 - days_from_civil(thursday.year, 1, 1)) / 7 + 1);
}

CalDate cal_add_months(CalDate d, int n)
{
	int m = d.year * 12 + (d.month - 1) + n;
	int last;

	d.year = m >= 0 ? m / 12 : (m - 11) / 12;
	d.month = m - d.year * 12 + 1;
	last = cal_days_in_month(d.year, d.month);
	if (d.day > last)
		d.day = last;
	return d;
}

void cal_month_grid(int year, int month, int first_weekday, CalDate grid[42])
{
	long first = days_from_civil(year, month, 1);
	int back = (cal_weekday(year, month, 1) - first_weekday + 7) % 7;
	int i;

	for (i = 0; i < 42; i++)
		grid[i] = civil_from_days(first - back + i);
}

/* --- names -------------------------------------------------------------------- */

void calnames_english(CalNames *names)
{
	static const char *wd[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
	static const char *mo[12] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
				      "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };
	int i;

	for (i = 0; i < 7; i++)
		snprintf(names->wday[i], sizeof(names->wday[i]), "%s", wd[i]);
	for (i = 0; i < 12; i++)
		snprintf(names->month[i], sizeof(names->month[i]), "%s", mo[i]);
}

/*
 * Three letters A-Z of a name in UTF-8: the accented Latin letters lose
 * their accents (SÁB, MARÇO), anything else is skipped.
 */
static int shorten(const char *in, char out[4])
{
	static const struct { unsigned char second; char letter; } latin[] = {
		{ 0x80, 'A' }, { 0x81, 'A' }, { 0x82, 'A' }, { 0x83, 'A' }, { 0x84, 'A' }, { 0x85, 'A' },
		{ 0x87, 'C' }, { 0x88, 'E' }, { 0x89, 'E' }, { 0x8a, 'E' }, { 0x8b, 'E' },
		{ 0x8c, 'I' }, { 0x8d, 'I' }, { 0x8e, 'I' }, { 0x8f, 'I' }, { 0x91, 'N' },
		{ 0x92, 'O' }, { 0x93, 'O' }, { 0x94, 'O' }, { 0x95, 'O' }, { 0x96, 'O' },
		{ 0x99, 'U' }, { 0x9a, 'U' }, { 0x9b, 'U' }, { 0x9c, 'U' }, { 0x9d, 'Y' },
	};
	const unsigned char *p = (const unsigned char *)in;
	int n = 0;
	size_t i;

	while (*p && n < 3) {
		if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
			out[n++] = (char)(*p >= 'a' ? *p - 'a' + 'A' : *p);
			p++;
		} else if (*p == 0xc3 && p[1]) {
			unsigned char second = p[1] >= 0xa0 ? (unsigned char)(p[1] - 0x20) : p[1];

			for (i = 0; i < sizeof(latin) / sizeof(latin[0]); i++)
				if (latin[i].second == second) {
					out[n++] = latin[i].letter;
					break;
				}
			p += 2;
		} else {
			p++;
		}
	}
	out[n] = 0;
	return n == 3;
}

void calnames_locale(CalNames *names)
{
	CalNames english;
	struct tm tm;
	char buf[64];
	int i;

	calnames_english(&english);
	*names = english;
	memset(&tm, 0, sizeof(tm));
	tm.tm_year = 2023 - 1900;
	tm.tm_mday = 1;	/* 2023-01-01 was a Sunday */
	for (i = 0; i < 7; i++) {
		tm.tm_mday = 1 + i;
		tm.tm_wday = i;
		if (strftime(buf, sizeof(buf), "%a", &tm) == 0 || !shorten(buf, names->wday[i]))
			memcpy(names->wday[i], english.wday[i], 4);
	}
	for (i = 0; i < 12; i++) {
		tm.tm_mon = i;
		tm.tm_mday = 1;
		if (strftime(buf, sizeof(buf), "%b", &tm) == 0 || !shorten(buf, names->month[i]))
			memcpy(names->month[i], english.month[i], 4);
	}
}

/* --- the tile ----------------------------------------------------------------- */

/*
 * A text in the segment font, as large as fits width x height (at most k
 * times the 8 x 12 cells), strokes heavier for the Dock, centred on cx with
 * its baseline at base.
 */
static void big_text(Canvas *cv, double cx, double base, double width, double height, double k, uint32_t color,
		     const char *s)
{
	size_t n = strlen(s);
	SegmentParam p;
	double adv, total;

	if (!look_segments()) {
		double dh = WMDockLookFitHeight(LOOK_SCREEN, LOOK_DIGITS, s, width, height * 0.92);

		WMDockLookStringCentred(cv, LOOK_SCREEN, LOOK_DIGITS, cx, base, dh, color, 0, s);
		return;
	}
	for (;; k -= 0.02) {
		p = segment_param_scaled(&segment_param_8x12, k);
		p.width *= 1.35;
		adv = p.hlength + p.width + 2.2 * k;
		total = adv * (double)n - 2.2 * k;
		if ((total <= width && 2 * p.vlength + p.width <= height) || k <= 0.7)
			break;
	}
	segment_alpha_string(cv, &p, cx - total / 2, base, adv, color, 0, s);
}

/*
 * The tile: the weekday and the day large in the panel above, the month in
 * the display below, all large enough to read in the Dock (the year is in
 * the month's window, a click away).
 */
void calface_tile_draw(Canvas *cv, CalDate today, const CalNames *names)
{
	double w = cv->width < cv->height ? cv->width : cv->height, s = w / 56.0;
	double top = 36 * s, h = w - top;
	int wday = cal_weekday(today.year, today.month, today.day);
	uint32_t day_color = wday == 0 ? SUNDAY : CLOCK_COLOR_LED;
	char day[4];
	SegmentParam p;
	double adv, gh;
	int i;

	/* the panel above: the weekday, and the day large */
	canvas_bezel(cv, 0, 0, w, top, 1, 0);
	canvas_fill_rect(cv, 1, 1, w - 2, top - 2, CLOCK_COLOR_BACKGROUND);
	big_text(cv, w / 2, 13 * s, w - 8 * s, 11 * s, 1.0 * s, day_color, names->wday[wday]);
	if (!look_segments()) {
		/* the day in the look's digits, as large as the panel leaves */
		snprintf(day, sizeof(day), "%02d", today.day % 100);
		big_text(cv, w / 2, top - 3.5 * s, w - 12 * s, top - 17 * s, 0, day_color, day);
	} else {
		p = segment_param_scaled(&segment_param_8x12, 1.55 * s);
		p.width *= 2.1;	/* a heavy stroke: the day is read first */
		adv = p.hlength + p.width + 3 * s;
		gh = 2 * p.vlength + p.width;
		snprintf(day, sizeof(day), "%02d", today.day % 100);
		/* its dark segments fainter: heavy, they would read as an 8 */
		for (i = 0; i < 2; i++)
			segment_digit(cv, &p, w / 2 - (2 * adv - 3 * s) / 2 + i * adv,
				      top - (top - 16 * s - gh) / 2 - 2 * s, day_color, look_mix(LOOK_BACK, LOOK_UNLIT, 0.6),
				      (unsigned)(day[i] - '0'));
	}

	/* the display below: the month */
	canvas_fill_rect(cv, 1, top + 1, w - 2, h - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, 0, top, w, h, 1.0, 0);
	p = segment_param_scaled(&segment_param_8x12, 1.25 * s);
	gh = 2 * p.vlength + p.width * 1.35;
	big_text(cv, w / 2, top + (h + gh) / 2, w - 8 * s, h - 6 * s, 1.25 * s, CLOCK_COLOR_LED,
		 names->month[(today.month - 1) % 12]);
}

/* --- the month ---------------------------------------------------------------- */

/*
 * The layout follows the size of the window: designed at
 * CALFACE_MONTH_WIDTH x CALFACE_MONTH_HEIGHT, the navigation and the text
 * grow by the smaller of the two ratios (k), the cells take all the room
 * left, the text centred in them.
 */
typedef struct {
	double k;	/* the scale of the text and of the navigation */
	double w, h;
	double margin, nav_w, header_h;	/* the navigation: four buttons and the title */
	double title_x0, title_x1;
	double names_y;	/* baseline of the weekdays */
	double grid_x, grid_y;	/* the first week, after the column of the ISO weeks */
	double week_w, cell_w, cell_h;
	SegmentParam big, label, digit, week;
} MonthLayout;

/*
 * With the layout below, at scale k: across, the margins, the column of the
 * weeks and seven cells of 30k need w >= 262k (the title, 100k between the
 * buttons, needs only 244k); down, the header, the weekdays and six rows of
 * 17k need h >= 182k. The month was made at 296 x 236, k = 1.
 */
#define MONTH_MIN_W 262.0
#define MONTH_MIN_H 182.0

static double month_fit(double w, double h)
{
	double kw = w / CALFACE_MONTH_WIDTH, kh = h / CALFACE_MONTH_HEIGHT;

	return kw < kh ? kw : kh;
}

double calface_month_max_zoom(double width, double height)
{
	double fit = month_fit(width, height), kw = width / MONTH_MIN_W, kh = height / MONTH_MIN_H;
	double max = fit > 0 ? (kw < kh ? kw : kh) / fit : 1;

	return max > 1 ? max : 1;
}

/*
 * The month fills w x h: k from the size it was made for, times the zoom of
 * the content (Ctrl +), the header and the text that much larger, the
 * cells what is left; no larger than a weekday and the digits still fit a cell.
 */
static MonthLayout layout(double w, double h, double zoom)
{
	MonthLayout l;
	double fit = month_fit(w, h), max = calface_month_max_zoom(w, h);

	if (zoom <= 0)
		zoom = 1;
	if (zoom > max)
		zoom = max;
	l.k = fit * zoom;
	if (l.k < 0.5)
		l.k = 0.5;
	l.w = w;
	l.h = h;
	l.margin = 8 * l.k;
	l.nav_w = 30 * l.k;
	l.header_h = 30 * l.k;
	l.title_x0 = l.margin + 2 * l.nav_w + 4 * l.k;
	l.title_x1 = w - l.margin - 2 * l.nav_w - 4 * l.k;
	l.names_y = l.margin + l.header_h + 23 * l.k;
	l.grid_y = l.names_y + 7 * l.k;
	l.week_w = 32 * l.k;
	l.grid_x = l.margin + l.week_w;
	l.cell_w = (w - l.margin - 4 * l.k - l.grid_x) / 7;
	l.cell_h = (h - l.margin - 4 * l.k - l.grid_y) / 6;
	l.big = segment_param_scaled(&segment_param_8x12, 1.5 * l.k);
	l.label = segment_param_scaled(&segment_param_8x12, l.k);
	l.digit = segment_param_scaled(&segment_param_8x12, l.k);
	l.week = segment_param_scaled(&segment_param_6x8, l.k);
	return l;
}

/* the width a string takes, advance a character */
static double text_width(size_t n, double advance)
{
	return n * advance;
}

/* the button held down (calface_month_press): drawn pushed in */
static CalHit pressed;

void calface_month_press(CalHit hit)
{
	pressed = hit;
}

/*
 * A button of the navigation: one chevron (a month) or two (a year), pointing
 * left (dir -1) or right, drawn as strokes in the middle of the button,
 * whatever the style of the digits; held, pushed in and its chevrons a pixel
 * lower and to the right, as the buttons of the windows.
 */
static void nav_button(Canvas *cv, const MonthLayout *l, double x, int dir, int count, CalHit hit)
{
	int down = pressed == hit;
	double cx = x + l->nav_w / 2 + (down ? l->k : 0), cy = l->margin + l->header_h / 2 + (down ? l->k : 0);
	double s = l->header_h * 0.17, sw = l->header_h * 0.075, gap = s * 1.1;
	int i;

	if (sw < 1.2 * l->k)
		sw = 1.2 * l->k;
	if (down)
		canvas_fill_rect(cv, x + 1, l->margin + 1, l->nav_w - 2, l->header_h - 2,
				 look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.22));
	canvas_bezel(cv, x, l->margin, l->nav_w, l->header_h, 1, !down);
	for (i = 0; i < count; i++) {
		/* the tips: one in the middle, or two either side of it */
		double tip = cx + (count == 2 ? (i ? gap / 2 : -gap / 2) : 0) + dir * s / 2;

		canvas_line(cv, tip - dir * s, cy - s, tip, cy, sw, CLOCK_COLOR_LED);
		canvas_line(cv, tip, cy, tip - dir * s, cy + s, sw, CLOCK_COLOR_LED);
	}
}

void calface_month_draw(Canvas *cv, CalDate shown, CalDate today, int first_weekday,
			const CalNames *names)
{
	MonthLayout l = layout(cv->width, cv->height, canvas_zoom(cv));
	double w = l.w, h = l.h, k = l.k;
	CalDate grid[42];
	char title[16];
	int row, col;

	/* the backdrop around the grid panel only: the panel covers the rest, a whole
	 * second fill of a 4K canvas saved. Whole pixels, so the panel's soft edges
	 * blend over the backdrop as they would over a full fill */
	{
		double gx = ceil(l.margin + 1), gy = ceil(l.margin + l.header_h + 5 * k);
		double gx1 = floor(w - l.margin - 1), gy1 = floor(h - l.margin - 1);

		if (gx1 > gx && gy1 > gy) {
			canvas_fill_rect(cv, 0, 0, w, gy, look_window());
			canvas_fill_rect(cv, 0, gy1, w, h - gy1, look_window());
			canvas_fill_rect(cv, 0, gy, gx, gy1 - gy, look_window());
			canvas_fill_rect(cv, gx1, gy, w - gx1, gy1 - gy, look_window());
		} else {
			canvas_fill_rect(cv, 0, 0, w, h, look_window());
		}
	}
	canvas_bezel(cv, 0, 0, w, h, 1, 1);

	/* the navigation: << < MONTH YEAR > >> */
	nav_button(cv, &l, l.margin, -1, 2, CAL_HIT_PREV_YEAR);
	nav_button(cv, &l, l.margin + l.nav_w + 2 * k, -1, 1, CAL_HIT_PREV_MONTH);
	nav_button(cv, &l, w - l.margin - 2 * l.nav_w - 2 * k, 1, 1, CAL_HIT_NEXT_MONTH);
	nav_button(cv, &l, w - l.margin - l.nav_w, 1, 2, CAL_HIT_NEXT_YEAR);
	/* the month: back to today when clicked, darker while held */
	canvas_fill_rect(cv, l.title_x0 + 1, l.margin + 1, l.title_x1 - l.title_x0 - 2, l.header_h - 2,
			 pressed == CAL_HIT_TODAY ? look_mix(CLOCK_COLOR_BACKGROUND, look_light() ? 0xff000000u : 0xffffffffu, 0.1)
						  : CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, l.title_x0, l.margin, l.title_x1 - l.title_x0, l.header_h, 1, 0);
	snprintf(title, sizeof(title), "%s %04d", names->month[(shown.month - 1) % 12], shown.year % 10000);
	look_string_aligned(cv, &l.big, (l.title_x0 + l.title_x1 - text_width(strlen(title), 13.5 * k)) / 2 + k,
			     l.margin + l.header_h / 2 + 11 * k, 13.5 * k, 0, CLOCK_COLOR_LED, 0, title);

	/* the grid panel */
	canvas_fill_rect(cv, l.margin + 1, l.margin + l.header_h + 5 * k, w - 2 * l.margin - 2,
			 h - 2 * l.margin - l.header_h - 5 * k - 1, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, l.margin, l.margin + l.header_h + 4 * k, w - 2 * l.margin,
		     h - 2 * l.margin - l.header_h - 4 * k, 1, 0);

	/* the weekdays */
	for (col = 0; col < 7; col++) {
		int wd = (first_weekday + col) % 7;
		double x = l.grid_x + col * l.cell_w + (l.cell_w - text_width(3, 9 * k)) / 2;

		look_string_aligned(cv, &l.label, x, l.names_y, 9 * k, 0, wd == 0 ? SUNDAY : CLOCK_COLOR_LED, 0,
				     names->wday[wd]);
	}
	canvas_fill_rect(cv, l.margin + 4 * k, l.grid_y - 3 * k, w - 2 * l.margin - 8 * k, k < 1 ? 1 : k,
			 OTHER_MONTH);

	cal_month_grid(shown.year, shown.month, first_weekday, grid);
	for (row = 0; row < 6; row++) {
		double y = l.grid_y + row * l.cell_h;
		double base = y + (l.cell_h + 11 * k) / 2;	/* the digits centred in the cell */
		CalDate monday = grid[row * 7 + (8 - first_weekday) % 7];
		int week = cal_iso_week(monday.year, monday.month, monday.day);

		{
			char num[4];

			snprintf(num, sizeof(num), "%02d", week % 100);
			look_string_aligned(cv, &l.week, l.margin + (l.week_w - 14 * k) / 2, base - 2 * k, 7 * k, 0, DIM, 0, num);
		}
		for (col = 0; col < 7; col++) {
			CalDate d = grid[row * 7 + col];
			double x = l.grid_x + col * l.cell_w, tx = x + (l.cell_w - 17 * k) / 2;
			int here = d.month == shown.month;
			int is_today = d.year == today.year && d.month == today.month && d.day == today.day;
			uint32_t on = !here ? OTHER_MONTH : (first_weekday + col) % 7 == 0 ? SUNDAY : CLOCK_COLOR_LED;

			if (is_today) {
				/* today lit as a block, the digits cut out of it */
				double bw = l.cell_w - 6 * k, bh = l.cell_h - 4 * k;

				if (bw > 28 * k)
					bw = 28 * k;
				if (bh > 24 * k)
					bh = 24 * k;
				canvas_fill_rect(cv, x + (l.cell_w - bw) / 2, y + (l.cell_h - bh) / 2, bw, bh, on);
				on = CLOCK_COLOR_BACKGROUND;
			}
			if (look_segments()) {
				if (d.day >= 10)
					look_digit(cv, &l.digit, tx, base, on, 0, (unsigned)d.day / 10);
				look_digit(cv, &l.digit, tx + 9 * k, base, on, 0, (unsigned)d.day % 10);
			} else {
				/* the number as one text of the font, ending where the segments' does */
				char num[4];

				snprintf(num, sizeof(num), "%d", d.day % 100);
				look_string_aligned(cv, &l.digit, d.day >= 10 ? tx : tx + 9 * k, base, 9 * k, 1, on, 0, num);
			}
		}
	}
}

CalHit calface_month_hit_zoomed(int width, int height, double zoom, int x, int y)
{
	MonthLayout l = layout(width, height, zoom);
	double w = width;

	if (y < l.margin || y >= l.margin + l.header_h)
		return CAL_HIT_NONE;
	if (x >= l.margin && x < l.margin + l.nav_w)
		return CAL_HIT_PREV_YEAR;
	if (x >= l.margin + l.nav_w + 2 * l.k && x < l.margin + 2 * l.nav_w + 2 * l.k)
		return CAL_HIT_PREV_MONTH;
	if (x >= w - l.margin - l.nav_w && x < w - l.margin)
		return CAL_HIT_NEXT_YEAR;
	if (x >= w - l.margin - 2 * l.nav_w - 2 * l.k && x < w - l.margin - l.nav_w - 2 * l.k)
		return CAL_HIT_NEXT_MONTH;
	if (x >= l.title_x0 && x < l.title_x1)
		return CAL_HIT_TODAY;
	return CAL_HIT_NONE;
}

CalHit calface_month_hit(int width, int height, int x, int y)
{
	return calface_month_hit_zoomed(width, height, 1.0, x, y);
}
