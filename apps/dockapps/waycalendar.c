/*
 * waycalendar.c -- the day, its weekday, the month and the year in the
 * Dock; a click opens the whole month, to go through months and years
 *
 * In wayclock's display (calface.c). The names follow the language of
 * the session (Language in WMGLOBAL, else the locale's LC_TIME): DOM SEG
 * TER in Portuguese, SUN MON TUE in English; those the segment font cannot
 * draw (Japanese) stay English.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "calface.h"
#include <WINGs/WDockApp.h>

#include <locale.h>
#include <WINGs/WUtil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static CalNames names;
static CalDate today, shown;
static int first_weekday;	/* 0 Sunday, 1 Monday */
static DockWindow *month_window;

static CalDate now(void)
{
	time_t t = time(NULL);
	struct tm tm;
	CalDate d;

	localtime_r(&t, &tm);
	d.year = tm.tm_year + 1900;
	d.month = tm.tm_mon + 1;
	d.day = tm.tm_mday;
	return d;
}

static void draw_tile(DockApp *app, Canvas *cv, void *data)
{
	(void)app;
	(void)data;
	calface_tile_draw(cv, today, &names);
}

static void draw_month(DockWindow *w, Canvas *cv, void *data)
{
	(void)w;
	(void)data;
	calface_month_draw(cv, shown, today, first_weekday, &names);
}

static void go(DockWindow *w, CalHit hit)
{
	switch (hit) {
	case CAL_HIT_PREV_YEAR: shown = cal_add_months(shown, -12); break;
	case CAL_HIT_PREV_MONTH: shown = cal_add_months(shown, -1); break;
	case CAL_HIT_TODAY: shown = today; break;
	case CAL_HIT_NEXT_MONTH: shown = cal_add_months(shown, 1); break;
	case CAL_HIT_NEXT_YEAR: shown = cal_add_months(shown, 12); break;
	default: return;
	}
	dockwindow_redraw(w);
}

/* the button of the navigation held down, CAL_HIT_NONE: none */
static CalHit held;

static int month_button(DockWindow *w, unsigned button, int x, int y, void *data)
{
	(void)data;
	unsigned width, height;

	dockwindow_size(w, &width, &height);
	if (button == 1) {
		/* pushed in while held: what it does when let go on it (month_drag) */
		held = calface_month_hit_zoomed((int)width, (int)height, dockwindow_zoom(w), x, y);
		calface_month_press(held);
		if (held != CAL_HIT_NONE)
			dockwindow_redraw(w);
	}
	else if (button == 4)	/* the wheel: up, an earlier month */
		go(w, CAL_HIT_PREV_MONTH);
	else if (button == 5)
		go(w, CAL_HIT_NEXT_MONTH);
	return 1;
}

/* held: pushed in while the pointer is on it, out when it leaves; let go on it, it acts */
static void month_drag(DockWindow *w, int x, int y, int released, void *data)
{
	unsigned width, height;
	CalHit over;

	(void)data;
	if (held == CAL_HIT_NONE)
		return;
	dockwindow_size(w, &width, &height);
	over = calface_month_hit_zoomed((int)width, (int)height, dockwindow_zoom(w), x, y);
	if (released) {
		CalHit hit = held;

		held = CAL_HIT_NONE;
		calface_month_press(CAL_HIT_NONE);
		if (over == hit)
			go(w, hit);
		dockwindow_redraw(w);
		return;
	}
	calface_month_press(over == held ? held : CAL_HIT_NONE);
	dockwindow_redraw(w);
}

static int month_key(DockWindow *w, unsigned keysym, void *data)
{
	(void)data;
	switch (keysym) {
	case WK_Left: go(w, CAL_HIT_PREV_MONTH); return 1;
	case WK_Right: go(w, CAL_HIT_NEXT_MONTH); return 1;
	case WK_Up: case WK_Page_Up: go(w, CAL_HIT_PREV_YEAR); return 1;
	case WK_Down: case WK_Page_Down: go(w, CAL_HIT_NEXT_YEAR); return 1;
	case WK_Home: case 't': case 'T': go(w, CAL_HIT_TODAY); return 1;
	default: return 0;	/* Escape: the window goes */
	}
}

static double month_max_zoom(DockWindow *w, unsigned width, unsigned height, void *data)
{
	(void)w;
	(void)data;
	return calface_month_max_zoom(width, height);
}

static const DockWindowSpec month_spec = {
	"WayCalendar", N_("Calendar"), CALFACE_MONTH_WIDTH, CALFACE_MONTH_HEIGHT, 1, 0,
	draw_month, month_button, month_key, NULL, month_drag, NULL, month_max_zoom, NULL,
};

static void tile_button(DockApp *app, unsigned button, double x, double y, void *data)
{
	(void)x;
	(void)y;
	(void)data;
	if (button != 1)
		return;
	if (month_window == NULL) {
		DockWindowSpec spec = month_spec;

		spec.title = month_spec.title;
		month_window = dockwindow_create(app, &spec);
	}
	if (month_window == NULL)
		return;
	if (dockwindow_visible(month_window)) {
		dockwindow_hide(month_window);
	} else {
		shown = today;	/* opens on this month */
		dockwindow_show(month_window);
	}
}

/* past midnight: another day */
static void tick(DockApp *app, void *data)
{
	CalDate d = now();

	(void)app;
	(void)data;
	if (d.day != today.day || d.month != today.month || d.year != today.year) {
		today = d;
		if (month_window && dockwindow_visible(month_window))
			dockwindow_redraw(month_window);
	}
}

extern const WMCatalog AppsCatalogs[];

/* the language chosen (WMGetLanguage), its locale when the system has it, else the locale's */
static void use_language(void)
{
	const char *lang = WMGetLanguage();
	char name[48];

	snprintf(name, sizeof(name), "%s.UTF-8", *lang ? lang : "C");
	if (!*lang || setlocale(LC_TIME, name) == NULL)
		setlocale(LC_TIME, *lang ? "" : "C");
	calnames_locale(&names);
}

/* another language saved in WPrefs: the names of the months and days in it (the tile and
 * the month are drawn again by libwings) */
static void language_changed(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	use_language();
	if (month_window)
		dockwindow_redraw(month_window);
}

int main(int argc, char **argv)
{
	DockAppSpec spec;
	int i;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--monday") == 0) {
			first_weekday = 1;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(_("Usage: %s [--monday]\n"
			       "The day, its weekday, the month and the year in the Dock; a click\n"
			       "opens the month: << < > >> or the arrow keys and Page Up / Page Down\n"
			       "go through months and years, the month's name or Home back to today.\n"
			       "  --monday  weeks start on Monday (on Sunday otherwise)\n"), argv[0]);
			return EXIT_SUCCESS;
		} else {
			fprintf(stderr, _("waycalendar: unknown argument '%s'\n"), argv[i]);
			return EXIT_FAILURE;
		}
	}
	use_language();
	WMAddNotificationObserver(language_changed, &names, WMLanguageDidChangeNotification, NULL);
	today = shown = now();
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayCalendar";
	spec.title = N_("Calendar");
	spec.draw = draw_tile;
	spec.button = tile_button;
	spec.tick = tick;
	spec.align_second = 1;
	return dockapp_run(&argc, argv, &spec);
}
