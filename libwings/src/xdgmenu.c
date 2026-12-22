/*
 * xdgmenu.c -- the applications menu of the Desktop Menu Specification
 *
 * Reading: the .menu file is parsed (xml.c), its MergeFile, MergeDir and
 * Default* elements replaced by what they stand for, menus of the same
 * name merged and the Move elements applied; then each menu takes the
 * desktop entries of its AppDirs (its own and its parents', a later one
 * winning for an ID) that its Include and Exclude rules choose, in their
 * order; OnlyUnallocated menus take what no other took; Deleted menus go;
 * Layout (or the DefaultLayout in effect) orders the items, Merge sorting
 * by name.
 *
 * Editing: as alacarte's MenuEditor.py, on the user's .menu file, so that
 * alacarte, menulibre and this one share their changes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WXML.h>

#include <WINGs/WDesktop.h>

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define DE "Desktop Entry"
#define MAX_DEPTH 16
#define DOCTYPE "<!DOCTYPE Menu PUBLIC \"-//freedesktop//DTD Menu 1.0//EN\"\n" \
	" \"http://www.freedesktop.org/standards/menu-spec/1.0/menu.dtd\">"

/* without a .menu file: a submenu for each main category, as WMGetApplicationCategories */
static const char builtinMenu[] =
	"<Menu>\n"
	"  <Name>Applications</Name>\n"
	"  <Directory>X-GNOME-Menu-Applications.directory</Directory>\n"
	"  <DefaultAppDirs/>\n"
	"  <DefaultDirectoryDirs/>\n"
	"  <DefaultMergeDirs/>\n"
	"  <Menu><Name>AudioVideo</Name><Directory>AudioVideo.directory</Directory>"
	"<Include><Category>AudioVideo</Category></Include></Menu>\n"
	"  <Menu><Name>Development</Name><Directory>Development.directory</Directory>"
	"<Include><Category>Development</Category></Include></Menu>\n"
	"  <Menu><Name>Education</Name><Directory>Education.directory</Directory>"
	"<Include><Category>Education</Category></Include></Menu>\n"
	"  <Menu><Name>Game</Name><Directory>Game.directory</Directory>"
	"<Include><Category>Game</Category></Include></Menu>\n"
	"  <Menu><Name>Graphics</Name><Directory>Graphics.directory</Directory>"
	"<Include><Category>Graphics</Category></Include></Menu>\n"
	"  <Menu><Name>Network</Name><Directory>Network.directory</Directory>"
	"<Include><Category>Network</Category></Include></Menu>\n"
	"  <Menu><Name>Office</Name><Directory>Office.directory</Directory>"
	"<Include><Category>Office</Category></Include></Menu>\n"
	"  <Menu><Name>Science</Name><Directory>Science.directory</Directory>"
	"<Include><Category>Science</Category></Include></Menu>\n"
	"  <Menu><Name>Settings</Name><Directory>Settings.directory</Directory>"
	"<Include><Category>Settings</Category></Include></Menu>\n"
	"  <Menu><Name>System</Name><Directory>System-Tools.directory</Directory>"
	"<Include><And><Category>System</Category><Not><Category>Settings</Category></Not></And></Include></Menu>\n"
	"  <Menu><Name>Utility</Name><Directory>Utility.directory</Directory>"
	"<Include><Category>Utility</Category></Include></Menu>\n"
	"  <Menu><Name>Other</Name><Directory>X-GNOME-Other.directory</Directory><OnlyUnallocated/>"
	"<Include><All/></Include></Menu>\n"
	"  <Layout><Merge type=\"menus\"/><Menuname>Other</Menuname><Merge type=\"files\"/></Layout>\n"
	"</Menu>\n";

/* ------------------------------------------------------------------ */
/* The XDG directories                                                */
/* ------------------------------------------------------------------ */

static char *homeDir(const char *var, const char *fallback)
{
	const char *v = getenv(var), *home = getenv("HOME");

	return v && *v ? wstrdup(v) : wstrprintf("%s/%s", home ? home : "", fallback);
}

/* the directories of a list variable, most important first */
static WMArray *dirList(const char *var, const char *fallback)
{
	const char *v = getenv(var);
	char *copy = wstrdup(v && *v ? v : fallback), *dir, *save = NULL;
	WMArray *a = WMCreateArrayWithDestructor(4, wfree);

	for (dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save))
		if (*dir)
			WMAddToArray(a, wstrdup(dir));
	wfree(copy);
	return a;
}

/* $XDG_CONFIG_HOME then $XDG_CONFIG_DIRS (most important first) */
static WMArray *configDirs(void)
{
	WMArray *a = dirList("XDG_CONFIG_DIRS", "/etc/xdg");

	WMInsertInArray(a, 0, homeDir("XDG_CONFIG_HOME", ".config"));
	return a;
}

/* $XDG_DATA_HOME then $XDG_DATA_DIRS */
static WMArray *dataDirs(void)
{
	WMArray *a = dirList("XDG_DATA_DIRS", "/usr/local/share:/usr/share");

	WMInsertInArray(a, 0, homeDir("XDG_DATA_HOME", ".local/share"));
	return a;
}

static char *menuBasename(void)
{
	const char *prefix = getenv("XDG_MENU_PREFIX");

	return wstrprintf("%sapplications.menu", prefix ? prefix : "");
}

