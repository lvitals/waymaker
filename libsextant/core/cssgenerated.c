/*
 * cssgenerated.c -- counters and generated content (CSS Lists 3, 4;
 * Content 3)
 *
 * Before the boxes are built, the elements and pseudo-elements that will
 * make boxes are walked in tree order (csslayout.c): their styles are
 * computed and kept here, by element and pseudo-element, for the boxes to
 * use; their counter-reset, counter-increment and counter-set are applied
 * (4.1 to 4.3), with a list item's own increment of list-item (4.6); and
 * the text of their content (strings, counter(), counters()) or of a
 * marker is recorded.
 *
 * The counters in scope are a stack: a counter an element makes is in
 * scope for it, its descendants and its following siblings and theirs
 * (4.3), so it goes when its parent's children end, and one of its name
 * a following sibling makes replaces it (4.4.2). Each takes its value
 * from the element before it in tree order (4.4.1): a counter is shared
 * by all the elements in its scope. A reversed counter made with no
 * value starts at what the increments in its scope add up to (4.4.2),
 * which is known only once its scope ends: until then it holds what was
 * added to its start, and the texts that use it are written at the end,
 * every start known. The walk is one pass: no part of the document is
 * walked again for a counter.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"
#include "csscounterP.h"

#include "webbaseP.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

/* a counter made while the boxes are built (they are never taken away: texts refer to them) */
struct W_CSSCounter {
	const char *name;		/* in a style of the layout */
	long value;			/* when known; else what was added to its start */
	int depth;			/* how deep the element that made it is */
	int reversed;
	int known;
	/* a reversed counter's start being counted (4.4.2): the increments negated, the last of them that was not zero,
	 * the element whose increment was the last added */
	int counting;
	long start, lastNonZero;
	unsigned long lastElement;
	long lastAdded;
	int unknownStart;		/* made reversed with no value: its start is worked out */
	int outer;			/* the counter of its name in scope that it hides, -1 none */
	int inScope;
};

/* a counter name and the innermost counter of it in scope, -1 none */
struct W_CSSCounterName {
	const char *name;
	int innermost;
};

/* a part of a generated text: a string, or a counter's value in a style */
typedef struct {
	const char *text;		/* a string; NULL: a counter's */
	int counter;
	long value;
	int known;			/* value is the counter's value; else what was added to its start */
	const W_CSSValue *style;	/* NULL: decimal */
	int marker;			/* with the style's prefix and suffix */
} Piece;

/* what is kept of an element or pseudo-element */
struct W_CSSGenerated {
	const W_DomNode *node;
	W_CSSPseudoElement pseudo;
	W_CSSStyle *style;
	Piece *pieces;
	int pieceCount;
	int hasText;
	char *text;			/* made by W_CSSResolveGenerated */
};

/* ---- the elements' entries, by element and pseudo-element ---- */

static size_t slotOf(const W_DomNode *node, W_CSSPseudoElement pseudo, size_t mask)
{
	/* Fibonacci hashing: the high bits of the product, which every bit of the address reaches */
	uint64_t h = ((uint64_t)(uintptr_t)node + (uint64_t)pseudo) * UINT64_C(0x9E3779B97F4A7C15);

	return (size_t)(h >> 32) & mask;
}

