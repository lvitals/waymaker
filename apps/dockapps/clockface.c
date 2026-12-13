/*
 * clockface.c -- the picture of wayclock
 *
 * The layout is made for a 56 pixel icon and scaled to the canvas.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "clockface.h"
#include "look.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/*
 * The display: HH:MM, or HH:MM:SS with seconds, in digits as large as fit
 * with a margin, strokes heavier for the Dock. Centred on what is lit: a
 * leading 1 lights only its right side, so the digits move left by half of
 * the side left dark.
 */
static void display(Canvas *cv, WMScreen *scr, double width, double top, int hour, int min, int sec, int seconds,
		    double largest)
{
	double s = width / 56.0, h = width - top, room = width - 8 * s, k, adv = 0, sp = 0, gap = 0, glyph = 0, total = 0;
	double x, base, gh;
	unsigned d[6];
	int n = seconds ? 6 : 4, i;
	SegmentParam p;

	if (!look_segments()) {
		/* another style of the look: as large as fits, a margin round it */
		char text[16];
		double dh;

		if (seconds)
			snprintf(text, sizeof(text), "%02d:%02d:%02d", hour % 100, min % 100, sec % 100);
		else
			snprintf(text, sizeof(text), "%02d:%02d", hour % 100, min % 100);
		dh = WMDockLookFitHeight(scr, LOOK_DIGITS, text, room, (h - 8 * s) * (largest > 2 ? 0.62 : 1));
		WMDockLookStringCentred(cv, scr, LOOK_DIGITS, width / 2, top + (h + dh) / 2, dh, CLOCK_COLOR_LED,
					CLOCK_COLOR_OFF, text);
		return;
	}
	d[0] = (unsigned)hour % 100 / 10;
	d[1] = (unsigned)hour % 10;
	d[2] = (unsigned)min % 100 / 10;
	d[3] = (unsigned)min % 10;
	d[4] = (unsigned)sec % 100 / 10;
	d[5] = (unsigned)sec % 10;
	for (k = largest; k > 0.6; k -= 0.02) {
		p = segment_param_scaled(&segment_param_8x12, k * s);
		p.width *= 1.35;
		glyph = p.hlength + p.width;
		sp = 2.0 * k * s;	/* between the digits of a pair */
		gap = 4.5 * k * s;	/* where a colon goes */
		total = n * glyph + (n / 2) * sp + (n / 2 - 1) * gap;
		if (total <= room && 2 * p.vlength + p.width <= h - 6 * s)
			break;
	}
	adv = glyph + sp;
	gh = 2 * p.vlength + p.width;
	x = (width - total) / 2;
	if (d[0] == 1)
		x -= p.hlength / 2;	/* only the right side of a 1 is lit */
	base = top + (h + gh) / 2;
	/* a leading 1, moved left: its dark segments would touch the edge, it shows without them */
	for (i = 0; i < n; i++)
		segment_digit(cv, &p, x + i * adv + (i / 2) * (gap - sp), base, CLOCK_COLOR_LED,
			      i == 0 && d[0] == 1 ? 0 : CLOCK_COLOR_OFF, d[i]);
	/* the colons, in the middle of their gaps */
	canvas_clear_path(cv);
	for (i = 1; i < n / 2; i++) {
		double cx = x + 2 * i * adv + (i - 1) * (gap - sp) - sp + (gap) / 2 - p.width / 2;

		canvas_rectangle(cv, cx, base - gh * 0.72, p.width, p.width);
		canvas_rectangle(cv, cx, base - gh * 0.3, p.width, p.width);
	}
	canvas_fill(cv, CLOCK_COLOR_LED);
}

