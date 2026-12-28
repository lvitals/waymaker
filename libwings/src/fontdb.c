/*
 * fontdb.c -- the fonts installed on the system
 *
 * Finds the OpenType and TrueType files in the XDG font directories
 * ($XDG_DATA_HOME/fonts, ~/.fonts, $XDG_DATA_DIRS/fonts), reads the
 * family, weight and slant of each face, and keeps the result in
 * $XDG_CACHE_HOME/waymaker/fonts so later runs only stat the files.
 * Faces are mapped on first use. The scan happens once, the first time a
 * font that is not built in is asked for or a glyph is missing.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WSystemFonts.h>

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define CACHE_MAGIC "waymaker-fonts 2"	/* 2: color bitmap fonts (emoji) are listed */
#define MAX_DEPTH 8
#define MAX_FALLBACK_TRIES 400

typedef struct FontEntry {
	char *path;
	int index;
	char *family;
	int weight;
	Bool italic, mono;
	long long size, mtime;
	W_FontFile *file;
	Bool failed;	/* could not be opened */
	struct FontEntry *sameFile;	/* read from the cache: the next face of the same file */
	Bool taken;	/* read from the cache: its file is still there, unchanged */
} FontEntry;

static WMArray *entries;	/* FontEntry* */
static Bool scanned;
static unsigned short blockFont[0x1100];	/* cp >> 8 -> entry index + 1 that had a glyph */
static unsigned missing[4096];	/* code points no installed font has (+1, open addressing) */

/* --- the cache file ---------------------------------------------------- */

static char *cachePath(void)
{
	const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");

	if (xdg && *xdg)
		return wstrconcat((char *)xdg, "/waymaker/fonts");
	if (home && *home)
		return wstrconcat((char *)home, "/.cache/waymaker/fonts");
	return NULL;
}

static void freeEntry(void *p)
{
	FontEntry *e = p;

	W_CloseFontFile(e->file);
	wfree(e->path);
	wfree(e->family);
	wfree(e);
}

/* old entries by path, to reuse those whose file did not change */
static WMHashTable *loadCache(WMArray *keep)
{
	WMHashTable *byPath = WMCreateHashTable(WMStringPointerHashCallbacks);
	char *path = cachePath(), line[4096];
	FILE *fp = path ? fopen(path, "r") : NULL;

	wfree(path);
	if (fp == NULL)
		return byPath;
	if (fgets(line, sizeof(line), fp) == NULL || strncmp(line, CACHE_MAGIC, strlen(CACHE_MAGIC)) != 0) {
		fclose(fp);
		return byPath;
	}
	while (fgets(line, sizeof(line), fp)) {
		char *f[8], *s = line;
		int n = 0;
		FontEntry *e;
		size_t len = strlen(line);

		if (len && line[len - 1] == '\n')
			line[len - 1] = 0;
		while (n < 8) {
			f[n++] = s;
			s = strchr(s, '\t');
			if (s == NULL)
				break;
			*s++ = 0;
		}
		if (n != 8)
			continue;
		e = wmalloc(sizeof(FontEntry));
		e->size = strtoll(f[0], NULL, 10);
		e->mtime = strtoll(f[1], NULL, 10);
		e->index = atoi(f[2]);
		e->weight = atoi(f[3]);
		e->italic = atoi(f[4]) != 0;
		e->mono = atoi(f[5]) != 0;
		e->family = wstrdup(f[6]);
		e->path = wstrdup(f[7]);
		WMAddToArray(keep, e);	/* owns it until the scan sorts things out */
		{
			/* the faces of a file chained, in their order: found at once by its path */
			FontEntry *first = WMHashGet(byPath, e->path);

			if (first == NULL) {
				WMHashInsert(byPath, e->path, e);
			} else {
				while (first->sameFile)
					first = first->sameFile;
				first->sameFile = e;
			}
		}
	}
	fclose(fp);
	return byPath;
}

