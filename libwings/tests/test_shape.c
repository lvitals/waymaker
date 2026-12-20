/*
 * test_shape.c -- shaping: ligatures, the forms of Arabic letters, carets
 * inside ligatures, the glyphs of a cluster from one font, GSUB that is
 * broken
 *
 * Builds a private font directory: Waymaker Sans of data/fonts, and Noto
 * Sans Arabic of the system when it is there (the Arabic checks are
 * skipped when it is not).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "testui.h"
#include "WINGsP.h"
#include "shape.h"
#include "bidi.h"
#include <WINGs/WFontFile.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SANS "data/fonts/WaymakerSans-Regular.ttf"
#define ARABIC "/usr/share/fonts/noto/NotoSansArabic-Regular.ttf"

/* Arabic: beh, lam, alef, zero width non-joiner */
#define BEH "\xd8\xa8"
#define LAM "\xd9\x84"
#define ALEF "\xd8\xa7"
#define ZWNJ "\xe2\x80\x8c"

static char dir[256];
static Bool haveArabic;

static void setup(void)
{
	char path[512], sans[PATH_MAX];

	snprintf(dir, sizeof(dir), "/tmp/wings-shape-XXXXXX");
	if (mkdtemp(dir) == NULL)
		return;
	snprintf(path, sizeof(path), "%s/fonts", dir);
	mkdir(path, 0700);
	if (getcwd(sans, sizeof(sans) - sizeof(SANS) - 1)) {
		strcat(sans, "/" SANS);
		snprintf(path, sizeof(path), "%s/fonts/WaymakerSans-Regular.ttf", dir);
		CHECK(symlink(sans, path) == 0);
	}
	if (access(ARABIC, R_OK) == 0) {
		snprintf(path, sizeof(path), "%s/fonts/NotoSansArabic-Regular.ttf", dir);
		haveArabic = symlink(ARABIC, path) == 0;
	}
	setenv("XDG_DATA_HOME", dir, 1);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);
	snprintf(path, sizeof(path), "%s/cache", dir);
	setenv("XDG_CACHE_HOME", path, 1);
	setenv("HOME", dir, 1);
	setenv("WINGS_TEST_FONTS", "1", 1);
}

static void cleanup(void)
{
	char cmd[300];

	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	if (system(cmd) != 0)
		printf("  (could not remove %s)\n", dir);
}

static void testLigatures(void)
{
	WMFont *f = WMCreateFont(tScreen, "Waymaker Sans:pixelsize=40");
	W_ShapedLine line;
	int fi, x, half;

	CHECK_STR(WMGetFontFamily(f), "Waymaker Sans");
	/* f and i: one glyph, the bytes of both */
	W_ShapeLine(f, "fi", 2, &line);
	CHECK_INT(line.count, 1);
	CHECK_INT(line.glyphs[0].offset, 0);
	CHECK_INT(line.glyphs[0].length, 2);
	fi = line.width;
	CHECK_INT(WMWidthOfString(f, "fi", 2), fi);
	/* the caret between them: in the middle of the ligature, and back */
	x = W_ShapedCaretX(&line, "fi", 2, 1);
	half = fi / 2;
	CHECK(x >= half - 1 && x <= half + 1);
	CHECK_INT(W_ShapedOffsetAtX(&line, "fi", 2, half + 1), 1);
	CHECK_INT(W_ShapedOffsetAtX(&line, "fi", 2, 1), 0);
	CHECK_INT(W_ShapedOffsetAtX(&line, "fi", 2, fi - 1), 2);
	W_FreeShapedLine(&line);
	/* the same words drawn the same, ligatures among them */
	W_ShapeLine(f, "office", 6, &line);
	CHECK(line.count < 6);
	CHECK_INT(line.glyphs[0].offset, 0);
	CHECK_INT(line.glyphs[line.count - 1].offset + line.glyphs[line.count - 1].length, 6);
	W_FreeShapedLine(&line);
	/* an e and its combining accent: two glyphs of one font, both drawn */
	W_ShapeLine(f, "e\xcc\x81", 3, &line);
	CHECK(line.count >= 1 && line.glyphs[0].glyph != NULL);
	W_FreeShapedLine(&line);
	/* the controls of direction: no glyph, no width */
	CHECK_INT(WMWidthOfString(f, "a\xe2\x80\x8f", 4), WMWidthOfString(f, "a", 1));
	WMReleaseFont(f);
}

