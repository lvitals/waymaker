/*
 * project.c -- a project's variables: what wmkeys knows of it, its files read, values in the keyring
 *
 * A project's programs read their variables from files (.env, or any
 * other name): addresses, API keys, passwords. wmkeys never writes in a
 * project: what it knows of one is its own, kept in
 * $XDG_CONFIG_HOME/wmkeys/projects, each project by its folder:
 *
 *   {
 *     "/home/me/work/gcdm-api" = {
 *       Project = "gcdm-api";                the name in the keyring (else the folder's)
 *       Files = (".env");                    read in this order (else .env)
 *       Secrets = ("DB_PASS", "*_SECRET");   names or patterns (else every value)
 *       Environments = {                     each its own files, secrets and values
 *         dev = { Files = (".env.dev"); };   (else .env.NAME; the secrets above)
 *       };
 *     };
 *   }
 *
 * A command run in the folder (or under it) is of that project. Its
 * files are only read: the values of the secrets go to the keyring
 * (sealed items: the project, "project/environment" for an environment,
 * and the name). "wmkeys run" gives a command all of them in its
 * environment once the person allows it on the screen; the readers of
 * .env files keep what the environment already has, so the person may
 * take the values out of the files when they want: the command still
 * gets them.
 *
 * Values that name others (${X}, $X) are not taken: they hold no
 * secret, and the program that reads the file makes them.
 *
 * A file is parsed as the dotenv readers do: "export " allowed before a
 * name, a value plain (ended by " #" or the line's end), in double quotes
 * (\n \" \\ read; over several lines) or in single quotes (as written;
 * over several lines).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "gui.h"

#include <fnmatch.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONFIG_SUB "wmkeys/projects"
#define DEFAULT_FILE ".env"
#define MAX_ENV_FILE (1u << 20)

typedef struct {
	char *name;
	char *value;
} EnvVar;

struct EnvFile {
	WMArray *vars;	/* EnvVar*, in the file's order */
};

struct Project {
	char *root;	/* its folder */
	char *configPath;	/* wmkeys' own file of the projects */
	WMPropList *all;	/* what it says of every project */
	WMPropList *entry;	/* of this one (in all once saved) */
	Bool known;	/* it was in it */
	char *env;	/* the environment chosen, NULL: none */
};

static void wipeBytes(void *p, size_t n)
{
	volatile unsigned char *b = p;

	while (b && n--)
		*b++ = 0;
}

static void wipeText(char *s)
{
	if (s) {
		wipeBytes(s, strlen(s));
		wfree(s);
	}
}

/* --- what wmkeys knows of the projects ------------------------------------------------------- */

Project *project_find(const char *from, const char *env)
{
	Project *p = wmalloc(sizeof(Project));
	char *dir = realpath(from ? from : ".", NULL);
	WMPropList *keys;
	const char *found = NULL;
	size_t best = 0;
	int i;

	p->root = wstrdup(dir ? dir : from ? from : ".");
	free(dir);
	p->configPath = wxdguserdir(WXDGConfig, CONFIG_SUB);
	p->all = p->configPath ? WMReadPropListFromFile(p->configPath) : NULL;
	if (p->all == NULL || !WMIsPLDictionary(p->all)) {
		if (p->all)
			WMReleasePropList(p->all);
		p->all = WMCreatePLDictionary(NULL, NULL);
	}
	/* the deepest project the folder is in */
	keys = WMGetPLDictionaryKeys(p->all);
	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		const char *folder = WMGetFromPLString(WMGetFromPLArray(keys, i));
		size_t n = strlen(folder);

		if (n > best && strncmp(p->root, folder, n) == 0 && (p->root[n] == 0 || p->root[n] == '/') &&
		    WMIsPLDictionary(pl_get(p->all, folder))) {
			best = n;
			found = folder;
		}
	}
	if (found) {
		p->known = True;
		p->entry = WMRetainPropList(pl_get(p->all, found));
		wfree(p->root);
		p->root = wstrdup(found);
	} else {
		p->entry = WMCreatePLDictionary(NULL, NULL);
	}
	WMReleasePropList(keys);
	p->env = env && *env ? wstrdup(env) : NULL;
	return p;
}

void project_free(Project *p)
{
	if (p == NULL)
		return;
	WMReleasePropList(p->entry);
	WMReleasePropList(p->all);
	wfree(p->root);
	wfree(p->configPath);
	wfree(p->env);
	wfree(p);
}

const char *project_root(Project *p)
{
	return p->root;
}

Bool project_known(Project *p)
{
	return p->known;
}

