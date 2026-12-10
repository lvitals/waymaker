/*
 * cssgrid.c -- grid layout (CSS Grid Layout 2)
 *
 * The in-flow children of a grid container are its grid items
 * (csslayout.c blockifies them, a run of text among them an anonymous
 * one). The explicit grid: the tracks of grid-template-columns and
 * grid-template-rows (lengths, percentages, fr, auto, min-content,
 * max-content, minmax(), fit-content(), repeat() of a count, auto-fill
 * and auto-fit, the line names between them) and the areas of
 * grid-template-areas, whose names name their lines too. Each item is
 * placed by grid-row-start, grid-row-end, grid-column-start and
 * grid-column-end (a line by number, negative from the end, or by name;
 * an area; span), the rest by the auto-placement of 8.5 in
 * grid-auto-flow's direction (dense or not), the grid growing implicit
 * tracks sized by grid-auto-rows and grid-auto-columns. The tracks are
 * sized by the algorithm of 11 (columns, then rows at the widths found):
 * fixed breadths, the content of the items in intrinsic tracks (those of
 * one track first, then those spanning several), the free space taken up
 * to the growth limits, flexible tracks sharing what is left (or, in an
 * indefinite size, sized so that their content fits), auto tracks
 * stretched; auto-fit tracks with no item collapse, and the gaps around
 * them. The tracks are aligned by justify-content and align-content,
 * each item in its area by justify-self and align-self (stretch for a
 * non-replaced item of auto size) or its auto margins.
 *
 * Not here yet: subgrid, masonry, baseline alignment, lines before the
 * first (an item placed there begins at the first), fragmentation.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "webbaseP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the most tracks of an axis: a hostile repeat() or line number makes no more (Grid 2, 7.2.3.2 lets it clamp) */
#define MAX_TRACKS 1000
#define COLUMNS 0
#define ROWS 1

typedef enum {
	BreadthLength,		/* a length, a percentage or calc() of both: value */
	BreadthFlex,		/* fr: flex */
	BreadthAuto,
	BreadthMinContent,
	BreadthMaxContent,
	BreadthFitContent	/* fit-content(value) */
} BreadthKind;

typedef struct {
	BreadthKind kind;
	const W_CSSValue *value;
	double flex;
} Breadth;

typedef struct {
	Breadth min, max;
} TrackSize;

typedef struct {
	TrackSize size;
	double base, limit;	/* the base size and the growth limit (below 0: infinite) */
	double position;	/* its start in the content box */
	int autoFit;		/* repeated by auto-fit: collapsed when no item is in it */
	int collapsed;
} Track;

typedef struct {
	char *name;
	int line;		/* 1 the first */
} LineName;

typedef struct {
	Track *tracks;
	int count, explicitCount;
	LineName *names;
	int nameCount;
	TrackSize *implicit;	/* grid-auto-rows or grid-auto-columns: the implicit tracks' sizes, in turn */
	int implicitCount;
	double gap;
	double available;	/* the content box's size along the axis; below 0: not known */
} Axis;

typedef struct {
	char *name;
	int start[2], end[2];	/* lines, 1 the first; end after its last track */
} Area;

typedef struct {
	W_CSSBox *box;
	int order;
	int start[2], span[2];	/* tracks, 0 the first; start -1: placed automatically */
	double minimum, maximum;	/* its contributions along the axis being sized (margin box) */
	W_CSSAlign justify, align;
} Item;

typedef struct {
	W_CSSLayout *l;
	W_CSSBox *box;
	Item *items;
	int count;
	Axis axis[2];
	Area *areas;
	int areaCount;
	int areaTracks[2];
} Grid;

/* ------------------------------------------------------------------ */
/* Values                                                             */
/* ------------------------------------------------------------------ */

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

static int isIdent(const W_CSSValue *v, const char *name)
{
	return v && v->type == W_CSSIdent && strcasecmp(v->text, name) == 0;
}

/* the values of a list but white space, up to a comma (from *at, left after it): how many, into out */
static int nextArgument(const W_CSSValueList *list, int *at, const W_CSSValue **out, int max)
{
	int n = 0;

	for (; *at < list->count && list->items[*at].type != W_CSSComma; (*at)++)
		if (list->items[*at].type != W_CSSWhitespace && n < max)
			out[n++] = &list->items[*at];
	if (*at < list->count)
		(*at)++;
	return n;
}

/* a track breadth (Grid 2, 7.2.1); 0 when the value is not one */
static int breadthOf(const W_CSSValue *v, Breadth *b)
{
	memset(b, 0, sizeof(*b));
	if (v == NULL)
		return 0;
	if (v->type == W_CSSDimension && strcasecmp(v->text, "fr") == 0) {
		b->kind = BreadthFlex;
		b->flex = v->number >= 0 ? v->number : 0;
	} else if (v->type == W_CSSDimension || v->type == W_CSSPercentage || v->type == W_CSSNumber
		   || (v->type == W_CSSFunction && strcasecmp(v->text, "calc") == 0)) {
		b->kind = BreadthLength;
		b->value = v;
	} else if (isIdent(v, "auto")) {
		b->kind = BreadthAuto;
	} else if (isIdent(v, "min-content")) {
		b->kind = BreadthMinContent;
	} else if (isIdent(v, "max-content")) {
		b->kind = BreadthMaxContent;
	} else {
		return 0;
	}
	return 1;
}

/* a track size: a breadth, minmax(), fit-content() (7.2.1); 0 when the value is not one */
static int trackSizeOf(const W_CSSValue *v, TrackSize *t)
{
	if (v && v->type == W_CSSFunction && strcasecmp(v->text, "minmax") == 0) {
		const W_CSSValue *a[2], *b[2];
		int at = 0;

		if (nextArgument(&v->values, &at, a, 2) != 1 || nextArgument(&v->values, &at, b, 2) != 1
		    || !breadthOf(a[0], &t->min) || !breadthOf(b[0], &t->max))
			return 0;
		if (t->min.kind == BreadthFlex)
			t->min.kind = BreadthAuto;	/* a flexible minimum is invalid: taken as auto */
		return 1;
	}
	if (v && v->type == W_CSSFunction && strcasecmp(v->text, "fit-content") == 0) {
		const W_CSSValue *a[2];
		int at = 0;

		if (nextArgument(&v->values, &at, a, 2) != 1)
			return 0;
		memset(t, 0, sizeof(*t));
		t->min.kind = BreadthAuto;
		t->max.kind = BreadthFitContent;
		t->max.value = a[0];
		return 1;
	}
	if (!breadthOf(v, &t->max))
		return 0;
	/* one breadth: both, a flexible one's minimum auto */
	t->min = t->max;
	if (t->min.kind == BreadthFlex)
		t->min.kind = BreadthAuto;
	return 1;
}

