/*
 * icontheme.c -- the Icon Theme Specification
 *
 * Themes live in ~/.icons, $XDG_DATA_HOME/icons and $XDG_DATA_DIRS/icons;
 * index.theme lists their directories (size, scale, Fixed, Scalable or
 * Threshold) and the themes they inherit from. An icon is looked up in
 * the theme, then its parents, then hicolor, then the pixmaps of the data
 * folders (/pixmaps, /usr/share/pixmaps), at
 * the exact size when there is one, else the closest. Directory listings
 * are read once and kept, so a lookup costs a few hash probes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define OWN_THEME "Waymaker"	/* Waymaker's collection: chosen when no other is, and for what the others lack */

enum { DIR_FIXED, DIR_SCALABLE, DIR_THRESHOLD };

typedef struct {
	char *path;	/* subdirectory, "48x48/apps" */
	char *context;	/* "Applications", "Places"...: what its icons are for; may be NULL */
	int size, scale, minSize, maxSize, threshold, type;
	WMHashTable **listed;	/* by base directory, its listing there once read (NULL: not yet) */
} IconDir;

typedef struct {
	char *name;
	IconDir *dirs;
	int nDirs;
	char **inherits;
} Theme;

static const char *const extensions[] = { "png", "svg", "xpm", NULL };

static WMArray *baseDirs;	/* char*: where themes are */
static WMHashTable *themes;	/* name -> Theme* */
static WMHashTable *listings;	/* directory path -> WMHashTable of file names (or a marker) */
/* "theme/name/size/scale" -> the file found by findOne, or notFound: asked again, not looked for again */
static WMHashTable *found;
static char notFound[] = "";
static char *themeName;	/* chosen theme */
static char *forcedTheme;	/* WMSetIconThemeName */

static void addBase(const char *a, const char *b)
{
	char *dir = wstrprintf("%s%s", a, b);
	int i;
	struct stat st;
	size_t n = strlen(dir);

	/* "/usr/share/" + "/icons": no double slash */
	while (n > 1 && dir[n - 1] == '/')
		dir[--n] = 0;
	{
		char *dd;

		while ((dd = strstr(dir, "//")) != NULL)
			memmove(dd, dd + 1, strlen(dd));
	}

	for (i = 0; i < WMGetArrayItemCount(baseDirs); i++)
		if (strcmp(WMGetFromArray(baseDirs, i), dir) == 0) {
			wfree(dir);
			return;
		}
	if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode))
		WMAddToArray(baseDirs, dir);
	else
		wfree(dir);
}

static void initBases(void)
{
	const char *home = getenv("HOME");
	WMArray *dirs;
	int i;

	if (baseDirs)
		return;
	baseDirs = WMCreateArrayWithDestructor(8, wfree);
	themes = WMCreateHashTable(WMStringPointerHashCallbacks);
	listings = WMCreateHashTable(WMStringPointerHashCallbacks);
	/* the Icon Theme Specification's: $HOME/.icons, the icons of the data folders, /usr/share/pixmaps;
	 * and the pixmaps of every data folder, the packages' prefix among them (/usr/local on the BSDs) */
	if (home && *home)
		addBase(home, "/.icons");
	dirs = wxdgsearchpath(WXDGData, "icons");
	for (i = 0; i < (int)WMGetArrayItemCount(dirs); i++)
		addBase(WMGetFromArray(dirs, i), "");
	WMFreeArray(dirs);
	dirs = wxdgsearchpath(WXDGData, "pixmaps");
	for (i = 0; i < (int)WMGetArrayItemCount(dirs); i++)
		addBase(WMGetFromArray(dirs, i), "");
	WMFreeArray(dirs);
	addBase("/usr/share/pixmaps", "");
}

