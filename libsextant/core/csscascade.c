/*
 * csscascade.c -- the cascade
 *
 * Adding a style sheet reads it once into rules: each a selector list
 * (NULL for the style attribute), its origin, its layer, and its
 * declarations as longhands, each with its place in the order of
 * appearance. Computing a style matches every rule, sorts the
 * declarations that apply by the cascade's order, and takes for each
 * property the last one that is not rolled back. The relative URLs of a
 * sheet's declarations are made absolute as it is read, against its URL
 * (the document's for <style>, the style attribute and the hints): the
 * computed value of a url is absolute (Values 4, 4.5.1).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csscascadeP.h"
#include "csscomputeP.h"
#include "csscounterP.h"
#include "cssfontP.h"
#include "htmlstyleP.h"
#include "urlP.h"

#include "webbaseP.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_IMPORT_DEPTH 16		/* @import within @import: a loop goes no deeper */
#define MAX_RULE_DEPTH 64		/* rules within rules */
#define MAX_SUBSTITUTION_DEPTH 64	/* var() within the values var() gives */
#define MAX_SUBSTITUTED_VALUES 100000	/* what substitution may make of one value (Custom Properties 1, 3.3) */
#define HINT_LAYER 3			/* the presentational hints: author level, before every author layer (Cascade 5, 6.1) */

static int lowerASCII(int c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int sameName(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (lowerASCII((unsigned char)*a) != lowerASCII((unsigned char)*b))
			return 0;
	return *a == *b;
}

/* ------------------------------------------------------------------ */
/* Values                                                             */
/* ------------------------------------------------------------------ */

static void push(W_CSSValueList *list, const W_CSSValue *v)
{
	if (list->count == list->capacity) {
		list->capacity = list->capacity ? list->capacity * 2 : 8;
		list->items = SX_Realloc(list->items, sizeof(W_CSSValue) * (size_t)list->capacity);
	}
	W_CopyCSSValue(&list->items[list->count++], v);
}

static void copyList(W_CSSValueList *to, const W_CSSValueList *from)
{
	memset(to, 0, sizeof(*to));
	for (int i = 0; i < from->count; i++)
		push(to, &from->items[i]);
}

static void parseText(const char *text, W_CSSValueList *list)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));

	memset(list, 0, sizeof(*list));
	W_ParseCSSComponentValues(source, list);
	W_FreeCSSSource(source);
}

/* the only value that is not whitespace, NULL when there is not just one */
static const W_CSSValue *onlyValue(const W_CSSValueList *list)
{
	const W_CSSValue *only = NULL;

	for (int i = 0; i < list->count; i++) {
		if (list->items[i].type == W_CSSWhitespace)
			continue;
		if (only)
			return NULL;
		only = &list->items[i];
	}
	return only;
}

/* nothing but whitespace */
static int blank(const W_CSSValueList *list)
{
	for (int i = 0; i < list->count; i++)
		if (list->items[i].type != W_CSSWhitespace)
			return 0;
	return 1;
}

typedef enum {
	KeywordNone,
	KeywordInitial,
	KeywordInherit,
	KeywordUnset,
	KeywordRevert,
	KeywordRevertLayer
} Keyword;

/* the CSS-wide keyword the value is (Cascade 5, 7.3) */
static Keyword wideKeyword(const W_CSSValueList *list)
{
	static const char *const names[] = { NULL, "initial", "inherit", "unset", "revert", "revert-layer" };
	const W_CSSValue *v = onlyValue(list);

	if (v == NULL || v->type != W_CSSIdent)
		return KeywordNone;
	for (size_t i = 1; i < COUNT(names); i++)
		if (sameName(v->text, names[i]))
			return (Keyword)i;
	return KeywordNone;
}

/* the arbitrary substitution functions (Values 5, 6) in the values, at any depth */
static int isSubstitution(const W_CSSValue *v)
{
	return v->type == W_CSSFunction
	       && (sameName(v->text, "var") || sameName(v->text, "env") || sameName(v->text, "attr")
		   || sameName(v->text, "if") || sameName(v->text, "inherit"));
}

