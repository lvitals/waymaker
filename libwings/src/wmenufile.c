/*
 * wmenufile.c -- menus from Window Maker's property list descriptions
 *
 * The format of WMRootMenu and of the plmenu files (rootmenu.c of Window
 * Maker, configureMenu() and addMenuEntry()):
 *
 *   ("Title",
 *    ("Entry", EXEC, "command"),
 *    ("Entry", SHORTCUT, "Mod1+t", SHEXEC, "command | other"),
 *    ("Submenu", ("Inner", EXEC, "x"), ...),
 *    ("Programs", OPEN_MENU, "~/bin"),		a directory: its programs
 *    ("Pictures", OPEN_MENU, "~/Pictures WITH viewer"),	its files, with viewer
 *    ("Generated", OPEN_MENU, "| command"),	the menu a command writes, once
 *    ("Live", OPEN_PLMENU, "|| command"),	... each time it opens
 *    ("Other", OPEN_MENU, "file.menu"),	a property list file
 *    ("Windows", WINDOWS_MENU), ("Workspaces", WORKSPACE_MENU),
 *    ("Exit", EXIT))
 *
 * and two additions for the modern look: ICON "name" before the command
 * (an icon of the theme or a file; without it EXEC entries take the icon
 * of their program, from its .desktop file or the theme), a submenu too
 * ("Session", ICON, "system-shutdown", (...), ...); APPLICATIONS_MENU, the
 * applications of the system by category; and the string "SEPARATOR" as an
 * element. OPEN_MENU menus are made when they open, again only when their
 * file or directory changed. The old text menus of Window Maker (MENU and
 * END lines, with what cpp did for them: comments, #include, #define,
 * #ifdef) are read too, wherever a property list menu file is.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_DEPTH 16

typedef struct {
	const WMMenuCommands *commands;
	char *command, *parameter;
} Entry;

typedef struct {
	const WMMenuCommands *commands;
	char *spec;	/* what follows OPEN_MENU */
	Bool plmenu, filled;
	time_t mtime;
} OpenMenu;

static void addEntries(WMMenu *menu, WMPropList *def, int start, const WMMenuCommands *c, int depth);
static WMPropList *readMenuFile(const char *path);

static const char *plString(WMPropList *pl)
{
	return pl && WMIsPLString(pl) ? WMGetFromPLString(pl) : NULL;
}

static void runEntry(WMWidget *self, void *data)
{
	Entry *e = data;

	(void)self;
	if (e->commands && e->commands->run)
		e->commands->run(e->command, e->parameter, e->commands->data);
}

/* one block, freed by the menu that adopts it */
static Entry *newEntry(const WMMenuCommands *c, const char *command, const char *parameter)
{
	size_t lc = strlen(command) + 1, lp = parameter ? strlen(parameter) + 1 : 0;
	Entry *e = wmalloc(sizeof(Entry) + lc + lp);

	e->commands = c;
	e->command = (char *)(e + 1);
	memcpy(e->command, command, lc);
	e->parameter = parameter ? e->command + lc : NULL;
	if (parameter)
		memcpy(e->parameter, parameter, lp);
	return e;
}

/* the icon of the program a command starts: its .desktop file, the theme by its name */
static const char *programIcon(const char *command, char *buf, size_t size)
{
	const char *p = command, *start, *slash;
	WMDesktopEntry *entry;
	size_t n;

	while (*p == ' ' || *p == '\t')
		p++;
	start = p;
	while (*p && *p != ' ' && *p != '\t')
		p++;
	n = (size_t)(p - start);
	if (n == 0 || n >= size)
		return NULL;
	memcpy(buf, start, n);
	buf[n] = 0;
	slash = strrchr(buf, '/');
	if (slash)
		memmove(buf, slash + 1, strlen(slash));
	entry = WMFindApplication(buf);
	if (entry && WMDesktopEntryIcon(entry))
		return WMDesktopEntryIcon(entry);
	return buf;
}

/*
 * The icon of a command, by its freedesktop name: the theme's, else the
 * Waymaker icons' (the session's).
 */
