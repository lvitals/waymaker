/*
 * testplatform.h -- a platform for the tests of the engine (SXPlatform.h)
 *
 * What the tests ask of the system, answered without one: the bidi
 * classes of the scripts the tests write in (Latin letters strong left
 * to right, Hebrew strong right to left, Arabic letters AL, digits
 * European numbers, white space and the rest neutral), one font of
 * fixed metrics for every family, and the files of one folder as the
 * resources of a site. Nothing else of the machine the tests run on is
 * read.
 *
 * And a device that keeps what it is asked to draw as a list of lines
 * of text, one an operation, to compare with what a test expects: what
 * the page puts where, without a pixel.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SEXTANT_TESTPLATFORM_H
#define SEXTANT_TESTPLATFORM_H

#include <Sextant/SXGraphics.h>
#include <Sextant/SXPlatform.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

static const SXFontOps testFontOps = { testGlyphIndex, testGlyph, testFontMetrics, NULL };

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

/* ------------------------------------------------------------------ */
/* The files of a folder                                              */
/* ------------------------------------------------------------------ */

/*
 * The resources of a site whose address is TEST_SITE: a URL under it
 * is the file of that name in the folder given as the platform's data
 * (a path, NULL-terminated, no trailing slash). Any other URL, and a
 * name that would climb out of the folder, has none.
 */
#define TEST_SITE "http://t/"

static inline unsigned char *testLoadFile(void *data, const char *url, size_t *size)
{
	const char *folder = data, *name;
	char path[1024];
	unsigned char *bytes;
	FILE *file;
	long length;

	if (folder == NULL || strncmp(url, TEST_SITE, strlen(TEST_SITE)) != 0)
		return NULL;
	name = url + strlen(TEST_SITE);
	if (name[0] == 0 || strstr(name, "..") || strpbrk(name, "?#") ||
	    snprintf(path, sizeof(path), "%s/%s", folder, name) >= (int)sizeof(path) || (file = fopen(path, "rb")) == NULL)
		return NULL;
	bytes = NULL;
	if (fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) >= 0 && fseek(file, 0, SEEK_SET) == 0 &&
	    (bytes = malloc((size_t)length + 1)) != NULL) {
		if (fread(bytes, 1, (size_t)length, file) == (size_t)length) {
			*size = (size_t)length;
		} else {
			free(bytes);
			bytes = NULL;
		}
	}
	fclose(file);
	return bytes;
}

/* the synthetic font, the bidi classes, and the files of folder as the site's */
static inline SXPlatform testFolderPlatform(const char *folder)
{
	SXPlatform platform = fontPlatform;

	platform.load = testLoadFile;
	platform.data = (void *)folder;
	return platform;
}

/* ------------------------------------------------------------------ */
/* The draw list                                                      */
/* ------------------------------------------------------------------ */

/*
 * One line an operation, the page's coordinates rounded to whole units:
 *
 *   fill X0 Y0 X1 Y1 #RRGGBB      a path filled: its points' bounds on the page, its color
 *   stroke X0 Y0 X1 Y1 #RRGGBB    (gradient, pattern: in place of the color)
 *   image X0 Y0 X1 Y1             the unit square placed
 *   clip X0 Y0 X1 Y1 / unclip
 *   group / ungroup
 *   glyph TEXT X Y #RRGGBB        its origin on the page (the baseline), its color
 *   link X0 Y0 X1 Y1 URI          (#PAGE for a link inside a document)
 */
typedef struct {
	SXDevice device;	/* first */
	char *text;
	size_t length, capacity;
} TestDrawList;

static inline void testDrawLine(TestDrawList *list, const char *format, ...)
{
	va_list args;
	int n;

	for (;;) {
		va_start(args, format);
		n = vsnprintf(list->text ? list->text + list->length : NULL,
			      list->text ? list->capacity - list->length : 0, format, args);
		va_end(args);
		if (n < 0)
			return;
		if (list->text && list->length + (size_t)n + 1 < list->capacity)
			break;
		list->capacity = (list->capacity + (size_t)n + 2) * 2;
		list->text = realloc(list->text, list->capacity);
		if (list->text == NULL)
			return;
		list->text[list->length] = 0;
	}
	list->length += (size_t)n;
	list->text[list->length++] = '\n';
	list->text[list->length] = 0;
}

