/*
 * cssflex.c -- flex layout (CSS Flexible Box Layout 1)
 *
 * The in-flow children of a flex container are its flex items (csslayout.c
 * blockifies them, and makes each run of text among them an anonymous
 * one): each a formatting context of its own, laid out along a main axis
 * (flex-direction) in one line or several (flex-wrap), by the algorithm
 * of section 9: the flex base size of each from flex-basis or its
 * content, its hypothetical main size within min and max (min-width and
 * min-height auto being the automatic minimum of 4.5), the items
 * collected into lines, their flexible lengths resolved with flex-grow
 * and flex-shrink, freezing those min and max hold (9.7); the cross size
 * of each then from its content at that main size, of each line from its
 * items (baselines in), the lines placed by align-content, the items
 * stretched by align-self: stretch; the free space along each line taken
 * by auto margins, else spread by justify-content; each item aligned in
 * its line by auto margins or align-self. order changes where an item is
 * laid out, not where it paints. gap puts room between items and lines.
 *
 * Not here yet: fragmentation across pages, the last baseline, the
 * cross size of a stretched item laid out again unless it is a flex
 * container itself (its content stays where its own height put it),
 * percentages of a stretched item's height.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "webbaseP.h"

#include <math.h>
#include <string.h>
#include <strings.h>

/* the alignments of justify-content, align-content, align-items and align-self */
typedef enum {
	AlignStart,		/* flex-start, start, self-start, normal where it is not stretch, left, the fallbacks */
	AlignEnd,
	AlignCenter,
	AlignSpaceBetween,
	AlignSpaceAround,
	AlignSpaceEvenly,
	AlignStretch,
	AlignBaseline
} Align;

typedef struct {
	W_CSSBox *box;
	int order;
	double grow, shrink;
	double base;		/* the flex base size, a content size */
	double hypothetical;	/* ... within min and max */
	double minMain, maxMain;
	double main;		/* the target main size, then the used one (content box) */
	double mainEdges;	/* borders and paddings along the main axis */
	double crossEdges;
	double cross;		/* the cross size (content box) */
	double ascent;		/* a baseline-aligned item's baseline from its margin box's cross start */
	Align align;
	int autoMain[2], autoCross[2];	/* its margins at the main start and end, the cross start and end, auto */
	int frozen;
	double violation;
} Item;

typedef struct {
	int first, count;	/* into the items, in their order */
	double cross;		/* its cross size */
	double ascent;		/* the largest ascent of its baseline-aligned items */
	double position;	/* its cross start in the container's content box, from the cross start */
} Line;

/* how the axes lie: the main one horizontal (row) or not; which physical sides are each axis' start and end */
typedef struct {
	int row;
	int mainReversed, crossReversed;	/* the start of the axis at its physical end */
	int mainStart, mainEnd, crossStart, crossEnd;	/* W_CSSTop... */
	int wrap;
	int reverse, wrapReverse;	/* flex-direction: *-reverse; flex-wrap: wrap-reverse */
} Axes;

static const W_CSSValue *onlyValue(const W_CSSValueList *list)
{
	const W_CSSValue *found = NULL;

	for (int i = 0; i < list->count; i++) {
		if (list->items[i].type == W_CSSWhitespace)
			continue;
		if (found)
			return NULL;
		found = &list->items[i];
	}
	return found;
}

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *ident)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, ident) == 0;
}