static const char *commandIcon(const char *command)
{
	static const struct {
		const char *command, *icon;
	} icons[] = {
		{ "EXIT", "system-log-out" }, { "SHUTDOWN", "system-shutdown" }, { "RESTART", "system-reboot" },
		{ "APPLICATIONS_MENU", "applications-other" }, { "WORKSPACE_MENU", "user-desktop" },
		{ "WINDOWS_MENU", "preferences-system-windows" }, { "INFO_PANEL", "help-about" },
		{ "LEGAL_PANEL", "text-x-generic" }, { "SHOW_ALL", "view-restore" }, { "HIDE_OTHERS", "view-conceal" },
		{ "REFRESH", "view-refresh" }, { "POWEROFF", "system-shutdown" }, { "REBOOT", "system-reboot" },
		{ "SUSPEND", "system-suspend" }, { "HIBERNATE", "system-hibernate" },
		{ "ARRANGE_CASCADE", "window-arrange-cascade" }, { "ARRANGE_GRID", "window-arrange-grid" },
		{ "ARRANGE_SIDE_BY_SIDE", "window-arrange-side-by-side" }, { "ARRANGE_STACKED", "window-arrange-stacked" },
		{ "ARRANGE_MENU", "view-grid" },
	};
	size_t i;

	for (i = 0; i < sizeof(icons) / sizeof(icons[0]); i++)
		if (strcmp(icons[i].command, command) == 0)
			return icons[i].icon;
	return NULL;
}

/* --- OPEN_MENU --------------------------------------------------------------- */

/* the path of a menu file: as given (~ and $VAR expanded), or in the configuration directory */
static char *menuPath(const char *name)
{
	char *path = wexpandpath(name);

	if (path && (path[0] == '/' || access(path, F_OK) == 0))
		return path;
	if (path) {
		char *other = wstrprintf("%s/%s", wuserconfigpath(), path);

		if (access(other, F_OK) == 0) {
			wfree(path);
			return other;
		}
		wfree(other);
	}
	return path;
}

static char *readCommand(const char *command)
{
	FILE *fp = popen(command, "r");
	char *text = NULL;
	size_t len = 0, cap = 0, n;
	char buf[4096];

	if (fp == NULL)
		return NULL;
	while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
		if (len + n + 1 > cap) {
			cap = (len + n + 1) * 2;
			text = wrealloc(text, cap);
		}
		memcpy(text + len, buf, n);
		len += n;
	}
	pclose(fp);
	if (text)
		text[len] = 0;
	return text;
}

