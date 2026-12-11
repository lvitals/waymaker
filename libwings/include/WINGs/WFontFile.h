/*
 * WFontFile.h -- font files (otfont.c, type1.c, fontnames.c)
 *
 * Font files read without any library: TrueType, OpenType and their
 * collections, bare CFF and Type 1, from the disk or from memory; their
 * glyphs by code, name or CID, outlines, advances and metrics. The fonts
 * installed on the system are in WSystemFonts.h.
 *
 * libwings draws its text with these; a program that draws text of its
 * own reaches the same fonts through this header.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WFONTFILE_H_
#define _WFONTFILE_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

/* the outline commands of W_FontFileGlyphPath: each a byte followed by points; a point is two zigzag varints
 * (x, y) in font units, relative to the previous point (y up); contours close implicitly */
enum {
	W_PATH_END = 0,
	W_PATH_MOVE = 1,	/* one point */
	W_PATH_LINE = 2,	/* one point */
	W_PATH_CURVE = 3	/* three points: cubic Bézier */
};

/* the style asked of an installed font: these flags or'ed */
enum {
	W_FONT_BOLD = 1,
	W_FONT_ITALIC = 2
};

typedef struct W_FontFile W_FontFile;

/* the standard names (fontnames.c) */
#define W_CFF_STANDARD_STRINGS 391
#define W_ENCODING_CODES 256
#define W_MAC_GLYPH_NAMES 258
/* names in arrays of their own, not pointers, so a shared library loads the tables without relocating them in every
 * program */
#define W_STANDARD_NAME_SIZE 20	/* the longest ("threequartersemdash") and its NUL */
extern const char W_CFFStandardStrings[W_CFF_STANDARD_STRINGS][W_STANDARD_NAME_SIZE];
extern const unsigned short W_CFFStandardEncoding[W_ENCODING_CODES];
extern const char W_MacGlyphNames[W_MAC_GLYPH_NAMES][W_STANDARD_NAME_SIZE];

/* Maps a .ttf, .otf, .ttc or .otc file; faceIndex selects the face of a
 * collection. NULL if the file cannot be used (neither outlines nor color
 * bitmaps, bad tables). */
W_FontFile *W_OpenFontFile(const char *path, int faceIndex);
void W_CloseFontFile(W_FontFile *font);

int W_FontFileUnitsPerEm(W_FontFile *font);
void W_FontFileMetrics(W_FontFile *font, int *ascender, int *descender);	/* font units */
int W_FontFileIsFixedPitch(W_FontFile *font);
unsigned W_FontFileGlyphIndex(W_FontFile *font, unsigned codepoint);	/* 0: none */
/* The outline of a glyph as W_PATH_* commands (above), valid until
 * the next call; *advance in font units. NULL if the glyph is broken or the
 * font has only color bitmaps. */
const unsigned char *W_FontFileGlyphPath(W_FontFile *font, unsigned glyph, unsigned *advance);

/* an axis of a variable font (OpenType fvar): its tag ('wght' as 0x77676874), its least, default and greatest
 * values, in its own units (weights for wght, percentages for wdth...) */
typedef struct {
	unsigned tag;
	double min, def, max;
} W_FontAxis;

/* a value asked of an axis, by its tag */
typedef struct {
	unsigned tag;
	double value;
} W_FontAxisValue;

/* the axes of a variable font: how many it has, the first max of them put in axes; 0 for a font without */
int W_FontFileAxes(W_FontFile *font, W_FontAxis *axes, int max);
/*
 * A variable TrueType font at the values given of its axes (each held
 * within the axis's range; the axes not named at their defaults): its
 * outlines (gvar) and advances (HVAR, or gvar's phantom points) moved
 * there. A font of its own, closed with W_CloseFontFile before font,
 * whose bytes it reads. NULL when font has no axes it varies.
 */
W_FontFile *W_FontFileInstance(W_FontFile *font, const W_FontAxisValue *values, int count);

/*
 * A font in memory, as a document embeds it: an sfnt (TrueType,
 * OpenType, a collection), a bare CFF font (PDF's FontFile3 of subtype
 * Type1C or CIDFontType0C) or a Type 1 font (PFA or PFB; PDF's FontFile). The bytes are copied. The cmap, hhea, hmtx
 * and post tables, which fonts subset into documents often lack, are
 * optional here; a bare CFF font takes its advances from its charstrings
 * and its em from its FontMatrix.
 */
W_FontFile *W_OpenFontData(const unsigned char *data, size_t size, int faceIndex);
unsigned W_FontFileGlyphCount(W_FontFile *font);
/* the glyph of code in the font's cmap subtable for (platform, encoding), of format 0, 4, 6 or 12: 0 when the
 * font has no such subtable, else 1 and *glyph (0: the code is not mapped) */
int W_FontFileCmapGlyph(W_FontFile *font, unsigned platform, unsigned encoding, unsigned code, unsigned *glyph);
/* the glyph of a PostScript glyph name, by a CFF charset or a 'post' table; 0: none */
unsigned W_FontFileGlyphByName(W_FontFile *font, const char *name);
/* the name of a glyph into name (size bytes with its end); 0 when it has none or it does not fit */
int W_FontFileGlyphName(W_FontFile *font, unsigned glyph, char *name, size_t size);
/* the encoding a CFF or Type 1 font carries, code to glyph (0: none) into glyphs; 0 when it carries none */
int W_FontFileBuiltinEncoding(W_FontFile *font, unsigned glyphs[W_ENCODING_CODES]);
/* the glyph of a CID in a CID-keyed CFF font (by its charset); in other fonts the glyph numbered cid */
unsigned W_FontFileGlyphForCID(W_FontFile *font, unsigned cid);

/*
 * What text is set with besides the outlines, in font units, 0 where the
 * font does not say: the line gap of hhea, the subscript and superscript
 * offsets, the strikeout, the x-height and the cap height of OS/2, the
 * underline of post (its position below the baseline negative).
 */
typedef struct {
	int lineGap;
	int subscriptOffset, superscriptOffset;
	int strikeoutSize, strikeoutPosition;
	int xHeight, capHeight;
	int underlinePosition, underlineThickness;
} W_FontTypography;

void W_FontFileTypography(W_FontFile *font, W_FontTypography *typography);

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

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