/* a <number> property; fallback when it is none */
static double numberOf(const W_CSSStyle *style, W_CSSLayoutProperty property, double fallback)
{
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(style, property));

	return v && v->type == W_CSSNumber ? v->number : fallback;
}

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
static Align alignmentOf(const W_CSSValueList *list, int axisReversed, int physicalReversed, int normalStretch)
{
	if (holds(list, "center"))
		return AlignCenter;
	if (holds(list, "space-between"))
		return AlignSpaceBetween;
	if (holds(list, "space-around"))
		return AlignSpaceAround;
	if (holds(list, "space-evenly"))
		return AlignSpaceEvenly;
	if (holds(list, "stretch"))
		return AlignStretch;
	if (holds(list, "baseline"))
		return AlignBaseline;
	if (holds(list, "flex-end"))
		return AlignEnd;
	if (holds(list, "flex-start") || holds(list, "self-start"))
		return AlignStart;
	if (holds(list, "self-end"))
		return AlignEnd;
	/* the writing mode's start: the axis' end when only the flex direction reversed it */
	if (holds(list, "start"))
		return axisReversed ? AlignEnd : AlignStart;
	if (holds(list, "end"))
		return axisReversed ? AlignStart : AlignEnd;
	if (holds(list, "left"))
		return physicalReversed ? AlignEnd : AlignStart;
	if (holds(list, "right"))
		return physicalReversed ? AlignStart : AlignEnd;
	return normalStretch ? AlignStretch : AlignStart;
}

static int rightToLeft(const W_CSSStyle *style)
{
	return identIs(style, W_CSSP_Direction, "rtl");
}

static Axes axesOf(const W_CSSBox *box)
{
	const char *direction = W_CSSLayoutIdent(box->style, W_CSSP_FlexDirection);
	const char *wrap = W_CSSLayoutIdent(box->style, W_CSSP_FlexWrap);
	int rtl = rightToLeft(box->style), reverse = 0, wrapReverse = wrap && strcasecmp(wrap, "wrap-reverse") == 0;
	Axes a;

	a.row = !(direction && strncasecmp(direction, "column", 6) == 0);
	reverse = direction && strstr(direction, "-reverse") != NULL;
	a.wrap = wrap && strcasecmp(wrap, "nowrap") != 0;
	a.reverse = reverse;
	a.wrapReverse = wrapReverse;
	if (a.row) {
		a.mainReversed = rtl ^ reverse;
		a.crossReversed = wrapReverse;
		a.mainStart = a.mainReversed ? W_CSSRight : W_CSSLeft;
		a.mainEnd = a.mainReversed ? W_CSSLeft : W_CSSRight;
		a.crossStart = a.crossReversed ? W_CSSBottom : W_CSSTop;
		a.crossEnd = a.crossReversed ? W_CSSTop : W_CSSBottom;
	} else {
		a.mainReversed = reverse;
		a.crossReversed = rtl ^ wrapReverse;
		a.mainStart = a.mainReversed ? W_CSSBottom : W_CSSTop;
		a.mainEnd = a.mainReversed ? W_CSSTop : W_CSSBottom;
		a.crossStart = a.crossReversed ? W_CSSRight : W_CSSLeft;
		a.crossEnd = a.crossReversed ? W_CSSLeft : W_CSSRight;
	}
	return a;
}

static const W_CSSLayoutProperty marginProperty[4] = { W_CSSP_MarginTop, W_CSSP_MarginRight, W_CSSP_MarginBottom,
	W_CSSP_MarginLeft };

static int autoMargin(const W_CSSBox *box, int side)
{
	int a = 0;

	if (box->node == NULL)
		return 0;
	W_CSSLayoutLength(box->style, marginProperty[side], 0, &a);
	return a;
}

/* whether a property's one value is a percentage, or holds one */
static int isRelative(const W_CSSStyle *style, W_CSSLayoutProperty property)
{
	const W_CSSValue *v = onlyValue(W_CSSLayoutValue(style, property));

	return v && v->type != W_CSSDimension && v->type != W_CSSIdent && v->type != W_CSSNumber;
}

/* a gap (row-gap, column-gap) in px, percentages of basis (below 0: not known, none); normal is none here */
static double gapOf(const W_CSSStyle *style, W_CSSLayoutProperty property, double basis)
{
	int a = 0;
	double v;

	if (basis < 0 && isRelative(style, property))
		return 0;
	v = W_CSSLayoutLength(style, property, basis >= 0 ? basis : 0, &a);
	return a || v < 0 ? 0 : v;
}