static int byName(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static char *quoted(const char *path)
{
	size_t n = 3, i, k = 0;
	char *q;

	for (i = 0; path[i]; i++)
		n += path[i] == '\'' ? 4 : 1;
	q = wmalloc(n);
	q[k++] = '\'';
	for (i = 0; path[i]; i++) {
		if (path[i] == '\'') {
			memcpy(q + k, "'\\''", 4);
			k += 4;
		} else {
			q[k++] = path[i];
		}
	}
	q[k++] = '\'';
	q[k] = 0;
	return q;
}

static void addOpenMenu(WMMenu *menu, const char *title, const char *spec, Bool plmenu, const char *icon,
			const WMMenuCommands *c);

/*
 * A directory, as Window Maker's readMenuDirectory(): its subdirectories
 * are submenus, its programs entries; with WITH command, every file is an
 * entry that runs the command on it; -noext drops the extensions.
 */
static void fillDirectory(WMMenu *menu, char **dirs, int ndirs, const char *with, Bool noext,
			  const WMMenuCommands *c)
{
	WMArray *names = WMCreateArrayWithDestructor(16, wfree);
	int d, i;

	for (d = 0; d < ndirs; d++) {
		DIR *dir = opendir(dirs[d]);
		struct dirent *de;

		if (dir == NULL)
			continue;
		while ((de = readdir(dir)) != NULL)
			if (de->d_name[0] != '.')
				WMAddToArray(names, wstrprintf("%s/%s", dirs[d], de->d_name));
		closedir(dir);
	}
	{
		int n = WMGetArrayItemCount(names);
		char **sorted = wmalloc(sizeof(char *) * (size_t)(n > 0 ? n : 1));

		for (i = 0; i < n; i++)
			sorted[i] = WMGetFromArray(names, i);
		/* by name, the file name only */
		qsort(sorted, (size_t)n, sizeof(char *), byName);
		for (i = 0; i < n; i++) {
			const char *path = sorted[i], *name = strrchr(path, '/') + 1;
			struct stat st;
			char *title;

			if (stat(path, &st) != 0)
				continue;
			title = wstrdup(name);
			if (noext && strrchr(title, '.') && strrchr(title, '.') != title)
				*strrchr(title, '.') = 0;
			if (S_ISDIR(st.st_mode)) {
				char *q = quoted(path), *spec = with ? wstrprintf("%s WITH %s", q, with) : wstrdup(q);

				addOpenMenu(menu, title, spec, False, "folder", c);
				wfree(spec);
				wfree(q);
			} else if (S_ISREG(st.st_mode) && (with || access(path, X_OK) == 0)) {
				char *q = quoted(path), *line = with ? wstrprintf("%s %s", with, q) : wstrdup(q);
				Entry *e = newEntry(c, "SHEXEC", line);
				WMMenuItem *item;

				wfree(q);
				wfree(line);
				W_MenuAdopt(menu, e);
				item = WMAddMenuItem(menu, title, runEntry, e);
				if (!with) {
					char buf[256];
					const char *icon = programIcon(name, buf, sizeof(buf));

					if (icon)
						WMSetMenuItemIconName(menu, item, icon);
				}
			}
			wfree(title);
		}
		wfree(sorted);
	}
	WMFreeArray(names);
}

/* the words of an OPEN_MENU (paths, -noext), and what follows WITH */
static int splitSpec(const char *spec, char **words, int max, char **with)
{
	const char *p = spec;
	int n = 0;

	*with = NULL;
	while (*p && n < max) {
		const char *start;
		char *word;

		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == 0)
			break;
		if (*p == '\'' || *p == '"') {
			char q = *p++;

			start = p;
			while (*p && *p != q)
				p++;
			word = wmalloc((size_t)(p - start) + 1);
			memcpy(word, start, (size_t)(p - start));
			word[p - start] = 0;
			if (*p)
				p++;
		} else {
			start = p;
			while (*p && *p != ' ' && *p != '\t')
				p++;
			word = wmalloc((size_t)(p - start) + 1);
			memcpy(word, start, (size_t)(p - start));
			word[p - start] = 0;
		}
		if (strcmp(word, "WITH") == 0) {
			wfree(word);
			while (*p == ' ' || *p == '\t')
				p++;
			if (*p)
				*with = wstrdup(p);
			break;
		}
		words[n++] = word;
	}
	return n;
}

static void fillOpenMenu(WMMenu *menu, void *data)
{
	OpenMenu *o = data;
	WMPropList *pl = NULL;

	if (o->spec[0] == '|') {
		/* "| command": once; "|| command": every time it opens */
		Bool always = o->spec[1] == '|';
		char *text;

		if (o->filled && !always)
			return;
		text = readCommand(o->spec + (always ? 2 : 1));
		if (text) {
			pl = WMCreatePropListFromDescription(text);
			wfree(text);
		}
		WMRemoveAllMenuItems(menu);
		if (pl && WMIsPLArray(pl))
			addEntries(menu, pl, 1, o->commands, 1);
	} else {
		char *words[32], *with, *dirs[32];
		int n = splitSpec(o->spec, words, 32, &with), i, ndirs = 0;
		Bool noext = False;
		time_t newest = 0;
		char *file = NULL;

		for (i = 0; i < n; i++) {
			struct stat st;
			char *path;

			if (strcmp(words[i], "-noext") == 0) {
				noext = True;
				continue;
			}
			path = menuPath(words[i]);
			if (path && stat(path, &st) == 0) {
				if (st.st_mtime > newest)
					newest = st.st_mtime;
				if (S_ISDIR(st.st_mode) && ndirs < 32) {
					dirs[ndirs++] = path;
					path = NULL;
				} else if (S_ISREG(st.st_mode) && file == NULL) {
					file = path;
					path = NULL;
				}
			}
			wfree(path);
		}
		if (!o->filled || newest != o->mtime) {
			WMRemoveAllMenuItems(menu);
			if (file && ndirs == 0) {
				pl = readMenuFile(file);
				if (pl && WMIsPLArray(pl))
					addEntries(menu, pl, 1, o->commands, 1);
			} else if (ndirs > 0) {
				fillDirectory(menu, dirs, ndirs, with, noext, o->commands);
			}
			o->mtime = newest;
		}
		for (i = 0; i < n; i++)
			wfree(words[i]);
		for (i = 0; i < ndirs; i++)
			wfree(dirs[i]);
		wfree(file);
		wfree(with);
	}
	if (pl)
		WMReleasePropList(pl);
	if (WMGetMenuItemCount(menu) == 0) {
		WMMenuItem *item = WMAddMenuItem(menu, _("(empty)"), NULL, NULL);

		WMSetMenuItemEnabled(item, False);
	}
	o->filled = True;
}