/* the file names of a directory, read once */
static WMHashTable *listing(const char *dir)
{
	WMHashTable *names = WMHashGet(listings, dir);
	DIR *d;
	struct dirent *de;

	if (names)
		return names;
	names = WMCreateHashTable(WMStringPointerHashCallbacks);
	if ((d = opendir(dir)) != NULL) {
		while ((de = readdir(d)) != NULL) {
			char *n;

			if (de->d_name[0] == '.')
				continue;
			n = wstrdup(de->d_name);
			WMHashInsert(names, n, n);
		}
		closedir(d);
	}
	WMHashInsert(listings, wstrdup(dir), names);
	return names;
}

/* name.png, name.svg or name.xpm in a listing: its file name in file */
static Bool fileListed(WMHashTable *names, const char *name, char *file, size_t size)
{
	size_t n = strlen(name);
	int i;

	if (WMCountHashTable(names) == 0 || n + 5 > size)
		return False;
	memcpy(file, name, n);
	file[n] = '.';
	for (i = 0; extensions[i]; i++) {
		strcpy(file + n + 1, extensions[i]);
		if (WMHashGet(names, file))
			return True;
	}
	return False;
}

/* name.png, name.svg or name.xpm in dir, as a new path */
static char *fileIn(const char *dir, const char *name)
{
	char file[512];

	return fileListed(listing(dir), name, file, sizeof(file)) ? wstrprintf("%s/%s", dir, file) : NULL;
}

/*
 * The same in a directory of a theme under one of the bases: its listing
 * kept with the directory, so that looking for an icon goes through the
 * theme's directories without making each one's path again
 */
static char *fileInTheme(Theme *t, IconDir *d, int base, const char *name)
{
	char file[512];

	if (d->listed == NULL)
		d->listed = wmalloc(sizeof(WMHashTable *) * (size_t)WMGetArrayItemCount(baseDirs));
	if (d->listed[base] == NULL) {
		char *dir = wstrprintf("%s/%s/%s", (char *)WMGetFromArray(baseDirs, base), t->name, d->path);

		d->listed[base] = listing(dir);
		wfree(dir);
	}
	if (!fileListed(d->listed[base], name, file, sizeof(file)))
		return NULL;
	return wstrprintf("%s/%s/%s/%s", (char *)WMGetFromArray(baseDirs, base), t->name, d->path, file);
}

/*
 * hicolor without its index.theme (a package of its own, that a small system
 * has not): programs put their icons there all the same, in the folders that
 * every index.theme of it lists
 */
static void hicolorDirs(Theme *t)
{
	static const char *const contexts[] = { "apps", "actions", "categories", "devices", "emblems", "mimetypes",
						"places", "status" };
	static const char *const titles[] = { "Applications", "Actions", "Categories", "Devices", "Emblems", "MimeTypes",
					      "Places", "Status" };
	static const int sizes[] = { 16, 22, 24, 32, 36, 48, 64, 72, 96, 128, 192, 256, 512 };
	enum { CONTEXTS = sizeof(contexts) / sizeof(contexts[0]), SIZES = sizeof(sizes) / sizeof(sizes[0]) };
	int c, i;

	t->dirs = wmalloc(sizeof(IconDir) * CONTEXTS * (SIZES + 2));
	for (i = 0; i < SIZES + 2; i++)
		for (c = 0; c < CONTEXTS; c++) {
			IconDir *d = &t->dirs[t->nDirs++];

			memset(d, 0, sizeof(*d));
			d->context = wstrdup(titles[c]);
			d->scale = 1;
			d->threshold = 2;
			if (i < SIZES) {
				d->path = wstrprintf("%dx%d/%s", sizes[i], sizes[i], contexts[c]);
				d->size = d->minSize = d->maxSize = sizes[i];
				d->type = DIR_THRESHOLD;
			} else {
				d->path = wstrprintf("%s/%s", i == SIZES ? "scalable" : "symbolic", contexts[c]);
				d->size = i == SIZES ? 128 : 16;
				d->minSize = 1;
				d->maxSize = 512;
				d->type = DIR_SCALABLE;
			}
		}
}

