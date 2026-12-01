/*
 * wmquery.c -- pops up a Window Maker style input panel and prints the answer
 *
 * Port of WINGs/Tests/wmquery.c (Len Trigg).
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
		"  -i <str>\tInitial entry contents (default none)\n"
		"  -p <str>\tPrompt message (default none)\n"
		"  -t <str>\tQuery window title (default none)\n"
		"\n"
		"information:\n"
		"\t%s pops up a WindowMaker style input panel.\n", ProgName, ProgName);
	exit(0);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	RImage *logo;
	char *title = NULL, *prompt = NULL, *initial = NULL, *result;
	int ch;

	WMInitializeApplication("WMQuery", &argc, argv);
	ProgName = argv[0];
	while ((ch = getopt(argc, argv, "i:hp:t:")) != -1)
		switch (ch) {
		case 'i':
			initial = optarg;
			break;
		case 'p':
			prompt = optarg;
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
	result = WMRunInputPanel(scr, NULL, title, prompt, initial, "OK", "Cancel");
	printf("%s\n", result ? result : "");
	wfree(result);
	return 0;
}
