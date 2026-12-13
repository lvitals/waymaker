/*
 * waymatrix.c -- the rain of "The Matrix" in the Dock
 *
 * Port of wmMatrix 0.2 to libwings, with cmatrix's rain in wayclock's
 * fourteen segment glyphs (matrixrain.c). A double click fills the screen with the rain (wmMatrix
 * ran xscreensaver there): Escape stops it, "SYSTEM FAILURE" shows a moment
 * and the screen is back. -c runs a command instead, -cr one on a double
 * click of the right button.
 *
 * This program is free software; you can redistribute it and/or modify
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
#include "matrixrain.h"

#include <WINGs/WUtil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

#define FRAME_MS 40	/* wmMatrix drew every 20 ms only what changed; we draw it all */
#define TILE_FRAMES 3	/* in the Dock the rain falls slower: a step every 3 frames (120 ms) */
#define DOUBLE_CLICK_MS 500

static MatrixRain *rain;
static double scale = 0.75;	/* -med */
static int asynch, changes;	/* cmatrix -a, -k */
static const char *command[4];	/* by button: 1 -c, 3 -cr */
static long last_click[4];

/* the screen full of rain */
#define HINT_MS 3000	/* the hint to quit, then it fades */
#define HINT_FADE_MS 1000
#define FAILURE_MS 1500	/* SYSTEM FAILURE, then the screen is back */

#define MAX_SCREENS 16	/* one window of rain on each monitor */

static DockApp *the_app;
static DockWindow *screen_window[MAX_SCREENS];
static MatrixRain *screen_rain[MAX_SCREENS];
static int screens;
static enum { SCREEN_OFF, SCREEN_RAIN, SCREEN_FAILURE } screen_state;
static long screen_since;	/* when the state began */

/* the hint, in the language of the session (the segment font: letters without accents) */
#define HINT_TEXT _("ESC TO EXIT")

static long now_ms(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return tv.tv_sec * 1000L + tv.tv_usec / 1000;
}

static void draw(DockApp *app, Canvas *cv, void *data)
{
	(void)app;
	(void)data;
	if (rain == NULL || rain->width != cv->width || rain->height != cv->height) {
		matrix_destroy(rain);	/* the compositor gave another size */
		rain = matrix_create(cv->width, cv->height, scale, (uint32_t)now_ms());
		if (rain == NULL)
			return;
		rain->asynch = asynch;
		rain->changes = changes;
		/* already falling: a tile never empty, its preview neither */
		for (int i = 0; i < 24; i++)
			matrix_step(rain);
	}
	matrix_draw(rain, cv);
}

static void tick(DockApp *app, void *data)
{
	static int frame;
	int i;

	(void)app;
	(void)data;
	if (rain && ++frame >= TILE_FRAMES) {
		frame = 0;
		matrix_step(rain);
	}
	for (i = 0; i < screens; i++)
		if (screen_state == SCREEN_RAIN && screen_rain[i])
			matrix_step(screen_rain[i]);
	if (screen_state == SCREEN_FAILURE && now_ms() - screen_since >= FAILURE_MS) {
		screen_state = SCREEN_OFF;
		for (i = 0; i < screens; i++) {
			dockwindow_hide(screen_window[i]);
			matrix_destroy(screen_rain[i]);
			screen_rain[i] = NULL;
		}
	}
	if (screen_state == SCREEN_RAIN)
		for (i = 0; i < screens; i++)
			dockwindow_redraw(screen_window[i]);
}

static void draw_screen(DockWindow *w, Canvas *cv, void *data)
{
	long t = now_ms() - screen_since;
	MatrixRain **rp = NULL;
	int i;

	(void)data;
	for (i = 0; i < screens && rp == NULL; i++)
		if (screen_window[i] == w)
			rp = &screen_rain[i];
	if (rp == NULL)
		return;
#define screen_rain (*rp)
	if (screen_rain == NULL || screen_rain->width != cv->width || screen_rain->height != cv->height) {
		double k = cv->height / 400.0;	/* some forty rows, whatever the screen */

		matrix_destroy(screen_rain);
		screen_rain = matrix_create(cv->width, cv->height, k < 1.5 ? 1.5 : k, (uint32_t)now_ms());
		if (screen_rain == NULL) {
			canvas_fill_rect(cv, 0, 0, cv->width, cv->height, look_mix(LOOK_BACK, look_light() ? LOOK_BACK : 0xff000000u, 0.5));
			return;
		}
		screen_rain->bezel = 0;
		screen_rain->asynch = asynch;
		screen_rain->changes = changes;
	}
	matrix_draw(screen_rain, cv);
	if (screen_state == SCREEN_RAIN && t < HINT_MS + HINT_FADE_MS)
		matrix_draw_hint(cv, HINT_TEXT, t < HINT_MS ? 1.0 : 1.0 - (double)(t - HINT_MS) / HINT_FADE_MS);
	else if (screen_state == SCREEN_FAILURE)
		matrix_draw_failure(cv);
}
#undef screen_rain