/* the dial in the box from 0 to width across, top high; strokes as heavy as at radius 15 of 56 */
static void dial(Canvas *cv, double width, double top, double radius, int hour, int min, int sec)
{
	double cx = width / 2, cy = top / 2, w = radius / (15 * width / 56.0);
	double angle;
	int i;

	/* a small tick every hour and a larger one every three */
	canvas_bezel(cv, 0, 0, width, top, 1, 0);
	canvas_fill_rect(cv, 1, 1, width - 2, top - 2, CLOCK_COLOR_BACKGROUND);
	for (i = 0; i < 12; i++) {
		double ratio = i % 3 == 0 ? 0.8 : 0.88;
		double a = i * 2 * M_PI / 12.0;

		canvas_line(cv, cx + ratio * radius * sin(a), cy - ratio * radius * cos(a),
			    cx + radius * sin(a), cy - radius * cos(a), (i % 3 == 0 ? 2.0 : 1.0) * w,
			    CLOCK_COLOR_LED);
	}

	/* the hands: seconds, minutes, hours */
	angle = sec * 2 * M_PI / 60.0;
	canvas_line(cv, cx, cy, cx + 0.75 * radius * sin(angle), cy - 0.75 * radius * cos(angle),
		    0.75 * w, CLOCK_COLOR_LED);
	angle = min * 2 * M_PI / 60.0 + sec / 60.0 * 2 * M_PI / 60.0;
	canvas_line(cv, cx, cy, cx + 0.75 * radius * sin(angle), cy - 0.75 * radius * cos(angle),
		    1.5 * w, CLOCK_COLOR_LED);
	angle = hour * 2 * M_PI / 12.0 + min / 60.0 * 2 * M_PI / 12.0;
	canvas_line(cv, cx, cy, cx + 0.5 * radius * sin(angle), cy - 0.5 * radius * cos(angle),
		    2.5 * w, CLOCK_COLOR_LED);
}

/* a line with round ends */
static void rounded(Canvas *cv, double x0, double y0, double x1, double y1, double width, uint32_t color)
{
	canvas_line(cv, x0, y0, x1, y1, width, color);
	canvas_clear_path(cv);
	canvas_ellipse(cv, x0, y0, width / 2, width / 2, 1);
	canvas_ellipse(cv, x1, y1, width / 2, width / 2, 1);
	canvas_fill(cv, color);
}

/*
 * The clean dial, as a watch's: a dot for each hour (the quarters larger),
 * no box but the display's, the hour and minute hands rounded, the seconds
 * a thin hand of the look's second color, with a short tail and a hub.
 */
static void minimal(Canvas *cv, double width, int hour, int min, int sec, int seconds)
{
	double c = width / 2, s = width / 56.0, r = 24 * s, a;
	int i;

	canvas_fill_rect(cv, 1, 1, width - 2, width - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, 0, 0, width, width, 1.0, 0);
	canvas_clear_path(cv);
	for (i = 0; i < 12; i++) {
		double d = i % 3 == 0 ? 1.7 * s : 0.95 * s;

		a = i * 2 * M_PI / 12.0;
		canvas_ellipse(cv, c + 0.86 * r * sin(a), c - 0.86 * r * cos(a), d, d, 1);
	}
	canvas_fill(cv, LOOK_DIM);
	canvas_clear_path(cv);
	for (i = 0; i < 12; i += 3) {
		a = i * 2 * M_PI / 12.0;
		canvas_ellipse(cv, c + 0.86 * r * sin(a), c - 0.86 * r * cos(a), 1.7 * s, 1.7 * s, 1);
	}
	canvas_fill(cv, CLOCK_COLOR_LED);

	a = hour * 2 * M_PI / 12.0 + min / 60.0 * 2 * M_PI / 12.0;
	rounded(cv, c, c, c + 0.47 * r * sin(a), c - 0.47 * r * cos(a), 3.2 * s, CLOCK_COLOR_LED);
	a = min * 2 * M_PI / 60.0 + sec / 60.0 * 2 * M_PI / 60.0;
	rounded(cv, c, c, c + 0.72 * r * sin(a), c - 0.72 * r * cos(a), 2.2 * s, CLOCK_COLOR_LED);
	if (seconds) {
		a = sec * 2 * M_PI / 60.0;
		rounded(cv, c - 0.18 * r * sin(a), c + 0.18 * r * cos(a), c + 0.8 * r * sin(a), c - 0.8 * r * cos(a),
			0.9 * s, LOOK_ACCENT);
	}
	canvas_clear_path(cv);
	canvas_ellipse(cv, c, c, 2.2 * s, 2.2 * s, 1);
	canvas_fill(cv, seconds ? LOOK_ACCENT : CLOCK_COLOR_LED);
	canvas_clear_path(cv);
	canvas_ellipse(cv, c, c, 0.9 * s, 0.9 * s, 1);
	canvas_fill(cv, CLOCK_COLOR_BACKGROUND);
}

