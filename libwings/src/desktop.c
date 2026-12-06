/*
 * desktop.c -- key files, desktop entries and the installed applications
 *
 * The Desktop Entry Specification 1.5: groups of key=value lines,
 * localized keys, the escapes \s \n \t \r \\ and \; in lists, the field
 * codes and quoting of Exec. The applications are the .desktop files of
 * $XDG_DATA_HOME/applications and $XDG_DATA_DIRS/applications; the menu
 * groups them by the main categories of the Desktop Menu Specification,
 * named by the .directory files of the system when there are some.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Key files                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	char *key;	/* with its [locale] */
	char *value;	/* raw: escapes are resolved on reading */
} KeyValue;

typedef struct Group {
	char *name;
	WMArray *pairs;	/* KeyValue* */
	struct Group *next;	/* the next group of the same name, further down the file */
} Group;

struct W_KeyFile {
	WMArray *groups;	/* Group* */
	WMHashTable *byName;	/* name -> its first Group: a value found without reading every group */
	WMArray *names;	/* char*, owned by the groups */
	WMHashTable *unescaped;	/* raw value -> unescaped copy */
};

static void freePair(void *p)
{
	KeyValue *kv = p;

	wfree(kv->key);
	wfree(kv->value);
	wfree(kv);
}

static void freeGroup(void *p)
{
	Group *g = p;

	wfree(g->name);
	WMFreeArray(g->pairs);
	wfree(g);
}

static char *trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
		*--e = 0;
	return s;
}

WMKeyFile *WMReadKeyFile(const char *path)
{
	FILE *fp = fopen(path, "r");
	WMKeyFile *kf;
	Group *group = NULL;
	char *line = NULL;
	size_t cap = 0;

	if (fp == NULL)
		return NULL;
	kf = wmalloc(sizeof(WMKeyFile));
	kf->groups = WMCreateArrayWithDestructor(4, freeGroup);
	kf->names = WMCreateArray(4);
	kf->byName = WMCreateHashTable(WMStringPointerHashCallbacks);
	kf->unescaped = WMCreateHashTable(WMStringPointerHashCallbacks);
	/* lines of any length: the Directories of hicolor's index.theme go past 50 KB */
	while (getline(&line, &cap, fp) != -1) {
		char *s = trim(line), *eq;

		if (*s == 0 || *s == '#')
			continue;
		if (*s == '[') {
			char *end = strchr(s, ']');

			if (end == NULL)
				continue;
			*end = 0;
			group = wmalloc(sizeof(Group));
			group->name = wstrdup(s + 1);
			group->pairs = WMCreateArrayWithDestructor(16, freePair);
			group->next = NULL;
			WMAddToArray(kf->groups, group);
			WMAddToArray(kf->names, group->name);
			{
				Group *first = WMHashGet(kf->byName, group->name);

				if (first == NULL) {
					WMHashInsert(kf->byName, group->name, group);
				} else {
					while (first->next)
						first = first->next;
					first->next = group;
				}
			}
			continue;
		}
		eq = strchr(s, '=');
		if (group == NULL || eq == NULL)
			continue;
		*eq = 0;
		{
			KeyValue *kv = wmalloc(sizeof(KeyValue));

			kv->key = wstrdup(trim(s));
			kv->value = wstrdup(trim(eq + 1));
			WMAddToArray(group->pairs, kv);
		}
	}
	free(line);
	fclose(fp);
	return kf;
}

static void freeUnescaped(WMHashTable *t)
{
	WMHashEnumerator e = WMEnumerateHashTable(t);
	void *value, *key;

	while (WMNextHashEnumeratorItemAndKey(&e, &value, &key))
		wfree(value);
	WMFreeHashTable(t);
}

void WMFreeKeyFile(WMKeyFile *kf)
{
	if (kf == NULL)
		return;
	freeUnescaped(kf->unescaped);
	WMFreeHashTable(kf->byName);	/* its keys are the groups' names */
	WMFreeArray(kf->names);
	WMFreeArray(kf->groups);
	wfree(kf);
}

WMArray *WMKeyFileGroups(WMKeyFile *kf)
{
	return kf->names;
}

static const char *rawValue(WMKeyFile *kf, const char *group, const char *key)
{
	Group *g;
	int j;

	for (g = WMHashGet(kf->byName, group); g; g = g->next) {
		/* the last one wins, as a later line overrides */
		for (j = WMGetArrayItemCount(g->pairs) - 1; j >= 0; j--) {
			KeyValue *kv = WMGetFromArray(g->pairs, j);

			if (strcmp(kv->key, key) == 0)
				return kv->value;
		}
	}
	return NULL;
}

