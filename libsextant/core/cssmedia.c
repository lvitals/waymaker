/*
 * cssmedia.c -- media queries and @supports conditions
 *
 * Both are conditions of "not", "and" and "or" over parenthesized tests,
 * read from the component values without their whitespace. A media
 * condition is three-valued (Media Queries 4, 3.3): true, false or
 * Unknown, by Kleene's logic.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "cssmediaP.h"
#include "cssgrammarP.h"
#include "cssselectorP.h"

#include "webbaseP.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_DEPTH 64

enum { No = 0, Yes = 1, Unknown = -1 };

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

/* values without whitespace */
typedef struct {
	const W_CSSValue **items;
	int count;
} Values;

static Values strip(const W_CSSValueList *list)
{
	Values v;

	v.items = SX_Alloc(sizeof(W_CSSValue *) * (size_t)(list->count + 1));
	v.count = 0;
	for (int i = 0; i < list->count; i++)
		if (list->items[i].type != W_CSSWhitespace)
			v.items[v.count++] = &list->items[i];
	return v;
}

static int isIdent(const W_CSSValue *v, const char *name)
{
	return v->type == W_CSSIdent && sameName(v->text, name);
}

static int isDelim(const W_CSSValue *v, unsigned c)
{
	return v->type == W_CSSDelim && v->delim == c;
}

static int isParenBlock(const W_CSSValue *v)
{
	return v->type == W_CSSBlock && v->bracket == W_CSSOpenParen;
}

static int not3(int a)
{
	return a == Unknown ? Unknown : !a;
}

static int and3(int a, int b)
{
	if (a == No || b == No)
		return No;
	return a == Unknown || b == Unknown ? Unknown : Yes;
}

static int or3(int a, int b)
{
	if (a == Yes || b == Yes)
		return Yes;
	return a == Unknown || b == Unknown ? Unknown : No;
}

/*
 * A condition: "not <test>", or tests joined by "and", or by "or"
 * (never both without parentheses). test reads one parenthesized test
 * (or a function) and gives its value; -2 when the values are not one.
 * withoutOr: <media-condition-without-or>.
 */
typedef int (*TestFn)(const W_CSSValue *v, const void *data, int depth);

static int condition(const W_CSSValue *const *items, int count, TestFn test, const void *data, int withoutOr,
		     int depth)
{
	int value, joiner = 0;	/* 'a' and, 'o' or */

	if (count == 0 || depth > MAX_DEPTH)
		return -2;
	if (isIdent(items[0], "not")) {
		if (count != 2)
			return -2;
		value = test(items[1], data, depth + 1);
		return value == -2 ? -2 : not3(value);
	}
	value = test(items[0], data, depth + 1);
	if (value == -2)
		return -2;
	for (int i = 1; i < count; i += 2) {
		int next, op;

		if (i + 1 >= count)
			return -2;
		if (isIdent(items[i], "and"))
			op = 'a';
		else if (isIdent(items[i], "or") && !withoutOr)
			op = 'o';
		else
			return -2;
		if (joiner && op != joiner)
			return -2;
		joiner = op;
		next = test(items[i + 1], data, depth + 1);
		if (next == -2)
			return -2;
		value = op == 'a' ? and3(value, next) : or3(value, next);
	}
	return value;
}

/* ------------------------------------------------------------------ */
/* Media features (Media Queries 4, 4; Level 5)                       */
/* ------------------------------------------------------------------ */

typedef enum {
	Range,			/* compared: a number, a length, a ratio, a resolution */
	Discrete		/* a keyword */
} FeatureKind;

typedef enum {
	ValueLength,
	ValueRatio,
	ValueResolution,
	ValueInteger
} ValueKind;

static const struct {
	const char *name;
	ValueKind kind;
} rangeFeatures[] = {
	{ "width", ValueLength }, { "height", ValueLength }, { "aspect-ratio", ValueRatio },
	{ "inline-size", ValueLength }, { "block-size", ValueLength },
	{ "device-width", ValueLength }, { "device-height", ValueLength }, { "device-aspect-ratio", ValueRatio },
	{ "resolution", ValueResolution }, { "color", ValueInteger }, { "color-index", ValueInteger },
	{ "monochrome", ValueInteger },
};

