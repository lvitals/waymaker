/*
 * csspage.c -- a laid out document cut into pages (CSS Paged Media 3,
 * CSS Fragmentation 3)
 *
 * The document is laid out once, at the width of the page area, as one
 * long flow; the pages are slices of it, cut where Fragmentation 3 lets a
 * page end (4.1): between sibling block-level boxes in the flow (class A,
 * table rows among them) and between the line boxes of a block container
 * (class C). A page ends at the bottom border edge of what comes before
 * the break; the next starts at the top border edge of what comes after,
 * so the margins at a break are truncated (5.2). Boxes broken across
 * pages are sliced: their backgrounds and borders go on (box-decoration-
 * break: slice). Out-of-flow boxes and what no break point lets through
 * (a monolithic box taller than a page) are sliced where the page ends.
 *
 * Choosing a break (4.4): the first forced one (break-before and
 * break-after page, left, right, recto, verso, propagated from first and
 * last children; a change of the page property, Paged Media 3, 6.1) on
 * the page; else the last point that fits keeping the rules, which are
 * dropped as 4.4 says when none does: orphans and widows (rule 3) and
 * break-inside avoid (rule 2) first, then break-before and break-after
 * avoid (rule 1). A left or right break that lands on the wrong side
 * makes a blank page.
 *
 * The page box (Paged Media 3, 7, 8): the size descriptor of @page (auto
 * the caller's, the lengths, the page sizes of 7.2.1 and an orientation),
 * the margins of the page's style.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"

#include "csscomputeP.h"

#include "webbaseP.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the most pages a document makes; past it the rest goes on the last one (a hostile height) */
#define MAX_PAGES (1 << 20)

/* the rules of Fragmentation 3, 4.4, a break point keeps or not */
enum { RuleAvoid = 1, RuleInside = 2, RuleLines = 4 };

/* a forced break and the side it asks for */
enum { ForceNone, ForcePage, ForceLeft, ForceRight };

typedef struct {
	double cut, resume;	/* where the page ends, where the next one starts */
	int force;		/* Force* */
	unsigned broken;	/* the rules breaking here breaks: Rule* */
	const char *name;	/* the page type of what comes after (NULL auto) */
} Point;

typedef struct {
	const W_CSSLayout *l;
	Point *points;
	int count, capacity;
	int ltr;		/* the page progression: the first page a right one */
} Walk;

static int identIs(const W_CSSStyle *style, W_CSSLayoutProperty property, const char *word)
{
	const char *v = W_CSSLayoutIdent(style, property);

	return v && strcasecmp(v, word) == 0;
}

static double bottomOf(const W_CSSBox *b)
{
	return b->absY + b->border[W_CSSTop] + b->padding[W_CSSTop] + b->height + b->padding[W_CSSBottom]
	    + b->border[W_CSSBottom];
}

/* a forced break value of break-before or break-after (Fragmentation 3, 3.1), as a side; ForceNone none */
static int forcedValue(const W_CSSBox *b, W_CSSLayoutProperty property, int ltr)
{
	const char *v;

	if (b->node == NULL || (v = W_CSSLayoutIdent(b->style, property)) == NULL)
		return ForceNone;
	if (strcasecmp(v, "page") == 0 || strcasecmp(v, "always") == 0)
		return ForcePage;
	if (strcasecmp(v, "left") == 0)
		return ForceLeft;
	if (strcasecmp(v, "right") == 0)
		return ForceRight;
	/* recto: the side the first page is on; verso the other */
	if (strcasecmp(v, "recto") == 0)
		return ltr ? ForceRight : ForceLeft;
	if (strcasecmp(v, "verso") == 0)
		return ltr ? ForceLeft : ForceRight;
	return ForceNone;
}

static int avoids(const W_CSSBox *b, W_CSSLayoutProperty property)
{
	return b->node != NULL && (identIs(b->style, property, "avoid") || identIs(b->style, property, "avoid-page"));
}

/* a forced value combined with the one after it in the flow: a side the later one's (3.1) */
static int combine(int force, int later)
{
	if (later == ForceNone)
		return force;
	if (later == ForcePage && force != ForceNone)
		return force;
	return later;
}

/* the used page type of a box (Paged Media 3, 6.1): its page value, auto its parent's */
static const char *usedPage(const W_CSSBox *b)
{
	for (; b; b = b->parent) {
		const char *v;

		if (b->node && (v = W_CSSLayoutIdent(b->style, W_CSSP_Page)) != NULL && strcasecmp(v, "auto") != 0)
			return v;
	}
	return NULL;
}

