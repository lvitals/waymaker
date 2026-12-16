/*
 * main.c -- wmedit, the graphical mode of Waymaker's text editor: the
 * arguments (the text layer's), the display, the window (app.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char plat_name[] = "wmedit";
const char *const plat_options[] = {
	"-f, --foreground", N_("Stay attached to the terminal until the window closes"),
	NULL
};
extern const WMCatalog WMEditCatalogs[];	/* catalog.c, made from po/ */

static void quit(void)
{
	WMReleaseApplication();
	exit(0);
}

/* -f, --foreground taken out of the arguments (before "--"): 1 if given */
static int takeForeground(int *argc, char **argv)
{
	int i, j, found = 0;

	for (i = j = 1; i < *argc; i++) {
		if (strcmp(argv[i], "--") == 0) {
			while (i < *argc)
				argv[j++] = argv[i++];
			break;
		}
		if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--foreground") == 0)
			found = 1;
		else
			argv[j++] = argv[i];
	}
	*argc = j;
	argv[j] = NULL;
	return found;
}

/*
 * Started from a terminal: the window goes on in a session of its own and
 * the shell has its prompt back at once.  The terminal's input is let go;
 * its output is kept, for what is said before the window (no display), and
 * a terminal closed later only makes those writes fail.  Done before any
 * thread or the display's connection, so the child has the whole program.
 */
static void detach(void)
{
	pid_t pid;
	int fd;

	if (!isatty(STDIN_FILENO) && !isatty(STDOUT_FILENO) && !isatty(STDERR_FILENO))
		return;
	pid = fork();
	if (pid < 0)
		return;		/* stays in the foreground */
	if (pid > 0)
		_exit(0);
	setsid();
	fd = open("/dev/null", O_RDWR);
	if (fd >= 0) {
		if (isatty(STDIN_FILENO))
			dup2(fd, STDIN_FILENO);
		if (fd > STDERR_FILENO)
			close(fd);
	}
}

int main(int argc, char **argv)
{
	WMScreen *screen;
	int r, foreground;

	foreground = takeForeground(&argc, argv);
	WMAddCatalogs(WMEditCatalogs);	/* the texts in the language of the session */
	text_tr = WMLocalizedString;	/* the text layer's too (--help, its errors) */
	if ((r = text_start(argc, argv)) >= 0)
		return r;
	if (!foreground)
		detach();
	WMInitializeApplication("WMEdit", &argc, argv);
	WMSetApplicationID("wmedit");
	screen = WMOpenScreen(NULL);
	if (screen == NULL) {
		fprintf(stderr, "%s: no display\n", plat_name);
		return 1;
	}
	app_create(screen, quit);
	WMScreenMainLoop(screen);
	return 0;
}
