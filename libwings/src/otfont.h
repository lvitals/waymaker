/*
 * otfont.h -- OpenType and TrueType font files (private)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_OTFONT_H
#define W_OTFONT_H

#include <stddef.h>

typedef struct W_FontFile W_FontFile;

/* Maps a .ttf, .otf, .ttc or .otc file; faceIndex selects the face of a
 * collection. NULL if the file cannot be used (neither outlines nor color
 * bitmaps, bad tables). */
W_FontFile *W_OpenFontFile(const char *path, int faceIndex);
void W_CloseFontFile(W_FontFile *font);

int W_FontFileUnitsPerEm(W_FontFile *font);
void W_FontFileMetrics(W_FontFile *font, int *ascender, int *descender);	/* font units */
int W_FontFileIsFixedPitch(W_FontFile *font);
unsigned W_FontFileGlyphIndex(W_FontFile *font, unsigned codepoint);	/* 0: none */
/* The outline of a glyph as W_PATH_* commands (fontdata.h), valid until
 * the next call; *advance in font units. NULL if the glyph is broken or the
 * font has only color bitmaps. */
const unsigned char *W_FontFileGlyphPath(W_FontFile *font, unsigned glyph, unsigned *advance);

/* Color bitmap glyphs (CBLC/CBDT, as in Noto Color Emoji): metrics in pixels
 * of the strike, which has `ppem` pixels per em. */
typedef struct {
	int ppem;
	int bearingX, bearingY;	/* left and top edge of the image from the pen at the baseline (y up) */
	int advance;
} W_ColorGlyphMetrics;

/* The PNG image of a color glyph, from the strike nearest pixelSize; NULL if
 * the font has none for it. Valid as long as the font is open. */
const unsigned char *W_FontFileColorGlyph(W_FontFile *font, unsigned glyph, int pixelSize, size_t *length,
					  W_ColorGlyphMetrics *metrics);

/* What a font directory scan needs, read without mapping the whole file. */
typedef struct {
	char family[128];	/* typographic family, UTF-8 */
	char style[64];	/* "Bold Italic", ... */
	int weight;	/* 100-900 */
	int italic, mono;
} W_FontFileInfo;

/* Fills up to `max` faces of a file; returns how many it has (0: not a font). */
int W_ReadFontFileInfo(const char *path, W_FontFileInfo *info, int max);

#endif