/* a length breadth in px against a basis (below 0: not known, a percentage then not definite); 0 when not definite */
static int lengthOf(const Breadth *b, double basis, double *px)
{
	if (b->kind != BreadthLength && b->kind != BreadthFitContent)
		return 0;
	if (basis < 0 && b->value->type != W_CSSDimension && b->value->type != W_CSSNumber)
		return 0;
	return W_CSSLayoutValueInPx(b->value, basis >= 0 ? basis : 0, px);
}

/* ------------------------------------------------------------------ */
/* The explicit grid                                                  */
/* ------------------------------------------------------------------ */

static void addTrack(Axis *a, const TrackSize *size, int autoFit)
{
	if (a->count >= MAX_TRACKS)
		return;
	a->tracks = SX_Realloc(a->tracks, sizeof(Track) * (size_t)(a->count + 1));
	memset(&a->tracks[a->count], 0, sizeof(Track));
	a->tracks[a->count].size = *size;
	a->tracks[a->count].autoFit = autoFit;
	a->count++;
}

/* the names of a [ ] block given to the line that comes next */
static void addNames(Axis *a, const W_CSSValue *block)
{
	for (int i = 0; i < block->values.count; i++) {
		const W_CSSValue *x = &block->values.items[i];

		if (x->type != W_CSSIdent)
			continue;
		a->names = SX_Realloc(a->names, sizeof(LineName) * (size_t)(a->nameCount + 1));
		a->names[a->nameCount].name = SX_Strdup(x->text);
		a->names[a->nameCount].line = a->count + 1;
		a->nameCount++;
	}
}

/* the breadth a repeated track takes for the repetitions that fit (7.2.3.2): its fixed maximum, else minimum */
static int fixedBreadth(const TrackSize *t, double basis, double *px)
{
	return (t->max.kind != BreadthFlex && lengthOf(&t->max, basis, px)) || lengthOf(&t->min, basis, px);
}

/* a repeat(): its count, or as many as fit for auto-fill and auto-fit */
static void addRepeat(Axis *a, const W_CSSValue *repeat)
{
	const W_CSSValue *count[2];
	int at = 0, times, autoRepeat, autoFit, start = at, n = 0;
	double size = 0;

	if (nextArgument(&repeat->values, &at, count, 2) != 1)
		return;
	start = at;
	autoFit = isIdent(count[0], "auto-fit");
	autoRepeat = autoFit || isIdent(count[0], "auto-fill");
	if (!autoRepeat && (count[0]->type != W_CSSNumber || count[0]->number < 1))
		return;
	/* the tracks of one repetition: how many, how wide when fixed */
	for (int i = start; i < repeat->values.count; i++) {
		TrackSize t;
		double px = 0;

		if (trackSizeOf(&repeat->values.items[i], &t)) {
			n++;
			if (autoRepeat && !fixedBreadth(&t, a->available, &px))
				autoRepeat = -1;	/* not fixed: one repetition */
			size += px;
		}
	}
	if (n == 0)
		return;
	if (autoRepeat > 0 && a->available >= 0 && size + n * a->gap > 0)
		times = (int)floor((a->available + a->gap) / (size + n * a->gap));
	else if (autoRepeat)
		times = 1;
	else
		times = count[0]->number > MAX_TRACKS ? MAX_TRACKS : (int)count[0]->number;
	if (times < 1)
		times = 1;
	for (int k = 0; k < times && a->count < MAX_TRACKS; k++)
		for (int i = start; i < repeat->values.count; i++) {
			const W_CSSValue *x = &repeat->values.items[i];
			TrackSize t;

			if (x->type == W_CSSBlock && x->bracket == W_CSSOpenSquare)
				addNames(a, x);
			else if (trackSizeOf(x, &t))
				addTrack(a, &t, autoFit);
		}
}

/* grid-template-rows or -columns: its tracks and line names (7.2) */
static void readTemplate(Axis *a, const W_CSSValueList *list)
{
	for (int i = 0; i < list->count; i++) {
		const W_CSSValue *x = &list->items[i];
		TrackSize t;

		if (x->type == W_CSSBlock && x->bracket == W_CSSOpenSquare)
			addNames(a, x);
		else if (x->type == W_CSSFunction && strcasecmp(x->text, "repeat") == 0)
			addRepeat(a, x);
		else if (trackSizeOf(x, &t))
			addTrack(a, &t, 0);
	}
	a->explicitCount = a->count;
}

/* grid-auto-rows or -columns: the sizes implicit tracks take in turn */
static void readImplicit(Axis *a, const W_CSSValueList *list)
{
	for (int i = 0; i < list->count; i++) {
		TrackSize t;

		if (trackSizeOf(&list->items[i], &t) && a->implicitCount < MAX_TRACKS) {
			a->implicit = SX_Realloc(a->implicit, sizeof(TrackSize) * (size_t)(a->implicitCount + 1));
			a->implicit[a->implicitCount++] = t;
		}
	}
}