static int holdsSubstitution(const W_CSSValueList *list, int depth)
{
	if (depth > W_CSS_MAX_NESTING)
		return 0;
	for (int i = 0; i < list->count; i++) {
		const W_CSSValue *v = &list->items[i];

		if (isSubstitution(v))
			return 1;
		if ((v->type == W_CSSFunction || v->type == W_CSSBlock) && holdsSubstitution(&v->values, depth + 1))
			return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* The cascade's data                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
	int property;		/* a longhand; -1: a custom property */
	char *custom;		/* a custom property's name */
	W_CSSValueList value;	/* a pending shorthand's: the shorthand's whole value */
	int shorthand;		/* the shorthand a pending value is of (Values 5, 6.1.1); -1: none */
	int pending;		/* holds var() or the like: substituted when the style is computed */
	int important;
	int order;		/* of appearance */
} Declaration;

/* an @scope: its roots are the elements start matches (none: the parent of the sheet's owner), its limits the
 * elements under a root that end matches (Cascade 6, 2.5) */
typedef struct Scope {
	W_CSSSelectorList *start;
	W_CSSSelectorList *end;		/* NULL: none */
	const W_DomNode *owner;
	const struct Scope *outer;
} Scope;

/* an @container (Containment 3, 6.1) */
typedef struct Container {
	char *name;			/* NULL: the nearest container */
	W_CSSValueList condition;
	const struct Container *outer;
} Container;


typedef struct {
	char *name;			/* a named page's; NULL: any */
	unsigned pseudos;		/* W_CSSPage... */
	unsigned specificity;
} PageSelector;

typedef struct {
	PageSelector *items;		/* none: every page */
	int count;
} PageSelectors;

static void freePageSelectors(PageSelectors *p)
{
	if (p == NULL)
		return;
	for (int i = 0; i < p->count; i++)
		SX_Free(p->items[i].name);
	SX_Free(p->items);
	SX_Free(p);
}

/* an at-rule block and its place in the cascade */
typedef struct {
	W_CSSAtRuleBlock *block;
	W_CSSOrigin origin;
	int layer;
	int order;
} Block;

typedef struct {
	const W_CSSSelectorList *selectors;	/* NULL: the style attribute */
	W_CSSOrigin origin;
	int layer;
	int starting;			/* in @starting-style */
	const Scope *scope;		/* in @scope */
	const Container *container;	/* in @container: the innermost */
	const PageSelectors *page;	/* a rule of @page */
	const char *margin;		/* ... of one of its margin boxes ("top-left") */
	int hint;			/* a presentational hint: zero specificity */
	unsigned condition;		/* W_HTMLStyleBorderNonZero: applies only where that holds */
	Declaration *declarations;
	int count, capacity;
} Rule;

/* a cascade layer (Cascade 5, 6.4): the roots are each origin's unlayered styles */
typedef struct {
	char *name;		/* NULL: anonymous, or a root */
	int parent;		/* -1: a root */
	int rank;		/* in the layer order: higher is later */
} Layer;

/* a custom property registered by @property (Properties and Values API 1, 3) */
typedef struct {
	char *name;
	char *syntax;		/* "*": any value */
	int inherits;
	W_CSSValueList initial;
	int hasInitial;
} Registration;

struct Index;
static void freeIndex(struct Index *x);
struct Scratch;
static void freeScratch(struct Scratch *s);

/* what the cascade gave a property: its entries from the highest */
typedef struct {
	int *entries;
	int count, capacity;
} Candidates;

struct SXCascade {
	W_CSSCascadeOptions options;
	W_CSSFonts *fonts;		/* the platform's installed fonts: the metrics of ex, ch, line-height: normal */
	Rule *rules;
	int ruleCount, ruleCapacity;
	W_CSSSelectorList **selectors;	/* the lists the rules point to */
	int selectorCount;
	Layer *layers;
	int layerCount;
	int ranksDone;
	Registration *registrations;
	int registrationCount;
	struct Index *index;		/* the rules by the id, class or tag their selectors ask of the element */
	Rule *pageRules;		/* of @page */
	int pageRuleCount, pageRuleCapacity;
	Scope **scopes;
	int scopeCount;
	Container **containers;
	int containerCount;
	PageSelectors **pageSelectors;
	int pageSelectorCount;
	Block *blocks;			/* @font-face, @keyframes... */
	int blockCount;
	W_CSSValueList *initial;	/* each property's initial value, read when first needed */
	char *initialRead;		/* 1 read; 2 computed the same, 3 computed into initialComputed, 4 computed with the element */
	W_CSSValueList *initialComputed;
	W_CSSValueList zero;			/* "0px", the width of a border without a style */
	/* what every style starts from (prepare) */
	const W_CSSValueList **defaults;	/* by property: its initial value (computed once it is known the same everywhere) */
	int *inherited;			/* the inherited longhands: the parent's value */
	int inheritedCount;
	int *unsettled;		/* the other longhands whose initial value each element computes again (settle) */
	int unsettledCount;
	int settled;			/* unsettled up to date */
	/* the styles' blocks of values (ValueBlock), by hash: valueBucketCount buckets (a power of 2), chains */
	struct ValueBlock **valueBuckets;
	size_t valueBucketCount, valueBlockCount;
	struct Scratch *scratch;	/* compute's, kept between elements */
	int scratchBusy;		/* ... in use (a callback computing another style meanwhile) */
	char *base;			/* the document's URL, its <base href> applied (W_CSSCascadeAddDocument) */
	const char *readingBase;	/* what the relative url()s of the declarations being read resolve against */
	int readingCached;		/* ... and they are of a sheet the style cache keeps: their checks kept there too */
	int html;			/* the rendering of HTML: its hints and rules in prose (W_CSSCascadeAddHTMLStyle) */
	int quirks;			/* ... of a document in quirks mode */
	int order;
	/* the match context of the elements of a tree (its document's mode and language: a walk of the whole tree),
	 * made once for its root */
	const W_DomNode *contextRoot;
	W_CSSMatchContext treeContext;
};

/* what matching knows of the tree an element is in, made once for each tree */
static void treeMatchContext(W_CSSCascade *c, const W_DomNode *element, W_CSSMatchContext *context)
{
	const W_DomNode *root = element;

	while (root->parent)
		root = root->parent;
	if (c->contextRoot != root) {
		W_InitCSSMatchContext(&c->treeContext, element);
		c->contextRoot = root;
	}
	*context = c->treeContext;
}

typedef struct {
	/* the declaration's or the registration's: the cascade's, as the values the style points to are */
	const char *name;
	const W_CSSValueList *value;	/* NULL: guaranteed-invalid */
	int owned;
} Custom;

/*
 * A computed style's values by property, in blocks of BLOCK_SIZE properties: a block of the same values is one block,
 * kept by the cascade for every style that has it. Most of a style's values are its parent's (the inherited ones)
 * or the initial ones, the same in the same blocks: a style keeps a pointer a block, not a pointer a property.
 */
#define BLOCK_BITS 5
#define BLOCK_SIZE (1 << BLOCK_BITS)

typedef struct ValueBlock {
	const W_CSSValueList *values[BLOCK_SIZE];	/* past the last property: NULL */
	struct ValueBlock *next;	/* in its bucket of the cascade's table */
	size_t hash;
	int holders;			/* the styles that have it */
} ValueBlock;

struct SXStyle {
	const W_CSSValueList **values;	/* by property index while it is computed; NULL after (blocks) */
	char *owned;			/* values[i] is the style's own, while it is computed */
	/* once computed: its values, the cascade's blocks (holdBlock), and the properties whose value is its own */
	ValueBlock **blocks;
	int *ownedProperties;
	int ownedCount;
	struct SXCascade *cascade;	/* the blocks' */
	/* the custom properties: sorted by name up to customSorted (all of them once computed); the parent's array
	 * itself when the element declares none and none is registered (customsShared), as most elements */
	Custom *customs;
	int customCount, customSorted;
	int customsShared;
	Rule attributeRule;		/* the style attribute's declarations */
	int hasAttributeRule;
	Rule hintRule;			/* the presentational hints given in prose */
	int hasHintRule;
	Rule defaultRule;		/* the user agent rules given in prose */
	int hasDefaultRule;
	const W_DomNode *element;	/* NULL: a page's */
	const struct SXStyle *parent;
	/* what its lengths are computed against, in px */
	double fontSize, rootFontSize, lineHeight, rootLineHeight;
	double metrics[4], rootMetrics[4];	/* ex, cap, ch, ic in em */
};

/* a style's value of a property: from its table while it is computed, from its blocks after */
static const W_CSSValueList *valueOf(const struct SXStyle *style, int property)
{
	if (style->values)
		return style->values[property];
	return style->blocks[property >> BLOCK_BITS]->values[property & (BLOCK_SIZE - 1)];
}

static void freeDeclaration(Declaration *d)
{
	SX_Free(d->custom);
	W_FreeCSSValues(&d->value);
}

static void freeRule(Rule *r)
{
	for (int i = 0; i < r->count; i++)
		freeDeclaration(&r->declarations[i]);
	SX_Free(r->declarations);
}

W_CSSCascade *W_NewCSSCascade(const W_CSSCascadeOptions *options)
{
	W_CSSCascade *c = SX_Alloc(sizeof(W_CSSCascade));

	if (options)
		c->options = *options;
	c->fonts = W_NewCSSFonts(c->options.platform, c);
	/* each origin's unlayered styles: the roots of its layers; then the presentational hints' */
	c->layers = SX_Alloc(sizeof(Layer) * (HINT_LAYER + 1));
	for (int i = 0; i <= HINT_LAYER; i++) {
		c->layers[i].name = NULL;
		c->layers[i].parent = -1;
	}
	c->layerCount = HINT_LAYER + 1;
	c->initial = SX_Alloc(sizeof(W_CSSValueList) * (size_t)W_CSSPropertyCount);
	c->initialComputed = SX_Alloc(sizeof(W_CSSValueList) * (size_t)W_CSSPropertyCount);
	c->initialRead = SX_Alloc((size_t)W_CSSPropertyCount);
	/* the predefined counter styles: "as if" in the user agent sheet (Counter Styles 3, 6, 7) */
	W_CSSCascadeAddText(c, W_CSSOriginUserAgent, W_CSSCounterStyleSheet, NULL);
	/* and what markers are (Lists 3, 3.1) */
	W_CSSCascadeAddText(c, W_CSSOriginUserAgent, W_CSSListsStyleSheet, NULL);
	return c;
}

const W_CSSMediaEnvironment *W_CSSCascadeMedia(const W_CSSCascade *c)
{
	return &c->options.media;
}

void W_FreeCSSCascade(W_CSSCascade *c)
{
	if (c == NULL)
		return;
	W_FreeCSSFonts(c->fonts);
	for (int i = 0; i < c->ruleCount; i++)
		freeRule(&c->rules[i]);
	SX_Free(c->rules);
	freeIndex(c->index);
	for (int i = 0; i < c->selectorCount; i++)
		W_FreeCSSSelectorList(c->selectors[i]);
	SX_Free(c->selectors);
	for (int i = 0; i < c->pageRuleCount; i++)
		freeRule(&c->pageRules[i]);
	SX_Free(c->pageRules);
	for (int i = 0; i < c->scopeCount; i++)
		SX_Free(c->scopes[i]);
	SX_Free(c->scopes);
	for (int i = 0; i < c->containerCount; i++) {
		SX_Free(c->containers[i]->name);
		W_FreeCSSValues(&c->containers[i]->condition);
		SX_Free(c->containers[i]);
	}
	SX_Free(c->containers);
	for (int i = 0; i < c->pageSelectorCount; i++)
		freePageSelectors(c->pageSelectors[i]);
	SX_Free(c->pageSelectors);
	for (int i = 0; i < c->blockCount; i++)
		W_FreeCSSAtRuleBlock(c->blocks[i].block);
	SX_Free(c->blocks);
	for (int i = 0; i < c->layerCount; i++)
		SX_Free(c->layers[i].name);
	SX_Free(c->layers);
	for (int i = 0; i < c->registrationCount; i++) {
		SX_Free(c->registrations[i].name);
		SX_Free(c->registrations[i].syntax);
		W_FreeCSSValues(&c->registrations[i].initial);
	}
	SX_Free(c->registrations);
	for (int i = 0; i < W_CSSPropertyCount; i++) {
		if (c->initialRead[i])
			W_FreeCSSValues(&c->initial[i]);
		if (c->initialRead[i] == 3)
			W_FreeCSSValues(&c->initialComputed[i]);
	}
	SX_Free(c->initial);
	SX_Free(c->initialComputed);
	W_FreeCSSValues(&c->zero);
	SX_Free(c->base);
	freeScratch(c->scratch);
	SX_Free(c->defaults);
	SX_Free(c->inherited);
	SX_Free(c->unsettled);
	SX_Free(c->initialRead);
	/* none left: the styles were freed first */
	SX_Free(c->valueBuckets);
	SX_Free(c);
}

static Rule *newRule(W_CSSCascade *c, const W_CSSSelectorList *selectors, W_CSSOrigin origin, int layer)
{
	Rule *r;

	if (c->ruleCount == c->ruleCapacity) {
		c->ruleCapacity = c->ruleCapacity ? c->ruleCapacity * 2 : 64;
		c->rules = SX_Realloc(c->rules, sizeof(Rule) * (size_t)c->ruleCapacity);
	}
	r = &c->rules[c->ruleCount++];
	memset(r, 0, sizeof(Rule));
	r->selectors = selectors;
	r->origin = origin;
	r->layer = layer;
	return r;
}

static Rule *newPageRule(W_CSSCascade *c, const PageSelectors *page, const char *margin, W_CSSOrigin origin, int layer)
{
	Rule *r;

	if (c->pageRuleCount == c->pageRuleCapacity) {
		c->pageRuleCapacity = c->pageRuleCapacity ? c->pageRuleCapacity * 2 : 8;
		c->pageRules = SX_Realloc(c->pageRules, sizeof(Rule) * (size_t)c->pageRuleCapacity);
	}
	r = &c->pageRules[c->pageRuleCount++];
	memset(r, 0, sizeof(Rule));
	r->page = page;
	r->margin = margin;
	r->origin = origin;
	r->layer = layer;
	return r;
}

static Declaration *newDeclaration(W_CSSCascade *c, Rule *r)
{
	Declaration *d;

	if (r->count == r->capacity) {
		r->capacity = r->capacity ? r->capacity * 2 : 8;
		r->declarations = SX_Realloc(r->declarations, sizeof(Declaration) * (size_t)r->capacity);
	}
	d = &r->declarations[r->count++];
	memset(d, 0, sizeof(Declaration));
	d->shorthand = -1;
	d->order = c->order++;
	return d;
}

/* "all" (Cascade 5, 3.2): every property but direction and unicode-bidi, and the custom ones */
static int setByAll(int property)
{
	const char *name = W_CSS_STRING(W_CSSProperties[property].name);

	return !W_CSSIsShorthand(property) && W_CSSProperties[property].aliasOf == 0 && strcmp(name, "direction") != 0
	       && strcmp(name, "unicode-bidi") != 0;
}

/* a URL to resolve: neither empty, nor a fragment of the document itself ("#mask": Values 4, 4.5.1.1), nor absolute */
static int relativeURL(const char *url)
{
	return url && url[0] && url[0] != '#' && !W_URLIsAbsolute(url);
}

/* whether a value holds a relative URL; made absolute against base when absolute is set */
static int relativeURLs(W_CSSValueList *v, const char *base, int absolute)
{
	int found = 0;

	for (int i = 0; i < v->count; i++) {
		W_CSSValue *x = &v->items[i];
		W_CSSValue *url = NULL;

		if (x->type == W_CSSURL) {
			url = x;
		} else if (x->type == W_CSSFunction && (sameName(x->text, "url") || sameName(x->text, "src"))) {
			/* url("...") and src("..."): the string */
			for (int k = 0; k < x->values.count && url == NULL; k++) {
				if (x->values.items[k].type == W_CSSString)
					url = &x->values.items[k];
				else if (x->values.items[k].type != W_CSSWhitespace)
					break;
			}
		} else if (x->type == W_CSSFunction
			   && (sameName(x->text, "image-set") || sameName(x->text, "-webkit-image-set"))) {
			/* its strings are URLs too (Images 4, 2.2) */
			for (int k = 0; k < x->values.count; k++) {
				W_CSSValue *s = &x->values.items[k];

				if (s->type == W_CSSString && relativeURL(s->text)) {
					found = 1;
					if (absolute) {
						char *resolved = W_ResolveURL(base, s->text);

						SX_Free(s->text);
						s->text = resolved;
					}
				}
			}
		}
		if (url == NULL) {
			if (x->type == W_CSSFunction || x->type == W_CSSBlock)
				found |= relativeURLs(&x->values, base, absolute);
			continue;
		}
		if (!relativeURL(url->text))
			continue;
		found = 1;
		if (absolute) {
			char *resolved = W_ResolveURL(base, url->text);

			SX_Free(url->text);
			url->text = resolved;
		}
	}
	return found;
}

/* ------------------------------------------------------------------ */
/* The style cache (SXStyle.h): what reading a page's sheets makes    */
/* that does not depend on the medium, kept for every cascade of it   */
/* ------------------------------------------------------------------ */

/* a table of pointers to values, open addressing; the keys are the cache's own syntax, which never moves */
typedef struct {
	const void *key;
	void *value;
} PointerSlot;

typedef struct {
	PointerSlot *slots;
	size_t count, capacity;	/* capacity: a power of two, at most half full */
} PointerTable;

#define POINTER_TABLE_FIRST 64
#define POINTER_HASH 0x9E3779B97F4A7C15ull	/* Fibonacci hashing: 2^64 over the golden ratio */

static size_t pointerSlot(const PointerTable *t, const void *key)
{
	return (size_t)(((unsigned long long)(uintptr_t)key * POINTER_HASH) >> 32) & (t->capacity - 1);
}

static void *pointerFind(const PointerTable *t, const void *key)
{
	if (t->capacity == 0)
		return NULL;
	for (size_t i = pointerSlot(t, key);; i = (i + 1) & (t->capacity - 1)) {
		if (t->slots[i].key == key)
			return t->slots[i].value;
		if (t->slots[i].key == NULL)
			return NULL;
	}
}

static void pointerAdd(PointerTable *t, const void *key, void *value)
{
	if ((t->count + 1) * 2 > t->capacity) {
		PointerTable bigger = { NULL, 0, t->capacity ? t->capacity * 2 : POINTER_TABLE_FIRST };

		bigger.slots = SX_Alloc(sizeof(PointerSlot) * bigger.capacity);
		for (size_t i = 0; i < t->capacity; i++)
			if (t->slots[i].key)
				pointerAdd(&bigger, t->slots[i].key, t->slots[i].value);
		SX_Free(t->slots);
		*t = bigger;
	}
	for (size_t i = pointerSlot(t, key);; i = (i + 1) & (t->capacity - 1))
		if (t->slots[i].key == NULL) {
			t->slots[i].key = key;
			t->slots[i].value = value;
			t->count++;
			return;
		}
}

/* a sheet's text, the URL it was read from (its relative URLs resolve against it; NULL none), its syntax */
typedef struct {
	char *text, *url;
	size_t length;
	W_CSSSource *source;
	W_CSSItemList items;
} CachedSheet;

/* a declaration checked: its property, its validity, a shorthand's longhands */
typedef struct {
	int property;
	W_CSSValueValidity validity;
	W_CSSLonghandValue *longhands;
	int count, expanded;
} CheckedDeclaration;

struct SXStyleCache {
	CachedSheet **sheets;		/* each its own: a sheet read inside another (@import) moves none */
	int sheetCount;
	PointerTable blocks;		/* a block of the cached syntax (its W_CSSValueList) to its items (W_CSSItemList) */
	PointerTable declarations;	/* a declaration of the cached syntax to its CheckedDeclaration */
};

W_CSSStyleCache *W_NewCSSStyleCache(void)
{
	return SX_Alloc(sizeof(W_CSSStyleCache));
}

void W_FreeCSSStyleCache(W_CSSStyleCache *cache)
{
	if (cache == NULL)
		return;
	for (size_t i = 0; i < cache->blocks.capacity; i++)
		if (cache->blocks.slots[i].key) {
			W_FreeCSSItems(cache->blocks.slots[i].value);
			SX_Free(cache->blocks.slots[i].value);
		}
	for (size_t i = 0; i < cache->declarations.capacity; i++)
		if (cache->declarations.slots[i].key) {
			CheckedDeclaration *k = cache->declarations.slots[i].value;

			if (k->expanded)
				W_FreeCSSLonghandValues(k->longhands, k->count);
			SX_Free(k);
		}
	for (int i = 0; i < cache->sheetCount; i++) {
		W_FreeCSSItems(&cache->sheets[i]->items);
		W_FreeCSSSource(cache->sheets[i]->source);
		SX_Free(cache->sheets[i]->text);
		SX_Free(cache->sheets[i]->url);
		SX_Free(cache->sheets[i]);
	}
	SX_Free(cache->blocks.slots);
	SX_Free(cache->declarations.slots);
	SX_Free(cache->sheets);
	SX_Free(cache);
}

/* the cached syntax of a sheet's text from a URL, parsed the first time it is read */
static CachedSheet *cachedSheet(W_CSSStyleCache *cache, const char *text, const char *url)
{
	size_t length = strlen(text);
	CachedSheet *s;

	for (int i = 0; i < cache->sheetCount; i++)
		if (cache->sheets[i]->length == length && memcmp(cache->sheets[i]->text, text, length) == 0
		    && (cache->sheets[i]->url ? url && strcmp(cache->sheets[i]->url, url) == 0 : url == NULL))
			return cache->sheets[i];
	cache->sheets = SX_Realloc(cache->sheets, sizeof(CachedSheet *) * (size_t)(cache->sheetCount + 1));
	s = cache->sheets[cache->sheetCount++] = SX_Alloc(sizeof(CachedSheet));
	s->text = SX_Strndup(text, length);
	s->url = url ? SX_Strdup(url) : NULL;
	s->length = length;
	s->source = W_NewCSSSource(s->text, length);
	W_ParseCSSStylesheet(s->source, &s->items);
	return s;
}

static void addDeclarationAs(W_CSSCascade *c, Rule *r, const W_CSSDeclaration *decl, const W_CSSDeclaration *key);

/*
 * A declaration of a rule, as the longhands it sets; dropped when it is
 * not valid. Its relative URLs resolved against the URL of what it is
 * read from (c->readingBase). Of a sheet the style cache keeps, its
 * check is kept there under the declaration itself (c->readingCached).
 */
static void addDeclaration(W_CSSCascade *c, Rule *r, const W_CSSDeclaration *decl)
{
	W_CSSDeclaration copy;
	const W_CSSDeclaration *key = c->readingCached ? decl : NULL;

	if (c->readingBase == NULL || !relativeURLs((W_CSSValueList *)&decl->value, NULL, 0)) {
		addDeclarationAs(c, r, decl, key);
		return;
	}
	copy = *decl;
	memset(&copy.value, 0, sizeof(copy.value));
	copyList(&copy.value, &decl->value);
	relativeURLs(&copy.value, c->readingBase, 1);
	addDeclarationAs(c, r, &copy, key);
	W_FreeCSSValues(&copy.value);
}

/* what a declaration of a property is: its property, its validity, a shorthand's longhands when it is valid */
static void checkDeclaration(const W_CSSDeclaration *decl, CheckedDeclaration *k)
{
	memset(k, 0, sizeof(*k));
	k->property = W_CSSPropertyIndex(decl->name);
	k->validity = k->property < 0 ? W_CSSValueInvalid : W_CSSPropertyValueValidity(decl->name, &decl->value);
	/* valid or a CSS-wide keyword (expanded to each longhand); a pending one is expanded once substituted */
	if (k->validity != W_CSSValueInvalid && k->validity != W_CSSValuePending && W_CSSIsShorthand(k->property)
	    && !sameName(W_CSS_STRING(W_CSSProperties[k->property].name), "all"))
		k->expanded = W_CSSExpandShorthand(k->property, &decl->value, &k->longhands, &k->count);
}

static void addDeclarationAs(W_CSSCascade *c, Rule *r, const W_CSSDeclaration *decl, const W_CSSDeclaration *key)
{
	CheckedDeclaration local, *k;
	W_CSSValueValidity validity;
	int property;

	/* a descriptor of @page (size, marks...): kept as a custom property of its name */
	if (r->page && r->margin == NULL && strncmp(decl->name, "--", 2) != 0
	    && W_CSSFindDescriptor("page", decl->name, strlen(decl->name))) {
		Declaration *d;

		if (!W_CSSDescriptorValueValid("page", decl->name, &decl->value))
			return;
		d = newDeclaration(c, r);
		d->property = -1;
		d->custom = SX_Strdup(decl->name);
		for (char *ch = d->custom; *ch; ch++)
			*ch = (char)lowerASCII((unsigned char)*ch);
		copyList(&d->value, &decl->value);
		d->important = decl->important;
		return;
	}
	if (strncmp(decl->name, "--", 2) == 0) {
		Declaration *d = newDeclaration(c, r);

		d->property = -1;
		d->custom = SX_Strdup(decl->name);
		copyList(&d->value, &decl->value);
		d->pending = holdsSubstitution(&decl->value, 0);
		d->important = decl->important;
		return;
	}
	/* checked: once for a declaration of a cached sheet, its check kept */
	k = key ? pointerFind(&c->options.cache->declarations, key) : NULL;
	if (k == NULL) {
		k = key ? SX_Alloc(sizeof(CheckedDeclaration)) : &local;
		checkDeclaration(decl, k);
		if (key)
			pointerAdd(&c->options.cache->declarations, key, k);
	}
	property = k->property;
	validity = k->validity;
	if (property < 0 || validity == W_CSSValueInvalid)
		goto done;
	if (sameName(W_CSS_STRING(W_CSSProperties[property].name), "all")) {
		/* a CSS-wide keyword, or pending */
		for (int p = 0; p < W_CSSPropertyCount; p++) {
			Declaration *d;

			if (!setByAll(p))
				continue;
			d = newDeclaration(c, r);
			d->property = p;
			copyList(&d->value, &decl->value);
			d->pending = validity == W_CSSValuePending;
			d->shorthand = d->pending ? property : -1;
			d->important = decl->important;
		}
		goto done;
	}
	if (!W_CSSIsShorthand(property)) {
		Declaration *d = newDeclaration(c, r);

		d->property = property;
		copyList(&d->value, &decl->value);
		d->pending = validity == W_CSSValuePending;
		d->important = decl->important;
		goto done;
	}
	if (validity == W_CSSValuePending) {
		int leaves[256], n = W_CSSLonghands(property, leaves, (int)COUNT(leaves));

		for (int i = 0; i < n; i++) {
			Declaration *d = newDeclaration(c, r);

			d->property = leaves[i];
			copyList(&d->value, &decl->value);
			d->shorthand = property;
			d->pending = 1;
			d->important = decl->important;
		}
	} else if (k->expanded) {
		for (int i = 0; i < k->count; i++) {
			Declaration *d = newDeclaration(c, r);

			d->property = k->longhands[i].property;
			copyList(&d->value, &k->longhands[i].value);
			d->important = decl->important;
		}
	}
done:
	if (k == &local && local.expanded)
		W_FreeCSSLonghandValues(local.longhands, local.count);
}

/* ------------------------------------------------------------------ */
/* Layers (Cascade 5, 6.4)                                            */
/* ------------------------------------------------------------------ */

static int findLayer(W_CSSCascade *c, int parent, const char *name, size_t n)
{
	for (int i = 0; i < c->layerCount; i++)
		if (c->layers[i].parent == parent && c->layers[i].name && strlen(c->layers[i].name) == n
		    && strncmp(c->layers[i].name, name, n) == 0)
			return i;
	return -1;
}

static int addLayer(W_CSSCascade *c, int parent, const char *name, size_t n)
{
	int i = name ? findLayer(c, parent, name, n) : -1;

	if (i >= 0)
		return i;
	c->layers = SX_Realloc(c->layers, sizeof(Layer) * (size_t)(c->layerCount + 1));
	c->layers[c->layerCount].name = name ? SX_Strndup(name, n) : NULL;
	c->layers[c->layerCount].parent = parent;
	c->layers[c->layerCount].rank = 0;
	c->ranksDone = 0;
	return c->layerCount++;
}

/* a <layer-name> ("a.b.c": idents joined by "." with nothing between) at values[*i]: the layer, made in parent
 * when it is not there; -1 when there is none */
static int readLayerName(W_CSSCascade *c, int parent, const W_CSSValueList *values, int *i)
{
	int layer = parent, k = *i;

	while (k < values->count && values->items[k].type == W_CSSWhitespace)
		k++;
	if (k >= values->count || values->items[k].type != W_CSSIdent)
		return -1;
	for (;;) {
		const char *name = values->items[k].text;

		/* the CSS-wide keywords are not layer names */
		if (sameName(name, "initial") || sameName(name, "inherit") || sameName(name, "unset")
		    || sameName(name, "revert") || sameName(name, "revert-layer"))
			return -1;
		layer = addLayer(c, layer, name, strlen(name));
		k++;
		if (k + 1 < values->count && values->items[k].type == W_CSSDelim && values->items[k].delim == '.'
		    && values->items[k + 1].type == W_CSSIdent) {
			k++;
			continue;
		}
		break;
	}
	*i = k;
	return layer;
}

/* the ranks: a layer after the layers in it, siblings in the order they first appeared */
static int rankLayers(W_CSSCascade *c, int layer, int next)
{
	for (int i = 0; i < c->layerCount; i++)
		if (c->layers[i].parent == layer)
			next = rankLayers(c, i, next);
	c->layers[layer].rank = next;
	return next + 1;
}

static void rankAll(W_CSSCascade *c)
{
	if (c->ranksDone)
		return;
	/* the hints below every author layer */
	c->layers[HINT_LAYER].rank = 0;
	for (int origin = 0; origin < 3; origin++)
		rankLayers(c, origin, origin == W_CSSOriginAuthor ? 1 : 0);
	c->ranksDone = 1;
}

/* ------------------------------------------------------------------ */
/* Reading style sheets                                               */
/* ------------------------------------------------------------------ */

typedef struct {
	W_CSSCascade *c;
	const W_CSSSource *source;
	W_CSSOrigin origin;
	const char *url;
	const W_DomNode *owner;	/* the element the sheet is of (<style>), NULL: none */
	char *defaultNamespace;
	W_CSSNamespacePrefix *prefixes;
	int prefixCount;
	int depth;		/* of @import */
	int cached;		/* its syntax is the style cache's: its blocks taken from there, nothing of it freed */
} Sheet;

/* the items of a rule's block: the style cache's for a cached sheet (parsed the first time), else parsed into
 * parsed (then given back with blockDone) */
static const W_CSSItemList *blockContents(const Sheet *s, const W_CSSValueList *block, W_CSSItemList *parsed)
{
	W_CSSItemList *items;

	if (!s->cached) {
		W_ParseCSSBlockContents(s->source, block, parsed);
		return parsed;
	}
	items = pointerFind(&s->c->options.cache->blocks, block);
	if (items == NULL) {
		items = SX_Alloc(sizeof(W_CSSItemList));
		W_ParseCSSBlockContents(s->source, block, items);
		pointerAdd(&s->c->options.cache->blocks, block, items);
	}
	return items;
}

static void blockDone(const Sheet *s, W_CSSItemList *parsed)
{
	if (!s->cached)
		W_FreeCSSItems(parsed);
}


/* where a rule is: what the rules around it make of it */
typedef struct {
	const W_CSSSelectorList *parent;	/* the style rule it is nested in */
	int layer;
	int starting;				/* in @starting-style */
	const Scope *scope;			/* in @scope */
	const Container *container;		/* in @container */
	const PageSelectors *page;		/* in @page */
} Context;

static void readSheet(W_CSSCascade *c, W_CSSOrigin origin, const char *text, const char *url,
		      const W_DomNode *owner, int layer, int depth);

static void readItems(Sheet *s, const W_CSSItem *items, int count, const Context *x, int depth);

static int isAtRule(const W_CSSItem *item, const char *name)
{
	return item->type == W_CSSItemRule && item->rule.type == W_CSSAtRule && sameName(item->rule.name, name);
}

/* the block of a rule read as items, then those read */
static void readBlock(Sheet *s, const W_CSSRule *rule, const Context *x, int depth)
{
	W_CSSItemList items = { 0 };

	if (depth > MAX_RULE_DEPTH)
		return;
	items = *blockContents(s, &rule->block, &items);
	readItems(s, items.items, items.count, x, depth + 1);
	blockDone(s, &items);
}

/* @namespace prefix? <string> | <url> */
static void readNamespace(Sheet *s, const W_CSSRule *rule)
{
	const char *prefix = NULL, *uri = NULL;

	for (int i = 0; i < rule->prelude.count; i++) {
		const W_CSSValue *v = &rule->prelude.items[i];

		if (v->type == W_CSSWhitespace)
			continue;
		if (v->type == W_CSSIdent && prefix == NULL && uri == NULL)
			prefix = v->text;
		else if ((v->type == W_CSSString || v->type == W_CSSURL) && uri == NULL)
			uri = v->text;
		else if (v->type == W_CSSFunction && sameName(v->text, "url") && uri == NULL && v->values.count
			 && v->values.items[0].type == W_CSSString)
			uri = v->values.items[0].text;
		else
			return;
	}
	if (uri == NULL)
		return;
	if (prefix == NULL) {
		SX_Free(s->defaultNamespace);
		s->defaultNamespace = SX_Strdup(uri);
		return;
	}
	s->prefixes = SX_Realloc(s->prefixes, sizeof(W_CSSNamespacePrefix) * (size_t)(s->prefixCount + 1));
	s->prefixes[s->prefixCount].prefix = SX_Strdup(prefix);
	s->prefixes[s->prefixCount].uri = SX_Strdup(uri);
	s->prefixCount++;
}

/*
 * The text of the style sheet at an absolute URL (SX_Free), decoded
 * (CSS Syntax 3, 3.2): a data: URL read here, any other asked of the
 * platform. NULL when it cannot be had.
 */
static char *loadSheet(W_CSSCascade *c, const char *url)
{
	const SXPlatform *platform = c->options.platform;
	unsigned char *bytes;
	size_t size = 0;
	char *text;
	int loaded = 0;

	if (url == NULL)
		return NULL;
	bytes = W_ReadDataURL(url, &size, NULL);
	if (bytes == NULL && strncasecmp(url, "data:", 5) != 0 && W_URLIsAbsolute(url) && platform
	    && platform->load)
		loaded = (bytes = platform->load(platform->data, url, &size)) != NULL;
	if (bytes == NULL)
		return NULL;
	text = W_DecodeCSSStylesheet(bytes, size, NULL, NULL, NULL, NULL);
	W_ReleaseLoaded(platform, bytes, loaded);
	return text;
}

/* @import <url> [ layer | layer(<layer-name>) ]? [ supports(...) ]? <media-query-list>? */
static void readImport(Sheet *s, const W_CSSRule *rule, int layer)
{
	const W_CSSValueList *p = &rule->prelude;
	const char *url = NULL;
	int i = 0, into = layer;
	char *text;

	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	if (i < p->count && (p->items[i].type == W_CSSString || p->items[i].type == W_CSSURL))
		url = p->items[i].text;
	else if (i < p->count && p->items[i].type == W_CSSFunction && sameName(p->items[i].text, "url")
		 && p->items[i].values.count && p->items[i].values.items[0].type == W_CSSString)
		url = p->items[i].values.items[0].text;
	if (url == NULL || s->depth >= MAX_IMPORT_DEPTH)
		return;
	i++;
	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	if (i < p->count && p->items[i].type == W_CSSIdent && sameName(p->items[i].text, "layer")) {
		into = addLayer(s->c, layer, NULL, 0);
		i++;
	} else if (i < p->count && p->items[i].type == W_CSSFunction && sameName(p->items[i].text, "layer")) {
		int k = 0;

		into = readLayerName(s->c, layer, &p->items[i].values, &k);
		if (into < 0)
			return;
		i++;
	}
	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	if (i < p->count && p->items[i].type == W_CSSFunction && sameName(p->items[i].text, "supports")) {
		if (!W_CSSSupportsImport(&p->items[i].values))
			return;
		i++;
	}
	{
		W_CSSValueList media = { p->items + i, p->count - i, 0 };

		if (!W_CSSMediaListMatches(&media, &s->c->options.media))
			return;
	}
	{
		/* the imported sheet's own URL: what its relative URLs and imports resolve against */
		char *absolute = W_ResolveURL(s->url, url);

		text = loadSheet(s->c, absolute);
		if (text)
			readSheet(s->c, s->origin, text, absolute, s->owner, into, s->depth + 1);
		SX_Free(absolute);
	}
	SX_Free(text);
}

/* the descriptors of an @property (Properties and Values API 1, 3) */
static void readProperty(Sheet *s, const W_CSSRule *rule)
{
	const W_CSSValue *name = onlyValue(&rule->prelude);
	W_CSSItemList items = { 0 };
	Registration r;
	int haveSyntax = 0, haveInherits = 0;

	if (name == NULL || name->type != W_CSSIdent || strncmp(name->text, "--", 2) != 0)
		return;
	memset(&r, 0, sizeof(r));
	items = *blockContents(s, &rule->block, &items);
	for (int i = 0; i < items.count; i++) {
		const W_CSSDeclaration *d = &items.items[i].declaration;
		const W_CSSValue *v;

		if (items.items[i].type != W_CSSItemDeclaration)
			continue;
		v = onlyValue(&d->value);
		if (sameName(d->name, "syntax") && v && v->type == W_CSSString) {
			SX_Free(r.syntax);
			r.syntax = SX_Strdup(v->text);
			haveSyntax = 1;
		} else if (sameName(d->name, "inherits") && v && v->type == W_CSSIdent
			   && (sameName(v->text, "true") || sameName(v->text, "false"))) {
			r.inherits = sameName(v->text, "true");
			haveInherits = 1;
		} else if (sameName(d->name, "initial-value")) {
			W_FreeCSSValues(&r.initial);
			copyList(&r.initial, &d->value);
			r.hasInitial = 1;
		}
	}
	blockDone(s, &items);
	/* syntax and inherits are required; initial-value too unless the syntax is "*", and it must match it */
	if (!haveSyntax || !haveInherits
	    || (strcmp(r.syntax, "*") != 0
		&& (!r.hasInitial || !W_CSSValueMatchesSyntax(r.syntax, &r.initial)))) {
		SX_Free(r.syntax);
		W_FreeCSSValues(&r.initial);
		return;
	}
	r.name = SX_Strdup(name->text);
	/* the last @property of a name is the one (3.1) */
	for (int i = 0; i < s->c->registrationCount; i++) {
		if (strcmp(s->c->registrations[i].name, r.name) == 0) {
			SX_Free(s->c->registrations[i].name);
			SX_Free(s->c->registrations[i].syntax);
			W_FreeCSSValues(&s->c->registrations[i].initial);
			s->c->registrations[i] = r;
			return;
		}
	}
	s->c->registrations =
		SX_Realloc(s->c->registrations, sizeof(Registration) * (size_t)(s->c->registrationCount + 1));
	s->c->registrations[s->c->registrationCount++] = r;
}

static W_CSSSelectorList *parseSelectors(Sheet *s, const W_CSSValueList *values, const W_CSSSelectorList *parent,
					 int nested, int scoped)
{
	W_CSSSelectorOptions options;
	W_CSSSelectorList *list;

	memset(&options, 0, sizeof(options));
	options.defaultNamespace = s->defaultNamespace;
	options.prefixes = s->prefixes;
	options.prefixCount = s->prefixCount;
	options.parent = parent;
	options.nested = nested;
	options.scoped = scoped;
	list = W_ParseCSSSelectorList(s->source, values, &options);
	if (list) {
		s->c->selectors =
			SX_Realloc(s->c->selectors, sizeof(W_CSSSelectorList *) * (size_t)(s->c->selectorCount + 1));
		s->c->selectors[s->c->selectorCount++] = list;
	}
	return list;
}

/* a style rule: its selectors, its declarations, the rules nested in it */
static void readStyleRule(Sheet *s, const W_CSSRule *rule, const Context *x, int depth)
{
	/* in @scope, a selector is relative to the scope root, as a nested one is to its rule (Cascade 6, 2.5) */
	W_CSSSelectorList *list = parseSelectors(s, &rule->prelude, x->parent, x->parent != NULL || x->scope != NULL,
						  x->parent == NULL && x->scope != NULL);
	Context inner = *x;

	if (list == NULL)
		return;
	inner.parent = list;
	readBlock(s, rule, &inner, depth);
}

/* @scope [(<scope-start>)]? [to (<scope-end>)]? (Cascade 6, 2.5) */
static void readScope(Sheet *s, const W_CSSRule *rule, const Context *x, int depth)
{
	Scope *scope = SX_Alloc(sizeof(Scope));
	Context inner = *x;
	int i = 0, ok = 1;
	const W_CSSValueList *p = &rule->prelude;

	scope->outer = x->scope;
	scope->owner = s->owner;
	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	if (i < p->count && p->items[i].type == W_CSSBlock && p->items[i].bracket == W_CSSOpenParen) {
		scope->start = parseSelectors(s, &p->items[i].values, x->parent, x->parent != NULL || x->scope != NULL,
					      x->parent == NULL && x->scope != NULL);
		ok = scope->start != NULL;
		i++;
	}
	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	if (ok && i < p->count && p->items[i].type == W_CSSIdent && sameName(p->items[i].text, "to")) {
		i++;
		while (i < p->count && p->items[i].type == W_CSSWhitespace)
			i++;
		if (i < p->count && p->items[i].type == W_CSSBlock && p->items[i].bracket == W_CSSOpenParen) {
			/* relative to the scope root: ":scope" there */
			scope->end = parseSelectors(s, &p->items[i].values, NULL, 1, 1);
			ok = scope->end != NULL;
			i++;
		} else {
			ok = 0;
		}
	}
	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	/* no start: the parent element of the sheet's owner (a <style>'s), or of the rule it is nested in */
	if (!ok || i != p->count || (scope->start == NULL && s->owner == NULL && x->parent == NULL)) {
		SX_Free(scope);
		return;
	}
	if (scope->start == NULL && x->parent)
		scope->start = (W_CSSSelectorList *)x->parent;
	s->c->scopes = SX_Realloc(s->c->scopes, sizeof(Scope *) * (size_t)(s->c->scopeCount + 1));
	s->c->scopes[s->c->scopeCount++] = scope;
	inner.scope = scope;
	inner.parent = NULL;
	readBlock(s, rule, &inner, depth);
}

/* @container [<container-name>]? <container-query> (Containment 3, 6.1) */
static void readContainer(Sheet *s, const W_CSSRule *rule, const Context *x, int depth)
{
	Container *container = SX_Alloc(sizeof(Container));
	Context inner = *x;
	const W_CSSValueList *p = &rule->prelude;
	int i = 0;

	while (i < p->count && p->items[i].type == W_CSSWhitespace)
		i++;
	if (i < p->count && p->items[i].type == W_CSSIdent && !sameName(p->items[i].text, "not")
	    && !sameName(p->items[i].text, "none")) {
		container->name = SX_Strdup(p->items[i].text);
		i++;
	}
	for (; i < p->count; i++)
		push(&container->condition, &p->items[i]);
	container->outer = x->container;
	s->c->containers = SX_Realloc(s->c->containers, sizeof(Container *) * (size_t)(s->c->containerCount + 1));
	s->c->containers[s->c->containerCount++] = container;
	inner.container = container;
	readBlock(s, rule, &inner, depth);
}

/* the margin at-rules of @page (Paged Media 3, 5.4) */
static const char *const marginNames[] = {
	"top-left-corner", "top-left", "top-center", "top-right", "top-right-corner", "right-top", "right-middle",
	"right-bottom", "bottom-right-corner", "bottom-right", "bottom-center", "bottom-left", "bottom-left-corner",
	"left-bottom", "left-middle", "left-top",
};

/* @page <page-selector-list>? (Paged Media 3, 4.1): "name? [:first | :left | :right | :blank]*", by commas */
static PageSelectors *readPageSelectors(const W_CSSValueList *p)
{
	PageSelectors *list = SX_Alloc(sizeof(PageSelectors));
	PageSelector current;
	int any = 0, colon = 0, i;

	memset(&current, 0, sizeof(current));
	if (blank(p))
		return list;	/* every page */
	for (i = 0; i <= p->count; i++) {
		const W_CSSValue *v = i < p->count ? &p->items[i] : NULL;

		if (v == NULL || v->type == W_CSSComma) {
			if (!any || colon)
				break;
			list->items = SX_Realloc(list->items, sizeof(PageSelector) * (size_t)(list->count + 1));
			list->items[list->count++] = current;
			memset(&current, 0, sizeof(current));
			any = 0;
			continue;
		}
		if (v->type == W_CSSWhitespace) {
			if (colon)
				break;
			continue;
		}
		if (v->type == W_CSSColon && !colon) {
			colon = 1;
			continue;
		}
		if (v->type != W_CSSIdent)
			break;
		if (colon) {
			unsigned flag = sameName(v->text, "first") ? W_CSSPageFirst : sameName(v->text, "left") ? W_CSSPageLeft
					: sameName(v->text, "right") ? W_CSSPageRight : sameName(v->text, "blank") ? W_CSSPageBlank : 0;

			if (flag == 0)
				break;
			current.pseudos |= flag;
			/* :first and :blank count as classes, :left and :right as types; the name as an id (4.2) */
			current.specificity += flag == W_CSSPageLeft || flag == W_CSSPageRight ? W_CSS_SPECIFICITY(0, 0, 1)
										   : W_CSS_SPECIFICITY(0, 1, 0);
			colon = 0;
		} else if (current.name == NULL && current.pseudos == 0) {
			current.name = SX_Strdup(v->text);
			current.specificity += W_CSS_SPECIFICITY(1, 0, 0);
		} else {
			break;
		}
		any = 1;
	}
	if (i <= p->count) {
		/* not a page selector list: the rule is dropped */
		SX_Free(current.name);
		freePageSelectors(list);
		return NULL;
	}
	return list;
}

static void readPage(Sheet *s, const W_CSSRule *rule, const Context *x, int depth)
{
	PageSelectors *selectors = readPageSelectors(&rule->prelude);
	Context inner = *x;

	if (selectors == NULL)
		return;
	s->c->pageSelectors =
		SX_Realloc(s->c->pageSelectors, sizeof(PageSelectors *) * (size_t)(s->c->pageSelectorCount + 1));
	s->c->pageSelectors[s->c->pageSelectorCount++] = selectors;
	inner.page = selectors;
	inner.parent = NULL;
	readBlock(s, rule, &inner, depth);
}

/* the declarations of a margin box of the @page they are in */
static void readMargin(Sheet *s, const W_CSSRule *rule, const char *margin, const Context *x)
{
	W_CSSItemList items = { 0 };
	Rule *r = newPageRule(s->c, x->page, margin, s->origin, x->layer);

	items = *blockContents(s, &rule->block, &items);
	for (int i = 0; i < items.count; i++)
		if (items.items[i].type == W_CSSItemDeclaration)
			addDeclaration(s->c, r, &items.items[i].declaration);
	blockDone(s, &items);
}

/* the name a prelude gives (an ident or a string), NULL when it is not one name */
static char *preludeName(const W_CSSValueList *p)
{
	const W_CSSValue *v = onlyValue(p);

	if (v && (v->type == W_CSSIdent || v->type == W_CSSString))
		return SX_Strdup(v->text);
	return NULL;
}

static W_CSSAtRuleBlock *newBlock(Sheet *s, const char *atRule, char *name, int layer)
{
	W_CSSAtRuleBlock *b = SX_Alloc(sizeof(W_CSSAtRuleBlock));
	Block *entry;

	b->atRule = SX_Strdup(atRule);
	b->name = name;
	s->c->blocks = SX_Realloc(s->c->blocks, sizeof(Block) * (size_t)(s->c->blockCount + 1));
	entry = &s->c->blocks[s->c->blockCount++];
	entry->block = b;
	entry->origin = s->origin;
	entry->layer = layer;
	entry->order = s->c->order++;
	return b;
}

static void addValue(W_CSSDescriptorValue **values, int *count, const char *name, const W_CSSValueList *value,
		     int copy)
{
	*values = SX_Realloc(*values, sizeof(W_CSSDescriptorValue) * (size_t)(*count + 1));
	(*values)[*count].name = SX_Strdup(name);
	if (copy)
		copyList(&(*values)[*count].value, value);
	else
		(*values)[*count].value = *value;
	(*count)++;
}

/* a declaration of a keyframe as its longhands (the animation properties and !important dropped: Animations 1, 4) */
static void addKeyframeDeclaration(W_CSSKeyframe *k, const W_CSSDeclaration *d)
{
	int property;
	W_CSSValueValidity validity;

	if (d->important)
		return;
	if (strncmp(d->name, "--", 2) == 0) {
		addValue(&k->values, &k->count, d->name, &d->value, 1);
		return;
	}
	property = W_CSSPropertyIndex(d->name);
	if (property < 0)
		return;
	{
		const char *name = W_CSS_STRING(W_CSSProperties[property].name);

		if (strncmp(name, "animation", 9) == 0 && strcmp(name, "animation-timing-function") != 0
		    && strcmp(name, "animation-composition") != 0)
			return;
	}
	validity = W_CSSPropertyValueValidity(d->name, &d->value);
	if (validity == W_CSSValueInvalid || validity == W_CSSValueWideKeyword)
		return;
	if (validity == W_CSSValuePending || !W_CSSIsShorthand(property)) {
		/* pending: kept whole, with the shorthand's name */
		addValue(&k->values, &k->count, W_CSS_STRING(W_CSSProperties[property].name), &d->value, 1);
		return;
	}
	{
		W_CSSLonghandValue *longhands;
		int n;

		if (!W_CSSExpandShorthand(property, &d->value, &longhands, &n))
			return;
		for (int i = 0; i < n; i++) {
			addValue(&k->values, &k->count, W_CSS_STRING(W_CSSProperties[longhands[i].property].name),
				 &longhands[i].value, 0);
			memset(&longhands[i].value, 0, sizeof(W_CSSValueList));
		}
		W_FreeCSSLonghandValues(longhands, n);
	}
}

/* <keyframe-selector>#: from, to, <percentage [0,100]>, <timeline-range-name> <percentage> (Animations 2, 3.1) */
static int readKeyframeSelectors(const W_CSSValueList *p, W_CSSKeyframe *k)
{
	int i = 0;

	for (;;) {
		char *range = NULL;
		double offset;

		while (i < p->count && p->items[i].type == W_CSSWhitespace)
			i++;
		if (i >= p->count)
			return 0;
		if (p->items[i].type == W_CSSIdent && sameName(p->items[i].text, "from")) {
			offset = 0;
		} else if (p->items[i].type == W_CSSIdent && sameName(p->items[i].text, "to")) {
			offset = 1;
		} else {
			if (p->items[i].type == W_CSSIdent) {
				range = SX_Strdup(p->items[i].text);
				i++;
				while (i < p->count && p->items[i].type == W_CSSWhitespace)
					i++;
			}
			if (i >= p->count || p->items[i].type != W_CSSPercentage || p->items[i].number < 0
			    || p->items[i].number > 100) {
				SX_Free(range);
				return 0;
			}
			offset = p->items[i].number / 100;
		}
		i++;
		k->offsets = SX_Realloc(k->offsets, sizeof(double) * (size_t)(k->offsetCount + 1));
		k->ranges = SX_Realloc(k->ranges, sizeof(char *) * (size_t)(k->offsetCount + 1));
		k->offsets[k->offsetCount] = offset;
		k->ranges[k->offsetCount] = range;
		k->offsetCount++;
		while (i < p->count && p->items[i].type == W_CSSWhitespace)
			i++;
		if (i == p->count)
			return 1;
		if (p->items[i].type != W_CSSComma)
			return 0;
		i++;
	}
}

static void readKeyframes(Sheet *s, const W_CSSRule *rule, int layer)
{
	char *name = preludeName(&rule->prelude);
	W_CSSItemList items = { 0 };
	W_CSSAtRuleBlock *b;

	/* <keyframes-name>: a <custom-ident> (not "none" nor a CSS-wide keyword) or a <string> */
	if (name == NULL || (onlyValue(&rule->prelude)->type == W_CSSIdent
			     && (sameName(name, "none") || wideKeyword(&rule->prelude) != KeywordNone))) {
		SX_Free(name);
		return;
	}
	b = newBlock(s, "keyframes", name, layer);
	items = *blockContents(s, &rule->block, &items);
	for (int i = 0; i < items.count; i++) {
		W_CSSKeyframe k;
		W_CSSItemList declarations = { 0 };

		if (items.items[i].type != W_CSSItemRule || items.items[i].rule.type != W_CSSQualifiedRule)
			continue;
		memset(&k, 0, sizeof(k));
		if (!readKeyframeSelectors(&items.items[i].rule.prelude, &k)) {
			W_FreeCSSKeyframe(&k);
			continue;
		}
		declarations = *blockContents(s, &items.items[i].rule.block, &declarations);
		for (int j = 0; j < declarations.count; j++)
			if (declarations.items[j].type == W_CSSItemDeclaration)
				addKeyframeDeclaration(&k, &declarations.items[j].declaration);
		blockDone(s, &declarations);
		b->keyframes = SX_Realloc(b->keyframes, sizeof(W_CSSKeyframe) * (size_t)(b->keyframeCount + 1));
		b->keyframes[b->keyframeCount++] = k;
	}
	blockDone(s, &items);
}

/* an at-rule of descriptors (@font-face, @counter-style, @font-palette-values, @position-try, @view-transition...):
 * those valid for it kept, the later of a name winning */
static void readDescriptors(Sheet *s, const W_CSSRule *rule, int layer)
{
	W_CSSItemList items = { 0 };
	W_CSSAtRuleBlock *b;
	int properties = sameName(rule->name, "position-try");	/* its descriptors are properties */
	char *lower = SX_Strdup(rule->name);

	for (char *k = lower; *k; k++)
		*k = (char)lowerASCII((unsigned char)*k);
	b = newBlock(s, lower, preludeName(&rule->prelude), layer);
	SX_Free(lower);
	items = *blockContents(s, &rule->block, &items);
	for (int i = 0; i < items.count; i++) {
		const W_CSSDeclaration *d = &items.items[i].declaration;
		int valid;

		if (items.items[i].type != W_CSSItemDeclaration)
			continue;
		valid = properties ? W_CSSPropertyValueValidity(d->name, &d->value) != W_CSSValueInvalid
				   : W_CSSDescriptorValueValid(b->atRule, d->name, &d->value);
		if (!valid)
			continue;
		for (int k = 0; k < b->count; k++) {
			if (sameName(b->descriptors[k].name, d->name)) {
				W_FreeCSSValues(&b->descriptors[k].value);
				copyList(&b->descriptors[k].value, &d->value);
				valid = 0;
			}
		}
		if (valid)
			addValue(&b->descriptors, &b->count, d->name, &d->value, 1);
	}
	/* their url()s (a @font-face's src) resolved against the sheet, as the declarations' are */
	if (s->c->readingBase)
		for (int k = 0; k < b->count; k++)
			relativeURLs(&b->descriptors[k].value, s->c->readingBase, 1);
	blockDone(s, &items);
}

static void readItems(Sheet *s, const W_CSSItem *items, int count, const Context *x, int depth)
{
	int ruleIndex = -1;	/* the rule of the declarations read last, one after the other */

	for (int i = 0; i < count; i++) {
		const W_CSSItem *item = &items[i];

		if (item->type == W_CSSItemDeclaration) {
			/* declarations go to the style rule they are in (Nesting 3.2: those after a nested rule are a
			 * rule of their own), or to the @page; at the top of a sheet there is none */
			if (x->parent == NULL && x->page == NULL)
				continue;
			if (ruleIndex < 0) {
				Rule *r = x->page ? newPageRule(s->c, x->page, NULL, s->origin, x->layer)
						  : newRule(s->c, x->parent, s->origin, x->layer);

				r->starting = x->starting;
				r->scope = x->scope;
				r->container = x->container;
				ruleIndex = x->page ? s->c->pageRuleCount - 1 : s->c->ruleCount - 1;
			}
			addDeclaration(s->c, x->page ? &s->c->pageRules[ruleIndex] : &s->c->rules[ruleIndex],
				       &item->declaration);
			continue;
		}
		if (item->type != W_CSSItemRule)
			continue;
		ruleIndex = -1;
		if (x->page) {
			/* in @page: the margin rules */
			for (size_t m = 0; m < COUNT(marginNames); m++)
				if (isAtRule(item, marginNames[m]) && item->rule.hasBlock)
					readMargin(s, &item->rule, marginNames[m], x);
			continue;
		}
		if (item->rule.type == W_CSSQualifiedRule) {
			readStyleRule(s, &item->rule, x, depth);
		} else if (!item->rule.hasBlock) {
			if (isAtRule(item, "layer") && x->parent == NULL) {
				/* a statement: the names, in their order */
				int k = 0;

				while (k < item->rule.prelude.count) {
					if (readLayerName(s->c, x->layer, &item->rule.prelude, &k) < 0)
						break;
					while (k < item->rule.prelude.count
					       && (item->rule.prelude.items[k].type == W_CSSWhitespace
						   || item->rule.prelude.items[k].type == W_CSSComma))
						k++;
				}
			} else if (isAtRule(item, "import") && x->parent == NULL && depth == 0) {
				readImport(s, &item->rule, x->layer);
			} else if (isAtRule(item, "namespace") && x->parent == NULL && depth == 0) {
				readNamespace(s, &item->rule);
			}
		} else if (isAtRule(item, "media")) {
			if (W_CSSMediaListMatches(&item->rule.prelude, &s->c->options.media))
				readBlock(s, &item->rule, x, depth);
		} else if (isAtRule(item, "supports")) {
			if (W_CSSSupports(&item->rule.prelude))
				readBlock(s, &item->rule, x, depth);
		} else if (isAtRule(item, "layer")) {
			/* one name, or none: an anonymous layer */
			Context inner = *x;
			int k = 0;

			if (blank(&item->rule.prelude)) {
				inner.layer = addLayer(s->c, x->layer, NULL, 0);
			} else {
				inner.layer = readLayerName(s->c, x->layer, &item->rule.prelude, &k);
				while (k < item->rule.prelude.count && item->rule.prelude.items[k].type == W_CSSWhitespace)
					k++;
				if (k != item->rule.prelude.count)
					inner.layer = -1;
			}
			if (inner.layer >= 0)
				readBlock(s, &item->rule, &inner, depth);
		} else if (isAtRule(item, "starting-style")) {
			Context inner = *x;

			inner.starting = 1;
			readBlock(s, &item->rule, &inner, depth);
		} else if (isAtRule(item, "scope")) {
			readScope(s, &item->rule, x, depth);
		} else if (isAtRule(item, "container")) {
			readContainer(s, &item->rule, x, depth);
		} else if (x->parent == NULL && x->scope == NULL) {
			/* the at-rules of the top (or of a group rule there) */
			if (isAtRule(item, "property"))
				readProperty(s, &item->rule);
			else if (isAtRule(item, "page"))
				readPage(s, &item->rule, x, depth);
			else if (isAtRule(item, "keyframes"))
				readKeyframes(s, &item->rule, x->layer);
			else if (isAtRule(item, "font-face") || isAtRule(item, "counter-style")
				 || isAtRule(item, "font-palette-values") || isAtRule(item, "position-try")
				 || isAtRule(item, "view-transition") || isAtRule(item, "font-feature-values"))
				readDescriptors(s, &item->rule, x->layer);
		}
	}
}

static void readSheet(W_CSSCascade *c, W_CSSOrigin origin, const char *text, const char *url,
		      const W_DomNode *owner, int layer, int depth)
{
	/* its syntax: the style cache's when there is one (parsed the first time this text is read), else parsed here */
	CachedSheet *cached = c->options.cache ? cachedSheet(c->options.cache, text, url) : NULL;
	W_CSSSource *source = cached ? cached->source : W_NewCSSSource(text, strlen(text));
	W_CSSItemList items = { 0 };
	Context x;
	Sheet s;
	const char *savedBase;
	int savedCached = c->readingCached;

	memset(&s, 0, sizeof(s));
	memset(&x, 0, sizeof(x));
	s.c = c;
	s.source = source;
	s.origin = origin;
	s.url = url;
	savedBase = c->readingBase;
	c->readingBase = url;
	s.owner = owner;
	s.cached = cached != NULL;
	c->readingCached = s.cached;
	s.depth = depth;
	x.layer = layer;
	if (cached)
		items = cached->items;
	else
		W_ParseCSSStylesheet(source, &items);
	/* @import and @namespace count only before the other rules (@charset and @layer statements aside) */
	{
		int i = 0;

		for (; i < items.count; i++) {
			const W_CSSItem *item = &items.items[i];

			if (isAtRule(item, "charset") || (isAtRule(item, "layer") && !item->rule.hasBlock))
				continue;
			if (!isAtRule(item, "import"))
				break;
		}
		for (int k = 0; k < items.count; k++) {
			const W_CSSItem *item = &items.items[k];

			if (k >= i && isAtRule(item, "import"))
				continue;
			if (isAtRule(item, "namespace")) {
				/* only among the first rules: after @import, before the others */
				int before = 1;

				for (int j = 0; j < k; j++)
					if (items.items[j].type == W_CSSItemRule && !isAtRule(&items.items[j], "import")
					    && !isAtRule(&items.items[j], "namespace")
					    && !isAtRule(&items.items[j], "charset")
					    && !(isAtRule(&items.items[j], "layer") && !items.items[j].rule.hasBlock))
						before = 0;
				if (!before)
					continue;
			}
			readItems(&s, item, 1, &x, 0);
		}
	}
	if (!cached) {
		W_FreeCSSItems(&items);
		W_FreeCSSSource(source);
	}
	SX_Free(s.defaultNamespace);
	for (int i = 0; i < s.prefixCount; i++) {
		SX_Free((char *)s.prefixes[i].prefix);
		SX_Free((char *)s.prefixes[i].uri);
	}
	SX_Free(s.prefixes);
	c->readingBase = savedBase;
	c->readingCached = savedCached;
}

void W_CSSCascadeAddText(W_CSSCascade *c, W_CSSOrigin origin, const char *text, const char *url)
{
	readSheet(c, origin, text, url, NULL, (int)origin, 0);
}

/* the text of an element's children */
static char *childText(const W_DomNode *element)
{
	size_t n = 0;
	char *text;

	for (const W_DomNode *k = element->first; k; k = k->next)
		if (k->type == W_DomText)
			n += k->length;
	text = SX_Alloc(n + 1);
	n = 0;
	for (const W_DomNode *k = element->first; k; k = k->next) {
		if (k->type == W_DomText) {
			memcpy(text + n, k->data, k->length);
			n += k->length;
		}
	}
	text[n] = 0;
	return text;
}

/* a token of a space-separated attribute, ASCII case-insensitively */
static int hasToken(const char *list, const char *token)
{
	size_t n = strlen(token);

	while (list && *list) {
		size_t k = 0;

		while (*list == ' ' || *list == '\t' || *list == '\n' || *list == '\f' || *list == '\r')
			list++;
		while (list[k] && list[k] != ' ' && list[k] != '\t' && list[k] != '\n' && list[k] != '\f'
		       && list[k] != '\r')
			k++;
		if (k == n) {
			size_t i = 0;

			while (i < n && lowerASCII((unsigned char)list[i]) == token[i])
				i++;
			if (i == n)
				return 1;
		}
		list += k;
	}
	return 0;
}

static int mediaApplies(W_CSSCascade *c, const W_DomNode *element)
{
	const char *media = W_DomAttributeValue(element, "media");

	return media == NULL || W_CSSMediaTextMatches(media, &c->options.media);
}

void W_CSSCascadeAddDocument(W_CSSCascade *c, const W_DomNode *document, const char *base)
{
	/* the document may have changed since its match context was made */
	c->contextRoot = NULL;
	SX_Free(c->base);
	c->base = W_DocumentBaseURL(document, base);
	base = c->base;
	for (const W_DomNode *n = document; n;) {
		if (n->type == W_DomElement && W_DomIsHTML(n, "style") && mediaApplies(c, n)) {
			const char *type = W_DomAttributeValue(n, "type");

			if (type == NULL || *type == 0 || sameName(type, "text/css")) {
				char *text = childText(n);

				readSheet(c, W_CSSOriginAuthor, text, base, n, W_CSSOriginAuthor, 0);
				SX_Free(text);
			}
		} else if (n->type == W_DomElement && W_DomIsHTML(n, "link")
			   && hasToken(W_DomAttributeValue(n, "rel"), "stylesheet")
			   && !hasToken(W_DomAttributeValue(n, "rel"), "alternate") && mediaApplies(c, n)
			   && W_DomAttributeValue(n, "href")) {
			char *url = W_ResolveURL(base, W_DomAttributeValue(n, "href"));
			char *text = loadSheet(c, url);

			if (text)
				W_CSSCascadeAddText(c, W_CSSOriginAuthor, text, url);
			SX_Free(url);
			SX_Free(text);
		}
		if (n->first && !(n->type == W_DomElement && (W_DomIsHTML(n, "template")))) {
			n = n->first;
			continue;
		}
		while (n && n != document && !n->next)
			n = n->parent;
		if (n == NULL || n == document)
			break;
		n = n->next;
	}
}

void W_CSSCascadeAddHTMLStyle(W_CSSCascade *c, const W_DomNode *document)
{
	int quirks = document && document->mode == W_DomQuirks;

	c->html = 1;
	c->quirks = quirks;
	for (int i = 0; i < W_HTMLStyleSheetCount; i++) {
		const W_HTMLStyleSheet *sheet = &W_HTMLStyleSheets[i];
		int first = c->ruleCount, hint = sheet->condition == W_HTMLStyleHint;

		if ((sheet->condition == W_HTMLStyleQuirks && !quirks)
		    || (sheet->condition == W_HTMLStyleHTMLDocument && (document == NULL || document->xml))
		    || (sheet->condition == W_HTMLStyleISO88598
			&& (document == NULL || document->encoding == NULL || !sameName(document->encoding, "ISO-8859-8")))
		    || sheet->condition == W_HTMLStyleWidget)
			continue;
		readSheet(c, hint ? W_CSSOriginAuthor : W_CSSOriginUserAgent, W_HTMLStyleText + sheet->offset, NULL, NULL,
			  hint ? HINT_LAYER : W_CSSOriginUserAgent, 0);
		for (int k = first; k < c->ruleCount; k++) {
			c->rules[k].hint = hint;
			c->rules[k].condition = sheet->flags;
		}
	}
}

/* ------------------------------------------------------------------ */
/* The rules by what their subjects ask                               */
/* ------------------------------------------------------------------ */

/*
 * Each rule is in the buckets of its selectors' subject compounds: of the
 * id it asks, else of a class, else of the tag; a compound that asks none
 * of these (or "&") puts the rule in the bucket of all. Keys are in
 * ASCII lowercase: matching itself tells the rest (quirks, XML).
 */
typedef struct {
	char *key;		/* "#id", ".class", "tag" */
	int *rules;
	int count, capacity;
} Bucket;

struct Index {
	Bucket *buckets;	/* open addressing; size a power of two */
	int size, used;
	int *all;		/* the rules of no bucket */
	int allCount, allCapacity;
	int indexed;		/* the rules indexed so far */
	unsigned *seen;		/* a rule's last matching: each is matched once per element */
	unsigned *pseudos;	/* the pseudo-elements a rule's selectors name, one bit each */
	unsigned stamp;
};

static unsigned hashKey(const char *s)
{
	unsigned h = 2166136261u;

	while (*s)
		h = (h ^ (unsigned char)lowerASCII((unsigned char)*s++)) * 16777619u;
	return h;
}

static char *keyOf(char prefix, const char *name)
{
	size_t n = strlen(name);
	char *key = SX_Alloc(n + 2), *k = key;

	if (prefix)
		*k++ = prefix;
	for (size_t i = 0; i <= n; i++)
		k[i] = (char)lowerASCII((unsigned char)name[i]);
	return key;
}

static void addTo(int **list, int *count, int *capacity, int rule)
{
	if (*count && (*list)[*count - 1] == rule)
		return;
	if (*count == *capacity) {
		*capacity = *capacity ? *capacity * 2 : 8;
		*list = SX_Realloc(*list, sizeof(int) * (size_t)*capacity);
	}
	(*list)[(*count)++] = rule;
}

static Bucket *findBucket(struct Index *x, const char *key, int create)
{
	unsigned h;

	if (x->size == 0 && !create)
		return NULL;
	if (create && (x->used + 1) * 2 > x->size) {
		Bucket *old = x->buckets;
		int oldSize = x->size;

		x->size = x->size ? x->size * 2 : 64;
		x->buckets = SX_Alloc(sizeof(Bucket) * (size_t)x->size);
		for (int i = 0; i < oldSize; i++) {
			if (old[i].key == NULL)
				continue;
			h = hashKey(old[i].key) & (unsigned)(x->size - 1);
			while (x->buckets[h].key)
				h = (h + 1) & (unsigned)(x->size - 1);
			x->buckets[h] = old[i];
		}
		SX_Free(old);
	}
	h = hashKey(key) & (unsigned)(x->size - 1);
	while (x->buckets[h].key) {
		if (strcmp(x->buckets[h].key, key) == 0)
			return &x->buckets[h];
		h = (h + 1) & (unsigned)(x->size - 1);
	}
	if (!create)
		return NULL;
	x->buckets[h].key = SX_Strdup(key);
	x->used++;
	return &x->buckets[h];
}

static void indexRule(struct Index *x, const Rule *r, int rule)
{
	for (int k = 0; k < r->selectors->count; k++) {
		const W_CSSSelector *sel = &r->selectors->selectors[k];
		const W_CSSCompound *subject = sel->count ? &sel->compounds[0] : NULL;
		const W_CSSSimpleSelector *best = NULL;

		for (int i = 0; subject && i < subject->count; i++) {
			const W_CSSSimpleSelector *s = &subject->simple[i];

			if (s->type == W_CSSIDSelector)
				best = s;
			else if (s->type == W_CSSClassSelector && (best == NULL || best->type == W_CSSTypeSelector))
				best = s;
			else if (s->type == W_CSSTypeSelector && best == NULL)
				best = s;
		}
		if (best == NULL) {
			addTo(&x->all, &x->allCount, &x->allCapacity, rule);
		} else {
			char *key = keyOf(best->type == W_CSSIDSelector ? '#' : best->type == W_CSSClassSelector ? '.' : 0,
					  best->name);
			Bucket *b = findBucket(x, key, 1);

			addTo(&b->rules, &b->count, &b->capacity, rule);
			SX_Free(key);
		}
	}
}

/*
 * The pseudo-element of the element a selector styles (W_CSSNoPseudoElement
 * the element itself); -1 for a pseudo-element of a pseudo-element
 * (::before::marker), which is none of the styles computed here
 */
static int styledPseudo(const W_CSSSelector *selector)
{
	return selector->pseudoElementCount > 1 ? -1 : (int)W_CSSSelectorPseudoElement(selector);
}

static void updateIndex(W_CSSCascade *c)
{
	struct Index *x = c->index;

	if (x == NULL)
		x = c->index = SX_Alloc(sizeof(struct Index));
	if (x->indexed == c->ruleCount)
		return;
	x->seen = SX_Realloc(x->seen, sizeof(unsigned) * (size_t)c->ruleCount);
	x->pseudos = SX_Realloc(x->pseudos, sizeof(unsigned) * (size_t)c->ruleCount);
	for (int i = x->indexed; i < c->ruleCount; i++) {
		x->seen[i] = 0;
		x->pseudos[i] = 0;
		for (int k = 0; c->rules[i].selectors && k < c->rules[i].selectors->count; k++)
			if (styledPseudo(&c->rules[i].selectors->selectors[k]) >= 0)
				x->pseudos[i] |= 1u << styledPseudo(&c->rules[i].selectors->selectors[k]);
		indexRule(x, &c->rules[i], i);
	}
	x->indexed = c->ruleCount;
}

static void freeIndex(struct Index *x)
{
	if (x == NULL)
		return;
	for (int i = 0; i < x->size; i++) {
		SX_Free(x->buckets[i].key);
		SX_Free(x->buckets[i].rules);
	}
	SX_Free(x->buckets);
	SX_Free(x->all);
	SX_Free(x->seen);
	SX_Free(x->pseudos);
	SX_Free(x);
}

/* the rules the element may match: fn(rule) for each, once */
static void candidateRules(W_CSSCascade *c, const W_DomNode *element, void (*fn)(void *data, int rule), void *data)
{
	struct Index *x = c->index;
	const char *id = W_DomAttributeValue(element, "id"), *classes = W_DomAttributeValue(element, "class");
	Bucket *b;
	char *key;

	if (++x->stamp == 0) {
		memset(x->seen, 0, sizeof(unsigned) * (size_t)x->indexed);
		x->stamp = 1;
	}
#define VISIT(list, count) \
	for (int i_ = 0; i_ < (count); i_++) \
		if (x->seen[(list)[i_]] != x->stamp) { \
			x->seen[(list)[i_]] = x->stamp; \
			fn(data, (list)[i_]); \
		}
	VISIT(x->all, x->allCount);
	if (id && *id) {
		key = keyOf('#', id);
		if ((b = findBucket(x, key, 0)) != NULL)
			VISIT(b->rules, b->count);
		SX_Free(key);
	}
	while (classes && *classes) {
		size_t n = 0;

		while (*classes == ' ' || *classes == '\t' || *classes == '\n' || *classes == '\f' || *classes == '\r')
			classes++;
		while (classes[n] && classes[n] != ' ' && classes[n] != '\t' && classes[n] != '\n'
		       && classes[n] != '\f' && classes[n] != '\r')
			n++;
		if (n) {
			char *name = SX_Strndup(classes, n);

			key = keyOf('.', name);
			if ((b = findBucket(x, key, 0)) != NULL)
				VISIT(b->rules, b->count);
			SX_Free(key);
			SX_Free(name);
		}
		classes += n;
	}
	if (element->name) {
		key = keyOf(0, element->name);
		if ((b = findBucket(x, key, 0)) != NULL)
			VISIT(b->rules, b->count);
		SX_Free(key);
	}
#undef VISIT
}

typedef struct {
	const unsigned *pseudos;
	unsigned bit;
	int found;
} PseudoWork;

static void namesPseudo(void *data, int rule)
{
	PseudoWork *pw = data;

	if (pw->pseudos[rule] & pw->bit)
		pw->found = 1;
}

int W_CSSCascadeMayMatchPseudo(W_CSSCascade *cascade, const W_DomNode *element, W_CSSPseudoElement pseudo)
{
	PseudoWork pw;

	updateIndex(cascade);
	pw.pseudos = cascade->index->pseudos;
	pw.bit = 1u << pseudo;
	pw.found = 0;
	candidateRules(cascade, element, namesPseudo, &pw);
	return pw.found;
}

/* ------------------------------------------------------------------ */
/* Sorting (Cascade 5, 6.1)                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	const Declaration *d;
	int precedence;		/* origin and importance */
	int attached;		/* of the style attribute */
	int layer;		/* rank; reversed for !important */
	unsigned specificity;
	int proximity;		/* hops from the @scope root: fewer is higher; INT_MAX none */
	int origin, layerIndex;
} Entry;