static W_CSSGenerated *entry(W_CSSLayout *l, const W_DomNode *node, W_CSSPseudoElement pseudo, int create)
{
	size_t mask = l->generatedSlotCount - 1, i;

	if (l->generatedSlotCount > 0)
		for (i = slotOf(node, pseudo, mask); l->generatedSlots[i] >= 0; i = (i + 1) & mask) {
			W_CSSGenerated *g = &l->generated[l->generatedSlots[i]];

			if (g->node == node && g->pseudo == pseudo)
				return g;
		}
	if (!create)
		return NULL;
	/* the table at most half full */
	if ((size_t)(l->generatedCount + 1) * 2 > l->generatedSlotCount) {
		size_t count = l->generatedSlotCount ? l->generatedSlotCount * 2 : 256;

		SX_Free(l->generatedSlots);
		l->generatedSlots = SX_Alloc(sizeof(int) * count);
		for (size_t k = 0; k < count; k++)
			l->generatedSlots[k] = -1;
		l->generatedSlotCount = count;
		mask = count - 1;
		for (int k = 0; k < l->generatedCount; k++) {
			for (i = slotOf(l->generated[k].node, l->generated[k].pseudo, mask); l->generatedSlots[i] >= 0;
			     i = (i + 1) & mask)
				;
			l->generatedSlots[i] = k;
		}
	}
	if (l->generatedCount == l->generatedCapacity) {
		l->generatedCapacity = l->generatedCapacity ? l->generatedCapacity * 2 : 256;
		l->generated = SX_Realloc(l->generated, sizeof(W_CSSGenerated) * (size_t)l->generatedCapacity);
	}
	for (i = slotOf(node, pseudo, mask); l->generatedSlots[i] >= 0; i = (i + 1) & mask)
		;
	l->generatedSlots[i] = l->generatedCount;
	memset(&l->generated[l->generatedCount], 0, sizeof(W_CSSGenerated));
	l->generated[l->generatedCount].node = node;
	l->generated[l->generatedCount].pseudo = pseudo;
	return &l->generated[l->generatedCount++];
}

W_CSSStyle *W_CSSKeptStyle(const W_CSSLayout *l, const W_DomNode *node, W_CSSPseudoElement pseudo)
{
	W_CSSGenerated *g = entry((W_CSSLayout *)l, node, pseudo, 0);

	return g ? g->style : NULL;
}

void W_CSSKeepStyle(W_CSSLayout *l, const W_DomNode *node, W_CSSPseudoElement pseudo, W_CSSStyle *style)
{
	entry(l, node, pseudo, 1)->style = style;
}

W_CSSStyle *W_CSSTakeKeptStyle(W_CSSLayout *l, const W_DomNode *node, W_CSSPseudoElement pseudo,
			       const W_CSSStyle *parent)
{
	W_CSSGenerated *g = entry(l, node, pseudo, 0);
	W_CSSStyle *style;

	if (g == NULL || g->style == NULL || W_CSSStyleParent(g->style) != parent)
		return NULL;
	style = g->style;
	g->style = NULL;
	return style;
}

void W_CSSFreeKeptStyles(W_CSSLayout *l)
{
	for (int i = l->generatedCount - 1; i >= 0; i--) {
		W_FreeCSSStyle(l->generated[i].style);
		l->generated[i].style = NULL;
	}
}

/* ---- counters ---- */

static long sumValues(long a, long b)
{
	if (b > 0 && a > LONG_MAX - b)
		return LONG_MAX;
	if (b < 0 && a < LONG_MIN - b)
		return LONG_MIN;
	return a + b;
}

static long negated(long v)
{
	return v == LONG_MIN ? LONG_MAX : -v;
}

static long integerOf(const W_CSSValue *v)
{
	if (v->number >= (double)LONG_MAX)
		return LONG_MAX;
	if (v->number <= (double)LONG_MIN)
		return LONG_MIN;
	return (long)v->number;
}

