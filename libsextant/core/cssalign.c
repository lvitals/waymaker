/*
 * cssalign.c -- the keywords of CSS Box Alignment 3 and the free space
 * they spread (csslayoutP.h): what flex and grid layout align with
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"

#include <strings.h>

/* whether an alignment value holds a keyword */
static int holds(const W_CSSValueList *list, const char *ident)
{
	for (int i = 0; i < list->count; i++)
		if (list->items[i].type == W_CSSIdent && strcasecmp(list->items[i].text, ident) == 0)
			return 1;
	return 0;
}

/*
 * An alignment (Box Alignment 3) along an axis that may be reversed: start
 * and end are the writing mode's, flex-start and flex-end the axis'; left
 * and right physical (row axes only). normal: stretch where it may
 * stretch (normalStretch), else start. auto: NULL here, the caller's.
 */
W_CSSAlign W_CSSAlignmentOf(const W_CSSValueList *list, int axisReversed, int physicalReversed, int normalStretch)
{
	if (holds(list, "center"))
		return W_CSSAlignCenter;
	if (holds(list, "space-between"))
		return W_CSSAlignSpaceBetween;
	if (holds(list, "space-around"))
		return W_CSSAlignSpaceAround;
	if (holds(list, "space-evenly"))
		return W_CSSAlignSpaceEvenly;
	if (holds(list, "stretch"))
		return W_CSSAlignStretch;
	if (holds(list, "baseline"))
		return W_CSSAlignBaseline;
	if (holds(list, "flex-end"))
		return W_CSSAlignEnd;
	if (holds(list, "flex-start") || holds(list, "self-start"))
		return W_CSSAlignStart;
	if (holds(list, "self-end"))
		return W_CSSAlignEnd;
	/* the writing mode's start: the axis' end when only the flex direction reversed it */
	if (holds(list, "start"))
		return axisReversed ? W_CSSAlignEnd : W_CSSAlignStart;
	if (holds(list, "end"))
		return axisReversed ? W_CSSAlignStart : W_CSSAlignEnd;
	if (holds(list, "left"))
		return physicalReversed ? W_CSSAlignEnd : W_CSSAlignStart;
	if (holds(list, "right"))
		return physicalReversed ? W_CSSAlignStart : W_CSSAlignEnd;
	return normalStretch ? W_CSSAlignStretch : W_CSSAlignStart;
}

/* the room an alignment leaves before the first of count things and between them, of free */
void W_CSSDistribute(W_CSSAlign align, double free, int count, double *before, double *between)
{
	*before = *between = 0;
	if (free < 0 && align != W_CSSAlignEnd && align != W_CSSAlignCenter)
		/* the fallbacks: the distributed ones start, or are centered (Box Alignment 3, 4.3) */
		align = align == W_CSSAlignSpaceAround || align == W_CSSAlignSpaceEvenly ? W_CSSAlignCenter : W_CSSAlignStart;
	switch (align) {
	case W_CSSAlignEnd:
		*before = free;
		break;
	case W_CSSAlignCenter:
		*before = free / 2;
		break;
	case W_CSSAlignSpaceBetween:
		*between = count > 1 ? free / (count - 1) : 0;
		break;
	case W_CSSAlignSpaceAround:
		*between = count > 0 ? free / count : 0;
		*before = *between / 2;
		break;
	case W_CSSAlignSpaceEvenly:
		*between = free / (count + 1);
		*before = *between;
		break;
	default:
		break;
	}
}