static void addOpenMenu(WMMenu *menu, const char *title, const char *spec, Bool plmenu, const char *icon,
			const WMMenuCommands *c)
{
	WMMenu *sub = WMCreateMenu(WMGetMenuScreen(menu), title);
	OpenMenu *o = wmalloc(sizeof(OpenMenu) + strlen(spec) + 1);
	WMMenuItem *item;

	o->commands = c;
	o->spec = strcpy((char *)(o + 1), spec);
	o->plmenu = plmenu;
	W_MenuAdopt(sub, o);
	WMSetMenuFillAction(sub, fillOpenMenu, o);
	item = WMAddMenuSubmenu(menu, title, sub);
	if (icon)
		WMSetMenuItemIconName(menu, item, icon);
}



/* --- the old text menus (Window Maker's menu files, cpp syntax) ----------------------- */

/*
 * "Title" [SHORTCUT key] COMMAND parameters, one per line; "Title" MENU
 * opens a submenu, "Title" END closes it. What cpp did for Window Maker
 * is done here, as much as menus use it: comments, lines ended by a
 * backslash, #include "file" (or <file>), #define NAME value (whole words
 * replaced), #ifdef, #ifndef, #else, #endif; other directives are left
 * out. The menu becomes the property list description, so both formats
 * are one from there on.
 */
#define MAX_DEFINES 64
#define MAX_TEXT_DEPTH 8

typedef struct {
	char *names[MAX_DEFINES], *values[MAX_DEFINES];
	int count;
	WMPropList *stack[MAX_DEPTH + 1];
	int depth;	/* -1 before the first MENU */
	WMPropList *root;
	int skip;	/* inside a false #ifdef: how deep */
	int ifs;
} TextMenu;

static char *readWholeFile(const char *path)
{
	FILE *fp = fopen(path, "r");
	char *text = NULL;
	size_t len = 0, cap = 0, n;
	char buf[4096];

	if (fp == NULL)
		return NULL;
	while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
		if (len + n + 1 > cap) {
			cap = (len + n + 1) * 2;
			text = wrealloc(text, cap);
		}
		memcpy(text + len, buf, n);
		len += n;
	}
	fclose(fp);
	if (text == NULL)
		text = wstrdup("");
	else
		text[len] = 0;
	return text;
}

static Bool isDefined(TextMenu *t, const char *name)
{
	int i;

	for (i = 0; i < t->count; i++)
		if (strcmp(t->names[i], name) == 0)
			return True;
	return False;
}

/* the #defines in a line, by whole words, outside quotes */
static char *substitute(TextMenu *t, const char *line)
{
	size_t cap = strlen(line) * 2 + 64, k = 0;
	char *out = wmalloc(cap);
	const char *p = line;

	while (*p) {
		if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_') {
			const char *s = p;
			int i, found = -1;

			while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
			       *p == '_')
				p++;
			for (i = 0; i < t->count; i++)
				if (strlen(t->names[i]) == (size_t)(p - s) && strncmp(t->names[i], s, (size_t)(p - s)) == 0)
					found = i;
			{
				const char *rep = found >= 0 ? t->values[found] : s;
				size_t n = found >= 0 ? strlen(rep) : (size_t)(p - s);

				if (k + n + 1 >= cap) {
					cap = (k + n + 1) * 2;
					out = wrealloc(out, cap);
				}
				memcpy(out + k, rep, n);
				k += n;
			}
			continue;
		}
		if (k + 2 >= cap) {
			cap *= 2;
			out = wrealloc(out, cap);
		}
		out[k++] = *p++;
	}
	out[k] = 0;
	return out;
}