/* the glyph that takes the room of the letter at this byte (fonts draw its points as marks of their own) */
static const W_ShapedGlyph *baseOf(const W_ShapedLine *line, int offset)
{
	int k;

	for (k = 0; k < line->count; k++)
		if (line->glyphs[k].offset == offset && line->glyphs[k].advance > 0)
			return &line->glyphs[k];
	return NULL;
}

static const W_Glyph *glyphOfLetter(const W_ShapedLine *line, int offset)
{
	const W_ShapedGlyph *g = baseOf(line, offset);

	return g ? g->glyph : NULL;
}

/* the glyphs that take room */
static int bases(const W_ShapedLine *line)
{
	int k, n = 0;

	for (k = 0; k < line->count; k++)
		n += line->glyphs[k].advance > 0;
	return n;
}

static void testArabic(void)
{
	WMFont *f;
	W_ShapedLine alone, three, broken, lamAlef;
	const W_Glyph *isol, *init, *medi, *fina;

	if (!haveArabic) {
		printf("  (Noto Sans Arabic not installed: skipped)\n");
		return;
	}
	f = WMCreateFont(tScreen, "Noto Sans Arabic:pixelsize=40");
	CHECK_STR(WMGetFontFamily(f), "Noto Sans Arabic");
	/* beh alone, and three: initial, medial, final, each another glyph */
	W_ShapeLine(f, BEH, -1, &alone);
	W_ShapeLine(f, BEH BEH BEH, -1, &three);
	CHECK_INT(bases(&alone), 1);
	CHECK_INT(bases(&three), 3);
	isol = glyphOfLetter(&alone, 0);
	init = glyphOfLetter(&three, 0);
	medi = glyphOfLetter(&three, 2);
	fina = glyphOfLetter(&three, 4);
	CHECK(isol && init && medi && fina);
	CHECK(init != isol && medi != isol && fina != isol);
	CHECK(init != medi && medi != fina && init != fina);
	/* from right to left: the first letter at the right */
	CHECK(baseOf(&three, 0)->x > baseOf(&three, 2)->x);
	CHECK(baseOf(&three, 2)->x > baseOf(&three, 4)->x);
	/* its point a mark on it (GPOS): no room of its own, drawn over the letter */
	{
		int k, marks = 0;

		for (k = 0; k < three.count; k++) {
			const W_ShapedGlyph *g = &three.glyphs[k], *b = baseOf(&three, g->offset);

			if (g->advance == 0 && g->glyph && b) {
				int at = g->x + g->xOffset;

				CHECK(at >= b->x - b->advance && at <= b->x + b->advance);
				marks++;
			}
		}
		CHECK(marks == 0 || marks == 3);
	}
	/* a zero width non-joiner between two: both alone */
	W_ShapeLine(f, BEH ZWNJ BEH, -1, &broken);
	CHECK(glyphOfLetter(&broken, 0) == isol);
	CHECK(glyphOfLetter(&broken, 5) == isol);
	/* lam and alef: the forms they take together (one ligature, or two glyphs made for each other),
	 * narrower than both alone; the caret between them inside */
	W_ShapeLine(f, LAM ALEF, -1, &lamAlef);
	{
		W_ShapedLine lam, alef;
		int x = W_BidiCaretX(f, LAM ALEF, 4, 2);

		W_ShapeLine(f, LAM, -1, &lam);
		W_ShapeLine(f, ALEF, -1, &alef);
		CHECK(glyphOfLetter(&lamAlef, 0) != glyphOfLetter(&lam, 0));
		CHECK(lamAlef.width < lam.width + alef.width);
		CHECK(x > 0 && x < lamAlef.width);
		W_FreeShapedLine(&lam);
		W_FreeShapedLine(&alef);
	}
	/* shaped widths are the ones measured */
	CHECK_INT(WMWidthOfString(f, BEH BEH BEH, -1), three.width);
	CHECK(three.width < 3 * alone.width + 4);
	W_FreeShapedLine(&alone);
	W_FreeShapedLine(&three);
	W_FreeShapedLine(&broken);
	W_FreeShapedLine(&lamAlef);
	WMReleaseFont(f);
}