/* the environment's own dictionary (made when asked to), NULL: none, or no environment chosen */
static WMPropList *envDict(Project *p, Bool make)
{
	WMPropList *all = pl_get(p->entry, "Environments"), *d;

	if (p->env == NULL)
		return NULL;
	if (all == NULL || !WMIsPLDictionary(all)) {
		if (!make)
			return NULL;
		pl_put(p->entry, "Environments", WMCreatePLDictionary(NULL, NULL));
		all = pl_get(p->entry, "Environments");
	}
	d = pl_get(all, p->env);
	if ((d == NULL || !WMIsPLDictionary(d)) && make) {
		pl_put(all, p->env, WMCreatePLDictionary(NULL, NULL));
		d = pl_get(all, p->env);
	}
	return d && WMIsPLDictionary(d) ? d : NULL;
}

char *project_name(Project *p)
{
	const char *name = pl_get_str(p->entry, "Project");
	const char *base = strrchr(p->root, '/');

	base = base && base[1] ? base + 1 : p->root;
	if (name == NULL || *name == 0)
		name = base;
	return p->env ? wstrprintf("%s/%s", name, p->env) : wstrdup(name);
}

void project_set_name(Project *p, const char *name)
{
	pl_put_str(p->entry, "Project", name);
}

/* an array of strings, NULL when it is not one */
static WMPropList *strings(WMPropList *a)
{
	int i;

	if (a == NULL || !WMIsPLArray(a))
		return NULL;
	for (i = 0; i < WMGetPropListItemCount(a); i++)
		if (!WMIsPLString(WMGetFromPLArray(a, i)))
			return NULL;
	return a;
}

WMPropList *project_files(Project *p)
{
	WMPropList *files = p->env ? strings(pl_get(envDict(p, False), "Files")) : strings(pl_get(p->entry, "Files"));
	WMPropList *out, *one;
	char *name;

	if (files)
		return WMDeepCopyPropList(files);
	name = p->env ? wstrprintf("%s.%s", DEFAULT_FILE, p->env) : wstrdup(DEFAULT_FILE);
	one = pl_str(name);
	out = WMCreatePLArray(one, NULL);
	WMReleasePropList(one);
	wfree(name);
	return out;
}

void project_set_files(Project *p, WMPropList *files)
{
	WMPropList *in = p->env ? envDict(p, True) : p->entry;

	pl_put(in, "Files", WMDeepCopyPropList(files));
}

char *project_file_path(Project *p, const char *file)
{
	return *file == '/' ? wstrdup(file) : wstrprintf("%s/%s", p->root, file);
}

/* a file given on the command line, as the project names it: from its folder when under it (new) */
char *project_file_name(Project *p, const char *path)
{
	char cwd[PATH_MAX], *abs;
	const char *rel = path;
	size_t n = strlen(p->root);

	if (*path == '/') {
		abs = wstrdup(path);
	} else {
		while (strncmp(rel, "./", 2) == 0)
			rel += 2;
		abs = wstrprintf("%s/%s", getcwd(cwd, sizeof(cwd)) ? cwd : ".", rel);
	}
	if (strncmp(abs, p->root, n) == 0 && abs[n] == '/') {
		char *out = wstrdup(abs + n + 1);

		wfree(abs);
		return out;
	}
	return abs;
}

/* the secrets' names or patterns in effect: the environment's, else the project's; NULL: every value */
static WMPropList *secretsList(Project *p)
{
	WMPropList *own = strings(pl_get(envDict(p, False), "Secrets"));

	return own ? own : strings(pl_get(p->entry, "Secrets"));
}

Bool project_is_secret(Project *p, const char *name)
{
	WMPropList *list = p ? secretsList(p) : NULL;
	int i;

	if (list == NULL)
		return True;
	for (i = 0; i < WMGetPropListItemCount(list); i++)
		if (fnmatch(WMGetFromPLString(WMGetFromPLArray(list, i)), name, 0) == 0)
			return True;
	return False;
}

void project_add_secret(Project *p, const char *pattern)
{
	WMPropList *in = p->env ? envDict(p, True) : p->entry, *list = strings(pl_get(in, "Secrets")), *s;
	int i;

	if (list == NULL) {
		pl_put(in, "Secrets", WMCreatePLArray(NULL));
		list = pl_get(in, "Secrets");
	}
	for (i = 0; i < WMGetPropListItemCount(list); i++)
		if (strcmp(WMGetFromPLString(WMGetFromPLArray(list, i)), pattern) == 0)
			return;
	s = pl_str(pattern);
	WMAddToPLArray(list, s);
	WMReleasePropList(s);
}

/* a name kept by hand: added to the secrets when they are a list that does not have it */
void project_keep_secret(Project *p, const char *name)
{
	if (secretsList(p) && !project_is_secret(p, name))
		project_add_secret(p, name);
}

