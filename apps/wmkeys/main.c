/*
 * main.c -- wmkeys: the keys and passwords of the session
 *
 * Without arguments, the window (view.c; its places from gui.c, ssh.c,
 * pgp.c); with a command,
 * the command line (cli.c); run by OpenSSH as its askpass (tools.c),
 * the answer to its question.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

extern const WMCatalog WMKeysCatalogs[];

static struct rlimit coreLimit;	/* as it was given: what a command run gets back */

void core_limit_restore(void)
{
	setrlimit(RLIMIT_CORE, &coreLimit);
}

int main(int argc, char **argv)
{
	struct rlimit none;
	int status;

	/* OpenSSH's askpass, set by tools.c: its question has one argument */
	if (getenv("WMKEYS_ASKPASS_SOCKET") && getenv("SSH_ASKPASS"))
		return tool_askpass(argc, argv);
	WMInitializeApplication("wmkeys", &argc, argv);
	WMAddCatalogs(WMKeysCatalogs);
	/* passwords are shown here: no core with them, no other program reading them (the hard limit
	 * kept: a command run gets its own back) */
	getrlimit(RLIMIT_CORE, &coreLimit);
	none.rlim_cur = 0;
	none.rlim_max = coreLimit.rlim_max;
	setrlimit(RLIMIT_CORE, &none);
#ifdef __linux__
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
	signal(SIGPIPE, SIG_IGN);
	status = cli_main(argc, argv);
	if (status >= 0)
		return status;
	if (argc > 1) {
		fprintf(stderr, "wmkeys: %s: %s\n", argv[1], _("unknown command (wmkeys --help)"));
		return 2;
	}
	tool_set_self(argv[0]);
	app.scr = WMOpenScreen(NULL);
	if (app.scr == NULL) {
		fprintf(stderr, "wmkeys: %s\n", _("no display: the window needs a Wayland session (or a command: wmkeys --help)"));
		return 1;
	}
	{
		/* the theme's, else hicolor's (installed with wmkeys) */
		WMPixmap *icon = WMCreatePixmapFromIconName(app.scr, "wmkeys", 64);

		if (icon) {
			WMSetApplicationIconPixmap(app.scr, icon);
			WMReleasePixmap(icon);
		}
	}
	/* the window first: the places come into it as each is read */
	view_open();
	passwords_start();
	ssh_start();
	keyservers_start();
	pgp_start();
	WMScreenMainLoop(app.scr);
	return 0;
}