/* \s \n \t \r \\ (and \; kept for lists) */
static char *unescape(const char *s, Bool keepSemicolon)
{
	char *out = wmalloc(strlen(s) + 1), *d = out;

	for (; *s; s++) {
		if (*s != '\\' || s[1] == 0) {
			*d++ = *s;
			continue;
		}
		s++;
		switch (*s) {
		case 's': *d++ = ' '; break;
		case 'n': *d++ = '\n'; break;
		case 't': *d++ = '\t'; break;
		case 'r': *d++ = '\r'; break;
		case ';':
			if (keepSemicolon)
				*d++ = '\\';
			*d++ = ';';
			break;
		default: *d++ = *s; break;
		}
	}
	*d = 0;
	return out;
}

static const char *cooked(WMKeyFile *kf, const char *raw)
{
	char *s;

	if (raw == NULL)
		return NULL;
	if (strchr(raw, '\\') == NULL)
		return raw;
	s = WMHashGet(kf->unescaped, raw);
	if (s == NULL) {
		s = unescape(raw, False);
		WMHashInsert(kf->unescaped, raw, s);
	}
	return s;
}

const char *WMKeyFileString(WMKeyFile *kf, const char *group, const char *key)
{
	return cooked(kf, rawValue(kf, group, key));
}

/*
 * The language of the session (WMGetLanguage: Language in WMGLOBAL, else
 * LC_ALL, LC_MESSAGES, LANG) as lang, COUNTRY and the @MODIFIER of the
 * locale when it is that language
 */
/* the language alone of a language name (pt of pt_BR.UTF-8@euro) */
static void plainLangOf(const char *language, char *lang, size_t size)
{
	size_t k = 0;

	for (; language && language[k] && k + 1 < size && language[k] != '_' && language[k] != '@' &&
	       language[k] != '.'; k++)
		lang[k] = language[k];
	lang[k] = 0;
}

static void userLocale(char *lang, char *country, char *modifier, size_t size)
{
	const char *env = getenv("LC_ALL"), *chosen = WMGetLanguage();
	char buf[128], *at, *us;

	if (env == NULL || *env == 0)
		env = getenv("LC_MESSAGES");
	if (env == NULL || *env == 0)
		env = getenv("LANG");
	lang[0] = country[0] = modifier[0] = 0;
	if (chosen == NULL || *chosen == 0)
		return;
	wstrlcpy(buf, chosen, sizeof(buf));
	if (env && (at = strchr(env, '@')) != NULL && strncmp(env, chosen, strlen(chosen)) == 0)
		wstrlcpy(modifier, at + 1, size);
	if ((us = strchr(buf, '_')) != NULL) {
		*us = 0;
		wstrlcpy(country, us + 1, size);
	}
	wstrlcpy(lang, buf, size);
}

const char *WMKeyFileLocaleString(WMKeyFile *kf, const char *group, const char *key)
{
	char lang[32], country[32], modifier[32], name[256];
	const char *v;

	userLocale(lang, country, modifier, sizeof(lang));
	if (lang[0]) {
		if (country[0] && modifier[0]) {
			snprintf(name, sizeof(name), "%s[%s_%s@%s]", key, lang, country, modifier);
			if ((v = rawValue(kf, group, name)) != NULL)
				return cooked(kf, v);
		}
		if (country[0]) {
			snprintf(name, sizeof(name), "%s[%s_%s]", key, lang, country);
			if ((v = rawValue(kf, group, name)) != NULL)
				return cooked(kf, v);
		}
		if (modifier[0]) {
			snprintf(name, sizeof(name), "%s[%s@%s]", key, lang, modifier);
			if ((v = rawValue(kf, group, name)) != NULL)
				return cooked(kf, v);
		}
		snprintf(name, sizeof(name), "%s[%s]", key, lang);
		if ((v = rawValue(kf, group, name)) != NULL)
			return cooked(kf, v);
	}
	return WMKeyFileString(kf, group, key);
}

Bool WMKeyFileBool(WMKeyFile *kf, const char *group, const char *key, Bool fallback)
{
	const char *v = rawValue(kf, group, key);

	if (v == NULL)
		return fallback;
	return strcmp(v, "true") == 0 || strcmp(v, "1") == 0;
}

int WMKeyFileInt(WMKeyFile *kf, const char *group, const char *key, int fallback)
{
	const char *v = rawValue(kf, group, key);

	return v && *v ? atoi(v) : fallback;
}

/* splits at unescaped ';' (and ','), resolving the escapes of each item */
static char **splitList(const char *raw)
{
	char **list;
	int n = 0, cap = 8;
	const char *s = raw;

	list = wmalloc(sizeof(char *) * (size_t)cap);
	while (s && *s) {
		const char *e = s;
		char *item;

		while (*e && *e != ';' && *e != ',') {
			if (*e == '\\' && e[1])
				e++;
			e++;
		}
		if (e > s) {
			char *rawItem = wstrndup(s, (size_t)(e - s));

			item = unescape(rawItem, False);
			wfree(rawItem);
			if (n + 2 > cap) {
				cap *= 2;
				list = wrealloc(list, sizeof(char *) * (size_t)cap);
			}
			list[n++] = item;
		}
		s = *e ? e + 1 : e;
	}
	list[n] = NULL;
	return list;
}