/* Escape: the rain stops, SYSTEM FAILURE (tick() closes the screen after it) */
static int screen_key(DockWindow *w, unsigned keysym, void *data)
{
	(void)data;
	if (keysym != WK_Escape)
		return 0;
	if (screen_state == SCREEN_RAIN) {
		int i;

		screen_state = SCREEN_FAILURE;
		screen_since = now_ms();
		/* on every monitor */
		for (i = 0; i < screens; i++)
			dockwindow_redraw(screen_window[i]);
	}
	(void)w;
	return 1;	/* not closed by Escape itself */
}

static const DockWindowSpec screen_spec = {
	"WayMatrix", N_("Matrix"), 640, 480, 0, 1, draw_screen, NULL, screen_key, NULL, NULL, NULL, NULL, NULL,
};

static void full_screen(void)
{
	int i, n;

	if (screen_state != SCREEN_OFF)
		return;
	/* a window on each monitor, made again when monitors came or went */
	n = dockapp_output_count(the_app);
	if (n > MAX_SCREENS)
		n = MAX_SCREENS;
	if (n != screens) {
		for (i = 0; i < screens; i++)
			dockwindow_destroy(screen_window[i]);
		screens = 0;
		DockWindowSpec spec = screen_spec;

		spec.title = screen_spec.title;
		for (i = 0; i < n; i++)
			if ((screen_window[screens] = dockwindow_create_on_output(the_app, &spec, i + 1)) != NULL)
				screens++;
	}
	if (screens == 0)
		return;
	screen_state = SCREEN_RAIN;
	screen_since = now_ms();
	for (i = 0; i < screens; i++)
		dockwindow_show(screen_window[i]);
}

/* the command runs apart from us, its own session */
static void run(const char *cmd)
{
	pid_t pid = fork();

	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) {
		int status;

		while (waitpid(pid, &status, 0) < 0)
			;
	}
}

static void button(DockApp *app, unsigned b, double x, double y, void *data)
{
	long t = now_ms();

	the_app = app;
	(void)x;
	(void)y;
	(void)data;
	if (b >= 4 || (command[b] == NULL && b != 1))
		return;
	if (t - last_click[b] <= DOUBLE_CLICK_MS) {
		last_click[b] = 0;
		if (command[b])
			run(command[b]);
		else
			full_screen();	/* the left button without -c */
	} else {
		last_click[b] = t;
	}
}

static void usage(const char *argv0)
{
	printf(_("Usage: %s [-a] [-k] [-c cmd] [-cr cmd] [-sml | -med | -lrg]\n"
	       "cmatrix's rain of \"The Matrix\" in wayclock's glyphs.\n"
	       "A double click fills the screen with it; Escape leaves it.\n"
	       "  -a       columns at their own speeds (cmatrix -a)\n"
	       "  -k       characters change while they fall (cmatrix -k)\n"
	       "  -c cmd   a command run on a double click instead\n"
	       "  -cr cmd  command run on a double click of the right button\n"
	       "  -sml     small glyphs\n"
	       "  -med     medium glyphs (the default)\n"
	       "  -lrg     large glyphs\n"), argv0);
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	DockAppSpec spec;
	int i;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */
	for (i = 1; i < argc; i++) {
		if ((strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "-cr") == 0)) {
			if (i + 1 >= argc || argv[i + 1][0] == '-') {
				fprintf(stderr, _("waymatrix: no command given to %s\n"), argv[i]);
				usage(argv[0]);
				return EXIT_FAILURE;
			}
			command[argv[i][2] == 'r' ? 3 : 1] = argv[i + 1];
			i++;
		} else if (strcmp(argv[i], "-a") == 0) {
			asynch = 1;
		} else if (strcmp(argv[i], "-k") == 0) {
			changes = 1;
		} else if (strcmp(argv[i], "-sml") == 0) {
			scale = 0.6;
		} else if (strcmp(argv[i], "-med") == 0) {
			scale = 0.75;
		} else if (strcmp(argv[i], "-lrg") == 0) {
			scale = 1.0;
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			usage(argv[0]);
			return EXIT_SUCCESS;
		} else {
			usage(argv[0]);
			return EXIT_FAILURE;
		}
	}
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayMatrix";
	spec.title = N_("Matrix");
	spec.draw = draw;
	spec.tick = tick;
	spec.button = button;
	spec.interval_ms = FRAME_MS;
	return dockapp_run(&argc, argv, &spec);
}
