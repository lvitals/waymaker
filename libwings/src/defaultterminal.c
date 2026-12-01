/*
 * defaultterminal.c -- the terminal of the person's choice
 *
 * xdg-terminals.list, as the Default Terminal Execution proposal of
 * freedesktop.org defines it: the desktop file IDs of the terminals, the
 * preferred first, in $XDG_CONFIG_HOME, then $XDG_CONFIG_DIRS, the
 * desktop's own <desktop>-xdg-terminals.list before each. The Terminal user
 * default (a command line) comes before it; without either, wterm.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define OWN_TERMINAL "wterm"

/* the lists of a configuration folder, the desktop's own first: a new array of new strings */
static WMArray *listsOf(const char *dir)
{
	WMArray *files = WMCreateArrayWithDestructor(4, wfree);
	const char *desktops = getenv("XDG_CURRENT_DESKTOP");

	if (desktops && *desktops) {
		char *copy = wstrdup(desktops), *d, *p, *save = NULL;

		for (d = strtok_r(copy, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
			for (p = d; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			WMAddToArray(files, wstrprintf("%s/%s-xdg-terminals.list", dir, d));
		}
		wfree(copy);
	}
	WMAddToArray(files, wstrconcat(dir, "/xdg-terminals.list"));
	return files;
}

/* the ID a line gives (its action left out), in place; NULL: a comment, a directive, an exclusion */
static char *idOfLine(char *line)
{
	line[strcspn(line, "\r\n")] = 0;
	while (*line == ' ' || *line == '\t')
		line++;
	if (*line == '+')
		line++;
	if (*line == 0 || *line == '#' || *line == '/' || *line == '-')
		return NULL;
	line[strcspn(line, ": \t")] = 0;
	return *line ? line : NULL;
}

static WMDesktopEntry *firstInstalled(const char *path)
{
	WMDesktopEntry *found = NULL;
	char line[1024], *id;
	FILE *f = fopen(path, "r");

	while (f && found == NULL && fgets(line, sizeof(line), f))
		if ((id = idOfLine(line)) != NULL)
			found = WMFindApplication(id);
	if (f)
		fclose(f);
	return found;
}

/* the first installed one of the lists; NULL: none chosen */
static WMDesktopEntry *listedTerminal(void)
{
	WMArray *dirs = wxdgsearchpath(WXDGConfig, NULL);
	WMDesktopEntry *found = NULL;
	int i, k;

	for (i = 0; found == NULL && i < (int)WMGetArrayItemCount(dirs); i++) {
		WMArray *files = listsOf(WMGetFromArray(dirs, i));

		for (k = 0; found == NULL && k < (int)WMGetArrayItemCount(files); k++)
			found = firstInstalled(WMGetFromArray(files, k));
		WMFreeArray(files);
	}
	WMFreeArray(dirs);
	return found;
}

static const char *terminalDefault(void)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	const char *term = ud ? WMGetUDStringForKey(ud, "Terminal") : NULL;

	return term && *term ? term : NULL;
}

WMDesktopEntry *WMDefaultTerminal(void)
{
	const char *term = terminalDefault();
	WMDesktopEntry *e;

	if (term) {
		char **argv = W_SplitExecLine(term);
		const char *slash = argv && argv[0] ? strrchr(argv[0], '/') : NULL;

		e = argv && argv[0] ? WMFindApplication(slash ? slash + 1 : argv[0]) : NULL;
		WMFreeStringList(argv);
		return e;
	}
	e = listedTerminal();
	return e ? e : WMFindApplication(OWN_TERMINAL ".desktop");
}

/* argv of the terminal, NULL ended: alone, or ready for the command it runs to follow */
char **W_TerminalArgv(Bool forCommand)
{
	const char *term = terminalDefault(), *option = "-e";
	WMDesktopEntry *e = term ? NULL : listedTerminal();
	char **argv = e ? WMDesktopEntryCommand(e, NULL, 0) : W_SplitExecLine(term ? term : OWN_TERMINAL);
	int n = 0;

	if (argv == NULL)
		return NULL;
	while (argv[n])
		n++;
	if (term && n > 1 && argv[n - 1][0] == '-') {
		/* "foot -e", "kgx --": the option that brings the command is in it */
		if (!forCommand) {
			wfree(argv[n - 1]);
			argv[n - 1] = NULL;
		}
		return argv;
	}
	if (!forCommand || (term && n > 1))
		return argv;
	if (e) {
		/* present and empty: the command follows with no option */
		const char *own = WMKeyFileString(WMDesktopEntryKeyFile(e), "Desktop Entry", "X-TerminalArgExec");

		if (own == NULL)
			own = WMKeyFileString(WMDesktopEntryKeyFile(e), "Desktop Entry", "TerminalArgExec");
		if (own)
			option = own;
	}
	if (*option) {
		argv = wrealloc(argv, sizeof(char *) * (size_t)(n + 2));
		argv[n] = wstrdup(option);
		argv[n + 1] = NULL;
	}
	return argv;
}

/* a word for the shell: in quotes unless every letter is plain */
static char *shellWord(const char *word)
{
	size_t n = strlen(word);
	const char *p;
	char *out, *o;

	if (n > 0 && strspn(word, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./+-=:,@") == n)
		return wstrdup(word);
	out = o = wmalloc(4 * n + 3);
	*o++ = '\'';
	for (p = word; *p; p++) {
		if (*p == '\'') {
			memcpy(o, "'\\''", 4);
			o += 4;
		} else {
			*o++ = *p;
		}
	}
	*o++ = '\'';
	*o = 0;
	return out;
}

char *WMTerminalCommandLine(void)
{
	char **argv = W_TerminalArgv(False), *line = NULL;
	int i;

	for (i = 0; argv && argv[i]; i++) {
		char *word = shellWord(argv[i]), *more = line ? wstrprintf("%s %s", line, word) : wstrdup(word);

		wfree(word);
		wfree(line);
		line = more;
	}
	WMFreeStringList(argv);
	return line ? line : wstrdup(OWN_TERMINAL);
}

Bool WMSetDefaultTerminal(const char *id)
{
	WMArray *dirs = wxdgsearchpath(WXDGConfig, NULL), *files, *lines = WMCreateArrayWithDestructor(8, wfree);
	const char *dir = WMGetFromArray(dirs, 0);
	char *path = NULL, *tmp, line[1024];
	Bool ok;
	FILE *f;
	int i;

	/* the desktop's own list when there is one (it comes first), else the one every desktop reads */
	files = listsOf(dir);
	for (i = 0; path == NULL && i < (int)WMGetArrayItemCount(files); i++)
		if (access(WMGetFromArray(files, i), F_OK) == 0 || i == (int)WMGetArrayItemCount(files) - 1)
			path = wstrdup(WMGetFromArray(files, i));
	WMFreeArray(files);
	wmkdirhier(dir);
	WMFreeArray(dirs);
	/* the rest of the list kept: its comments, the other terminals in their order */
	f = fopen(path, "r");
	while (f && fgets(line, sizeof(line), f)) {
		char *copy, *old;

		line[strcspn(line, "\r\n")] = 0;
		copy = wstrdup(line);
		old = idOfLine(copy);
		/* a line about this one, excluded ("-id") too, goes */
		if ((old == NULL || strcmp(old, id) != 0) && !(line[0] == '-' && strcmp(line + 1, id) == 0))
			WMAddToArray(lines, wstrdup(line));
		wfree(copy);
	}
	if (f)
		fclose(f);
	tmp = wstrconcat(path, ".new");
	f = fopen(tmp, "w");
	ok = f != NULL && fprintf(f, "%s\n", id) > 0;
	for (i = 0; ok && i < (int)WMGetArrayItemCount(lines); i++)
		ok = fprintf(f, "%s\n", (char *)WMGetFromArray(lines, i)) > 0;
	if (f && fclose(f) != 0)
		ok = False;
	if (ok)
		ok = rename(tmp, path) == 0;
	if (!ok)
		unlink(tmp);
	wfree(tmp);
	wfree(path);
	WMFreeArray(lines);
	return ok;
}
