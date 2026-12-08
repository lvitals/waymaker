/*
 * csscascade.c -- the cascade
 *
 * Adding a style sheet reads it once into rules: each a selector list
 * (NULL for the style attribute), its origin, its layer, and its
 * declarations as longhands, each with its place in the order of
 * appearance. Computing a style matches every rule, sorts the
 * declarations that apply by the cascade's order, and takes for each
 * property the last one that is not rolled back.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csscascadeP.h"

#include <WINGs/WUtil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_IMPORT_DEPTH 16		/* @import within @import: a loop goes no deeper */
#define MAX_RULE_DEPTH 64		/* rules within rules */
#define MAX_SUBSTITUTION_DEPTH 64	/* var() within the values var() gives */
#define MAX_SUBSTITUTED_VALUES 100000	/* what substitution may make of one value (Custom Properties 1, 3.3) */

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
		list->items = wrealloc(list->items, sizeof(W_CSSValue) * (size_t)list->capacity);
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

typedef struct {
	const W_CSSSelectorList *selectors;	/* NULL: the style attribute */
	W_CSSOrigin origin;
	int layer;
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

struct W_CSSCascade {
	W_CSSCascadeOptions options;
	Rule *rules;
	int ruleCount, ruleCapacity;
	W_CSSSelectorList **selectors;	/* the lists the rules point to */
	int selectorCount;
	Layer *layers;
	int layerCount;
	int ranksDone;
	Registration *registrations;
	int registrationCount;
	W_CSSValueList *initial;	/* each property's initial value, read when first needed */
	char *initialRead;
	int order;
};

typedef struct {
	char *name;
	const W_CSSValueList *value;	/* NULL: guaranteed-invalid */
	int owned;
} Custom;

struct W_CSSStyle {
	const W_CSSValueList **values;	/* by property index */
	char *owned;			/* values[i] is the style's own */
	Custom *customs;
	int customCount;
	Rule attributeRule;		/* the style attribute's declarations */
	int hasAttributeRule;
};

static void freeDeclaration(Declaration *d)
{
	wfree(d->custom);
	W_FreeCSSValues(&d->value);
}

static void freeRule(Rule *r)
{
	for (int i = 0; i < r->count; i++)
		freeDeclaration(&r->declarations[i]);
	wfree(r->declarations);
}

W_CSSCascade *W_NewCSSCascade(const W_CSSCascadeOptions *options)
{
	W_CSSCascade *c = wmalloc(sizeof(W_CSSCascade));

	if (options)
		c->options = *options;
	/* each origin's unlayered styles: the roots of its layers */
	c->layers = wmalloc(sizeof(Layer) * 3);
	for (int i = 0; i < 3; i++) {
		c->layers[i].name = NULL;
		c->layers[i].parent = -1;
	}
	c->layerCount = 3;
	c->initial = wmalloc(sizeof(W_CSSValueList) * (size_t)W_CSSPropertyCount);
	c->initialRead = wmalloc((size_t)W_CSSPropertyCount);
	return c;
}

void W_FreeCSSCascade(W_CSSCascade *c)
{
	if (c == NULL)
		return;
	for (int i = 0; i < c->ruleCount; i++)
		freeRule(&c->rules[i]);
	wfree(c->rules);
	for (int i = 0; i < c->selectorCount; i++)
		W_FreeCSSSelectorList(c->selectors[i]);
	wfree(c->selectors);
	for (int i = 0; i < c->layerCount; i++)
		wfree(c->layers[i].name);
	wfree(c->layers);
	for (int i = 0; i < c->registrationCount; i++) {
		wfree(c->registrations[i].name);
		wfree(c->registrations[i].syntax);
		W_FreeCSSValues(&c->registrations[i].initial);
	}
	wfree(c->registrations);
	for (int i = 0; i < W_CSSPropertyCount; i++)
		if (c->initialRead[i])
			W_FreeCSSValues(&c->initial[i]);
	wfree(c->initial);
	wfree(c->initialRead);
	wfree(c);
}

static Rule *newRule(W_CSSCascade *c, const W_CSSSelectorList *selectors, W_CSSOrigin origin, int layer)
{
	Rule *r;

	if (c->ruleCount == c->ruleCapacity) {
		c->ruleCapacity = c->ruleCapacity ? c->ruleCapacity * 2 : 64;
		c->rules = wrealloc(c->rules, sizeof(Rule) * (size_t)c->ruleCapacity);
	}
	r = &c->rules[c->ruleCount++];
	memset(r, 0, sizeof(Rule));
	r->selectors = selectors;
	r->origin = origin;
	r->layer = layer;
	return r;
}

static Declaration *newDeclaration(W_CSSCascade *c, Rule *r)
{
	Declaration *d;

	if (r->count == r->capacity) {
		r->capacity = r->capacity ? r->capacity * 2 : 8;
		r->declarations = wrealloc(r->declarations, sizeof(Declaration) * (size_t)r->capacity);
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

/* a declaration of a rule, as the longhands it sets; dropped when it is not valid */
static void addDeclaration(W_CSSCascade *c, Rule *r, const W_CSSDeclaration *decl)
{
	W_CSSValueValidity validity;
	int property;

	if (strncmp(decl->name, "--", 2) == 0) {
		Declaration *d = newDeclaration(c, r);

		d->property = -1;
		d->custom = wstrdup(decl->name);
		copyList(&d->value, &decl->value);
		d->pending = holdsSubstitution(&decl->value, 0);
		d->important = decl->important;
		return;
	}
	property = W_CSSPropertyIndex(decl->name);
	if (property < 0)
		return;
	validity = W_CSSPropertyValueValidity(decl->name, &decl->value);
	if (validity == W_CSSValueInvalid)
		return;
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
		return;
	}
	if (!W_CSSIsShorthand(property)) {
		Declaration *d = newDeclaration(c, r);

		d->property = property;
		copyList(&d->value, &decl->value);
		d->pending = validity == W_CSSValuePending;
		d->important = decl->important;
		return;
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
	} else {
		W_CSSLonghandValue *longhands;
		int n;

		if (!W_CSSExpandShorthand(property, &decl->value, &longhands, &n))
			return;
		for (int i = 0; i < n; i++) {
			Declaration *d = newDeclaration(c, r);

			d->property = longhands[i].property;
			d->value = longhands[i].value;
			d->important = decl->important;
			memset(&longhands[i].value, 0, sizeof(W_CSSValueList));
		}
		W_FreeCSSLonghandValues(longhands, n);
	}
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
	c->layers = wrealloc(c->layers, sizeof(Layer) * (size_t)(c->layerCount + 1));
	c->layers[c->layerCount].name = name ? wstrndup(name, n) : NULL;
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
	for (int origin = 0; origin < 3; origin++)
		rankLayers(c, origin, 0);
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
	char *defaultNamespace;
	W_CSSNamespacePrefix *prefixes;
	int prefixCount;
	int depth;		/* of @import */
} Sheet;

static void readSheet(W_CSSCascade *c, W_CSSOrigin origin, const char *text, const char *url, int layer, int depth);

static void readItems(Sheet *s, const W_CSSItem *items, int count, const W_CSSSelectorList *parent, int layer,
		      int depth);

static int isAtRule(const W_CSSItem *item, const char *name)
{
	return item->type == W_CSSItemRule && item->rule.type == W_CSSAtRule && sameName(item->rule.name, name);
}

/* the block of a rule read as items, then those read */
static void readBlock(Sheet *s, const W_CSSRule *rule, const W_CSSSelectorList *parent, int layer, int depth)
{
	W_CSSItemList items = { 0 };

	if (depth > MAX_RULE_DEPTH)
		return;
	W_ParseCSSBlockContents(s->source, &rule->block, &items);
	readItems(s, items.items, items.count, parent, layer, depth + 1);
	W_FreeCSSItems(&items);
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
		wfree(s->defaultNamespace);
		s->defaultNamespace = wstrdup(uri);
		return;
	}
	s->prefixes = wrealloc(s->prefixes, sizeof(W_CSSNamespacePrefix) * (size_t)(s->prefixCount + 1));
	s->prefixes[s->prefixCount].prefix = wstrdup(prefix);
	s->prefixes[s->prefixCount].uri = wstrdup(uri);
	s->prefixCount++;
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
	if (url == NULL || s->c->options.load == NULL || s->depth >= MAX_IMPORT_DEPTH)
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
	text = s->c->options.load(s->c->options.data, url, s->url);
	if (text == NULL)
		return;
	readSheet(s->c, s->origin, text, url, into, s->depth + 1);
	wfree(text);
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
	W_ParseCSSBlockContents(s->source, &rule->block, &items);
	for (int i = 0; i < items.count; i++) {
		const W_CSSDeclaration *d = &items.items[i].declaration;
		const W_CSSValue *v;

		if (items.items[i].type != W_CSSItemDeclaration)
			continue;
		v = onlyValue(&d->value);
		if (sameName(d->name, "syntax") && v && v->type == W_CSSString) {
			wfree(r.syntax);
			r.syntax = wstrdup(v->text);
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
	W_FreeCSSItems(&items);
	/* syntax and inherits are required; initial-value too unless the syntax is "*", and it must match it */
	if (!haveSyntax || !haveInherits
	    || (strcmp(r.syntax, "*") != 0
		&& (!r.hasInitial || !W_CSSValueMatchesSyntax(r.syntax, &r.initial)))) {
		wfree(r.syntax);
		W_FreeCSSValues(&r.initial);
		return;
	}
	r.name = wstrdup(name->text);
	/* the last @property of a name is the one (3.1) */
	for (int i = 0; i < s->c->registrationCount; i++) {
		if (strcmp(s->c->registrations[i].name, r.name) == 0) {
			wfree(s->c->registrations[i].name);
			wfree(s->c->registrations[i].syntax);
			W_FreeCSSValues(&s->c->registrations[i].initial);
			s->c->registrations[i] = r;
			return;
		}
	}
	s->c->registrations =
		wrealloc(s->c->registrations, sizeof(Registration) * (size_t)(s->c->registrationCount + 1));
	s->c->registrations[s->c->registrationCount++] = r;
}

/* a style rule: its selectors, its declarations, the rules nested in it */
static void readStyleRule(Sheet *s, const W_CSSRule *rule, const W_CSSSelectorList *parent, int layer, int depth)
{
	W_CSSSelectorOptions options;
	W_CSSSelectorList *list;

	memset(&options, 0, sizeof(options));
	options.defaultNamespace = s->defaultNamespace;
	options.prefixes = s->prefixes;
	options.prefixCount = s->prefixCount;
	options.parent = parent;
	options.nested = parent != NULL;
	list = W_ParseCSSSelectorList(s->source, &rule->prelude, &options);
	if (list == NULL)
		return;
	s->c->selectors = wrealloc(s->c->selectors, sizeof(W_CSSSelectorList *) * (size_t)(s->c->selectorCount + 1));
	s->c->selectors[s->c->selectorCount++] = list;
	readBlock(s, rule, list, layer, depth);
}

static void readItems(Sheet *s, const W_CSSItem *items, int count, const W_CSSSelectorList *parent, int layer,
		      int depth)
{
	int ruleIndex = -1;	/* the rule of the declarations read last, one after the other */

	for (int i = 0; i < count; i++) {
		const W_CSSItem *item = &items[i];

		if (item->type == W_CSSItemDeclaration) {
			/* declarations go to the style rule they are in (Nesting 3.2: those after a nested rule are a
			 * rule of their own); at the top of a sheet there is none */
			if (parent == NULL)
				continue;
			if (ruleIndex < 0) {
				newRule(s->c, parent, s->origin, layer);
				ruleIndex = s->c->ruleCount - 1;
			}
			addDeclaration(s->c, &s->c->rules[ruleIndex], &item->declaration);
			continue;
		}
		if (item->type != W_CSSItemRule)
			continue;
		ruleIndex = -1;
		if (item->rule.type == W_CSSQualifiedRule) {
			readStyleRule(s, &item->rule, parent, layer, depth);
		} else if (isAtRule(item, "media")) {
			if (item->rule.hasBlock && W_CSSMediaListMatches(&item->rule.prelude, &s->c->options.media))
				readBlock(s, &item->rule, parent, layer, depth);
		} else if (isAtRule(item, "supports")) {
			if (item->rule.hasBlock && W_CSSSupports(&item->rule.prelude))
				readBlock(s, &item->rule, parent, layer, depth);
		} else if (isAtRule(item, "layer")) {
			int k = 0;

			if (item->rule.hasBlock) {
				/* one name, or none: an anonymous layer */
				int into;

				if (blank(&item->rule.prelude)) {
					into = addLayer(s->c, layer, NULL, 0);
				} else {
					into = readLayerName(s->c, layer, &item->rule.prelude, &k);
					while (k < item->rule.prelude.count
					       && item->rule.prelude.items[k].type == W_CSSWhitespace)
						k++;
					if (k != item->rule.prelude.count)
						into = -1;
				}
				if (into >= 0)
					readBlock(s, &item->rule, parent, into, depth);
			} else if (parent == NULL) {
				/* a statement: the names, in their order */
				while (k < item->rule.prelude.count) {
					if (readLayerName(s->c, layer, &item->rule.prelude, &k) < 0)
						break;
					while (k < item->rule.prelude.count
					       && (item->rule.prelude.items[k].type == W_CSSWhitespace
						   || item->rule.prelude.items[k].type == W_CSSComma))
						k++;
				}
			}
		} else if (isAtRule(item, "import") && parent == NULL && depth == 0) {
			readImport(s, &item->rule, layer);
		} else if (isAtRule(item, "namespace") && parent == NULL && depth == 0) {
			readNamespace(s, &item->rule);
		} else if (isAtRule(item, "property") && parent == NULL) {
			readProperty(s, &item->rule);
		}
		/* @font-face, @keyframes, @page, @counter-style, @scope, @container...: not read here yet */
	}
}

static void readSheet(W_CSSCascade *c, W_CSSOrigin origin, const char *text, const char *url, int layer, int depth)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSItemList items = { 0 };
	Sheet s;

	memset(&s, 0, sizeof(s));
	s.c = c;
	s.source = source;
	s.origin = origin;
	s.url = url;
	s.depth = depth;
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
			readItems(&s, item, 1, NULL, layer, 0);
		}
	}
	W_FreeCSSItems(&items);
	W_FreeCSSSource(source);
	wfree(s.defaultNamespace);
	for (int i = 0; i < s.prefixCount; i++) {
		wfree((char *)s.prefixes[i].prefix);
		wfree((char *)s.prefixes[i].uri);
	}
	wfree(s.prefixes);
}

