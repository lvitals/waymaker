/*
 * wayeyes.c -- two eyes that follow the pointer
 *
 * On libwings and the Canvas. Wayland
 * tells a client where the pointer is only while it is over one of its
 * surfaces, so the eyes follow it across their own window.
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
#include <WINGs/WDockApp.h>
#include "eyes.h"

#include <errno.h>
#include <WINGs/WUtil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double pointer_x = 0.5, pointer_y = 0.5;
/* the size last drawn at and where the pupils went: a motion that moves no pupil draws nothing */
static unsigned drawn_w, drawn_h;
static int drawn_at[4];

static void draw(DockApp *app, Canvas *cv, void *data)
{
	(void)app;
	(void)data;
	eyes_draw(cv, pointer_x, pointer_y);
	drawn_w = cv->width;
	drawn_h = cv->height;
	eyes_pupils_at(pointer_x, pointer_y, drawn_w, drawn_h, drawn_at);
}

static void pointer(DockApp *app, double x, double y, void *data)
{
	int at[4];

	(void)data;
	pointer_x = x;
	pointer_y = y;
	if (drawn_w > 0) {
		eyes_pupils_at(x, y, drawn_w, drawn_h, at);
		if (memcmp(at, drawn_at, sizeof(at)) == 0)
			return;
	}
	dockapp_redraw(app);
}

static int parse_size(const char *opt, const char *s, unsigned *out)
{
	char *end;
	long v;

	errno = 0;
	v = strtol(s, &end, 10);
	if (*s == '\0' || *end != '\0' || errno != 0 || v < 1 || v > 32767) {
		fprintf(stderr, _("wayeyes: %s must be 1-32767, not '%s'\n"), opt, s);
		return 0;
	}
	*out = (unsigned)v;
	return 1;
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	DockAppSpec spec;
	unsigned width = 512, height = 384;
	int i, window = 0;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
			if (!parse_size(argv[i], argv[i + 1], &width))
				return EXIT_FAILURE;
			i++;
		} else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
			if (!parse_size(argv[i], argv[i + 1], &height))
				return EXIT_FAILURE;
			i++;
		} else if (strcmp(argv[i], "--window") == 0) {
			window = 1;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(_("Usage: %s [--window [--width N] [--height N]]\n"
			       "Two eyes in the Dock that follow the pointer across the screen.\n"
			       "  --window    in a window of their own instead\n"
			       "  --width N   width of that window (default 512)\n"
			       "  --height N  height of that window (default 384)\n"), argv[0]);
			return EXIT_SUCCESS;
		} else {
			fprintf(stderr, _("wayeyes: unknown argument '%s'\n"), argv[i]);
			return EXIT_FAILURE;
		}
	}
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayEyes";
	spec.title = N_("Eyes");
	if (window) {
		spec.window = 1;
		spec.width = width;
		spec.height = height;
	}
	spec.draw = draw;
	spec.pointer = pointer;
	return dockapp_run(&argc, argv, &spec);
}
