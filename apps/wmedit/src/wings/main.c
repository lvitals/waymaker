/*
 * main.c -- wmedit, the graphical mode of Waymaker's text editor: the
 * arguments (the text layer's), the display, the window (app.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <stdio.h>
#include <stdlib.h>

const char plat_name[] = "wmedit";
extern const WMCatalog WMEditCatalogs[];	/* catalog.c, made from po/ */

static void quit(void)
{
	WMReleaseApplication();
	exit(0);
}

int main(int argc, char **argv)
{
	WMScreen *screen;
	int r;

	if ((r = text_start(argc, argv)) >= 0)
		return r;
	WMInitializeApplication("WMEdit", &argc, argv);
	WMSetApplicationID("wmedit");
	WMAddCatalogs(WMEditCatalogs);	/* the texts in the language of the session */
	screen = WMOpenScreen(NULL);
	if (screen == NULL) {
		fprintf(stderr, "%s: no display\n", plat_name);
		return 1;
	}
	app_create(screen, quit);
	WMScreenMainLoop(screen);
	return 0;
}
