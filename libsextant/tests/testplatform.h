/*
 * testplatform.h -- a platform for the tests of the engine (SXPlatform.h)
 *
 * What the tests ask of the system, answered without one: the bidi
 * classes of the scripts the tests write in (Latin letters strong left
 * to right, Hebrew strong right to left, Arabic letters AL, digits
 * European numbers, white space and the rest neutral), and one font of
 * fixed metrics for every family. Nothing of the machine the tests run
 * on is read.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SEXTANT_TESTPLATFORM_H
#define SEXTANT_TESTPLATFORM_H

#include <Sextant/SXPlatform.h>

#include <string.h>

static SXBidiClass testBidiClass(void *data, unsigned c)
{
	(void)data;
	if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xc0 && c <= 0x24f && c != 0xd7 && c != 0xf7))
		return SXBidiL;
	if (c >= '0' && c <= '9')
		return SXBidiEN;
	if (c >= 0x5d0 && c <= 0x5ff)
		return SXBidiR;
	if (c >= 0x620 && c <= 0x64a)
		return SXBidiAL;
	if (c == ' ' || c == '\t')
		return SXBidiWS;
	if (c == '\n' || c == '\r')
		return SXBidiB;
	return SXBidiON;
}

static const SXPlatform bidiPlatform = { .bidiClass = testBidiClass };

/*
 * A synthetic font, the only one installed: every character from U+0021
 * on is glyph 1, a square half an em wide on the baseline; a space is
 * glyph 2, as wide and drawn as nothing; the others have none. Ascent
 * 0.8 em, descent 0.2: a line of it is one em high. Widths in the tests
 * are then half an em per character.
 */
#define TEST_FONT_ADVANCE 0.5
#define TEST_FONT_ASCENT 0.8
#define TEST_FONT_DESCENT 0.2
#define TEST_FONT_FAMILY "Test Sans"

enum { TestGlyphNone, TestGlyphSquare, TestGlyphSpace };

typedef struct {
	SXFont font;			/* first: what the engine is given */
	SXPath square, space;
} TestFont;

static unsigned testGlyphIndex(SXFont *font, unsigned codepoint)
{
	(void)font;
	return codepoint == ' ' ? TestGlyphSpace : codepoint > ' ' ? TestGlyphSquare : TestGlyphNone;
}

static const SXPath *testGlyph(SXFont *font, unsigned glyph, double *advance)
{
	TestFont *f = (TestFont *)font;

	if (glyph == TestGlyphNone)
		return NULL;
	*advance = TEST_FONT_ADVANCE;
	return glyph == TestGlyphSquare ? &f->square : &f->space;
}

static void testFontMetrics(SXFont *font, SXFontMetrics *metrics)
{
	(void)font;
	memset(metrics, 0, sizeof(*metrics));
	metrics->ascent = TEST_FONT_ASCENT;
	metrics->descent = -TEST_FONT_DESCENT;
	metrics->xHeight = TEST_FONT_ADVANCE;
	metrics->capHeight = TEST_FONT_ASCENT;
}

static const SXFontOps testFontOps = { testGlyphIndex, testGlyph, testFontMetrics };

static TestFont *testFont(void)
{
	static TestFont font;

	if (font.font.ops == NULL) {
		font.font.ops = &testFontOps;
		SXInitPath(&font.square);
		/* y up from the baseline, in ems */
		SXPathRectangle(&font.square, 0, 0, TEST_FONT_ADVANCE, TEST_FONT_ADVANCE);
		SXInitPath(&font.space);
	}
	return &font;
}

static SXFont *testFindFont(void *data, const char *family, int style, int *mono)
{
	(void)data;
	(void)family;
	(void)style;
	*mono = 0;
	return &testFont()->font;
}

static const char *testGenericFamily(void *data, int mono)
{
	(void)data;
	(void)mono;
	return TEST_FONT_FAMILY;
}

/* the synthetic font for every family, and the bidi classes */
static const SXPlatform fontPlatform = { .findFont = testFindFont, .genericFamily = testGenericFamily,
					 .bidiClass = testBidiClass };

#endif
