/*
 * userdirs.c -- the person's folders (Documents, Downloads...) in their language
 *
 * The folders of xdg-user-dirs, as its files have them: which there are and
 * their names in English come from user-dirs.defaults (XDG_CONFIG_HOME and
 * XDG_CONFIG_DIRS), their names in a language from the translations
 * installed with it (xdg-user-dirs.mo in the locale folders of
 * XDG_DATA_HOME and XDG_DATA_DIRS), else from those of libwings. Where they
 * are is written in user-dirs.dirs, the language they are named in in
 * user-dirs.locale; enabled=False in user-dirs.conf leaves all alone.
 * No program of xdg-user-dirs is run, and none is needed.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* realpath */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wctype.h>

extern const WMCatalog W_LibwingsCatalogs[];

/* what xdg-user-dirs has when no user-dirs.defaults is installed */
static const struct {
	const char *key, *name;
} builtin[] = {
	{ "DESKTOP", N_("Desktop") }, { "DOWNLOAD", N_("Downloads") }, { "TEMPLATES", N_("Templates") },
	{ "PUBLICSHARE", N_("Public") }, { "DOCUMENTS", N_("Documents") }, { "MUSIC", N_("Music") },
	{ "PICTURES", N_("Pictures") }, { "VIDEOS", N_("Videos") }, { NULL, NULL }
};

typedef struct {
	char *key, *name;	/* "DOCUMENTS", "Documents" (from the home, in English) */
} Folder;

static void freeFolder(void *data)
{
	Folder *f = data;

	wfree(f->key);
	wfree(f->name);
	wfree(f);
}

static void freeRename(void *data)
{
	WMUserDirectoryRename *r = data;

	wfree(r->from);
	wfree(r->to);
	wfree(r);
}

/* a line of "key=value" split, blanks and comments aside; False when it is none */
static Bool splitLine(char *line, char **key, char **value)
{
	char *eq, *end;

	line[strcspn(line, "\r\n")] = 0;
	while (*line == ' ' || *line == '\t')
		line++;
	if (*line == '#' || (eq = strchr(line, '=')) == NULL)
		return False;
	for (end = eq; end > line && (end[-1] == ' ' || end[-1] == '\t'); end--)
		;
	*end = 0;
	for (eq++; *eq == ' ' || *eq == '\t'; eq++)
		;
	for (end = eq + strlen(eq); end > eq && (end[-1] == ' ' || end[-1] == '\t'); end--)
		;
	*end = 0;
	*key = line;
	*value = eq;
	return *line != 0;
}

static FILE *openConfig(const char *rel)
{
	char *path = wxdgfindfile(WXDGConfig, rel);
	FILE *f = path ? fopen(path, "r") : NULL;

	wfree(path);
	return f;
}

/* enabled in user-dirs.conf (yes when it does not say) */
static Bool enabled(void)
{
	FILE *f = openConfig("user-dirs.conf");
	char line[1024], *key, *value;
	Bool on = True;

	while (f && fgets(line, sizeof(line), f))
		if (splitLine(line, &key, &value) && strcmp(key, "enabled") == 0)
			on = strcasecmp(value, "false") != 0 && strcmp(value, "0") != 0;
	if (f)
		fclose(f);
	return on;
}

static void addFolder(WMArray *all, const char *key, const char *name)
{
	Folder *f = wmalloc(sizeof(Folder));

	f->key = wstrdup(key);
	f->name = wstrdup(name);
	WMAddToArray(all, f);
}

static WMArray *folders(void)
{
	WMArray *all = WMCreateArrayWithDestructor(8, freeFolder);
	FILE *f = openConfig("user-dirs.defaults");
	char line[1024], *key, *value;
	int i;

	while (f && fgets(line, sizeof(line), f))
		if (splitLine(line, &key, &value) && *value && *value != '/' && strstr(value, "..") == NULL)
			addFolder(all, key, value);
	for (i = 0; f == NULL && builtin[i].key; i++)
		addFolder(all, builtin[i].key, builtin[i].name);
	if (f)
		fclose(f);
	return all;
}

/* --- the names in a language ----------------------------------------------------- */

/* "pt_BR.UTF-8" as "pt_BR"; English, C and POSIX as "" */
static void plain(const char *locale, char *out, size_t size)
{
	size_t n = strcspn(locale, ".@\r\n");

	snprintf(out, size, "%.*s", (int)n, locale);
	if (strcmp(out, "C") == 0 || strcmp(out, "POSIX") == 0 || strcmp(out, "en") == 0 || strncmp(out, "en_", 3) == 0)
		out[0] = 0;
}

static unsigned long word(const unsigned char *p, Bool big)
{
	return big ? (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3] :
		     (unsigned long)p[3] << 24 | (unsigned long)p[2] << 16 | (unsigned long)p[1] << 8 | p[0];
}

