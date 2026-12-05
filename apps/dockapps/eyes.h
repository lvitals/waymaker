/*
 * eyes.h -- the picture of wayeyes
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
#ifndef WAYMAKER_APPS_EYES_H
#define WAYMAKER_APPS_EYES_H

#include <WINGs/WCanvas.h>

/* two eyes looking at (px, py), given from 0 to 1 across the canvas */
void eyes_draw(Canvas *cv, double px, double py);

/* where a pupil goes: the pointer, pulled back inside the ellipse w x h around (cx, cy) */
void eyes_pupil(double px, double py, double cx, double cy, double w, double h,
		double *ox, double *oy);

/* where the two pupils are drawn on a canvas of width x height: left x, y, right x, y */
void eyes_pupils_at(double px, double py, unsigned width, unsigned height, int at[4]);

#endif