char **WMKeyFileList(WMKeyFile *kf, const char *group, const char *key)
{
	const char *raw = rawValue(kf, group, key);

	return raw ? splitList(raw) : NULL;
}

void WMFreeStringList(char **list)
{
	int i;

	if (list == NULL)
		return;
	for (i = 0; list[i]; i++)
		wfree(list[i]);
	wfree(list);
}

/* ------------------------------------------------------------------ */
/* Desktop entries                                                    */
/* ------------------------------------------------------------------ */

#define DE "Desktop Entry"

struct W_DesktopEntry {
	char *id, *path;
	WMKeyFile *kf;
	char **categories, **keywords;
	int shown;	/* -1 not computed yet */
};

static char *const noStrings[] = { NULL };

/*
 * Only the session's language kept of the translations (Name[de]=,
 * Comment[ja]=...): an application's file has them in dozens of
 * languages, which every program reading all of them would keep, and go
 * through at each lookup. Its countries and variants too (pt and pt_BR);
 * none in English.
 */
static void keepLanguage(WMKeyFile *kf)
{
	const char *lang = WMGetLanguage();
	char want[32];
	size_t n;
	int i, j;

	plainLangOf(lang, want, sizeof(want));
	n = strlen(want);
	for (i = 0; i < WMGetArrayItemCount(kf->groups); i++) {
		Group *g = WMGetFromArray(kf->groups, i);
		int k = 0, count = WMGetArrayItemCount(g->pairs);

		/* the ones kept moved down in their order, in one pass */
		for (j = 0; j < count; j++) {
			KeyValue *kv = WMGetFromArray(g->pairs, j);
			const char *at = strchr(kv->key, '[');

			if (at == NULL || (n > 0 && strncmp(at + 1, want, n) == 0 &&
					   (at[1 + n] == ']' || at[1 + n] == '_' || at[1 + n] == '@')))
				WMReplaceInArray(g->pairs, k++, kv);
			else
				freePair(kv);
		}
		while (WMGetArrayItemCount(g->pairs) > k)
			WMPopFromArray(g->pairs);
	}
}

WMDesktopEntry *WMReadDesktopEntry(const char *path, const char *id)
{
	WMKeyFile *kf = WMReadKeyFile(path);
	WMDesktopEntry *e;
	const char *slash;

	if (kf == NULL)
		return NULL;
	if (WMKeyFileString(kf, DE, "Type") == NULL && WMKeyFileString(kf, DE, "Name") == NULL) {
		WMFreeKeyFile(kf);
		return NULL;
	}
	keepLanguage(kf);
	e = wmalloc(sizeof(WMDesktopEntry));
	e->kf = kf;
	e->path = wstrdup(path);
	slash = strrchr(path, '/');
	e->id = wstrdup(id ? id : slash ? slash + 1 : path);
	e->categories = WMKeyFileList(kf, DE, "Categories");
	{
		const char *kw = WMKeyFileLocaleString(kf, DE, "Keywords");

		e->keywords = kw ? splitList(kw) : NULL;
	}
	e->shown = -1;
	return e;
}

void WMFreeDesktopEntry(WMDesktopEntry *e)
{
	if (e == NULL)
		return;
	WMFreeStringList(e->categories);
	WMFreeStringList(e->keywords);
	WMFreeKeyFile(e->kf);
	wfree(e->id);
	wfree(e->path);
	wfree(e);
}

const char *WMDesktopEntryID(WMDesktopEntry *e) { return e->id; }
const char *WMDesktopEntryPath(WMDesktopEntry *e) { return e->path; }
WMKeyFile *WMDesktopEntryKeyFile(WMDesktopEntry *e) { return e->kf; }

const char *WMDesktopEntryType(WMDesktopEntry *e)
{
	const char *t = WMKeyFileString(e->kf, DE, "Type");

	return t ? t : "Application";
}

const char *WMDesktopEntryName(WMDesktopEntry *e)
{
	const char *n = WMKeyFileLocaleString(e->kf, DE, "Name");

	return n ? n : e->id;
}

const char *WMDesktopEntryGenericName(WMDesktopEntry *e)
{
	return WMKeyFileLocaleString(e->kf, DE, "GenericName");
}

const char *WMDesktopEntryComment(WMDesktopEntry *e)
{
	return WMKeyFileLocaleString(e->kf, DE, "Comment");
}

const char *WMDesktopEntryIcon(WMDesktopEntry *e)
{
	return WMKeyFileLocaleString(e->kf, DE, "Icon");
}

const char *WMDesktopEntryExec(WMDesktopEntry *e)
{
	return WMKeyFileString(e->kf, DE, "Exec");
}

const char *WMDesktopEntryStartupWMClass(WMDesktopEntry *e)
{
	return WMKeyFileString(e->kf, DE, "StartupWMClass");
}

Bool WMDesktopEntryTerminal(WMDesktopEntry *e)
{
	return WMKeyFileBool(e->kf, DE, "Terminal", False);
}