/* the slot of a counter name in the table of names (open addressing, at most half full) */
static W_CSSCounterName *nameSlot(W_CSSLayout *l, const char *name, int create)
{
	uint64_t h = 1469598103934665603u;
	size_t mask, i;

	for (const unsigned char *p = (const unsigned char *)name; *p; p++)
		h = (h ^ *p) * 1099511628211u;
	if (create && (size_t)(l->counterNameCount + 1) * 2 > l->counterNameSlots) {
		size_t count = l->counterNameSlots ? l->counterNameSlots * 2 : 64;
		W_CSSCounterName *old = l->counterNames;
		size_t oldCount = l->counterNameSlots;

		l->counterNames = SX_Alloc(sizeof(W_CSSCounterName) * count);
		memset(l->counterNames, 0, sizeof(W_CSSCounterName) * count);
		l->counterNameSlots = count;
		for (size_t k = 0; k < oldCount; k++)
			if (old[k].name)
				*nameSlot(l, old[k].name, 0) = old[k];
		SX_Free(old);
	}
	if (l->counterNameSlots == 0)
		return NULL;
	mask = l->counterNameSlots - 1;
	for (i = (size_t)(h >> 32) & mask; l->counterNames[i].name; i = (i + 1) & mask)
		if (strcmp(l->counterNames[i].name, name) == 0)
			return &l->counterNames[i];
	if (!create)
		/* the empty slot of the name, for a table being grown */
		return &l->counterNames[i];
	l->counterNames[i].name = name;
	l->counterNames[i].innermost = -1;
	l->counterNameCount++;
	return &l->counterNames[i];
}

static int innermost(W_CSSLayout *l, const char *name)
{
	W_CSSCounterName *n = l->counterNameSlots ? nameSlot(l, name, 0) : NULL;

	return n && n->name ? n->innermost : -1;
}

/* a counter an element depth deep makes, the one of its name it or a previous sibling made replaced (4.4.2) */
static int instantiate(W_CSSLayout *l, const char *name, int depth, int reversed, int hasValue, long value)
{
	W_CSSCounterName *slot = nameSlot(l, name, 1);
	int c = slot->innermost;
	W_CSSCounter *counter;

	if (c >= 0 && l->counters[c].depth == depth) {
		/* it stays on the stack, out of scope, until its parent's children end */
		l->counters[c].inScope = 0;
		slot->innermost = l->counters[c].outer;
	}
	if (l->counterCount == l->counterCapacity) {
		l->counterCapacity = l->counterCapacity ? l->counterCapacity * 2 : 16;
		l->counters = SX_Realloc(l->counters, sizeof(W_CSSCounter) * (size_t)l->counterCapacity);
	}
	if (l->scopeCount == l->scopeCapacity) {
		l->scopeCapacity = l->scopeCapacity ? l->scopeCapacity * 2 : 16;
		l->scope = SX_Realloc(l->scope, sizeof(int) * (size_t)l->scopeCapacity);
	}
	counter = &l->counters[l->counterCount];
	memset(counter, 0, sizeof(*counter));
	counter->name = name;
	counter->depth = depth;
	counter->reversed = reversed;
	/* only a reversed counter starts at a value to be worked out (4.4.2) */
	counter->known = hasValue || !reversed;
	counter->counting = !counter->known;
	counter->value = hasValue ? value : 0;
	counter->unknownStart = !counter->known;
	counter->outer = slot->innermost;
	counter->inScope = 1;
	slot->innermost = l->counterCount;
	l->scope[l->scopeCount++] = l->counterCount;
	return l->counterCount++;
}

static int counterNamed(W_CSSLayout *l, const char *name, int depth)
{
	int c = innermost(l, name);

	/* named and not in scope: the element makes it (4.4.2) */
	return c >= 0 ? c : instantiate(l, name, depth, 0, 0, 0);
}

static void increment(W_CSSLayout *l, int c, long by)
{
	W_CSSCounter *counter = &l->counters[c];

	counter->value = sumValues(counter->value, by);
	if (counter->counting) {
		long n = negated(by);

		if (n != 0)
			counter->lastNonZero = n;
		counter->start = sumValues(counter->start, n);
		counter->lastElement = l->counterElement;
		counter->lastAdded = n;
	}
}

