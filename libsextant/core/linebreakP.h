/*
 * linebreakP.h -- where a line of text may end: the Unicode Line Breaking
 * Algorithm (UAX #14), private (linebreak.c)
 *
 * The classes and the flags of each code point come from the Unicode
 * Character Database (linebreakdata.c, made by tools/genlinebreak); the
 * rules are those of the annex, LB1 to LB31, with the tailorings CSS Text
 * 3 asks for by line-break and word-break (5.2, 5.3). Measured by the
 * LineBreakTest.txt of the database.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_LINEBREAKP_H
#define WINGS_LINEBREAKP_H

/* the classes of Line_Break (UAX #14, 5.1) */
typedef enum {
	W_LB_AI, W_LB_AK, W_LB_AL, W_LB_AP, W_LB_AS, W_LB_B2, W_LB_BA, W_LB_BB, W_LB_BK, W_LB_CB, W_LB_CJ,
	W_LB_CL, W_LB_CM, W_LB_CP, W_LB_CR, W_LB_EB, W_LB_EM, W_LB_EX, W_LB_GL, W_LB_H2, W_LB_H3, W_LB_HL,
	W_LB_HY, W_LB_ID, W_LB_IN, W_LB_IS, W_LB_JL, W_LB_JT, W_LB_JV, W_LB_LF, W_LB_NL, W_LB_NS, W_LB_NU,
	W_LB_OP, W_LB_PO, W_LB_PR, W_LB_QU, W_LB_RI, W_LB_SA, W_LB_SG, W_LB_SP, W_LB_SY, W_LB_VF, W_LB_VI,
	W_LB_WJ, W_LB_XX, W_LB_ZW, W_LB_ZWJ
} W_LineBreakClass;

/* what the rules ask of a code point besides its class */
#define W_LB_EAST_ASIAN 1		/* East_Asian_Width F, W or H: the $EastAsian of LB19a, LB21a, LB30 */
#define W_LB_INITIAL 2			/* General_Category Pi (LB15a, LB19) */
#define W_LB_FINAL 4			/* General_Category Pf (LB15b, LB19) */
#define W_LB_UNASSIGNED_PICTOGRAPH 8	/* Extended_Pictographic and Cn (LB30b) */
#define W_LB_MARK 16			/* General_Category Mn or Mc: SA resolved to CM (LB1) */

typedef struct {
	unsigned lo, hi;
	unsigned char cls;		/* W_LineBreakClass */
	unsigned char flags;
} W_LineBreakRange;

/* linebreakdata.c: the ranges of every code point whose class is not AL or that has flags */
extern const W_LineBreakRange W_LineBreakRanges[];
extern const int W_LineBreakRangeCount;

/* a code point's class as the database gives it (before LB1), and its flags */
W_LineBreakClass W_LineBreakClassOf(unsigned cp, unsigned *flags);

/* CSS line-break (Text 3, 5.3) */
typedef enum {
	W_LineBreakNormal,		/* and auto: CJ as ID */
	W_LineBreakStrict,		/* CJ as NS: the annex's default */
	W_LineBreakLoose,		/* normal, and before iteration marks and between inseparable characters too */
	W_LineBreakAnywhere		/* around every typographic character unit, whatever forbids it */
} W_LineBreakStrictness;

/* CSS word-break (Text 3, 5.2) */
typedef enum {
	W_WordBreakNormal,
	W_WordBreakAll,			/* letters and digits break like ideographs */
	W_WordBreakKeepAll		/* ideographs and Hangul break like letters: only between words */
} W_WordBreak;

/* what may happen before a character */
typedef enum {
	W_BreakProhibited,
	W_BreakAllowed,
	W_BreakMandatory
} W_BreakOpportunity;

/*
 * The opportunities of a text of count code points: breaks[i] (count + 1
 * of them) the one before text[i], breaks[count] the end of the text
 * (mandatory, LB3), breaks[0] the start (prohibited, LB2). An object in
 * the text, an image in a line, is U+FFFC.
 */
void W_FindLineBreaks(const unsigned *text, int count, W_LineBreakStrictness strictness, W_WordBreak wordBreak,
		      unsigned char *breaks);

#endif