static void saveCache(void)
{
	char *path = cachePath(), *tmp, *slash;
	FILE *fp;
	int i;

	if (path == NULL)
		return;
	/* create $XDG_CACHE_HOME/waymaker (and the cache directory itself) */
	slash = strrchr(path, '/');
	*slash = 0;
	{
		char *dir = wstrdup(path), *up = strrchr(dir, '/');

		if (up) {
			*up = 0;
			mkdir(dir, 0700);
		}
		wfree(dir);
	}
	mkdir(path, 0700);
	*slash = '/';
	tmp = wstrconcat(path, ".new");
	fp = fopen(tmp, "w");
	if (fp) {
		fprintf(fp, "%s\n", CACHE_MAGIC);
		for (i = 0; i < WMGetArrayItemCount(entries); i++) {
			FontEntry *e = WMGetFromArray(entries, i);

			fprintf(fp, "%lld\t%lld\t%d\t%d\t%d\t%d\t%s\t%s\n", e->size, e->mtime, e->index, e->weight,
				e->italic ? 1 : 0, e->mono ? 1 : 0, e->family, e->path);
		}
		if (fclose(fp) == 0)
			rename(tmp, path);
		else
			remove(tmp);
	}
	wfree(tmp);
	wfree(path);
}

/* --- scanning ----------------------------------------------------------- */

static Bool isFontFile(const char *name)
{
	const char *dot = strrchr(name, '.');

	return dot && (strcasecmp(dot, ".ttf") == 0 || strcasecmp(dot, ".otf") == 0 ||
		       strcasecmp(dot, ".ttc") == 0 || strcasecmp(dot, ".otc") == 0);
}

static void addFile(const char *path, const struct stat *st, WMHashTable *old, WMArray *oldList,
		    Bool *dirty)
{
	FontEntry *e = WMHashGet(old, path);

	(void)oldList;
	if (e && e->taken)
		return;	/* the same path again: its faces are in already */
	if (e && e->size == (long long)st->st_size && e->mtime == (long long)st->st_mtime) {
		/* unchanged: take every face of this file from the cache */
		for (; e; e = e->sameFile) {
			e->taken = True;
			WMAddToArray(entries, e);
		}
		return;
	}
	{
		W_FontFileInfo info[64];
		int n = W_ReadFontFileInfo(path, info, 64), k;

		*dirty = True;
		for (k = 0; k < n; k++) {
			FontEntry *ne = wmalloc(sizeof(FontEntry));

			ne->path = wstrdup(path);
			ne->index = k;
			ne->family = wstrdup(info[k].family);
			ne->weight = info[k].weight;
			ne->italic = info[k].italic != 0;
			ne->mono = info[k].mono != 0;
			ne->size = (long long)st->st_size;
			ne->mtime = (long long)st->st_mtime;
			WMAddToArray(entries, ne);
		}
	}
}

static void scanDir(const char *dir, int depth, WMHashTable *old, WMArray *oldList, Bool *dirty)
{
	DIR *d;
	struct dirent *de;

	if (depth > MAX_DEPTH || (d = opendir(dir)) == NULL)
		return;
	while ((de = readdir(d)) != NULL) {
		struct stat st;
		char *path;

		if (de->d_name[0] == '.')
			continue;
		path = wstrconcat((char *)dir, "/");
		{
			char *full = wstrconcat(path, de->d_name);

			wfree(path);
			path = full;
		}
		if (stat(path, &st) == 0) {
			if (S_ISDIR(st.st_mode))
				scanDir(path, depth + 1, old, oldList, dirty);
			else if (S_ISREG(st.st_mode) && isFontFile(de->d_name))
				addFile(path, &st, old, oldList, dirty);
		}
		wfree(path);
	}
	closedir(d);
}

static void addDir(WMArray *dirs, const char *base, const char *sub)
{
	char *dir = wstrconcat((char *)base, (char *)sub);
	int i;

	for (i = 0; i < WMGetArrayItemCount(dirs); i++)
		if (strcmp(WMGetFromArray(dirs, i), dir) == 0) {
			wfree(dir);
			return;
		}
	WMAddToArray(dirs, dir);
}

