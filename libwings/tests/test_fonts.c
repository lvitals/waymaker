/*
 * test_fonts.c -- installed fonts: TrueType, CFF and CID-keyed collections
 *
 * Builds a private font directory with links to fonts of the system and
 * points $XDG_DATA_HOME at it. A font missing on the machine skips the
 * checks that need it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "testui.h"
#include "WINGsP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char dir[256];

static const char *const files[] = {
	"/usr/share/fonts/liberation/LiberationMono-Regular.ttf",	/* glyf */
	"/usr/share/fonts/liberation/LiberationMono-Bold.ttf",
	"/usr/share/fonts/gnu-free/FreeSerif.otf",	/* CFF */
	"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",	/* CID-keyed CFF collection */
	NULL
};

static Bool have[4];

static void setup(void)
{
	char path[512];
	int i;

	snprintf(dir, sizeof(dir), "/tmp/wings-fonts-XXXXXX");
	if (mkdtemp(dir) == NULL)
		return;
	snprintf(path, sizeof(path), "%s/fonts", dir);
	mkdir(path, 0700);
	for (i = 0; files[i]; i++) {
		char link[512];

		if (access(files[i], R_OK) != 0)
			continue;
		snprintf(link, sizeof(link), "%s/fonts/%s", dir, strrchr(files[i], '/') + 1);
		have[i] = symlink(files[i], link) == 0;
	}
	setenv("XDG_DATA_HOME", dir, 1);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);
	snprintf(path, sizeof(path), "%s/cache", dir);
	setenv("XDG_CACHE_HOME", path, 1);
	setenv("HOME", dir, 1);
	setenv("WINGS_TEST_FONTS", "1", 1);
}

static int ink(WMFont *font, const char *text)
{
	/* draws the text and counts the pixels it touched */
	WMWindow *win = WMCreateWindow(tScreen, "ink");
	WMLabel *label;
	int n;

	WMResizeWidget(win, 200, 60);
	label = WMCreateLabel(win);
	WMResizeWidget(label, 200, 60);
	WMSetLabelFont(label, font);
	WMSetLabelText(label, text);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	n = tCountNot(label, GRAY);
	WMDestroyWidget(win);
	return n;
}

static void testTrueType(void)
{
	WMFont *f, *b;

	if (!have[0]) {
		printf("  (Liberation Mono not installed: skipped)\n");
		return;
	}
	f = WMCreateFont(tScreen, "Liberation Mono:pixelsize=20");
	CHECK(f != NULL);
	CHECK_STR(WMGetFontFamily(f), "Liberation Mono");
	CHECK_INT(WMFontPixelSize(f), 20);
	/* fixed pitch, real outlines */
	CHECK_INT(WMWidthOfString(f, "iiii", 4), WMWidthOfString(f, "MMMM", 4));
	CHECK(WMFontHasGlyph(f, 0x0436));	/* Cyrillic */
	CHECK(ink(f, "Ação Ж") > 50);
	if (have[1]) {
		b = WMCopyFontWithStyle(tScreen, f, WFBold);
		CHECK_STR(WMGetFontFamily(b), "Liberation Mono");
		CHECK(ink(b, "Ação") > ink(f, "Ação"));	/* bold is darker */
		WMReleaseFont(b);
	}
	/* zooming keeps the family */
	b = WMCopyFontWithSize(tScreen, f, 30);
	CHECK_STR(WMGetFontFamily(b), "Liberation Mono");
	CHECK(WMFontHeight(b) > WMFontHeight(f));
	WMReleaseFont(b);
	WMReleaseFont(f);
}

static void testCFFAndFallback(void)
{
	WMFont *f;
	WMArray *families;
	int i;
	Bool listed = False;

	if (have[2]) {
		f = WMCreateFont(tScreen, "FreeSerif:pixelsize=18");
		CHECK_STR(WMGetFontFamily(f), "FreeSerif");
		CHECK(ink(f, "Serif ação") > 50);
		WMReleaseFont(f);
	}
	families = WMGetAvailableFontFamilies();
	CHECK_STR(WMGetFromArray(families, 0), "Sans");
	CHECK_STR(WMGetFromArray(families, 1), "Mono");
	for (i = 0; i < WMGetArrayItemCount(families); i++)
		if (strcmp(WMGetFromArray(families, i), "Liberation Mono") == 0)
			listed = True;
	CHECK(listed == have[0]);
	WMFreeArray(families);

	/* the built-in faces have no CJK: an installed font supplies it */
	f = WMCreateFont(tScreen, "Mono:pixelsize=16");
	if (have[3]) {
		CHECK(WMFontHasGlyph(f, 0x4e16));	/* 世 */
		CHECK(ink(f, "\xe4\xb8\x96\xe7\x95\x8c") > 40);
	} else {
		printf("  (Noto Sans CJK not installed: fallback not checked)\n");
	}
	WMReleaseFont(f);
	/* an unknown family is the built-in one */
	f = WMCreateFont(tScreen, "No Such Family:pixelsize=12");
	CHECK_STR(WMGetFontFamily(f), "Sans");
	WMReleaseFont(f);
}

static void testCache(void)
{
	char path[512];
	struct stat st;

	snprintf(path, sizeof(path), "%s/cache/waymaker/fonts", dir);
	CHECK((have[0] || have[2] || have[3]) ? stat(path, &st) == 0 : 1);
}

