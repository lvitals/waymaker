/*
 * type1.h -- Type 1 fonts (private; type1.c)
 *
 * Read for otfont.c, which gives them the interface of every other font
 * file (W_OpenFontData).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_TYPE1_H
#define W_TYPE1_H

#include <stddef.h>

typedef struct W_Type1Font W_Type1Font;

/* where an outline goes, in font units, y up; contours close implicitly */
typedef struct {
	void *context;
	void (*moveTo)(void *context, double x, double y);
	void (*lineTo)(void *context, double x, double y);
	void (*curveTo)(void *context, double x1, double y1, double x2, double y2, double x3, double y3);
} W_OutlineSink;

/* the bytes begin a Type 1 font: PFA text, or the PFB segment that holds it */
int W_IsType1Font(const unsigned char *data, size_t size);
/* the font read from data, which it copies; NULL when it is not one this reads */
W_Type1Font *W_OpenType1Font(const unsigned char *data, size_t size);
void W_CloseType1Font(W_Type1Font *font);

/* glyphs are numbered in the order of the CharStrings dictionary, .notdef first */
unsigned W_Type1GlyphCount(const W_Type1Font *font);
/* the units of an em: the inverse of the FontMatrix's scale */
unsigned W_Type1UnitsPerEm(const W_Type1Font *font);
/* the FontBBox: left, bottom, right, top, in font units */
void W_Type1BoundingBox(const W_Type1Font *font, double bbox[4]);
/* 0 when the font has no glyph of that name (or for .notdef) */
unsigned W_Type1GlyphByName(const W_Type1Font *font, const char *name);
/* the glyph's name into name (size bytes with its end); 0 when it does not fit */
int W_Type1GlyphName(const W_Type1Font *font, unsigned glyph, char *name, size_t size);
/* the font's Encoding: code to glyph, 0 for none */
void W_Type1Encoding(const W_Type1Font *font, unsigned glyphs[256]);
/* the glyph's outline into sink and its advance in font units; 0 when its charstring is broken */
int W_Type1Outline(const W_Type1Font *font, unsigned glyph, const W_OutlineSink *sink, double *advance);

#endif
