/*
 * colorpick.c -- the color panel on its own; prints the colors picked
 *
 * Port of WINGs/Examples/colorpick.c.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdio.h>
#include <stdlib.h>

static WMScreen *scr;

/* the panel only hides when closed; this program has nothing else to show */
static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(0);
}

static void showSelectedColor(void *self, void *cdata)
{
	WMColorPanel *panel = self;
	char *desc = WMGetColorRGBDescription(WMGetColorPanelColor(panel));

	(void)cdata;
	printf("Selected Color: %s\n", desc);
	fflush(stdout);
	wfree(desc);
}


int main(int argc, char **argv)
{
	WMColorPanel *panel;

	WMInitializeApplication("wmcolorpick", &argc, argv);
	scr = WMOpenScreen(NULL);
	if (scr == NULL)
		exit(1);
	panel = WMGetColorPanel(scr);
	WMSetColorPanelAction(panel, showSelectedColor, NULL);
	WMSetWindowCloseAction(WMGetColorPanelWindow(panel), quit, NULL);
	WMShowColorPanel(panel);
	WMScreenMainLoop(scr);
	return 0;
}
