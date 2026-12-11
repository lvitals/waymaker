/*
 * docfont.c -- font files, as the fonts of Sextant's graphics context
 *
 * A DocFont is a font file (WINGs/WFontFile.h: TrueType, OpenType, bare
 * CFF, Type 1), embedded in a document or installed, as a font the graphics
 * context draws with (its SXFont), and the outlines of its
 * glyphs as SXPath, made the first time each glyph is drawn and kept until
 * the font closes. Outlines are in ems, y up, the pen at the origin: the glyph
 * space of PDF, PostScript and CSS with the font size taken out, which
 * the handler puts back in the matrix it draws the glyph with.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "docfont.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The share of an em above and below the baseline of a font that gives
 * no ascender or descender: what most Latin faces have, enough for the
 * box of a character to be selected and highlighted.
 */
#define UNKNOWN_ASCENT 0.8
#define UNKNOWN_DESCENT (-0.2)

/* the most axis values an instance is asked for */
#define MAX_VARIATIONS 16

struct DocFont {
	SXFont handle;		/* first: what the graphics context is given */
	W_FontFile *file;
	unsigned glyphCount;
	double unitsPerEm;
	SXPath **outlines;	/* glyphCount of them, NULL until made */
	double *advances;	/* ems; meaningful where outlines are */
	int borrowed;		/* the file is someone else's: not closed with the font */
};

static const SXFontOps fontOps;

static DocFont *wrap(W_FontFile *file)
{
	DocFont *font;

	if (file == NULL)
		return NULL;
	font = calloc(1, sizeof(DocFont));
	if (font == NULL) {
		W_CloseFontFile(file);
		return NULL;
	}
	font->handle.ops = &fontOps;
	font->file = file;
	font->glyphCount = W_FontFileGlyphCount(file);
	font->unitsPerEm = W_FontFileUnitsPerEm(file);
	return font;
}

DocFont *DocOpenFont(const unsigned char *data, size_t size, int faceIndex)
{
	return wrap(W_OpenFontData(data, size, faceIndex));
}

/* a whole file in memory; NULL when it cannot be read */
static unsigned char *readFile(const char *path, size_t *size)
{
	FILE *fp = fopen(path, "rb");
	unsigned char *data = NULL;
	long length;

	if (fp == NULL)
		return NULL;
	if (fseek(fp, 0, SEEK_END) == 0 && (length = ftell(fp)) > 0 && fseek(fp, 0, SEEK_SET) == 0
	    && (data = malloc((size_t)length)) != NULL && fread(data, 1, (size_t)length, fp) != (size_t)length) {
		free(data);
		data = NULL;
	}
	if (data)
		*size = (size_t)length;
	fclose(fp);
	return data;
}

DocFont *DocOpenFontFile(const char *path, int faceIndex)
{
	W_FontFile *file = W_OpenFontFile(path, faceIndex);
	unsigned char *data;
	size_t size;

	/* an installed font is mapped; a Type 1 one, which is read whole, is opened as bytes */
	if (file == NULL && (data = readFile(path, &size)) != NULL) {
		file = W_OpenFontData(data, size, faceIndex);
		free(data);
	}
	return wrap(file);
}

DocFont *DocUseFontFile(W_FontFile *file)
{
	DocFont *font = calloc(1, sizeof(DocFont));

	if (font == NULL)
		return NULL;
	font->handle.ops = &fontOps;
	font->file = file;
	font->glyphCount = W_FontFileGlyphCount(file);
	font->unitsPerEm = W_FontFileUnitsPerEm(file);
	font->borrowed = 1;
	return font;
}

void DocCloseFont(DocFont *font)
{
	if (font == NULL)
		return;
	if (font->outlines) {
		for (unsigned i = 0; i < font->glyphCount; i++) {
			if (font->outlines[i]) {
				SXFreePath(font->outlines[i]);
				free(font->outlines[i]);
			}
		}
	}
	free(font->outlines);
	free(font->advances);
	if (!font->borrowed)
		W_CloseFontFile(font->file);
	free(font);
}

W_FontFile *DocFontFile(DocFont *font)
{
	return font->file;
}

void DocFontMetrics(DocFont *font, double *ascent, double *descent)
{
	int up, down;

	W_FontFileMetrics(font->file, &up, &down);
	if (font->unitsPerEm <= 0 || up <= down) {
		*ascent = UNKNOWN_ASCENT;
		*descent = UNKNOWN_DESCENT;
		return;
	}
	*ascent = up / font->unitsPerEm;
	*descent = down / font->unitsPerEm;
}

/* one coordinate of a glyph path: a zigzag varint (fontdata.h) */
static long readValue(const unsigned char **s)
{
	unsigned long z = 0;
	int shift = 0;

	for (;;) {
		unsigned b = *(*s)++;

		z |= (unsigned long)(b & 0x7f) << shift;
		if (!(b & 0x80))
			break;
		shift += 7;
	}
	return (z & 1) ? -(long)((z + 1) >> 1) : (long)(z >> 1);
}