/* whether the box is a scroll container along the axis: its automatic minimum size is then 0 (4.5) */
static int scrolls(const W_CSSBox *box, int horizontal)
{
	const char *v = W_CSSLayoutIdent(box->style, horizontal ? W_CSSP_OverflowX : W_CSSP_OverflowY);

	return box->node && v && strcasecmp(v, "visible") != 0 && strcasecmp(v, "clip") != 0;
}

static double clampSize(double size, double min, double max)
{
	if (size > max)
		size = max;
	if (size < min)
		size = min;
	return size;
}

/* the in-flow children, sorted by order (stable: equal orders in tree order) */
static Item *collectItems(W_CSSBox *box, int *count)
{
	Item *items;
	int n = 0;

	for (W_CSSBox *c = box->first; c; c = c->next)
		n++;
	items = SX_Alloc(sizeof(Item) * (size_t)(n > 0 ? n : 1));
	memset(items, 0, sizeof(Item) * (size_t)(n > 0 ? n : 1));
	n = 0;
	for (W_CSSBox *c = box->first; c; c = c->next) {
		Item it;
		int at = n;

		memset(&it, 0, sizeof(it));
		it.box = c;
		it.order = c->node ? (int)numberOf(c->style, W_CSSP_Order, 0) : 0;
		while (at > 0 && items[at - 1].order > it.order) {
			items[at] = items[at - 1];
			at--;
		}
		items[at] = it;
		n++;
	}
	*count = n;
	return items;
}

/* the width an item takes in a column, along the cross axis: stretched, or fit to its content (9.4, 11) */
static double crossWidth(W_CSSLayout *l, Item *it, double available, int stretch)
{
	W_CSSBox *b = it->box;
	double width, min, max, minimum, preferred, edges, margins;
	int autoWidth = 1, hasMax = 0;

	width = W_CSSBoxSize(b, W_CSSP_Width, available, 1, &autoWidth, NULL);
	if (autoWidth && stretch && !it->autoCross[0] && !it->autoCross[1]) {
		width = available - b->margin[W_CSSLeft] - b->margin[W_CSSRight] - it->crossEdges;
	} else if (autoWidth) {
		/* the intrinsic widths are margin boxes, with the edges of no basis: those taken out, then the right ones */
		W_CSSIntrinsicWidths(l, b, &minimum, &preferred);
		edges = b->margin[W_CSSLeft] + b->margin[W_CSSRight] + b->border[W_CSSLeft] + b->border[W_CSSRight]
		    + b->padding[W_CSSLeft] + b->padding[W_CSSRight];
		W_CSSBoxEdges(b, available);
		for (int side = W_CSSRight; side <= W_CSSLeft; side += 2)
			if (autoMargin(b, side))
				b->margin[side] = 0;
		margins = b->margin[W_CSSLeft] + b->margin[W_CSSRight];
		width = fmin(fmax(minimum - edges, available - margins - it->crossEdges), preferred - edges);
	}
	min = W_CSSBoxSize(b, W_CSSP_MinWidth, available, 1, NULL, NULL);
	max = W_CSSBoxSize(b, W_CSSP_MaxWidth, available, 1, NULL, &hasMax);
	return fmax(0, clampSize(width, min, hasMax ? max : HUGE_VAL));
}

/*
 * The flex base size and hypothetical main size of an item (9.2, 3), its
 * main min and max; for a column its width too (its cross size), at which
 * its content was measured.
 */
