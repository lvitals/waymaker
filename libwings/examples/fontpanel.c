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
#include <WINGs/WBackend.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the panel only hides when closed; this program has nothing else to show */
static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(0);
}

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
	const char *snap = NULL, *font = NULL;
	int i;

	WMInitializeApplication("FontPanel", &argc, argv);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-snapshot") == 0 && i + 1 < argc) {
			snap = argv[++i];
		} else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
			font = argv[++i];
		} else {
			fprintf(stderr, "usage: %s [-snapshot FILE] [-f FONT]\n", argv[0]);
			return 1;
		}
	}
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(640, 480)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;
	panel = WMGetFontPanel(scr);
	if (font)
		WMSetFontPanelFont(panel, font);
	WMSetFontPanelAction(panel, fontSet, NULL);
	WMSetWindowCloseAction(WMGetFontPanelWindow(panel), quit, NULL);
	WMShowFontPanel(panel);
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(WMGetFontPanelWindow(panel))));
		if (img == NULL || !RSaveImage(img, snap, "PNG")) {
			fprintf(stderr, "%s: could not write %s\n", argv[0], snap);
			return 1;
		}
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