/* the text of a .mo file at path for msgid: new, NULL when it has none */
static char *fromMo(const char *path, const char *msgid)
{
	FILE *f = fopen(path, "rb");
	unsigned char *d = NULL;
	char *found = NULL;
	long size = 0;
	unsigned long n, from, to, i, len, at, want = strlen(msgid), total;
	Bool big;

	if (f == NULL)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) >= 28 && size < 4 * 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0) {
		d = wmalloc((size_t)size);
		if (fread(d, 1, (size_t)size, f) != (size_t)size) {
			wfree(d);
			d = NULL;
		}
	}
	fclose(f);
	if (d == NULL)
		return NULL;
	total = (unsigned long)size;
	big = word(d, True) == 0x950412deUL;
	if (big || word(d, False) == 0x950412deUL) {
		n = word(d + 8, big);
		from = word(d + 12, big);
		to = word(d + 16, big);
		for (i = 0; i < n && found == NULL && from <= total && to <= total && (i + 1) * 8 <= total - from &&
		     (i + 1) * 8 <= total - to; i++) {
			len = word(d + from + i * 8, big);
			at = word(d + from + i * 8 + 4, big);
			if (len != want || at > total || len > total - at || memcmp(d + at, msgid, want) != 0)
				continue;
			len = word(d + to + i * 8, big);
			at = word(d + to + i * 8 + 4, big);
			if (len > 0 && at <= total && len <= total - at)
				found = wstrndup((const char *)d + at, len);
		}
	}
	wfree(d);
	return found;
}

static char *installedText(const char *lang, const char *msgid)
{
	WMArray *dirs = wxdgsearchpath(WXDGData, "locale");
	char *found = NULL;
	int i;

	for (i = 0; found == NULL && i < (int)WMGetArrayItemCount(dirs); i++) {
		char *path = wstrprintf("%s/%s/LC_MESSAGES/xdg-user-dirs.mo", (char *)WMGetFromArray(dirs, i), lang);

		found = fromMo(path, msgid);
		wfree(path);
	}
	WMFreeArray(dirs);
	return found;
}

/* the first letter in capitals (the translations are in small letters): new */
static char *capitalized(const char *text)
{
	locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
	unsigned cp = 0;
	char buf[8];
	int n = wutf8_decode(text, strlen(text), &cp), m;
	char *out;

	if (n <= 0) {
		out = wstrdup(text);
	} else {
		if (utf8)
			cp = (unsigned)towupper_l((wint_t)cp, utf8);
		else if (cp >= 'a' && cp <= 'z')
			cp -= 'a' - 'A';
		m = wutf8_encode(cp, buf);
		buf[WMAX(0, m)] = 0;
		out = wstrprintf("%s%s", buf, text + n);
	}
	if (utf8)
		freelocale(utf8);
	return out;
}

/* one element of a folder's name in lang: new */
static char *elementIn(const char *lang, const char *name)
{
	char *small = wstrdup(name), *text = NULL, *out, base[32], *langs[2];
	const WMCatalog *c;
	int i, k;

	if (*lang == 0) {
		wfree(small);
		return wstrdup(name);
	}
	for (i = 0; small[i]; i++)
		if (small[i] >= 'A' && small[i] <= 'Z')
			small[i] += 'a' - 'A';
	snprintf(base, sizeof(base), "%.*s", (int)strcspn(lang, "_"), lang);
	langs[0] = (char *)lang;
	langs[1] = base;
	for (i = 0; i < 2 && text == NULL; i++) {
		text = installedText(langs[i], name);	/* as older ones have them, then in small letters */
		if (text == NULL)
			text = installedText(langs[i], small);
	}
	for (i = 0; i < 2 && text == NULL; i++)
		for (c = W_LibwingsCatalogs; c->language && text == NULL; c++)
			if (i == 0 ? strcmp(c->language, lang) == 0 :
			    strncmp(c->language, base, strlen(base)) == 0 && strchr("_", c->language[strlen(base)]))
				for (k = 0; k < c->count; k++)
					if (strcmp(c->strings[2 * k], name) == 0 && *c->strings[2 * k + 1])
						text = wstrdup(c->strings[2 * k + 1]);
	wfree(small);
	if (text == NULL || strchr(text, '/')) {
		wfree(text);
		return wstrdup(name);
	}
	out = capitalized(text);
	wfree(text);
	return out;
}