static int compareEntries(const void *a, const void *b)
{
	const Entry *x = a, *y = b;

	if (x->precedence != y->precedence)
		return x->precedence < y->precedence ? -1 : 1;
	if (x->attached != y->attached)
		return x->attached < y->attached ? -1 : 1;
	if (x->layer != y->layer)
		return x->layer < y->layer ? -1 : 1;
	if (x->specificity != y->specificity)
		return x->specificity < y->specificity ? -1 : 1;
	if (x->proximity != y->proximity)
		return x->proximity > y->proximity ? -1 : 1;
	return x->d->order < y->d->order ? -1 : x->d->order > y->d->order;
}

typedef struct {
	Entry *items;
	int count, capacity;
} Entries;

static void addEntries(W_CSSCascade *c, Entries *e, const Rule *r, unsigned specificity, int proximity,
		       int attached)
{
	for (int i = 0; i < r->count; i++) {
		const Declaration *d = &r->declarations[i];
		Entry *x;

		if (e->count == e->capacity) {
			e->capacity = e->capacity ? e->capacity * 2 : 64;
			e->items = SX_Realloc(e->items, sizeof(Entry) * (size_t)e->capacity);
		}
		x = &e->items[e->count++];
		x->d = d;
		/* normal: user agent, user, author; important: author, user, user agent */
		x->precedence = d->important ? 5 - (int)r->origin : (int)r->origin;
		x->attached = attached;
		x->layer = d->important ? -c->layers[r->layer].rank : c->layers[r->layer].rank;
		x->specificity = specificity;
		x->proximity = proximity;
		x->origin = (int)r->origin;
		x->layerIndex = r->layer;
	}
}