static void baseSize(W_CSSLayout *l, const Axes *a, Item *it, double width, double mainBasis,
		     double cbHeight, Align itemsAlign)
{
	W_CSSBox *b = it->box;
	W_CSSLayoutProperty size = a->row ? W_CSSP_Width : W_CSSP_Height;
	W_CSSLayoutProperty minSize = a->row ? W_CSSP_MinWidth : W_CSSP_MinHeight;
	W_CSSLayoutProperty maxSize = a->row ? W_CSSP_MaxWidth : W_CSSP_MaxHeight;
	double minContent = 0, maxContent = 0, edges0 = 0, specified = 0;
	int contentBased = 1, hasSpecified = 0, autoMin = 0, hasMax = 0, isAuto = 1;
	const char *basis = b->node ? W_CSSLayoutIdent(b->style, W_CSSP_FlexBasis) : "auto";

	it->grow = b->node ? numberOf(b->style, W_CSSP_FlexGrow, 0) : 0;
	it->shrink = b->node ? numberOf(b->style, W_CSSP_FlexShrink, 1) : 1;
	if (it->grow < 0)
		it->grow = 0;
	if (it->shrink < 0)
		it->shrink = 0;
	it->align = itemsAlign;
	if (b->node && !identIs(b->style, W_CSSP_AlignSelf, "auto"))
		it->align = alignmentOf(W_CSSLayoutValue(b->style, W_CSSP_AlignSelf), a->wrapReverse, 0, 1);
	/* the widths its content takes, its margins of no basis taken out (they are worked out again below) */
	if (a->row) {
		W_CSSContentIntrinsicWidths(l, b, &minContent, &maxContent);
		edges0 = b->margin[W_CSSLeft] + b->margin[W_CSSRight] + b->border[W_CSSLeft] + b->border[W_CSSRight]
		    + b->padding[W_CSSLeft] + b->padding[W_CSSRight];
		minContent = fmax(0, minContent - edges0);
		maxContent = fmax(0, maxContent - edges0);
	}
	/* margins, borders and paddings: percentages of the container's inline size */
	W_CSSBoxEdges(b, width);
	for (int i = 0; i < 4; i++)
		if (autoMargin(b, i))
			b->margin[i] = 0;
	it->autoMain[0] = autoMargin(b, a->mainStart);
	it->autoMain[1] = autoMargin(b, a->mainEnd);
	it->autoCross[0] = autoMargin(b, a->crossStart);
	it->autoCross[1] = autoMargin(b, a->crossEnd);
	it->mainEdges = a->row ? b->border[W_CSSLeft] + b->border[W_CSSRight] + b->padding[W_CSSLeft]
	    + b->padding[W_CSSRight] : b->border[W_CSSTop] + b->border[W_CSSBottom] + b->padding[W_CSSTop]
	    + b->padding[W_CSSBottom];
	it->crossEdges = a->row ? b->border[W_CSSTop] + b->border[W_CSSBottom] + b->padding[W_CSSTop]
	    + b->padding[W_CSSBottom] : b->border[W_CSSLeft] + b->border[W_CSSRight] + b->padding[W_CSSLeft]
	    + b->padding[W_CSSRight];

	/* the main size property, when it is definite: auto's basis, and a cap on the automatic minimum */
	if (b->node && !(mainBasis < 0 && W_CSSSizeDependsOnBasis(b, size))) {
		specified = W_CSSBoxSize(b, size, mainBasis >= 0 ? mainBasis : 0, a->row, &isAuto, NULL);
		hasSpecified = !isAuto;
	}
	if (basis == NULL || strcasecmp(basis, "auto") != 0) {
		/* a length or a percentage (of an indefinite main size: content), box-sizing as for width and height */
		if (basis == NULL && !(mainBasis < 0 && W_CSSSizeDependsOnBasis(b, W_CSSP_FlexBasis))) {
			int a2 = 0;
			double v = W_CSSLayoutLength(b->style, W_CSSP_FlexBasis, mainBasis >= 0 ? mainBasis : 0, &a2);

			if (!a2) {
				if (identIs(b->style, W_CSSP_BoxSizing, "border-box"))
					v -= it->mainEdges;
				it->base = fmax(0, v);
				contentBased = 0;
			}
		}
	} else if (hasSpecified) {
		it->base = specified;
		contentBased = 0;
	}

	if (!a->row) {
		/* a column: its width first, then its content's height at that width */
		double content;

		b->width = crossWidth(l, it, width, it->align == AlignStretch);
		content = W_CSSLayoutSizedBox(l, b, b->width, -1, cbHeight);
		minContent = maxContent = content;
	}
	if (contentBased)
		it->base = maxContent;

	/* min: auto is the automatic minimum, the content's, no larger than the size given (4.5) */
	it->minMain = W_CSSBoxSize(b, minSize, mainBasis >= 0 ? mainBasis : 0, a->row, &autoMin, NULL);
	if (b->node && mainBasis < 0 && W_CSSSizeDependsOnBasis(b, minSize))
		it->minMain = 0;
	if ((autoMin || b->node == NULL) && !scrolls(b, a->row))
		it->minMain = hasSpecified ? fmin(specified, minContent) : minContent;
	it->maxMain = W_CSSBoxSize(b, maxSize, mainBasis >= 0 ? mainBasis : 0, a->row, NULL, &hasMax);
	if (!hasMax || (b->node && mainBasis < 0 && W_CSSSizeDependsOnBasis(b, maxSize)))
		it->maxMain = HUGE_VAL;
	if (it->maxMain < it->minMain)
		it->maxMain = it->minMain;
	it->hypothetical = clampSize(it->base, it->minMain, it->maxMain);
}