/* the environment's value of a range feature, -1 when it has none */
static double rangeValue(const W_CSSMediaEnvironment *e, const char *name)
{
	double dw = e->deviceWidth > 0 ? e->deviceWidth : e->width;
	double dh = e->deviceHeight > 0 ? e->deviceHeight : e->height;

	if (sameName(name, "width"))
		return e->width;
	if (sameName(name, "height"))
		return e->height;
	if (e->container && sameName(name, "inline-size"))
		return e->width;
	if (e->container && sameName(name, "block-size"))
		return e->height;
	if (sameName(name, "inline-size") || sameName(name, "block-size"))
		return -1;	/* not a media feature */
	if (sameName(name, "aspect-ratio"))
		return e->height > 0 ? e->width / e->height : -1;
	if (sameName(name, "device-width"))
		return dw;
	if (sameName(name, "device-height"))
		return dh;
	if (sameName(name, "device-aspect-ratio"))
		return dh > 0 ? dw / dh : -1;
	if (sameName(name, "resolution"))
		return e->resolution > 0 ? e->resolution : 1;
	if (sameName(name, "color"))
		return e->color;
	if (sameName(name, "color-index"))
		return e->colorIndex;
	if (sameName(name, "monochrome"))
		return e->monochrome;
	return -1;
}

static int rangeFeature(const char *name, ValueKind *kind)
{
	for (size_t i = 0; i < COUNT(rangeFeatures); i++) {
		if (sameName(name, rangeFeatures[i].name)) {
			*kind = rangeFeatures[i].kind;
			return 1;
		}
	}
	return 0;
}

/* a discrete feature of Level 4 or 5 known here, or given by the caller: its value, NULL when unknown */
static const char *discreteValue(const W_CSSMediaEnvironment *e, const char *name)
{
	char lower[64];
	size_t n = strlen(name);

	if (n >= sizeof(lower))
		return NULL;
	for (size_t i = 0; i <= n; i++)
		lower[i] = (char)lowerASCII((unsigned char)name[i]);
	if (strcmp(lower, "orientation") == 0 && (e->width < 0 || e->height < 0))
		return NULL;
	if (strcmp(lower, "orientation") == 0)
		return e->height >= e->width ? "portrait" : "landscape";
	if (strcmp(lower, "grid") == 0)
		return e->grid ? "1" : "0";
	return e->feature ? e->feature(e->data, lower) : NULL;
}

