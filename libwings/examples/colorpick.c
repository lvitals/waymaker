/*
 * colorpick.c -- the color panel on its own; prints the colors picked
 *
 * Port of WINGs/Examples/colorpick.c.
 *
 *   colorpick                  on Wayland
 *   colorpick -snapshot FILE   the panel, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdio.h>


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
	WMScreen *scr;
	WMColorPanel *panel;

	WMInitializeApplication("wmcolorpick", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	panel = WMGetColorPanel(scr);
	WMSetColorPanelAction(panel, showSelectedColor, NULL);
	/* the panel only hides when closed; this program has nothing else to show */
	WMSetWindowCloseAction(WMGetColorPanelWindow(panel), WMQuitAction, NULL);
	WMShowColorPanel(panel);
	return WMRunWindow(WMGetColorPanelWindow(panel));
}