/* the page type a box starts with: its first in-flow descendants' (their start value) */
static const char *startPage(const W_CSSBox *b)
{
	while (b->first && b->tablePart != W_CSSTableRow)
		b = b->first;
	return usedPage(b);
}

static int samePage(const char *a, const char *b)
{
	return (a == NULL && b == NULL) || (a && b && strcmp(a, b) == 0);
}

static void addPoint(Walk *w, double cut, double resume, int force, unsigned broken, const char *name)
{
	Point *p;

	if (w->count == w->capacity) {
		w->capacity = w->capacity ? w->capacity * 2 : 64;
		w->points = SX_Realloc(w->points, sizeof(Point) * (size_t)w->capacity);
	}
	p = &w->points[w->count++];
	p->cut = cut;
	p->resume = resume < cut ? cut : resume;
	p->force = force;
	p->broken = broken;
	p->name = name;
}

/* orphans or widows of a block container: a positive integer, 2 when it is not one */
static int lineCount(const W_CSSBox *b, W_CSSLayoutProperty property)
{
	const W_CSSValueList *v = W_CSSLayoutValue(b->style, property);

	for (int i = 0; i < v->count; i++)
		if (v->items[i].type == W_CSSNumber && v->items[i].number >= 1)
			return v->items[i].number < INT32_MAX ? (int)v->items[i].number : INT32_MAX;
	return 2;
}

/*
 * The break points in a box (its lines, between its children and in
 * them), in tree order: inside tells whether an ancestor (or the box)
 * avoids breaking inside. A table row is not entered: its cells side by
 * side break nowhere in common.
 */
static void collect(Walk *w, const W_CSSBox *box, int inside)
{
	/* the boxes to visit, iterative: the tree may be deeper than the stack */
	typedef struct {
		const W_CSSBox *box;
		int inside;
	} Item;
	Item *stack = NULL;
	int top = 0, capacity = 0;

#define PUSH(b, in) \
	do { \
		if (top == capacity) { \
			capacity = capacity ? capacity * 2 : 64; \
			stack = SX_Realloc(stack, sizeof(Item) * (size_t)capacity); \
		} \
		stack[top].box = (b); \
		stack[top].inside = (in); \
		top++; \
	} while (0)

	PUSH(box, inside);
	while (top > 0) {
		const W_CSSBox *b = stack[--top].box;
		int in = stack[top].inside || avoids(b, W_CSSP_BreakInside);
		if (b->inlines && b->inlines->lineCount > 1) {
			const W_CSSInline *t = b->inlines;
			double content = b->absY + b->border[W_CSSTop] + b->padding[W_CSSTop] + b->shift;
			int orphans = lineCount(b, W_CSSP_Orphans), widows = lineCount(b, W_CSSP_Widows);

			for (int i = 0; i + 1 < t->lineCount; i++) {
				unsigned broken = in ? RuleInside : 0;

				if (i + 1 < orphans || t->lineCount - (i + 1) < widows)
					broken |= RuleLines;
				addPoint(w, content + t->lines[i].top + t->lines[i].height, content + t->lines[i + 1].top,
					 ForceNone, broken, NULL);
			}
		}
		if (b->tablePart == W_CSSTableRow)
			continue;
		/* between each two children: their break values, the last child's after and the first's before
		 * carried out to them */
		for (const W_CSSBox *c = b->first; c && c->next; c = c->next) {
			const W_CSSBox *next = c->next;
			int force = ForceNone;
			unsigned broken = in ? RuleInside : 0;
			const char *after = startPage(next);

			/* in flow order: the last descendants' break-after, deepest first, then the next ones' before */
			{
				const W_CSSBox *chain[64];
				int n = 0;

				for (const W_CSSBox *d = c; d && n < 64; d = d->tablePart == W_CSSTableRow ? NULL : d->last)
					chain[n++] = d;
				while (n-- > 0) {
					force = combine(force, forcedValue(chain[n], W_CSSP_BreakAfter, w->ltr));
					if (avoids(chain[n], W_CSSP_BreakAfter))
						broken |= RuleAvoid;
				}
			}
			for (const W_CSSBox *d = next; d; d = d->tablePart == W_CSSTableRow ? NULL : d->first) {
				force = combine(force, forcedValue(d, W_CSSP_BreakBefore, w->ltr));
				if (avoids(d, W_CSSP_BreakBefore))
					broken |= RuleAvoid;
			}
			/* a page of another type starts on a page of its own */
			if (force == ForceNone && !samePage(usedPage(c), after))
				force = ForcePage;
			addPoint(w, bottomOf(c), next->absY, force, broken, after);
		}
		/* in any order: the points are sorted after */
		for (const W_CSSBox *c = b->first; c; c = c->next)
			PUSH(c, in);
	}
	SX_Free(stack);
#undef PUSH
}