/* grid-template-areas (7.3): each name's rectangle; none when the rows are not of one length */
static void readAreas(Grid *g, const W_CSSValueList *list)
{
	int rows = 0, columns = -1;

	for (int i = 0; i < list->count; i++) {
		const W_CSSValue *x = &list->items[i];
		const char *s;
		int column = 0;

		if (x->type != W_CSSString)
			continue;
		for (s = x->text; *s;) {
			const char *start;
			char *name;
			int k;

			while (*s == ' ' || *s == '\t' || *s == '\n')
				s++;
			if (*s == 0)
				break;
			start = s;
			if (*s == '.') {
				/* a null cell: a run of periods */
				while (*s == '.')
					s++;
				column++;
				continue;
			}
			while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '.')
				s++;
			name = SX_Strndup(start, (size_t)(s - start));
			for (k = 0; k < g->areaCount && strcmp(g->areas[k].name, name) != 0; k++)
				;
			if (k == g->areaCount) {
				g->areas = SX_Realloc(g->areas, sizeof(Area) * (size_t)(g->areaCount + 1));
				g->areas[k].name = name;
				g->areas[k].start[COLUMNS] = column + 1;
				g->areas[k].start[ROWS] = rows + 1;
				g->areas[k].end[COLUMNS] = column + 2;
				g->areas[k].end[ROWS] = rows + 2;
				g->areaCount++;
			} else {
				SX_Free(name);
				if (column + 2 > g->areas[k].end[COLUMNS])
					g->areas[k].end[COLUMNS] = column + 2;
				g->areas[k].end[ROWS] = rows + 2;
			}
			column++;
		}
		if (columns >= 0 && column != columns) {
			/* rows of different lengths: the value is invalid (7.3) */
			for (int k = 0; k < g->areaCount; k++)
				SX_Free(g->areas[k].name);
			SX_Free(g->areas);
			g->areas = NULL;
			g->areaCount = 0;
			return;
		}
		columns = column;
		rows++;
	}
	g->areaTracks[COLUMNS] = columns > 0 ? columns : 0;
	g->areaTracks[ROWS] = columns > 0 ? rows : 0;
}

/* ------------------------------------------------------------------ */
/* Placement (8)                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
	int kind;		/* 0 auto, 1 a line, 2 a span */
	int n;			/* the line (1 the first) or the span */
} LinePlacement;

/* the nth line (from the end when negative) of a name, area names' -start and -end included; 0 none */
static int namedLine(const Grid *g, int axis, const char *name, int nth)
{
	const Axis *a = &g->axis[axis];
	int lines[MAX_TRACKS + 2], count = 0;
	size_t n = strlen(name);

	for (int i = 0; i < a->nameCount; i++)
		if (strcmp(a->names[i].name, name) == 0 && count < MAX_TRACKS + 2)
			lines[count++] = a->names[i].line;
	/* an area's name-start and name-end (7.3.2) */
	for (int i = 0; i < g->areaCount && count < MAX_TRACKS + 2; i++) {
		size_t k = strlen(g->areas[i].name);

		if (n == k + 6 && strncmp(name, g->areas[i].name, k) == 0 && strcmp(name + k, "-start") == 0)
			lines[count++] = g->areas[i].start[axis];
		else if (n == k + 4 && strncmp(name, g->areas[i].name, k) == 0 && strcmp(name + k, "-end") == 0)
			lines[count++] = g->areas[i].end[axis];
	}
	if (count == 0 || nth == 0)
		return 0;
	/* in order */
	for (int i = 1; i < count; i++)
		for (int k = i; k > 0 && lines[k - 1] > lines[k]; k--) {
			int t = lines[k];

			lines[k] = lines[k - 1];
			lines[k - 1] = t;
		}
	if (nth > 0)
		return nth <= count ? lines[nth - 1] : 0;
	return -nth <= count ? lines[count + nth] : 0;
}

/* a grid-*-start or -end value (8.3) resolved to a line or a span; start: it is a -start */
static LinePlacement placementOf(const Grid *g, const W_CSSStyle *style, W_CSSLayoutProperty property, int axis,
				 int start)
{
	const W_CSSValueList *list = W_CSSLayoutValue(style, property);
	const W_CSSValue *number = NULL, *name = NULL;
	LinePlacement p = { 0, 1 };
	int span = 0;

	for (int i = 0; i < list->count; i++) {
		const W_CSSValue *x = &list->items[i];

		if (isIdent(x, "span"))
			span = 1;
		else if (x->type == W_CSSNumber)
			number = x;
		else if (x->type == W_CSSIdent && !isIdent(x, "auto"))
			name = x;
	}
	if (span) {
		p.kind = 2;
		p.n = number && number->number >= 1 ? (int)fmin(number->number, MAX_TRACKS) : 1;
		return p;
	}
	if (number && number->number != 0) {
		int n = (int)fmax(fmin(number->number, MAX_TRACKS), -MAX_TRACKS);

		if (name) {
			int line = namedLine(g, axis, name->text, n);

			if (line > 0)
				p.kind = 1, p.n = line;
			return p;
		}
		p.kind = 1;
		/* negative: from the end of the explicit grid */
		p.n = n > 0 ? n : g->axis[axis].explicitCount + 2 + n;
		if (p.n < 1)
			p.n = 1;
		return p;
	}
	if (name) {
		/* an area of that name, its line on this side; else a line name-start or name-end; else one named so */
		char *suffixed = SX_Strdup(name->text);
		int line;

		for (int i = 0; i < g->areaCount; i++)
			if (strcmp(g->areas[i].name, name->text) == 0) {
				p.kind = 1;
				p.n = start ? g->areas[i].start[axis] : g->areas[i].end[axis];
				SX_Free(suffixed);
				return p;
			}
		SX_Free(suffixed);
		suffixed = SX_Alloc(strlen(name->text) + sizeof("-start"));
		strcpy(suffixed, name->text);
		strcat(suffixed, start ? "-start" : "-end");
		line = namedLine(g, axis, suffixed, 1);
		SX_Free(suffixed);
		if (line == 0)
			line = namedLine(g, axis, name->text, 1);
		if (line > 0)
			p.kind = 1, p.n = line;
	}
	return p;
}

/* an item's tracks along an axis from its two placements: start -1 when it is placed automatically (8.3.1) */
static void resolveAxis(Item *it, int axis, LinePlacement s, LinePlacement e)
{
	int start = -1, span = 1;

	if (s.kind == 1 && e.kind == 1) {
		start = s.n < e.n ? s.n : e.n;
		span = abs(e.n - s.n);
		if (span == 0)
			span = 1;
	} else if (s.kind == 1) {
		start = s.n;
		span = e.kind == 2 ? e.n : 1;
	} else if (e.kind == 1) {
		span = s.kind == 2 ? s.n : 1;
		start = e.n - span;
		if (start < 1)
			start = 1;	/* lines before the first are not made: it begins at the first */
	} else {
		span = s.kind == 2 ? s.n : e.kind == 2 ? e.n : 1;
	}
	it->start[axis] = start > 0 ? start - 1 : -1;
	it->span[axis] = span;
}

/* the occupied cells: lines along the axis that grows, each as many cells as the other axis has tracks */
typedef struct {
	unsigned char *cells;
	int lines, width;
} Occupied;

