/*
 * test_docklook.c -- the look of the dockapps (WDockLook.h): the palettes,
 * a look kept in a domain and read back, the styles of the digits drawn
 * and measured alike, and a domain followed as it changes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WDockLook.h>
#include <WINGs/WDockApp.h>

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char top[64] = "/tmp/test_docklookXXXXXX", dir[128];	/* $XDG_CONFIG_HOME, its waymaker */

static void testPalettes(void)
{
	WMDockPalette c;
	int i;

	CHECK(WMDockPaletteCount() > 4);
	CHECK_STR(WMDockPaletteName(0), "Cyan");
	for (i = 0; i < WMDockPaletteCount(); i++)
		CHECK_INT(WMDockPaletteByName(WMDockPaletteName(i)), i);
	CHECK_INT(WMDockPaletteByName("Custom"), WMDockPaletteCustom);
	/* the default is the display the dockapps had: its traces as they were */
	WMGetDockPalette(NULL, 0, &c);
	CHECK_INT(c.lit, 0xff55ffffu);
	CHECK_INT(c.unlit, 0xff0a2525u);
	CHECK_INT(c.back, 0xff111111u);
	/* three colors make the rest: the trace near the background, the labels between */
	WMMakeDockPalette(0xffffff, 0x000000, 0xff0000, &c);
	CHECK_INT(c.lit, 0xffffffffu);
	CHECK(c.unlit > 0xff000000u && c.unlit < c.dim && c.dim < c.lit);
	CHECK_INT(dockapp_look()->palette, 0);	/* before a dockapp runs: the default */
}

static void testKeptAndRead(void)
{
	char path[256];
	WMUserDefaults *db;
	WMDockLook look, back;

	snprintf(path, sizeof(path), "%s/WayTest", dir);
	db = WMGetDefaultsFromPath(path);
	CHECK(db != NULL);
	WMReadDockLook(NULL, db, &look);	/* nothing kept: the default */
	CHECK_INT(look.palette, 0);
	CHECK_INT(look.digits, WMDockDigitsSegments);
	look.palette = WMDockPaletteByName("LCD");
	look.digits = WMDockDigitsDots;
	WMGetDockPalette(NULL, look.palette, &look.colors);
	WMWriteDockLook(db, &look);
	CHECK_STR(WMGetUDStringForKey(db, "Palette"), "LCD");
	CHECK(WMGetUDObjectForKey(db, "LitColor") == NULL);	/* a palette made here keeps no colors */
	WMReadDockLook(NULL, db, &back);
	CHECK_INT(back.palette, look.palette);
	CHECK_INT(back.digits, WMDockDigitsDots);
	CHECK_INT(back.colors.lit, look.colors.lit);

	/* the user's own: the three colors kept, the rest mixed again */
	look.palette = WMDockPaletteCustom;
	WMMakeDockPalette(0x123456, 0xfedcba, 0x00ff00, &look.colors);
	WMWriteDockLook(db, &look);
	CHECK_STR(WMGetUDStringForKey(db, "LitColor"), "#123456");
	WMReadDockLook(NULL, db, &back);
	CHECK_INT(back.palette, WMDockPaletteCustom);
	CHECK_INT(back.colors.back, 0xfffedcbau);
	CHECK_INT(back.colors.unlit, look.colors.unlit);
}

/* the box of what was drawn: not 0 */
static int inked(const Canvas *cv, int *left, int *right, int *top, int *bottom)
{
	int x, y, n = 0;

	*left = *top = 1 << 20;
	*right = *bottom = -1;
	for (y = 0; y < (int)cv->height; y++)
		for (x = 0; x < (int)cv->width; x++)
			if (cv->pixels[y * cv->width + x] >> 24) {
				n++;
				if (x < *left)
					*left = x;
				if (x > *right)
					*right = x;
				if (y < *top)
					*top = y;
				if (y > *bottom)
					*bottom = y;
			}
	return n;
}

static void testDigits(void)
{
	int d;

	for (d = 0; d < WMDockDigitsCount; d++) {
		Canvas *cv = canvas_create(200, 60);
		int l, r, t, b;
		double w = WMDockLookString(NULL, NULL, (WMDockDigits)d, 0, 0, 30, 0, 0, "12:45", False);
		double fit = WMDockLookFitHeight(NULL, (WMDockDigits)d, "12:45", 100, 50);

		CHECK(w > 30 && w < 200);
		CHECK(fit > 5 && fit <= 50);
		CHECK(WMDockLookString(NULL, NULL, (WMDockDigits)d, 0, 0, fit, 0, 0, "12:45", False) <= 100.5);
		/* digits as wide as each other: a time that changes does not move */
		CHECK(WMDockLookString(NULL, NULL, (WMDockDigits)d, 0, 0, 30, 0, 0, "11:11", False) ==
		      WMDockLookString(NULL, NULL, (WMDockDigits)d, 0, 0, 30, 0, 0, "88:88", False));
		/* drawn where measured: a digit high on the baseline, as wide as told */
		WMDockLookString(cv, NULL, (WMDockDigits)d, 10, 45, 30, 0xffffffffu, 0, "88:88", True);
		CHECK(inked(cv, &l, &r, &t, &b) > 100);
		CHECK(l >= 9 && t >= 14 && b <= 45);
		CHECK(r <= 10 + WMDockLookString(NULL, NULL, (WMDockDigits)d, 0, 0, 30, 0, 0, "88:88", False) + 1);
		canvas_destroy(cv);
	}
}

static void testSample(void)
{
	Canvas *cv = canvas_create(84, 50);
	WMDockLook look;

	WMDefaultDockLook(&look);
	WMDrawDockLookSample(cv, NULL, &look, "12:45");
	CHECK_INT(canvas_get(cv, 3, 3), 0xff111111u);	/* the display's background */
	{
		int x, y, lit = 0;

		for (y = 0; y < 50; y++)
			for (x = 0; x < 84; x++)
				lit += canvas_get(cv, x, y) == 0xff55ffffu;
		CHECK(lit > 50);
	}
	canvas_destroy(cv);
}

static int changes;

static void changed(void *data)
{
	(void)data;
	changes++;
}

/* WPrefs saves the domain: the dockapp is told, by the system, not by looking again */
static void testFollowed(void)
{
	char path[256];
	WMDomainWatch *w = WMWatchDefaultsDomain("WayFollowed", changed, NULL);
	WMUserDefaults *db;
	int i;

	CHECK(w != NULL);
	snprintf(path, sizeof(path), "%s/WayFollowed", dir);
	db = WMGetDefaultsFromPath(path);
	WMSetUDStringForKey(db, "Red", "Palette");
	WMSaveUserDefaults(db);
	for (i = 0; i < 50 && changes == 0; i++)
		WHandleEvents(20);	/* the inotify descriptor read between the events */
	CHECK(changes > 0);
	WMUnwatchDefaultsDomain(w);
}

int main(void)
{
	char cmd[128];

	if (mkdtemp(top) == NULL)
		return 1;
	/* the domains in $XDG_CONFIG_HOME/waymaker */
	setenv("XDG_CONFIG_HOME", top, 1);
	snprintf(dir, sizeof(dir), "%s/waymaker", top);
	mkdir(dir, 0700);
	RUN(testPalettes);
	RUN(testKeptAndRead);
	RUN(testDigits);
	RUN(testSample);
	RUN(testFollowed);
	snprintf(cmd, sizeof(cmd), "rm -rf %s", top);
	if (system(cmd) != 0)
		return 1;
	return testsDone();
}
