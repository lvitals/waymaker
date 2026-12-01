/* fontdata.h -- layout of the built-in glyph outlines (see tools/genfont.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_FONTDATA_H
#define W_FONTDATA_H

/*
 * A glyph's path is a run of commands, each a byte followed by points;
 * a point is two zigzag varints (x, y) in font units, relative to the
 * previous point (y up). Contours close implicitly.
 */
enum {
	W_PATH_END = 0,
	W_PATH_MOVE = 1,	/* one point */
	W_PATH_LINE = 2,	/* one point */
	W_PATH_CURVE = 3	/* three points: cubic Bézier */
};

typedef struct W_OutlineGlyph {
	unsigned int codepoint;
	unsigned int advance;	/* font units */
	unsigned long offset;	/* into the face's paths */
} W_OutlineGlyph;

enum {
	W_FONT_BOLD = 1,
	W_FONT_ITALIC = 2
};

typedef struct W_FaceData {
	const char *family;	/* "sans" or "mono" */
	int style;
	int unitsPerEm;
	int ascender, descender;	/* font units, descender negative */
	int glyphCount;	/* sorted by codepoint */
	const W_OutlineGlyph *glyphs;
	const unsigned char *paths;
} W_FaceData;

extern const W_FaceData W_BuiltinFaces[];
extern const int W_BuiltinFaceCount;

#endif