static Bool isFile(const char *path)
{
	struct stat st;

	return path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* the .menu file in effect, NULL for the built-in menu */
static char *menuFile(void)
{
	WMArray *dirs = configDirs();
	char *base = menuBasename(), *found = NULL;
	int i;

	for (i = 0; i < WMGetArrayItemCount(dirs) && found == NULL; i++) {
		char *p = wstrprintf("%s/menus/%s", (char *)WMGetFromArray(dirs, i), base);

		if (isFile(p))
			found = p;
		else
			wfree(p);
	}
	WMFreeArray(dirs);
	wfree(base);
	return found;
}

/* the system's .menu file (not the user's), NULL when there is none */
static char *systemMenuFile(void)
{
	WMArray *dirs = configDirs();
	char *base = menuBasename(), *found = NULL;
	int i;

	for (i = 1; i < WMGetArrayItemCount(dirs) && found == NULL; i++) {
		char *p = wstrprintf("%s/menus/%s", (char *)WMGetFromArray(dirs, i), base);

		if (isFile(p))
			found = p;
		else
			wfree(p);
	}
	WMFreeArray(dirs);
	wfree(base);
	return found;
}

static char *userMenuFile(void)
{
	char *home = homeDir("XDG_CONFIG_HOME", ".config"), *base = menuBasename();
	char *p = wstrprintf("%s/menus/%s", home, base);

	wfree(home);
	wfree(base);
	return p;
}

static char *dirName(const char *path)
{
	const char *slash = path ? strrchr(path, '/') : NULL;

	if (slash == NULL)
		return wstrdup(".");
	if (slash == path)
		return wstrdup("/");
	return wstrndup(path, (size_t)(slash - path));
}

static char *absolute(const char *base, const char *path)
{
	if (path[0] == '/' || base == NULL)
		return wstrdup(path);
	return wstrprintf("%s/%s", base, path);
}

/* ------------------------------------------------------------------ */
/* Merging the files                                                  */
/* ------------------------------------------------------------------ */

static Bool named(W_XMLNode *n, const char *name)
{
	return n->name[0] != '#' && strcmp(n->name, name) == 0;
}

static char *menuName(W_XMLNode *menu)
{
	int i;

	for (i = 0; i < menu->nKids; i++)
		if (named(menu->kids[i], "Name"))
			return W_XMLText(menu->kids[i]);
	return W_XMLText(NULL);
}

/* replaces kids[at] by the given nodes */
static void replaceKid(W_XMLNode *parent, int at, W_XMLNode **with, int n)
{
	W_XMLNode *old = parent->kids[at];
	int i;

	W_XMLDetach(old);
	W_XMLFree(old);
	for (i = 0; i < n; i++)
		W_XMLInsert(parent, with[i], at + i);
}

static void resolve(W_XMLNode *menu, const char *file, int depth);

/* the root <Menu> of a file, merged; its children but its Name put into menu at at */
static int mergeFile(W_XMLNode *menu, int at, const char *path, int depth)
{
	W_XMLNode *doc, *root, **kids;
	int i, n = 0;

	if (depth > MAX_DEPTH || (doc = W_XMLReadFile(path)) == NULL)
		return 0;
	root = W_XMLRootElement(doc);
	if (root == NULL || !named(root, "Menu")) {
		W_XMLFree(doc);
		return 0;
	}
	resolve(root, path, depth + 1);
	kids = wmalloc(sizeof(W_XMLNode *) * (size_t)(root->nKids + 1));
	while (root->nKids > 0) {
		W_XMLNode *k = root->kids[0];

		W_XMLDetach(k);
		if (named(k, "Name"))
			W_XMLFree(k);
		else
			kids[n++] = k;
	}
	for (i = 0; i < n; i++)
		W_XMLInsert(menu, kids[i], at + i);
	wfree(kids);
	W_XMLFree(doc);
	return n;
}

/* type="parent": the file of the same name in the next configuration directory */
static char *parentFile(const char *file)
{
	WMArray *dirs = configDirs();
	char *found = NULL;
	int i, j;

	for (i = 0; file && i < WMGetArrayItemCount(dirs) && found == NULL; i++) {
		const char *d = WMGetFromArray(dirs, i);
		size_t len = strlen(d);

		if (strncmp(file, d, len) != 0 || file[len] != '/')
			continue;
		for (j = i + 1; j < WMGetArrayItemCount(dirs) && found == NULL; j++) {
			char *p = wstrprintf("%s%s", (char *)WMGetFromArray(dirs, j), file + len);

			if (isFile(p))
				found = p;
			else
				wfree(p);
		}
		break;
	}
	WMFreeArray(dirs);
	return found;
}

static int compareStrings(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* each .menu of a directory, by name */
static int mergeDir(W_XMLNode *menu, int at, const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	WMArray *files = WMCreateArrayWithDestructor(8, wfree);
	int i, n = 0;

	if (d) {
		while ((de = readdir(d)) != NULL) {
			size_t len = strlen(de->d_name);

			if (len > 5 && strcmp(de->d_name + len - 5, ".menu") == 0)
				WMAddToArray(files, wstrprintf("%s/%s", dir, de->d_name));
		}
		closedir(d);
	}
	WMSortArray(files, compareStrings);
	for (i = 0; i < WMGetArrayItemCount(files); i++)
		n += mergeFile(menu, at + n, WMGetFromArray(files, i), depth);
	WMFreeArray(files);
	return n;
}

/* the directories of a Default* element, least important first (a later one wins) */
static int defaultDirs(W_XMLNode *menu, int at, const char *element, Bool config, const char *sub)
{
	WMArray *dirs = config ? configDirs() : dataDirs();
	W_XMLNode **nodes = wmalloc(sizeof(W_XMLNode *) * (size_t)(WMGetArrayItemCount(dirs) + 1));
	int i, n = 0;

	for (i = WMGetArrayItemCount(dirs) - 1; i >= 0; i--) {
		char *p = wstrprintf("%s/%s", (char *)WMGetFromArray(dirs, i), sub);

		nodes[n++] = W_XMLNewText(NULL, element, p);
		wfree(p);
	}
	replaceKid(menu, at, nodes, n);
	wfree(nodes);
	WMFreeArray(dirs);
	return n;
}

static void resolve(W_XMLNode *menu, const char *file, int depth)
{
	char *base = file ? dirName(file) : NULL;
	int i = 0;

	while (i < menu->nKids) {
		W_XMLNode *k = menu->kids[i];
		char *text;

		if (k->name[0] == '#') {
			i++;
			continue;
		}
		if (named(k, "MergeFile")) {
			const char *type = W_XMLAttr(k, "type");
			char *path = NULL;
			int n;

			text = W_XMLText(k);
			if (type && strcmp(type, "parent") == 0)
				path = parentFile(file);
			else if (*text)
				path = absolute(base, text);
			W_XMLDetach(k);
			W_XMLFree(k);
			n = path ? mergeFile(menu, i, path, depth) : 0;
			wfree(path);
			wfree(text);
			i += n;
		} else if (named(k, "MergeDir")) {
			char *dir;
			int n;

			text = W_XMLText(k);
			dir = *text ? absolute(base, text) : NULL;
			W_XMLDetach(k);
			W_XMLFree(k);
			n = dir ? mergeDir(menu, i, dir, depth) : 0;
			wfree(dir);
			wfree(text);
			i += n;
		} else if (named(k, "DefaultMergeDirs")) {
			char *name = menuBasename(), *sub;

			name[strlen(name) - 5] = 0;	/* .menu */
			sub = wstrprintf("menus/%s-merged", name);
			defaultDirs(menu, i, "MergeDir", True, sub);	/* replaced: they are read next */
			wfree(sub);
			wfree(name);
		} else if (named(k, "DefaultAppDirs")) {
			i += defaultDirs(menu, i, "AppDir", False, "applications");
		} else if (named(k, "DefaultDirectoryDirs")) {
			i += defaultDirs(menu, i, "DirectoryDir", False, "desktop-directories");
		} else if (named(k, "AppDir") || named(k, "DirectoryDir")) {
			text = W_XMLText(k);
			if (*text) {
				char *p = absolute(base, text);

				W_XMLSetText(k, p);
				wfree(p);
			}
			wfree(text);
			i++;
		} else if (named(k, "LegacyDir") || named(k, "KDELegacyDirs")) {
			W_XMLDetach(k);
			W_XMLFree(k);
		} else {
			if (named(k, "Menu"))
				resolve(k, file, depth);
			i++;
		}
	}
	wfree(base);
}

/* menus of the same name: one, the later one's contents after the earlier one's */
static void consolidate(W_XMLNode *menu)
{
	int i, j;

	for (i = 0; i < menu->nKids; i++) {
		char *name;

		if (!named(menu->kids[i], "Menu"))
			continue;
		name = menuName(menu->kids[i]);
		for (j = i + 1; j < menu->nKids; j++) {
			W_XMLNode *other = menu->kids[j];
			char *n2;

			if (!named(other, "Menu"))
				continue;
			n2 = menuName(other);
			if (strcmp(name, n2) == 0) {
				while (other->nKids > 0)
					W_XMLInsert(menu->kids[i], other->kids[0], -1);
				W_XMLDetach(other);
				W_XMLFree(other);
				j--;
			}
			wfree(n2);
		}
		wfree(name);
		consolidate(menu->kids[i]);
	}
}

static W_XMLNode *childMenu(W_XMLNode *menu, const char *name)
{
	int i;

	for (i = 0; i < menu->nKids; i++)
		if (named(menu->kids[i], "Menu")) {
			char *n = menuName(menu->kids[i]);
			Bool same = strcmp(n, name) == 0;

			wfree(n);
			if (same)
				return menu->kids[i];
		}
	return NULL;
}

/* the menu at a path of names ("Internet/Web") under menu; created when create */
static W_XMLNode *menuAt(W_XMLNode *menu, const char *path, Bool create)
{
	char *copy = wstrdup(path), *part, *save = NULL;

	for (part = strtok_r(copy, "/", &save); part && menu; part = strtok_r(NULL, "/", &save)) {
		W_XMLNode *next = childMenu(menu, part);

		if (next == NULL && create) {
			next = W_XMLNew(menu, "Menu");
			W_XMLNewText(next, "Name", part);
		}
		menu = next;
	}
	wfree(copy);
	return menu;
}

static W_XMLNode *firstNamed(W_XMLNode *n, const char *name)
{
	int i;

	for (i = 0; i < n->nKids; i++)
		if (named(n->kids[i], name))
			return n->kids[i];
	return NULL;
}

static Bool isInside(W_XMLNode *n, W_XMLNode *ancestor)
{
	for (; n; n = n->parent)
		if (n == ancestor)
			return True;
	return False;
}

/* <Move><Old>a/b</Old><New>c/b</New></Move>, in their order */
static void applyMoves(W_XMLNode *menu)
{
	int i;

	for (i = 0; i < menu->nKids; i++) {
		W_XMLNode *mv = menu->kids[i], *o, *nw, *from, *to, *parent;
		char *old, *new, *slash, *leaf;

		if (!named(mv, "Move"))
			continue;
		o = firstNamed(mv, "Old");
		nw = firstNamed(mv, "New");
		if (o == NULL || nw == NULL)
			continue;
		old = W_XMLText(o);
		new = W_XMLText(nw);
		from = *old ? menuAt(menu, old, False) : NULL;
		if (from && *new && strcmp(old, new) != 0) {
			to = menuAt(menu, new, False);
			if (to && !isInside(to, from)) {
				/* into one that is there: before its own contents, which win */
				int at = 0;

				while (from->nKids > 0) {
					W_XMLNode *k = from->kids[0];

					if (named(k, "Name")) {
						W_XMLDetach(k);
						W_XMLFree(k);
					} else {
						W_XMLInsert(to, k, at++);
					}
				}
				W_XMLDetach(from);
				W_XMLFree(from);
			} else if (to == NULL) {
				slash = strrchr(new, '/');
				leaf = slash ? slash + 1 : new;
				if (slash) {
					*slash = 0;
					parent = menuAt(menu, new, True);
				} else {
					parent = menu;
				}
				if (parent && !isInside(parent, from)) {
					W_XMLNode *nameNode = firstNamed(from, "Name");

					if (nameNode)
						W_XMLSetText(nameNode, leaf);
					W_XMLInsert(parent, from, 0);
				}
			}
		}
		wfree(old);
		wfree(new);
	}
	for (i = 0; i < menu->nKids; i++)
		if (named(menu->kids[i], "Menu"))
			applyMoves(menu->kids[i]);
}

/* the merged document of the menu: its root <Menu> (in *doc, to free) */
static W_XMLNode *loadMenu(W_XMLNode **doc, char **file)
{
	W_XMLNode *root;

	*file = menuFile();
	*doc = *file ? W_XMLReadFile(*file) : NULL;
	root = W_XMLRootElement(*doc);
	if (root == NULL || !named(root, "Menu")) {
		W_XMLFree(*doc);
		wfree(*file);
		*file = NULL;
		*doc = W_XMLParse(builtinMenu, strlen(builtinMenu));
		root = W_XMLRootElement(*doc);
	}
	resolve(root, *file, 0);
	consolidate(root);
	applyMoves(root);
	consolidate(root);
	return root;
}

/* ------------------------------------------------------------------ */
/* Evaluating the menus                                               */
/* ------------------------------------------------------------------ */

typedef struct {
	char *id, *path;
} AppFile;

typedef struct {
	WMDesktopEntry *e;
	Bool allocated;
} CEntry;

typedef struct {
	WMHashTable *scanned;	/* AppDir -> WMArray of AppFile* */
	WMHashTable *entries;	/* path -> CEntry* */
	WMArray *allEntries;	/* CEntry*, owned */
	WMArray *allDirs;	/* the arrays of scanned, owned */
	Bool editing;
} Ctx;

typedef struct Eval {
	W_XMLNode *xml;
	char *name;
	WMArray *appDirs, *dirDirs;	/* char* (owned by the xml) */
	WMArray *included, *excluded;	/* CEntry* */
	Bool onlyUnallocated, deleted;
	W_XMLNode *layout, *defaultLayout;
	struct Eval **kids;
	int nkids;
} Eval;

static void freeAppFile(void *p)
{
	AppFile *af = p;

	wfree(af->id);
	wfree(af->path);
	wfree(af);
}

static void scanInto(WMArray *out, const char *dir, const char *prefix, int depth)
{
	DIR *d;
	struct dirent *de;

	if (depth > 6 || (d = opendir(dir)) == NULL)
		return;
	while ((de = readdir(d)) != NULL) {
		size_t len = strlen(de->d_name);
		char *path;
		struct stat st;

		if (de->d_name[0] == '.')
			continue;
		path = wstrprintf("%s/%s", dir, de->d_name);
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			char *sub = wstrprintf("%s%s-", prefix, de->d_name);

			scanInto(out, path, sub, depth + 1);
			wfree(sub);
			wfree(path);
		} else if (len > 8 && strcmp(de->d_name + len - 8, ".desktop") == 0) {
			AppFile *af = wmalloc(sizeof(AppFile));

			af->id = wstrprintf("%s%s", prefix, de->d_name);
			af->path = path;
			WMAddToArray(out, af);
		} else {
			wfree(path);
		}
	}
	closedir(d);
}

static WMArray *scanAppDir(Ctx *cx, const char *dir)
{
	WMArray *a = WMHashGet(cx->scanned, dir);

	if (a == NULL) {
		a = WMCreateArrayWithDestructor(32, freeAppFile);
		scanInto(a, dir, "", 0);
		WMAddToArray(cx->allDirs, a);
		WMHashInsert(cx->scanned, dir, a);
	}
	return a;
}

static CEntry *entryOf(Ctx *cx, AppFile *af)
{
	CEntry *c = WMHashGet(cx->entries, af->path);

	if (c == NULL) {
		c = wmalloc(sizeof(CEntry));
		c->e = WMReadDesktopEntry(af->path, af->id);
		WMAddToArray(cx->allEntries, c);
		WMHashInsert(cx->entries, af->path, c);
	}
	return c->e && W_DesktopEntryUsable(c->e) ? c : NULL;
}

static Bool hasCategory(WMDesktopEntry *e, const char *cat)
{
	char *const *c = WMDesktopEntryCategories(e);
	int i;

	for (i = 0; c && c[i]; i++)
		if (strcmp(c[i], cat) == 0)
			return True;
	return False;
}

static Bool matchRule(W_XMLNode *r, WMDesktopEntry *e);

static Bool matchAny(W_XMLNode *n, WMDesktopEntry *e)
{
	int i;

	for (i = 0; i < n->nKids; i++)
		if (n->kids[i]->name[0] != '#' && matchRule(n->kids[i], e))
			return True;
	return False;
}

static Bool matchRule(W_XMLNode *r, WMDesktopEntry *e)
{
	char *text;
	Bool m = False;
	int i;

	if (named(r, "All"))
		return True;
	if (named(r, "Filename") || named(r, "Category")) {
		text = W_XMLText(r);
		m = r->name[0] == 'F' ? strcmp(text, WMDesktopEntryID(e)) == 0 : hasCategory(e, text);
		wfree(text);
		return m;
	}
	if (named(r, "Or"))
		return matchAny(r, e);
	if (named(r, "Not"))
		return !matchAny(r, e);
	if (named(r, "And")) {
		for (i = 0; i < r->nKids; i++)
			if (r->kids[i]->name[0] != '#' && !matchRule(r->kids[i], e))
				return False;
		return True;
	}
	return False;
}

static void addUnique(WMArray *a, void *p)
{
	if (WMGetFirstInArray(a, p) < 0)
		WMAddToArray(a, p);
}

static Eval *evaluate(Ctx *cx, W_XMLNode *xml, Eval *parent)
{
	Eval *ev = wmalloc(sizeof(Eval));
	WMHashTable *pool = WMCreateHashTable(WMStringPointerHashCallbacks);
	WMArray *order = WMCreateArray(64);	/* the AppFile of each ID, the last one */
	int i, j;

	ev->xml = xml;
	ev->name = menuName(xml);
	ev->appDirs = WMCreateArray(4);
	ev->dirDirs = WMCreateArray(4);
	ev->included = WMCreateArray(16);
	ev->excluded = WMCreateArray(4);
	ev->defaultLayout = parent ? parent->defaultLayout : NULL;
	if (parent) {
		for (i = 0; i < WMGetArrayItemCount(parent->appDirs); i++)
			WMAddToArray(ev->appDirs, WMGetFromArray(parent->appDirs, i));
		for (i = 0; i < WMGetArrayItemCount(parent->dirDirs); i++)
			WMAddToArray(ev->dirDirs, WMGetFromArray(parent->dirDirs, i));
	}
	for (i = 0; i < xml->nKids; i++) {
		W_XMLNode *k = xml->kids[i];

		if (named(k, "AppDir") || named(k, "DirectoryDir")) {
			char *t = W_XMLText(k);

			W_XMLSetText(k, t);	/* kept by the node, trimmed */
			wfree(t);
			WMAddToArray(k->name[0] == 'A' ? ev->appDirs : ev->dirDirs, k->text);
		} else if (named(k, "OnlyUnallocated")) {
			ev->onlyUnallocated = True;
		} else if (named(k, "NotOnlyUnallocated")) {
			ev->onlyUnallocated = False;
		} else if (named(k, "Deleted")) {
			ev->deleted = True;
		} else if (named(k, "NotDeleted")) {
			ev->deleted = False;
		} else if (named(k, "Layout")) {
			ev->layout = k;
		} else if (named(k, "DefaultLayout")) {
			ev->defaultLayout = k;
		}
	}
	/* the pool: a later AppDir wins for an ID */
	for (i = 0; i < WMGetArrayItemCount(ev->appDirs); i++) {
		WMArray *files = scanAppDir(cx, WMGetFromArray(ev->appDirs, i));

		for (j = 0; j < WMGetArrayItemCount(files); j++) {
			AppFile *af = WMGetFromArray(files, j), *old = WMHashInsert(pool, af->id, af);

			if (old)
				WMReplaceInArray(order, WMGetFirstInArray(order, old), af);
			else
				WMAddToArray(order, af);
		}
	}
	/* Include and Exclude in their order */
	for (i = 0; i < xml->nKids; i++) {
		W_XMLNode *k = xml->kids[i];
		Bool include = named(k, "Include");

		if (!include && !named(k, "Exclude"))
			continue;
		for (j = 0; j < WMGetArrayItemCount(order); j++) {
			CEntry *c = entryOf(cx, WMGetFromArray(order, j));

			if (c == NULL || !matchAny(k, c->e))
				continue;
			if (include) {
				addUnique(ev->included, c);
				WMRemoveFromArray(ev->excluded, c);
			} else if (WMGetFirstInArray(ev->included, c) >= 0) {
				WMRemoveFromArray(ev->included, c);
				addUnique(ev->excluded, c);
			}
		}
	}
	WMFreeHashTable(pool);
	WMFreeArray(order);
	for (i = 0; i < xml->nKids; i++)
		if (named(xml->kids[i], "Menu")) {
			ev->kids = wrealloc(ev->kids, sizeof(Eval *) * (size_t)(ev->nkids + 1));
			ev->kids[ev->nkids++] = evaluate(cx, xml->kids[i], ev);
		}
	return ev;
}

static void allocate(Eval *ev, Bool onlyUnallocated)
{
	int i;

	if (ev->deleted)
		return;	/* a Deleted menu takes nothing from Other */
	if (ev->onlyUnallocated == onlyUnallocated) {
		if (onlyUnallocated) {
			for (i = 0; i < WMGetArrayItemCount(ev->included); i++) {
				CEntry *c = WMGetFromArray(ev->included, i);

				if (c->allocated) {
					WMDeleteFromArray(ev->included, i);
					i--;
				}
			}
		} else {
			for (i = 0; i < WMGetArrayItemCount(ev->included); i++)
				((CEntry *)WMGetFromArray(ev->included, i))->allocated = True;
		}
	}
	for (i = 0; i < ev->nkids; i++)
		allocate(ev->kids[i], onlyUnallocated);
}

static void freeEval(Eval *ev)
{
	int i;

	for (i = 0; i < ev->nkids; i++)
		freeEval(ev->kids[i]);
	wfree(ev->kids);
	wfree(ev->name);
	WMFreeArray(ev->appDirs);
	WMFreeArray(ev->dirDirs);
	WMFreeArray(ev->included);
	WMFreeArray(ev->excluded);
	wfree(ev);
}

/* --- the tree ------------------------------------------------------------ */

static WMAppMenuNode *newNode(WMAppMenuKind kind, WMAppMenuNode *parent)
{
	WMAppMenuNode *n = wmalloc(sizeof(WMAppMenuNode));

	n->kind = kind;
	n->visible = True;
	n->parent = parent;
	return n;
}

static void addItem(WMAppMenuNode *menu, WMAppMenuNode *n)
{
	menu->items = wrealloc(menu->items, sizeof(WMAppMenuNode *) * (size_t)(menu->count + 1));
	menu->items[menu->count++] = n;
	n->parent = menu;
}

static void freeNodes(WMAppMenuNode *n)
{
	int i;

	for (i = 0; i < n->count; i++)
		freeNodes(n->items[i]);
	wfree(n->items);
	wfree(n->id);
	wfree(n->name);
	wfree(n->icon);
	wfree(n->comment);
	wfree(n->exec);
	wfree(n->directory);
	wfree(n->path);
	wfree(n);
}

static WMAppMenuNode *entryNode(CEntry *c, Bool visible)
{
	WMAppMenuNode *n = newNode(WMAppMenuEntry, NULL);
	const char *s;

	n->entry = c->e;
	n->id = wstrdup(WMDesktopEntryID(c->e));
	n->name = wstrdup(WMDesktopEntryName(c->e) ? WMDesktopEntryName(c->e) : n->id);
	if ((s = WMDesktopEntryIcon(c->e)) != NULL)
		n->icon = wstrdup(s);
	if ((s = WMDesktopEntryComment(c->e)) != NULL)
		n->comment = wstrdup(s);
	if ((s = WMDesktopEntryExec(c->e)) != NULL)
		n->exec = wstrdup(s);
	n->terminal = WMDesktopEntryTerminal(c->e);
	n->path = wstrdup(WMDesktopEntryPath(c->e));
	n->visible = visible && !W_DesktopEntryNoDisplay(c->e);
	return n;
}

/* the .directory of a menu: the last <Directory> found in its DirectoryDirs, the last one first */
static void directoryOf(Eval *ev, WMAppMenuNode *n)
{
	int i, j;
	Bool noDisplay = False;

	for (i = ev->xml->nKids - 1; i >= 0 && n->path == NULL; i--) {
		char *file;

		if (!named(ev->xml->kids[i], "Directory"))
			continue;
		file = W_XMLText(ev->xml->kids[i]);
		if (n->directory == NULL && *file)
			n->directory = wstrdup(file);
		for (j = WMGetArrayItemCount(ev->dirDirs) - 1; j >= 0 && *file; j--) {
			char *p = wstrprintf("%s/%s", (char *)WMGetFromArray(ev->dirDirs, j), file);
			WMKeyFile *kf = WMReadKeyFile(p);

			if (kf) {
				const char *s;

				wfree(n->directory);
				n->directory = wstrdup(file);
				n->path = p;
				p = NULL;
				if ((s = WMKeyFileLocaleString(kf, DE, "Name")) != NULL)
					n->name = wstrdup(s);
				if ((s = WMKeyFileString(kf, DE, "Icon")) != NULL)
					n->icon = wstrdup(s);
				if ((s = WMKeyFileLocaleString(kf, DE, "Comment")) != NULL)
					n->comment = wstrdup(s);
				noDisplay = WMKeyFileBool(kf, DE, "NoDisplay", False) ||
					WMKeyFileBool(kf, DE, "Hidden", False);
				WMFreeKeyFile(kf);
				break;
			}
			wfree(p);
		}
		wfree(file);
	}
	if (n->name == NULL || n->icon == NULL) {
		const char *name, *icon;

		if (W_DirectoryFallback(n->directory, &name, &icon)) {
			if (n->name == NULL)
				n->name = wstrdup(name);
			if (n->icon == NULL)
				n->icon = wstrdup(icon);
		}
	}
	if (n->name == NULL)
		n->name = wstrdup(n->id);
	n->visible = !noDisplay;
}

static int compareNodes(const void *a, const void *b)
{
	const WMAppMenuNode *x = *(WMAppMenuNode *const *)a, *y = *(WMAppMenuNode *const *)b;

	return W_CompareNames(x->name ? x->name : "", y->name ? y->name : "");
}

static Bool layoutNames(W_XMLNode *layout, const char *element, const char *id)
{
	int i;

	for (i = 0; layout && i < layout->nKids; i++)
		if (named(layout->kids[i], element)) {
			char *t = W_XMLText(layout->kids[i]);
			Bool same = strcmp(t, id) == 0;

			wfree(t);
			if (same)
				return True;
		}
	return False;
}

/* the rest of a kind (menus, files, all) not named by the layout, sorted by name */
static void mergeRest(WMAppMenuNode *menu, WMArray *menus, WMArray *files, W_XMLNode *layout, const char *type)
{
	WMArray *rest = WMCreateArray(16);
	int i;

	if (strcmp(type, "menus") == 0 || strcmp(type, "all") == 0)
		for (i = 0; i < WMGetArrayItemCount(menus); i++) {
			WMAppMenuNode *n = WMGetFromArray(menus, i);

			if (n->parent == NULL && !layoutNames(layout, "Menuname", n->id))
				WMAddToArray(rest, n);
		}
	if (strcmp(type, "files") == 0 || strcmp(type, "all") == 0)
		for (i = 0; i < WMGetArrayItemCount(files); i++) {
			WMAppMenuNode *n = WMGetFromArray(files, i);

			if (n->parent == NULL && !layoutNames(layout, "Filename", n->id))
				WMAddToArray(rest, n);
		}
	WMSortArray(rest, compareNodes);
	for (i = 0; i < WMGetArrayItemCount(rest); i++)
		addItem(menu, WMGetFromArray(rest, i));
	WMFreeArray(rest);
}

static Bool hasElements(W_XMLNode *n)
{
	int i;

	for (i = 0; n && i < n->nKids; i++)
		if (n->kids[i]->name[0] != '#')
			return True;
	return False;
}

static Bool showsSomething(WMAppMenuNode *n)
{
	int i;

	for (i = 0; i < n->count; i++)
		if (n->items[i]->kind != WMAppMenuSeparator)
			return True;
	return False;
}

static WMAppMenuNode *build(Ctx *cx, Eval *ev)
{
	WMAppMenuNode *menu = newNode(WMAppMenuMenu, NULL);
	WMArray *menus = WMCreateArray(8), *files = WMCreateArray(16);
	W_XMLNode *layout = hasElements(ev->layout) ? ev->layout : hasElements(ev->defaultLayout) ? ev->defaultLayout : NULL;
	int i;

	menu->id = wstrdup(ev->name);
	directoryOf(ev, menu);
	for (i = 0; i < ev->nkids; i++) {
		WMAppMenuNode *sub;

		if (ev->kids[i]->deleted)
			continue;
		sub = build(cx, ev->kids[i]);
		if (!cx->editing && (!sub->visible || !showsSomething(sub))) {
			freeNodes(sub);
			continue;
		}
		sub->parent = NULL;
		WMAddToArray(menus, sub);
	}
	for (i = 0; i < WMGetArrayItemCount(ev->included); i++) {
		WMAppMenuNode *e = entryNode(WMGetFromArray(ev->included, i), True);

		if (!cx->editing && !e->visible) {
			freeNodes(e);
			continue;
		}
		WMAddToArray(files, e);
	}
	for (i = 0; cx->editing && i < WMGetArrayItemCount(ev->excluded); i++) {
		WMAppMenuNode *e = entryNode(WMGetFromArray(ev->excluded, i), False);

		WMAddToArray(files, e);
	}
	if (layout == NULL) {
		mergeRest(menu, menus, files, NULL, "menus");
		mergeRest(menu, menus, files, NULL, "files");
	} else {
		for (i = 0; i < layout->nKids; i++) {
			W_XMLNode *k = layout->kids[i];
			int j;

			if (named(k, "Menuname") || named(k, "Filename")) {
				WMArray *from = k->name[0] == 'M' ? menus : files;
				char *t = W_XMLText(k);

				for (j = 0; j < WMGetArrayItemCount(from); j++) {
					WMAppMenuNode *n = WMGetFromArray(from, j);

					if (n->parent == NULL && strcmp(n->id, t) == 0) {
						addItem(menu, n);
						break;
					}
				}
				wfree(t);
			} else if (named(k, "Separator")) {
				addItem(menu, newNode(WMAppMenuSeparator, NULL));
			} else if (named(k, "Merge")) {
				const char *type = W_XMLAttr(k, "type");

				mergeRest(menu, menus, files, layout, type ? type : "all");
			}
		}
	}
	/* what the layout left out */
	for (i = 0; i < WMGetArrayItemCount(menus); i++)
		if (((WMAppMenuNode *)WMGetFromArray(menus, i))->parent == NULL)
			freeNodes(WMGetFromArray(menus, i));
	for (i = 0; i < WMGetArrayItemCount(files); i++)
		if (((WMAppMenuNode *)WMGetFromArray(files, i))->parent == NULL)
			freeNodes(WMGetFromArray(files, i));
	WMFreeArray(menus);
	WMFreeArray(files);
	/* separators: none first, last or two together (all of them kept for editing) */
	if (!cx->editing) {
		int k = 0;

		for (i = 0; i < menu->count; i++) {
			WMAppMenuNode *it = menu->items[i];

			if (it->kind == WMAppMenuSeparator && (k == 0 || menu->items[k - 1]->kind == WMAppMenuSeparator)) {
				freeNodes(it);
				continue;
			}
			menu->items[k++] = it;
		}
		if (k > 0 && menu->items[k - 1]->kind == WMAppMenuSeparator)
			freeNodes(menu->items[--k]);
		menu->count = k;
	}
	return menu;
}

static void freeCtx(Ctx *cx)
{
	int i;

	for (i = 0; i < WMGetArrayItemCount(cx->allEntries); i++) {
		CEntry *c = WMGetFromArray(cx->allEntries, i);

		WMFreeDesktopEntry(c->e);
		wfree(c);
	}
	WMFreeArray(cx->allEntries);
	WMFreeArray(cx->allDirs);
	WMFreeHashTable(cx->scanned);
	WMFreeHashTable(cx->entries);
	wfree(cx);
}

WMAppMenuNode *WMReadApplicationsMenu(Bool forEditing)
{
	W_XMLNode *doc, *root;
	char *file;
	Ctx *cx = wmalloc(sizeof(Ctx));
	Eval *ev;
	WMAppMenuNode *tree;

	cx->scanned = WMCreateHashTable(WMStringHashCallbacks);
	cx->entries = WMCreateHashTable(WMStringHashCallbacks);
	cx->allEntries = WMCreateArray(128);
	cx->allDirs = WMCreateArrayWithDestructor(8, (void (*)(void *))WMFreeArray);
	cx->editing = forEditing;
	root = loadMenu(&doc, &file);
	ev = evaluate(cx, root, NULL);
	allocate(ev, False);
	allocate(ev, True);
	tree = build(cx, ev);
	tree->priv = cx;
	freeEval(ev);
	W_XMLFree(doc);
	wfree(file);
	return tree;
}

void WMFreeApplicationsMenu(WMAppMenuNode *root)
{
	Ctx *cx;

	if (root == NULL)
		return;
	cx = root->priv;
	freeNodes(root);
	if (cx)
		freeCtx(cx);
}

/* --- noticing changes ---------------------------------------------------- */

static unsigned long stampOf(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return 1;
	return (unsigned long)st.st_mtime * 31u + (unsigned long)st.st_mtim.tv_nsec + (unsigned long)st.st_size + (unsigned long)st.st_ino * 7u;
}

unsigned long WMApplicationsMenuStamp(void)
{
	WMArray *cfg = configDirs(), *data = dataDirs();
	char *base = menuBasename();
	unsigned long h = 5381;
	const char *lang = WMGetLanguage();
	int i;

	/* the names are in the language of the session: another one is another menu */
	while (*lang)
		h = h * 33u + (unsigned char)*lang++;
	base[strlen(base) - 5] = 0;
	for (i = 0; i < WMGetArrayItemCount(cfg); i++) {
		char *p = wstrprintf("%s/menus/%s.menu", (char *)WMGetFromArray(cfg, i), base);
		char *m = wstrprintf("%s/menus/%s-merged", (char *)WMGetFromArray(cfg, i), base);

		h = h * 33u + stampOf(p);
		h = h * 33u + stampOf(m);
		wfree(p);
		wfree(m);
	}
	for (i = 0; i < WMGetArrayItemCount(data); i++) {
		char *a = wstrprintf("%s/applications", (char *)WMGetFromArray(data, i));
		char *d = wstrprintf("%s/desktop-directories", (char *)WMGetFromArray(data, i));

		h = h * 33u + stampOf(a);
		h = h * 33u + stampOf(d);
		wfree(a);
		wfree(d);
	}
	wfree(base);
	WMFreeArray(cfg);
	WMFreeArray(data);
	return h;
}

/* ------------------------------------------------------------------ */
/* Editing, as alacarte                                               */
/* ------------------------------------------------------------------ */

static void mkdirs(const char *path)
{
	char *p = wstrdup(path), *s;

	for (s = p + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(p, 0755);
			*s = '/';
		}
	mkdir(p, 0755);
	wfree(p);
}

static char *userDataDir(const char *sub)
{
	char *home = homeDir("XDG_DATA_HOME", ".local/share"), *p = wstrprintf("%s/%s", home, sub);

	wfree(home);
	mkdirs(p);
	return p;
}

/* the file of an ID in the system's data directories ($XDG_DATA_DIRS) */
static char *systemDataFile(const char *sub, const char *id)
{
	WMArray *dirs = dirList("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
	char *found = NULL;
	int i;

	for (i = 0; id && i < WMGetArrayItemCount(dirs) && found == NULL; i++) {
		char *p = wstrprintf("%s/%s/%s", (char *)WMGetFromArray(dirs, i), sub, id);

		if (isFile(p))
			found = p;
		else
			wfree(p);
	}
	WMFreeArray(dirs);
	return found;
}

static WMAppMenuNode *treeRoot(WMAppMenuNode *n)
{
	while (n->parent)
		n = n->parent;
	return n;
}

/* the user's .menu (a new one merging the system's, or the built-in menu copied) */
static W_XMLNode *userDocument(WMAppMenuNode *any, W_XMLNode **root)
{
	char *path = userMenuFile(), *system;
	W_XMLNode *doc = W_XMLReadFile(path);

	wfree(path);
	*root = W_XMLRootElement(doc);
	if (*root && named(*root, "Menu"))
		return doc;
	W_XMLFree(doc);
	system = systemMenuFile();
	if (system) {
		doc = W_XMLParse("", 0);
		*root = W_XMLNew(doc, "Menu");
		W_XMLNewText(*root, "Name", treeRoot(any)->id);
		W_XMLSetAttr(W_XMLNewText(*root, "MergeFile", system), "type", "parent");
		wfree(system);
	} else {
		doc = W_XMLParse(builtinMenu, strlen(builtinMenu));
		*root = W_XMLRootElement(doc);
	}
	return doc;
}

static Bool saveDocument(W_XMLNode *doc, W_XMLNode *root)
{
	char *path = userMenuFile(), *dir = dirName(path);
	Bool ok;

	mkdirs(dir);
	ok = W_XMLWriteFile(root, DOCTYPE, path) == 0;
	wfree(dir);
	wfree(path);
	W_XMLFree(doc);
	return ok;
}

/* the <Menu> of a menu of the tree in the user's file (made when missing), the root's name left out */
static W_XMLNode *xmlMenuOf(W_XMLNode *root, WMAppMenuNode *menu)
{
	WMAppMenuNode *chain[MAX_DEPTH * 2];
	int n = 0, i;

	for (; menu && menu->parent && n < MAX_DEPTH * 2; menu = menu->parent)
		chain[n++] = menu;
	for (i = n - 1; i >= 0; i--) {
		W_XMLNode *next = childMenu(root, chain[i]->id);

		if (next == NULL) {
			next = W_XMLNew(root, "Menu");
			W_XMLNewText(next, "Name", chain[i]->id);
		}
		root = next;
	}
	return root;
}

static char *menuPathOf(WMAppMenuNode *menu)
{
	char *path = wstrdup("");

	for (; menu && menu->parent; menu = menu->parent) {
		char *p = *path ? wstrprintf("%s/%s", menu->id, path) : wstrdup(menu->id);

		wfree(path);
		path = p;
	}
	return path;
}

static void addTextElement(W_XMLNode *el, const char *name, const char *text)
{
	int i;

	for (i = 0; i < el->nKids; i++)
		if (named(el->kids[i], name)) {
			char *t = W_XMLText(el->kids[i]);
			Bool same = strcmp(t, text) == 0;

			wfree(t);
			if (same)
				return;
		}
	W_XMLNewText(el, name, text);
}

/* <Include> or <Exclude> of a file, those it had before taken out */
static void addFilename(W_XMLNode *el, const char *file, const char *type)
{
	int i;

	for (i = 0; i < el->nKids; i++) {
		W_XMLNode *k = el->kids[i], *first = NULL;
		int j;

		if (!named(k, "Include") && !named(k, "Exclude"))
			continue;
		for (j = 0; j < k->nKids && first == NULL; j++)
			if (k->kids[j]->name[0] != '#')
				first = k->kids[j];
		if (first && named(first, "Filename")) {
			char *t = W_XMLText(first);
			Bool same = strcmp(t, file) == 0;

			wfree(t);
			if (same) {
				W_XMLDetach(k);
				W_XMLFree(k);
				i--;
			}
		}
	}
	W_XMLNewText(W_XMLNew(el, type), "Filename", file);
}

static void removeNamed(W_XMLNode *el, const char *a, const char *b)
{
	int i;

	for (i = 0; i < el->nKids; i++)
		if (named(el->kids[i], a) || (b && named(el->kids[i], b))) {
			W_XMLNode *k = el->kids[i];

			W_XMLDetach(k);
			W_XMLFree(k);
			i--;
		}
}

typedef struct {
	WMAppMenuKind kind;
	const char *id;
} Slot;

/* <Layout>: menus not named first, the items in this order, the other files last */
static void writeLayout(W_XMLNode *el, const Slot *slots, int n)
{
	W_XMLNode *layout;
	int i;

	removeNamed(el, "Layout", NULL);
	layout = W_XMLNew(el, "Layout");
	W_XMLSetAttr(W_XMLNew(layout, "Merge"), "type", "menus");
	for (i = 0; i < n; i++) {
		if (slots[i].kind == WMAppMenuSeparator)
			W_XMLNew(layout, "Separator");
		else if (slots[i].id)
			W_XMLNewText(layout, slots[i].kind == WMAppMenuMenu ? "Menuname" : "Filename", slots[i].id);
	}
	W_XMLSetAttr(W_XMLNew(layout, "Merge"), "type", "files");
}

/* the menu's items with one put at at (taken from where it was when it is in it) */
static void positionItem(W_XMLNode *root, WMAppMenuNode *menu, WMAppMenuNode *moved, Slot slot, int at)
{
	Slot *slots = wmalloc(sizeof(Slot) * (size_t)(menu->count + 1));
	int n = 0, i;

	for (i = 0; i < menu->count; i++) {
		if (menu->items[i] == moved) {
			if (at > i)
				at--;
			continue;
		}
		slots[n].kind = menu->items[i]->kind;
		slots[n].id = menu->items[i]->id;
		n++;
	}
	if (at < 0 || at > n)
		at = n;
	memmove(&slots[at + 1], &slots[at], sizeof(Slot) * (size_t)(n - at));
	slots[at] = slot;
	writeLayout(xmlMenuOf(root, menu), slots, n + 1);
	wfree(slots);
}

/* --- key files ----------------------------------------------------------- */

static void escapeValue(FILE *f, const char *v)
{
	for (; *v; v++) {
		switch (*v) {
		case '\n':
			fputs("\\n", f);
			break;
		case '\t':
			fputs("\\t", f);
			break;
		case '\r':
			fputs("\\r", f);
			break;
		case '\\':
			fputs("\\\\", f);
			break;
		default:
			fputc(*v, f);
		}
	}
}

/* a key set, or named by keys: Name also drops Name[pt_BR] (the new one shows in every language) */
static int keyIndex(const char *line, const char *const *keys, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		size_t len = strlen(keys[i]);

		if (strncmp(line, keys[i], len) != 0)
			continue;
		if (line[len] == '=' || line[len] == ' ' ||
		    (line[len] == '[' && (strcmp(keys[i], "Name") == 0 || strcmp(keys[i], "Comment") == 0 ||
					  strcmp(keys[i], "GenericName") == 0)))
			return i;
	}
	return -1;
}

/*
 * dst written as src (may be NULL) with the keys of the [Desktop Entry]
 * group set (values NULL: removed), through a temporary file.
 */
static Bool writeKeyFile(const char *src, const char *dst, const char *const *keys, const char *const *values, int n)
{
	FILE *in = src ? fopen(src, "r") : NULL, *out;
	char *tmp = wstrprintf("%s.XXXXXX", dst), line[4096];
	Bool inGroup = False, done = False, ok;
	int fd = mkstemp(tmp), i;

	out = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (out == NULL) {
		if (fd >= 0)
			close(fd);
		if (in)
			fclose(in);
		wfree(tmp);
		return False;
	}
	while (in && fgets(line, sizeof(line), in)) {
		if (line[0] == '[') {
			if (inGroup && !done) {
				for (i = 0; i < n; i++)
					if (values[i]) {
						fprintf(out, "%s=", keys[i]);
						escapeValue(out, values[i]);
						fputc('\n', out);
					}
				done = True;
			}
			inGroup = strncmp(line, "[" DE "]", strlen(DE) + 2) == 0;
		} else if (inGroup && keyIndex(line, keys, n) >= 0) {
			continue;
		}
		fputs(line, out);
		if (line[0] && line[strlen(line) - 1] != '\n')
			fputc('\n', out);
	}
	if (!done) {
		if (!inGroup)
			fprintf(out, "%s[" DE "]\n", in ? "\n" : "");
		for (i = 0; i < n; i++)
			if (values[i]) {
				fprintf(out, "%s=", keys[i]);
				escapeValue(out, values[i]);
				fputc('\n', out);
			}
	}
	if (in)
		fclose(in);
	ok = fclose(out) == 0;
	ok = ok && rename(tmp, dst) == 0;
	if (!ok)
		unlink(tmp);
	wfree(tmp);
	return ok;
}

/* a file ID not taken by a user or system file: name.desktop, name-1.desktop... */
static char *uniqueFileId(const char *name, const char *sub, const char *ext)
{
	char *dir = userDataDir(sub), *clean = wstrdup(name && *name ? name : "item"), *s, *id = NULL;
	int k;

	for (s = clean; *s; s++)
		if (*s == '/' || *s == ' ')
			*s = '-';
	for (k = 0; id == NULL; k++) {
		char *c = k ? wstrprintf("%s-%d%s", clean, k, ext) : wstrprintf("%s%s", clean, ext);
		char *p = wstrprintf("%s/%s", dir, c), *sys = systemDataFile(sub, c);

		if (!isFile(p) && sys == NULL)
			id = c;
		else
			wfree(c);
		wfree(p);
		wfree(sys);
	}
	wfree(dir);
	wfree(clean);
	return id;
}

/* the user's copy of an entry, with these keys set */
static Bool writeEntry(WMAppMenuNode *n, const char *const *keys, const char *const *values, int count)
{
	char *dir = userDataDir("applications"), *dst = wstrprintf("%s/%s", dir, n->id);
	Bool ok = writeKeyFile(n->path, dst, keys, values, count);

	wfree(dst);
	wfree(dir);
	return ok;
}

/* the user's copy of a menu's .directory (a new one, put in the menu, when it has none) */
static Bool writeDirectory(W_XMLNode *root, WMAppMenuNode *n, const char *const *keys, const char *const *values,
			   int count)
{
	char *dir = userDataDir("desktop-directories"), *dst;
	Bool ok;

	if (n->directory == NULL) {
		static const char *const k[] = { "Type", "Name" };
		const char *v[2];
		char *file = uniqueFileId(n->id, "desktop-directories", ".directory");

		v[0] = "Directory";
		v[1] = n->name ? n->name : n->id;
		dst = wstrprintf("%s/%s", dir, file);
		ok = writeKeyFile(NULL, dst, k, v, 2);
		wfree(dst);
		addTextElement(xmlMenuOf(root, n), "Directory", file);
		n->directory = file;
		wfree(n->path);
		n->path = wstrprintf("%s/%s", dir, file);
		if (!ok) {
			wfree(dir);
			return False;
		}
	}
	dst = wstrprintf("%s/%s", dir, n->directory);
	ok = writeKeyFile(isFile(n->path) ? n->path : NULL, dst, keys, values, count);
	wfree(dst);
	wfree(dir);
	return ok;
}

Bool WMAppMenuSetVisible(WMAppMenuNode *n, Bool visible)
{
	W_XMLNode *root, *doc = userDocument(n, &root), *el;
	Bool ok = True;
	char *dir;

	if (n->kind == WMAppMenuEntry && n->parent) {
		static const char *const k[] = { "NoDisplay" };
		static const char *const v[] = { "false" };

		el = xmlMenuOf(root, n->parent);
		addFilename(el, n->id, visible ? "Include" : "Exclude");
		if (visible)
			ok = writeEntry(n, k, v, 1);
		dir = userDataDir("applications");
		addTextElement(el, "AppDir", dir);
		wfree(dir);
	} else if (n->kind == WMAppMenuMenu && n->parent) {
		static const char *const k[] = { "NoDisplay" };
		const char *v[1];

		el = xmlMenuOf(root, n);
		removeNamed(el, "Deleted", "NotDeleted");
		v[0] = visible ? "false" : "true";
		ok = writeDirectory(root, n, k, v, 1);
		dir = userDataDir("desktop-directories");
		addTextElement(el, "DirectoryDir", dir);
		wfree(dir);
	}
	return saveDocument(doc, root) && ok;
}

Bool WMAppMenuEditEntry(WMAppMenuNode *n, const char *icon, const char *name, const char *comment,
			const char *exec, Bool terminal)
{
	static const char *const k[] = { "Icon", "Name", "Comment", "Exec", "Terminal" };
	const char *v[5];
	W_XMLNode *root, *doc;
	Bool ok;
	char *dir;

	if (n->kind != WMAppMenuEntry)
		return False;
	v[0] = icon && *icon ? icon : NULL;
	v[1] = name ? name : "";
	v[2] = comment && *comment ? comment : NULL;
	v[3] = exec ? exec : "";
	v[4] = terminal ? "true" : "false";
	ok = writeEntry(n, k, v, 5);
	doc = userDocument(n, &root);
	dir = userDataDir("applications");
	if (n->parent)
		addTextElement(xmlMenuOf(root, n->parent), "AppDir", dir);
	wfree(dir);
	return saveDocument(doc, root) && ok;
}

Bool WMAppMenuEditMenu(WMAppMenuNode *n, const char *icon, const char *name, const char *comment)
{
	static const char *const k[] = { "Icon", "Name", "Comment" };
	const char *v[3];
	W_XMLNode *root, *doc;
	Bool ok;
	char *dir;

	if (n->kind != WMAppMenuMenu)
		return False;
	doc = userDocument(n, &root);
	v[0] = icon && *icon ? icon : NULL;
	v[1] = name ? name : "";
	v[2] = comment && *comment ? comment : NULL;
	ok = writeDirectory(root, n, k, v, 3);
	dir = userDataDir("desktop-directories");
	addTextElement(xmlMenuOf(root, n), "DirectoryDir", dir);
	wfree(dir);
	return saveDocument(doc, root) && ok;
}

Bool WMAppMenuNewEntry(WMAppMenuNode *menu, int at, const char *icon, const char *name, const char *comment,
		       const char *exec, Bool terminal)
{
	static const char *const k[] = { "Type", "Name", "Comment", "Icon", "Exec", "Terminal" };
	const char *v[6];
	char *id, *dir, *path;
	W_XMLNode *root, *doc;
	Slot slot;
	Bool ok;

	if (menu->kind != WMAppMenuMenu)
		return False;
	id = uniqueFileId(name, "applications", ".desktop");
	dir = userDataDir("applications");
	path = wstrprintf("%s/%s", dir, id);
	v[0] = "Application";
	v[1] = name ? name : "";
	v[2] = comment && *comment ? comment : NULL;
	v[3] = icon && *icon ? icon : NULL;
	v[4] = exec ? exec : "";
	v[5] = terminal ? "true" : "false";
	ok = writeKeyFile(NULL, path, k, v, 6);
	doc = userDocument(menu, &root);
	addFilename(xmlMenuOf(root, menu), id, "Include");
	slot.kind = WMAppMenuEntry;
	slot.id = id;
	positionItem(root, menu, NULL, slot, at);
	ok = saveDocument(doc, root) && ok;
	wfree(path);
	wfree(dir);
	wfree(id);
	return ok;
}

Bool WMAppMenuNewMenu(WMAppMenuNode *menu, int at, const char *icon, const char *name, const char *comment)
{
	static const char *const k[] = { "Type", "Name", "Comment", "Icon" };
	const char *v[4];
	char *file, *dir, *path, *id;
	W_XMLNode *root, *doc, *parent, *child, *dl;
	Slot slot;
	Bool ok;

	if (menu->kind != WMAppMenuMenu)
		return False;
	file = uniqueFileId(name, "desktop-directories", ".directory");
	dir = userDataDir("desktop-directories");
	path = wstrprintf("%s/%s", dir, file);
	v[0] = "Directory";
	v[1] = name ? name : "";
	v[2] = comment && *comment ? comment : NULL;
	v[3] = icon && *icon ? icon : NULL;
	ok = writeKeyFile(NULL, path, k, v, 4);
	id = wstrndup(file, strlen(file) - strlen(".directory"));
	doc = userDocument(menu, &root);
	parent = xmlMenuOf(root, menu);
	removeNamed(parent, "DefaultLayout", NULL);
	dl = W_XMLNew(parent, "DefaultLayout");
	W_XMLSetAttr(dl, "inline", "false");
	child = W_XMLNew(parent, "Menu");
	W_XMLNewText(child, "Name", id);
	W_XMLNewText(child, "Directory", file);
	slot.kind = WMAppMenuMenu;
	slot.id = id;
	positionItem(root, menu, NULL, slot, at);
	ok = saveDocument(doc, root) && ok;
	wfree(id);
	wfree(path);
	wfree(dir);
	wfree(file);
	return ok;
}

Bool WMAppMenuNewSeparator(WMAppMenuNode *menu, int at)
{
	W_XMLNode *root, *doc;
	Slot slot;

	if (menu->kind != WMAppMenuMenu)
		return False;
	doc = userDocument(menu, &root);
	slot.kind = WMAppMenuSeparator;
	slot.id = NULL;
	positionItem(root, menu, NULL, slot, at);
	return saveDocument(doc, root);
}

/* the menu's items without one (a separator taken out) */
static void layoutWithout(W_XMLNode *root, WMAppMenuNode *menu, WMAppMenuNode *gone)
{
	Slot *slots = wmalloc(sizeof(Slot) * (size_t)(menu->count + 1));
	int n = 0, i;

	for (i = 0; i < menu->count; i++)
		if (menu->items[i] != gone) {
			slots[n].kind = menu->items[i]->kind;
			slots[n].id = menu->items[i]->id;
			n++;
		}
	writeLayout(xmlMenuOf(root, menu), slots, n);
	wfree(slots);
}

Bool WMAppMenuDelete(WMAppMenuNode *n)
{
	W_XMLNode *root, *doc;
	Bool ok = True;

	if (n->parent == NULL)
		return False;
	if (n->kind == WMAppMenuEntry) {
		static const char *const k[] = { "Hidden" };
		static const char *const v[] = { "true" };

		return writeEntry(n, k, v, 1);
	}
	doc = userDocument(n, &root);
	if (n->kind == WMAppMenuMenu)
		W_XMLNew(xmlMenuOf(root, n), "Deleted");
	else
		layoutWithout(root, n->parent, n);
	return saveDocument(doc, root) && ok;
}

static Bool isAncestor(WMAppMenuNode *a, WMAppMenuNode *n)
{
	for (; n; n = n->parent)
		if (n == a)
			return True;
	return False;
}

Bool WMAppMenuMove(WMAppMenuNode *n, WMAppMenuNode *menu, int at)
{
	W_XMLNode *root, *doc;
	Slot slot;

	if (n->parent == NULL || menu == NULL || menu->kind != WMAppMenuMenu ||
	    (n->kind == WMAppMenuMenu && isAncestor(n, menu)))
		return False;
	doc = userDocument(n, &root);
	slot.kind = n->kind;
	slot.id = n->id;
	if (menu == n->parent) {
		positionItem(root, menu, n, slot, at);
		return saveDocument(doc, root);
	}
	if (n->kind == WMAppMenuEntry) {
		addFilename(xmlMenuOf(root, n->parent), n->id, "Exclude");
		addFilename(xmlMenuOf(root, menu), n->id, "Include");
	} else if (n->kind == WMAppMenuMenu) {
		char *old = menuPathOf(n), *to = menuPathOf(menu);
		char *new = *to ? wstrprintf("%s/%s", to, n->id) : wstrdup(n->id);
		W_XMLNode *mv = W_XMLNew(root, "Move");

		W_XMLNewText(mv, "Old", old);
		W_XMLNewText(mv, "New", new);
		wfree(old);
		wfree(to);
		wfree(new);
	} else {
		layoutWithout(root, n->parent, n);
	}
	positionItem(root, menu, NULL, slot, at);
	return saveDocument(doc, root);
}

/* the user's copy of a file that the system has too */
static char *userCopy(WMAppMenuNode *n)
{
	const char *sub = n->kind == WMAppMenuEntry ? "applications" : "desktop-directories";
	const char *id = n->kind == WMAppMenuEntry ? n->id : n->directory;
	char *home, *p, *sys;

	if (id == NULL || n->kind == WMAppMenuSeparator)
		return NULL;
	sys = systemDataFile(sub, id);
	if (sys == NULL)
		return NULL;
	wfree(sys);
	home = homeDir("XDG_DATA_HOME", ".local/share");
	p = wstrprintf("%s/%s/%s", home, sub, id);
	wfree(home);
	if (!isFile(p)) {
		wfree(p);
		return NULL;
	}
	return p;
}

Bool WMAppMenuCanRevert(WMAppMenuNode *n)
{
	char *p = userCopy(n);

	wfree(p);
	return p != NULL;
}

Bool WMAppMenuRevert(WMAppMenuNode *n)
{
	char *p = userCopy(n);
	Bool ok = p && unlink(p) == 0;

	wfree(p);
	return ok;
}

static void revertAll(WMAppMenuNode *n)
{
	int i;

	for (i = 0; i < n->count; i++)
		revertAll(n->items[i]);
	if (WMAppMenuCanRevert(n))
		WMAppMenuRevert(n);
}

Bool WMAppMenuRestoreSystem(WMAppMenuNode *root)
{
	char *path = userMenuFile();
	Bool ok;

	revertAll(treeRoot(root));
	ok = unlink(path) == 0 || errno == ENOENT;
	wfree(path);
	return ok;
}
