/* fontdata.h -- layout of the built-in glyph outlines (see tools/genfont.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_FONTDATA_H
#define W_FONTDATA_H

/* a glyph's path: the W_PATH_* commands of WFontFile.h; the style flags are its W_FONT_* */
#include <WINGs/WFontFile.h>

typedef struct W_OutlineGlyph {
	unsigned int codepoint;
	unsigned int advance;	/* font units */
	unsigned long offset;	/* into the face's paths */
} W_OutlineGlyph;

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
