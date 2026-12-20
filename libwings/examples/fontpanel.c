/*
 * fontpanel.c -- the font panel on its own; prints the fonts set
 *
 * The companion of colorpick: the font panel of libwings, with the system
 * font or the one given, lists the families of the built-in and installed
 * fonts, their typefaces and sizes. "Set" prints the name of the font
 * chosen (fontconfig syntax, as libwings takes it), "Revert" goes back to
 * the font given; closing the panel quits.
 *
 *   fontpanel [-f FONT]                   on Wayland
 *   fontpanel -snapshot FILE [-f FONT]    the panel, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdio.h>
#include <string.h>

static void fontSet(void *self, void *data)
{
	char *name = WMGetFontPanelFontName(self);

	(void)data;
	printf("%s\n", name ? name : "");
	fflush(stdout);
	wfree(name);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMFontPanel *panel;
	const char *font = NULL;

	WMInitializeApplication("FontPanel", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	if (argc == 3 && strcmp(argv[1], "-f") == 0) {
		font = argv[2];
	} else if (argc != 1) {
		fprintf(stderr, "usage: %s [-snapshot FILE] [-f FONT]\n", argv[0]);
		return 1;
	}
	panel = WMGetFontPanel(scr);
	if (font)
		WMSetFontPanelFont(panel, font);
	WMSetFontPanelAction(panel, fontSet, NULL);
	/* the panel only hides when closed; this program has nothing else to show */
	WMSetWindowCloseAction(WMGetFontPanelWindow(panel), WMQuitAction, NULL);
	WMShowFontPanel(panel);
	return WMRunWindow(WMGetFontPanelWindow(panel));
}
