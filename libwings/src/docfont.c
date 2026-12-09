/*
 * docfont.c -- the fonts a document draws with
 *
 * A W_DocFont is a font file (otfont.c: TrueType, OpenType, bare CFF,
 * Type 1), embedded in a document or installed, as a font the graphics
 * context draws with (its SX_Font), and the outlines of its
 * glyphs as SX_Path, made the first time each glyph is drawn and kept until
 * the font closes. Outlines are in ems, y up, the pen at the origin: the glyph
 * space of PDF, PostScript and CSS with the font size taken out, which
 * the handler puts back in the matrix it draws the glyph with.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "docfontP.h"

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

struct W_DocFont {
	SX_Font handle;		/* first: what the graphics context is given */
	W_FontFile *file;
	unsigned glyphCount;
	double unitsPerEm;
	SX_Path **outlines;	/* glyphCount of them, NULL until made */
	double *advances;	/* ems; meaningful where outlines are */
	int borrowed;		/* the file is someone else's: not closed with the font */
};

static const SX_FontOps fontOps;

static W_DocFont *wrap(W_FontFile *file)
{
	W_DocFont *font;

	if (file == NULL)
		return NULL;
	font = calloc(1, sizeof(W_DocFont));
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

W_DocFont *W_DocOpenFont(const unsigned char *data, size_t size, int faceIndex)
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

W_DocFont *W_DocOpenFontFile(const char *path, int faceIndex)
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

W_DocFont *W_DocUseFontFile(W_FontFile *file)
{
	W_DocFont *font = calloc(1, sizeof(W_DocFont));

	if (font == NULL)
		return NULL;
	font->handle.ops = &fontOps;
	font->file = file;
	font->glyphCount = W_FontFileGlyphCount(file);
	font->unitsPerEm = W_FontFileUnitsPerEm(file);
	font->borrowed = 1;
	return font;
}

void W_DocCloseFont(W_DocFont *font)
{
	if (font == NULL)
		return;
	if (font->outlines) {
		for (unsigned i = 0; i < font->glyphCount; i++) {
			if (font->outlines[i]) {
				SX_FreePath(font->outlines[i]);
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

W_FontFile *W_DocFontFile(W_DocFont *font)
{
	return font->file;
}

void W_DocFontMetrics(W_DocFont *font, double *ascent, double *descent)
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
static void decodeOutline(const unsigned char *s, double unitsPerEm, SX_Path *path)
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
				SX_PathClose(path);
			SX_PathMoveTo(path, p[0], p[1]);
			open = 1;
		} else if (command == W_PATH_LINE) {
			SX_PathLineTo(path, p[0], p[1]);
		} else {
			SX_PathCubicTo(path, p[0], p[1], p[2], p[3], p[4], p[5]);
		}
	}
	if (open)
		SX_PathClose(path);
}

const SX_Path *W_DocFontGlyph(W_DocFont *font, unsigned glyph, double *advance)
{
	const unsigned char *commands;
	unsigned units;
	SX_Path *path;

	*advance = 0;
	if (glyph >= font->glyphCount || font->unitsPerEm <= 0)
		return NULL;
	if (font->outlines == NULL) {
		font->outlines = calloc(font->glyphCount, sizeof(SX_Path *));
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
	if (commands == NULL || (path = malloc(sizeof(SX_Path))) == NULL)
		return NULL;
	SX_InitPath(path);
	decodeOutline(commands, font->unitsPerEm, path);
	font->outlines[glyph] = path;
	font->advances[glyph] = units / font->unitsPerEm;
	*advance = font->advances[glyph];
	return path;
}

SX_Font *W_DocFontHandle(W_DocFont *font)
{
	return &font->handle;
}

/* ---- the font as the graphics context asks of it ---- */

static unsigned handleGlyphIndex(SX_Font *handle, unsigned codepoint)
{
	return W_FontFileGlyphIndex(((W_DocFont *)handle)->file, codepoint);
}

static const SX_Path *handleGlyph(SX_Font *handle, unsigned glyph, double *advance)
{
	return W_DocFontGlyph((W_DocFont *)handle, glyph, advance);
}

static void handleMetrics(SX_Font *handle, SX_FontMetrics *m)
{
	W_DocFont *font = (W_DocFont *)handle;
	W_FontTypography t;
	double em = font->unitsPerEm;

	memset(m, 0, sizeof(*m));
	W_DocFontMetrics(font, &m->ascent, &m->descent);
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

static const SX_FontOps fontOps = {
	.glyphIndex = handleGlyphIndex,
	.glyph = handleGlyph,
	.metrics = handleMetrics,
};