char *const *WMDesktopEntryCategories(WMDesktopEntry *e)
{
	return e->categories ? e->categories : noStrings;
}

char *const *WMDesktopEntryKeywords(WMDesktopEntry *e)
{
	return e->keywords ? e->keywords : noStrings;
}

char *const *WMCurrentDesktops(void)
{
	static char **desktops;

	if (desktops == NULL) {
		const char *env = getenv("XDG_CURRENT_DESKTOP");
		char *copy = wstrdup(env && *env ? env : "Waymaker"), *p;

		for (p = copy; *p; p++)
			if (*p == ':')
				*p = ';';
		desktops = splitList(copy);
		wfree(copy);
	}
	return desktops;
}

/*
 * A directory of the XDG user directories (xdg-user-dirs):
 * XDG_<NAME>_DIR in $XDG_CONFIG_HOME/user-dirs.dirs, "$HOME/..." expanded;
 * $HOME/<Fallback> when it is not there. A new string.
 */
char *WMUserDirectory(const char *name, const char *fallback)
{
	const char *home = getenv("HOME");
	char *path, want[64], line[1024], *result = NULL;
	FILE *f;

	if (home == NULL)
		home = "";
	path = wxdguserdir(WXDGConfig, "user-dirs.dirs");
	snprintf(want, sizeof(want), "XDG_%s_DIR=", name);
	f = fopen(path, "r");
	wfree(path);
	while (f && result == NULL && fgets(line, sizeof(line), f)) {
		char *v = line, *end, *out;

		while (*v == ' ' || *v == '\t')
			v++;
		if (strncmp(v, want, strlen(want)) != 0)
			continue;
		v += strlen(want);
		if (*v == '"')
			v++;
		/* up to the closing quote, what the shell escapes as it is */
		for (end = out = v; *v && *v != '"' && *v != '\n'; *out++ = *v++)
			if (*v == '\\' && v[1] && v[1] != '\n')
				v++;
		*out = 0;
		v = end;
		if (strncmp(v, "$HOME", 5) == 0)
			result = wstrprintf("%s%s", home, v + 5);
		else if (*v == '/')
			result = wstrdup(v);
	}
	if (f)
		fclose(f);
	if (result == NULL)
		result = wstrprintf("%s/%s", home, fallback ? fallback : "");
	return result;
}

static Bool inList(char **list, char *const *names)
{
	int i, j;

	for (i = 0; list && list[i]; i++)
		for (j = 0; names[j]; j++)
			if (strcasecmp(list[i], names[j]) == 0)
				return True;
	return False;
}