/* a <mf-value>: its number in the feature's unit (px, dppx, a ratio); 0 when it is not one of the kind */
static int readValue(const W_CSSValue *const *items, int count, ValueKind kind, const W_CSSMediaEnvironment *e,
		     double *out)
{
	double em = e->fontSize > 0 ? e->fontSize : 16;

	if (kind == ValueRatio) {
		/* <ratio>: <number [0,∞]> [ / <number [0,∞]> ]? */
		if (count == 1 && items[0]->type == W_CSSNumber && items[0]->number >= 0) {
			*out = items[0]->number;
			return 1;
		}
		if (count == 3 && items[0]->type == W_CSSNumber && isDelim(items[1], '/')
		    && items[2]->type == W_CSSNumber && items[0]->number >= 0 && items[2]->number >= 0) {
			*out = items[2]->number == 0 ? HUGE_VAL : items[0]->number / items[2]->number;
			return 1;
		}
		return 0;
	}
	if (count != 1)
		return 0;
	if (kind == ValueInteger) {
		if (items[0]->type != W_CSSNumber || !items[0]->integer)
			return 0;
		*out = items[0]->number;
		return 1;
	}
	if (kind == ValueLength && items[0]->type == W_CSSNumber && items[0]->number == 0) {
		*out = 0;
		return 1;
	}
	if (items[0]->type != W_CSSDimension)
		return 0;
	if (kind == ValueResolution) {
		static const struct {
			const char *unit;
			double dppx;
		} units[] = { { "dppx", 1 }, { "x", 1 }, { "dpi", 1 / 96.0 }, { "dpcm", 2.54 / 96 } };

		for (size_t i = 0; i < COUNT(units); i++) {
			if (sameName(items[0]->text, units[i].unit)) {
				*out = items[0]->number * units[i].dppx;
				return 1;
			}
		}
		return 0;
	}
	{
		/* the relative units against the initial values (1.3); x-height and ch as 0.5em, as Values 4 says
		 * where they cannot be measured */
		static const struct {
			const char *unit;
			double px;
			int relative;	/* 1 em, 2 viewport width, 3 viewport height, 4 vmin, 5 vmax */
		} units[] = {
			{ "px", 1, 0 }, { "cm", 96 / 2.54, 0 }, { "mm", 96 / 25.4, 0 }, { "q", 96 / 101.6, 0 },
			{ "in", 96, 0 }, { "pt", 96.0 / 72, 0 }, { "pc", 16, 0 }, { "em", 1, 1 }, { "rem", 1, 1 },
			{ "ex", 0.5, 1 }, { "rex", 0.5, 1 }, { "ch", 0.5, 1 }, { "rch", 0.5, 1 }, { "cap", 0.7, 1 },
			{ "ic", 1, 1 }, { "lh", 1.2, 1 }, { "rlh", 1.2, 1 },
			{ "vw", 0.01, 2 }, { "svw", 0.01, 2 }, { "lvw", 0.01, 2 }, { "dvw", 0.01, 2 },
			{ "vh", 0.01, 3 }, { "svh", 0.01, 3 }, { "lvh", 0.01, 3 }, { "dvh", 0.01, 3 },
			{ "vi", 0.01, 2 }, { "vb", 0.01, 3 }, { "vmin", 0.01, 4 }, { "vmax", 0.01, 5 },
		};

		for (size_t i = 0; i < COUNT(units); i++) {
			double base;

			if (!sameName(items[0]->text, units[i].unit))
				continue;
			switch (units[i].relative) {
			case 1:
				base = em;
				break;
			case 2:
				base = e->width;
				break;
			case 3:
				base = e->height;
				break;
			case 4:
				base = e->width < e->height ? e->width : e->height;
				break;
			case 5:
				base = e->width > e->height ? e->width : e->height;
				break;
			default:
				base = 1;
			}
			*out = items[0]->number * units[i].px * base;
			return 1;
		}
	}
	return 0;
}

/* a comparison at i ("<", "<=", ">", ">=", "="): its length in values, 0 when none */
static int comparison(const W_CSSValue *const *items, int count, int i, char *op)
{
	if (i >= count || items[i]->type != W_CSSDelim)
		return 0;
	if (items[i]->delim == '=') {
		*op = '=';
		return 1;
	}
	if (items[i]->delim != '<' && items[i]->delim != '>')
		return 0;
	if (i + 1 < count && isDelim(items[i + 1], '=')) {
		*op = items[i]->delim == '<' ? 'l' : 'g';	/* <=, >= */
		return 2;
	}
	*op = (char)items[i]->delim;
	return 1;
}

static int compare(double a, char op, double b)
{
	const double epsilon = 1e-9 * (fabs(a) + fabs(b) + 1);

	switch (op) {
	case '<':
		return a < b - epsilon;
	case '>':
		return a > b + epsilon;
	case 'l':
		return a <= b + epsilon;
	case 'g':
		return a >= b - epsilon;
	default:
		return fabs(a - b) <= epsilon;
	}
}

static char reverseOp(char op)
{
	switch (op) {
	case '<':
		return '>';
	case '>':
		return '<';
	case 'l':
		return 'g';
	case 'g':
		return 'l';
	default:
		return op;
	}
}