void W_CSSCascadeAddText(W_CSSCascade *c, W_CSSOrigin origin, const char *text, const char *url)
{
	readSheet(c, origin, text, url, (int)origin, 0);
}

/* the text of an element's children */
static char *childText(const W_DomNode *element)
{
	size_t n = 0;
	char *text;

	for (const W_DomNode *k = element->first; k; k = k->next)
		if (k->type == W_DomText)
			n += k->length;
	text = wmalloc(n + 1);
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
	for (const W_DomNode *n = document; n;) {
		if (n->type == W_DomElement && W_DomIsHTML(n, "style") && mediaApplies(c, n)) {
			const char *type = W_DomAttributeValue(n, "type");

			if (type == NULL || *type == 0 || sameName(type, "text/css")) {
				char *text = childText(n);

				W_CSSCascadeAddText(c, W_CSSOriginAuthor, text, base);
				wfree(text);
			}
		} else if (n->type == W_DomElement && W_DomIsHTML(n, "link") && c->options.load
			   && hasToken(W_DomAttributeValue(n, "rel"), "stylesheet")
			   && !hasToken(W_DomAttributeValue(n, "rel"), "alternate") && mediaApplies(c, n)
			   && W_DomAttributeValue(n, "href")) {
			char *text = c->options.load(c->options.data, W_DomAttributeValue(n, "href"), base);

			if (text) {
				W_CSSCascadeAddText(c, W_CSSOriginAuthor, text, W_DomAttributeValue(n, "href"));
				wfree(text);
			}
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

/* ------------------------------------------------------------------ */
/* Sorting (Cascade 5, 6.1)                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	const Declaration *d;
	int precedence;		/* origin and importance */
	int attached;		/* of the style attribute */
	int layer;		/* rank; reversed for !important */
	unsigned specificity;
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
	return x->d->order < y->d->order ? -1 : x->d->order > y->d->order;
}

typedef struct {
	Entry *items;
	int count, capacity;
} Entries;

static void addEntries(W_CSSCascade *c, Entries *e, const Rule *r, unsigned specificity, int attached)
{
	for (int i = 0; i < r->count; i++) {
		const Declaration *d = &r->declarations[i];
		Entry *x;

		if (e->count == e->capacity) {
			e->capacity = e->capacity ? e->capacity * 2 : 64;
			e->items = wrealloc(e->items, sizeof(Entry) * (size_t)e->capacity);
		}
		x = &e->items[e->count++];
		x->d = d;
		/* normal: user agent, user, author; important: author, user, user agent */
		x->precedence = d->important ? 5 - (int)r->origin : (int)r->origin;
		x->attached = attached;
		x->layer = d->important ? -c->layers[r->layer].rank : c->layers[r->layer].rank;
		x->specificity = specificity;
		x->origin = (int)r->origin;
		x->layerIndex = r->layer;
	}
}

/* ------------------------------------------------------------------ */
/* Computing a style                                                  */
/* ------------------------------------------------------------------ */

/* what the cascade gave a property: its entries from the highest */
typedef struct {
	int *entries;
	int count, capacity;
} Candidates;

static void addCandidate(Candidates *c, int entry)
{
	if (c->count == c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : 4;
		c->entries = wrealloc(c->entries, sizeof(int) * (size_t)c->capacity);
	}
	c->entries[c->count++] = entry;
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

static int findCustom(const W_CSSStyle *s, const char *name)
{
	for (int i = 0; i < s->customCount; i++)
		if (strcmp(s->customs[i].name, name) == 0)
			return i;
	return -1;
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
				wfree(syntax);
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
						mutable->text = wstrdup(parts[1]->text);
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
		out = wmalloc(sizeof(W_CSSValueList));
		s.w = w;
		s.total = 0;
		s.depth = 0;
		if (substitute(&s, declared, out) && w->state[index] == 1) {
			custom->value = out;
			custom->owned = 1;
		} else {
			W_FreeCSSValues(out);
			wfree(out);
			custom->value = NULL;
		}
	} else {
		custom->value = declared;
	}
	/* registered: the value must match the syntax, else it is the initial value (invalid at computed-value time) */
	if (r && strcmp(r->syntax, "*") != 0 && (custom->value == NULL || !W_CSSValueMatchesSyntax(r->syntax, custom->value))) {
		if (custom->owned) {
			W_FreeCSSValues((W_CSSValueList *)custom->value);
			wfree((W_CSSValueList *)custom->value);
			custom->owned = 0;
		}
		custom->value = r->hasInitial ? &r->initial : NULL;
	}
	w->stackCount--;
	if (w->state[index] == 3 && custom->owned) {
		W_FreeCSSValues((W_CSSValueList *)custom->value);
		wfree((W_CSSValueList *)custom->value);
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

/* a property set to keyword (or to nothing: KeywordUnset) by defaulting (7) */
static void setDefault(Work *w, int property, Keyword k)
{
	int inherited = W_CSSProperties[property].inherited;

	if (k == KeywordInherit || ((k == KeywordUnset || k == KeywordRevert || k == KeywordRevertLayer) && inherited)) {
		w->style->values[property] = w->parent ? w->parent->values[property] : initialOf(w->c, property);
		return;
	}
	w->style->values[property] = initialOf(w->c, property);
}

/* a pending value substituted: the property's value from it, or unset when it is not valid then */
static void setPending(Work *w, int property, const Declaration *d)
{
	W_CSSValueList *value = wmalloc(sizeof(W_CSSValueList));
	Substitution s = { w, 0, 0 };
	Keyword k;

	if (!substitute(&s, &d->value, value)) {
		W_FreeCSSValues(value);
		wfree(value);
		setDefault(w, property, KeywordUnset);
		return;
	}
	k = wideKeyword(value);
	if (k != KeywordNone) {
		W_FreeCSSValues(value);
		wfree(value);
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
			wfree(value);
			setDefault(w, property, KeywordUnset);
			return;
		}
		k = wideKeyword(value);
		if (k != KeywordNone) {
			W_FreeCSSValues(value);
			wfree(value);
			setDefault(w, property, k == KeywordInitial ? KeywordInitial
					       : k == KeywordInherit ? KeywordInherit : KeywordUnset);
			return;
		}
	} else if (W_CSSPropertyValueValidity(W_CSS_STRING(W_CSSProperties[property].name), value) != W_CSSValueValid) {
		W_FreeCSSValues(value);
		wfree(value);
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
	for (int i = 0; i < items.count; i++)
		if (items.items[i].type == W_CSSItemDeclaration)
			addDeclaration(c, &style->attributeRule, &items.items[i].declaration);
	W_FreeCSSItems(&items);
	W_FreeCSSSource(source);
}

W_CSSStyle *W_CSSComputeStyle(W_CSSCascade *c, const W_DomNode *element, const W_CSSStyle *parent,
			      W_CSSPseudoElement pseudo)
{
	W_CSSStyle *style = wmalloc(sizeof(W_CSSStyle));
	W_CSSMatchContext context;
	Entries entries = { 0 };
	Candidates *byProperty;
	Candidates *byCustom = NULL;
	char **customNames = NULL;
	int customCount = 0;
	Work w;

	rankAll(c);
	style->values = wmalloc(sizeof(W_CSSValueList *) * (size_t)W_CSSPropertyCount);
	style->owned = wmalloc((size_t)W_CSSPropertyCount);
	W_InitCSSMatchContext(&context, element);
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
	for (int i = 0; i < c->ruleCount; i++) {
		const Rule *r = &c->rules[i];
		unsigned specificity = 0;
		int matched = 0;

		for (int k = 0; k < r->selectors->count; k++) {
			const W_CSSSelector *sel = &r->selectors->selectors[k];

			if (W_CSSSelectorPseudoElement(sel) != pseudo || (matched && sel->specificity <= specificity))
				continue;
			if (W_CSSSelectorMatches(sel, element, &context)) {
				matched = 1;
				specificity = sel->specificity;
			}
		}
		if (matched)
			addEntries(c, &entries, r, specificity, 0);
	}
	if (pseudo == W_CSSNoPseudoElement) {
		readStyleAttribute(c, style, element);
		if (style->hasAttributeRule)
			addEntries(c, &entries, &style->attributeRule, 0, 1);
	}
	if (entries.count > 1)
		qsort(entries.items, (size_t)entries.count, sizeof(Entry), compareEntries);

	/* each property's entries, from the highest */
	byProperty = wmalloc(sizeof(Candidates) * (size_t)W_CSSPropertyCount);
	for (int i = entries.count - 1; i >= 0; i--) {
		const Declaration *d = entries.items[i].d;

		if (d->property >= 0) {
			addCandidate(&byProperty[d->property], i);
			continue;
		}
		{
			int k = 0;

			while (k < customCount && strcmp(customNames[k], d->custom) != 0)
				k++;
			if (k == customCount) {
				customNames = wrealloc(customNames, sizeof(char *) * (size_t)(customCount + 1));
				byCustom = wrealloc(byCustom, sizeof(Candidates) * (size_t)(customCount + 1));
				memset(&byCustom[customCount], 0, sizeof(Candidates));
				customNames[customCount++] = d->custom;
			}
			addCandidate(&byCustom[k], i);
		}
	}

	w.c = c;
	w.style = style;
	w.parent = parent;
	w.element = element;

	/* custom properties: inherited unless registered otherwise, then those the cascade gives, then worked out */
	if (parent) {
		for (int i = 0; i < parent->customCount; i++) {
			const Registration *r = registration(c, parent->customs[i].name);

			if (r && !r->inherits)
				continue;
			style->customs = wrealloc(style->customs, sizeof(Custom) * (size_t)(style->customCount + 1));
			style->customs[style->customCount].name = wstrdup(parent->customs[i].name);
			style->customs[style->customCount].value = parent->customs[i].value;
			style->customs[style->customCount].owned = 0;
			style->customCount++;
		}
	}
	w.declared = wmalloc(sizeof(W_CSSValueList *) * (size_t)(style->customCount + customCount + 1));
	w.state = wmalloc((size_t)(style->customCount + customCount + 1));
	w.stack = wmalloc(sizeof(int) * (size_t)(style->customCount + customCount + 1));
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
			style->customs = wrealloc(style->customs, sizeof(Custom) * (size_t)style->customCount);
			style->customs[i].name = wstrdup(customNames[k]);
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
			style->customs = wrealloc(style->customs, sizeof(Custom) * (size_t)(style->customCount + 1));
			style->customs[style->customCount].name = wstrdup(r->name);
			style->customs[style->customCount].value = &r->initial;
			style->customs[style->customCount].owned = 0;
			style->customCount++;
		}
	}
	wfree(w.state);
	wfree(w.stack);
	w.state = NULL;

	/* the other properties */
	for (int p = 0; p < W_CSSPropertyCount; p++) {
		int win;
		const Declaration *d;
		Keyword k;

		if (W_CSSIsShorthand(p) || W_CSSProperties[p].aliasOf) {
			style->values[p] = NULL;
			continue;
		}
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

	for (int p = 0; p < W_CSSPropertyCount; p++)
		wfree(byProperty[p].entries);
	wfree(byProperty);
	for (int k = 0; k < customCount; k++)
		wfree(byCustom[k].entries);
	wfree(byCustom);
	wfree(customNames);
	wfree(w.declared);
	wfree(entries.items);
	return style;
}

void W_FreeCSSStyle(W_CSSStyle *style)
{
	if (style == NULL)
		return;
	for (int p = 0; p < W_CSSPropertyCount; p++) {
		if (style->owned[p]) {
			W_FreeCSSValues((W_CSSValueList *)style->values[p]);
			wfree((W_CSSValueList *)style->values[p]);
		}
	}
	for (int i = 0; i < style->customCount; i++) {
		if (style->customs[i].owned) {
			W_FreeCSSValues((W_CSSValueList *)style->customs[i].value);
			wfree((W_CSSValueList *)style->customs[i].value);
		}
		wfree(style->customs[i].name);
	}
	wfree(style->customs);
	if (style->hasAttributeRule)
		freeRule(&style->attributeRule);
	wfree(style->values);
	wfree(style->owned);
	wfree(style);
}

const W_CSSValueList *W_CSSStyleValue(const W_CSSStyle *style, int property)
{
	static const W_CSSValueList none = { NULL, 0, 0 };

	if (property < 0 || property >= W_CSSPropertyCount || style->values[property] == NULL)
		return &none;
	return style->values[property];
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
		char *joined = wmalloc(length);

		snprintf(joined, length, "%s%s%s: %s", text ? text : "", text ? "; " : "", longhand, value);
		wfree(text);
		wfree(value);
		text = joined;
	}
	return text ? text : wstrdup("");
}