/* an executable file, by path or in $PATH */
static Bool findProgram(const char *name)
{
	const char *path = getenv("PATH");
	char *copy, *dir, *save = NULL;
	Bool found = False;

	if (strchr(name, '/'))
		return access(name, X_OK) == 0;
	copy = wstrdup(path && *path ? path : "/usr/local/bin:/usr/bin:/bin");
	for (dir = strtok_r(copy, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
		char *full = wstrconcat(dir, "/");
		char *f2 = wstrconcat(full, (char *)name);

		found = access(f2, X_OK) == 0;
		wfree(full);
		wfree(f2);
	}
	wfree(copy);
	return found;
}

/* an application for this desktop, not deleted (Hidden), its TryExec found: NoDisplay or not */
Bool W_DesktopEntryUsable(WMDesktopEntry *e)
{
	if (e->shown < 0) {
		char **only = WMKeyFileList(e->kf, DE, "OnlyShowIn"), **not = WMKeyFileList(e->kf, DE, "NotShowIn");
		const char *tryExec = WMKeyFileString(e->kf, DE, "TryExec");
		Bool show = strcmp(WMDesktopEntryType(e), "Application") == 0 &&
			!WMKeyFileBool(e->kf, DE, "Hidden", False) && WMDesktopEntryExec(e) != NULL;

		if (show && only && !inList(only, WMCurrentDesktops()))
			show = False;
		if (show && not && inList(not, WMCurrentDesktops()))
			show = False;
		if (show && tryExec && *tryExec && !findProgram(tryExec))
			show = False;
		WMFreeStringList(only);
		WMFreeStringList(not);
		e->shown = show;
	}
	return e->shown != 0;
}

Bool W_DesktopEntryNoDisplay(WMDesktopEntry *e)
{
	return WMKeyFileBool(e->kf, DE, "NoDisplay", False);
}

Bool WMDesktopEntryShouldShow(WMDesktopEntry *e)
{
	return W_DesktopEntryUsable(e) && !W_DesktopEntryNoDisplay(e);
}

/* --- Exec ---------------------------------------------------------------- */

typedef struct {
	char **argv;
	int argc, cap;
} ArgList;

static void addArg(ArgList *a, const char *s, size_t len)
{
	if (a->argc + 2 > a->cap) {
		a->cap = a->cap ? a->cap * 2 : 16;
		a->argv = wrealloc(a->argv, sizeof(char *) * (size_t)a->cap);
	}
	a->argv[a->argc++] = wstrndup(s, len);
	a->argv[a->argc] = NULL;
}

/* splits Exec: spaces separate, "double quotes" group, \ escapes " ` $ \ inside quotes */
static char **splitExec(const char *exec)
{
	ArgList a = { NULL, 0, 0 };
	const char *s = exec;
	char *buf = wmalloc(strlen(exec) + 1);

	while (*s) {
		size_t n = 0;
		Bool any = False;

		while (*s == ' ' || *s == '\t')
			s++;
		while (*s && *s != ' ' && *s != '\t') {
			any = True;
			if (*s == '"') {
				s++;
				while (*s && *s != '"') {
					if (*s == '\\' && s[1] && strchr("\"`$\\", s[1]))
						s++;
					buf[n++] = *s++;
				}
				if (*s == '"')
					s++;
			} else {
				buf[n++] = *s++;
			}
		}
		if (any)
			addArg(&a, buf, n);
	}
	wfree(buf);
	if (a.argv == NULL) {	/* an empty Exec */
		a.argv = wmalloc(sizeof(char *));
		a.argv[0] = NULL;
	}
	return a.argv;
}

char **WMDesktopEntryCommand(WMDesktopEntry *e, char *const *files, int nfiles)
{
	const char *exec = WMDesktopEntryExec(e);
	char **words, **out;
	ArgList a = { NULL, 0, 0 };
	int i, k;

	if (exec == NULL)
		return NULL;
	words = splitExec(exec);
	for (i = 0; words[i]; i++) {
		char *w = words[i];
		size_t len = strlen(w);

		/* a field code alone in its argument expands to zero or more arguments */
		if (len == 2 && w[0] == '%') {
			switch (w[1]) {
			case 'f':
			case 'u':
				if (nfiles > 0)
					addArg(&a, files[0], strlen(files[0]));
				continue;
			case 'F':
			case 'U':
				for (k = 0; k < nfiles; k++)
					addArg(&a, files[k], strlen(files[k]));
				continue;
			case 'i':
				if (WMDesktopEntryIcon(e)) {
					addArg(&a, "--icon", 6);
					addArg(&a, WMDesktopEntryIcon(e), strlen(WMDesktopEntryIcon(e)));
				}
				continue;
			case 'c':
				addArg(&a, WMDesktopEntryName(e), strlen(WMDesktopEntryName(e)));
				continue;
			case 'k':
				addArg(&a, e->path, strlen(e->path));
				continue;
			case 'd': case 'D': case 'n': case 'N': case 'v': case 'm':
				continue;	/* deprecated: removed */
			default:
				break;
			}
		}
		{
			/* codes inside an argument: %% and the single file ones */
			size_t sub = (nfiles > 0 ? strlen(files[0]) : 0) + strlen(WMDesktopEntryName(e));
			char *buf = wmalloc(len + 1 + (len / 2 + 1) * sub);
			size_t n = 0, j;

			for (j = 0; j < len; j++) {
				if (w[j] != '%' || j + 1 == len) {
					buf[n++] = w[j];
					continue;
				}
				j++;
				if (w[j] == '%') {
					buf[n++] = '%';
				} else if ((w[j] == 'f' || w[j] == 'u') && nfiles > 0) {
					strcpy(buf + n, files[0]);
					n += strlen(files[0]);
				} else if (w[j] == 'c') {
					size_t m = strlen(WMDesktopEntryName(e));

					memcpy(buf + n, WMDesktopEntryName(e), m);
					n += m;
				}
			}
			addArg(&a, buf, n);
			wfree(buf);
		}
	}
	WMFreeStringList(words);
	if (a.argv == NULL)
		return NULL;
	out = a.argv;
	return out;
}

/* the directory of the launchers, as the programs started inherit it */
#define OVERRIDES_ENV "WINGS_LAUNCHER_OVERRIDES"

/*
 * A directory of programs that stand in for others of the same name, even
 * when a .desktop file names them by their full path (Exec=/usr/lib/firefox/firefox):
 * a compositor nested in another desktop starts browsers with a profile of
 * their own this way. NULL: none. Kept in the environment: the programs
 * started from here (a terminal opening a link, a file manager) use it too.
 */
void WMSetLauncherOverrides(const char *dir)
{
	if (dir)
		setenv(OVERRIDES_ENV, dir, 1);
	else
		unsetenv(OVERRIDES_ENV);
}

static char *(*launchToken)(void *data);
static void *launchTokenData;

void WMSetLaunchTokenProvider(char *(*provider)(void *data), void *data)
{
	launchToken = provider;
	launchTokenData = data;
}

/* starts argv (taken: freed here), in dir when given, inside the Terminal of the defaults with terminal */
static pid_t spawn(char **argv, const char *dir, Bool terminal)
{
	char **run = argv, *token;
	int pfd[2], status;
	pid_t child, grandchild = -1;

	if (argv == NULL || argv[0] == NULL) {
		WMFreeStringList(argv);
		return -1;
	}
	token = launchToken ? launchToken(launchTokenData) : NULL;
	if (terminal) {
		/* inside the terminal of the person's choice: ... -e command */
		char **t = W_TerminalArgv(True);
		int nt = 0, na = 0, i;

		while (t && t[nt])
			nt++;
		while (argv[na])
			na++;
		run = wmalloc(sizeof(char *) * (size_t)(nt + na + 2));
		for (i = 0; i < nt; i++)
			run[i] = t[i];
		for (i = 0; i < na; i++)
			run[nt + i] = argv[i];
		run[nt + na] = NULL;
		wfree(t);
		wfree(argv);
		argv = run;
	}
	/* double fork: the application is not our child and has its own session */
	if (pipe(pfd) != 0) {
		WMFreeStringList(argv);
		wfree(token);
		return -1;
	}
	child = fork();
	if (child == 0) {
		pid_t g;

		close(pfd[0]);
		setsid();
		g = fork();
		if (g == 0) {
			int fd;

			close(pfd[1]);
			if (dir && *dir && chdir(dir) != 0)
				_exit(127);
			fd = open("/dev/null", O_RDONLY);
			if (fd >= 0) {
				dup2(fd, 0);
				close(fd);
			}
			{
				/* a launcher that blocks signals (a compositor reading them
				 * through a signalfd) must not pass the mask on */
				sigset_t none;

				sigemptyset(&none);
				sigprocmask(SIG_SETMASK, &none, NULL);
			}
			signal(SIGPIPE, SIG_DFL);
			/* its own token, never one this program was started with */
			if (token) {
				setenv("XDG_ACTIVATION_TOKEN", token, 1);
				setenv("DESKTOP_STARTUP_ID", token, 1);
			} else {
				unsetenv("XDG_ACTIVATION_TOKEN");
				unsetenv("DESKTOP_STARTUP_ID");
			}
			execvp(argv[0], argv);
			_exit(127);
		}
		if (write(pfd[1], &g, sizeof(g)) != (ssize_t)sizeof(g))
			_exit(1);
		_exit(0);
	}
	close(pfd[1]);
	if (child > 0) {
		if (read(pfd[0], &grandchild, sizeof(grandchild)) != (ssize_t)sizeof(grandchild))
			grandchild = -1;
		while (waitpid(child, &status, 0) < 0 && errno == EINTR)
			;
	}
	close(pfd[0]);
	WMFreeStringList(argv);
	wfree(token);
	return grandchild;
}

pid_t WMLaunchCommand(char *const *argv, const char *dir, Bool terminal)
{
	char **copy;
	int n = 0, i;

	if (argv == NULL || argv[0] == NULL)
		return -1;
	while (argv[n])
		n++;
	copy = wmalloc(sizeof(char *) * (size_t)(n + 1));
	for (i = 0; i < n; i++)
		copy[i] = wstrdup(argv[i]);
	return spawn(copy, dir, terminal);
}

/* an Exec line split by the quoting rules of the .desktop files (a thumbnailer's too): NULL ended, free with WMFreeStringList */
char **W_SplitExecLine(const char *exec)
{
	return splitExec(exec);
}

/* the terminal of the person's choice on its own, in dir */
pid_t WMLaunchTerminal(const char *dir)
{
	return spawn(W_TerminalArgv(False), dir, False);
}

pid_t WMLaunchDesktopEntry(WMDesktopEntry *e, char *const *files, int nfiles)
{
	char **argv = WMDesktopEntryCommand(e, files, nfiles);

	if (argv == NULL || argv[0] == NULL) {
		WMFreeStringList(argv);
		return -1;
	}
	if (getenv(OVERRIDES_ENV) && *getenv(OVERRIDES_ENV)) {
		const char *base = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
		char *stand = wstrprintf("%s/%s", getenv(OVERRIDES_ENV), base);

		if (access(stand, X_OK) == 0) {
			wfree(argv[0]);
			argv[0] = stand;
		} else {
			wfree(stand);
		}
	}
	return spawn(argv, WMKeyFileString(e->kf, DE, "Path"), WMDesktopEntryTerminal(e));
}

/* ------------------------------------------------------------------ */
/* The installed applications                                         */
/* ------------------------------------------------------------------ */

static WMArray *applications;	/* WMDesktopEntry* */
static char applicationsLanguage[32];	/* the language they were read in (keepLanguage) */
static WMHashTable *byID;	/* id -> entry */
static WMArray *categories;	/* WMAppCategory* */

static void freeEntry(void *e)
{
	WMFreeDesktopEntry(e);
}

static void scanApps(const char *dir, const char *prefix, int depth)
{
	DIR *d;
	struct dirent *de;

	if (depth > 6 || (d = opendir(dir)) == NULL)
		return;
	while ((de = readdir(d)) != NULL) {
		char *path, *id;
		struct stat st;
		size_t len = strlen(de->d_name);

		if (de->d_name[0] == '.')
			continue;
		path = wstrprintf("%s/%s", dir, de->d_name);
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			/* kde/dolphin.desktop has the ID kde-dolphin.desktop */
			char *sub = wstrprintf("%s%s-", prefix, de->d_name);

			scanApps(path, sub, depth + 1);
			wfree(sub);
		} else if (len > 8 && strcmp(de->d_name + len - 8, ".desktop") == 0) {
			id = wstrprintf("%s%s", prefix, de->d_name);
			if (WMHashGet(byID, id) == NULL) {	/* the first directory wins */
				WMDesktopEntry *e = WMReadDesktopEntry(path, id);

				if (e) {
					WMAddToArray(applications, e);
					WMHashInsert(byID, e->id, e);
				}
			}
			wfree(id);
		}
		wfree(path);
	}
	closedir(d);
}