static void textLine(TextMenu *t, char *line);
static void textFile(TextMenu *t, const char *path, int level);

static void directive(TextMenu *t, char *line, const char *dir, int level)
{
	char *p = line + 1, *word, *rest;

	while (*p == ' ' || *p == '\t')
		p++;
	word = p;
	while (*p && *p != ' ' && *p != '\t')
		p++;
	if (*p)
		*p++ = 0;
	while (*p == ' ' || *p == '\t')
		p++;
	rest = p;
	if (strcmp(word, "ifdef") == 0 || strcmp(word, "ifndef") == 0) {
		char *e = rest;

		while (*e && *e != ' ' && *e != '\t')
			e++;
		*e = 0;
		t->ifs++;
		if (t->skip || isDefined(t, rest) != (word[2] == 'd'))
			t->skip++;
		return;
	}
	if (strcmp(word, "else") == 0) {
		if (t->skip == 1)
			t->skip = 0;
		else if (t->skip == 0 && t->ifs > 0)
			t->skip = 1;
		return;
	}
	if (strcmp(word, "endif") == 0) {
		if (t->ifs > 0)
			t->ifs--;
		if (t->skip > 0)
			t->skip--;
		return;
	}
	if (t->skip)
		return;
	if (strcmp(word, "define") == 0 && t->count < MAX_DEFINES) {
		char *e = rest;

		while (*e && *e != ' ' && *e != '\t')
			e++;
		if (*e)
			*e++ = 0;
		while (*e == ' ' || *e == '\t')
			e++;
		t->names[t->count] = wstrdup(rest);
		t->values[t->count] = wstrdup(e);
		t->count++;
	} else if (strcmp(word, "include") == 0 && (rest[0] == '"' || rest[0] == '<')) {
		char close = rest[0] == '"' ? '"' : '>', *end = strchr(rest + 1, close), *path;

		if (end == NULL)
			return;
		*end = 0;
		path = rest[1] == '/' ? wstrdup(rest + 1) : wstrprintf("%s/%s", dir, rest + 1);
		if (access(path, R_OK) != 0) {
			wfree(path);
			path = menuPath(rest + 1);
		}
		if (path)
			textFile(t, path, level + 1);
		wfree(path);
	}
}

/* a word or a "quoted string" from *p, advancing it; NULL at the end */
static char *textWord(char **p)
{
	char *s = *p, *w;

	while (*s == ' ' || *s == '\t')
		s++;
	if (*s == 0)
		return NULL;
	if (*s == '"') {
		w = ++s;
		while (*s && *s != '"')
			s++;
	} else {
		w = s;
		while (*s && *s != ' ' && *s != '\t')
			s++;
	}
	if (*s)
		*s++ = 0;
	*p = s;
	return w;
}

static void addString(WMPropList *array, const char *s)
{
	WMPropList *v = WMCreatePLString(s);

	WMAddToPLArray(array, v);
	WMReleasePropList(v);
}

