/*
 * WBidi.h -- text written from right to left among text written from left
 * to right: the Unicode Bidirectional Algorithm (UAX #9; bidi.c)
 *
 * The classes of the characters and the visual order of a line. libwings
 * lays out its text fields and labels with it; the web engine (Sextant)
 * reaches it only through this header (:dir(), the order of a line).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WBIDI_H_
#define _WBIDI_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WUtil.h>

/* the bidirectional classes (Bidi_Class) */
typedef enum {
	W_BIDI_L, W_BIDI_R, W_BIDI_AL, W_BIDI_EN, W_BIDI_ES, W_BIDI_ET, W_BIDI_AN, W_BIDI_CS,
	W_BIDI_NSM, W_BIDI_BN, W_BIDI_B, W_BIDI_S, W_BIDI_WS, W_BIDI_ON, W_BIDI_LRE, W_BIDI_LRO,
	W_BIDI_RLE, W_BIDI_RLO, W_BIDI_PDF, W_BIDI_LRI, W_BIDI_RLI, W_BIDI_FSI, W_BIDI_PDI
} W_BidiClass;

W_BidiClass W_BidiClassOf(unsigned cp);

/* the marks and controls of direction (LRM, RLE, PDI...): they set the order, no glyph is drawn */
Bool W_IsBidiControl(unsigned cp);

/* any letter or digit written from right to left: the text needs W_BidiLayout */
Bool W_BidiNeeded(const char *text, int length);

/* a line of text as drawn, from left to right */
typedef struct {
	int count;
	unsigned *cp;	/* the code points, mirrored where they go from right to left ("(" as ")") */
	int *offset, *bytes;	/* where each one is in the text */
	unsigned char *level;	/* its embedding level: odd from right to left */
	int baseLevel;	/* of the paragraph: 0 or 1 */
} W_BidiLine;

/*
 * The visual order of a line (UAX #9: explicit embeddings, weak and neutral
 * types, implicit levels, reordering, mirroring). The controls of direction
 * are left out. baseLevel: 0, 1, or -1 for the first strong letter's (the
 * session's direction when there is none).
 */
void W_BidiLayout(const char *text, int length, int baseLevel, W_BidiLine *line);
void W_BidiFree(W_BidiLine *line);

/* the paragraph's direction (P2, P3): 1 when its first strong letter is right to left */
int W_BidiParagraphLevel(const char *text, int length);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
