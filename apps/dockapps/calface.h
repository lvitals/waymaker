/*
 * calface.h -- the pictures of waycalendar: the tile (the day, its weekday,
 * the month and the year) and the month in a window, apart from the
 * windows so the tests can draw them
 *
 * wayclock's display: seven segment digits, fourteen segment letters, lit
 * or dimmed, on dark panels with a sunken bezel.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_CALFACE_H
#define WAYMAKER_APPS_CALFACE_H

#include <WINGs/WCanvas.h>

typedef struct {
	char wday[7][4];	/* Sunday first, three letters A-Z */
	char month[12][4];
} CalNames;

typedef struct {
	int year, month, day;	/* month 1-12 */
} CalDate;

/* the names of the locale (LC_TIME), upper case, accents dropped; English without one */
void calnames_locale(CalNames *names);
/* the English ones */
void calnames_english(CalNames *names);

/* 0 Sunday ... 6 Saturday */
int cal_weekday(int year, int month, int day);
int cal_days_in_month(int year, int month);
/* the ISO 8601 week of a day */
int cal_iso_week(int year, int month, int day);
/* the month moved by n months (n may be negative), the day kept where it can be */
CalDate cal_add_months(CalDate d, int n);

/*
 * The 42 days of the grid of a month, six weeks starting on first_weekday
 * (0 Sunday, 1 Monday): those of the months around too.
 */
void cal_month_grid(int year, int month, int first_weekday, CalDate grid[42]);

/* the tile */
void calface_tile_draw(Canvas *cv, CalDate today, const CalNames *names);

/* the window with the month: its size at first (it may grow, the picture follows),
 * its picture and where a click went */
#define CALFACE_MONTH_WIDTH 296
#define CALFACE_MONTH_HEIGHT 236

typedef enum {
	CAL_HIT_NONE = 0,
	CAL_HIT_PREV_YEAR,
	CAL_HIT_PREV_MONTH,
	CAL_HIT_TODAY,	/* the name of the month: back to today */
	CAL_HIT_NEXT_MONTH,
	CAL_HIT_NEXT_YEAR
} CalHit;

void calface_month_draw(Canvas *cv, CalDate shown, CalDate today, int first_weekday,
			const CalNames *names);
/* where a click at x, y fell in a window of width x height */
CalHit calface_month_hit(int width, int height, int x, int y);
/* the button held (CAL_HIT_NONE: none): drawn pushed in until it is let go */
void calface_month_press(CalHit hit);
/* the same with the zoom of the content (canvas_zoom) */
CalHit calface_month_hit_zoomed(int width, int height, double zoom, int x, int y);
/* the largest zoom of the content that still grows the month in width x height (1 or more):
 * past it the cells would no longer hold the days */
double calface_month_max_zoom(double width, double height);

#endif
