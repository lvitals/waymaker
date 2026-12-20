/*
 * shape.h -- text shaping inside libwings (private): a line of text as the
 * glyphs drawn, from left to right, each with the bytes it stands for.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_SHAPE_H
#define W_SHAPE_H

#include "WINGsP.h"

/* Joining_Type: Non_Joining, Join_Causing, Dual_, Right_, Left_Joining, Transparent */
enum { W_JT_U, W_JT_C, W_JT_D, W_JT_R, W_JT_L, W_JT_T };

typedef struct {
	char code[5];	/* ISO 15924 */
	unsigned char joining;	/* has letters that join: shaped with the forms of its letters */
} W_Script;

typedef struct {
	unsigned lo, hi;
	unsigned char script;	/* index in W_Scripts; 0: Unknown */
	unsigned char joining;	/* W_JT_... */
	unsigned char ignorable;	/* Default_Ignorable_Code_Point: no glyph of its own unless the font has one */
} W_ShapingRange;

extern const W_Script W_Scripts[];	/* shapingclass.c (tools/genshaping) */
extern const int W_ScriptCount;
extern const W_ShapingRange W_ShapingRanges[];
extern const int W_ShapingRangeCount;

typedef struct {
	const W_Glyph *glyph;	/* NULL: nothing drawn */
	int offset, length;	/* the bytes of the text it stands for (its cluster) */
	int x, advance;	/* from the line's left */
	int xOffset, yOffset;	/* where it is drawn from x and the baseline (y up): a mark on its base */
	unsigned char level;	/* bidirectional: odd from right to left */
} W_ShapedGlyph;

typedef struct {
	int count;
	W_ShapedGlyph *glyphs;	/* in the order drawn, left to right */
	int width;
	int baseLevel;	/* of the paragraph: 0, or 1 from right to left */
} W_ShapedLine;

/*
 * The text in this font as drawn: in the bidirectional order (bidi.c), each
 * run of one script and one font file shaped by its GSUB (otlayout.c):
 * the forms of joining letters (isol, fina, medi, init), ligatures,
 * compositions and contextual forms. Tabs as spaces, the controls of
 * direction left out.
 */
void W_ShapeLine(WMFont *font, const char *text, int length, W_ShapedLine *line);
void W_FreeShapedLine(W_ShapedLine *line);
/* the width of the line W_ShapeLine makes */
int W_ShapedWidth(WMFont *font, const char *text, int length);
/* the lines a font keeps shaped, freed with it (wfont.c) */
void W_FreeShapeCache(struct W_ShapeCache *cache);

/* where the caret before byte pos is drawn; inside a ligature, its part */
int W_ShapedCaretX(const W_ShapedLine *line, const char *text, int length, int pos);
/* the byte offset of the caret position nearest to x */
int W_ShapedOffsetAtX(const W_ShapedLine *line, const char *text, int length, int x);

/* --- otlayout.c: OpenType's GSUB and GPOS --------------------------------- */

typedef struct {
	unsigned glyph;
	unsigned cp;	/* the character, while the glyph is still the one cmap gave it; 0 after */
	int start, end;	/* the bytes of its cluster */
	unsigned mask;	/* the features that apply to it (W_FEATURE_...) */
	unsigned char glyphClass;	/* GDEF's: 1 base, 2 ligature, 3 mark, 4 component; 0 none */
	unsigned char ligComponent;	/* a mark of a ligature: the component (from 1) it was on; 0 unknown */
	int attachTo;	/* a mark: the glyph it is placed on (GPOS), -1 none */
	int dx, dy;	/* from that glyph's origin to its own, in font units (y up) */
} W_LayoutGlyph;

typedef struct {
	W_LayoutGlyph *glyphs;
	int count, cap;
} W_LayoutBuffer;

/* the masks of the features: all glyphs have the global one; the forms of joining letters */
#define W_FEATURE_GLOBAL 0x01u
#define W_FEATURE_ISOL 0x02u
#define W_FEATURE_FINA 0x04u
#define W_FEATURE_MEDI 0x08u
#define W_FEATURE_INIT 0x10u

/*
 * The GSUB lookups of the features shapers turn on by default, for this
 * script (an OpenType tag; the font's default script when it has not got
 * it): ccmp, locl, rlig, rclt, calt, liga, clig, and for a joining script
 * first the forms isol, fina, medi, init, each a stage of its own.
 */
void W_ApplyGSUB(struct W_FontFile *file, unsigned scriptTag, Bool joining, W_LayoutBuffer *buf);
/* GPOS's marks on their bases, ligatures and marks (mark, mkmk, abvm, blwm): attachTo, dx, dy */
void W_ApplyGPOS(struct W_FontFile *file, unsigned scriptTag, W_LayoutBuffer *buf);
/* GDEF's class of a glyph (0: none, or no GDEF) */
unsigned W_GlyphClass(struct W_FontFile *file, unsigned glyph);
/* the per font data of otlayout.c, freed with the font (otfont.c) */
void W_FreeLayoutCache(void *cache);
/* otfont.c: a table of the font (GSUB, GDEF; NULL: none) and where otlayout.c keeps its data */
const unsigned char *W_FontFileTable(struct W_FontFile *file, const char *tag, size_t *length);
void **W_FontFileLayoutCache(struct W_FontFile *file);
unsigned W_FontFileSerial(struct W_FontFile *file);	/* never the same for two fonts opened */

#endif