static Theme *loadTheme(const char *name)
{
	Theme *t = WMHashGet(themes, name);
	WMKeyFile *kf = NULL;
	char **dirs;
	int i, n;

	if (t)
		return t->dirs || t->inherits ? t : NULL;
	t = wmalloc(sizeof(Theme));
	t->name = wstrdup(name);
	WMHashInsert(themes, t->name, t);
	for (i = 0; i < WMGetArrayItemCount(baseDirs) && kf == NULL; i++) {
		char *path = wstrprintf("%s/%s/index.theme", (char *)WMGetFromArray(baseDirs, i), name);

		kf = WMReadKeyFile(path);
		wfree(path);
	}
	if (kf == NULL && strcmp(name, "hicolor") == 0)
		hicolorDirs(t);
	if (kf == NULL)
		return t->dirs ? t : NULL;
	t->inherits = WMKeyFileList(kf, "Icon Theme", "Inherits");
	dirs = WMKeyFileList(kf, "Icon Theme", "Directories");
	{
		/* scaled directories of newer themes */
		char **scaled = WMKeyFileList(kf, "Icon Theme", "ScaledDirectories");
		int ns = 0, nd = 0;

		while (dirs && dirs[nd])
			nd++;
		while (scaled && scaled[ns])
			ns++;
		if (ns) {
			dirs = wrealloc(dirs, sizeof(char *) * (size_t)(nd + ns + 1));
			for (i = 0; i < ns; i++)
				dirs[nd + i] = scaled[i];
			dirs[nd + ns] = NULL;
			wfree(scaled);
		} else {
			WMFreeStringList(scaled);
		}
	}
	for (n = 0; dirs && dirs[n]; n++)
		;
	t->dirs = wmalloc(sizeof(IconDir) * (size_t)(n ? n : 1));
	for (i = 0; i < n; i++) {
		IconDir *d = &t->dirs[t->nDirs];
		const char *type = WMKeyFileString(kf, dirs[i], "Type");

		d->size = WMKeyFileInt(kf, dirs[i], "Size", 0);
		if (d->size <= 0)
			continue;
		d->path = wstrdup(dirs[i]);
		if ((type = WMKeyFileString(kf, dirs[i], "Context")) != NULL && *type)
			d->context = wstrdup(type);
		type = WMKeyFileString(kf, dirs[i], "Type");
		d->scale = WMKeyFileInt(kf, dirs[i], "Scale", 1);
		d->minSize = WMKeyFileInt(kf, dirs[i], "MinSize", d->size);
		d->maxSize = WMKeyFileInt(kf, dirs[i], "MaxSize", d->size);
		d->threshold = WMKeyFileInt(kf, dirs[i], "Threshold", 2);
		d->type = type && strcmp(type, "Fixed") == 0 ? DIR_FIXED :
			type && strcmp(type, "Scalable") == 0 ? DIR_SCALABLE : DIR_THRESHOLD;
		t->nDirs++;
	}
	WMFreeStringList(dirs);
	WMFreeKeyFile(kf);
	return t;
}

static Bool dirMatchesSize(const IconDir *d, int size, int scale)
{
	if (d->scale != scale)
		return False;
	switch (d->type) {
	case DIR_FIXED:
		return d->size == size;
	case DIR_SCALABLE:
		return d->minSize <= size && size <= d->maxSize;
	default:
		return d->size - d->threshold <= size && size <= d->size + d->threshold;
	}
}

static int dirSizeDistance(const IconDir *d, int size, int scale)
{
	int want = size * scale;

	switch (d->type) {
	case DIR_FIXED:
		return abs(d->size * d->scale - want);
	case DIR_SCALABLE:
		if (want < d->minSize * d->scale)
			return d->minSize * d->scale - want;
		if (want > d->maxSize * d->scale)
			return want - d->maxSize * d->scale;
		return 0;
	default:
		if (want < (d->size - d->threshold) * d->scale)
			return d->minSize * d->scale - want;
		if (want > (d->size + d->threshold) * d->scale)
			return want - d->maxSize * d->scale;
		return 0;
	}
}

