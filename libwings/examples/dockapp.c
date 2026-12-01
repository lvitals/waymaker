/*
 * dockapp.c -- the smallest dockapp: the dockapp API of libwings
 *
 *   examples/dockapp            in the Dock of Waymaker, else a small window
 *   examples/dockapp --window   an ordinary window
 *
 * A ring drawn on the Canvas (WCanvas.h) and, over it, the seconds of the
 * minute in a libwings font; a click with the left button counts, the
 * middle one opens a window of the dockapp's own (DockWindow), Escape or Q
 * quits. Everything a dockapp needs is in WDockApp.h: the host opens the
 * screen and the tile, repaints, runs the timer and passes the pointer on.
 *
 * Build one of your own against an installed libwings:
 *
 *   cc -std=c99 -o mydockapp mydockapp.c $(pkg-config --cflags --libs libwings)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WDockApp.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

static int clicks;
static DockWindow *about;

/* the picture: the canvas has the size of the tile */
static void draw(DockApp *app, Canvas *cv, void *data)
{
	double w = canvas_width(cv), h = canvas_height(cv), r = (w < h ? w : h) / 2 - 4;
	time_t now = time(NULL);
	double sweep = (double)(localtime(&now)->tm_sec + 1) / 60.0;

	(void)app;
	(void)data;
	canvas_clear(cv, 0xff202830u);
	canvas_ellipse_ring(cv, w / 2, h / 2, r, r, 3, 3, 0xff3a4a5au);
	/* a bar along the bottom fills with the minute */
	canvas_fill_rect(cv, 4, h - 6, (w - 8) * sweep, 3, 0xff6fb3ffu);
	canvas_bezel(cv, 0, 0, w, h, 1, 0);
}

/* over the picture: text in libwings fonts, in window coordinates */
static void overlay(DockApp *app, WMPainter *p, unsigned width, unsigned height, void *data)
{
	WMScreen *scr = dockapp_screen(app);
	WMFont *big = WMBoldSystemFontOfSize(scr, 18), *small = WMSystemFontOfSize(scr, 9);
	WMColor *fill = WMWhiteColor(scr), *outline = WMBlackColor(scr);
	time_t now = time(NULL);
	char text[32];

	(void)data;
	snprintf(text, sizeof(text), "%02d", localtime(&now)->tm_sec);
	dockapp_outlined_string(p, big, fill, outline, ((int)width - WMWidthOfString(big, text, -1)) / 2,
				((int)height - (int)WMFontHeight(big)) / 2, text);
	snprintf(text, sizeof(text), "%d click%s", clicks, clicks == 1 ? "" : "s");
	dockapp_outlined_string(p, small, fill, outline, ((int)width - WMWidthOfString(small, text, -1)) / 2, 4, text);
	WMReleaseFont(big);
	WMReleaseFont(small);
	WMReleaseColor(fill);
	WMReleaseColor(outline);
}

/* the window of the dockapp's own: every pixel painted */
static void draw_about(DockWindow *w, Canvas *cv, void *data)
{
	(void)w;
	(void)data;
	canvas_clear(cv, 0xffe8e8e8u);
	canvas_fill_rect(cv, 20, 20, canvas_width(cv) - 40, canvas_height(cv) - 40, 0xff6fb3ffu);
}

static void button(DockApp *app, unsigned b, double x, double y, void *data)
{
	(void)x;
	(void)y;
	(void)data;
	if (b == 1) {
		clicks++;
		dockapp_redraw(app);
	} else if (b == 2) {
		if (about == NULL) {
			DockWindowSpec spec;

			memset(&spec, 0, sizeof(spec));
			spec.name = "DockAppExample";
			spec.title = "Dockapp example";
			spec.width = 240;
			spec.height = 160;
			spec.resizable = 1;
			spec.draw = draw_about;
			about = dockwindow_create(app, &spec);
		}
		if (about)
			dockwindow_show(about);
	}
}

static void tick(DockApp *app, void *data)
{
	(void)data;
	dockapp_redraw(app);
}

int main(int argc, char **argv)
{
	DockAppSpec spec;
	int i;

	memset(&spec, 0, sizeof(spec));
	spec.name = "DockAppExample";	/* the app_id: the Dock keeps the tile by it */
	spec.title = "Dockapp example";
	spec.draw = draw;
	spec.overlay = overlay;
	spec.button = button;
	spec.tick = tick;
	spec.interval_ms = 1000;
	spec.align_second = 1;
	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "--window") == 0)
			spec.window = 1;
	return dockapp_run(&argc, argv, &spec);
}
