/*
 * icons.c -- the icons of the files in the Explorer's side bar: wmedit's
 * own, vectors drawn again at the window's zoom.  A file is known by its
 * name alone (nothing is read): the kinds that are no language (an image,
 * an archive, git's files...) drawn by hand in data/icons/files, then the
 * language of the editor it is in (data/icons/langs, made by
 * tools/mkicons from the table of the languages), else a plain page.
 *
 * The icons are found beside the program (the tree it was built in) or
 * where it is installed (WMEDIT_DATA).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmedit.h"
#include "../lang/lang.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#ifndef WMEDIT_DATA
#define WMEDIT_DATA "/usr/share/waymaker/wmedit"
#endif

/* the kinds by suffix: the icon of data/icons/files */
static const struct {
	const char *icon, *suffixes;
} kinds[] = {
	{ "image", " png jpg jpeg gif bmp webp ico icns tif tiff svg svgz xpm xbm xcf avif heic psd qoi tga ppm pgm pbm " },
	{ "archive", " zip tar gz tgz xz txz bz2 tbz zst tzst 7z rar lz lzma lz4 z deb rpm apk jar war iso cab " },
	{ "audio", " mp3 ogg oga flac wav opus m4a aac wma mid midi aiff " },
	{ "video", " mp4 mkv webm avi mov m4v ogv wmv flv mpg mpeg " },
	{ "pdf", " pdf " },
	{ "font", " ttf otf woff woff2 pcf bdf pfb " },
	{ "binary", " o so a exe dll bin elf class pyc pyo wasm out obj lib dylib ko " },
	{ "lock", " lock " },
	{ "config", " conf cfg env editorconfig clang-format clang-tidy " },
};

/* the folder of the icons: "" until looked for, then where they are (or
 * "-": nowhere) */
static char iconDir[PATH_MAX + 32];

static int isDir(const char *path)
{
	char probe[PATH_MAX + 32];

	snprintf(probe, sizeof probe, "%s/files/file.svg", path);
	return access(probe, R_OK) == 0;
}

static const char *iconsDir(void)
{
	char exe[PATH_MAX], *slash;
	ssize_t n;

	if (iconDir[0])
		return iconDir[0] == '-' ? NULL : iconDir;
	strcpy(iconDir, "-");
	n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n > 0) {
		exe[n] = 0;
		if ((slash = strrchr(exe, '/')) != NULL)
			*slash = 0;
		/* the tree it was built in: wmedit beside data, a test in tests/ */
		snprintf(iconDir, sizeof iconDir, "%s/data/icons", exe);
		if (isDir(iconDir))
			return iconDir;
		snprintf(iconDir, sizeof iconDir, "%s/../data/icons", exe);
		if (isDir(iconDir))
			return iconDir;
	}
	snprintf(iconDir, sizeof iconDir, "%s/icons", WMEDIT_DATA);
	if (isDir(iconDir))
		return iconDir;
	strcpy(iconDir, "-");
	return NULL;
}

/* an icon of wmedit's own (data/icons: "dialogs/encoding"), drawn as
 * shapes where it is painted: NULL if it is not there */
WMPixmap *icons_own(const char *name, int size)
{
	const char *where = iconsDir();
	char path[PATH_MAX + 80];

	if (where == NULL)
		return NULL;
	snprintf(path, sizeof path, "%s/%s.svg", where, name);
	if (access(path, R_OK) != 0)
		return NULL;
	return WMCreateScalableIconPixmap(scr, path, size);
}

/* word, in any case, one of the words of list (" a b c ") */
static int inList(const char *list, const char *word)
{
	char w[24];
	size_t i, n = strlen(word);

	if (n + 3 > sizeof w)
		return 0;
	w[0] = ' ';
	for (i = 0; i < n; i++)
		w[i + 1] = (char)(word[i] >= 'A' && word[i] <= 'Z' ? word[i] + 32 : word[i]);
	w[n + 1] = ' ';
	w[n + 2] = 0;
	return strstr(list, w) != NULL;
}

/* the icon of a name: "files/NAME" or "langs/NAME" */
const char *icons_name(const char *name, int dir, int open)
{
	static char out[64];
	const char *dot = strrchr(name, '.');
	size_t k;
	int id;

	if (dir)
		return open ? "files/folder-open" : "files/folder";
	if (strncmp(name, ".git", 4) == 0 && name[4] != 0)
		return "files/git";	/* .gitignore, .gitattributes, .gitmodules */
	if (strncasecmp(name, "readme", 6) == 0)
		return "files/readme";
	if (strncasecmp(name, "license", 7) == 0 || strncasecmp(name, "licence", 7) == 0 ||
	    strncasecmp(name, "copying", 7) == 0)
		return "files/license";
	if (dot && dot[1])
		for (k = 0; k < sizeof kinds / sizeof kinds[0]; k++)
			if (inList(kinds[k].suffixes, dot + 1)) {
				snprintf(out, sizeof out, "files/%s", kinds[k].icon);
				return out;
			}
	if ((id = lang_by_name(name)) != 0) {
		snprintf(out, sizeof out, "langs/%s", lang_id(id));
		return out;
	}
	return "files/file";
}

/* the pixmaps made, by icon and size: a few dozen kinds in a project */
static struct {
	char name[64];
	int size;
	WMPixmap *pixmap;
} cache[256];
static int cached;

WMPixmap *icons_pixmap(const char *name, int dir, int open, int size)
{
	const char *icon = icons_name(name, dir, open), *where = iconsDir();
	char path[PATH_MAX + 80];
	int i;

	for (i = 0; i < cached; i++)
		if (cache[i].size == size && strcmp(cache[i].name, icon) == 0)
			return cache[i].pixmap;
	if (where == NULL)
		return NULL;
	snprintf(path, sizeof path, "%s/%s.svg", where, icon);
	if (access(path, R_OK) != 0)	/* a language made after the icons: a page */
		snprintf(path, sizeof path, "%s/files/file.svg", where);
	if (cached == (int)(sizeof cache / sizeof cache[0]))
		return NULL;
	snprintf(cache[cached].name, sizeof cache[cached].name, "%s", icon);	/* asked for: found once */
	cache[cached].size = size;
	cache[cached].pixmap = WMCreateScalableIconPixmap(scr, path, size);
	if (cache[cached].pixmap)	/* glyphs in their colours: no outline around them */
		WMSetPixmapOutlined(cache[cached].pixmap, False);
	return cache[cached++].pixmap;
}
