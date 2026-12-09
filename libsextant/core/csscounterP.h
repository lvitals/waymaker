/*
 * csscounterP.h -- counter styles (CSS Counter Styles 3)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef CSSCOUNTERP_H
#define CSSCOUNTERP_H

#include "csscascadeP.h"

/* a predefined style that is an algorithm (Counter Styles 3, 7): strings are offsets into W_CSSCounterStrings
 * (0: none) */
typedef struct {
	unsigned name;
	unsigned alias;			/* another style's name plus 1: the style is that one; 0: none */
	unsigned suffix, negative, fallback;
	long rangeLow, rangeHigh;
	int infiniteLow, infiniteHigh;
	int algorithm;			/* W_CSSCounterChinese, W_CSSCounterEthiopic */
	int informal;			/* a Chinese informal style: no tens digit from ten to nineteen */
	unsigned digits[10];		/* the digits' code points (ethiopic: its ones, from 1) */
	unsigned tens[10];		/* ethiopic: its tens, from 10 */
	unsigned markers[3];		/* Chinese: tens, hundreds and thousands; ethiopic: the odd groups' and even
					 * groups' separators */
} W_CSSComplexCounterStyle;

enum { W_CSSCounterChinese, W_CSSCounterEthiopic };

extern const char W_CSSCounterStyleSheet[];
extern const char W_CSSListsStyleSheet[];
extern const char W_CSSCounterStrings[];
extern const W_CSSComplexCounterStyle W_CSSComplexCounterStyles[];
extern const int W_CSSComplexCounterStyleCount;

/*
 * The text of value in a counter style (Counter Styles 3): style a
 * <counter-style> value (a name, an ident, or symbols()), NULL decimal;
 * marker: with the style's prefix and suffix, as a list item's marker
 * (3.3, 3.4). A new string (SX_Free).
 */
char *W_CSSCounterRepresentation(W_CSSCascade *cascade, const W_CSSValue *style, long value, int marker);

#endif