/* the abbreviated weekday of the locale in capitals, those of Latin-1 too (sáb: SÁB) */
static void weekday(const struct tm *tm, char *out, size_t size)
{
	unsigned char *p;

	if (strftime(out, size, "%a", tm) == 0)
		snprintf(out, size, "%d", tm->tm_wday);
	out[strcspn(out, ".")] = 0;	/* "seg." */
	for (p = (unsigned char *)out; *p; p++) {
		if (*p < 0x80)
			*p = (unsigned char)toupper(*p);
		else if (*p == 0xc3 && p[1] >= 0xa0 && p[1] <= 0xbe && p[1] != 0xb7)
			*++p -= 0x20;	/* U+00E0..U+00FE: their capitals 32 below */
	}
}

/*
 * The time and the date: the weekday and the day in the look's second
 * color above, HH:MM (HH:MM:SS) as large as fits below; one display.
 */
static void dated(Canvas *cv, WMScreen *scr, double width, const struct tm *tm, int seconds)
{
	double s = width / 56.0, dh, th;
	char date[48], name[32], time[16];

	canvas_fill_rect(cv, 1, 1, width - 2, width - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, 0, 0, width, width, 1.0, 0);
	weekday(tm, name, sizeof(name));
	snprintf(date, sizeof(date), "%s %d", name, tm->tm_mday);
	dh = WMDockLookFitHeight(scr, LOOK_DIGITS, date, width - 12 * s, 9 * s);
	WMDockLookStringCentred(cv, scr, LOOK_DIGITS, width / 2, 8 * s + dh, dh, LOOK_ACCENT,
				look_mix(LOOK_BACK, LOOK_ACCENT, 0.1), date);
	canvas_fill_rect(cv, 6 * s, 22 * s, width - 12 * s, s > 1 ? s : 1, LOOK_FAINT);
	if (seconds)
		snprintf(time, sizeof(time), "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec);
	else
		snprintf(time, sizeof(time), "%02d:%02d", tm->tm_hour, tm->tm_min);
	th = WMDockLookFitHeight(scr, LOOK_DIGITS, time, width - 9 * s, 21 * s);
	WMDockLookStringCentred(cv, scr, LOOK_DIGITS, width / 2, 23 * s + (width - 23 * s + th) / 2 - s, th,
				CLOCK_COLOR_LED, CLOCK_COLOR_OFF, time);
}

void clockface_draw_full(Canvas *cv, WMScreen *scr, const struct tm *tm, int seconds, ClockView view)
{
	double width = cv->width < cv->height ? cv->width : cv->height, s = width / 56.0;
	double top = view == CLOCK_VIEW_BOTH ? CLOCK_DIAL_SPLIT * width : view == CLOCK_VIEW_DIAL ? width : 0;
	double h = width - top;

	if (view == CLOCK_VIEW_MINIMAL) {
		minimal(cv, width, tm->tm_hour, tm->tm_min, tm->tm_sec, seconds);
		return;
	}
	if (view == CLOCK_VIEW_DATE) {
		dated(cv, scr, width, tm, seconds);
		return;
	}
	if (view != CLOCK_VIEW_DIAL) {
		canvas_fill_rect(cv, 1, top + 1, width - 2, h - 2, CLOCK_COLOR_BACKGROUND);
		canvas_bezel(cv, 0, top, width, h, 1.0, 0);
		display(cv, scr, width, top, tm->tm_hour, tm->tm_min, tm->tm_sec, seconds,
			view == CLOCK_VIEW_BOTH ? 1.3 : 3.0);
	}
	if (view != CLOCK_VIEW_DIGITS)
		dial(cv, width, top, view == CLOCK_VIEW_BOTH ? 15 * s : 24 * s, tm->tm_hour, tm->tm_min, tm->tm_sec);
}

void clockface_draw(Canvas *cv, int hour, int min, int sec, int seconds, ClockView view)
{
	struct tm tm;

	memset(&tm, 0, sizeof(tm));
	tm.tm_hour = hour;
	tm.tm_min = min;
	tm.tm_sec = sec;
	tm.tm_mday = 1;
	clockface_draw_full(cv, NULL, &tm, seconds, view);
}
