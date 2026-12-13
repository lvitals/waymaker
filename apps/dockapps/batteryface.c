/*
 * batteryface.c -- the picture of waybattery
 *
 * Laid out on 56 x 56 pixels, as wayclock: a panel of 40 pixels above and
 * a display of 15 below, both sunken.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "batteryface.h"
#include "batterytext.h"
#include "clockface.h"
#include "look.h"

#include <stdio.h>
#include <string.h>

/* the outline of a rectangle, t thick, inside x, y, w, h */
static void frame(Canvas *cv, double x, double y, double w, double h, double t, uint32_t color)
{
	canvas_fill_rect(cv, x, y, w, t, color);
	canvas_fill_rect(cv, x, y + h - t, w, t, color);
	canvas_fill_rect(cv, x, y + t, t, h - 2 * t, color);
	canvas_fill_rect(cv, x + w - t, y + t, t, h - 2 * t, color);
}

/* a lightning bolt around cx, cy, k times its usual size */
static void bolt(Canvas *cv, double cx, double cy, double k, uint32_t color)
{
	static const double pts[][2] = {
		{ 1.5, -6.5 }, { -4.0, 1.0 }, { -0.5, 1.0 }, { -1.5, 6.5 }, { 4.0, -1.0 }, { 0.5, -1.0 },
	};
	size_t i;

	canvas_clear_path(cv);
	for (i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
		if (i == 0)
			canvas_move_to(cv, cx + k * pts[i][0], cy + k * pts[i][1]);
		else
			canvas_line_to(cv, cx + k * pts[i][0], cy + k * pts[i][1]);
	}
	canvas_fill(cv, color);
}

/* the 8 x 12 cells k times larger, strokes heavier for the Dock */
static SegmentParam heavy(double k)
{
	SegmentParam p = segment_param_scaled(&segment_param_8x12, k);

	p.width *= 1.35;
	return p;
}

/*
 * A text of digits, letters, ':' and '%', as large as fits width x height
 * (at most k), centred on cx, its baseline at base.
 */
static void big_text(Canvas *cv, double cx, double base, double width, double height, double k, uint32_t on,
		     uint32_t off, const char *s)
{
	size_t n = strlen(s), i;
	SegmentParam p;
	double adv, total, x, gh;

	if (!look_segments()) {
		/* the look's digits, as large as fits; their bottom where the segments' would be */
		double dh = WMDockLookFitHeight(LOOK_SCREEN, LOOK_DIGITS, s, width, height * 0.88);

		WMDockLookStringCentred(cv, LOOK_SCREEN, LOOK_DIGITS, cx, base, dh, on, off, s);
		return;
	}
	for (;; k -= 0.02) {
		p = heavy(k);
		adv = p.hlength + p.width + 2.2 * k;
		total = adv * (double)n - 2.2 * k;
		if ((total <= width && 2 * p.vlength + p.width <= height) || k <= 0.7)
			break;
	}
	gh = 2 * p.vlength + p.width;
	x = cx - total / 2;
	for (i = 0; i < n; i++, x += adv) {
		char c = s[i];

		if (c == ':') {
			canvas_fill_rect(cv, x + adv / 2 - p.width, base - gh * 0.72, p.width, p.width, on);
			canvas_fill_rect(cv, x + adv / 2 - p.width, base - gh * 0.3, p.width, p.width, on);
		} else if (c == '%') {
			double gw = p.hlength + p.width, d = p.width * 1.3;

			canvas_fill_rect(cv, x, base - gh, d, d, on);
			canvas_fill_rect(cv, x + gw - d, base - d, d, d, on);
			canvas_line(cv, x + gw, base - gh, x, base, p.width, on);
		} else if (c >= '0' && c <= '9') {
			/* a leading 1 lights only its right side: no dark 8 beside it */
			segment_digit(cv, &p, x, base, on, i == 0 && c == '1' ? 0 : off, (unsigned)(c - '0'));
		} else {
			segment_alpha(cv, &p, x, base, on, 0, c);
		}
	}
}

/* the time left as the display shows it: until empty negative, until full positive */
static void time_text(char *out, size_t size, const Battery *bat)
{
	int m = bat->remaining_min;

	snprintf(out, size, "%s%d:%02d", bat->status == BATTERY_DISCHARGING ? "-" : "", m / 60 % 100, m % 60);
}