/* ------------------------------------------------------------------ */
/* Computing a style                                                  */
/* ------------------------------------------------------------------ */

static void addCandidate(Candidates *c, int entry)
{
	if (c->count == c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : 4;
		c->entries = SX_Realloc(c->entries, sizeof(int) * (size_t)c->capacity);
	}
	c->entries[c->count++] = entry;
}

/* compute's lists: each property's entries, and the properties given any, once each */
struct Scratch {
	Candidates *byProperty;
	int *touched;
	int touchedCount;
	char *isTouched;
};

static struct Scratch *newScratch(void)
{
	struct Scratch *s = SX_Alloc(sizeof(struct Scratch));

	s->byProperty = SX_Alloc(sizeof(Candidates) * (size_t)W_CSSPropertyCount);
	s->touched = SX_Alloc(sizeof(int) * (size_t)W_CSSPropertyCount);
	s->isTouched = SX_Alloc((size_t)W_CSSPropertyCount);
	return s;
}

static void freeScratch(struct Scratch *s)
{
	if (s == NULL)
		return;
	for (int p = 0; p < W_CSSPropertyCount; p++)
		SX_Free(s->byProperty[p].entries);
	SX_Free(s->byProperty);
	SX_Free(s->touched);
	SX_Free(s->isTouched);
	SX_Free(s);
}