/* the folder in lang, its whole path: new */
static char *pathIn(const char *lang, const char *name)
{
	char *path = wstrdup(wgethomedir()), *copy = wstrdup(name), *part, *save = NULL;

	for (part = strtok_r(copy, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
		char *text = elementIn(lang, part), *next = wstrprintf("%s/%s", path, text);

		wfree(text);
		wfree(path);
		path = next;
	}
	wfree(copy);
	return path;
}

/* --- the files --------------------------------------------------------------------- */

/* written beside and put in its place, where it really is when it is a link */
static Bool writeWhole(const char *path, const char *text)
{
	char real[PATH_MAX], *slash;
	char *target = wstrdup(realpath(path, real) ? real : path), *tmp = wstrprintf("%s.%ld", target, (long)getpid());
	FILE *f;
	Bool ok;

	if ((slash = strrchr(target, '/')) != NULL) {
		*slash = 0;
		wmkdirhier(target);
		*slash = '/';
	}
	f = fopen(tmp, "w");
	ok = f != NULL && fputs(text, f) >= 0;
	if (f && fclose(f) != 0)
		ok = False;
	ok = ok && rename(tmp, target) == 0;
	if (!ok)
		unlink(tmp);
	wfree(tmp);
	wfree(target);
	return ok;
}

void WMKeepUserDirectoryNames(void)
{
	char *path = wxdguserdir(WXDGConfig, "user-dirs.locale");
	const char *lang = WMGetLanguage();

	writeWhole(path, *lang ? lang : "en_US");
	wfree(path);
}

/* a path as user-dirs.dirs has it: "$HOME/...", what the shell reads escaped. New */
static char *quoted(const char *path)
{
	const char *home = wgethomedir();
	size_t n = strlen(home);
	char *out = wmalloc(strlen(path) * 2 + 8), *o = out;

	if (strncmp(path, home, n) == 0 && (path[n] == '/' || path[n] == 0)) {
		strcpy(o, "$HOME");
		o += 5;
		path += n;
		if (*path == 0)
			*o++ = '/';
	}
	for (; *path; path++) {
		if (strchr("$`\\\"", *path))
			*o++ = '\\';
		*o++ = *path;
	}
	*o = 0;
	return out;
}

static char *appended(char *text, const char *more)
{
	char *out = wstrconcat(text, more);

	wfree(text);
	return out;
}

Bool WMSetUpUserDirectories(void)
{
	char *file = wxdguserdir(WXDGConfig, "user-dirs.dirs"), *text;
	WMArray *all;
	Folder *f;
	WMArrayIterator iter;
	Bool ok;

	if (access(file, F_OK) == 0 || !enabled()) {
		wfree(file);
		return False;
	}
	text = wstrdup("# The folders of the person (xdg-user-dirs): XDG_xxx_DIR=\"$HOME/yyy\" or \"/yyy\"\n");
	all = folders();
	WM_ITERATE_ARRAY(all, f, iter) {
		char *path = pathIn(WMGetLanguage(), f->name), *q, *line;

		if (!wmkdirhier(path)) {
			wfree(path);
			path = wstrdup(wgethomedir());	/* the specification: not used */
		}
		q = quoted(path);
		line = wstrprintf("XDG_%s_DIR=\"%s\"\n", f->key, q);
		text = appended(text, line);
		wfree(line);
		wfree(q);
		wfree(path);
	}
	WMFreeArray(all);
	ok = writeWhole(file, text);
	if (ok)
		WMKeepUserDirectoryNames();
	wfree(text);
	wfree(file);
	return ok;
}

/* --- another language ---------------------------------------------------------------- */

static int shorterFirst(const void *a, const void *b)
{
	const WMUserDirectoryRename *x = *(WMUserDirectoryRename *const *)a, *y = *(WMUserDirectoryRename *const *)b;

	return (int)strlen(x->from) - (int)strlen(y->from);
}

/* only those with the name the language before gave them: one chosen by the person stays */
WMArray *WMUserDirectoryRenames(void)
{
	char *file = wxdguserdir(WXDGConfig, "user-dirs.locale"), line[64] = "", before[32], now[32];
	FILE *in = fopen(file, "r");
	WMArray *all, *out;
	Folder *f;
	WMArrayIterator iter;
	Bool known;

	wfree(file);
	known = in && fgets(line, sizeof(line), in);
	if (in)
		fclose(in);
	if (!enabled())
		return NULL;
	plain(line, before, sizeof(before));
	plain(WMGetLanguage(), now, sizeof(now));
	if (!known || strcmp(before, now) == 0)
		return NULL;
	out = WMCreateArrayWithDestructor(8, freeRename);
	all = folders();
	WM_ITERATE_ARRAY(all, f, iter) {
		char *path = WMUserDirectory(f->key, NULL), *was = pathIn(before, f->name), *will = pathIn(now, f->name);

		if (strcmp(path, was) == 0 && strcmp(was, will) != 0) {
			WMUserDirectoryRename *r = wmalloc(sizeof(WMUserDirectoryRename));

			r->from = wstrdup(was);
			r->to = wstrdup(will);
			WMAddToArray(out, r);
		}
		wfree(path);
		wfree(was);
		wfree(will);
	}
	WMFreeArray(all);
	if (WMGetArrayItemCount(out) == 0) {
		WMFreeArray(out);
		WMKeepUserDirectoryNames();	/* nothing changes in this language */
		return NULL;
	}
	WMSortArray(out, shorterFirst);	/* a folder before those inside it */
	return out;
}

/* path inside from (or from itself) as it is inside to: new, NULL when it is elsewhere */
static char *moved(const char *path, const char *from, const char *to)
{
	size_t n = strlen(from);

	if (strncmp(path, from, n) != 0 || (path[n] != '/' && path[n] != 0))
		return NULL;
	return wstrconcat(to, path + n);
}

/* renamed on the disk: nothing is merged and nothing lost */
static Bool renameFolder(const char *from, const char *to)
{
	struct stat st;
	char *dir = wstrdup(to), *slash = strrchr(dir, '/');

	if (slash && slash != dir) {
		*slash = 0;
		wmkdirhier(dir);
	}
	wfree(dir);
	if (lstat(from, &st) != 0)
		return errno == ENOENT && wmkdirhier(to);
	if (lstat(to, &st) == 0 && !S_ISDIR(st.st_mode))
		return False;	/* a file or a link has the name: never replaced */
	if (rename(from, to) == 0)
		return True;	/* (an empty folder of that name gives its place) */
	/* both there, the old one with nothing in it: the other is the one */
	return (errno == ENOTEMPTY || errno == EEXIST) && rmdir(from) == 0;
}

/* user-dirs.dirs with every path renamed, the rest of it as it was */
static Bool rewriteDirs(WMArray *done)
{
	char *file = wxdguserdir(WXDGConfig, "user-dirs.dirs"), *text = wstrdup(""), line[PATH_MAX + 256];
	FILE *in = fopen(file, "r");
	Bool ok;

	while (in && fgets(line, sizeof(line), in)) {
		char key[64] = "", *path = NULL, *copy = wstrdup(line), *k, *v;
		WMUserDirectoryRename *r;
		WMArrayIterator iter;
		Bool changed = False;

		if (splitLine(copy, &k, &v) && strncmp(k, "XDG_", 4) == 0 && strlen(k) > 8 &&
		    strcmp(k + strlen(k) - 4, "_DIR") == 0) {
			snprintf(key, sizeof(key), "%.*s", (int)(strlen(k) - 8), k + 4);
			path = WMUserDirectory(key, NULL);
		}
		wfree(copy);
		if (path)
			WM_ITERATE_ARRAY(done, r, iter) {
				char *now = moved(path, r->from, r->to);

				if (now) {
					wfree(path);
					path = now;
					changed = True;
				}
			}
		if (changed) {
			char *q = quoted(path), *l = wstrprintf("XDG_%s_DIR=\"%s\"\n", key, q);

			text = appended(text, l);
			wfree(l);
			wfree(q);
		} else {
			text = appended(text, line);
		}
		wfree(path);
	}
	ok = in != NULL && !ferror(in);
	if (in)
		fclose(in);
	ok = ok && writeWhole(file, text);
	wfree(text);
	wfree(file);
	return ok;
}

WMArray *WMRenameUserDirectories(WMArray *renames)
{
	WMArray *done = WMCreateArray(8), *failed = WMCreateArray(4);
	int i, j, n = (int)WMGetArrayItemCount(renames);

	for (i = 0; i < n; i++) {
		WMUserDirectoryRename *r = WMGetFromArray(renames, i), *other;

		if (!renameFolder(r->from, r->to)) {
			WMAddToArray(failed, r);
			continue;
		}
		WMAddToArray(done, r);
		/* those inside it went with it */
		for (j = i + 1; j < n; j++) {
			char *now;

			other = WMGetFromArray(renames, j);
			if ((now = moved(other->from, r->from, r->to)) != NULL) {
				wfree(other->from);
				other->from = now;
			}
		}
	}
	if (WMGetArrayItemCount(done) > 0 && !rewriteDirs(done)) {
		/* what could not be written did not happen: the folders back */
		for (i = (int)WMGetArrayItemCount(done) - 1; i >= 0; i--) {
			WMUserDirectoryRename *r = WMGetFromArray(done, i);

			rename(r->to, r->from);
			WMAddToArray(failed, r);
		}
		WMEmptyArray(done);
	}
	if (WMGetArrayItemCount(done) > 0)
		W_BookmarksMoved(done);
	WMFreeArray(done);
	WMKeepUserDirectoryNames();
	return failed;
}