Bool project_save(Project *p, char **why)
{
	char *dir, *slash;

	if (p->configPath == NULL) {
		*why = wstrdup(_("no folder for the configuration (HOME)"));
		return False;
	}
	if (!p->known) {
		pl_put(p->all, p->root, WMRetainPropList(p->entry));
		p->known = True;
	}
	dir = wstrdup(p->configPath);
	if ((slash = strrchr(dir, '/')) != NULL) {
		*slash = 0;
		wmkdirhier(dir);
		chmod(dir, 0700);
	}
	wfree(dir);
	if (!WMWritePropListToFile(p->all, p->configPath)) {
		*why = wstrprintf(_("%s can not be written"), p->configPath);
		return False;
	}
	chmod(p->configPath, 0600);
	return True;
}

/* --- a file of variables, read ------------------------------------------------------------------- */

static void freeVar(void *data)
{
	EnvVar *v = data;

	wfree(v->name);
	wipeText(v->value);
	wfree(v);
}

void env_free(EnvFile *f)
{
	if (f == NULL)
		return;
	WMFreeArray(f->vars);
	wfree(f);
}

static Bool nameStart(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static Bool nameChar(char c)
{
	return nameStart(c) || (c >= '0' && c <= '9');
}

/* the line at s: a variable (its name and value; True) or not; end: where the next line begins */
static Bool readLine(const char *s, char **name, char **value, const char **end)
{
	const char *p = s, *n;
	WMData *v;

	*name = *value = NULL;
	while (*p == ' ' || *p == '\t')
		p++;
	if (strncmp(p, "export", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
		p += 6;
		while (*p == ' ' || *p == '\t')
			p++;
	}
	for (n = p; nameChar(*p) && nameStart(*n); p++)
		;
	while (*p == ' ' || *p == '\t')
		p++;
	if (p == n || *p != '=') {
		/* not a variable: the line passed over */
		*end = strchr(s, '\n') ? strchr(s, '\n') + 1 : s + strlen(s);
		return False;
	}
	*name = wstrndup(n, strcspn(n, " \t="));
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	v = WMCreateDataWithCapacity(64);
	if (*p == '"' || *p == '\'') {
		char quote = *p++;

		for (; *p && *p != quote; p++) {
			if (quote == '"' && *p == '\\' && p[1]) {
				char c = p[1] == 'n' ? '\n' : p[1] == 't' ? '\t' : p[1] == 'r' ? '\r' : p[1];

				if (strchr("ntr\"\\$", p[1]) == NULL)
					WMAppendDataBytes(v, p, 1);
				WMAppendDataBytes(v, &c, 1);
				p++;
			} else {
				WMAppendDataBytes(v, p, 1);
			}
		}
		if (*p == quote)
			p++;
	} else {
		const char *start = p, *stop;

		while (*p && *p != '\n' && !(*p == '#' && p > start && (p[-1] == ' ' || p[-1] == '\t')))
			p++;
		for (stop = p; stop > start && (stop[-1] == ' ' || stop[-1] == '\t' || stop[-1] == '\r'); stop--)
			;
		WMAppendDataBytes(v, start, (unsigned)(stop - start));
	}
	while (*p && *p != '\n')
		p++;
	*end = *p == '\n' ? p + 1 : p;
	WMAppendDataBytes(v, "", 1);
	*value = wstrdup(WMDataBytes(v));
	wipeBytes((void *)WMDataBytes(v), WMGetDataLength(v));
	WMReleaseData(v);
	return True;
}

EnvFile *env_read(const char *path, char **why)
{
	EnvFile *f;
	struct stat st;
	char *text;
	const char *at;
	FILE *in;
	size_t n;

	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (off_t)MAX_ENV_FILE ||
	    (in = fopen(path, "r")) == NULL) {
		*why = wstrprintf(_("%s can not be read"), path);
		return NULL;
	}
	text = wmalloc((size_t)st.st_size + 1);
	n = fread(text, 1, (size_t)st.st_size, in);
	fclose(in);
	text[n] = 0;
	f = wmalloc(sizeof(EnvFile));
	f->vars = WMCreateArrayWithDestructor(32, freeVar);
	for (at = text; *at;) {
		EnvVar *v = wmalloc(sizeof(EnvVar));

		if (readLine(at, &v->name, &v->value, &at))
			WMAddToArray(f->vars, v);
		else
			wfree(v);
	}
	wipeBytes(text, n);
	wfree(text);
	return f;
}

/* a value that names another (${X}, $X): made by the program that reads the file */
static Bool namesOthers(const char *v)
{
	const char *p;

	for (p = strchr(v, '$'); p; p = strchr(p + 1, '$'))
		if (p[1] == '{' || nameStart(p[1]))
			return True;
	return False;
}

/* the variables with a value of their own: the secrets (secret True), or the others */
static WMPropList *valued(EnvFile *f, Project *p, Bool secret)
{
	WMPropList *out = WMCreatePLDictionary(NULL, NULL);
	int i;

	for (i = 0; i < (int)WMGetArrayItemCount(f->vars); i++) {
		EnvVar *v = WMGetFromArray(f->vars, i);

		if (*v->value && !namesOthers(v->value) && project_is_secret(p, v->name) == secret)
			pl_put_str(out, v->name, v->value);
	}
	return out;
}

WMPropList *env_secrets(EnvFile *f, Project *p)
{
	return valued(f, p, True);
}

WMPropList *env_plain(EnvFile *f, Project *p)
{
	return valued(f, p, False);
}

WMPropList *project_folders(const char *name)
{
	char *path = wxdguserdir(WXDGConfig, CONFIG_SUB);
	WMPropList *all = path ? WMReadPropListFromFile(path) : NULL, *keys, *out = WMCreatePLArray(NULL);
	int i;

	wfree(path);
	if (all == NULL || !WMIsPLDictionary(all)) {
		if (all)
			WMReleasePropList(all);
		return out;
	}
	keys = WMGetPLDictionaryKeys(all);
	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		WMPropList *folder = WMGetFromPLArray(keys, i);
		const char *dir = WMGetFromPLString(folder), *named = pl_get_str(WMGetFromPLDictionary(all, folder), "Project");
		const char *base = strrchr(dir, '/');

		base = base && base[1] ? base + 1 : dir;
		if (strcmp(named && *named ? named : base, name) == 0)
			WMAddToPLArray(out, folder);
	}
	WMReleasePropList(keys);
	WMReleasePropList(all);
	return out;
}