static void growTo(Occupied *o, int lines)
{
	if (lines <= o->lines)
		return;
	o->cells = SX_Realloc(o->cells, (size_t)lines * (size_t)o->width);
	memset(o->cells + (size_t)o->lines * (size_t)o->width, 0, (size_t)(lines - o->lines) * (size_t)o->width);
	o->lines = lines;
}

static int fits(Occupied *o, int line, int lineSpan, int cell, int cellSpan)
{
	if (cell + cellSpan > o->width)
		return 0;
	growTo(o, line + lineSpan);
	for (int r = line; r < line + lineSpan; r++)
		for (int c = cell; c < cell + cellSpan; c++)
			if (o->cells[(size_t)r * (size_t)o->width + (size_t)c])
				return 0;
	return 1;
}

static void occupy(Occupied *o, int line, int lineSpan, int cell, int cellSpan)
{
	growTo(o, line + lineSpan);
	for (int r = line; r < line + lineSpan; r++)
		for (int c = cell; c < cell + cellSpan && c < o->width; c++)
			o->cells[(size_t)r * (size_t)o->width + (size_t)c] = 1;
}

/*
 * The grid item placement algorithm (8.5), along grid-auto-flow: the
 * items of a definite position, then those locked to a line of the axis
 * that grows, then the rest from a cursor (back to the start for each
 * when dense). major: the axis the cursor walks along a line (columns
 * for row); the other one grows.
 */
static void placeItems(Grid *g, int major, int dense)
{
	int minor = 1 - major, width = g->axis[major].count;
	Occupied o = { NULL, 0, 0 };
	int cursorLine = 0, cursorCell = 0;

	/* the tracks along the major axis: the explicit ones and as many as the items ask */
	for (int i = 0; i < g->count; i++) {
		Item *it = &g->items[i];
		int reach = it->start[major] >= 0 ? it->start[major] + it->span[major] : it->span[major];

		if (reach > width)
			width = reach > MAX_TRACKS ? MAX_TRACKS : reach;
	}
	if (width < 1)
		width = 1;
	o.width = width;
	for (int i = 0; i < g->count; i++) {
		Item *it = &g->items[i];

		if (it->span[major] > width)
			it->span[major] = width;
		if (it->start[major] + it->span[major] > width)
			it->start[major] = width - it->span[major];
		if (it->start[major] >= 0 && it->start[minor] >= 0)
			occupy(&o, it->start[minor], it->span[minor], it->start[major], it->span[major]);
	}
	/* locked to a line of the growing axis: the first place along it */
	for (int i = 0; i < g->count; i++) {
		Item *it = &g->items[i];
		int cell = 0;

		if (it->start[minor] < 0 || it->start[major] >= 0)
			continue;
		while (!fits(&o, it->start[minor], it->span[minor], cell, it->span[major]) && cell + it->span[major] < width)
			cell++;
		it->start[major] = cell;
		occupy(&o, it->start[minor], it->span[minor], cell, it->span[major]);
	}
	/* the rest */
	for (int i = 0; i < g->count; i++) {
		Item *it = &g->items[i];

		if (it->start[minor] >= 0)
			continue;
		if (dense)
			cursorLine = cursorCell = 0;
		if (it->start[major] >= 0) {
			/* its cell fixed: the next line where it fits, past the cursor */
			if (it->start[major] < cursorCell)
				cursorLine++;
			while (!fits(&o, cursorLine, it->span[minor], it->start[major], it->span[major]))
				cursorLine++;
			cursorCell = it->start[major];
		} else {
			for (;; cursorLine++, cursorCell = 0) {
				while (cursorCell + it->span[major] <= width
				       && !fits(&o, cursorLine, it->span[minor], cursorCell, it->span[major]))
					cursorCell++;
				if (cursorCell + it->span[major] <= width)
					break;
			}
			it->start[major] = cursorCell;
		}
		it->start[minor] = cursorLine;
		occupy(&o, cursorLine, it->span[minor], it->start[major], it->span[major]);
		cursorCell = it->start[major] + it->span[major];
	}
	SX_Free(o.cells);
	/* the implicit tracks: the grid as large as its items reach */
	for (int axis = 0; axis < 2; axis++) {
		Axis *a = &g->axis[axis];
		int reach = axis == major ? width : 0;

		for (int i = 0; i < g->count; i++)
			if (g->items[i].start[axis] + g->items[i].span[axis] > reach)
				reach = g->items[i].start[axis] + g->items[i].span[axis];
		if (reach > MAX_TRACKS)
			reach = MAX_TRACKS;
		while (a->count < reach) {
			TrackSize t;

			if (a->implicitCount)
				t = a->implicit[(a->count - a->explicitCount) % a->implicitCount];
			else
				memset(&t, 0, sizeof(t)), t.min.kind = t.max.kind = BreadthAuto;
			addTrack(a, &t, 0);
		}
	}
	/* auto-fit tracks no item is in collapse (7.2.3.2) */
	for (int axis = 0; axis < 2; axis++) {
		Axis *a = &g->axis[axis];

		for (int t = 0; t < a->count; t++) {
			int used = 0;

			if (!a->tracks[t].autoFit)
				continue;
			for (int i = 0; i < g->count && !used; i++)
				used = t >= g->items[i].start[axis] && t < g->items[i].start[axis] + g->items[i].span[axis];
			a->tracks[t].collapsed = !used;
		}
	}
}

/* ------------------------------------------------------------------ */
/* Track sizing (11)                                                  */
/* ------------------------------------------------------------------ */

static int intrinsicMin(const Track *t)
{
	return t->size.min.kind == BreadthAuto || t->size.min.kind == BreadthMinContent
	       || t->size.min.kind == BreadthMaxContent;
}

static int intrinsicMax(const Track *t)
{
	return t->size.max.kind == BreadthAuto || t->size.max.kind == BreadthMinContent
	       || t->size.max.kind == BreadthMaxContent || t->size.max.kind == BreadthFitContent;
}

static int flexible(const Track *t)
{
	return t->size.max.kind == BreadthFlex;
}

/* the gaps between the tracks from first to last, collapsed ones and those after them left out */
static double gapsBetween(const Axis *a, int first, int last)
{
	int shown = 0;

	for (int t = first; t <= last; t++)
		shown += !a->tracks[t].collapsed;
	return shown > 1 ? a->gap * (shown - 1) : 0;
}