static int comparePoints(const void *a, const void *b)
{
	const Point *p = a, *q = b;

	return p->cut < q->cut ? -1 : p->cut > q->cut;
}

static void addPage(W_CSSPage **pages, int *count, int *capacity, double top, double bottom, const char *name,
		    int blank, int ltr)
{
	W_CSSPage *p;

	if (*count == *capacity) {
		*capacity = *capacity ? *capacity * 2 : 16;
		*pages = SX_Realloc(*pages, sizeof(W_CSSPage) * (size_t)*capacity);
	}
	p = &(*pages)[*count];
	p->top = top;
	p->bottom = bottom;
	p->name = name;
	/* the first page a right one in a left-to-right progression (Paged Media 3, 4.2.2) */
	p->pseudos = (*count == 0 ? W_CSSPageFirst : 0) | ((*count % 2 == 0) == ltr ? W_CSSPageRight : W_CSSPageLeft)
	    | (blank ? W_CSSPageBlank : 0);
	(*count)++;
}

int W_CSSPaginate(const W_CSSLayout *l, double height, W_CSSPage **out)
{
	Walk w;
	W_CSSPage *pages = NULL;
	int count = 0, capacity = 0, next = 0;
	double top = 0, end;
	const char *name = NULL;

	*out = NULL;
	memset(&w, 0, sizeof(w));
	w.l = l;
	w.ltr = !(l->root && identIs(l->root->style, W_CSSP_Direction, "rtl"));
	if (!(height > 0))
		return 0;
	end = l->height;
	if (l->root) {
		collect(&w, l->root, 0);
		name = startPage(l->root);
		end = fmax(bottomOf(l->root), 0);
	}
	/* the points in the order of their cuts */
	if (w.count > 1)
		qsort(w.points, (size_t)w.count, sizeof(Point), comparePoints);
	while (count < MAX_PAGES - 1) {
		double limit = top + height;
		int chosen = -1, forced = -1;

		while (next < w.count && w.points[next].cut <= top)
			next++;
		for (int i = next; i < w.count && w.points[i].cut <= limit && forced < 0; i++)
			if (w.points[i].force != ForceNone)
				forced = i;
		if (forced < 0 && limit >= end) {
			addPage(&pages, &count, &capacity, top, fmax(end, top), name, 0, w.ltr);
			break;
		}
		if (forced >= 0) {
			chosen = forced;
		} else {
			/* the rules dropped as 4.4 says when nothing fits keeping them */
			static const unsigned allowed[] = { 0, RuleLines | RuleInside, RuleLines | RuleInside | RuleAvoid };

			for (size_t pass = 0; pass < sizeof(allowed) / sizeof(allowed[0]) && chosen < 0; pass++)
				for (int i = next; i < w.count && w.points[i].cut <= limit; i++)
					if ((w.points[i].broken & ~allowed[pass]) == 0)
						chosen = i;
		}
		if (chosen < 0) {
			/* nowhere to break: what is there sliced at the page's end */
			addPage(&pages, &count, &capacity, top, limit, name, 0, w.ltr);
			top = limit;
			continue;
		}
		addPage(&pages, &count, &capacity, top, w.points[chosen].cut, name, 0, w.ltr);
		{
			const Point *p = &w.points[chosen];
			/* the side the next page is on */
			int right = (count % 2 == 0) == w.ltr;

			if ((p->force == ForceLeft && right) || (p->force == ForceRight && !right))
				addPage(&pages, &count, &capacity, p->resume, p->resume, p->name, 1, w.ltr);
			top = p->resume > top ? p->resume : w.points[chosen].cut;
			name = p->name;
		}
	}
	if (count == MAX_PAGES - 1 && top < end)
		addPage(&pages, &count, &capacity, top, end, name, 0, w.ltr);
	SX_Free(w.points);
	*out = pages;
	return count;
}

/* ------------------------------------------------------------------ */
/* The page box                                                       */
/* ------------------------------------------------------------------ */