/* exact: only a directory of that size (its range) and scale, else NULL; else the closest */
static char *lookupInTheme(Theme *t, const char *name, int size, int scale, Bool exact)
{
	int i, j, pass, best = INT_MAX;
	char *found = NULL;

	for (i = 0; i < t->nDirs; i++) {
		if (!dirMatchesSize(&t->dirs[i], size, scale))
			continue;
		for (j = 0; j < WMGetArrayItemCount(baseDirs); j++) {
			char *f = fileInTheme(t, &t->dirs[i], j, name);

			if (f)
				return f;
		}
	}
	if (exact)
		return NULL;
	/*
	 * The closest size among the directories of the scale asked, and only
	 * when none has it among the others: "16@3x" (the drawing of 16, three
	 * times as dense) is not the drawing of 48 on a screen of scale 1, as
	 * KDE and GTK do not take it for one
	 */
	for (pass = 0; pass < 2 && found == NULL; pass++)
		for (i = 0; i < t->nDirs; i++) {
			int d;

			if ((t->dirs[i].scale == scale) != (pass == 0))
				continue;
			d = dirSizeDistance(&t->dirs[i], size, scale);
			if (d >= best)
				continue;
			for (j = 0; j < WMGetArrayItemCount(baseDirs); j++) {
				char *f = fileInTheme(t, &t->dirs[i], j, name);

				if (f) {
					wfree(found);
					found = f;
					best = d;
					break;
				}
			}
		}
	return found;
}

static char *lookupWithParents(const char *themeName, const char *name, int size, int scale, Bool exact, int depth,
			       WMHashTable *visited)
{
	Theme *t;
	char *f;
	int i;

	if (depth > 10 || WMHashGet(visited, themeName))
		return NULL;
	WMHashInsert(visited, themeName, (void *)themeName);
	t = loadTheme(themeName);
	if (t == NULL)
		return NULL;
	if ((f = lookupInTheme(t, name, size, scale, exact)) != NULL)
		return f;
	for (i = 0; t->inherits && t->inherits[i]; i++)
		if ((f = lookupWithParents(t->inherits[i], name, size, scale, exact, depth + 1, visited)) != NULL)
			return f;
	return NULL;
}

/* gtk-icon-theme-name of GTK, or Theme in [Icons] of KDE */
static const struct {
	const char *file, *group, *key;
} sources[] = {
	{ "gtk-4.0/settings.ini", "Settings", "gtk-icon-theme-name" },
	{ "gtk-3.0/settings.ini", "Settings", "gtk-icon-theme-name" },
	{ "kdeglobals", "Icons", "Theme" },
};

/* the files desktopTheme reads, added to paths: what to follow */
void W_AddIconThemeSources(WMArray *paths)
{
	size_t i;

	for (i = 0; i < sizeof(sources) / sizeof(sources[0]); i++)
		WMAddToArray(paths, wxdguserdir(WXDGConfig, sources[i].file));
}

static char *desktopTheme(void)
{
	char *base = wxdguserdir(WXDGConfig, NULL);
	char *theme = NULL;
	size_t i;

	for (i = 0; i < sizeof(sources) / sizeof(sources[0]) && theme == NULL; i++) {
		char *path = wstrprintf("%s/%s", base, sources[i].file);
		WMKeyFile *kf = WMReadKeyFile(path);

		wfree(path);
		if (kf) {
			const char *v = WMKeyFileString(kf, sources[i].group, sources[i].key);

			if (v && *v)
				theme = wstrdup(v);
			WMFreeKeyFile(kf);
		}
	}
	wfree(base);
	return theme;
}

/* the theme of the icons that come with the toolkit: in use when none other is chosen, and for what the others lack */
const char *WMDefaultIconThemeName(void)
{
	return OWN_THEME;
}