static void scan(void)
{
	WMArray *dirs = WMCreateArrayWithDestructor(8, wfree), *oldList;
	WMHashTable *old;
	WMArray *fontDirs = wxdgsearchpath(WXDGData, "fonts");
	const char *home = getenv("HOME");
	Bool dirty = False;
	int i;

	scanned = True;
	entries = WMCreateArrayWithDestructor(256, freeEntry);
	/* the user's fonts, then the older ~/.fonts, then the system's */
	for (i = 0; i < (int)WMGetArrayItemCount(fontDirs); i++) {
		addDir(dirs, WMGetFromArray(fontDirs, i), "");
		if (i == 0 && home && *home)
			addDir(dirs, home, "/.fonts");
	}
	WMFreeArray(fontDirs);

	oldList = WMCreateArray(256);
	old = loadCache(oldList);
	for (i = 0; i < WMGetArrayItemCount(dirs); i++)
		scanDir(WMGetFromArray(dirs, i), 0, old, oldList, &dirty);
	/* entries of files that are gone */
	for (i = 0; i < WMGetArrayItemCount(oldList); i++) {
		FontEntry *e = WMGetFromArray(oldList, i);

		if (!e->taken) {
			dirty = True;
			freeEntry(e);
		} else {
			e->sameFile = NULL;
		}
	}
	WMFreeHashTable(old);
	WMFreeArray(oldList);
	WMFreeArray(dirs);
	if (dirty)
		saveCache();
}

static WMArray *allEntries(void)
{
	if (!scanned)
		scan();
	return entries;
}

/* --- queries ------------------------------------------------------------ */

static W_FontFile *entryFile(FontEntry *e)
{
	if (e->file == NULL && !e->failed) {
		e->file = W_OpenFontFile(e->path, e->index);
		e->failed = e->file == NULL;
	}
	return e->file;
}

/* how far a face is from a style; lower is better */
static int styleDistance(const FontEntry *e, int style)
{
	int wantWeight = (style & W_FONT_BOLD) ? 700 : 400;
	int d = abs(e->weight - wantWeight);

	if (((style & W_FONT_ITALIC) != 0) != e->italic)
		d += 1000;
	return d;
}

W_FontFile *W_FindSystemFont(const char *family, int style, char **realFamily, Bool *mono)
{
	WMArray *all = allEntries();
	FontEntry *best = NULL;
	int bestD = 0x7fffffff;
	int i;

	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		FontEntry *e = WMGetFromArray(all, i);
		int d;

		if (strcasecmp(e->family, family) != 0)
			continue;
		d = styleDistance(e, style);
		if (d < bestD && entryFile(e)) {
			bestD = d;
			best = e;
		}
	}
	if (best == NULL)
		return NULL;
	if (realFamily)
		*realFamily = best->family;
	if (mono)
		*mono = best->mono || W_FontFileIsFixedPitch(best->file);
	return best->file;
}

/* the first of these families that is installed */
const char *W_PreferredSystemFamily(const char *const *families)
{
	WMArray *all = allEntries();
	int k;
	int i;

	for (k = 0; families[k]; k++)
		for (i = 0; i < WMGetArrayItemCount(all); i++) {
			FontEntry *e = WMGetFromArray(all, i);

			if (strcasecmp(e->family, families[k]) == 0 && entryFile(e))
				return e->family;
		}
	return NULL;
}

static Bool isMissing(unsigned cp, Bool add)
{
	unsigned i = (cp * 2654435761u) & 4095, n;

	for (n = 0; n < 4096; n++, i = (i + 1) & 4095) {
		if (missing[i] == cp + 1)
			return True;
		if (missing[i] == 0) {
			if (add)
				missing[i] = cp + 1;
			return False;
		}
	}
	return False;
}

static Bool tryEntry(FontEntry *e, unsigned cp, W_FontFile **out, unsigned *glyph)
{
	W_FontFile *f = entryFile(e);
	unsigned g;

	if (f == NULL || (g = W_FontFileGlyphIndex(f, cp)) == 0)
		return False;
	*out = f;
	*glyph = g;
	return True;
}

/*
 * The families written for the language of the session, first among the
 * fallbacks: its letters in the faces made for them (the Japanese forms of
 * the kanji, not the Chinese ones; Hebrew in Waymaker Sans Hebrew, made to
 * go with Waymaker Sans). NULL: none.
 */
