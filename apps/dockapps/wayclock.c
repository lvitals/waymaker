/*
 * wayclock.c -- a clock dockapp: a dial and a seven segment HH:MM
 *
 * On libwings and the Canvas.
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
#include <WINGs/WDockApp.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <locale.h>
#include <sys/time.h>
#include <time.h>

#include <WINGs/WUtil.h>

/*
 * In $XDG_CONFIG_HOME/waymaker/WayClock: ShowSeconds, HH:MM:SS instead of
 * HH:MM below the dial (--seconds and --no-seconds set it), and View, what
 * the clicks left shown. With both shown, a click on the dial shows the dial
 * alone, and goes back to both. A click on the digits adds the seconds, then
 * shows the digits alone, then the digits alone with the seconds, then both
 * again without the seconds.
 */
typedef enum { VIEW_BOTH, VIEW_DIAL, VIEW_DIGITS, VIEW_DIGITS_SECONDS, VIEW_MINIMAL, VIEW_DATE, VIEW_COUNT } View;

/* the faces WPrefs offers too (WDockApps.h): the clean dial and the date only there; a click on them adds
 * or takes away the seconds */
static const char *const view_names[VIEW_COUNT] = { "Both", "Dial", "Digits", "DigitsSeconds", "Minimal", "Date" };

static WMUserDefaults *prefs;
static int seconds;
static View view;

/* the names of the days (the date face) in the language chosen (WMGetLanguage), its locale when the
 * system has it, else the locale's; followed when another is chosen */
static void follow_language(void)
{
	static char used[48] = "-";
	const char *lang = WMGetLanguage();
	char name[64];

	if (strcmp(lang, used) == 0)
		return;
	snprintf(used, sizeof(used), "%s", lang);
	snprintf(name, sizeof(name), "%s.UTF-8", *lang ? lang : "C");
	if (!*lang || setlocale(LC_TIME, name) == NULL)
		setlocale(LC_TIME, *lang ? "" : "C");
}

static void draw(DockApp *app, Canvas *cv, void *data)
{
	static const ClockView face[VIEW_COUNT] = {
		CLOCK_VIEW_BOTH, CLOCK_VIEW_DIAL, CLOCK_VIEW_DIGITS, CLOCK_VIEW_DIGITS, CLOCK_VIEW_MINIMAL, CLOCK_VIEW_DATE
	};
	struct timeval tv;
	struct tm tm;

	(void)data;
	if (gettimeofday(&tv, NULL) != 0)
		memset(&tv, 0, sizeof(tv));
	localtime_r(&tv.tv_sec, &tm);
	follow_language();
	clockface_draw_full(cv, dockapp_screen(app), &tm,
			    view == VIEW_BOTH || view >= VIEW_MINIMAL ? seconds : view == VIEW_DIGITS_SECONDS, face[view]);
}

static void keep(void)
{
	if (prefs == NULL)
		return;
	WMSetUDBoolForKey(prefs, seconds ? True : False, "ShowSeconds");
	WMSetUDStringForKey(prefs, view_names[view], "View");
	WMSaveUserDefaults(prefs);
}

static void button(DockApp *app, unsigned b, double x, double y, void *data)
{
	(void)x;
	(void)data;
	if (b != 1)
		return;
	switch (view) {
	case VIEW_BOTH:
		if (y < CLOCK_DIAL_SPLIT)
			view = VIEW_DIAL;
		else if (!seconds)
			seconds = 1;
		else
			view = VIEW_DIGITS;
		break;
	case VIEW_DIGITS:
		view = VIEW_DIGITS_SECONDS;
		break;
	case VIEW_DIGITS_SECONDS:
		seconds = 0;
		view = VIEW_BOTH;
		break;
	case VIEW_MINIMAL:
	case VIEW_DATE:
		seconds = !seconds;
		break;
	default:
		view = VIEW_BOTH;
		break;
	}
	keep();
	dockapp_redraw(app);
}

/* what WayClock keeps: ShowSeconds, View */
static void read_prefs(void)
{
	char *name;
	int i;

	if (prefs == NULL)
		return;
	if (WMGetUDObjectForKey(prefs, "ShowSeconds"))
		seconds = WMGetUDBoolForKey(prefs, "ShowSeconds") != 0;
	name = WMGetUDStringForKey(prefs, "View");
	for (i = 0; name && i < VIEW_COUNT; i++)
		if (strcmp(name, view_names[i]) == 0)
			view = (View)i;
}

/* another face chosen in WPrefs or the Dock's menu (the host has read the file again) */
static void settings_changed(DockApp *app, void *data)
{
	(void)app;
	(void)data;
	read_prefs();
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	DockAppSpec spec;
	int i, j, set = -1;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(_("Usage: %s [--seconds | --no-seconds]\n"
			       "A clock dockapp: a dial and the time as HH:MM, or HH:MM:SS.\n"
			       "  --seconds     show the seconds too (kept: ShowSeconds in WayClock)\n"
			       "  --no-seconds  hours and minutes only\n"
			       "A click on the dial shows it alone, and a click shows both again.\n"
			       "Clicks on the digits: the seconds, the digits alone, the digits alone\n"
			       "with the seconds, then both again without the seconds.\n"),
			       argv[0]);
			return EXIT_SUCCESS;
		}
		if (strcmp(argv[i], "--seconds") == 0 || strcmp(argv[i], "--no-seconds") == 0) {
			set = argv[i][2] == 's';
			/* consumed: the host does not see it */
			for (j = i; j + 1 <= argc; j++)
				argv[j] = argv[j + 1];
			argc--;
			i--;
		}
	}
	prefs = dockapp_defaults("WayClock");	/* the host's: it follows the file */
	read_prefs();
	if (set >= 0) {
		seconds = set;
		keep();
	}
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayClock";
	spec.title = N_("Clock");
	spec.draw = draw;
	spec.button = button;
	spec.settings_changed = settings_changed;
	spec.align_second = 1;
	return dockapp_run(&argc, argv, &spec);
}