/* how dark the text is: the green each pixel lost against the gray behind it (solidOnly:
 * the pixels about as dark as the text itself) */
static int solidOnly;

static int inkSum(WMFont *font, const char *text)
{
	WMWindow *win = WMCreateWindow(tScreen, "ink");
	WMLabel *label;
	unsigned x, y;
	int sum = 0;

	WMResizeWidget(win, 200, 60);
	label = WMCreateLabel(win);
	WMResizeWidget(label, 200, 60);
	WMSetLabelFont(label, font);
	WMSetLabelText(label, text);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	for (y = 0; y < 60; y++)
		for (x = 0; x < 200; x++) {
			int g = (int)((tPixel(label, (int)x, (int)y) >> 8) & 0xff), bg = (int)((GRAY >> 8) & 0xff);

			if (solidOnly ? g < 0x20 : g < bg)
				sum += solidOnly ? 1 : bg - g;
		}
	WMDestroyWidget(win);
	return sum;
}

/*
 * The quote marks made readable (WMSetStrongQuotes): more ink for " and '
 * than the font draws, the other letters as they were; monospace fonts by
 * default, every font with All. The glyphs are cached by font name, so
 * each mode asks for its font by another spelling.
 */
static void testStrongQuotes(void)
{
	WMFont *plain, *strong, *sans, *sansAll;
	int qPlain, qStrong;

	WMSetStrongQuotes(tScreen, WMStrongQuotesOff);
	plain = WMCreateFont(tScreen, "FreeMono:pixelsize=15");
	qPlain = inkSum(plain, "\"\"''");
	sans = WMCreateFont(tScreen, "FreeSans:pixelsize=15");
	WMSetStrongQuotes(tScreen, WMStrongQuotesMonospace);
	strong = WMCreateFont(tScreen, "freemono:pixelsize=15");
	qStrong = inkSum(strong, "\"\"''");
	/* darker, and more of it solid: strokes on the pixel grid, not smeared over two */
	CHECK(qStrong > qPlain);
	solidOnly = 1;
	CHECK(inkSum(strong, "\"\"") >= inkSum(plain, "\"\"") * 5 / 4);
	solidOnly = 0;
	CHECK_INT(ink(strong, "abc"), ink(plain, "abc"));
	/* only the double quote: the single one as the font draws it */
	CHECK_INT(inkSum(strong, "''"), inkSum(plain, "''"));
	CHECK_INT(WMWidthOfString(strong, "\"", 1), WMWidthOfString(plain, "\"", 1));
	/* a proportional font only with All */
	sansAll = WMCreateFont(tScreen, "freesans:pixelsize=15");
	CHECK_INT(inkSum(sansAll, "\""), inkSum(sans, "\""));
	WMReleaseFont(sansAll);
	WMSetStrongQuotes(tScreen, WMStrongQuotesAll);
	sansAll = WMCreateFont(tScreen, "FREESANS:pixelsize=15");
	CHECK(inkSum(sansAll, "\"") > inkSum(sans, "\""));
	/* large text is left as the font draws it */
	WMReleaseFont(strong);
	strong = WMCreateFont(tScreen, "FREEMONO:pixelsize=48");
	WMSetStrongQuotes(tScreen, WMStrongQuotesOff);
	WMReleaseFont(plain);
	plain = WMCreateFont(tScreen, "FreeMono:pixelsize=48");
	CHECK(inkSum(strong, "\"") <= inkSum(plain, "\"") * 5 / 4);
	WMSetStrongQuotes(tScreen, WMStrongQuotesMonospace);
	WMReleaseFont(plain);
	WMReleaseFont(strong);
	WMReleaseFont(sans);
	WMReleaseFont(sansAll);
}

/*
 * An edge along the left side of a glyph's box may step a rounding error
 * left of it; its area must not be lost (the coverage would run on to the
 * end of the box: the inside of a 9 filled, a > with a bar under it). None
 * of these glyphs has a flat bottom, so a fully inked last row is that.
 */
static void testNoCoverageLeak(void)
{
	static const char *const names[] = { "FreeSans", "FreeSans:bold", "FreeMono", "FreeMono:bold", NULL };
	static const char chars[] = ">9(/$";
	int n, size, leaks = 0;
	const char *c;

	for (n = 0; names[n]; n++)
		for (size = 6; size <= 160; size++) {
			char name[64];
			WMFont *font;

			snprintf(name, sizeof(name), "%s:pixelsize=%d", names[n], size);
			font = WMCreateFont(tScreen, name);
			for (c = chars; *c; c++) {
				const W_Glyph *g = W_FontGlyph(font, (unsigned char)*c);
				int x, full = 1;

				if (g == NULL || g->alpha == NULL || g->width < 3)
					continue;
				for (x = 0; x < g->width; x++)
					full &= g->alpha[(g->height - 1) * g->width + x] != 0;
				leaks += full;
			}
			WMReleaseFont(font);
		}
	CHECK_INT(leaks, 0);
}

int main(void)
{
	setup();
	tOpenScreen();
	RUN(testTrueType);
	RUN(testCFFAndFallback);
	RUN(testCache);
	RUN(testStrongQuotes);
	RUN(testNoCoverageLeak);
	tCloseScreen();
	{
		char cmd[600];

		snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
		if (dir[0] && system(cmd) != 0)
			fprintf(stderr, "could not remove %s\n", dir);
	}
	return testsDone();
}