/* the bounds on the page of a path's points (a curve's control points too: they hold it) */
static inline void testPathBounds(const SXPath *path, SXMatrix ctm, double box[4])
{
	box[0] = box[1] = HUGE_VAL;
	box[2] = box[3] = -HUGE_VAL;
	for (int i = 0; i + 1 < path->coordinateCount; i += 2) {
		double x, y;

		SXMatrixApply(ctm, path->coordinates[i], path->coordinates[i + 1], &x, &y);
		box[0] = fmin(box[0], x), box[1] = fmin(box[1], y);
		box[2] = fmax(box[2], x), box[3] = fmax(box[3], y);
	}
	if (box[0] > box[2])
		box[0] = box[1] = box[2] = box[3] = 0;
}

static inline void testPaintName(const SXPaint *paint, char out[16])
{
	if (paint->kind == SXPaintGradient) {
		strcpy(out, "gradient");
	} else if (paint->kind == SXPaintPattern) {
		strcpy(out, "pattern");
	} else {
		snprintf(out, 16, "#%02X%02X%02X", (unsigned)lround(paint->color.r * 255),
			 (unsigned)lround(paint->color.g * 255), (unsigned)lround(paint->color.b * 255));
	}
}

static inline void testDrawPath(SXDevice *d, const char *what, const SXPath *path, SXMatrix ctm, const SXPaint *paint)
{
	double b[4];
	char color[16];

	testPathBounds(path, ctm, b);
	testPaintName(paint, color);
	testDrawLine((TestDrawList *)d, "%s %.0f %.0f %.0f %.0f %s", what, b[0], b[1], b[2], b[3], color);
}

static inline void testDrawFill(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule, const SXPaint *paint)
{
	(void)rule;
	testDrawPath(d, "fill", path, ctm, paint);
}

static inline void testDrawStroke(SXDevice *d, const SXPath *path, SXMatrix ctm, const SXStrokeStyle *style,
			   const SXPaint *paint)
{
	(void)style;
	testDrawPath(d, "stroke", path, ctm, paint);
}

static inline void testDrawImage(SXDevice *d, SXImage *image, SXMatrix placement, double alpha, SXBlendMode blend)
{
	SXPath square;
	double b[4];

	(void)image;
	(void)alpha;
	(void)blend;
	SXInitPath(&square);
	SXPathRectangle(&square, 0, 0, 1, 1);
	testPathBounds(&square, placement, b);
	SXFreePath(&square);
	testDrawLine((TestDrawList *)d, "image %.0f %.0f %.0f %.0f", b[0], b[1], b[2], b[3]);
}

static inline void testDrawClip(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule)
{
	double b[4];

	(void)rule;
	testPathBounds(path, ctm, b);
	testDrawLine((TestDrawList *)d, "clip %.0f %.0f %.0f %.0f", b[0], b[1], b[2], b[3]);
}

static inline void testDrawUnclip(SXDevice *d)
{
	testDrawLine((TestDrawList *)d, "unclip");
}

static inline void testDrawGroup(SXDevice *d, double alpha, SXBlendMode blend)
{
	(void)alpha;
	(void)blend;
	testDrawLine((TestDrawList *)d, "group");
}

static inline void testDrawUngroup(SXDevice *d)
{
	testDrawLine((TestDrawList *)d, "ungroup");
}

static inline void testDrawGlyph(SXDevice *d, SXFont *font, unsigned glyph, SXMatrix glyphToPage, const SXPaint *paint,
			  const char *text)
{
	char color[16];

	(void)font;
	(void)glyph;
	testPaintName(paint, color);
	testDrawLine((TestDrawList *)d, "glyph %s %.0f %.0f %s", text ? text : "?", glyphToPage.e, glyphToPage.f, color);
}

static inline void testDrawLink(SXDevice *d, const SXLink *link)
{
	if (link->uri)
		testDrawLine((TestDrawList *)d, "link %.0f %.0f %.0f %.0f %s", link->x0, link->y0, link->x1, link->y1,
			     link->uri);
	else
		testDrawLine((TestDrawList *)d, "link %.0f %.0f %.0f %.0f #%d", link->x0, link->y0, link->x1, link->y1,
			     link->page);
}

/* (inline, as the others a test may leave unused: no warning for them) */
static inline void testInitDrawList(TestDrawList *list)
{
	static const SXDeviceOps ops = { testDrawFill, testDrawStroke, testDrawImage, testDrawClip, testDrawUnclip,
					 testDrawGroup, testDrawUngroup, testDrawGlyph, testDrawLink };

	memset(list, 0, sizeof(*list));
	list->device.ops = &ops;
	list->device.pageToDevice = SXIdentityMatrix;
}

/* what was drawn, "" when nothing */
static inline const char *testDrawListText(const TestDrawList *list)
{
	return list->text ? list->text : "";
}

static inline void testFreeDrawList(TestDrawList *list)
{
	free(list->text);
	memset(list, 0, sizeof(*list));
}

#endif