Bool project_forget(const char *name, char **why)
{
	char *path = wxdguserdir(WXDGConfig, CONFIG_SUB);
	WMPropList *all = path ? WMReadPropListFromFile(path) : NULL, *folders = project_folders(name);
	Bool ok = True;
	int i;

	*why = NULL;
	if (all && WMIsPLDictionary(all) && WMGetPropListItemCount(folders) > 0) {
		for (i = 0; i < WMGetPropListItemCount(folders); i++)
			WMRemoveFromPLDictionary(all, WMGetFromPLArray(folders, i));
		if (!WMWritePropListToFile(all, path)) {
			*why = wstrprintf(_("%s can not be written"), path);
			ok = False;
		} else {
			chmod(path, 0600);
		}
	}
	if (all)
		WMReleasePropList(all);
	WMReleasePropList(folders);
	wfree(path);
	return ok;
}

WMPropList *project_under(const char *from)
{
	char *dir = realpath(from ? from : ".", NULL), *path = wxdguserdir(WXDGConfig, CONFIG_SUB);
	WMPropList *all = path ? WMReadPropListFromFile(path) : NULL, *keys, *out = WMCreatePLArray(NULL);
	size_t n = dir ? strlen(dir) : 0;
	int i;

	wfree(path);
	if (dir && all && WMIsPLDictionary(all)) {
		keys = WMGetPLDictionaryKeys(all);
		for (i = 0; i < WMGetPropListItemCount(keys); i++) {
			const char *folder = WMGetFromPLString(WMGetFromPLArray(keys, i));

			int at = 0;

			if (strncmp(folder, dir, n) != 0 || (n > 1 && folder[n] != '/'))
				continue;
			/* in the order of their folders */
			while (at < WMGetPropListItemCount(out) &&
			       strcmp(WMGetFromPLString(WMGetFromPLArray(out, at)), folder) < 0)
				at++;
			WMInsertInPLArray(out, at, WMGetFromPLArray(keys, i));
		}
		WMReleasePropList(keys);
	}
	if (all)
		WMReleasePropList(all);
	free(dir);
	return out;
}

WMArray *project_env_files(const char *folder)
{
	WMArray *out = WMCreateArrayWithDestructor(8, wfree);
	DIR *d = opendir(folder);
	struct dirent *e;
	int i;

	if (d == NULL)
		return out;
	while ((e = readdir(d)) != NULL) {
		char *path;
		struct stat st;

		if (strcmp(e->d_name, ".env") != 0 && strncmp(e->d_name, ".env.", 5) != 0)
			continue;
		path = wstrprintf("%s/%s", folder, e->d_name);
		if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
			/* in the order of their names */
			for (i = 0; i < (int)WMGetArrayItemCount(out) && strcmp(WMGetFromArray(out, i), e->d_name) < 0; i++)
				;
			WMInsertInArray(out, i, wstrdup(e->d_name));
		}
		wfree(path);
	}
	closedir(d);
	return out;
}

int env_count(EnvFile *f)
{
	return f ? (int)WMGetArrayItemCount(f->vars) : 0;
}

const char *env_name(EnvFile *f, int i)
{
	return ((EnvVar *)WMGetFromArray(f->vars, i))->name;
}

const char *env_value(EnvFile *f, int i)
{
	return ((EnvVar *)WMGetFromArray(f->vars, i))->value;
}