/* a <media-feature> inside its parentheses: its value, -2 when the values are not one */
static int mediaFeature(const W_CSSValue *const *items, int count, const W_CSSMediaEnvironment *e)
{
	ValueKind kind;
	double have, want;

	if (count == 0)
		return -2;
	if (count == 1 && items[0]->type == W_CSSIdent) {
		/* boolean context: the value is not 0, "none" or the like (4.1) */
		const char *name = items[0]->text;
		const char *discrete;

		if (rangeFeature(name, &kind)) {
			have = rangeValue(e, name);
			return have < 0 ? Unknown : have != 0;
		}
		discrete = discreteValue(e, name);
		if (discrete == NULL)
			return Unknown;
		return !(strcmp(discrete, "none") == 0 || strcmp(discrete, "0") == 0
			 || strcmp(discrete, "no-preference") == 0);
	}
	if (count >= 3 && items[0]->type == W_CSSIdent && items[1]->type == W_CSSColon) {
		/* <mf-plain>: name: value, min-name, max-name */
		const char *name = items[0]->text;
		char op = '=';

		if (strncmp(name, "min-", 4) == 0 || strncmp(name, "MIN-", 4) == 0) {
			name += 4;
			op = 'g';
		} else if (strncmp(name, "max-", 4) == 0 || strncmp(name, "MAX-", 4) == 0) {
			name += 4;
			op = 'l';
		}
		if (rangeFeature(name, &kind)) {
			if (!readValue(items + 2, count - 2, kind, e, &want))
				return -2;
			have = rangeValue(e, name);
			return have < 0 ? Unknown : compare(have, op, want);
		}
		if (op != '=' || count != 3 || items[2]->type != W_CSSIdent) {
			if (op == '=' && count == 3 && items[2]->type == W_CSSNumber) {
				/* a discrete feature of numbers (grid: 0 or 1) */
				const char *discrete = discreteValue(e, name);
				char number[16];

				if (discrete == NULL)
					return Unknown;
				snprintf(number, sizeof(number), "%g", items[2]->number);
				return strcmp(discrete, number) == 0;
			}
			return Unknown;
		}
		{
			const char *discrete = discreteValue(e, name);

			if (discrete == NULL)
				return Unknown;
			return sameName(items[2]->text, discrete);
		}
	}
	{
		/* <mf-range>: name op value, value op name, value op name op value */
		int nameAt = -1;
		char op1 = 0, op2 = 0;

		for (int i = 0; i < count; i++)
			if (items[i]->type == W_CSSIdent && rangeFeature(items[i]->text, &kind))
				nameAt = i;
		if (nameAt < 0) {
			for (int i = 0; i < count; i++)
				if (items[i]->type == W_CSSIdent && !isIdent(items[i], "infinity"))
					return Unknown;	/* a feature not known: a range of it is unknown */
			return -2;
		}
		have = rangeValue(e, items[nameAt]->text);
		if (nameAt == 0) {
			int n = comparison(items, count, 1, &op1);

			if (n == 0 || !readValue(items + 1 + n, count - 1 - n, kind, e, &want))
				return -2;
			return have < 0 ? Unknown : compare(have, op1, want);
		}
		{
			/* value op name [op value] */
			int n1 = 0, n2 = 0, k;
			double low, high;

			for (k = nameAt - 1; k >= 0 && items[k]->type == W_CSSDelim; k--)
				;
			n1 = comparison(items, count, k + 1, &op1);
			if (n1 == 0 || k + 1 + n1 != nameAt || !readValue(items, k + 1, kind, e, &low))
				return -2;
			if (nameAt + 1 == count)
				return have < 0 ? Unknown : compare(have, reverseOp(op1), low);
			n2 = comparison(items, count, nameAt + 1, &op2);
			if (n2 == 0 || !readValue(items + nameAt + 1 + n2, count - nameAt - 1 - n2, kind, e, &high))
				return -2;
			/* both the same way: a < name < b, a > name > b */
			if (op1 == '=' || op2 == '=' || ((op1 == '<' || op1 == 'l') != (op2 == '<' || op2 == 'l')))
				return -2;
			if (have < 0)
				return Unknown;
			return compare(low, op1, have) && compare(have, op2, high);
		}
	}
}

static int mediaInParens(const W_CSSValue *v, const void *data, int depth);

/* a <media-in-parens>'s contents: a condition, or a feature */
static int mediaParens(const W_CSSValueList *contents, const W_CSSMediaEnvironment *e, int depth)
{
	Values v = strip(contents);
	int r = condition(v.items, v.count, mediaInParens, e, 0, depth);

	if (r == -2)
		r = mediaFeature(v.items, v.count, e);
	if (r == -2)
		r = Unknown;	/* <general-enclosed> */
	SX_Free(v.items);
	return r;
}