/* the offset of a table in an sfnt font, 0 when there is none */
static size_t tableOffset(const unsigned char *d, size_t size, const char *tag, size_t *length)
{
	unsigned n = size >= 12 ? (unsigned)(d[4] << 8 | d[5]) : 0, i;

	for (i = 0; i < n && 12 + 16 * (size_t)i + 16 <= size; i++) {
		const unsigned char *r = d + 12 + 16 * (size_t)i;

		if (memcmp(r, tag, 4) == 0) {
			*length = (size_t)r[12] << 24 | (size_t)r[13] << 16 | (size_t)r[14] << 8 | r[15];
			return (size_t)r[8] << 24 | (size_t)r[9] << 16 | (size_t)r[10] << 8 | r[11];
		}
	}
	return 0;
}

/* GSUB and GDEF scribbled on: the runs come out, whatever they are */
static void testBrokenTables(void)
{
	FILE *fp = fopen(SANS, "rb");
	unsigned char *data;
	long size;
	size_t gsub, gsubLen = 0, gdef, gdefLen = 0;
	unsigned seed = 12345;
	int round;

	CHECK(fp != NULL);
	if (fp == NULL)
		return;
	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	rewind(fp);
	data = wmalloc((size_t)size);
	CHECK(fread(data, 1, (size_t)size, fp) == (size_t)size);
	fclose(fp);
	gsub = tableOffset(data, (size_t)size, "GSUB", &gsubLen);
	gdef = tableOffset(data, (size_t)size, "GDEF", &gdefLen);
	CHECK(gsub != 0 && gsubLen > 0);
	for (round = 0; round < 200; round++) {
		unsigned char *copy = wmalloc((size_t)size);
		W_FontFile *file;
		int k;

		memcpy(copy, data, (size_t)size);
		for (k = 0; k < 64; k++) {
			seed = seed * 1103515245u + 12345u;
			if (k % 4 == 0 && gdefLen)
				copy[gdef + (seed >> 8) % gdefLen] = (unsigned char)(seed >> 16);
			else
				copy[gsub + (seed >> 8) % gsubLen] = (unsigned char)(seed >> 16);
		}
		file = W_OpenFontData(copy, (size_t)size, 0);
		if (file) {
			W_LayoutBuffer buf;
			const char *text = "office fluffy ae\xcc\x81";
			int i, n = (int)strlen(text);

			buf.cap = n;
			buf.count = 0;
			buf.glyphs = wmalloc(sizeof(W_LayoutGlyph) * (size_t)n);
			for (i = 0; i < n; i++) {
				buf.glyphs[buf.count].glyph = W_FontFileGlyphIndex(file, (unsigned char)text[i]);
				buf.glyphs[buf.count].cp = (unsigned char)text[i];
				buf.glyphs[buf.count].start = i;
				buf.glyphs[buf.count].end = i + 1;
				buf.glyphs[buf.count].mask = W_FEATURE_GLOBAL;
				buf.count++;
			}
			W_ApplyGSUB(file, 'l' << 24 | 'a' << 16 | 't' << 8 | 'n', round % 2, &buf);
			CHECK(buf.count >= 0);
			wfree(buf.glyphs);
			W_CloseFontFile(file);
		}
		wfree(copy);
	}
	wfree(data);
}

int main(void)
{
	setup();
	tOpenScreen();
	RUN(testLigatures);
	RUN(testArabic);
	RUN(testBrokenTables);
	tCloseScreen();
	cleanup();
	return testsDone();
}