static void freeCategories(void)
{
	int i;

	if (categories == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(categories); i++) {
		WMAppCategory *c = WMGetFromArray(categories, i);

		WMFreeArray(c->entries);
		wfree((char *)c->name);
		wfree((char *)c->icon);
		wfree(c);
	}
	WMFreeArray(categories);
	categories = NULL;
}

void WMRescanApplications(void)
{
	WMArray *dirs = wxdgsearchpath(WXDGData, "applications");
	int i;

	freeCategories();
	if (byID)
		WMFreeHashTable(byID);	/* its keys belong to the entries */
	if (applications)
		WMFreeArray(applications);
	applications = WMCreateArrayWithDestructor(128, freeEntry);
	wstrlcpy(applicationsLanguage, WMGetLanguage(), sizeof(applicationsLanguage));
	byID = WMCreateHashTable(WMStringPointerHashCallbacks);
	/* the user's first: an entry hides those of the same ID after it */
	for (i = 0; i < (int)WMGetArrayItemCount(dirs); i++)
		scanApps(WMGetFromArray(dirs, i), "", 0);
	WMFreeArray(dirs);
}

WMArray *WMGetApplications(void)
{
	/* read in another language: their names in this one */
	if (applications == NULL || strcmp(applicationsLanguage, WMGetLanguage()) != 0)
		WMRescanApplications();
	return applications;
}