static int mediaInParens(const W_CSSValue *v, const void *data, int depth)
{
	if (isParenBlock(v))
		return mediaParens(&v->values, data, depth);
	if (v->type == W_CSSFunction)
		return Unknown;	/* <general-enclosed> */
	return -2;
}

static const char *const reservedTypes[] = { "only", "not", "and", "or", "layer" };

static int isMediaType(const W_CSSValue *v)
{
	if (v->type != W_CSSIdent)
		return 0;
	for (size_t i = 0; i < COUNT(reservedTypes); i++)
		if (sameName(v->text, reservedTypes[i]))
			return 0;
	return 1;
}

/* one <media-query>: its value, -2 when it does not parse */
static int mediaQuery(const W_CSSValue *const *items, int count, const W_CSSMediaEnvironment *e)
{
	int i = 0, negate = 0, typeMatches;
	const char *type;

	if (count == 0)
		return -2;
	if (!(isIdent(items[0], "not") || isIdent(items[0], "only") || isMediaType(items[0])))
		return condition(items, count, mediaInParens, e, 0, 0);
	if (isIdent(items[0], "not") && count >= 2 && !isMediaType(items[1]))
		return condition(items, count, mediaInParens, e, 0, 0);
	if (isIdent(items[0], "not") || isIdent(items[0], "only")) {
		negate = isIdent(items[0], "not");
		i = 1;
	}
	if (i >= count || !isMediaType(items[i]))
		return -2;
	type = items[i]->text;
	/* the media types of Level 4: all, print, screen; the deprecated ones match nothing (2.3) */
	typeMatches = sameName(type, "all") || (e->type && sameName(type, e->type));
	i++;
	if (i < count) {
		int c;

		if (!isIdent(items[i], "and") || i + 1 >= count)
			return -2;
		c = condition(items + i + 1, count - i - 1, mediaInParens, e, 1, 0);
		if (c == -2)
			return -2;
		typeMatches = and3(typeMatches, c);
	}
	if (typeMatches == Unknown)
		return No;	/* unknown is false at the top; not unknown too (3.3) */
	return negate ? !typeMatches : typeMatches;
}

/* each query of the list: fn(value of it, -2 malformed) */
static int eachQuery(const W_CSSValueList *queries, const W_CSSMediaEnvironment *e, int validOnly)
{
	Values v = strip(queries);
	int any = 0, valid = 1, from = 0;

	if (v.count == 0) {
		SX_Free(v.items);
		return 1;
	}
	for (int i = 0; i <= v.count; i++) {
		int r;

		if (i < v.count && v.items[i]->type != W_CSSComma)
			continue;
		r = mediaQuery(v.items + from, i - from, e);
		if (r == -2)
			valid = 0;	/* "not all" */
		else if (r == Yes)
			any = 1;
		from = i + 1;
	}
	SX_Free(v.items);
	return validOnly ? valid : any;
}

int W_CSSMediaListMatches(const W_CSSValueList *queries, const W_CSSMediaEnvironment *environment)
{
	return eachQuery(queries, environment, 0);
}

int W_CSSMediaListValid(const W_CSSValueList *queries)
{
	W_CSSMediaEnvironment none;

	memset(&none, 0, sizeof(none));
	return eachQuery(queries, &none, 1);
}

int W_CSSMediaTextMatches(const char *text, const W_CSSMediaEnvironment *environment)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSValueList values = { 0 };
	int r;

	W_ParseCSSComponentValues(source, &values);
	r = W_CSSMediaListMatches(&values, environment);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	return r;
}

/* ------------------------------------------------------------------ */
/* @supports (CSS Conditional 3, 8; 4; 5)                             */
/* ------------------------------------------------------------------ */