static void textLine(TextMenu *t, char *line)
{
	char *p = line, *title, *command, *shortcut = NULL;
	WMPropList *entry;

	title = textWord(&p);
	if (title == NULL)
		return;
	command = textWord(&p);
	if (command && strcmp(command, "SHORTCUT") == 0) {
		shortcut = textWord(&p);
		command = textWord(&p);
	}
	if (command == NULL)
		return;
	while (*p == ' ' || *p == '\t')
		p++;
	if (strcmp(command, "MENU") == 0) {
		WMPropList *menu = WMCreatePLArray(NULL);

		addString(menu, title);
		if (t->depth + 1 > MAX_DEPTH) {
			WMReleasePropList(menu);
			return;
		}
		t->stack[++t->depth] = menu;
		return;
	}
	if (strcmp(command, "END") == 0) {
		WMPropList *done;

		if (t->depth < 0)
			return;
		done = t->stack[t->depth--];
		if (t->depth >= 0) {
			WMAddToPLArray(t->stack[t->depth], done);
			WMReleasePropList(done);
		} else if (t->root == NULL) {
			t->root = done;
		} else {
			WMReleasePropList(done);
		}
		return;
	}
	if (t->depth < 0)
		return;
	entry = WMCreatePLArray(NULL);
	addString(entry, title);
	if (shortcut) {
		addString(entry, "SHORTCUT");
		addString(entry, shortcut);
	}
	addString(entry, command);
	if (*p) {
		char *e = p + strlen(p);

		while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
			*--e = 0;
		if (*p)
			addString(entry, p);
	}
	WMAddToPLArray(t->stack[t->depth], entry);
	WMReleasePropList(entry);
}

static void textFile(TextMenu *t, const char *path, int level)
{
	char *text, *p, *dir, *slash;
	Bool inComment = False;

	if (level > MAX_TEXT_DEPTH || (text = readWholeFile(path)) == NULL)
		return;
	dir = wstrdup(path);
	slash = strrchr(dir, '/');
	if (slash)
		*slash = 0;
	else
		strcpy(dir, ".");
	/* lines ended by a backslash go on */
	for (p = text; *p; p++)
		if (p[0] == '\\' && p[1] == '\n')
			p[0] = p[1] = ' ';
	p = text;
	while (*p) {
		char *end = strchr(p, '\n'), *line, *q, *w;
		Bool quoted = False;

		if (end)
			*end = 0;
		line = wstrdup(p);
		/* comments: slash-star (across lines) and slash-slash, outside quotes */
		for (q = line, w = line; *q;) {
			if (inComment) {
				if (q[0] == '*' && q[1] == '/') {
					inComment = False;
					q += 2;
				} else {
					q++;
				}
				continue;
			}
			if (*q == '"')
				quoted = !quoted;
			if (!quoted && q[0] == '/' && q[1] == '*') {
				inComment = True;
				q += 2;
				continue;
			}
			if (!quoted && q[0] == '/' && q[1] == '/')
				break;
			*w++ = *q++;
		}
		*w = 0;
		for (q = line; *q == ' ' || *q == '\t'; q++)
			;
		if (*q == '#') {
			directive(t, q, dir, level);
		} else if (*q && !t->skip) {
			char *sub = substitute(t, q);

			textLine(t, sub);
			wfree(sub);
		}
		wfree(line);
		p = end ? end + 1 : p + strlen(p);
	}
	wfree(dir);
	wfree(text);
}

/* a text menu file as the property list of the same menu; NULL when it has none */
static WMPropList *readTextMenu(const char *path)
{
	TextMenu t;
	int i;

	memset(&t, 0, sizeof(t));
	t.depth = -1;
	textFile(&t, path, 0);
	while (t.depth >= 0)
		WMReleasePropList(t.stack[t.depth--]);	/* a MENU without its END */
	for (i = 0; i < t.count; i++) {
		wfree(t.names[i]);
		wfree(t.values[i]);
	}
	return t.root;
}

/* a menu file in either format: the property list first, then the text menus */
static WMPropList *readMenuFile(const char *path)
{
	char *text = readWholeFile(path), *p = text;
	WMPropList *pl = NULL;

	if (text == NULL)
		return NULL;
	/* a property list menu starts with "(" (after blanks and comments) */
	for (;;) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		if (p[0] == '/' && p[1] == '*' && strstr(p + 2, "*/")) {
			p = strstr(p + 2, "*/") + 2;
		} else if (p[0] == '/' && p[1] == '/') {
			while (*p && *p != '\n')
				p++;
		} else {
			break;
		}
	}
	if (*p == '(')
		pl = WMCreatePropListFromDescription(text);
	wfree(text);
	if (pl && WMIsPLArray(pl) && WMGetPropListItemCount(pl) > 0 && WMIsPLString(WMGetFromPLArray(pl, 0)))
		return pl;
	if (pl) {
		WMReleasePropList(pl);
		return NULL;
	}
	return readTextMenu(path);
}