WMDesktopEntry *WMFindApplication(const char *name)
{
	WMArray *all = WMGetApplications();
	WMDesktopEntry *e;
	char *id;
	int i;

	if (name == NULL || *name == 0)
		return NULL;
	if ((e = WMHashGet(byID, name)) != NULL)
		return e;
	id = wstrprintf("%s.desktop", name);
	e = WMHashGet(byID, id);
	wfree(id);
	if (e)
		return e;
	/* StartupWMClass, then an ID that ends in the name (org.gnome.Nautilus for nautilus) */
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		WMDesktopEntry *c = WMGetFromArray(all, i);
		const char *wmClass = WMDesktopEntryStartupWMClass(c);

		if (wmClass && strcasecmp(wmClass, name) == 0)
			return c;
	}
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		WMDesktopEntry *c = WMGetFromArray(all, i);
		size_t n = strlen(c->id) - 8, m = strlen(name);

		if (n > m && c->id[n - m - 1] == '.' && strncasecmp(c->id + n - m, name, m) == 0)
			return c;
	}
	return NULL;
}

/* --- the applications menu ------------------------------------------- */

/* the main categories of the Desktop Menu Specification and their .directory files;
 * unless: an entry that names that category too is not in this one (as
 * <Not><Category> in the default applications.menu) */
static const struct {
	const char *category, *directory, *icon, *name, *unless;
} mainCategories[] = {
	{ "AudioVideo", "AudioVideo.directory", "applications-multimedia", N_("Sound & Video"), NULL },
	{ "Development", "Development.directory", "applications-development", N_("Programming"), NULL },
	{ "Education", "Education.directory", "applications-science", N_("Education"), NULL },
	{ "Game", "Game.directory", "applications-games", N_("Games"), NULL },
	{ "Graphics", "Graphics.directory", "applications-graphics", N_("Graphics"), NULL },
	{ "Network", "Network.directory", "applications-internet", N_("Internet"), NULL },
	{ "Office", "Office.directory", "applications-office", N_("Office"), NULL },
	{ "Science", "Science.directory", "applications-science", N_("Science"), NULL },
	{ "Settings", "X-GNOME-SystemSettings.directory", "preferences-system", N_("Settings"), NULL },
	{ "System", "System-Tools.directory", "applications-system", N_("System"), "Settings" },
	{ "Utility", "Utility.directory", "applications-utilities", N_("Accessories"), NULL },
	{ "Other", "X-GNOME-Other.directory", "applications-other", N_("Other"), NULL },
};

#define N_MAIN (int)(sizeof(mainCategories) / sizeof(mainCategories[0]))

static Bool namesCategory(char *const *c, const char *category)
{
	int j;

	for (j = 0; c[j]; j++)
		if (strcmp(c[j], category) == 0)
			return True;
	return False;
}