/* "( property: value )": the value valid for the property */
static int supportsDeclaration(const W_CSSValueList *contents)
{
	W_CSSValueList value = { 0 };
	int i = 0, end = contents->count, r;
	const char *name;

	while (i < end && contents->items[i].type == W_CSSWhitespace)
		i++;
	if (i >= end || contents->items[i].type != W_CSSIdent)
		return -2;
	name = contents->items[i].text;
	i++;
	while (i < end && contents->items[i].type == W_CSSWhitespace)
		i++;
	if (i >= end || contents->items[i].type != W_CSSColon)
		return -2;
	i++;
	/* "!important" at the end is allowed and left out */
	{
		int last = end - 1;

		while (last >= i && contents->items[last].type == W_CSSWhitespace)
			last--;
		if (last > i && contents->items[last].type == W_CSSIdent && sameName(contents->items[last].text, "important")) {
			int bang = last - 1;

			while (bang >= i && contents->items[bang].type == W_CSSWhitespace)
				bang--;
			if (bang >= i && isDelim(&contents->items[bang], '!'))
				end = bang;
		}
	}
	value.items = contents->items + i;
	value.count = end - i;
	r = W_CSSPropertyValueValidity(name, &value) != W_CSSValueInvalid;
	return r;
}

static int supportsInParens(const W_CSSValue *v, const void *data, int depth)
{
	(void)data;
	if (isParenBlock(v)) {
		Values inner = strip(&v->values);
		int r = condition(inner.items, inner.count, supportsInParens, NULL, 0, depth);

		SX_Free(inner.items);
		if (r == -2)
			r = supportsDeclaration(&v->values);
		return r == -2 ? No : r;	/* <general-enclosed>: false */
	}
	if (v->type == W_CSSFunction) {
		if (sameName(v->text, "selector")) {
			char *text = W_CSSValuesText(&v->values);
			W_CSSSelectorList *list = W_ParseCSSSelectorText(text, NULL);
			int r = list != NULL && list->forgivenCount == 0;

			W_FreeCSSSelectorList(list);
			SX_Free(text);
			return r;
		}
		return No;	/* font-tech(), font-format(), what is not known */
	}
	return -2;
}

int W_CSSSupports(const W_CSSValueList *conditionValues)
{
	Values v = strip(conditionValues);
	int r = condition(v.items, v.count, supportsInParens, NULL, 0, 0);

	SX_Free(v.items);
	return r == Yes;
}

int W_CSSSupportsImport(const W_CSSValueList *arguments)
{
	Values v = strip(arguments);
	int r = condition(v.items, v.count, supportsInParens, NULL, 0, 0);

	SX_Free(v.items);
	if (r == -2)
		r = supportsDeclaration(arguments);
	return r == Yes;
}

/* ------------------------------------------------------------------ */
/* Container queries (Containment 3, 6)                               */
/* ------------------------------------------------------------------ */

typedef struct {
	const W_CSSContainerQuery *query;
	W_CSSMediaEnvironment size;
} ContainerWork;

static int containerInParens(const W_CSSValue *v, const void *data, int depth)
{
	const ContainerWork *w = data;

	if (isParenBlock(v)) {
		Values inner = strip(&v->values);
		int r = condition(inner.items, inner.count, containerInParens, w, 0, depth);

		if (r == -2)
			r = mediaFeature(inner.items, inner.count, &w->size);
		SX_Free(inner.items);
		return r == -2 ? Unknown : r;
	}
	if (v->type == W_CSSFunction) {
		if (sameName(v->text, "style") && w->query->style) {
			/* a condition of style queries, or one */
			Values inner = strip(&v->values);
			int r = condition(inner.items, inner.count, containerInParens, w, 0, depth);

			SX_Free(inner.items);
			return r != -2 ? r : w->query->style(w->query->data, &v->values);
		}
		return Unknown;	/* scroll-state(), <general-enclosed> */
	}
	return -2;
}

int W_CSSContainerMatches(const W_CSSValueList *conditionValues, const W_CSSContainerQuery *query)
{
	ContainerWork w;
	Values v = strip(conditionValues);
	int r;

	memset(&w, 0, sizeof(w));
	w.query = query;
	w.size.container = 1;
	w.size.width = query->width;
	w.size.height = query->height;
	w.size.fontSize = query->fontSize;
	w.size.resolution = 1;
	r = v.count ? condition(v.items, v.count, containerInParens, &w, 0, 0) : Yes;
	SX_Free(v.items);
	return r == Yes;
}