/* --- the description ----------------------------------------------------------- */

static void addEntry(WMMenu *menu, WMPropList *elem, const WMMenuCommands *c, int depth)
{
	WMScreen *scr = WMGetMenuScreen(menu);
	int count = WMGetPropListItemCount(elem), idx = 1;
	const char *title = plString(WMGetFromPLArray(elem, 0)), *shortcut = NULL, *icon = NULL;
	Bool hidden = False;
	const char *command, *parameter;
	WMMenuItem *item;
	WMMenu *sub;

	if (title == NULL)
		return;
	/* SHORTCUT "key", ICON "name" and HIDDEN YES, in any order, before the command */
	while (idx + 1 < count && plString(WMGetFromPLArray(elem, idx))) {
		const char *word = plString(WMGetFromPLArray(elem, idx)), *v = plString(WMGetFromPLArray(elem, idx + 1));

		if (strcmp(word, "SHORTCUT") == 0)
			shortcut = v;
		else if (strcmp(word, "ICON") == 0)
			icon = v;
		else if (strcmp(word, "HIDDEN") == 0)
			hidden = v && (strcasecmp(v, "YES") == 0 || strcasecmp(v, "Y") == 0 || strcmp(v, "1") == 0);
		else
			break;
		idx += 2;
	}
	if (idx >= count)
		return;
	if (hidden)
		return;	/* kept in the file, not shown (WPrefs: "Show in the menu" off) */
	if (WMIsPLArray(WMGetFromPLArray(elem, idx))) {
		/* a submenu: its entries follow the title */
		if (depth >= MAX_DEPTH)
			return;
		sub = WMCreateMenu(scr, title);
		addEntries(sub, elem, idx, c, depth + 1);
		item = WMAddMenuSubmenu(menu, title, sub);
		if (icon)
			WMSetMenuItemIconName(menu, item, icon);
		return;
	}
	command = plString(WMGetFromPLArray(elem, idx));
	parameter = idx + 1 < count ? plString(WMGetFromPLArray(elem, idx + 1)) : NULL;
	if (command == NULL)
		return;
	if (icon == NULL)
		icon = commandIcon(command);
	if (strcmp(command, "OPEN_MENU") == 0 || strcmp(command, "OPEN_PLMENU") == 0) {
		if (parameter)
			addOpenMenu(menu, title, parameter, command[5] == 'P', icon ? icon : "folder", c);
		return;
	}
	if (strcmp(command, "APPLICATIONS_MENU") == 0) {
		item = WMAddMenuSubmenu(menu, title, WMCreateApplicationsMenu(scr, title));
		if (icon)
			WMSetMenuItemIconName(menu, item, icon);
		return;
	}
	sub = c && c->submenu ? c->submenu(command, c->data) : NULL;
	if (sub) {
		/* the program's own (the window list): shared, not destroyed with this menu */
		item = WMAddMenuItem(menu, title, NULL, NULL);
		WMSetMenuItemSubmenu(item, sub);
	} else {
		Entry *e = newEntry(c, command, parameter);

		W_MenuAdopt(menu, e);
		item = WMAddMenuItem(menu, title, runEntry, e);
		if (icon == NULL && parameter && (strcmp(command, "EXEC") == 0 || strcmp(command, "SHEXEC") == 0)) {
			char buf[256];

			icon = programIcon(parameter, buf, sizeof(buf));
			if (icon)
				WMSetMenuItemIconName(menu, item, icon);
			icon = NULL;
		}
	}
	if (icon)
		WMSetMenuItemIconName(menu, item, icon);
	if (shortcut)
		WMSetMenuItemShortcut(item, shortcut);
}

static void addEntries(WMMenu *menu, WMPropList *def, int start, const WMMenuCommands *c, int depth)
{
	int i;

	for (i = start; i < WMGetPropListItemCount(def); i++) {
		WMPropList *elem = WMGetFromPLArray(def, i);

		if (plString(elem) && strcmp(plString(elem), "SEPARATOR") == 0)
			WMAddMenuSeparator(menu);
		else if (WMIsPLArray(elem) && WMGetPropListItemCount(elem) >= 2)
			addEntry(menu, elem, c, depth);
		else
			wwarning("WMRootMenu: an entry not understood, left out");
	}
}