static void touch(struct Scratch *s, int property)
{
	if (!s->isTouched[property]) {
		s->isTouched[property] = 1;
		s->touched[s->touchedCount++] = property;
	}
}

/* emptied for the next element, the lists' room kept */
static void emptyScratch(struct Scratch *s)
{
	for (int i = 0; i < s->touchedCount; i++) {
		s->byProperty[s->touched[i]].count = 0;
		s->isTouched[s->touched[i]] = 0;
	}
	s->touchedCount = 0;
}

/* the entry that wins, "revert" and "revert-layer" rolled back (7.3.4, 7.3.5): -1 none (or rolled back to none) */
static int winner(const Entries *e, const Candidates *c)
{
	int skipOrigin = -1, skipPrecedence = -1, skipLayer = -1, skipAttached = -1;

	for (int i = 0; i < c->count; i++) {
		const Entry *x = &e->items[c->entries[i]];
		Keyword k;

		if (x->origin == skipOrigin)
			continue;
		if (x->precedence == skipPrecedence && x->layerIndex == skipLayer && x->attached == skipAttached)
			continue;
		k = x->d->pending ? KeywordNone : wideKeyword(&x->d->value);
		if (k == KeywordRevert) {
			skipOrigin = x->origin;
			continue;
		}
		if (k == KeywordRevertLayer) {
			skipPrecedence = x->precedence;
			skipLayer = x->layerIndex;
			skipAttached = x->attached;
			continue;
		}
		return c->entries[i];
	}
	return -1;
}

typedef struct {
	W_CSSCascade *c;
	W_CSSStyle *style;
	const W_CSSStyle *parent;
	const W_DomNode *element;
	/* the custom properties the cascade gave the element: their value before substitution, and how far their
	 * working out got (0 not yet, 1 being worked out: a cycle, 2 done) */
	const W_CSSValueList **declared;
	char *state;
	int *stack;		/* those being worked out, in the order they were begun */
	int stackCount;
} Work;

static const Registration *registration(const W_CSSCascade *c, const char *name)
{
	for (int i = 0; i < c->registrationCount; i++)
		if (strcmp(c->registrations[i].name, name) == 0)
			return &c->registrations[i];
	return NULL;
}

/* a custom property of a style by name: a binary search in its sorted part, then the rest one by one; -1 none */
static int findCustom(const W_CSSStyle *s, const char *name)
{
	int lo = 0, hi = s->customSorted - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2, order = strcmp(s->customs[mid].name, name);

		if (order == 0)
			return mid;
		if (order < 0)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	for (int i = s->customSorted; i < s->customCount; i++)
		if (strcmp(s->customs[i].name, name) == 0)
			return i;
	return -1;
}

static int byCustomName(const void *a, const void *b)
{
	return strcmp(((const Custom *)a)->name, ((const Custom *)b)->name);
}

static const W_CSSValueList *inheritedCustom(const Work *w, const char *name)
{
	const Registration *r = registration(w->c, name);
	int i;

	if (r && !r->inherits)
		return r->hasInitial ? &r->initial : NULL;
	if (w->parent && (i = findCustom(w->parent, name)) >= 0)
		return w->parent->customs[i].value;
	return r && r->hasInitial ? &r->initial : NULL;
}

static int resolveCustom(Work *w, int index);

/* the value of var(--name) at the element, NULL when it is the guaranteed-invalid value (or a cycle) */
static const W_CSSValueList *customValue(Work *w, const char *name)
{
	int i = findCustom(w->style, name);

	if (i < 0)
		return inheritedCustom(w, name);
	if (w->state && !resolveCustom(w, i))
		return NULL;
	return w->style->customs[i].value;
}

typedef struct {
	Work *w;
	int total;		/* values made: past MAX_SUBSTITUTED_VALUES the value is invalid */
	int depth;
} Substitution;

static int substitute(Substitution *s, const W_CSSValueList *in, W_CSSValueList *out);

/* the arguments of a substitution function: before its first comma, and after it (NULL: no comma) */
static void splitArguments(const W_CSSValueList *args, W_CSSValueList *first, W_CSSValueList *rest, int *hasRest)
{
	int i = 0;

	while (i < args->count && args->items[i].type != W_CSSComma)
		i++;
	first->items = args->items;
	first->count = i;
	first->capacity = 0;
	*hasRest = i < args->count;
	rest->items = *hasRest ? args->items + i + 1 : NULL;
	rest->count = *hasRest ? args->count - i - 1 : 0;
	rest->capacity = 0;
}

static int appendSubstituted(Substitution *s, const W_CSSValueList *value, W_CSSValueList *out)
{
	W_CSSValueList trimmed = *value;

	/* the whitespace around what is substituted left out */
	while (trimmed.count && trimmed.items[0].type == W_CSSWhitespace) {
		trimmed.items++;
		trimmed.count--;
	}
	while (trimmed.count && trimmed.items[trimmed.count - 1].type == W_CSSWhitespace)
		trimmed.count--;
	value = &trimmed;
	s->depth++;
	if (s->depth > MAX_SUBSTITUTION_DEPTH) {
		s->depth--;
		return 0;
	}
	{
		int ok = substitute(s, value, out);

		s->depth--;
		return ok;
	}
}

/* var(), env(), attr() at v: what it gives appended to out; 0: invalid at computed-value time */
static int substituteFunction(Substitution *s, const W_CSSValue *v, W_CSSValueList *out)
{
	W_CSSValueList first, rest;
	const W_CSSValue *name;
	int hasRest;

	splitArguments(&v->values, &first, &rest, &hasRest);
	name = onlyValue(&first);
	if (sameName(v->text, "var")) {
		const W_CSSValueList *value;

		if (name == NULL || name->type != W_CSSIdent || strncmp(name->text, "--", 2) != 0)
			return 0;
		value = customValue(s->w, name->text);
		if (value)
			return appendSubstituted(s, value, out);
		return hasRest && appendSubstituted(s, &rest, out);
	}
	if (sameName(v->text, "env")) {
		const char *text;

		if (name == NULL || name->type != W_CSSIdent)
			return 0;
		text = s->w->c->options.environment ? s->w->c->options.environment(s->w->c->options.data, name->text)
						     : NULL;
		if (text) {
			W_CSSValueList value;
			int ok;

			parseText(text, &value);
			ok = appendSubstituted(s, &value, out);
			W_FreeCSSValues(&value);
			return ok;
		}
		return hasRest && appendSubstituted(s, &rest, out);
	}
	if (sameName(v->text, "attr")) {
		/* attr(<attr-name> <attr-type>?, <declaration-value>?) (Values 5, 7.7) */
		const W_CSSValue *parts[3];
		const char *value;
		int n = 0;

		for (int i = 0; i < first.count && n < 3; i++)
			if (first.items[i].type != W_CSSWhitespace)
				parts[n++] = &first.items[i];
		if (n < 1 || n > 2 || parts[0]->type != W_CSSIdent || s->w->element == NULL)
			return 0;
		value = W_DomAttributeValue(s->w->element, parts[0]->text);
		if (value) {
			W_CSSValue string;
			W_CSSValueList parsed;
			int ok = 1;

			if (n == 1 || (parts[1]->type == W_CSSIdent && sameName(parts[1]->text, "raw-string"))) {
				/* the attribute as a <string> */
				memset(&string, 0, sizeof(string));
				string.type = W_CSSString;
				string.text = (char *)value;
				push(out, &string);
				return 1;
			}
			parseText(value, &parsed);
			if (parts[1]->type == W_CSSFunction && sameName(parts[1]->text, "type")) {
				char *syntax = W_CSSValuesText(&parts[1]->values);

				ok = W_CSSValueMatchesSyntax(syntax, &parsed) && !holdsSubstitution(&parsed, 0);
				SX_Free(syntax);
			} else if (parts[1]->type == W_CSSIdent || (parts[1]->type == W_CSSDelim && parts[1]->delim == '%')) {
				/* a unit: the attribute a number in it ("number": a number) */
				const W_CSSValue *number = onlyValue(&parsed);

				ok = number && number->type == W_CSSNumber;
				if (ok && !(parts[1]->type == W_CSSIdent && sameName(parts[1]->text, "number"))) {
					W_CSSValue *mutable = (W_CSSValue *)number;

					if (parts[1]->type == W_CSSDelim) {
						mutable->type = W_CSSPercentage;
					} else {
						mutable->type = W_CSSDimension;
						mutable->text = SX_Strdup(parts[1]->text);
					}
				}
			} else {
				ok = 0;
			}
			if (ok) {
				for (int i = 0; i < parsed.count; i++)
					push(out, &parsed.items[i]);
			}
			W_FreeCSSValues(&parsed);
			if (ok)
				return 1;
		}
		return hasRest && appendSubstituted(s, &rest, out);
	}
	return 0;	/* if(), inherit(): not yet */
}

static int substitute(Substitution *s, const W_CSSValueList *in, W_CSSValueList *out)
{
	for (int i = 0; i < in->count; i++) {
		const W_CSSValue *v = &in->items[i];

		if (++s->total > MAX_SUBSTITUTED_VALUES)
			return 0;
		if (isSubstitution(v)) {
			if (!substituteFunction(s, v, out))
				return 0;
			continue;
		}
		if ((v->type == W_CSSFunction || v->type == W_CSSBlock) && holdsSubstitution(&v->values, 0)) {
			W_CSSValue copy = *v;
			W_CSSValueList inner = { 0 };

			if (!substitute(s, &v->values, &inner)) {
				W_FreeCSSValues(&inner);
				return 0;
			}
			copy.values.items = NULL;
			copy.values.count = copy.values.capacity = 0;
			push(out, &copy);
			out->items[out->count - 1].values = inner;
			continue;
		}
		push(out, v);
	}
	return 1;
}

/* a custom property's value worked out: its substitutions made, a cycle (and what refers to one) invalid */
static int resolveCustom(Work *w, int index)
{
	Custom *custom = &w->style->customs[index];
	const W_CSSValueList *declared;
	const Registration *r;
	W_CSSValueList *out;
	Substitution s;

	if (w->state[index] == 2)
		return custom->value != NULL;
	if (w->state[index] == 1 || w->state[index] == 3) {
		/* a cycle: all in it are the guaranteed-invalid value, fallbacks or not (Custom Properties 1, 2.3) */
		int from = w->stackCount;

		while (from > 0 && w->stack[from - 1] != index)
			from--;
		for (int i = from - 1; i >= 0 && i < w->stackCount; i++)
			w->state[w->stack[i]] = 3;
		return 0;
	}
	w->state[index] = 1;
	w->stack[w->stackCount++] = index;
	declared = w->declared[index];
	r = registration(w->c, custom->name);
	if (declared && holdsSubstitution(declared, 0)) {
		out = SX_Alloc(sizeof(W_CSSValueList));
		s.w = w;
		s.total = 0;
		s.depth = 0;
		if (substitute(&s, declared, out) && w->state[index] == 1) {
			custom->value = out;
			custom->owned = 1;
		} else {
			W_FreeCSSValues(out);
			SX_Free(out);
			custom->value = NULL;
		}
	} else {
		custom->value = declared;
	}
	/* registered: the value must match the syntax, else it is the initial value (invalid at computed-value time) */
	if (r && strcmp(r->syntax, "*") != 0 && (custom->value == NULL || !W_CSSValueMatchesSyntax(r->syntax, custom->value))) {
		if (custom->owned) {
			W_FreeCSSValues((W_CSSValueList *)custom->value);
			SX_Free((W_CSSValueList *)custom->value);
			custom->owned = 0;
		}
		custom->value = r->hasInitial ? &r->initial : NULL;
	}
	w->stackCount--;
	if (w->state[index] == 3 && custom->owned) {
		W_FreeCSSValues((W_CSSValueList *)custom->value);
		SX_Free((W_CSSValueList *)custom->value);
		custom->owned = 0;
	}
	if (w->state[index] == 3)
		custom->value = NULL;
	w->state[index] = 2;
	return custom->value != NULL;
}

static const W_CSSValueList *initialOf(W_CSSCascade *c, int property)
{
	if (!c->initialRead[property]) {
		const char *text = W_CSS_STRING(W_CSSProperties[property].initial);

		c->initialRead[property] = 1;
		parseText(text, &c->initial[property]);
		if (W_CSSPropertyValueValidity(W_CSS_STRING(W_CSSProperties[property].name), &c->initial[property])
		    != W_CSSValueValid) {
			/* prose ("depends on user agent"): the keyword kept */
			W_FreeCSSValues(&c->initial[property]);
			parseText("initial", &c->initial[property]);
		}
	}
	return &c->initial[property];
}

/* a property's initial value, already computed when it computes the same for every element (computeValues) */
static const W_CSSValueList *initialValue(W_CSSCascade *c, int property)
{
	const W_CSSValueList *v = initialOf(c, property);

	return c->initialRead[property] == 3 ? &c->initialComputed[property] : v;
}

/* a property set to keyword (or to nothing: KeywordUnset) by defaulting (7) */
static void setDefault(Work *w, int property, Keyword k)
{
	int inherited = W_CSSProperties[property].inherited;

	if (k == KeywordInherit || ((k == KeywordUnset || k == KeywordRevert || k == KeywordRevertLayer) && inherited)) {
		w->style->values[property] = w->parent ? valueOf(w->parent, property) : initialValue(w->c, property);
		return;
	}
	w->style->values[property] = initialValue(w->c, property);
}

/* what every style starts from: each longhand's initial value, the parent's for the inherited ones */
static void prepare(W_CSSCascade *c)
{
	if (c->defaults)
		return;
	c->defaults = SX_Alloc(sizeof(W_CSSValueList *) * (size_t)W_CSSPropertyCount);
	c->inherited = SX_Alloc(sizeof(int) * (size_t)W_CSSPropertyCount);
	c->unsettled = SX_Alloc(sizeof(int) * (size_t)W_CSSPropertyCount);
	for (int p = 0; p < W_CSSPropertyCount; p++) {
		if (W_CSSIsShorthand(p) || W_CSSProperties[p].aliasOf)
			continue;
		c->defaults[p] = initialValue(c, p);
		if (W_CSSProperties[p].inherited)
			c->inherited[c->inheritedCount++] = p;
	}
}

/* a pending value substituted: the property's value from it, or unset when it is not valid then */
static void setPending(Work *w, int property, const Declaration *d)
{
	W_CSSValueList *value = SX_Alloc(sizeof(W_CSSValueList));
	Substitution s = { w, 0, 0 };
	Keyword k;

	if (!substitute(&s, &d->value, value)) {
		W_FreeCSSValues(value);
		SX_Free(value);
		setDefault(w, property, KeywordUnset);
		return;
	}
	k = wideKeyword(value);
	if (k != KeywordNone) {
		W_FreeCSSValues(value);
		SX_Free(value);
		setDefault(w, property, k == KeywordInitial ? KeywordInitial : k == KeywordInherit ? KeywordInherit
											     : KeywordUnset);
		return;
	}
	if (d->shorthand >= 0) {
		W_CSSLonghandValue *longhands;
		int n, found = 0;

		if (W_CSSPropertyValueValidity(W_CSS_STRING(W_CSSProperties[d->shorthand].name), value)
			    == W_CSSValueValid
		    && W_CSSExpandShorthand(d->shorthand, value, &longhands, &n)) {
			for (int i = 0; i < n && !found; i++) {
				if (longhands[i].property != property)
					continue;
				W_FreeCSSValues(value);
				*value = longhands[i].value;
				memset(&longhands[i].value, 0, sizeof(W_CSSValueList));
				found = 1;
			}
			W_FreeCSSLonghandValues(longhands, n);
		}
		if (!found) {
			W_FreeCSSValues(value);
			SX_Free(value);
			setDefault(w, property, KeywordUnset);
			return;
		}
		k = wideKeyword(value);
		if (k != KeywordNone) {
			W_FreeCSSValues(value);
			SX_Free(value);
			setDefault(w, property, k == KeywordInitial ? KeywordInitial
					       : k == KeywordInherit ? KeywordInherit : KeywordUnset);
			return;
		}
	} else if (W_CSSPropertyValueValidity(W_CSS_STRING(W_CSSProperties[property].name), value) != W_CSSValueValid) {
		W_FreeCSSValues(value);
		SX_Free(value);
		setDefault(w, property, KeywordUnset);
		return;
	}
	w->style->values[property] = value;
	w->style->owned[property] = 1;
}

/* the declarations of the element's style attribute, read into the style's own rule */
static void readStyleAttribute(W_CSSCascade *c, W_CSSStyle *style, const W_DomNode *element)
{
	const char *text = W_DomAttributeValue(element, "style");
	W_CSSSource *source;
	W_CSSItemList items = { 0 };

	if (text == NULL
	    || !(element->ns == W_DomNamespaceHTML || element->ns == W_DomNamespaceSVG
		 || element->ns == W_DomNamespaceMathML))
		return;
	source = W_NewCSSSource(text, strlen(text));
	W_ParseCSSDeclarationList(source, &items);
	memset(&style->attributeRule, 0, sizeof(Rule));
	style->attributeRule.origin = W_CSSOriginAuthor;
	style->attributeRule.layer = W_CSSOriginAuthor;
	style->hasAttributeRule = 1;
	{
		const char *saved = c->readingBase;

		/* its URLs the document's */
		c->readingBase = c->base;
		for (int i = 0; i < items.count; i++)
			if (items.items[i].type == W_CSSItemDeclaration)
				addDeclaration(c, &style->attributeRule, &items.items[i].declaration);
		c->readingBase = saved;
	}
	W_FreeCSSItems(&items);
	W_FreeCSSSource(source);
}