static double outerMain(const Axes *a, const Item *it, double size)
{
	const W_CSSBox *b = it->box;

	return size + it->mainEdges + b->margin[a->mainStart] + b->margin[a->mainEnd];
}

static double outerCross(const Axes *a, const Item *it)
{
	const W_CSSBox *b = it->box;

	return it->cross + it->crossEdges + b->margin[a->crossStart] + b->margin[a->crossEnd];
}

/* the flexible lengths of a line's items resolved into available (9.7) */
static void resolveFlexible(const Axes *a, Item *items, int count, double available, double gaps)
{
	double hypothetical = gaps, initialFree = available - gaps;
	int growing;

	for (int i = 0; i < count; i++)
		hypothetical += outerMain(a, &items[i], items[i].hypothetical);
	growing = hypothetical < available;
	for (int i = 0; i < count; i++) {
		Item *it = &items[i];
		double factor = growing ? it->grow : it->shrink;

		it->frozen = factor == 0 || (growing && it->base > it->hypothetical)
		    || (!growing && it->base < it->hypothetical);
		it->main = it->frozen ? it->hypothetical : it->base;
		initialFree -= outerMain(a, it, it->main);
	}
	for (;;) {
		double free = available - gaps, factors = 0, scaled = 0, total = 0;
		int unfrozen = 0;

		for (int i = 0; i < count; i++) {
			Item *it = &items[i];

			free -= outerMain(a, it, it->frozen ? it->main : it->base);
			if (it->frozen)
				continue;
			unfrozen++;
			factors += growing ? it->grow : it->shrink;
			scaled += it->shrink * it->base;
		}
		if (unfrozen == 0)
			break;
		/* factors that sum below 1 take only that part of the free space */
		if (factors < 1 && fabs(initialFree * factors) < fabs(free))
			free = initialFree * factors;
		for (int i = 0; i < count; i++) {
			Item *it = &items[i];
			double target = it->base, clamped;

			if (it->frozen)
				continue;
			if (growing && factors > 0)
				target = it->base + free * it->grow / factors;
			else if (!growing && scaled > 0)
				target = it->base + free * it->shrink * it->base / scaled;
			clamped = fmax(0, clampSize(target, it->minMain, it->maxMain));
			it->violation = clamped - target;
			it->main = clamped;
			total += it->violation;
		}
		/* the violations: none, every item frozen; else those clamped the way the total goes */
		for (int i = 0; i < count; i++) {
			Item *it = &items[i];

			if (it->frozen)
				continue;
			if (total == 0 || (total > 0 && it->violation > 0) || (total < 0 && it->violation < 0))
				it->frozen = 1;
		}
	}
}