/* whether an item spans a flexible track */
static int spansFlexible(const Axis *a, const Item *it, int axis)
{
	for (int t = it->start[axis]; t < it->start[axis] + it->span[axis]; t++)
		if (flexible(&a->tracks[t]))
			return 1;
	return 0;
}

/*
 * The tracks of an axis sized (11.3 to 11.8) from the items'
 * contributions (it->minimum, it->maximum: their margin boxes, the
 * min-content and max-content ones). minimum: sized for the grid's
 * min-content size (no free space taken, flexible tracks by their
 * content's minimum). stretch: auto tracks take the free space left.
 */
static void sizeTracks(Grid *g, int axis, int minimum, int stretch)
{
	Axis *a = &g->axis[axis];
	double available = a->available, used, fr = 0;
	int widest = 1;

	/* 11.4: fixed breadths; the growth limit infinite for an intrinsic or flexible maximum */
	for (int t = 0; t < a->count; t++) {
		Track *k = &a->tracks[t];
		double px;

		k->base = lengthOf(&k->size.min, available, &px) && k->size.min.kind == BreadthLength ? px : 0;
		k->limit = k->size.max.kind == BreadthLength && lengthOf(&k->size.max, available, &px) ? px : -1;
		if (k->limit >= 0 && k->limit < k->base)
			k->limit = k->base;
		if (k->collapsed)
			k->base = k->limit = 0;
	}
	/* 11.5: the intrinsic tracks from their items, those of one track first, then the spanning ones, by span */
	for (int i = 0; i < g->count; i++)
		if (g->items[i].span[axis] > widest)
			widest = g->items[i].span[axis];
	for (int span = 1; span <= widest; span++) {

		for (int i = 0; i < g->count; i++) {
			Item *it = &g->items[i];
			int first = it->start[axis], last = first + it->span[axis] - 1, minTracks = 0, maxTracks = 0;
			double bases, limits;

			if (it->span[axis] != span || spansFlexible(a, it, axis))
				continue;
			bases = limits = gapsBetween(a, first, last);
			for (int t = first; t <= last; t++) {
				Track *k = &a->tracks[t];

				if (k->collapsed)
					continue;
				bases += k->base;
				limits += k->limit >= 0 ? k->limit : k->base;
				minTracks += intrinsicMin(k);
				maxTracks += intrinsicMax(k);
			}
			/* the growth limits first, from the bases as they were: up to its maximum (its minimum for a
			 * min-content maximum; at most fit-content's) */
			for (int t = first; t <= last; t++) {
				Track *k = &a->tracks[t];
				double want = k->size.max.kind == BreadthMinContent ? it->minimum : it->maximum, cap;

				if (k->collapsed || !intrinsicMax(k))
					continue;
				/* fit-content(L): its content's maximum, no more than L, no less than its minimum */
				if (span == 1 && k->size.max.kind == BreadthFitContent && lengthOf(&k->size.max, available, &cap))
					want = fmin(want, fmax(cap, it->minimum));
				if (want > limits) {
					double grown = (k->limit >= 0 ? k->limit : k->base) + (want - limits) / maxTracks;

					k->limit = k->limit >= 0 ? fmax(k->limit, grown) : grown;
				}
			}
			/* the bases: up to the item's minimum (its maximum for a max-content minimum, alone in it) */
			for (int t = first; t <= last; t++) {
				Track *k = &a->tracks[t];
				double want = span == 1 && k->size.min.kind == BreadthMaxContent ? it->maximum : it->minimum;

				if (!k->collapsed && intrinsicMin(k) && want > bases)
					k->base += (want - bases) / minTracks;
			}
		}
	}
	for (int t = 0; t < a->count; t++) {
		Track *k = &a->tracks[t];

		if (!flexible(k) && (k->limit < 0 || k->limit < k->base))
			k->limit = k->base;
	}
	/* 11.6: the free space taken, each track up to its growth limit (all of them when it is not known) */
	used = gapsBetween(a, 0, a->count - 1);
	for (int t = 0; t < a->count; t++)
		used += a->tracks[t].base;
	if (available < 0 && !minimum) {
		for (int t = 0; t < a->count; t++)
			if (!flexible(&a->tracks[t]))
				a->tracks[t].base = a->tracks[t].limit;
	} else if (available >= 0) {
		double free = available - used;

		while (free > 0) {
			int growing = 0;
			double share;

			for (int t = 0; t < a->count; t++)
				growing += !flexible(&a->tracks[t]) && a->tracks[t].base < a->tracks[t].limit;
			if (growing == 0)
				break;
			share = free / growing;
			for (int t = 0; t < a->count; t++) {
				Track *k = &a->tracks[t];
				double add;

				if (flexible(k) || k->base >= k->limit)
					continue;
				add = fmin(share, k->limit - k->base);
				k->base += add;
				free -= add;
			}
		}
	}
	/* 11.7: the flexible tracks */
	{
		double flexSum = 0, rest = available;

		for (int t = 0; t < a->count; t++)
			if (flexible(&a->tracks[t]) && !a->tracks[t].collapsed)
				flexSum += a->tracks[t].size.max.flex;
		if (flexSum > 0 && available >= 0) {
			/* the fr that fills what is left; a track whose base is above its share taken as inflexible */
			int again = 1;
			unsigned char *fixedOut = SX_Alloc((size_t)a->count);

			memset(fixedOut, 0, (size_t)a->count);
			while (again) {
				double sum = 0;

				again = 0;
				rest = available - gapsBetween(a, 0, a->count - 1);
				for (int t = 0; t < a->count; t++) {
					const Track *k = &a->tracks[t];

					if (!flexible(k) || fixedOut[t])
						rest -= k->base;
					else
						sum += k->size.max.flex;
				}
				fr = rest / (sum > 1 ? sum : 1);
				for (int t = 0; t < a->count; t++) {
					const Track *k = &a->tracks[t];

					if (flexible(k) && !fixedOut[t] && k->size.max.flex * fr < k->base) {
						fixedOut[t] = 1;
						again = 1;
					}
				}
			}
			SX_Free(fixedOut);
		} else if (flexSum > 0) {
			/* not known: the fr at which each flexible track and each item across them fits (11.7.1) */
			for (int t = 0; t < a->count; t++) {
				const Track *k = &a->tracks[t];

				if (flexible(k) && k->size.max.flex > 0)
					fr = fmax(fr, k->base / (k->size.max.flex > 1 ? k->size.max.flex : 1));
			}
			for (int i = 0; i < g->count; i++) {
				const Item *it = &g->items[i];
				int first = it->start[axis], last = first + it->span[axis] - 1;
				double fixedPart = gapsBetween(a, first, last), sum = 0;

				if (!spansFlexible(a, it, axis))
					continue;
				for (int t = first; t <= last; t++) {
					if (flexible(&a->tracks[t]))
						sum += a->tracks[t].size.max.flex;
					else
						fixedPart += a->tracks[t].base;
				}
				fr = fmax(fr, ((minimum ? it->minimum : it->maximum) - fixedPart) / (sum > 1 ? sum : 1));
			}
		}
		for (int t = 0; t < a->count; t++) {
			Track *k = &a->tracks[t];

			if (flexible(k) && !k->collapsed && k->size.max.flex * fr > k->base)
				k->base = k->size.max.flex * fr;
		}
	}
	/* 11.8: auto tracks stretched into what is still free */
	if (stretch && available >= 0) {
		double free = available - gapsBetween(a, 0, a->count - 1);
		int autos = 0;

		for (int t = 0; t < a->count; t++) {
			free -= a->tracks[t].base;
			autos += a->tracks[t].size.max.kind == BreadthAuto && !a->tracks[t].collapsed;
		}
		if (free > 0 && autos > 0)
			for (int t = 0; t < a->count; t++)
				if (a->tracks[t].size.max.kind == BreadthAuto && !a->tracks[t].collapsed)
					a->tracks[t].base += free / autos;
	}
}