/* ------------------------------------------------------------------ */
/* Computed values                                                    */
/* ------------------------------------------------------------------ */

static int propertyIndex(const char *name)
{
	return W_CSSPropertyIndex(name);
}

/* the property's value set to one length */
static void setValue(W_CSSStyle *style, int property, W_CSSValueList *value)
{
	if (style->owned[property]) {
		W_FreeCSSValues((W_CSSValueList *)style->values[property]);
		SX_Free((W_CSSValueList *)style->values[property]);
	}
	style->values[property] = value;
	style->owned[property] = 1;
}

static void setNumeric(W_CSSStyle *style, int property, double n, const char *unit)
{
	W_CSSValueList *list = SX_Alloc(sizeof(W_CSSValueList));

	push(list, &(W_CSSValue){ .type = unit ? W_CSSDimension : W_CSSNumber, .number = n == 0 ? 0 : n,
				  .text = (char *)unit, .integer = unit == NULL && n == floor(n) });
	setValue(style, property, list);
}

/* the one ident a value is, NULL when it is not one */
static const char *identOf(const W_CSSValueList *v)
{
	const W_CSSValue *one = v ? onlyValue(v) : NULL;

	return one && one->type == W_CSSIdent ? one->text : NULL;
}

/* the one number a value is, or fallback */
static double numberOf(const W_CSSValueList *v, double fallback)
{
	const W_CSSValue *one = v ? onlyValue(v) : NULL;

	return one && one->type == W_CSSNumber ? one->number : fallback;
}

/* the font size of medium (Fonts 4, 2.5: the user's preferred size) */
static double mediumSize(const W_CSSCascade *c)
{
	return c->options.media.fontSize > 0 ? c->options.media.fontSize : 16;
}

/* font-size (Fonts 4, 2.5): the keywords by the scale of CSS 2 and HTML, the relative ones from the parent's */
static double computeFontSize(W_CSSCascade *c, const W_CSSValueList *v, const W_CSSComputeContext *x, double parent)
{
	static const char *const sizes[] = { "xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large",
					     "xxx-large" };
	static const double scale[] = { 3.0 / 5, 3.0 / 4, 8.0 / 9, 1, 6.0 / 5, 3.0 / 2, 2, 3 };
	const char *ident = identOf(v);
	const W_CSSValue *one = onlyValue(v);
	double px;

	if (ident) {
		for (size_t i = 0; i < COUNT(sizes); i++)
			if (sameName(ident, sizes[i]))
				return mediumSize(c) * scale[i];
		/* larger and smaller: by the ratio between the sizes of the scale, 1.2 (2.5) */
		if (sameName(ident, "larger"))
			return parent * 1.2;
		if (sameName(ident, "smaller"))
			return parent / 1.2;
		return parent;	/* math: the scale of MathML too is the parent's here */
	}
	if (one && W_CSSValueInPx(x, one, &px))
		return px < 0 ? 0 : px;
	return parent;
}

/* font-weight (Fonts 4, 2.2): a number; bolder and lighter by the table of relative weights */
static double computeWeight(const char *ident, double parent)
{
	if (sameName(ident, "normal"))
		return 400;
	if (sameName(ident, "bold"))
		return 700;
	if (sameName(ident, "bolder"))
		return parent < 350 ? 400 : parent < 550 ? 700 : parent < 900 ? 900 : parent;
	if (sameName(ident, "lighter"))
		return parent < 100 ? parent : parent < 550 ? 100 : parent < 750 ? 400 : 700;
	return -1;
}

/* a border width (Backgrounds 3, 3.2): thin, medium, thick; snapped to whole device pixels, at least one */
static double borderWidth(const W_CSSComputeContext *x, const W_CSSValueList *v, double resolution, int *ok)
{
	const char *ident = identOf(v);
	const W_CSSValue *one = onlyValue(v);
	double px;

	*ok = 1;
	if (ident && sameName(ident, "thin"))
		px = 1;
	else if (ident && sameName(ident, "medium"))
		px = 3;
	else if (ident && sameName(ident, "thick"))
		px = 5;
	else if (!(one && W_CSSValueInPx(x, one, &px)))
		return *ok = 0;
	if (px <= 0)
		return 0;
	return px * resolution >= 1 ? floor(px * resolution) / resolution : 1 / resolution;
}

/* which properties take a <color>: 0 not known yet, 1 no, 2 yes */
static char *takesColor;

static int colorProperty(int property)
{
	if (takesColor == NULL)
		takesColor = SX_Alloc((size_t)W_CSSPropertyCount);
	if (takesColor[property] == 0)
		takesColor[property] = W_CSSPropertyTakesType(property, "color") ? 2 : 1;
	return takesColor[property] == 2;
}

/* the size of the nearest container the style's element is in, for the container units: 0 none */
static int containerOf(W_CSSCascade *c, const W_CSSStyle *style, double *width, double *height)
{
	static int typeIndex = -2;

	if (typeIndex == -2)
		typeIndex = propertyIndex("container-type");
	if (typeIndex < 0 || c->options.containerSize == NULL)
		return 0;
	for (const W_CSSStyle *s = style->parent; s; s = s->parent) {
		const char *type = identOf(W_CSSStyleValue(s, typeIndex));

		if (s->element == NULL || (s->parent && s->element == s->parent->element))
			continue;
		if (type && (sameName(type, "size") || sameName(type, "inline-size"))) {
			*width = *height = -1;
			c->options.containerSize(c->options.data, s->element, width, height);
			return *width >= 0 || *height >= 0;
		}
	}
	return 0;
}

/* whether a value computes the same for every element: no relative length, no function */
static int sameEverywhere(const W_CSSValueList *v)
{
	for (int i = 0; i < v->count; i++) {
		const char *canonical;
		double factor;

		if (v->items[i].type == W_CSSFunction
		    || (v->items[i].type == W_CSSBlock && !sameEverywhere(&v->items[i].values))
		    || (v->items[i].type == W_CSSDimension && W_CSSUnitInfo(v->items[i].text, &canonical, &factor) != 1))
			return 0;
	}
	return 1;
}

/* s: the properties the cascade gave entries */
static void computeValues(W_CSSCascade *c, W_CSSStyle *style, const W_CSSStyle *parent, const struct Scratch *s)
{
	static int fontSize = -2, lineHeight, fontWeight, color, writingMode, widths[7], styles[7];
	static signed char *borderSide;	/* by property: its place in widths, -1 none */
	static const char *const widthNames[] = { "border-top-width", "border-right-width", "border-bottom-width",
						  "border-left-width", "outline-width", "column-rule-width" };
	static const char *const styleNames[] = { "border-top-style", "border-right-style", "border-bottom-style",
						  "border-left-style", "outline-style", "column-rule-style" };
	W_CSSComputeContext x;
	double resolution = c->options.media.resolution > 0 ? c->options.media.resolution : 1;
	double parentSize = parent ? parent->fontSize : mediumSize(c), metrics[5];
	int count;

	if (fontSize == -2) {
		fontSize = propertyIndex("font-size");
		lineHeight = propertyIndex("line-height");
		fontWeight = propertyIndex("font-weight");
		color = propertyIndex("color");
		writingMode = propertyIndex("writing-mode");
		for (size_t i = 0; i < COUNT(widthNames); i++) {
			widths[i] = propertyIndex(widthNames[i]);
			styles[i] = propertyIndex(styleNames[i]);
		}
		widths[COUNT(widthNames)] = -1;
		borderSide = SX_Alloc((size_t)W_CSSPropertyCount);
		memset(borderSide, -1, (size_t)W_CSSPropertyCount);
		for (int i = 0; widths[i] >= 0; i++)
			borderSide[widths[i]] = (signed char)i;
	}
	memset(&x, 0, sizeof(x));
	x.viewportWidth = c->options.media.width;
	x.viewportHeight = c->options.media.height;
	if (!containerOf(c, style, &x.containerWidth, &x.containerHeight)) {
		x.containerWidth = x.viewportWidth;
		x.containerHeight = x.viewportHeight;
	}
	if (x.containerWidth < 0)
		x.containerWidth = x.viewportWidth;
	if (x.containerHeight < 0)
		x.containerHeight = x.viewportHeight;
	{
		const char *mode = writingMode >= 0 ? identOf(style->values[writingMode]) : NULL;

		x.vertical = mode && strncmp(mode, "vertical", 8) == 0;
	}
	x.element = style->element;

	/* font-size first, against the parent's (the root's rem against medium) */
	if (parent)
		memcpy(style->rootMetrics, parent->rootMetrics, sizeof(style->rootMetrics));
	x.fontSize = parentSize;
	x.rootFontSize = parent ? parent->rootFontSize : mediumSize(c);
	x.lineHeight = parent ? parent->lineHeight : 1.2 * mediumSize(c);
	x.rootLineHeight = parent ? parent->rootLineHeight : x.lineHeight;
	x.ex = x.ch = parent ? parent->metrics[0] : 0.5;
	x.cap = parent ? parent->metrics[1] : 1;
	x.ch = parent ? parent->metrics[2] : 0.5;
	x.ic = parent ? parent->metrics[3] : 1;
	x.rootEx = parent ? parent->rootMetrics[0] : 0.5;
	x.rootCap = parent ? parent->rootMetrics[1] : 1;
	x.rootCh = parent ? parent->rootMetrics[2] : 0.5;
	x.rootIc = parent ? parent->rootMetrics[3] : 1;
	if (fontSize >= 0) {
		if (parent && style->values[fontSize] == valueOf(parent, fontSize)) {
			style->fontSize = parent->fontSize;
		} else {
			x.percentBasis = parentSize;
			style->fontSize = computeFontSize(c, style->values[fontSize], &x, parentSize);
			x.percentBasis = 0;
			setNumeric(style, fontSize, style->fontSize, "px");
		}
	} else {
		style->fontSize = parentSize;
	}
	style->rootFontSize = parent ? parent->rootFontSize : style->fontSize;
	x.fontSize = style->fontSize;
	x.rootFontSize = style->rootFontSize;

	/* the font's metrics, its other properties known */
	metrics[0] = 0.5;
	metrics[1] = 1;
	metrics[2] = 0.5;
	metrics[3] = 1;
	metrics[4] = 1.2;
	{
		double given[5] = { 0 };

		if (W_CSSFontMetrics(c->fonts, style, given))
			for (int i = 0; i < 5; i++)
				if (given[i] > 0)
					metrics[i] = given[i];
	}
	memcpy(style->metrics, metrics, sizeof(style->metrics));
	if (parent == NULL)
		memcpy(style->rootMetrics, metrics, sizeof(style->rootMetrics));
	x.ex = metrics[0];
	x.cap = metrics[1];
	x.ch = metrics[2];
	x.ic = metrics[3];
	x.rootEx = style->rootMetrics[0];
	x.rootCap = style->rootMetrics[1];
	x.rootCh = style->rootMetrics[2];
	x.rootIc = style->rootMetrics[3];

	/* line-height: normal and numbers kept, the rest in px (CSS 2, 10.8.1; Inline 3) */
	style->lineHeight = metrics[4] * style->fontSize;
	if (lineHeight >= 0) {
		const W_CSSValueList *v = style->values[lineHeight];
		const W_CSSValue *one = onlyValue(v);
		double px;

		if (one && one->type == W_CSSNumber) {
			style->lineHeight = one->number * style->fontSize;
		} else if (one && !(one->type == W_CSSIdent)) {
			x.percentBasis = style->fontSize;
			if (W_CSSValueInPx(&x, one, &px)) {
				style->lineHeight = px;
				if (!(parent && v == valueOf(parent, lineHeight)))
					setNumeric(style, lineHeight, px, "px");
			} else {
				/* a calculation of numbers: a number */
				W_CSSValueList out;

				if (!(parent && v == valueOf(parent, lineHeight)) && W_CSSComputeValues(&x, v, &out)) {
					W_CSSValueList *copy = SX_Alloc(sizeof(W_CSSValueList));

					*copy = out;
					setValue(style, lineHeight, copy);
				}
				style->lineHeight = numberOf(style->values[lineHeight], metrics[4]) * style->fontSize;
			}
			x.percentBasis = 0;
		}
	}
	style->rootLineHeight = parent ? parent->rootLineHeight : style->lineHeight;
	x.lineHeight = style->lineHeight;
	x.rootLineHeight = style->rootLineHeight;

	/* with a parent, only the properties the cascade gave entries and the initial values each element computes again:
	 * the others are the parent's or computed already */
	if (parent && !c->settled) {
		c->unsettledCount = 0;
		for (int p = 0; p < W_CSSPropertyCount; p++)
			if (c->defaults[p] && !W_CSSProperties[p].inherited
			    && (borderSide[p] >= 0 || (c->initialRead[p] != 2 && c->initialRead[p] != 3)))
				c->unsettled[c->unsettledCount++] = p;
		c->settled = 1;
	}
	count = parent ? s->touchedCount + c->unsettledCount : W_CSSPropertyCount;
	for (int i = 0; i < count; i++) {
		int p = !parent ? i : i < s->touchedCount ? s->touched[i] : c->unsettled[i - s->touchedCount];
		const W_CSSValueList *v = style->values[p];
		W_CSSValueList out;

		if (parent && i >= s->touchedCount && s->isTouched[p])
			continue;	/* done among those given entries */
		if (v == NULL || p == fontSize || p == lineHeight || (parent && v == valueOf(parent, p))
		    || v == &c->initialComputed[p])
			continue;	/* a shorthand, done, inherited or an initial value: computed already */
		if (p == fontWeight) {
			const char *ident = identOf(v);
			double weight = ident ? computeWeight(ident, parent ? numberOf(valueOf(parent, p), 400) : 400) : -1;

			if (weight >= 0) {
				setNumeric(style, p, weight, NULL);
				continue;
			}
		}
		if (p == color) {
			const char *ident = identOf(v);

			if (ident && sameName(ident, "currentcolor")) {
				/* currentcolor as the color is the parent's (Color 4, 4.4) */
				style->values[p] = parent ? valueOf(parent, p) : initialOf(c, p);
				continue;
			}
		}
		{
			int border = borderSide[p];

			if (border >= 0) {
				const char *line = styles[border] >= 0 ? identOf(style->values[styles[border]]) : NULL;
				int ok;
				double px = borderWidth(&x, v, resolution, &ok);

				/* none and hidden: zero (outline: none only) */
				if (line && (sameName(line, "none") || (sameName(line, "hidden") && widths[border] != widths[4])))
					px = 0, ok = 1;
				if (ok && px == 0) {
					if (c->zero.count == 0)
						push(&c->zero, &(W_CSSValue){ .type = W_CSSDimension, .text = "px" });
					if (style->owned[p]) {
						W_FreeCSSValues((W_CSSValueList *)style->values[p]);
						SX_Free((W_CSSValueList *)style->values[p]);
						style->owned[p] = 0;
					}
					style->values[p] = &c->zero;
					continue;
				}
				if (ok) {
					setNumeric(style, p, px, "px");
					continue;
				}
			}
		}
		if (v == &c->initial[p] && c->initialRead[p] != 4) {
			/* an initial value the element does not change: computed once */
			if (c->initialRead[p] == 1) {
				x.colors = colorProperty(p);
				if (!sameEverywhere(v))
					c->initialRead[p] = 4;
				else
					c->initialRead[p] = W_CSSComputeValues(&x, v, &c->initialComputed[p]) ? 3 : 2;
				if (c->initialRead[p] == 3)
					c->defaults[p] = &c->initialComputed[p];
				c->settled = 0;
			}
			if (c->initialRead[p] == 3)
				style->values[p] = &c->initialComputed[p];
			if (c->initialRead[p] != 4)
				continue;
		}
		x.colors = colorProperty(p);
		if (W_CSSComputeValues(&x, v, &out)) {
			W_CSSValueList *copy = SX_Alloc(sizeof(W_CSSValueList));

			*copy = out;
			setValue(style, p, copy);
		}
	}

	/* the registered custom properties, by their syntax */
	for (int i = 0; i < style->customCount; i++) {
		const Registration *r = registration(c, style->customs[i].name);
		W_CSSValueList out;
		int j;

		/* only a registered one is computed: looked for in the parent then (inherited as computed there) */
		if (r == NULL || strcmp(r->syntax, "*") == 0 || style->customs[i].value == NULL)
			continue;
		j = parent ? findCustom(parent, style->customs[i].name) : -1;
		if (j >= 0 && parent->customs[j].value == style->customs[i].value)
			continue;
		x.colors = W_CSSSyntaxTakesType(r->syntax, "color");
		if (W_CSSComputeValues(&x, style->customs[i].value, &out)) {
			W_CSSValueList *copy = SX_Alloc(sizeof(W_CSSValueList));

			*copy = out;
			if (style->customs[i].owned) {
				W_FreeCSSValues((W_CSSValueList *)style->customs[i].value);
				SX_Free((W_CSSValueList *)style->customs[i].value);
			}
			style->customs[i].value = copy;
			style->customs[i].owned = 1;
		}
	}
}

typedef struct {
	W_CSSCascade *c;
	Entries *entries;
	const W_DomNode *element;
	const W_CSSMatchContext *context;
	W_CSSPseudoElement pseudo;
	const W_CSSStyle *parent;	/* where the containers are looked for */
	int starting;			/* @starting-style rules count */
} MatchWork;

static const W_DomNode *parentElement(const W_DomNode *n)
{
	return n && n->parent && n->parent->type == W_DomElement ? n->parent : NULL;
}

static int listMatches(const W_CSSSelectorList *list, const W_DomNode *element, const W_CSSMatchContext *context,
		       const W_DomNode *scope)
{
	W_CSSMatchContext inner = *context;

	inner.scope = scope;
	for (int k = 0; k < list->count; k++)
		if (W_CSSSelectorPseudoElement(&list->selectors[k]) == W_CSSNoPseudoElement
		    && W_CSSSelectorMatches(&list->selectors[k], element, &inner))
			return 1;
	return 0;
}

static int isRoot(const Scope *s, const W_DomNode *n, const W_CSSMatchContext *context);

/* whether the element is in a scope of the root: under it (or it), not under a limit (Cascade 6, 2.5.1) */
static int inScopeOf(const Scope *s, const W_DomNode *root, const W_DomNode *element,
		     const W_CSSMatchContext *context)
{
	for (const W_DomNode *n = element; n; n = parentElement(n)) {
		if (s->end && listMatches(s->end, n, context, root))
			return 0;
		if (n == root)
			return 1;
	}
	return 0;
}

/* whether n is a scope root of s: it matches the start (in the outer scope, if any), or is the owner's parent */
static int isRoot(const Scope *s, const W_DomNode *n, const W_CSSMatchContext *context)
{
	if (s->start == NULL)
		return n == parentElement(s->owner);
	if (s->outer == NULL)
		return listMatches(s->start, n, context, context->scope);
	for (const W_DomNode *o = n; o; o = parentElement(o))
		if (isRoot(s->outer, o, context) && inScopeOf(s->outer, o, n, context)
		    && listMatches(s->start, n, context, o))
			return 1;
	return 0;
}

/* ---- @container ---- */

typedef struct {
	MatchWork *mw;
	const W_CSSStyle *container;
} StyleQuery;

static int hasIdent(const W_CSSValueList *v, const char *name)
{
	for (int i = 0; v && i < v->count; i++)
		if (v->items[i].type == W_CSSIdent && (name ? strcmp(v->items[i].text, name) == 0
						       : !sameName(v->items[i].text, "normal")
							       && !sameName(v->items[i].text, "none")))
			return 1;
	return 0;
}

static int sameText(const W_CSSValueList *a, const W_CSSValueList *b)
{
	char *x = a ? W_CSSValuesText(a) : SX_Strdup(""), *y = b ? W_CSSValuesText(b) : SX_Strdup("");
	int same = strcmp(x, y) == 0;

	SX_Free(x);
	SX_Free(y);
	return same;
}

