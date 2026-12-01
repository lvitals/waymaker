/*
 * wmfile.c -- pops up a Window Maker style file panel and prints the file
 *
 * Port of WINGs/Tests/wmfile.c (Len Trigg, Franck Wolff).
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
		"\n"
		"options:\n"
		"  -s\t\tSave panel (default open panel)\n"
		"  -i <str>\tInitial directory (default /)\n"
		"  -t <str>\tQuery window title (default none)\n"
		"\n"
		"information:\n"
		"\t%s pops up a WindowMaker style file selection panel.\n", ProgName, ProgName);
	exit(0);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	RImage *logo;
	WMFilePanel *panel;
	char *title = NULL;
	char *initial = "/";
	int ch, save = 0;

	WMInitializeApplication("WMFile", &argc, argv);
	ProgName = argv[0];
	while ((ch = getopt(argc, argv, "si:ht:")) != -1)
		switch (ch) {
		case 's':
			save = 1;
			break;
		case 'i':
			initial = optarg;
			break;
		case 't':
			title = optarg;
			break;
		default:
			usage();
		}
	if (optind < argc)
		usage();
	scr = WMOpenScreen(NULL);
	if (scr == NULL)
		exit(1);
	logo = createLogoImage(48);
	WMSetApplicationIconImage(scr, logo);
	RReleaseImage(logo);
	panel = save ? WMGetSavePanel(scr) : WMGetOpenPanel(scr);
	if (title)
		WMSetWindowTitle(WMGetFilePanelWindow(panel), title);
	if (WMRunModalFilePanelForDirectory(panel, NULL, initial, NULL, NULL)) {
		char *name = WMGetFilePanelFileName(panel);

		printf("%s\n", name);
		wfree(name);
	} else {
		printf("\n");
	}
	return 0;
}