static void set(W_CSSLayout *l, int c, long value)
{
	W_CSSCounter *counter = &l->counters[c];

	if (counter->counting) {
		/* an element that sets it ends the count with that value, its own increment left out */
		if (counter->lastElement == l->counterElement)
			counter->start = sumValues(counter->start, negated(counter->lastAdded));
		counter->start = sumValues(counter->start, value);
		counter->counting = 0;
	}
	counter->value = value;
	counter->known = 1;
}

void W_CSSEndCounterScopes(W_CSSLayout *l, int depth)
{
	while (l->scopeCount > 0 && l->counters[l->scope[l->scopeCount - 1]].depth > depth) {
		W_CSSCounter *c = &l->counters[l->scope[--l->scopeCount]];

		/* the innermost of its name: the one it hid is again */
		if (c->inScope) {
			nameSlot(l, c->name, 0)->innermost = c->outer;
			c->inScope = 0;
		}
	}
}

typedef struct {
	const char *name;
	int reversed;
	int hasValue;
	long value;
} CounterItem;

/* the counters a counter-reset, counter-increment or counter-set names: a new array (SX_Free), *count of them */
static CounterItem *counterItems(const W_CSSStyle *style, W_CSSLayoutProperty property, int *count)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, property);
	CounterItem *items = NULL;
	int n = 0;

	for (int i = 0; i < v->count; i++) {
		const W_CSSValue *x = &v->items[i];
		const char *name = NULL;

		if (x->type == W_CSSNumber && n > 0 && !items[n - 1].hasValue) {
			items[n - 1].hasValue = 1;
			items[n - 1].value = integerOf(x);
			continue;
		}
		if (x->type == W_CSSIdent && strcasecmp(x->text, "none") != 0)
			name = x->text;
		else if (x->type == W_CSSFunction && strcasecmp(x->text, "reversed") == 0)
			for (int k = 0; k < x->values.count; k++)
				if (x->values.items[k].type == W_CSSIdent)
					name = x->values.items[k].text;
		if (name == NULL)
			continue;
		items = SX_Realloc(items, sizeof(CounterItem) * (size_t)(n + 1));
		memset(&items[n], 0, sizeof(CounterItem));
		items[n].name = name;
		items[n].reversed = x->type == W_CSSFunction;
		n++;
	}
	*count = n;
	return items;
}

void W_CSSApplyCounters(W_CSSLayout *l, const W_CSSStyle *style, int depth, int listItem)
{
	int count, listItemNamed = 0;
	CounterItem *items;

	l->counterElement++;
	items = counterItems(style, W_CSSP_CounterReset, &count);
	for (int i = 0; i < count; i++)
		instantiate(l, items[i].name, depth, items[i].reversed, items[i].hasValue, items[i].value);
	SX_Free(items);
	items = counterItems(style, W_CSSP_CounterIncrement, &count);
	for (int i = 0; i < count; i++) {
		increment(l, counterNamed(l, items[i].name, depth), items[i].hasValue ? items[i].value : 1);
		if (strcmp(items[i].name, "list-item") == 0)
			listItemNamed = 1;
	}
	SX_Free(items);
	/* a list item's own: up, or down when the counter is reversed */
	if (listItem && !listItemNamed) {
		int c = counterNamed(l, "list-item", depth);

		increment(l, c, l->counters[c].reversed ? -1 : 1);
	}
	items = counterItems(style, W_CSSP_CounterSet, &count);
	for (int i = 0; i < count; i++)
		set(l, counterNamed(l, items[i].name, depth), items[i].hasValue ? items[i].value : 0);
	SX_Free(items);
}

/* ---- generated texts ---- */

static void addPiece(W_CSSGenerated *g, const Piece *piece)
{
	g->pieces = SX_Realloc(g->pieces, sizeof(Piece) * (size_t)(g->pieceCount + 1));
	g->pieces[g->pieceCount++] = *piece;
}