/* the page sizes of Paged Media 3, 7.2.1, in millimeters or inches: portrait */
static const struct {
	const char *name;
	double width, height;
	int inches;
} pageSizes[] = {
	{ "A5", 148, 210, 0 }, { "A4", 210, 297, 0 }, { "A3", 297, 420, 0 },
	{ "B5", 176, 250, 0 }, { "B4", 250, 353, 0 }, { "JIS-B5", 182, 257, 0 },
	{ "JIS-B4", 257, 364, 0 }, { "letter", 8.5, 11, 1 }, { "legal", 8.5, 14, 1 },
	{ "ledger", 11, 17, 1 },
};

#define PX_PER_INCH 96.0
#define MM_PER_INCH 25.4

/* a length of the size descriptor, in px: the absolute units, em and rem of the initial font size */
static int sizeLength(const W_CSSValue *v, double fontSize, double *px)
{
	W_CSSComputeContext x;

	if (v->type != W_CSSDimension && !(v->type == W_CSSNumber && v->number == 0))
		return 0;
	memset(&x, 0, sizeof(x));
	x.fontSize = x.rootFontSize = fontSize;
	return W_CSSValueInPx(&x, v, px) && *px > 0;
}

void W_CSSPageGeometry(W_CSSCascade *cascade, const W_CSSStyle *root, const char *name, unsigned pseudos,
		       double defaultWidth, double defaultHeight, W_CSSPageBox *box)
{
	W_CSSStyle *style = W_CSSComputePageStyle(cascade, name, pseudos, NULL, root);
	const W_CSSValueList *size = W_CSSStyleCustomProperty(style, "size");
	static const W_CSSLayoutProperty margins[4] = { W_CSSP_MarginTop, W_CSSP_MarginRight, W_CSSP_MarginBottom,
		W_CSSP_MarginLeft };
	double w = defaultWidth, h = defaultHeight, lengths[2];
	int count = 0, orientation = 0;	/* 1 portrait, 2 landscape */

	memset(box, 0, sizeof(*box));
	for (int i = 0; size && i < size->count; i++) {
		const W_CSSValue *v = &size->items[i];

		if (v->type == W_CSSWhitespace)
			continue;
		if (v->type == W_CSSIdent && strcasecmp(v->text, "portrait") == 0)
			orientation = 1;
		else if (v->type == W_CSSIdent && strcasecmp(v->text, "landscape") == 0)
			orientation = 2;
		else if (v->type == W_CSSIdent && strcasecmp(v->text, "auto") == 0)
			;
		else if (v->type == W_CSSIdent) {
			int known = 0;

			for (size_t k = 0; k < sizeof(pageSizes) / sizeof(pageSizes[0]); k++)
				if (strcasecmp(v->text, pageSizes[k].name) == 0) {
					double unit = pageSizes[k].inches ? PX_PER_INCH : PX_PER_INCH / MM_PER_INCH;

					w = pageSizes[k].width * unit;
					h = pageSizes[k].height * unit;
					known = 1;
				}
			if (!known) {
				/* not a size: the descriptor is invalid, auto */
				w = defaultWidth, h = defaultHeight, orientation = 0, count = 0;
				break;
			}
		} else if (count < 2 && sizeLength(v, W_CSSLayoutFontSize(style), &lengths[count])) {
			count++;
		} else {
			w = defaultWidth, h = defaultHeight, orientation = 0, count = 0;
			break;
		}
	}
	if (count >= 1) {
		w = lengths[0];
		h = count == 2 ? lengths[1] : lengths[0];
	}
	/* an orientation turns the size to it */
	if ((orientation == 1 && w > h) || (orientation == 2 && w < h)) {
		double t = w;

		w = h;
		h = t;
	}
	box->width = w;
	box->height = h;
	/* the margins: percentages of the page's width (left, right) or height (top, bottom); auto none */
	for (int i = 0; i < 4; i++) {
		box->margin[i] = W_CSSLayoutLength(style, margins[i], i % 2 ? w : h, NULL);
		if (!(box->margin[i] >= 0))
			box->margin[i] = 0;
	}
	if (box->margin[W_CSSLeft] + box->margin[W_CSSRight] > w)
		box->margin[W_CSSLeft] = box->margin[W_CSSRight] = 0;
	if (box->margin[W_CSSTop] + box->margin[W_CSSBottom] > h)
		box->margin[W_CSSTop] = box->margin[W_CSSBottom] = 0;
	W_FreeCSSStyle(style);
}