/* style(<name>: <value>) or style(<name>) against the container's style (Containment 3, 6.3) */
static int styleQuery(void *data, const W_CSSValueList *query)
{
	const StyleQuery *q = data;
	int i = 0, colon;
	const char *name;
	const W_CSSValueList *have;
	W_CSSValueList want = { 0 };
	int property = -1, r;

	while (i < query->count && query->items[i].type == W_CSSWhitespace)
		i++;
	if (i >= query->count || query->items[i].type != W_CSSIdent)
		return -1;
	name = query->items[i++].text;
	if (strncmp(name, "--", 2) != 0 && (property = W_CSSPropertyIndex(name)) < 0)
		return -1;
	while (i < query->count && query->items[i].type == W_CSSWhitespace)
		i++;
	colon = i < query->count && query->items[i].type == W_CSSColon;
	if (!colon && i != query->count)
		return -1;
	if (property >= 0 && W_CSSIsShorthand(property))
		return -1;
	have = property >= 0 ? W_CSSStyleValue(q->container, property)
			     : W_CSSStyleCustomProperty(q->container, name);
	if (!colon) {
		/* a property not at its initial value */
		if (property >= 0)
			return !hasIdent(have, "initial") && !sameText(have, initialOf(q->mw->c, property));
		return have != NULL;
	}
	i++;
	while (i < query->count && query->items[i].type == W_CSSWhitespace)
		i++;
	for (int k = i; k < query->count; k++)
		push(&want, &query->items[k]);
	while (want.count && want.items[want.count - 1].type == W_CSSWhitespace)
		W_FreeCSSValue(&want.items[--want.count]);
	r = sameText(have, &want);
	W_FreeCSSValues(&want);
	return r;
}

/* whether a condition asks about more than style(): a size feature, a scroll state... */
static int needsSize(const W_CSSValueList *v)
{
	for (int i = 0; i < v->count; i++) {
		if (v->items[i].type == W_CSSBlock && v->items[i].bracket == W_CSSOpenParen) {
			int inner = 0;

			for (int k = 0; k < v->items[i].values.count; k++)
				if (v->items[i].values.items[k].type == W_CSSFunction
				    || (v->items[i].values.items[k].type == W_CSSBlock
					&& v->items[i].values.items[k].bracket == W_CSSOpenParen))
					inner = 1;
			if (!inner || needsSize(&v->items[i].values))
				return 1;
		} else if (v->items[i].type == W_CSSFunction && !sameName(v->items[i].text, "style")) {
			return 1;
		}
	}
	return 0;
}

/* whether the containers an @container asks of hold the condition */
static int containerMatches(MatchWork *mw, const Container *cn)
{
	static int typeIndex = -2, nameIndex = -2;
	int size = needsSize(&cn->condition);

	if (typeIndex == -2) {
		typeIndex = W_CSSPropertyIndex("container-type");
		nameIndex = W_CSSPropertyIndex("container-name");
	}
	for (const W_CSSStyle *s = mw->parent; s; s = s->parent) {
		const W_CSSValueList *type = typeIndex >= 0 ? W_CSSStyleValue(s, typeIndex) : NULL;
		W_CSSContainerQuery query;
		StyleQuery q = { mw, s };

		if (s->parent && s->element == s->parent->element)
			continue;	/* a pseudo-element's style */
		if (cn->name && !(nameIndex >= 0 && hasIdent(W_CSSStyleValue(s, nameIndex), cn->name)))
			continue;
		if (size && !hasIdent(type, NULL))
			continue;
		/* the nearest that can answer */
		memset(&query, 0, sizeof(query));
		query.width = query.height = -1;
		if (size && mw->c->options.containerSize)
			mw->c->options.containerSize(mw->c->options.data, s->element, &query.width, &query.height);
		if (size && !hasIdent(type, "size"))
			query.height = -1;	/* inline-size: only the inline axis */
		query.style = styleQuery;
		query.data = &q;
		return W_CSSContainerMatches(&cn->condition, &query);
	}
	return 0;
}

/* a rule matched: its declarations as entries, with the specificity of its most specific selector that matches and,
 * in @scope, the proximity of the nearest root */
static void matchRule(void *data, int index)
{
	MatchWork *mw = data;
	const Rule *r = &mw->c->rules[index];
	unsigned specificity = 0;
	int matched = 0, proximity = INT_MAX;
	const W_DomNode *root = mw->context->scope;

	if (r->starting && !mw->starting)
		return;
	if ((r->condition & W_HTMLStyleBorderNonZero) && !W_HTMLTableBorderNonZero(mw->element))
		return;
	for (const Container *cn = r->container; cn; cn = cn->outer)
		if (!containerMatches(mw, cn))
			return;
	if (r->scope) {
		int hops = 0;

		for (root = mw->element; root; root = parentElement(root), hops++) {
			if (isRoot(r->scope, root, mw->context) && inScopeOf(r->scope, root, mw->element, mw->context)) {
				/* the nearest root under which a selector matches */
				W_CSSMatchContext inner = *mw->context;

				inner.scope = root;
				for (int k = 0; k < r->selectors->count && !matched; k++)
					if (styledPseudo(&r->selectors->selectors[k]) == (int)mw->pseudo
					    && W_CSSSelectorMatches(&r->selectors->selectors[k], mw->element, &inner))
						matched = 1;
				if (matched)
					break;
			}
		}
		if (!matched)
			return;
		proximity = hops;
		matched = 0;
	}
	for (int k = 0; k < r->selectors->count; k++) {
		const W_CSSSelector *sel = &r->selectors->selectors[k];
		W_CSSMatchContext inner = *mw->context;

		if (styledPseudo(sel) != (int)mw->pseudo || (matched && sel->specificity <= specificity))
			continue;
		inner.scope = root;
		if (W_CSSSelectorMatches(sel, mw->element, &inner)) {
			matched = 1;
			specificity = sel->specificity;
		}
	}
	if (matched)
		addEntries(mw->c, mw->entries, r, r->hint ? 0 : specificity, proximity, 0);
}

/* the @page rules for a page (a margin box of it), with the specificity of their best selector (Paged Media 3, 4) */
static void matchPage(W_CSSCascade *c, Entries *entries, const char *page, unsigned pseudos, const char *margin)
{
	for (int i = 0; i < c->pageRuleCount; i++) {
		const Rule *r = &c->pageRules[i];
		int matched = r->page->count == 0;
		unsigned specificity = 0;

		if ((r->margin == NULL) != (margin == NULL) || (margin && strcmp(r->margin, margin) != 0))
			continue;
		for (int k = 0; k < r->page->count; k++) {
			const PageSelector *s = &r->page->items[k];

			if ((s->name && (page == NULL || strcmp(s->name, page) != 0)) || (s->pseudos & ~pseudos))
				continue;
			if (!matched || s->specificity > specificity)
				specificity = s->specificity;
			matched = 1;
		}
		if (matched)
			addEntries(c, entries, r, specificity, INT_MAX, 0);
	}
}

typedef struct {
	W_CSSCascade *c;
	Rule *rule;
} HTMLRule;

/* a declaration of htmlhints.c: one declaration, not !important (a hint's value may be an attribute's own text) */
static void addHTMLDeclaration(void *data, const char *property, const char *value)
{
	HTMLRule *h = data;
	char *text = SX_Alloc(strlen(property) + strlen(value) + 3);
	W_CSSSource *source;
	W_CSSDeclaration decl;

	sprintf(text, "%s:%s", property, value);
	source = W_NewCSSSource(text, strlen(text));
	if (W_ParseCSSDeclaration(source, &decl) == W_CSSParsed) {
		if (!decl.important && strcmp(decl.name, property) == 0)
		{
			const char *saved = h->c->readingBase;

			/* an attribute's URL (background) the document's */
			h->c->readingBase = h->c->base;
			addDeclaration(h->c, h->rule, &decl);
			h->c->readingBase = saved;
		}
		W_FreeCSSDeclaration(&decl);
	}
	W_FreeCSSSource(source);
	SX_Free(text);
}

/* the presentational hints and the user agent rules HTML gives in prose for the element (htmlhints.c) */
static void readHTMLRules(W_CSSCascade *c, W_CSSStyle *style, const W_DomNode *element, const W_CSSStyle *parent)
{
	HTMLRule h = { c, &style->hintRule };
	int textAlign, initialAlign = 0;

	if (!c->html || element == NULL || element->type != W_DomElement || element->ns != W_DomNamespaceHTML)
		return;
	memset(&style->hintRule, 0, sizeof(Rule));
	style->hintRule.origin = W_CSSOriginAuthor;
	style->hintRule.layer = HINT_LAYER;
	style->hintRule.hint = 1;
	W_HTMLPresentationalHints(element, c->quirks, addHTMLDeclaration, &h);
	if (style->hintRule.count)
		style->hasHintRule = 1;
	else
		freeRule(&style->hintRule);

	/* text-align at its initial value: each of its longhands at theirs */
	textAlign = propertyIndex("text-align");
	if (parent && parent->element && textAlign >= 0) {
		int longhands[8], n = W_CSSLonghands(textAlign, longhands, 8);

		if (n == 0)
			longhands[n++] = textAlign;
		initialAlign = 1;
		for (int i = 0; i < n && initialAlign; i++)
			initialAlign = sameText(W_CSSStyleValue(parent, longhands[i]), initialOf(c, longhands[i]));
	}
	memset(&style->defaultRule, 0, sizeof(Rule));
	style->defaultRule.origin = W_CSSOriginUserAgent;
	style->defaultRule.layer = W_CSSOriginUserAgent;
	h.rule = &style->defaultRule;
	W_HTMLElementDefaults(element, c->quirks, initialAlign, addHTMLDeclaration, &h);
	if (style->defaultRule.count)
		style->hasDefaultRule = 1;
	else
		freeRule(&style->defaultRule);
}

typedef struct {
	int starting;
	int isPage;
	const char *page, *margin;
	unsigned pseudos;
} Mode;

/* ------------------------------------------------------------------ */
/* Logical properties (CSS Logical 1, 4)                              */
/* ------------------------------------------------------------------ */

/*
 * A flow-relative property and the physical one it stands for share one
 * value: the cascade treats them as one property, the last declared
 * winning. Which physical property a logical one is depends on the
 * element's writing-mode and direction (Writing Modes 4, 6.4): its
 * block-start, block-end, inline-start and inline-end sides, inline size
 * a width or a height. The names map by their parts: "margin-block-start"
 * to "margin-top", "inset-inline-end" to "right", "max-inline-size" to
 * "max-width", "border-start-end-radius" to "border-top-right-radius",
 * "overflow-inline" to "overflow-x".
 */

enum { FLOW_MODES = 4, FLOW_DIRECTIONS = 2 };
#define PROPERTY_NAME_MAX 64		/* longer than the name of any property */
static const char physicalSides[4][8] = { "top", "right", "bottom", "left" };
enum { SIDE_TOP, SIDE_RIGHT, SIDE_BOTTOM, SIDE_LEFT };

typedef struct {
	int blockStart, blockEnd, inlineStart, inlineEnd;
	int vertical;			/* the inline axis is vertical */
} FlowSides;

/* horizontal-tb, vertical-rl (and sideways-rl), vertical-lr, sideways-lr; rtl the direction */
static FlowSides flowSides(int mode, int rtl)
{
	FlowSides s;

	switch (mode) {
	case 1:
		s.blockStart = SIDE_RIGHT, s.blockEnd = SIDE_LEFT, s.vertical = 1;
		s.inlineStart = rtl ? SIDE_BOTTOM : SIDE_TOP;
		break;
	case 2:
		s.blockStart = SIDE_LEFT, s.blockEnd = SIDE_RIGHT, s.vertical = 1;
		s.inlineStart = rtl ? SIDE_BOTTOM : SIDE_TOP;
		break;
	case 3:
		s.blockStart = SIDE_LEFT, s.blockEnd = SIDE_RIGHT, s.vertical = 1;
		s.inlineStart = rtl ? SIDE_TOP : SIDE_BOTTOM;
		break;
	default:
		s.blockStart = SIDE_TOP, s.blockEnd = SIDE_BOTTOM, s.vertical = 0;
		s.inlineStart = rtl ? SIDE_RIGHT : SIDE_LEFT;
		break;
	}
	s.inlineEnd = (s.inlineStart + 2) % 4;
	return s;
}

/* text with what of it starts at at (length n) replaced by with, into out (size bytes); 0 when it does not fit */
static int replacePart(const char *text, const char *at, size_t n, const char *with, char *out, size_t size)
{
	size_t before = (size_t)(at - text);

	if (strlen(text) - n + strlen(with) + 1 > size)
		return 0;
	memcpy(out, text, before);
	strcpy(out + before, with);
	strcat(out, at + n);
	return 1;
}

/* the part of a name between dashes (or at its ends) that is word, NULL none */
static const char *namePart(const char *name, const char *word)
{
	size_t n = strlen(word);

	for (const char *p = strstr(name, word); p; p = strstr(p + 1, word))
		if ((p == name || p[-1] == '-') && (p[n] == 0 || p[n] == '-'))
			return p;
	return NULL;
}

/* the physical property a logical one stands for in a writing mode, -1 when it is not a logical one */
static int physicalProperty(int property, const FlowSides *s)
{
	static const char *const flowParts[4] = { "block-start", "block-end", "inline-start", "inline-end" };
	static const char *const corners[4] = { "start-start", "start-end", "end-start", "end-end" };
	const char *name = W_CSSDefinitionStrings + W_CSSProperties[property].name, *at;
	char out[PROPERTY_NAME_MAX], corner[16];

	for (int i = 0; i < 4; i++) {
		int side = i == 0 ? s->blockStart : i == 1 ? s->blockEnd : i == 2 ? s->inlineStart : s->inlineEnd;

		if ((at = namePart(name, flowParts[i])) == NULL)
			continue;
		/* inset-block-start: the physical one is the side's own name */
		if (at == name + strlen("inset-") && strncmp(name, "inset-", strlen("inset-")) == 0 && at[strlen(flowParts[i])] == 0)
			return W_CSSPropertyIndex(physicalSides[side]);
		return replacePart(name, at, strlen(flowParts[i]), physicalSides[side], out, sizeof(out))
		    ? W_CSSPropertyIndex(out) : -1;
	}
	for (int i = 0; i < 4; i++) {
		int block = i < 2 ? s->blockStart : s->blockEnd, inline_ = i % 2 == 0 ? s->inlineStart : s->inlineEnd;
		int vertical = block == SIDE_TOP || block == SIDE_BOTTOM ? block : inline_;
		int horizontal = block == SIDE_TOP || block == SIDE_BOTTOM ? inline_ : block;

		if ((at = namePart(name, corners[i])) == NULL || strstr(name, "radius") == NULL)
			continue;
		snprintf(corner, sizeof(corner), "%s-%s", physicalSides[vertical], physicalSides[horizontal]);
		return replacePart(name, at, strlen(corners[i]), corner, out, sizeof(out)) ? W_CSSPropertyIndex(out) : -1;
	}
	if ((at = namePart(name, "inline-size")) != NULL || (at = namePart(name, "block-size")) != NULL) {
		int inlineSize = strncmp(at, "inline", strlen("inline")) == 0;

		return replacePart(name, at, strlen(inlineSize ? "inline-size" : "block-size"),
				   inlineSize != s->vertical ? "width" : "height", out, sizeof(out)) ? W_CSSPropertyIndex(out) : -1;
	}
	/* overflow-inline, overscroll-behavior-block: an axis, x or y */
	{
		size_t n = strlen(name);
		int inlineAxis = n > strlen("-inline") && strcmp(name + n - strlen("-inline"), "-inline") == 0;
		int blockAxis = n > strlen("-block") && strcmp(name + n - strlen("-block"), "-block") == 0;

		if (inlineAxis || blockAxis) {
			at = name + n - strlen(inlineAxis ? "inline" : "block");
			return replacePart(name, at, strlen(at), inlineAxis != s->vertical ? "x" : "y", out, sizeof(out))
			    ? W_CSSPropertyIndex(out) : -1;
		}
	}
	return -1;
}

/* the physical property of each longhand in each writing mode and direction, made when first asked; and the
 * longhands that have one, in order */
static int *physicalOf[FLOW_MODES * FLOW_DIRECTIONS];
static int *logicalOf[FLOW_MODES * FLOW_DIRECTIONS], logicalCount[FLOW_MODES * FLOW_DIRECTIONS];

static int physicalFor(int property, int mode, int rtl)
{
	int flow = mode * FLOW_DIRECTIONS + rtl;
	int **table = &physicalOf[flow];

	if (*table == NULL) {
		FlowSides s = flowSides(mode, rtl);

		*table = SX_Alloc(sizeof(int) * (size_t)W_CSSPropertyCount);
		logicalOf[flow] = SX_Alloc(sizeof(int) * (size_t)W_CSSPropertyCount);
		for (int p = 0; p < W_CSSPropertyCount; p++) {
			int q = W_CSSIsShorthand(p) || W_CSSProperties[p].aliasOf ? -1 : physicalProperty(p, &s);

			(*table)[p] = q >= 0 && q != p && !W_CSSIsShorthand(q) ? q : -1;
			if ((*table)[p] >= 0)
				logicalOf[flow][logicalCount[flow]++] = p;
		}
	}
	return (*table)[property];
}

/* a writing mode by its keyword: horizontal-tb 0, vertical-rl and sideways-rl 1, vertical-lr 2, sideways-lr 3 */
static int flowMode(const char *keyword)
{
	if (keyword == NULL)
		return 0;
	if (sameName(keyword, "vertical-rl") || sameName(keyword, "sideways-rl"))
		return 1;
	if (sameName(keyword, "vertical-lr"))
		return 2;
	if (sameName(keyword, "sideways-lr"))
		return 3;
	return 0;
}

/* a flow property's keyword for the element: the one the cascade gives, else the parent's (both are inherited) */
static const char *flowKeyword(const Entries *e, const Candidates *c, const W_CSSStyle *parent, int property)
{
	int win = property >= 0 ? winner(e, c) : -1;

	if (win >= 0 && !e->items[win].d->pending) {
		const W_CSSValueList *v = &e->items[win].d->value;
		Keyword k = wideKeyword(v);

		if (k == KeywordNone)
			return identOf(v);
		if (k == KeywordInitial)
			return NULL;
	}
	return parent && property >= 0 ? identOf(W_CSSStyleValue(parent, property)) : NULL;
}

/* two lists of entries from the highest, made one, still from the highest */
static void mergeCandidates(Candidates *a, const Candidates *b)
{
	Candidates merged;
	int i = 0, j = 0;

	memset(&merged, 0, sizeof(merged));
	while (i < a->count || j < b->count)
		addCandidate(&merged, j >= b->count || (i < a->count && a->entries[i] > b->entries[j]) ? a->entries[i++]
			     : b->entries[j++]);
	SX_Free(a->entries);
	*a = merged;
}

/* each logical property and its physical one given the same entries (Logical 1, 4) */
static void groupLogical(const Entries *e, struct Scratch *s, const W_CSSStyle *parent)
{
	Candidates *byProperty = s->byProperty;
	static int writingMode = -2, direction = -2;
	const char *mode, *dir;
	int m, rtl;

	if (writingMode == -2) {
		writingMode = W_CSSPropertyIndex("writing-mode");
		direction = W_CSSPropertyIndex("direction");
	}
	mode = flowKeyword(e, writingMode >= 0 ? &byProperty[writingMode] : NULL, parent, writingMode);
	dir = flowKeyword(e, direction >= 0 ? &byProperty[direction] : NULL, parent, direction);
	m = flowMode(mode);
	rtl = dir && sameName(dir, "rtl");
	physicalFor(0, m, rtl);
	for (int i = 0; i < logicalCount[m * FLOW_DIRECTIONS + rtl]; i++) {
		int p = logicalOf[m * FLOW_DIRECTIONS + rtl][i], q = physicalFor(p, m, rtl);

		if (byProperty[p].count == 0 && byProperty[q].count == 0)
			continue;
		touch(s, p);
		touch(s, q);
		mergeCandidates(&byProperty[q], &byProperty[p]);
		byProperty[p].count = 0;
		for (int i = 0; i < byProperty[q].count; i++)
			addCandidate(&byProperty[p], byProperty[q].entries[i]);
	}
}