const char *WMGetIconThemeName(void)
{
	initBases();
	if (forcedTheme)
		return forcedTheme;
	if (themeName == NULL) {
		WMUserDefaults *ud = WMGetStandardUserDefaults();
		const char *v = ud ? WMGetUDStringForKey(ud, "IconTheme") : NULL;
		char *desk;

		if (v && *v && loadTheme(v))
			themeName = wstrdup(v);
		else if ((desk = desktopTheme()) != NULL && loadTheme(desk))
			themeName = desk;
		else {
			themeName = wstrdup(loadTheme(OWN_THEME) ? OWN_THEME : "hicolor");
		}
	}
	return themeName;
}

/*
 * The theme chosen read again (the defaults or the desktop's settings
 * changed: a dark palette with the dark variant of its icons): True when
 * it is another
 */
Bool W_ReloadIconThemeName(void)
{
	char *before = themeName;
	Bool changed;

	themeName = NULL;
	changed = before != NULL && strcmp(before, WMGetIconThemeName()) != 0;	/* never read: nothing drawn with it */
	wfree(before);
	return changed;
}

void WMSetIconThemeName(const char *theme)
{
	wfree(forcedTheme);
	forcedTheme = theme ? wstrdup(theme) : NULL;
}

static char *lookOne(const char *name, int size, int scale);

/* the file of name in the themes (a new string; NULL: none), once looked for, remembered */
static char *findOne(const char *name, int size, int scale)
{
	char *key = wstrprintf("%s/%s/%d/%d", WMGetIconThemeName(), name, size, scale), *f;

	if (found == NULL)
		found = WMCreateHashTable(WMStringPointerHashCallbacks);
	f = WMHashGet(found, key);
	if (f != NULL) {
		wfree(key);
		return f == notFound ? NULL : wstrdup(f);
	}
	f = lookOne(name, size, scale);
	WMHashInsert(found, key, f ? wstrdup(f) : notFound);
	return f;
}

static char *lookOne(const char *name, int size, int scale)
{
	WMHashTable *visited = WMCreateHashTable(WMStringPointerHashCallbacks);
	char *f = lookupWithParents(WMGetIconThemeName(), name, size, scale, False, 0, visited);
	int i;

	if (f == NULL)
		f = lookupWithParents("hicolor", name, size, scale, False, 0, visited);
	if (f == NULL)
		f = lookupWithParents(OWN_THEME, name, size, scale, False, 0, visited);
	WMFreeHashTable(visited);
	/* unthemed: the root of the base directories, /usr/share/pixmaps */
	for (i = 0; f == NULL && i < WMGetArrayItemCount(baseDirs); i++)
		f = fileIn(WMGetFromArray(baseDirs, i), name);
	return f;
}

/*
 * Window Maker's IconPath: directories of icons besides the icon theme
 * (the Waymaker domain or WMGLOBAL), the name as a file there, or with
 * .png, .svg or .xpm after it.
 */
static char *inIconPath(const char *name)
{
	static const char *const exts[] = { "", ".png", ".svg", ".xpm", NULL };
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	WMPropList *path = ud ? WMGetUDObjectForKey(ud, "IconPath") : NULL;
	int i, e;

	for (i = 0; path && WMIsPLArray(path) && i < WMGetPropListItemCount(path); i++) {
		WMPropList *v = WMGetFromPLArray(path, i);
		char *dir = v && WMIsPLString(v) ? wexpandpath(WMGetFromPLString(v)) : NULL;

		for (e = 0; dir && exts[e]; e++) {
			char *f = wstrprintf("%s/%s%s", dir, name, exts[e]);
			struct stat st;

			if (stat(f, &st) == 0 && S_ISREG(st.st_mode)) {
				wfree(dir);
				return f;
			}
			wfree(f);
		}
		wfree(dir);
	}
	return NULL;
}