/* the tracks' positions, aligned in the content box by justify-content or align-content (10.5): their extent */
static double placeTracks(Axis *a, W_CSSAlign align, double size)
{
	double total = gapsBetween(a, 0, a->count - 1), before = 0, between = 0, at;
	int shown = 0;

	for (int t = 0; t < a->count; t++) {
		total += a->tracks[t].base;
		shown += !a->tracks[t].collapsed;
	}
	if (size >= 0)
		W_CSSDistribute(align == W_CSSAlignStretch || align == W_CSSAlignBaseline ? W_CSSAlignStart : align,
				size - total, shown, &before, &between);
	at = before;
	for (int t = 0; t < a->count; t++) {
		a->tracks[t].position = at;
		if (!a->tracks[t].collapsed)
			at += a->tracks[t].base + a->gap + between;
	}
	return total + (shown > 1 ? between * (shown - 1) : 0) + before;
}

/* an item's area along an axis: where it starts, how long it is */
static void areaOf(const Grid *g, const Item *it, int axis, double *start, double *size)
{
	const Axis *a = &g->axis[axis];
	const Track *first = &a->tracks[it->start[axis]], *last = &a->tracks[it->start[axis] + it->span[axis] - 1];

	*start = first->position;
	*size = last->position + last->base - first->position;
	if (*size < 0)
		*size = 0;
}

/* ------------------------------------------------------------------ */
/* The items                                                          */
/* ------------------------------------------------------------------ */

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

static double horizontalEdges(const W_CSSBox *b)
{
	return b->border[W_CSSLeft] + b->border[W_CSSRight] + b->padding[W_CSSLeft] + b->padding[W_CSSRight];
}

static double verticalEdges(const W_CSSBox *b)
{
	return b->border[W_CSSTop] + b->border[W_CSSBottom] + b->padding[W_CSSTop] + b->padding[W_CSSBottom];
}

/*
 * An item's width in an area that wide (6.2, 11.3): its own; else
 * stretched (justify-self: stretch, no auto margin); else fit to its
 * content: its max-content width, no wider than the area allows unless
 * its min-content needs it. A replaced item's own width (its natural
 * one, by its ratio) when auto. Its edges are those of the area.
 */
static double itemWidth(W_CSSLayout *l, Item *it, double area)
{
	W_CSSBox *b = it->box;
	double width, min, max, minimum = 0, maximum = 0, edges0 = 0, margins;
	int isAuto = 1, hasMax = 0;

	width = W_CSSBoxSize(b, W_CSSP_Width, area, 1, &isAuto, NULL);
	if (isAuto) {
		/* its content's widths: margin boxes with the edges of no basis, those taken out */
		W_CSSIntrinsicWidths(l, b, &minimum, &maximum);
		edges0 = b->margin[W_CSSLeft] + b->margin[W_CSSRight] + horizontalEdges(b);
	}
	W_CSSBoxEdges(b, area);
	for (int side = 0; side < 4; side++)
		if (autoMargin(b, side))
			b->margin[side] = 0;
	margins = b->margin[W_CSSLeft] + b->margin[W_CSSRight];
	if (isAuto && b->replaced)
		width = maximum - edges0;
	else if (isAuto && it->justify == W_CSSAlignStretch && !autoMargin(b, W_CSSLeft) && !autoMargin(b, W_CSSRight))
		width = area - margins - horizontalEdges(b);
	else if (isAuto)
		width = fmin(fmax(minimum - edges0, area - margins - horizontalEdges(b)), maximum - edges0);
	min = W_CSSBoxSize(b, W_CSSP_MinWidth, area, 1, NULL, NULL);
	max = W_CSSBoxSize(b, W_CSSP_MaxWidth, area, 1, NULL, &hasMax);
	if (hasMax && width > max)
		width = max;
	return fmax(0, fmax(width, min));
}

/* the in-flow children in order-modified document order (8.4, 6.3) */
static void collectItems(Grid *g)
{
	int n = 0;

	for (W_CSSBox *c = g->box->first; c; c = c->next)
		n++;
	g->items = SX_Alloc(sizeof(Item) * (size_t)(n > 0 ? n : 1));
	g->count = 0;
	for (W_CSSBox *c = g->box->first; c; c = c->next) {
		Item it;
		int at = g->count;
		const W_CSSValue *v = c->node ? onlyValue(W_CSSLayoutValue(c->style, W_CSSP_Order)) : NULL;

		memset(&it, 0, sizeof(it));
		it.box = c;
		it.order = v && v->type == W_CSSNumber ? (int)v->number : 0;
		while (at > 0 && g->items[at - 1].order > it.order) {
			g->items[at] = g->items[at - 1];
			at--;
		}
		g->items[at] = it;
		g->count++;
	}
}