WMMenu *WMCreateMenuFromPropList(WMScreen *scr, WMPropList *def, const WMMenuCommands *commands)
{
	WMMenu *menu;

	if (def == NULL)
		return NULL;
	if (WMIsPLString(def))	/* WMRootMenu = "path": the menu is in that file */
		return WMCreateMenuFromFile(scr, WMGetFromPLString(def), commands);
	if (!WMIsPLArray(def) || WMGetPropListItemCount(def) < 1 || plString(WMGetFromPLArray(def, 0)) == NULL)
		return NULL;
	menu = WMCreateMenu(scr, plString(WMGetFromPLArray(def, 0)));
	addEntries(menu, def, 1, commands, 0);
	return menu;
}

WMMenu *WMCreateMenuFromFile(WMScreen *scr, const char *name, const WMMenuCommands *commands)
{
	char *path = menuPath(name);
	WMPropList *pl = path ? readMenuFile(path) : NULL;
	WMMenu *menu = NULL;

	wfree(path);
	if (pl && WMIsPLArray(pl))
		menu = WMCreateMenuFromPropList(scr, pl, commands);
	if (pl)
		WMReleasePropList(pl);
	return menu;
}

static void eachShortcut(WMMenu *menu, void (*proc)(WMMenuItem *, const char *, void *), void *data, int depth)
{
	int i;

	if (depth > MAX_DEPTH)
		return;
	for (i = 0; i < WMGetMenuItemCount(menu); i++) {
		WMMenuItem *item = WMGetMenuItemAt(menu, i);
		WMMenu *sub = WMGetMenuItemSubmenu(item);

		if (WMGetMenuItemShortcut(item) && WMGetMenuItemAction(item))
			proc(item, WMGetMenuItemShortcut(item), data);
		if (sub)
			eachShortcut(sub, proc, data, depth + 1);
	}
}

void WMForEachMenuShortcut(WMMenu *menu, void (*proc)(WMMenuItem *, const char *, void *), void *data)
{
	if (menu && proc)
		eachShortcut(menu, proc, data, 0);
}

void WMPerformMenuItem(WMMenuItem *item)
{
	if (item && WMGetMenuItemAction(item) && WMGetMenuItemEnabled(item))
		WMGetMenuItemAction(item)(item, WMGetMenuItemData(item));
}

/* a menu file of either format as its property list (an editor reads it this way); NULL if none */
WMPropList *WMReadMenuDescription(const char *path)
{
	char *full = menuPath(path);
	WMPropList *pl = full ? readMenuFile(full) : NULL;

	wfree(full);
	return pl;
}

/*
 * The icon an entry of a WMRootMenu shows, as WMCreateMenuFromPropList
 * gives it: its ICON, else the one of its command (EXIT, WINDOWS_MENU...),
 * else, for EXEC and SHEXEC, the icon of the program it starts. For a
 * menu editor that shows the menu as it is (WPrefs). False when none.
 */
Bool WMSetMenuItemIconForCommand(WMMenu *menu, WMMenuItem *item, const char *icon, const char *command,
				 const char *parameter)
{
	char buf[256];

	if (icon && *icon && WMSetMenuItemIconName(menu, item, icon))
		return True;
	if (command && (icon = commandIcon(command)) != NULL)
		return WMSetMenuItemIconName(menu, item, icon);
	if (command && parameter && (strcmp(command, "EXEC") == 0 || strcmp(command, "SHEXEC") == 0) &&
	    (icon = programIcon(parameter, buf, sizeof(buf))) != NULL)
		return WMSetMenuItemIconName(menu, item, icon);
	return False;
}

const char *WMMenuEntryIconName(const char *icon, const char *command, const char *parameter, char *buf,
				size_t size)
{
	if (icon && *icon)
		return icon;
	if (command && (icon = commandIcon(command)) != NULL)
		return icon;
	if (command && parameter && buf && (strcmp(command, "EXEC") == 0 || strcmp(command, "SHEXEC") == 0))
		return programIcon(parameter, buf, size);
	return NULL;
}