char *WMFindExactIconFile(const char *name, int size, int scale)
{
	char *f;

	if (name == NULL || *name == 0)
		return NULL;
	if (name[0] == '/')
		return access(name, R_OK) == 0 ? wstrdup(name) : NULL;
	initBases();
	if (size < 1)
		size = 1;
	if (scale < 1)
		scale = 1;
	if ((f = findOne(name, size, scale)) != NULL)
		return f;
	return inIconPath(name);
}

char *WMFindIconFile(const char *name, int size, int scale)
{
	char *f, *copy, *dash;

	if (name == NULL || *name == 0)
		return NULL;
	if (name[0] == '/')
		return access(name, R_OK) == 0 ? wstrdup(name) : NULL;
	if ((f = WMFindExactIconFile(name, size, scale)) != NULL)
		return f;
	if (size < 1)
		size = 1;
	if (scale < 1)
		scale = 1;
	/* a name with an extension written by mistake: "firefox.png" */
	{
		const char *dot = strrchr(name, '.');

		if (dot && (strcmp(dot, ".png") == 0 || strcmp(dot, ".svg") == 0 || strcmp(dot, ".xpm") == 0)) {
			copy = wstrndup(name, (size_t)(dot - name));
			f = findOne(copy, size, scale);
			wfree(copy);
			if (f)
				return f;
		}
	}
	/* the generic fallback: "network-wireless-signal" -> "network-wireless" -> "network" */
	copy = wstrdup(name);
	while (f == NULL && (dash = strrchr(copy, '-')) != NULL) {
		*dash = 0;
		f = findOne(copy, size, scale);
	}
	wfree(copy);
	return f;
}

static WMArray *themeChain(void);
static int compareStrings(const void *a, const void *b);

/* --- the files of the themes forgotten, the folders they are in ----------------------- */

void WMForgetIconThemes(void)
{
	WMHashEnumerator en, in;
	void *item, *key, *name;
	int i;

	if (baseDirs == NULL)
		return;
	if (found) {
		en = WMEnumerateHashTable(found);
		while (WMNextHashEnumeratorItemAndKey(&en, &item, &key)) {
			if (item != notFound)
				wfree(item);
			wfree(key);
		}
		WMFreeHashTable(found);
		found = NULL;
	}
	en = WMEnumerateHashTable(listings);
	while (WMNextHashEnumeratorItemAndKey(&en, &item, &key)) {
		in = WMEnumerateHashTable(item);
		while ((name = WMNextHashEnumeratorItem(&in)) != NULL)
			wfree(name);
		WMFreeHashTable(item);
		wfree(key);
	}
	WMFreeHashTable(listings);
	en = WMEnumerateHashTable(themes);
	while ((item = WMNextHashEnumeratorItem(&en)) != NULL) {
		Theme *t = item;

		for (i = 0; i < t->nDirs; i++) {
			wfree(t->dirs[i].path);
			wfree(t->dirs[i].context);
			wfree(t->dirs[i].listed);	/* the listings themselves were freed above */
		}
		wfree(t->dirs);
		WMFreeStringList(t->inherits);
		wfree(t->name);
		wfree(t);
	}
	WMFreeHashTable(themes);
	WMFreeArray(baseDirs);
	baseDirs = NULL;
	wfree(themeName);
	themeName = NULL;
}

/* the folders the icons shown come from: the bases, the themes of the chain and their subfolders there are */
WMArray *WMListIconFolders(void)
{
	WMArray *chain, *out = WMCreateArrayWithDestructor(64, wfree);
	int b, i, j;

	initBases();
	chain = themeChain();
	for (b = 0; b < WMGetArrayItemCount(baseDirs); b++) {
		const char *base = WMGetFromArray(baseDirs, b);

		if (access(base, R_OK) != 0)
			continue;
		WMAddToArray(out, wstrdup(base));
		for (i = 0; i < WMGetArrayItemCount(chain); i++) {
			Theme *t = WMGetFromArray(chain, i);
			char *dir = wstrprintf("%s/%s", base, t->name);

			if (access(dir, R_OK) != 0) {
				wfree(dir);
				continue;
			}
			for (j = 0; j < t->nDirs; j++) {
				char *sub = wstrprintf("%s/%s", dir, t->dirs[j].path), *slash;

				if (access(sub, R_OK) == 0) {
					WMAddToArray(out, wstrdup(sub));
				} else if ((slash = strrchr(sub, '/')) != NULL) {
					/* not there yet: the one it would be made in */
					*slash = 0;
					if (access(sub, R_OK) == 0)
						WMAddToArray(out, wstrdup(sub));
				}
				wfree(sub);
			}
			WMAddToArray(out, dir);
		}
	}
	WMFreeArray(chain);
	return out;
}