/* the commands of fontdata.h, in font units relative to each other, as a path in ems; each contour closed */
static void decodeOutline(const unsigned char *s, double unitsPerEm, SXPath *path)
{
	long x = 0, y = 0;
	int open = 0;

	for (;;) {
		unsigned command = *s++;
		double p[6];
		int points = command == W_PATH_CURVE ? 3 : 1;

		if (command == W_PATH_END)
			break;
		for (int i = 0; i < points; i++) {
			x += readValue(&s);
			y += readValue(&s);
			p[2 * i] = x / unitsPerEm;
			p[2 * i + 1] = y / unitsPerEm;
		}
		if (command == W_PATH_MOVE) {
			if (open)
				SXPathClose(path);
			SXPathMoveTo(path, p[0], p[1]);
			open = 1;
		} else if (command == W_PATH_LINE) {
			SXPathLineTo(path, p[0], p[1]);
		} else {
			SXPathCubicTo(path, p[0], p[1], p[2], p[3], p[4], p[5]);
		}
	}
	if (open)
		SXPathClose(path);
}

const SXPath *DocFontGlyph(DocFont *font, unsigned glyph, double *advance)
{
	const unsigned char *commands;
	unsigned units;
	SXPath *path;

	*advance = 0;
	if (glyph >= font->glyphCount || font->unitsPerEm <= 0)
		return NULL;
	if (font->outlines == NULL) {
		font->outlines = calloc(font->glyphCount, sizeof(SXPath *));
		font->advances = calloc(font->glyphCount, sizeof(double));
		if (font->outlines == NULL || font->advances == NULL) {
			free(font->outlines);
			free(font->advances);
			font->outlines = NULL;
			font->advances = NULL;
			return NULL;
		}
	}
	if (font->outlines[glyph]) {
		*advance = font->advances[glyph];
		return font->outlines[glyph];
	}
	commands = W_FontFileGlyphPath(font->file, glyph, &units);
	if (commands == NULL || (path = malloc(sizeof(SXPath))) == NULL)
		return NULL;
	SXInitPath(path);
	decodeOutline(commands, font->unitsPerEm, path);
	font->outlines[glyph] = path;
	font->advances[glyph] = units / font->unitsPerEm;
	*advance = font->advances[glyph];
	return path;
}

SXFont *DocFontHandle(DocFont *font)
{
	return &font->handle;
}

DocFont *DocFontOfHandle(SXFont *handle)
{
	/* the handle is its first member */
	return handle && handle->ops == &fontOps ? (DocFont *)handle : NULL;
}

/* ---- the font as the graphics context asks of it ---- */

static unsigned handleGlyphIndex(SXFont *handle, unsigned codepoint)
{
	return W_FontFileGlyphIndex(((DocFont *)handle)->file, codepoint);
}

static const SXPath *handleGlyph(SXFont *handle, unsigned glyph, double *advance)
{
	return DocFontGlyph((DocFont *)handle, glyph, advance);
}

static void handleMetrics(SXFont *handle, SXFontMetrics *m)
{
	DocFont *font = (DocFont *)handle;
	W_FontTypography t;
	double em = font->unitsPerEm;

	memset(m, 0, sizeof(*m));
	DocFontMetrics(font, &m->ascent, &m->descent);
	if (em <= 0)
		return;
	W_FontFileTypography(font->file, &t);
	m->lineGap = t.lineGap / em;
	m->subscriptOffset = t.subscriptOffset / em;
	m->superscriptOffset = t.superscriptOffset / em;
	m->strikeoutSize = t.strikeoutSize / em;
	m->strikeoutPosition = t.strikeoutPosition / em;
	m->xHeight = t.xHeight / em;
	m->capHeight = t.capHeight / em;
	m->underlinePosition = t.underlinePosition / em;
	m->underlineThickness = t.underlineThickness / em;
}

/* the font at axis values of its own (WINGs/WFontFile.h): its file's instance, with outlines of its own */
static SXFont *handleInstance(SXFont *handle, const SXFontVariation *values, int count)
{
	W_FontAxisValue axes[MAX_VARIATIONS];
	int n = 0;

	for (int i = 0; i < count && n < MAX_VARIATIONS; i++, n++) {
		const unsigned char *t = (const unsigned char *)values[i].tag;

		axes[n].tag = (unsigned)t[0] << 24 | (unsigned)t[1] << 16 | (unsigned)t[2] << 8 | t[3];
		axes[n].value = values[i].value;
	}
	return (SXFont *)wrap(W_FontFileInstance(((DocFont *)handle)->file, axes, n));
}

static const SXFontOps fontOps = {
	.glyphIndex = handleGlyphIndex,
	.glyph = handleGlyph,
	.metrics = handleMetrics,
	.instance = handleInstance,
};