/* the room an alignment leaves before the first of count things and between them, of free */
static void distribute(Align align, double free, int count, double *before, double *between)
{
	*before = *between = 0;
	if (free < 0 && align != AlignEnd && align != AlignCenter)
		/* the fallbacks: the distributed ones start, or are centered (Box Alignment 3, 4.3) */
		align = align == AlignSpaceAround || align == AlignSpaceEvenly ? AlignCenter : AlignStart;
	switch (align) {
	case AlignEnd:
		*before = free;
		break;
	case AlignCenter:
		*before = free / 2;
		break;
	case AlignSpaceBetween:
		*between = count > 1 ? free / (count - 1) : 0;
		break;
	case AlignSpaceAround:
		*between = count > 0 ? free / count : 0;
		*before = *between / 2;
		break;
	case AlignSpaceEvenly:
		*between = free / (count + 1);
		*before = *between;
		break;
	default:
		break;
	}
}

/* an item's ascent: its first baseline from its margin box's cross start (row only), else its border box's bottom */
static double ascentOf(const Item *it)
{
	const W_CSSBox *b = it->box;
	double baseline, top = b->margin[W_CSSTop] + b->border[W_CSSTop] + b->padding[W_CSSTop];

	if (W_CSSFirstBaseline(b, &baseline))
		return top + baseline;
	return top + b->height + b->padding[W_CSSBottom] + b->border[W_CSSBottom];
}