static const char *const *languageFamilies(void)
{
	static const struct {
		const char *language;	/* "he", or "zh_TW" for a country */
		const char *families[6];
	} byLanguage[] = {
		{ "he", { "Waymaker Sans Hebrew", "Noto Sans Hebrew", "DejaVu Sans", NULL } },
		{ "iw", { "Waymaker Sans Hebrew", "Noto Sans Hebrew", "DejaVu Sans", NULL } },
		{ "yi", { "Waymaker Sans Hebrew", "Noto Sans Hebrew", "DejaVu Sans", NULL } },
		{ "ar", { "Noto Sans Arabic", "Noto Naskh Arabic", "DejaVu Sans", NULL } },
		{ "fa", { "Noto Sans Arabic", "Noto Naskh Arabic", "DejaVu Sans", NULL } },
		{ "ur", { "Noto Nastaliq Urdu", "Noto Sans Arabic", "DejaVu Sans", NULL } },
		{ "ja", { "Waymaker Sans CJK", "Noto Sans CJK JP", "Noto Sans Mono CJK JP", "Source Han Sans JP", NULL } },
		{ "ko", { "Noto Sans CJK KR", "Noto Sans Mono CJK KR", "Source Han Sans KR", NULL } },
		{ "zh_TW", { "Noto Sans CJK TC", "Noto Sans Mono CJK TC", "Source Han Sans TC", NULL } },
		{ "zh_HK", { "Noto Sans CJK HK", "Noto Sans CJK TC", "Source Han Sans HC", NULL } },
		{ "zh", { "Noto Sans CJK SC", "Noto Sans Mono CJK SC", "Source Han Sans SC", NULL } },
	};
	const char *lang = WMGetLanguage();
	size_t i, base = strcspn(lang, "_");

	for (i = 0; i < sizeof(byLanguage) / sizeof(byLanguage[0]); i++)
		if (strcmp(byLanguage[i].language, lang) == 0)
			return byLanguage[i].families;
	for (i = 0; i < sizeof(byLanguage) / sizeof(byLanguage[0]); i++)
		if (strlen(byLanguage[i].language) == base && strncmp(byLanguage[i].language, lang, base) == 0)
			return byLanguage[i].families;
	return NULL;
}

/* another language: the faces each block and missing code point had are chosen again */
void W_ResetFallbackFonts(void)
{
	memset(blockFont, 0, sizeof(blockFont));
	memset(missing, 0, sizeof(missing));
}

/*
 * Shown as an emoji without U+FE0F after it: in the BMP, Unicode's
 * Emoji_Presentation (emoji-data.txt); from U+1F000 on, whatever the emoji
 * font has.
 */
static Bool isEmojiByDefault(unsigned cp)
{
	static const unsigned short ranges[][2] = {
		{ 0x231A, 0x231B }, { 0x23E9, 0x23EC }, { 0x23F0, 0x23F0 }, { 0x23F3, 0x23F3 }, { 0x25FD, 0x25FE },
		{ 0x2614, 0x2615 }, { 0x2648, 0x2653 }, { 0x267F, 0x267F }, { 0x2693, 0x2693 }, { 0x26A1, 0x26A1 },
		{ 0x26AA, 0x26AB }, { 0x26BD, 0x26BE }, { 0x26C4, 0x26C5 }, { 0x26CE, 0x26CE }, { 0x26D4, 0x26D4 },
		{ 0x26EA, 0x26EA }, { 0x26F2, 0x26F3 }, { 0x26F5, 0x26F5 }, { 0x26FA, 0x26FA }, { 0x26FD, 0x26FD },
		{ 0x2705, 0x2705 }, { 0x270A, 0x270B }, { 0x2728, 0x2728 }, { 0x274C, 0x274C }, { 0x274E, 0x274E },
		{ 0x2753, 0x2755 }, { 0x2757, 0x2757 }, { 0x2795, 0x2797 }, { 0x27B0, 0x27B0 }, { 0x27BF, 0x27BF },
		{ 0x2B1B, 0x2B1C }, { 0x2B50, 0x2B50 }, { 0x2B55, 0x2B55 },
	};
	size_t i;

	if (cp >= 0x1F000)
		return cp < 0x20000;
	for (i = 0; i < sizeof(ranges) / sizeof(ranges[0]) && cp >= ranges[i][0]; i++)
		if (cp <= ranges[i][1])
			return True;
	return False;
}

W_FontFile *W_EmojiFont(unsigned cp, unsigned *glyph)
{
	static const char *const families[] = { "Waymaker Emoji", "Noto Color Emoji", "Twemoji", NULL };
	static W_FontFile *emoji;
	static Bool looked = False;
	unsigned g;

	if (!looked) {
		const char *family = W_PreferredSystemFamily(families);

		looked = True;
		emoji = family ? W_FindSystemFont(family, 0, NULL, NULL) : NULL;
	}
	if (emoji == NULL || (g = W_FontFileGlyphIndex(emoji, cp)) == 0)
		return NULL;
	*glyph = g;
	return emoji;
}