/* the grid of a container: its tracks, areas and items placed */
static void buildGrid(Grid *g, W_CSSLayout *l, W_CSSBox *box, double width, double height)
{
	const W_CSSStyle *s = box->style;
	const W_CSSValueList *flow = W_CSSLayoutValue(s, W_CSSP_GridAutoFlow);
	int column = 0, dense = 0;

	memset(g, 0, sizeof(*g));
	g->l = l;
	g->box = box;
	g->axis[COLUMNS].available = width;
	g->axis[ROWS].available = height;
	{
		/* gap: column-gap between columns, row-gap between rows; normal none; a percentage of an unknown size none */
		int isAuto = 0;
		const W_CSSValue *rg = onlyValue(W_CSSLayoutValue(s, W_CSSP_RowGap));

		g->axis[COLUMNS].gap = fmax(0, W_CSSLayoutLength(s, W_CSSP_ColumnGap, width, &isAuto));
		if (isAuto)
			g->axis[COLUMNS].gap = 0;
		g->axis[ROWS].gap = fmax(0, W_CSSLayoutLength(s, W_CSSP_RowGap, height >= 0 ? height : 0, &isAuto));
		if (isAuto || (height < 0 && rg && rg->type != W_CSSDimension && rg->type != W_CSSNumber))
			g->axis[ROWS].gap = 0;
	}
	readTemplate(&g->axis[COLUMNS], W_CSSLayoutValue(s, W_CSSP_GridTemplateColumns));
	readTemplate(&g->axis[ROWS], W_CSSLayoutValue(s, W_CSSP_GridTemplateRows));
	readImplicit(&g->axis[COLUMNS], W_CSSLayoutValue(s, W_CSSP_GridAutoColumns));
	readImplicit(&g->axis[ROWS], W_CSSLayoutValue(s, W_CSSP_GridAutoRows));
	readAreas(g, W_CSSLayoutValue(s, W_CSSP_GridTemplateAreas));
	/* the areas make tracks too, auto ones past the templates' */
	for (int axis = 0; axis < 2; axis++) {
		Axis *a = &g->axis[axis];

		while (a->count < g->areaTracks[axis]) {
			TrackSize t;

			memset(&t, 0, sizeof(t));
			t.min.kind = t.max.kind = BreadthAuto;
			addTrack(a, &t, 0);
		}
		a->explicitCount = a->count;
	}
	for (int i = 0; i < flow->count; i++) {
		column |= isIdent(&flow->items[i], "column");
		dense |= isIdent(&flow->items[i], "dense");
	}
	collectItems(g);
	for (int i = 0; i < g->count; i++) {
		Item *it = &g->items[i];
		const W_CSSStyle *is = it->box->style;

		if (it->box->node == NULL) {
			it->start[COLUMNS] = it->start[ROWS] = -1;
			it->span[COLUMNS] = it->span[ROWS] = 1;
			continue;
		}
		resolveAxis(it, COLUMNS, placementOf(g, is, W_CSSP_GridColumnStart, COLUMNS, 1),
			    placementOf(g, is, W_CSSP_GridColumnEnd, COLUMNS, 0));
		resolveAxis(it, ROWS, placementOf(g, is, W_CSSP_GridRowStart, ROWS, 1),
			    placementOf(g, is, W_CSSP_GridRowEnd, ROWS, 0));
		for (int axis = 0; axis < 2; axis++) {
			if (it->start[axis] >= MAX_TRACKS)
				it->start[axis] = MAX_TRACKS - 1;
			if (it->start[axis] + it->span[axis] > MAX_TRACKS)
				it->span[axis] = MAX_TRACKS - (it->start[axis] > 0 ? it->start[axis] : 0);
		}
	}
	placeItems(g, column ? ROWS : COLUMNS, dense);
}

static void freeGrid(Grid *g)
{
	for (int axis = 0; axis < 2; axis++) {
		for (int i = 0; i < g->axis[axis].nameCount; i++)
			SX_Free(g->axis[axis].names[i].name);
		SX_Free(g->axis[axis].names);
		SX_Free(g->axis[axis].tracks);
		SX_Free(g->axis[axis].implicit);
	}
	for (int i = 0; i < g->areaCount; i++)
		SX_Free(g->areas[i].name);
	SX_Free(g->areas);
	SX_Free(g->items);
}

/* the items' contributions to the columns: their margin boxes' min-content and max-content widths */
static void columnContributions(Grid *g)
{
	for (int i = 0; i < g->count; i++) {
		Item *it = &g->items[i];

		W_CSSIntrinsicWidths(g->l, it->box, &it->minimum, &it->maximum);
	}
}

