/*
 * eyes.c -- the picture of wayeyes
 *
 * The eyes' white and their pupils.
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
#include "eyes.h"

#include <math.h>

#define EYE_LEFT 0.25
#define EYE_RIGHT 0.75
#define EYE_Y 0.5
#define PUPIL_RANGE_X 0.13
#define PUPIL_RANGE_Y 0.3

/*
 * The white of an eye and its outline. wlmeyes scales a circle of radius
 * diag by (0.2 w / diag, 0.4 h / diag) and strokes it diag / 10 wide in
 * that space: an ellipse of 0.2 w x 0.4 h, its outline 0.02 w across and
 * 0.04 h high.
 */
static void draw_around(Canvas *cv, double x, double y)
{
	double w = cv->width, h = cv->height;

	canvas_clear_path(cv);
	canvas_ellipse(cv, x * w, y * h, 0.2 * w, 0.4 * h, 0);
	canvas_fill(cv, 0xffffffffu);
	canvas_ellipse_ring(cv, x * w, y * h, 0.2 * w, 0.4 * h, 0.02 * w, 0.04 * h, 0xff000000u);
}

void eyes_pupil(double px, double py, double cx, double cy, double w, double h,
		double *ox, double *oy)
{
	double rx = px - cx, ry = py - cy;
	double ratio = (rx / w) * (rx / w) + (ry / h) * (ry / h);

	if (ratio > 1.0) {
		rx /= sqrt(ratio);
		ry /= sqrt(ratio);
	}
	*ox = rx + cx;
	*oy = ry + cy;
}

void eyes_pupils_at(double px, double py, unsigned width, unsigned height, int at[4])
{
	double x, y;

	eyes_pupil(px, py, EYE_LEFT, EYE_Y, PUPIL_RANGE_X, PUPIL_RANGE_Y, &x, &y);
	at[0] = (int)(width * x);
	at[1] = (int)(height * y);
	eyes_pupil(px, py, EYE_RIGHT, EYE_Y, PUPIL_RANGE_X, PUPIL_RANGE_Y, &x, &y);
	at[2] = (int)(width * x);
	at[3] = (int)(height * y);
}

/* a round dot, as wlmeyes' zero length line with round caps */
static void draw_pupil(Canvas *cv, int x, int y)
{
	double w = cv->width, h = cv->height;

	canvas_clear_path(cv);
	canvas_ellipse(cv, x, y, sqrt(w * w + h * h) / 30, sqrt(w * w + h * h) / 30, 0);
	canvas_fill(cv, 0xff000000u);
}

void eyes_draw(Canvas *cv, double px, double py)
{
	int at[4];

	eyes_pupils_at(px, py, cv->width, cv->height, at);
	draw_around(cv, EYE_LEFT, EYE_Y);
	draw_around(cv, EYE_RIGHT, EYE_Y);
	draw_pupil(cv, at[0], at[1]);
	draw_pupil(cv, at[2], at[3]);
}