/* ------------------------------------------------------------------ */
/* The blocks of values the styles share                              */
/* ------------------------------------------------------------------ */

#define VALUE_BUCKETS_FIRST 256

static size_t hashBlock(const W_CSSValueList *const *values)
{
	size_t h = 0;

	for (int i = 0; i < BLOCK_SIZE; i++)
		h = (h ^ (size_t)(uintptr_t)values[i]) * (size_t)POINTER_HASH;
	/* the bits of the pointers that change are the low ones a little up: mixed down to every bit */
	h ^= h >> 29;
	h *= (size_t)POINTER_HASH;
	return h ^ (h >> 17);
}

/* the buckets twice as many, every block in its new one */
static void growValueBuckets(W_CSSCascade *c)
{
	size_t count = c->valueBucketCount ? c->valueBucketCount * 2 : VALUE_BUCKETS_FIRST;
	ValueBlock **buckets = SX_Alloc(sizeof(ValueBlock *) * count);

	for (size_t i = 0; i < c->valueBucketCount; i++) {
		ValueBlock *b = c->valueBuckets[i], *next;

		for (; b; b = next) {
			next = b->next;
			b->next = buckets[b->hash & (count - 1)];
			buckets[b->hash & (count - 1)] = b;
		}
	}
	SX_Free(c->valueBuckets);
	c->valueBuckets = buckets;
	c->valueBucketCount = count;
}

/* the cascade's block of these values (n of them, the rest NULL), held once more: made the first time */
static ValueBlock *holdBlock(W_CSSCascade *c, const W_CSSValueList *const *values, int n)
{
	const W_CSSValueList *full[BLOCK_SIZE] = { NULL };
	ValueBlock *b;
	size_t h;

	memcpy(full, values, sizeof(full[0]) * (size_t)n);
	h = hashBlock(full);
	if (c->valueBucketCount)
		for (b = c->valueBuckets[h & (c->valueBucketCount - 1)]; b; b = b->next)
			if (b->hash == h && memcmp(b->values, full, sizeof(full)) == 0) {
				b->holders++;
				return b;
			}
	if (c->valueBlockCount >= c->valueBucketCount)
		growValueBuckets(c);
	b = SX_Alloc(sizeof(ValueBlock));
	memcpy(b->values, full, sizeof(full));
	b->hash = h;
	b->holders = 1;
	b->next = c->valueBuckets[h & (c->valueBucketCount - 1)];
	c->valueBuckets[h & (c->valueBucketCount - 1)] = b;
	c->valueBlockCount++;
	return b;
}

/* a style that had b gone: the last one frees it */
static void releaseBlock(W_CSSCascade *c, ValueBlock *b)
{
	ValueBlock **at;

	if (--b->holders > 0)
		return;
	for (at = &c->valueBuckets[b->hash & (c->valueBucketCount - 1)]; *at != b; at = &(*at)->next)
		;
	*at = b->next;
	c->valueBlockCount--;
	SX_Free(b);
}

/* a style computed: its table of values turned into the cascade's blocks, its own values listed */
static void packValues(W_CSSCascade *c, W_CSSStyle *style)
{
	int blockCount = (W_CSSPropertyCount + BLOCK_SIZE - 1) / BLOCK_SIZE;

	for (const char *o = style->owned, *end = o + W_CSSPropertyCount; (o = memchr(o, 1, (size_t)(end - o))) != NULL;
	     o++)
		style->ownedCount++;
	if (style->ownedCount) {
		int n = 0;

		style->ownedProperties = SX_Alloc(sizeof(int) * (size_t)style->ownedCount);
		for (const char *o = style->owned, *end = o + W_CSSPropertyCount;
		     (o = memchr(o, 1, (size_t)(end - o))) != NULL; o++)
			style->ownedProperties[n++] = (int)(o - style->owned);
	}
	style->blocks = SX_Alloc(sizeof(ValueBlock *) * (size_t)blockCount);
	for (int i = 0; i < blockCount; i++) {
		int first = i * BLOCK_SIZE;
		int n = W_CSSPropertyCount - first < BLOCK_SIZE ? W_CSSPropertyCount - first : BLOCK_SIZE;

		style->blocks[i] = holdBlock(c, style->values + first, n);
	}
	style->cascade = c;
	SX_Free(style->values);
	SX_Free(style->owned);
	style->values = NULL;
	style->owned = NULL;
}

static W_CSSStyle *compute(W_CSSCascade *c, const W_DomNode *element, const W_CSSStyle *parent,
			   W_CSSPseudoElement pseudo, const Mode *mode)
{
	W_CSSStyle *style = SX_Alloc(sizeof(W_CSSStyle));
	W_CSSMatchContext context;
	Entries entries = { 0 };
	struct Scratch *s;
	Candidates *byProperty;
	Candidates *byCustom = NULL;
	char **customNames = NULL;
	int customCount = 0;
	Work w;

	rankAll(c);
	prepare(c);
	style->values = SX_Alloc(sizeof(W_CSSValueList *) * (size_t)W_CSSPropertyCount);
	/* what the cascade gives no property: its initial value, the parent's for an inherited one */
	memcpy(style->values, c->defaults, sizeof(W_CSSValueList *) * (size_t)W_CSSPropertyCount);
	if (parent)
		for (int i = 0; i < c->inheritedCount; i++)
			style->values[c->inherited[i]] = valueOf(parent, c->inherited[i]);
	style->owned = SX_Alloc((size_t)W_CSSPropertyCount);
	style->element = element;
	style->parent = parent;

	if (mode->isPage) {
		matchPage(c, &entries, mode->page, mode->pseudos, mode->margin);
	} else {
		treeMatchContext(c, element, &context);
		context.platform = c->options.platform;
		if (c->options.state) {
			context.scope = c->options.state->scope;
			context.target = c->options.state->target;
			context.hover = c->options.state->hover;
			context.active = c->options.state->active;
			context.focus = c->options.state->focus;
			context.focusVisible = c->options.state->focusVisible;
			context.state = c->options.state->state;
			context.data = c->options.state->data;
		}
		/* the rules that match, and the style attribute */
		updateIndex(c);
		{
			MatchWork mw = { c, &entries, element, &context, pseudo, parent, mode->starting };

			candidateRules(c, element, matchRule, &mw);
		}
		if (pseudo == W_CSSNoPseudoElement) {
			readStyleAttribute(c, style, element);
			if (style->hasAttributeRule)
				addEntries(c, &entries, &style->attributeRule, 0, INT_MAX, 1);
			readHTMLRules(c, style, element, parent);
			if (style->hasHintRule)
				addEntries(c, &entries, &style->hintRule, 0, INT_MAX, 0);
			/* "a user-agent level style sheet rule" for this one element: over the sheet's own */
			if (style->hasDefaultRule)
				addEntries(c, &entries, &style->defaultRule, UINT_MAX, INT_MAX, 0);
		}
	}
	if (entries.count > 1)
		qsort(entries.items, (size_t)entries.count, sizeof(Entry), compareEntries);

	/* each property's entries, from the highest: the cascade's lists, unless a callback is computing with them */
	if (c->scratchBusy) {
		s = newScratch();
	} else {
		if (c->scratch == NULL)
			c->scratch = newScratch();
		s = c->scratch;
		c->scratchBusy = 1;
	}
	byProperty = s->byProperty;
	for (int i = entries.count - 1; i >= 0; i--) {
		const Declaration *d = entries.items[i].d;

		if (d->property >= 0) {
			touch(s, d->property);
			addCandidate(&byProperty[d->property], i);
			continue;
		}
		{
			int k = 0;

			while (k < customCount && strcmp(customNames[k], d->custom) != 0)
				k++;
			if (k == customCount) {
				customNames = SX_Realloc(customNames, sizeof(char *) * (size_t)(customCount + 1));
				byCustom = SX_Realloc(byCustom, sizeof(Candidates) * (size_t)(customCount + 1));
				memset(&byCustom[customCount], 0, sizeof(Candidates));
				customNames[customCount++] = d->custom;
			}
			addCandidate(&byCustom[k], i);
		}
	}
	groupLogical(&entries, s, parent);

	w.c = c;
	w.style = style;
	w.parent = parent;
	w.element = element;

	/* custom properties: inherited unless registered otherwise, then those the cascade gives, then worked out */
	if (parent && customCount == 0 && c->registrationCount == 0) {
		/* nothing declared, nothing registered: the parent's, as they are */
		style->customs = parent->customs;
		style->customCount = style->customSorted = parent->customCount;
		style->customsShared = 1;
	} else if (parent && parent->customCount > 0) {
		/* the inherited ones, in the parent's order (sorted) */
		style->customs = SX_Alloc(sizeof(Custom) * (size_t)parent->customCount);
		for (int i = 0; i < parent->customCount; i++) {
			const Registration *r = c->registrationCount ? registration(c, parent->customs[i].name) : NULL;

			if (r && !r->inherits)
				continue;
			style->customs[style->customCount] = parent->customs[i];
			style->customs[style->customCount++].owned = 0;
		}
		style->customSorted = style->customCount;
	}
	w.declared = SX_Alloc(sizeof(W_CSSValueList *) * (size_t)(style->customCount + customCount + 1));
	w.state = SX_Alloc((size_t)(style->customCount + customCount + 1));
	w.stack = SX_Alloc(sizeof(int) * (size_t)(style->customCount + customCount + 1));
	w.stackCount = 0;
	for (int i = 0; i < style->customCount; i++) {
		w.declared[i] = style->customs[i].value;
		w.state[i] = 2;
	}
	for (int k = 0; k < customCount; k++) {
		int win = winner(&entries, &byCustom[k]);
		int i = findCustom(style, customNames[k]);
		const W_CSSValueList *value;
		Keyword keyword;

		if (win < 0)
			continue;
		value = &entries.items[win].d->value;
		keyword = wideKeyword(value);
		if (i < 0) {
			i = style->customCount++;
			style->customs = SX_Realloc(style->customs, sizeof(Custom) * (size_t)style->customCount);
			style->customs[i].name = customNames[k];
			style->customs[i].owned = 0;
		}
		if (keyword == KeywordInherit || keyword == KeywordUnset || keyword == KeywordRevert
		    || keyword == KeywordRevertLayer) {
			const Registration *r = registration(c, customNames[k]);
			int j = parent ? findCustom(parent, customNames[k]) : -1;

			value = keyword != KeywordInherit && r && !r->inherits ? (r->hasInitial ? &r->initial : NULL)
				: j >= 0 ? parent->customs[j].value
				: (r && r->hasInitial ? &r->initial : NULL);
			style->customs[i].value = value;
			w.declared[i] = value;
			w.state[i] = 2;
		} else if (keyword == KeywordInitial) {
			const Registration *r = registration(c, customNames[k]);

			style->customs[i].value = r && r->hasInitial ? &r->initial : NULL;
			w.declared[i] = style->customs[i].value;
			w.state[i] = 2;
		} else {
			w.declared[i] = value;
			w.state[i] = 0;
		}
	}
	for (int i = 0; i < style->customCount; i++)
		resolveCustom(&w, i);
	/* the registered ones nobody set: their initial value */
	for (int i = 0; i < c->registrationCount; i++) {
		const Registration *r = &c->registrations[i];

		if (r->hasInitial && findCustom(style, r->name) < 0) {
			style->customs = SX_Realloc(style->customs, sizeof(Custom) * (size_t)(style->customCount + 1));
			style->customs[style->customCount].name = r->name;
			style->customs[style->customCount].value = &r->initial;
			style->customs[style->customCount].owned = 0;
			style->customCount++;
		}
	}
	/* sorted for the children and for var() from here on (no index into w.declared is used after this) */
	if (!style->customsShared && style->customSorted < style->customCount) {
		qsort(style->customs, (size_t)style->customCount, sizeof(Custom), byCustomName);
		style->customSorted = style->customCount;
	}
	SX_Free(w.state);
	SX_Free(w.stack);
	w.state = NULL;

	/* the other properties the cascade gave entries (a shorthand's or an alias's value stays NULL) */
	for (int i = 0; i < s->touchedCount; i++) {
		int p = s->touched[i], win;
		const Declaration *d;
		Keyword k;

		if (W_CSSIsShorthand(p) || W_CSSProperties[p].aliasOf)
			continue;
		win = winner(&entries, &byProperty[p]);
		if (win < 0) {
			setDefault(&w, p, KeywordUnset);
			continue;
		}
		d = entries.items[win].d;
		if (d->pending) {
			setPending(&w, p, d);
			continue;
		}
		k = wideKeyword(&d->value);
		if (k != KeywordNone) {
			setDefault(&w, p, k);
			continue;
		}
		style->values[p] = &d->value;
	}
	computeValues(c, style, parent, s);
	if (s == c->scratch) {
		emptyScratch(s);
		c->scratchBusy = 0;
	} else {
		freeScratch(s);
	}

	for (int k = 0; k < customCount; k++)
		SX_Free(byCustom[k].entries);
	SX_Free(byCustom);
	SX_Free(customNames);
	SX_Free(w.declared);
	SX_Free(entries.items);
	packValues(c, style);
	return style;
}

const W_CSSStyle *W_CSSStyleParent(const W_CSSStyle *style)
{
	return style->parent;
}

void W_FreeCSSStyle(W_CSSStyle *style)
{
	if (style == NULL)
		return;
	/* the few values the style owns, then its blocks */
	for (int i = 0; i < style->ownedCount; i++) {
		W_CSSValueList *v = (W_CSSValueList *)valueOf(style, style->ownedProperties[i]);

		W_FreeCSSValues(v);
		SX_Free(v);
	}
	if (style->blocks)
		for (int i = 0; i < (W_CSSPropertyCount + BLOCK_SIZE - 1) / BLOCK_SIZE; i++)
			releaseBlock(style->cascade, style->blocks[i]);
	if (!style->customsShared) {
		for (int i = 0; i < style->customCount; i++) {
			if (style->customs[i].owned) {
				W_FreeCSSValues((W_CSSValueList *)style->customs[i].value);
				SX_Free((W_CSSValueList *)style->customs[i].value);
			}
		}
		SX_Free(style->customs);
	}
	if (style->hasAttributeRule)
		freeRule(&style->attributeRule);
	if (style->hasHintRule)
		freeRule(&style->hintRule);
	if (style->hasDefaultRule)
		freeRule(&style->defaultRule);
	SX_Free(style->blocks);
	SX_Free(style->ownedProperties);
	SX_Free(style);
}

const W_CSSValueList *W_CSSStyleValue(const W_CSSStyle *style, int property)
{
	static const W_CSSValueList none = { NULL, 0, 0 };
	const W_CSSValueList *v = property >= 0 && property < W_CSSPropertyCount ? valueOf(style, property) : NULL;

	return v ? v : &none;
}

const W_CSSValueList *W_CSSStyleCustomProperty(const W_CSSStyle *style, const char *name)
{
	int i = findCustom(style, name);

	return i < 0 ? NULL : style->customs[i].value;
}

char *W_CSSStyleValueText(const W_CSSStyle *style, const char *name)
{
	int property, leaves[256], n;
	char *text = NULL;

	if (strncmp(name, "--", 2) == 0) {
		const W_CSSValueList *v = W_CSSStyleCustomProperty(style, name);

		return v ? W_CSSValuesText(v) : NULL;
	}
	property = W_CSSPropertyIndex(name);
	if (property < 0)
		return NULL;
	if (!W_CSSIsShorthand(property))
		return W_CSSValuesText(W_CSSStyleValue(style, property));
	n = W_CSSLonghands(property, leaves, (int)COUNT(leaves));
	for (int i = 0; i < n; i++) {
		char *value = W_CSSValuesText(W_CSSStyleValue(style, leaves[i]));
		const char *longhand = W_CSS_STRING(W_CSSProperties[leaves[i]].name);
		size_t length = (text ? strlen(text) : 0) + strlen(longhand) + strlen(value) + 5;
		char *joined = SX_Alloc(length);

		snprintf(joined, length, "%s%s%s: %s", text ? text : "", text ? "; " : "", longhand, value);
		SX_Free(text);
		SX_Free(value);
		text = joined;
	}
	return text ? text : SX_Strdup("");
}

/* ------------------------------------------------------------------ */
/* At-rules of descriptors                                            */
/* ------------------------------------------------------------------ */

void W_FreeCSSKeyframe(W_CSSKeyframe *k)
{
	for (int i = 0; i < k->offsetCount; i++)
		SX_Free(k->ranges[i]);
	SX_Free(k->ranges);
	SX_Free(k->offsets);
	for (int i = 0; i < k->count; i++) {
		SX_Free(k->values[i].name);
		W_FreeCSSValues(&k->values[i].value);
	}
	SX_Free(k->values);
}

void W_FreeCSSAtRuleBlock(W_CSSAtRuleBlock *b)
{
	if (b == NULL)
		return;
	SX_Free(b->atRule);
	SX_Free(b->name);
	for (int i = 0; i < b->count; i++) {
		SX_Free(b->descriptors[i].name);
		W_FreeCSSValues(&b->descriptors[i].value);
	}
	SX_Free(b->descriptors);
	for (int i = 0; i < b->keyframeCount; i++)
		W_FreeCSSKeyframe(&b->keyframes[i]);
	SX_Free(b->keyframes);
	SX_Free(b);
}

static const W_CSSCascade *sortingCascade;

/* the cascade's order of at-rule blocks: origin (user agent, user, author), layer, order of appearance */
static int compareBlocks(const void *a, const void *b)
{
	const Block *x = *(const Block *const *)a, *y = *(const Block *const *)b;
	int rx = sortingCascade->layers[x->layer].rank, ry = sortingCascade->layers[y->layer].rank;

	if (x->origin != y->origin)
		return x->origin < y->origin ? -1 : 1;
	if (rx != ry)
		return rx < ry ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order;
}

int W_CSSCascadeAtRules(W_CSSCascade *c, const char *atRule, const W_CSSAtRuleBlock ***blocks)
{
	const Block **sorted = SX_Alloc(sizeof(Block *) * (size_t)(c->blockCount + 1));
	int n = 0;

	rankAll(c);
	for (int i = 0; i < c->blockCount; i++)
		if (sameName(c->blocks[i].block->atRule, atRule))
			sorted[n++] = &c->blocks[i];
	sortingCascade = c;
	qsort(sorted, (size_t)n, sizeof(Block *), compareBlocks);
	*blocks = SX_Alloc(sizeof(W_CSSAtRuleBlock *) * (size_t)(n + 1));
	for (int i = 0; i < n; i++)
		(*blocks)[i] = sorted[i]->block;
	SX_Free(sorted);
	return n;
}

const W_CSSAtRuleBlock *W_CSSCascadeNamedAtRule(W_CSSCascade *c, const char *atRule, const char *name)
{
	const W_CSSAtRuleBlock **blocks, *found = NULL;
	int n = W_CSSCascadeAtRules(c, atRule, &blocks);

	/* the last in the cascade's order (Animations 1, 4; Counter Styles 3, 3) */
	for (int i = 0; i < n; i++)
		if (blocks[i]->name && strcmp(blocks[i]->name, name) == 0)
			found = blocks[i];
	SX_Free(blocks);
	return found;
}

W_CSSStyle *W_CSSComputeStyle(W_CSSCascade *c, const W_DomNode *element, const W_CSSStyle *parent,
			      W_CSSPseudoElement pseudo)
{
	Mode mode = { 0 };

	return compute(c, element, parent, pseudo, &mode);
}

W_CSSStyle *W_CSSComputeStartingStyle(W_CSSCascade *c, const W_DomNode *element, const W_CSSStyle *parent,
				      W_CSSPseudoElement pseudo)
{
	Mode mode = { 0 };

	mode.starting = 1;
	return compute(c, element, parent, pseudo, &mode);
}

W_CSSStyle *W_CSSComputePageStyle(W_CSSCascade *c, const char *page, unsigned pseudos, const char *margin,
				  const W_CSSStyle *parent)
{
	Mode mode = { 0 };

	mode.isPage = 1;
	mode.page = page;
	mode.pseudos = pseudos;
	mode.margin = margin;
	return compute(c, NULL, parent, W_CSSNoPseudoElement, &mode);
}