static void addCounterPiece(W_CSSLayout *l, W_CSSGenerated *g, int c, const W_CSSValue *style, int marker)
{
	Piece p;

	memset(&p, 0, sizeof(p));
	p.counter = c;
	p.value = l->counters[c].value;
	p.known = l->counters[c].known;
	p.style = style;
	p.marker = marker;
	addPiece(g, &p);
}

static void addString(W_CSSGenerated *g, const char *text)
{
	Piece p;

	memset(&p, 0, sizeof(p));
	p.text = text;
	addPiece(g, &p);
}

/* counter() and counters() (Lists 3, 4.8), used by what is depth deep */
static void addCounter(W_CSSLayout *l, W_CSSGenerated *g, const W_CSSValue *f, int depth)
{
	const W_CSSValue *args[3] = { NULL, NULL, NULL };
	int n = 0, all = strcasecmp(f->text, "counters") == 0, c;
	const W_CSSValue *name, *separator, *style;

	for (int i = 0; i < f->values.count && n < 3; i++)
		if (f->values.items[i].type != W_CSSWhitespace && f->values.items[i].type != W_CSSComma)
			args[n++] = &f->values.items[i];
	name = args[0];
	separator = all ? args[1] : NULL;
	style = args[all ? 2 : 1];
	if (name == NULL || name->type != W_CSSIdent || (all && (separator == NULL || separator->type != W_CSSString)))
		return;
	c = counterNamed(l, name->text, depth);
	/* in the style none: nothing */
	if (style && style->type == W_CSSIdent && strcasecmp(style->text, "none") == 0)
		return;
	if (!all) {
		addCounterPiece(l, g, c, style, 0);
		return;
	}
	/* each counter of the name in scope, from the outermost: the innermost and those it hides */
	{
		int n = 0, *chain;

		for (int k = c; k >= 0; k = l->counters[k].outer)
			n++;
		chain = SX_Alloc(sizeof(int) * (size_t)n);
		for (int k = c, i = n - 1; k >= 0; k = l->counters[k].outer)
			chain[i--] = k;
		for (int i = 0; i < n; i++) {
			if (i > 0)
				addString(g, separator->text);
			addCounterPiece(l, g, chain[i], style, 0);
		}
		SX_Free(chain);
	}
}

int W_CSSHasContent(const W_CSSStyle *style)
{
	const W_CSSValueList *list = W_CSSLayoutValue(style, W_CSSP_Content);
	const W_CSSValue *v = NULL;
	int n = 0;

	for (int i = 0; i < list->count; i++)
		if (list->items[i].type != W_CSSWhitespace)
			v = &list->items[i], n++;
	return n > 1 || (n == 1 && !(v->type == W_CSSIdent && (strcasecmp(v->text, "normal") == 0
								|| strcasecmp(v->text, "none") == 0)));
}

/* the text a content value makes: its strings and counters, what follows a "/" its alternative text, not shown;
 * images and quotes are not drawn yet. 0 when it makes none */
static int addContent(W_CSSLayout *l, W_CSSGenerated *g, const W_CSSStyle *style, int depth)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_Content);
	int any = 0;

	if (!W_CSSHasContent(style))
		return 0;
	for (int i = 0; i < v->count; i++) {
		const W_CSSValue *one = &v->items[i];

		if (one->type == W_CSSDelim && one->delim == '/')
			break;
		if (one->type == W_CSSString) {
			addString(g, one->text);
			any = 1;
		} else if (one->type == W_CSSFunction
			   && (strcasecmp(one->text, "counter") == 0 || strcasecmp(one->text, "counters") == 0)) {
			addCounter(l, g, one, depth);
			any = 1;
		}
	}
	return any;
}

void W_CSSRecordContent(W_CSSLayout *l, const W_DomNode *node, W_CSSPseudoElement pseudo, const W_CSSStyle *style,
			int depth)
{
	W_CSSGenerated *g = entry(l, node, pseudo, 1);

	g->hasText = addContent(l, g, style, depth);
}