/*
 * The tile: the battery and its charge above, with the time left (or what
 * the battery does, AC on mains when there is no time to tell: full) under
 * it; the charge in large digits below, or with time_large the time in
 * large digits below (negative until empty) and the charge above. Amber
 * when it runs low on battery.
 */
void batteryface_draw_mode(Canvas *cv, const PowerSupply *ps, int time_large)
{
	double w = cv->width < cv->height ? cv->width : cv->height;
	double s = w / 56.0, top = 34 * s, h = w - top, fill;
	const Battery *bat = ps->nbatteries > 0 ? &ps->batteries[0] : NULL;
	int capacity = bat && bat->capacity <= 100 ? (int)bat->capacity : -1;
	/* a time of 0 (full, the firmware still saying charging) tells nothing */
	int timed = bat && bat->remaining_min > 0;
	int online;
	uint32_t on = CLOCK_COLOR_LED, off = CLOCK_COLOR_OFF;
	BatteryText text;
	char state[16], charge[16], time[16];

	battery_text(ps, &text);
	online = strcmp(text.line[3], " AC ") == 0;
	if (bat && bat->status == BATTERY_DISCHARGING && capacity >= 0 && capacity <= BATTERY_LOW_PERCENT) {
		on = BATTERY_COLOR_LOW;
		off = BATTERY_COLOR_LOW_OFF;
	}

	/* the panel above: the battery, its charge, the bolt on mains */
	canvas_bezel(cv, 0, 0, w, top, 1, 0);
	canvas_fill_rect(cv, 1, 1, w - 2, top - 2, CLOCK_COLOR_BACKGROUND);
	frame(cv, 9 * s, 4 * s, 34 * s, 12 * s, s < 1 ? 1 : (int)s, on);
	canvas_fill_rect(cv, 43 * s, 7 * s, 3 * s, 6 * s, on);
	canvas_fill_rect(cv, 11 * s, 6 * s, 30 * s, 8 * s, off);
	fill = capacity > 0 ? 30 * s * capacity / 100.0 : 0;
	if (fill > 0)
		canvas_fill_rect(cv, 11 * s, 6 * s, fill < 1 ? 1 : fill, 8 * s, on);
	if (online) {
		/*
		 * A thin halo, the bolt shifted a pixel each way, cuts it out of
		 * the charge; the bolt itself stays full size and lit
		 */
		double d = s < 1 ? 1 : s;
		int dx, dy;

		for (dy = -1; dy <= 1; dy++)
			for (dx = -1; dx <= 1; dx++)
				if (dx || dy)
					bolt(cv, 26 * s + dx * d, 10 * s + dy * d, 0.9 * s, CLOCK_COLOR_BACKGROUND);
		bolt(cv, 26 * s, 10 * s, 0.9 * s, on);
	}

	/* what it does when there is no time to tell: AC on mains (full, or not charging) */
	if (online && (!bat || bat->status != BATTERY_DISCHARGING))
		snprintf(state, sizeof(state), "AC");
	else if (bat && strcmp(text.line[1], "DISC") == 0)
		snprintf(state, sizeof(state), "DISC");
	else
		snprintf(state, sizeof(state), "----");
	if (capacity < 0)
		snprintf(charge, sizeof(charge), "%s", bat ? "---" : "NONE");
	else
		snprintf(charge, sizeof(charge), "%d%%", capacity);
	if (timed)
		time_text(time, sizeof(time), bat);
	else
		snprintf(time, sizeof(time), "%s", state);

	/* under it: the time left, else what it does; or the charge */
	big_text(cv, w / 2, 31 * s, w - 8 * s, 12 * s, 1.0 * s, on, off, time_large ? charge : time);

	/* the display below: the charge, or the time */
	canvas_fill_rect(cv, 1, top + 1, w - 2, h - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, 0, top, w, h, 1.0, 0);
	big_text(cv, w / 2, top + (h + 2 * heavy(1.45 * s).vlength + heavy(1.45 * s).width) / 2 - 0.5, w - 6 * s,
		 h - 5 * s, 1.45 * s, (time_large ? !timed && !online : capacity < 0) ? off : on, off,
		 time_large ? time : charge);
}

void batteryface_draw(Canvas *cv, const PowerSupply *ps)
{
	batteryface_draw_mode(cv, ps, 0);
}
