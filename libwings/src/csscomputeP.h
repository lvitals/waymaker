/*
 * csscomputeP.h -- computed values (private)
 *
 * What CSS Values and Units 4 makes of a value when it is computed:
 * dimensions in their canonical unit (lengths in px, angles in deg,
 * times in s, frequencies in hz, resolutions in dppx), the relative
 * lengths (em, rem, ex, ch, cap, ic, lh, the viewport and container
 * units) resolved against what the element gives, the math functions
 * evaluated as far as they can be (10.10: a percentage with nothing to
 * resolve it against kept, as calc(50% + 10px)), numbers as numbers, and
 * colors in their computed form (Color 4, 15). The cascade (csscascade.c)
 * applies this to each property, with what only a property says (the
 * keywords of font-size and font-weight, border widths) on top.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSCOMPUTEP_H
#define WINGS_CSSCOMPUTEP_H

#include "cssP.h"

typedef struct {
	double fontSize;		/* em, in px */
	double rootFontSize;		/* rem */
	double lineHeight, rootLineHeight;	/* lh, rlh */
	/* the font's x-height, cap height, "0" advance and "水" advance, in em (ex, cap, ch, ic) */
	double ex, cap, ch, ic;
	double rootEx, rootCap, rootCh, rootIc;
	double viewportWidth, viewportHeight;	/* vw, vh; the small, large and dynamic viewports the same */
	double containerWidth, containerHeight;	/* cqw, cqh: the nearest container's (the viewport's: none) */
	int vertical;			/* a vertical writing mode: vi and cqi are vertical */
	/* the element, for sibling-index() and sibling-count() (counted only when a value uses them: they walk its
	 * siblings); NULL none */
	const struct W_DomNode *element;
	double percentBasis;		/* > 0: a percentage is this many px at 100% (font-size, line-height) */
	int colors;			/* idents, hashes and color functions are colors (the grammar takes <color>) */
} W_CSSComputeContext;

/* the value computed into out (a new list): 1; 0 when computing changes nothing (out left empty) */
int W_CSSComputeValues(const W_CSSComputeContext *x, const W_CSSValueList *in, W_CSSValueList *out);

/* a length in px: 0 when the unit is not a length's */
int W_CSSLengthInPx(const W_CSSComputeContext *x, double number, const char *unit, double *px);

/* one value (a length, a percentage of the basis, a math function of them) in px: 0 when it is not one */
int W_CSSValueInPx(const W_CSSComputeContext *x, const W_CSSValue *v, double *px);

#endif