/*
 * An installed face with a glyph for cp: for an emoji the emoji font, else
 * first the one that last had a glyph from the same 256 code point block,
 * then the families of the language of the session, then well known
 * fallback families, then any regular face.
 */
W_FontFile *W_FallbackFont(unsigned cp, Bool mono, unsigned *glyph)
{
	static const char *const monoFirst[] = {
		"Adwaita Mono", "DejaVu Sans Mono", "Noto Sans Mono", "Liberation Mono", NULL
	};
	/* Waymaker's own first: Sans CJK for Chinese, Japanese and Korean text, Sans Hebrew */
	static const char *const common[] = {
		"Waymaker Sans CJK", "Waymaker Sans Hebrew", "Noto Sans Mono CJK SC", "Noto Sans CJK SC", "Source Han Sans SC", "WenQuanYi Zen Hei",
		"Droid Sans Fallback", "Noto Sans", "DejaVu Sans", "Noto Sans Symbols", "Noto Sans Symbols 2",
		"Noto Sans Math", "Noto Emoji", "Symbola", "Waymaker Emoji", "Noto Color Emoji", "Twemoji", NULL
	};
	WMArray *all;
	W_FontFile *f;
	int i;
	unsigned tries = 0;
	int k, pass;

	if (cp > 0x10FFFF || isMissing(cp, False))
		return NULL;
	if (isEmojiByDefault(cp) && (f = W_EmojiFont(cp, glyph)) != NULL)
		return f;
	all = allEntries();
	if (blockFont[cp >> 8] && (int)blockFont[cp >> 8] <= WMGetArrayItemCount(all) &&
	    tryEntry(WMGetFromArray(all, blockFont[cp >> 8] - 1), cp, &f, glyph))
		return f;
	for (pass = 0; pass < 3; pass++) {
		const char *const *list = pass == 0 ? languageFamilies() : pass == 1 ? monoFirst : common;

		if (list == NULL || (pass == 1 && !mono))
			continue;

		for (k = 0; list[k]; k++)
			for (i = 0; i < WMGetArrayItemCount(all); i++) {
				FontEntry *e = WMGetFromArray(all, i);

				if (!e->italic && e->weight >= 350 && e->weight <= 500 &&
				    strcasecmp(e->family, list[k]) == 0 && tryEntry(e, cp, &f, glyph)) {
					blockFont[cp >> 8] = (unsigned short)(i + 1);
					return f;
				}
			}
	}
	for (i = 0; i < WMGetArrayItemCount(all) && tries < MAX_FALLBACK_TRIES; i++) {
		FontEntry *e = WMGetFromArray(all, i);

		if (e->italic || e->weight < 350 || e->weight > 500)
			continue;
		tries++;
		if (tryEntry(e, cp, &f, glyph)) {
			blockFont[cp >> 8] = (unsigned short)(i + 1);
			return f;
		}
	}
	isMissing(cp, True);
	return NULL;
}

WMArray *W_SystemFontFamilies(void)
{
	WMArray *all = allEntries(), *names = WMCreateArray(64);
	WMHashTable *seen = WMCreateHashTable(WMStringPointerHashCallbacks);
	int i;

	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		FontEntry *e = WMGetFromArray(all, i);

		if (WMHashGet(seen, e->family) == NULL) {
			WMHashInsert(seen, e->family, e);
			WMAddToArray(names, e->family);
		}
	}
	WMFreeHashTable(seen);
	return names;
}

Bool W_SystemFamilyHasStyle(const char *family, int style)
{
	WMArray *all = allEntries();
	int i;

	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		FontEntry *e = WMGetFromArray(all, i);

		if (strcasecmp(e->family, family) == 0 && styleDistance(e, style) < 150)
			return True;
	}
	return False;
}

void W_ReleaseSystemFonts(void)
{
	if (entries)
		WMFreeArray(entries);
	entries = NULL;
	scanned = False;
	memset(blockFont, 0, sizeof(blockFont));
	memset(missing, 0, sizeof(missing));
}