char *WMIconThemeTitle(const char *id)
{
	char *title = NULL;
	int i;

	initBases();
	for (i = 0; i < WMGetArrayItemCount(baseDirs) && title == NULL; i++) {
		char *path = wstrprintf("%s/%s/index.theme", (char *)WMGetFromArray(baseDirs, i), id);
		WMKeyFile *kf = WMReadKeyFile(path);
		const char *name = kf ? WMKeyFileLocaleString(kf, "Icon Theme", "Name") : NULL;

		if (name && *name)
			title = wstrdup(name);
		if (kf)
			WMFreeKeyFile(kf);
		wfree(path);
	}
	return title ? title : wstrdup(id);
}

/* a theme of icons: not hicolor (what every theme falls back to), not one of pointers alone */
WMArray *WMListIconThemes(void)
{
	WMArray *out = WMCreateArrayWithDestructor(16, wfree);
	int b, i;

	initBases();
	for (b = 0; b < WMGetArrayItemCount(baseDirs); b++) {
		DIR *d = opendir(WMGetFromArray(baseDirs, b));
		struct dirent *e;

		while (d && (e = readdir(d)) != NULL) {
			Theme *t;

			if (e->d_name[0] == '.' || strcmp(e->d_name, "hicolor") == 0)
				continue;
			for (i = 0; i < WMGetArrayItemCount(out) && strcmp(WMGetFromArray(out, i), e->d_name) != 0; i++)
				;
			if (i < WMGetArrayItemCount(out) || (t = loadTheme(e->d_name)) == NULL || t->nDirs == 0)
				continue;
			WMAddToArray(out, wstrdup(e->d_name));
		}
		if (d)
			closedir(d);
	}
	WMSortArray(out, compareStrings);
	return out;
}

/* --- the icons there are (the icon chooser) ------------------------------------ */

/* the themes looked in, in order: the chosen one, its parents, hicolor */
static void chainOf(const char *name, WMArray *out, int depth)
{
	Theme *t;
	int i;

	if (depth > 10)
		return;
	for (i = 0; i < WMGetArrayItemCount(out); i++)
		if (strcmp(((Theme *)WMGetFromArray(out, i))->name, name) == 0)
			return;
	if ((t = loadTheme(name)) == NULL)
		return;
	WMAddToArray(out, t);
	for (i = 0; t->inherits && t->inherits[i]; i++)
		chainOf(t->inherits[i], out, depth + 1);
}

static WMArray *themeChain(void)
{
	WMArray *chain = WMCreateArray(8);

	initBases();
	chainOf(WMGetIconThemeName(), chain, 0);
	chainOf("hicolor", chain, 0);
	chainOf(OWN_THEME, chain, 0);
	return chain;
}

/*
 * Of names in order of preference (a file's: its folder's own, its type's,
 * the generic one), the one to draw at size: theme by theme (the one in
 * use, then those it comes from), the first of them it has at that size,
 * else the first it has at another. So a theme that has only some of them
 * big (Cupertino-nord's folder, not its inode-directory) draws one of its
 * own there, not its small one stretched. A new string; NULL: none.
 */
