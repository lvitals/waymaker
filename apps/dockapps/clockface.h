/*
 * clockface.h -- the picture of wayclock, apart from the window so the
 * tests can draw it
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
#ifndef WAYMAKER_APPS_CLOCKFACE_H
#define WAYMAKER_APPS_CLOCKFACE_H

#include <WINGs/WCanvas.h>

#define CLOCK_COLOR_LED 0xff55ffffu	/* a lit element of the VFD display */
#define CLOCK_COLOR_OFF 0xff0a2525u	/* an element turned off: a faint trace */
#define CLOCK_COLOR_BACKGROUND 0xff111111u

typedef enum {
	CLOCK_VIEW_BOTH,	/* the dial above, the digits below */
	CLOCK_VIEW_DIAL,	/* the dial alone, over the whole canvas */
	CLOCK_VIEW_DIGITS	/* the digits alone, over the whole canvas */
} ClockView;

/* the top of the digits in CLOCK_VIEW_BOTH, a fraction of the canvas: a click above it is on the dial */
#define CLOCK_DIAL_SPLIT (34.0 / 56.0)

/* the dial with its hands (seconds too) and HH:MM (HH:MM:SS with seconds) in large digits, on a square canvas */
void clockface_draw(Canvas *cv, int hour, int min, int sec, int seconds, ClockView view);

#endif