void W_CSSRecordMarker(W_CSSLayout *l, const W_DomNode *node, const W_CSSStyle *marker, int depth)
{
	W_CSSGenerated *g = entry(l, node, W_CSSPseudoMarker, 1);
	const W_CSSValueList *content = W_CSSLayoutValue(marker, W_CSSP_Content), *type;
	const W_CSSValue *first = NULL;
	int n = 0;

	for (int i = 0; i < content->count; i++)
		if (content->items[i].type != W_CSSWhitespace)
			first = first ? first : &content->items[i], n++;
	/* content other than normal: it (Lists 3, 3.1) */
	if (!(n == 1 && first->type == W_CSSIdent && strcasecmp(first->text, "normal") == 0)) {
		g->hasText = addContent(l, g, marker, depth);
		return;
	}
	/* else list-style-type: a string, or the list-item counter in a counter style (3.3); images are not drawn yet */
	type = W_CSSLayoutValue(marker, W_CSSP_ListStyleType);
	first = NULL;
	for (int i = 0; i < type->count && first == NULL; i++)
		if (type->items[i].type != W_CSSWhitespace)
			first = &type->items[i];
	if (first == NULL || (first->type == W_CSSIdent && strcasecmp(first->text, "none") == 0))
		return;
	if (first->type == W_CSSString)
		addString(g, first->text);
	else
		addCounterPiece(l, g, counterNamed(l, "list-item", depth), first, 1);
	g->hasText = 1;
}

void W_CSSResolveGenerated(W_CSSLayout *l)
{
	/* every scope has ended: the reversed counters' starts are known */
	for (int i = 0; i < l->counterCount; i++)
		if (l->counters[i].unknownStart)
			l->counters[i].start = sumValues(l->counters[i].start, l->counters[i].lastNonZero);
	for (int i = 0; i < l->generatedCount; i++) {
		W_CSSGenerated *g = &l->generated[i];
		size_t length = 0;

		if (!g->hasText)
			continue;
		g->text = SX_Alloc(1);
		g->text[0] = 0;
		for (int k = 0; k < g->pieceCount; k++) {
			const Piece *p = &g->pieces[k];
			char *s = NULL;
			const char *add = p->text;
			size_t n;

			if (add == NULL) {
				const W_CSSCounter *c = &l->counters[p->counter];

				add = s = W_CSSCounterRepresentation(l->cascade, p->style,
								    p->known ? p->value : sumValues(c->start, p->value),
								    p->marker);
			}
			n = strlen(add);
			g->text = SX_Realloc(g->text, length + n + 1);
			memcpy(g->text + length, add, n + 1);
			length += n;
			SX_Free(s);
		}
		SX_Free(g->pieces);
		g->pieces = NULL;
		g->pieceCount = 0;
	}
}

const char *W_CSSGeneratedText(const W_CSSLayout *l, const W_DomNode *node, W_CSSPseudoElement pseudo)
{
	W_CSSGenerated *g = entry((W_CSSLayout *)l, node, pseudo, 0);

	return g && g->hasText ? g->text : NULL;
}

void W_CSSFreeGenerated(W_CSSLayout *l)
{
	for (int i = 0; i < l->generatedCount; i++) {
		SX_Free(l->generated[i].pieces);
		SX_Free(l->generated[i].text);
	}
	SX_Free(l->generated);
	SX_Free(l->generatedSlots);
	SX_Free(l->counters);
	SX_Free(l->scope);
	SX_Free(l->counterNames);
	l->counterNames = NULL;
	l->counterNameSlots = 0;
	l->counterNameCount = 0;
	l->generated = NULL;
	l->generatedSlots = NULL;
	l->counters = NULL;
	l->scope = NULL;
	l->generatedCount = l->generatedCapacity = 0;
	l->generatedSlotCount = 0;
	l->counterCount = l->counterCapacity = l->scopeCount = l->scopeCapacity = 0;
}