double W_CSSLayoutFlex(W_CSSLayout *l, W_CSSBox *box, double ownHeight)
{
	Axes a = axesOf(box);
	double width = box->width, mainAvailable, crossDefinite, mainGap, crossGap, minHeight, maxHeight;
	double containerCross, containerMain, total;
	Item *items;
	Line *lines;
	int count, lineCount = 0, hasMax = 0, autoMin = 0;
	Align justify, itemsAlign, content;

	items = collectItems(box, &count);
	if (count == 0) {
		SX_Free(items);
		return 0;
	}
	/* the container's own height bounds, when its height comes from its content */
	minHeight = W_CSSBoxSize(box, W_CSSP_MinHeight, 0, 0, &autoMin, NULL);
	if (autoMin || W_CSSSizeDependsOnBasis(box, W_CSSP_MinHeight))
		minHeight = 0;
	maxHeight = W_CSSBoxSize(box, W_CSSP_MaxHeight, 0, 0, NULL, &hasMax);
	if (!hasMax || W_CSSSizeDependsOnBasis(box, W_CSSP_MaxHeight))
		maxHeight = HUGE_VAL;
	mainAvailable = a.row ? width : ownHeight;
	crossDefinite = a.row ? ownHeight : width;
	mainGap = gapOf(box->style, a.row ? W_CSSP_ColumnGap : W_CSSP_RowGap, a.row ? width : ownHeight);
	crossGap = gapOf(box->style, a.row ? W_CSSP_RowGap : W_CSSP_ColumnGap, a.row ? ownHeight : width);
	/* start and end: the writing mode's, the main axis' ends only when flex-direction reverses it; left and right
	 * physical, along a row */
	justify = alignmentOf(W_CSSLayoutValue(box->style, W_CSSP_JustifyContent), a.reverse, a.row && a.mainReversed,
			      0);
	itemsAlign = alignmentOf(W_CSSLayoutValue(box->style, W_CSSP_AlignItems), a.wrapReverse, 0, 1);
	content = alignmentOf(W_CSSLayoutValue(box->style, W_CSSP_AlignContent), a.wrapReverse, 0, 1);

	for (int i = 0; i < count; i++) {
		items[i].box->formattingRoot = 1;
		baseSize(l, &a, &items[i], width, mainAvailable, ownHeight, itemsAlign);
	}

	/* lines: the items while their hypothetical outer sizes fit (one line when nowrap), 9.3 */
	lines = SX_Alloc(sizeof(Line) * (size_t)count);
	memset(lines, 0, sizeof(Line) * (size_t)count);
	{
		double wrapAt = mainAvailable >= 0 ? mainAvailable : a.row ? HUGE_VAL : maxHeight;
		double used = 0;

		for (int i = 0; i < count; i++) {
			double outer = outerMain(&a, &items[i], items[i].hypothetical);
			Line *line = &lines[lineCount > 0 ? lineCount - 1 : 0];

			if (lineCount == 0 || (a.wrap && line->count > 0 && used + mainGap + outer > wrapAt)) {
				line = &lines[lineCount++];
				line->first = i;
				used = outer;
			} else
				used += mainGap + outer;
			line->count++;
		}
	}

	/* each line's flexible lengths; the main size of a column whose height is its content's */
	containerMain = mainAvailable;
	if (containerMain < 0) {
		double longest = 0;

		for (int k = 0; k < lineCount; k++) {
			double sum = mainGap * (lines[k].count - 1);

			for (int i = lines[k].first; i < lines[k].first + lines[k].count; i++)
				sum += outerMain(&a, &items[i], items[i].hypothetical);
			longest = fmax(longest, sum);
		}
		containerMain = clampSize(longest, minHeight, maxHeight);
	}
	for (int k = 0; k < lineCount; k++)
		resolveFlexible(&a, items + lines[k].first, lines[k].count, containerMain, mainGap * (lines[k].count - 1));

	/* each item's cross size from its content at its main size (9.4) */
	for (int i = 0; i < count; i++) {
		Item *it = &items[i];
		W_CSSBox *b = it->box;

		if (a.row) {
			W_CSSLayoutSizedBox(l, b, it->main, -1, ownHeight);
			it->cross = b->height;
			it->ascent = ascentOf(it);
		} else {
			W_CSSLayoutSizedBox(l, b, b->width, it->main, ownHeight);
			it->cross = b->width;
		}
	}

	/* the lines' cross sizes: a single line the container's when that is definite (9.4, 8, 15) */
	total = 0;
	for (int k = 0; k < lineCount; k++) {
		Line *line = &lines[k];
		double descent = 0;

		for (int i = line->first; i < line->first + line->count; i++) {
			Item *it = &items[i];

			if (a.row && it->align == AlignBaseline && !it->autoCross[0] && !it->autoCross[1]) {
				line->ascent = fmax(line->ascent, it->ascent);
				descent = fmax(descent, outerCross(&a, it) - it->ascent);
			} else
				line->cross = fmax(line->cross, outerCross(&a, it));
		}
		line->cross = fmax(line->cross, line->ascent + descent);
		total += line->cross + (k > 0 ? crossGap : 0);
	}
	if (!a.wrap && crossDefinite >= 0)
		lines[0].cross = total = crossDefinite;
	else if (!a.wrap && a.row)
		lines[0].cross = total = clampSize(total, minHeight, maxHeight);
	containerCross = crossDefinite >= 0 ? crossDefinite : a.row ? clampSize(total, minHeight, maxHeight) : total;

	/* the lines placed by align-content, stretched by it (9.4, 15) */
	{
		double free = containerCross - total, before = 0, between = 0, position;

		if (a.wrap && content == AlignStretch && free > 0) {
			for (int k = 0; k < lineCount; k++)
				lines[k].cross += free / lineCount;
			free = 0;
		}
		if (a.wrap)
			distribute(content == AlignStretch || content == AlignBaseline ? AlignStart : content, free,
				   lineCount, &before, &between);
		position = before;
		for (int k = 0; k < lineCount; k++) {
			lines[k].position = position;
			position += lines[k].cross + crossGap + between;
		}
	}

	/* each line: the items stretched, put along the main axis and aligned across it */
	for (int k = 0; k < lineCount; k++) {
		Line *line = &lines[k];
		double free = containerMain - mainGap * (line->count - 1), before, between, position;
		int autoMargins = 0;

		for (int i = line->first; i < line->first + line->count; i++) {
			Item *it = &items[i];
			W_CSSBox *b = it->box;
			int autoCross = 1;

			free -= outerMain(&a, it, it->main);
			autoMargins += it->autoMain[0] + it->autoMain[1];
			/* stretched: as tall (wide) as its line, its cross size property auto (9.4, 11) */
			if (it->align == AlignStretch && !it->autoCross[0] && !it->autoCross[1]) {
				W_CSSBoxSize(b, a.row ? W_CSSP_Height : W_CSSP_Width, 0, !a.row, &autoCross, NULL);
				if (b->node == NULL)
					autoCross = 1;
			} else
				autoCross = 0;
			if (autoCross && a.row) {
				int hasMaxCross = 0;
				double minCross = W_CSSBoxSize(b, W_CSSP_MinHeight, 0, 0, NULL, NULL);
				double maxCross = W_CSSBoxSize(b, W_CSSP_MaxHeight, 0, 0, NULL, &hasMaxCross);
				double stretched = line->cross - b->margin[a.crossStart] - b->margin[a.crossEnd] - it->crossEdges;

				stretched = fmax(0, clampSize(stretched, minCross, hasMaxCross ? maxCross : HUGE_VAL));
				if (stretched != b->height) {
					/* a flex container lays its items out again in its new height; other content stays */
					if (b->flex)
						W_CSSLayoutSizedBox(l, b, it->main, stretched, ownHeight);
					b->height = stretched;
				}
				it->cross = stretched;
			}
		}
		/* the free space: to the auto margins, else spread by justify-content (9.5) */
		before = between = 0;
		if (autoMargins > 0 && free > 0) {
			double each = free / autoMargins;

			for (int i = line->first; i < line->first + line->count; i++) {
				Item *it = &items[i];

				if (it->autoMain[0])
					it->box->margin[a.mainStart] = each;
				if (it->autoMain[1])
					it->box->margin[a.mainEnd] = each;
			}
		} else
			distribute(justify == AlignStretch || justify == AlignBaseline ? AlignStart : justify, free,
				   line->count, &before, &between);
		position = before;
		for (int i = line->first; i < line->first + line->count; i++) {
			Item *it = &items[i];
			W_CSSBox *b = it->box;
			double mainSize = it->main + it->mainEdges, crossSize = it->cross + it->crossEdges;
			double start = position + b->margin[a.mainStart], offset = 0;
			double room = line->cross - outerCross(&a, it), crossStart;

			/* across: auto margins take the room, else align-self (9.6, 8.3) */
			if (it->autoCross[0] || it->autoCross[1]) {
				if (room > 0 && it->autoCross[0] && it->autoCross[1])
					offset = room / 2;
				else if (room > 0 && it->autoCross[0])
					offset = room;
			} else if (it->align == AlignEnd) {
				offset = room;
			} else if (it->align == AlignCenter) {
				offset = room / 2;
			} else if (it->align == AlignBaseline && a.row) {
				offset = line->ascent - it->ascent;
			}
			crossStart = line->position + offset + b->margin[a.crossStart];
			if (a.row) {
				b->width = it->main;
				b->x = a.mainReversed ? containerMain - start - mainSize : start;
				b->y = a.crossReversed ? containerCross - crossStart - crossSize : crossStart;
			} else {
				b->height = it->main;
				b->y = a.mainReversed ? containerMain - start - mainSize : start;
				b->x = a.crossReversed ? containerCross - crossStart - crossSize : crossStart;
			}
			position = start + mainSize + b->margin[a.mainEnd] + mainGap + between;
		}
	}
	SX_Free(lines);
	SX_Free(items);
	return a.row ? containerCross : containerMain;
}

void W_CSSFlexIntrinsicWidths(W_CSSLayout *l, W_CSSBox *box, double *min, double *max)
{
	Axes a = axesOf(box);
	double gap = gapOf(box->style, W_CSSP_ColumnGap, -1);
	int n = 0;

	*min = *max = 0;
	for (W_CSSBox *c = box->first; c; c = c->next, n++) {
		double cmin, cmax;

		W_CSSIntrinsicWidths(l, c, &cmin, &cmax);
		if (a.row) {
			/* side by side: their max-contents; their min-contents too when they do not wrap */
			*max += cmax + (n > 0 ? gap : 0);
			*min = a.wrap ? fmax(*min, cmin) : *min + cmin + (n > 0 ? gap : 0);
		} else {
			*max = fmax(*max, cmax);
			*min = fmax(*min, cmin);
		}
	}
}