/* an icon of the theme (or a file) that can be found */
Bool W_IconExists(const char *name)
{
	char *file = name && *name ? WMFindIconFile(name, 16, 1) : NULL;
	Bool found = file != NULL;

	wfree(file);
	return found;
}

/* the name and icon of a .directory file in the desktop-directories folders of the data folders */
static void directoryInfo(const char *file, char **name, char **icon)
{
	char *rel = wstrconcat("desktop-directories/", file), *path = wxdgfindfile(WXDGData, rel);
	WMKeyFile *kf = path ? WMReadKeyFile(path) : NULL;

	wfree(rel);
	wfree(path);
	if (kf) {
		const char *n = WMKeyFileLocaleString(kf, DE, "Name"), *i = WMKeyFileString(kf, DE, "Icon");

		if (n)
			*name = wstrdup(n);
		if (i)
			*icon = wstrdup(i);
		WMFreeKeyFile(kf);
	}
}

/* compares names as people read them: case and the common accents ignored */
static unsigned foldChar(unsigned c)
{
	static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

	if (c >= 0xC0 && c <= 0xFF)
		c = (unsigned char)latin1[c - 0xC0];
	return c < 0x80 && c >= 'A' && c <= 'Z' ? c + 32 : c;
}

int W_CompareNames(const char *a, const char *b)
{
	while (*a && *b) {
		unsigned ca, cb;
		int na = wutf8_decode(a, strlen(a), &ca), nb = wutf8_decode(b, strlen(b), &cb);

		if (na <= 0 || nb <= 0)
			break;
		ca = foldChar(ca);
		cb = foldChar(cb);
		if (ca != cb)
			return ca < cb ? -1 : 1;
		a += na;
		b += nb;
	}
	return (unsigned char)*a - (unsigned char)*b;
}

static int compareEntries(const void *a, const void *b)
{
	return W_CompareNames(WMDesktopEntryName(*(WMDesktopEntry *const *)a),
			    WMDesktopEntryName(*(WMDesktopEntry *const *)b));
}

WMArray *WMGetApplicationCategories(void)
{
	WMArray *all;
	WMAppCategory *cats[N_MAIN];
	int i, k;

	if (categories)
		return categories;
	all = WMGetApplications();
	for (k = 0; k < N_MAIN; k++) {
		char *name = NULL, *icon = NULL;

		cats[k] = wmalloc(sizeof(WMAppCategory));
		cats[k]->category = mainCategories[k].category;
		directoryInfo(mainCategories[k].directory, &name, &icon);
		cats[k]->name = name ? name : wstrdup(_(mainCategories[k].name));
		/* the .directory's icon may be missing from the theme (gnome-settings in
		 * Adwaita): the usual one of the category then, else a generic one */
		if (icon && !W_IconExists(icon)) {
			wfree(icon);
			icon = NULL;
		}
		if (icon == NULL && !W_IconExists(mainCategories[k].icon))
			icon = wstrdup("applications-other");
		cats[k]->icon = icon ? icon : wstrdup(mainCategories[k].icon);
		cats[k]->entries = WMCreateArray(16);
	}
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		WMDesktopEntry *e = WMGetFromArray(all, i);
		char *const *c = WMDesktopEntryCategories(e);
		Bool placed = False;

		if (!WMDesktopEntryShouldShow(e))
			continue;
		/* in every main category it names, as the default applications.menu does */
		for (k = 0; k < N_MAIN - 1; k++)
			if (namesCategory(c, mainCategories[k].category) &&
			    !(mainCategories[k].unless && namesCategory(c, mainCategories[k].unless))) {
				WMAddToArray(cats[k]->entries, e);
				placed = True;
			}
		if (!placed)
			WMAddToArray(cats[N_MAIN - 1]->entries, e);
	}
	categories = WMCreateArray(N_MAIN);
	for (k = 0; k < N_MAIN; k++) {
		if (WMGetArrayItemCount(cats[k]->entries) == 0) {
			WMFreeArray(cats[k]->entries);
			wfree((char *)cats[k]->name);
			wfree((char *)cats[k]->icon);
			wfree(cats[k]);
			continue;
		}
		WMSortArray(cats[k]->entries, compareEntries);
		WMAddToArray(categories, cats[k]);
	}
	return categories;
}

/* the name and icon of a main category's .directory file, for when it is not installed */
Bool W_DirectoryFallback(const char *file, const char **name, const char **icon)
{
	int k;

	for (k = 0; k < N_MAIN; k++)
		/* Settings.directory: the built-in menu's (GNOME's own is NoDisplay) */
		if (file && (strcmp(file, mainCategories[k].directory) == 0 ||
			     (strcmp(file, "Settings.directory") == 0 && strcmp(mainCategories[k].category, "Settings") == 0))) {
			*name = _(mainCategories[k].name);
			*icon = mainCategories[k].icon;
			return True;
		}
	return False;
}
