/*
 * waybattery.c -- battery and power adapter state
 *
 * On libwings: the charge, whether it
 * charges, the time left and whether the computer is on mains power, in
 * wayclock's seven segment display (batteryface.c).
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
#include "batteryface.h"
#include <WINGs/WDockApp.h>
#include <WINGs/WPowerSupply.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <WINGs/WUtil.h>

static PowerSupply *ps;

/*
 * ShowTime in $XDG_CONFIG_HOME/waymaker/WayBattery: the time left in the
 * large display (negative until empty, positive until full), the charge
 * above it. A click switches it, and it is kept.
 */
static WMUserDefaults *prefs;
static int show_time;

static void draw(DockApp *app, Canvas *cv, void *data)
{
	(void)app;
	(void)data;
	batteryface_draw_mode(cv, ps, show_time);
}

static void tick(DockApp *app, void *data)
{
	(void)app;
	(void)data;
	power_supply_read(ps);
}

static void button(DockApp *app, unsigned b, double x, double y, void *data)
{
	(void)x;
	(void)y;
	(void)data;
	if (b != 1)
		return;
	show_time = !show_time;
	if (prefs) {
		WMSetUDBoolForKey(prefs, show_time ? True : False, "ShowTime");
		WMSaveUserDefaults(prefs);
	}
	dockapp_redraw(app);
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	DockAppSpec spec;
	char *path;
	int i;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(_("Usage: %s\n"
			       "Shows the charge of the battery, whether it charges, the time\n"
			       "left until it is full or empty, and whether mains power is on (AC).\n"
			       "A click shows the time left in the large display instead, negative\n"
			       "until the battery is empty (kept: ShowTime in WayBattery).\n"),
			       argv[0]);
			return EXIT_SUCCESS;
		}
	ps = power_supply_create(POWER_SUPPLY_DIR);
	if (ps == NULL) {
		perror("waybattery: " POWER_SUPPLY_DIR);
		return EXIT_FAILURE;
	}
	power_supply_read(ps);
	path = wdefaultspathfordomain("WayBattery");
	prefs = path ? WMGetDefaultsFromPath(path) : NULL;
	wfree(path);
	if (prefs && WMGetUDObjectForKey(prefs, "ShowTime"))
		show_time = WMGetUDBoolForKey(prefs, "ShowTime") != 0;
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayBattery";
	spec.title = N_("Battery");
	spec.draw = draw;
	spec.button = button;
	spec.tick = tick;
	spec.interval_ms = 1000;
	return dockapp_run(&argc, argv, &spec);
}
