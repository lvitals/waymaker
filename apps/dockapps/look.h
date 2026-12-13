/*
 * look.h -- the colors of the dockapps' displays, from the look chosen for
 * each (WPrefs › Desktop › Dockapps, the Dock's menu: WDockLook.h). The
 * host reads it from the dockapp's domain and follows it; before that, and
 * in the tests, it is the default: the cyan VFD.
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
#ifndef WAYMAKER_APPS_LOOK_H
#define WAYMAKER_APPS_LOOK_H

#include <WINGs/WDockApp.h>
#include <WINGs/WDockLook.h>
#include <WINGs/WSegment.h>

#include <stdint.h>

#define LOOK (dockapp_look())
#define LOOK_LIT (LOOK->colors.lit)	/* a lit element of the display */
#define LOOK_UNLIT (LOOK->colors.unlit)	/* an element turned off: a faint trace */
#define LOOK_BACK (LOOK->colors.back)
#define LOOK_ACCENT (LOOK->colors.accent)	/* what stands apart: Sundays, sent traffic, too loud */
#define LOOK_DIM (LOOK->colors.dim)	/* labels: between the lit and the unlit */
#define LOOK_FAINT (LOOK->colors.faint)	/* there, out of the way */
#define LOOK_DIGITS (LOOK->digits)
#define LOOK_SCREEN (dockapp_look_screen())	/* NULL in the tests: no system font */
#define LOOK_ALERT 0xffff5040u	/* too much, muted: red whatever the look */

/* t of the way from a to b */
static inline uint32_t look_mix(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0xff000000u;
	int shift;

	for (shift = 0; shift <= 16; shift += 8) {
		double ca = (a >> shift) & 0xff, cb = (b >> shift) & 0xff;

		out |= (uint32_t)(ca + (cb - ca) * t + 0.5) << shift;
	}
	return out;
}

/* a light background (the LCD, paper) */
static inline int look_light(void)
{
	uint32_t b = LOOK_BACK;

	return ((b >> 16 & 0xff) * 3 + (b >> 8 & 0xff) * 6 + (b & 0xff)) / 10 > 128;
}

/* around the panels of a window: a shade off the display's background */
static inline uint32_t look_window(void)
{
	return look_light() ? look_mix(LOOK_BACK, 0xff000000u, 0.08) : look_mix(LOOK_BACK, 0xffffffffu, 0.066);
}

/* the default look's digits are the segments the faces were made for; any other is drawn by WDockLook.h */
static inline int look_segments(void)
{
	return LOOK_DIGITS == WMDockDigitsSegments;
}

#endif
