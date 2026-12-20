/*
 * wmalert.c -- pops up a Window Maker style alert panel and prints the answer
 *
 * The companion of wmquery: the alert panel with up to three buttons, its
 * title and message from the command line. The label of the button pushed
 * goes to the standard output and the exit status tells which one it was
 * (0 the default button, 1 the alternate, 2 the other); Return pushes the
 * default button, Escape the alternate.
 *
 *   wmalert [-t title] [-m message] [-d default] [-a alternate] [-o other]
 *   wmalert -snapshot FILE [options]   the panel, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "logo.h"

static char *ProgName;

static void usage(void)
{
	fprintf(stderr,
		"usage:\n"
		"\t%s [-options]\n"
		"\t%s -snapshot FILE [-options]\n"
		"\n"
		"options:\n"
		"  -t <str>\tTitle (default \"Quit\")\n"
		"  -m <str>\tMessage (default \"Close all windows and leave the session?\")\n"
		"  -d <str>\tDefault button (default \"Quit\")\n"
		"  -a <str>\tAlternate button (default \"Cancel\", \"\" for none)\n"
		"  -o <str>\tOther button (default none)\n"
		"\n"
		"information:\n"
		"\t%s pops up a WindowMaker style alert panel, prints the label of the\n"
		"\tbutton pushed and exits with 0 (default), 1 (alternate) or 2 (other).\n",
		ProgName, ProgName, ProgName);
	exit(3);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	RImage *logo;
	const char *title = "Quit", *msg = "Close all windows and leave the session?";
	const char *def = "Quit", *alt = "Cancel", *oth = NULL;
	int ch, result;

	WMInitializeApplication("WMAlert", &argc, argv);
	ProgName = argv[0];
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 3;
	while ((ch = getopt(argc, argv, "t:m:d:a:o:h")) != -1)
		switch (ch) {
		case 't':
			title = optarg;
			break;
		case 'm':
			msg = optarg;
			break;
		case 'd':
			def = optarg;
			break;
		case 'a':
			alt = *optarg ? optarg : NULL;
			break;
		case 'o':
			oth = *optarg ? optarg : NULL;
			break;
		default:
			usage();
		}
	if (optind < argc)
		usage();

	logo = createLogoImage(48);
	WMSetApplicationIconImage(scr, logo);
	RReleaseImage(logo);

	if (WMGetScreenSnapshotFile(scr))
		return WMRunWindow(WMCreateAlertPanel(scr, NULL, title, msg, def, alt, oth)->win);
	result = WMRunAlertPanel(scr, NULL, title, msg, def, alt, oth);
	switch (result) {
	case WAPRDefault:
		printf("%s\n", def);
		return 0;
	case WAPRAlternate:
		printf("%s\n", alt ? alt : "");
		return 1;
	case WAPROther:
		printf("%s\n", oth ? oth : "");
		return 2;
	default:
		return 3;
	}
}