char *WMChooseIconName(WMArray *names, int size, int scale)
{
	WMArray *chain;
	char *chosen = NULL;
	int exact, t, i;

	if (names == NULL || WMGetArrayItemCount(names) == 0)
		return NULL;
	if (size < 1)
		size = 1;
	if (scale < 1)
		scale = 1;
	chain = themeChain();
	for (t = 0; t < WMGetArrayItemCount(chain) && chosen == NULL; t++)
		for (exact = 1; exact >= 0 && chosen == NULL; exact--)
			for (i = 0; i < WMGetArrayItemCount(names) && chosen == NULL; i++) {
				const char *n = WMGetFromArray(names, i);
				char *f = n && *n ? lookupInTheme(WMGetFromArray(chain, t), n, size, scale, exact) : NULL;

				if (f) {
					chosen = wstrdup(n);
					wfree(f);
				}
			}
	WMFreeArray(chain);
	return chosen;
}

static int compareStrings(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

/* the names of a directory's icons (name.png, .svg, .xpm) added to a set */
static void namesIn(const char *dir, WMHashTable *set, WMArray *out)
{
	WMHashEnumerator en = WMEnumerateHashTable(listing(dir));
	char *file;

	while ((file = WMNextHashEnumeratorKey(&en)) != NULL) {
		const char *dot = strrchr(file, '.');
		char *name;
		int e;

		if (dot == NULL || dot == file)
			continue;
		for (e = 0; extensions[e] && strcmp(dot + 1, extensions[e]) != 0; e++)
			;
		if (extensions[e] == NULL)
			continue;
		name = wstrndup(file, (size_t)(dot - file));
		if (WMHashGet(set, name)) {
			wfree(name);
			continue;
		}
		WMHashInsert(set, name, name);
		WMAddToArray(out, name);
	}
}

WMArray *WMListIconContexts(void)
{
	WMArray *chain = themeChain(), *out = WMCreateArrayWithDestructor(16, wfree);
	int i, j, k;

	for (i = 0; i < WMGetArrayItemCount(chain); i++) {
		Theme *t = WMGetFromArray(chain, i);

		for (j = 0; j < t->nDirs; j++) {
			const char *c = t->dirs[j].context;

			if (c == NULL)
				continue;
			for (k = 0; k < WMGetArrayItemCount(out) && strcmp(WMGetFromArray(out, k), c) != 0; k++)
				;
			if (k == WMGetArrayItemCount(out))
				WMAddToArray(out, wstrdup(c));
		}
	}
	WMFreeArray(chain);
	WMSortArray(out, compareStrings);
	return out;
}

WMArray *WMListIconNames(const char *context)
{
	WMArray *chain = themeChain(), *out = WMCreateArrayWithDestructor(256, wfree);
	WMHashTable *set = WMCreateHashTable(WMStringPointerHashCallbacks);
	Bool pixmaps = context && strcmp(context, WM_ICON_CONTEXT_PIXMAPS) == 0;
	int i, j, b;

	for (i = 0; !pixmaps && i < WMGetArrayItemCount(chain); i++) {
		Theme *t = WMGetFromArray(chain, i);

		for (j = 0; j < t->nDirs; j++) {
			if (context && (t->dirs[j].context == NULL || strcmp(t->dirs[j].context, context) != 0))
				continue;
			for (b = 0; b < WMGetArrayItemCount(baseDirs); b++) {
				char *dir = wstrprintf("%s/%s/%s", (char *)WMGetFromArray(baseDirs, b), t->name,
						       t->dirs[j].path);

				namesIn(dir, set, out);
				wfree(dir);
			}
		}
	}
	/* unthemed: the files at the root of the base directories, the pixmaps folders */
	for (b = 0; (context == NULL || pixmaps) && b < WMGetArrayItemCount(baseDirs); b++)
		namesIn(WMGetFromArray(baseDirs, b), set, out);
	WMFreeHashTable(set);	/* the names belong to out */
	WMFreeArray(chain);
	WMSortArray(out, compareStrings);
	return out;
}