double W_CSSLayoutGrid(W_CSSLayout *l, W_CSSBox *box, double ownHeight)
{
	Grid g;
	double height, minHeight, maxHeight;
	int autoMin = 0, hasMax = 0, stretchColumns, stretchRows;
	W_CSSAlign justifyItems, alignItems;

	buildGrid(&g, l, box, box->width, ownHeight);
	justifyItems = W_CSSAlignmentOf(W_CSSLayoutValue(box->style, W_CSSP_JustifyItems), 0, 0, 1);
	alignItems = W_CSSAlignmentOf(W_CSSLayoutValue(box->style, W_CSSP_AlignItems), 0, 0, 1);
	for (int i = 0; i < g.count; i++) {
		Item *it = &g.items[i];
		W_CSSBox *b = it->box;
		int normalStretch = b->replaced == NULL;

		b->formattingRoot = 1;
		it->justify = b->node && !isIdent(onlyValue(W_CSSLayoutValue(b->style, W_CSSP_JustifySelf)), "auto")
			      ? W_CSSAlignmentOf(W_CSSLayoutValue(b->style, W_CSSP_JustifySelf), 0, 0, normalStretch)
			      : (justifyItems == W_CSSAlignStretch && !normalStretch ? W_CSSAlignStart : justifyItems);
		it->align = b->node && !isIdent(onlyValue(W_CSSLayoutValue(b->style, W_CSSP_AlignSelf)), "auto")
			    ? W_CSSAlignmentOf(W_CSSLayoutValue(b->style, W_CSSP_AlignSelf), 0, 0, normalStretch)
			    : (alignItems == W_CSSAlignStretch && !normalStretch ? W_CSSAlignStart : alignItems);
	}

	/* the columns, then the rows at the widths the columns give */
	columnContributions(&g);
	/* auto tracks stretched by justify-content and align-content normal or stretch (11.8) */
	stretchColumns = W_CSSAlignmentOf(W_CSSLayoutValue(box->style, W_CSSP_JustifyContent), 0, 0, 1)
			 == W_CSSAlignStretch;
	stretchRows = W_CSSAlignmentOf(W_CSSLayoutValue(box->style, W_CSSP_AlignContent), 0, 0, 1) == W_CSSAlignStretch;
	sizeTracks(&g, COLUMNS, 0, stretchColumns);
	placeTracks(&g.axis[COLUMNS], W_CSSAlignmentOf(W_CSSLayoutValue(box->style, W_CSSP_JustifyContent), 0, 0, 0),
		    box->width);
	for (int i = 0; i < g.count; i++) {
		Item *it = &g.items[i];
		W_CSSBox *b = it->box;
		double start, area, outer;

		areaOf(&g, it, COLUMNS, &start, &area);
		b->width = itemWidth(l, it, area);
		W_CSSLayoutSizedBox(l, b, b->width, -1, ownHeight);
		outer = b->height + verticalEdges(b) + b->margin[W_CSSTop] + b->margin[W_CSSBottom];
		it->minimum = it->maximum = outer;
	}
	/* the rows' size: its own height, else bounded by min-height and max-height when the content sets it */
	minHeight = W_CSSBoxSize(box, W_CSSP_MinHeight, 0, 0, &autoMin, NULL);
	if (autoMin || W_CSSSizeDependsOnBasis(box, W_CSSP_MinHeight))
		minHeight = 0;
	maxHeight = W_CSSBoxSize(box, W_CSSP_MaxHeight, 0, 0, NULL, &hasMax);
	if (!hasMax || W_CSSSizeDependsOnBasis(box, W_CSSP_MaxHeight))
		maxHeight = HUGE_VAL;
	sizeTracks(&g, ROWS, 0, stretchRows);
	height = placeTracks(&g.axis[ROWS], W_CSSAlignStart, -1);
	if (ownHeight < 0 && (height < minHeight || height > maxHeight)) {
		/* the height its content gives, bounded: the rows sized again in it */
		ownHeight = fmin(fmax(height, minHeight), maxHeight);
		g.axis[ROWS].available = ownHeight;
		sizeTracks(&g, ROWS, 0, stretchRows);
	}
	height = placeTracks(&g.axis[ROWS], W_CSSAlignmentOf(W_CSSLayoutValue(box->style, W_CSSP_AlignContent), 0, 0, 0),
			     ownHeight);

	/* each item in its area: stretched or aligned, or its auto margins taking the room (10.3, 10.4) */
	for (int i = 0; i < g.count; i++) {
		Item *it = &g.items[i];
		W_CSSBox *b = it->box;
		double x, y, width, rowArea, free, outer;
		int autoHeight = 1;

		areaOf(&g, it, COLUMNS, &x, &width);
		areaOf(&g, it, ROWS, &y, &rowArea);
		W_CSSBoxSize(b, W_CSSP_Height, 0, 0, &autoHeight, NULL);
		if (b->node == NULL)
			autoHeight = 1;
		if (autoHeight && it->align == W_CSSAlignStretch && !b->replaced && !autoMargin(b, W_CSSTop)
		    && !autoMargin(b, W_CSSBottom)) {
			int hasMaxHeight = 0;
			double minH = W_CSSBoxSize(b, W_CSSP_MinHeight, 0, 0, NULL, NULL);
			double maxH = W_CSSBoxSize(b, W_CSSP_MaxHeight, 0, 0, NULL, &hasMaxHeight);
			double stretched = rowArea - b->margin[W_CSSTop] - b->margin[W_CSSBottom] - verticalEdges(b);

			stretched = fmax(0, fmax(minH, hasMaxHeight ? fmin(stretched, maxH) : stretched));
			if (stretched != b->height) {
				/* a flex or grid container lays its items out again in its new height; other content stays */
				if (b->flex || b->grid)
					W_CSSLayoutSizedBox(l, b, b->width, stretched, rowArea);
				b->height = stretched;
			}
		}
		/* across the columns */
		outer = b->width + horizontalEdges(b) + b->margin[W_CSSLeft] + b->margin[W_CSSRight];
		free = width - outer;
		if (autoMargin(b, W_CSSLeft) || autoMargin(b, W_CSSRight)) {
			if (free > 0 && autoMargin(b, W_CSSLeft) && autoMargin(b, W_CSSRight))
				x += free / 2;
			else if (free > 0 && autoMargin(b, W_CSSLeft))
				x += free;
		} else if (it->justify == W_CSSAlignEnd) {
			x += free;
		} else if (it->justify == W_CSSAlignCenter) {
			x += free / 2;
		}
		/* across the rows */
		outer = b->height + verticalEdges(b) + b->margin[W_CSSTop] + b->margin[W_CSSBottom];
		free = rowArea - outer;
		if (autoMargin(b, W_CSSTop) || autoMargin(b, W_CSSBottom)) {
			if (free > 0 && autoMargin(b, W_CSSTop) && autoMargin(b, W_CSSBottom))
				y += free / 2;
			else if (free > 0 && autoMargin(b, W_CSSTop))
				y += free;
		} else if (it->align == W_CSSAlignEnd) {
			y += free;
		} else if (it->align == W_CSSAlignCenter) {
			y += free / 2;
		}
		b->x = x + b->margin[W_CSSLeft];
		b->y = y + b->margin[W_CSSTop];
	}
	freeGrid(&g);
	return height;
}

void W_CSSGridIntrinsicWidths(W_CSSLayout *l, W_CSSBox *box, double *min, double *max)
{
	Grid g;

	/* the columns sized as for a min-content size, then as for a max-content one: the sums */
	buildGrid(&g, l, box, -1, -1);
	columnContributions(&g);
	sizeTracks(&g, COLUMNS, 1, 0);
	*min = placeTracks(&g.axis[COLUMNS], W_CSSAlignStart, -1);
	sizeTracks(&g, COLUMNS, 0, 0);
	*max = placeTracks(&g.axis[COLUMNS], W_CSSAlignStart, -1);
	freeGrid(&g);
}
