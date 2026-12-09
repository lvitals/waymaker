/*
 * csscounter.c -- counter styles (CSS Counter Styles 3)
 *
 * A counter style turns an integer into text: by its system (cyclic,
 * fixed, symbolic, alphabetic, numeric, additive), with its symbols, its
 * negative sign, the range it covers, its padding, its prefix and suffix
 * when it makes a marker, and the style it falls back to outside its
 * range or where its system cannot write the value. Styles come from
 * @counter-style rules (an "extends" one taking what it does not give
 * from the style it extends), the predefined ones from the user agent
 * sheet of csscounterdata.c, the predefined ones that are algorithms
 * (the Chinese longhand styles, ethiopic-numeric) from its tables, and
 * the anonymous ones from symbols() (4). A style whose rule is invalid,
 * or that is no style, is decimal; loops of extends and fallbacks end in
 * decimal too (3.1.7, 3.7).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csscounterP.h"

#include "webbaseP.h"

#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* how many styles an extends or a fallback chain goes through before it is taken for a loop */
#define MAX_CHAIN W_CSS_MAX_NESTING
/* the most symbols a representation is made of, its padding included: past it the style cannot write the value (a
 * value of a symbolic or additive style, or a padding, may ask for millions) */
#define MAX_SYMBOLS 1000

typedef enum {
	SystemCyclic, SystemFixed, SystemSymbolic, SystemAlphabetic, SystemNumeric, SystemAdditive, SystemComplex
} System;

typedef struct {
	System system;
	long first;			/* fixed: the first symbol's value */
	const W_CSSValue **symbols;
	int symbolCount;
	long *weights;			/* additive: each tuple's weight and symbol, by decreasing weight */
	const W_CSSValue **additive;
	int additiveCount;
	const W_CSSValue *negative[2];	/* its sign before and after; NULL: the initial "-" and nothing */
	int hasNegative;
	const W_CSSValue *prefix, *suffix;
	int hasPrefix, hasSuffix;
	const W_CSSValueList *range;	/* NULL: auto */
	long padLength;
	const W_CSSValue *padSymbol;
	char *fallback;			/* NULL: decimal */
	const W_CSSComplexCounterStyle *complex;
} Style;

typedef struct {
	char *text;
	size_t length, capacity;
} Text;

static void append(Text *t, const char *s, size_t n)
{
	if (t->length + n + 1 > t->capacity) {
		t->capacity = (t->length + n + 1) * 2;
		t->text = SX_Realloc(t->text, t->capacity);
	}
	memcpy(t->text + t->length, s, n);
	t->length += n;
	t->text[t->length] = 0;
}

static void appendCodePoint(Text *t, unsigned c)
{
	char u[4];
	size_t n;

	if (c < 0x80)
		u[0] = (char)c, n = 1;
	else if (c < 0x800)
		u[0] = (char)(0xC0 | c >> 6), u[1] = (char)(0x80 | (c & 0x3F)), n = 2;
	else if (c < 0x10000)
		u[0] = (char)(0xE0 | c >> 12), u[1] = (char)(0x80 | (c >> 6 & 0x3F)), u[2] = (char)(0x80 | (c & 0x3F)), n = 3;
	else
		u[0] = (char)(0xF0 | c >> 18), u[1] = (char)(0x80 | (c >> 12 & 0x3F)), u[2] = (char)(0x80 | (c >> 6 & 0x3F)),
		u[3] = (char)(0x80 | (c & 0x3F)), n = 4;
	append(t, u, n);
}

/* a symbol's text: a string's or an ident's; an image is not drawn here, nothing */
static const char *symbolText(const W_CSSValue *v)
{
	if (v && (v->type == W_CSSString || v->type == W_CSSIdent))
		return v->text;
	return "";
}

static void appendSymbol(Text *t, const W_CSSValue *v)
{
	const char *s = symbolText(v);

	append(t, s, strlen(s));
}

/* the code points of a text (Counter Styles 3 counts grapheme clusters: those of the symbols written so far are
 * nearly always one code point each) */
static long codePoints(const char *s)
{
	long n = 0;

	for (; *s; s++)
		n += ((unsigned char)*s & 0xC0) != 0x80;
	return n;
}

/* ---- the descriptors ---- */

static int isSpace(const W_CSSValue *v)
{
	return v->type == W_CSSWhitespace;
}

/* the values of a list but its white space, into out (at most max); their count */
static int items(const W_CSSValueList *list, const W_CSSValue **out, int max)
{
	int n = 0;

	for (int i = 0; i < list->count; i++)
		if (!isSpace(&list->items[i])) {
			if (n < max)
				out[n] = &list->items[i];
			n++;
		}
	return n;
}

static int isIdent(const W_CSSValue *v, const char *name)
{
	return v && v->type == W_CSSIdent && strcasecmp(v->text, name) == 0;
}

static int isSymbol(const W_CSSValue *v)
{
	return v->type == W_CSSString || v->type == W_CSSIdent || v->type == W_CSSURL || v->type == W_CSSFunction;
}

/* the symbols of a list of them, a new array */
static int readSymbols(const W_CSSValueList *list, const W_CSSValue ***symbols)
{
	int n = items(list, NULL, 0);

	*symbols = SX_Alloc(sizeof(W_CSSValue *) * (size_t)(n + 1));
	items(list, *symbols, n);
	for (int i = 0; i < n; i++)
		if (!isSymbol((*symbols)[i])) {
			SX_Free(*symbols);
			*symbols = NULL;
			return 0;
		}
	return n;
}

/* additive-symbols: "<integer [0,inf]> && <symbol>" separated by commas, by decreasing weight; 0 when invalid */
static int readAdditive(const W_CSSValueList *list, Style *s)
{
	int n = 0;
	long last = LONG_MAX;

	s->weights = SX_Alloc(sizeof(long) * (size_t)(list->count + 1));
	s->additive = SX_Alloc(sizeof(W_CSSValue *) * (size_t)(list->count + 1));
	for (int i = 0; i < list->count;) {
		const W_CSSValue *weight = NULL, *symbol = NULL;

		for (; i < list->count && list->items[i].type != W_CSSComma; i++) {
			const W_CSSValue *v = &list->items[i];

			if (isSpace(v))
				continue;
			if (v->type == W_CSSNumber && v->integer && weight == NULL)
				weight = v;
			else if (isSymbol(v) && symbol == NULL)
				symbol = v;
			else
				return 0;
		}
		i++;
		if (weight == NULL || symbol == NULL || weight->number < 0 || weight->number >= (double)last)
			return 0;
		last = (long)weight->number;
		s->weights[n] = last;
		s->additive[n++] = symbol;
	}
	s->additiveCount = n;
	return n > 0;
}

static const W_CSSDescriptorValue *descriptor(const W_CSSAtRuleBlock *b, const char *name)
{
	for (int i = 0; i < b->count; i++)
		if (strcasecmp(b->descriptors[i].name, name) == 0)
			return &b->descriptors[i];
	return NULL;
}

static void freeStyle(Style *s)
{
	SX_Free(s->symbols);
	SX_Free(s->weights);
	SX_Free(s->additive);
	SX_Free(s->fallback);
	memset(s, 0, sizeof(*s));
}

static const W_CSSComplexCounterStyle *complexStyle(const char *name)
{
	for (int i = 0; i < W_CSSComplexCounterStyleCount; i++) {
		const W_CSSComplexCounterStyle *c = &W_CSSComplexCounterStyles[i];

		if (strcmp(W_CSSCounterStrings + c->name, name) == 0)
			return c->alias ? complexStyle(W_CSSCounterStrings + c->alias - 1) : c;
	}
	return NULL;
}

static int isPredefined(const char *name)
{
	char rule[128];

	if (complexStyle(name))
		return 1;
	snprintf(rule, sizeof(rule), "@counter-style %s {", name);
	return strstr(W_CSSCounterStyleSheet, rule) != NULL;
}

/* the name a style is looked up by: those this specification defines ASCII lowercase (Counter Styles 3, 2) */
static char *styleName(const char *name)
{
	char *lower = SX_Strdup(name);

	for (char *p = lower; *p; p++)
		if (*p >= 'A' && *p <= 'Z')
			*p = (char)(*p - 'A' + 'a');
	if (strcmp(lower, name) != 0 && !isPredefined(lower)) {
		SX_Free(lower);
		return SX_Strdup(name);
	}
	return lower;
}

/*
 * decimal, which writes every value: what a style that is none, or whose
 * rule is invalid, or a loop, is (3.1.7, 3.7). It cannot be redefined
 * (3), so it is its definition (6.1) here.
 */
static void decimalStyle(Style *s)
{
	static W_CSSValue digits[10];
	static char text[10][2];

	freeStyle(s);
	if (digits[0].text == NULL)
		for (int i = 0; i < 10; i++) {
			text[i][0] = (char)('0' + i);
			digits[i].type = W_CSSString;
			digits[i].text = text[i];
		}
	s->system = SystemNumeric;
	s->symbols = SX_Alloc(sizeof(W_CSSValue *) * 10);
	for (int i = 0; i < 10; i++)
		s->symbols[i] = &digits[i];
	s->symbolCount = 10;
}

/* the style a name gives, its rule's descriptors over the style it extends; 0: no such style, or its rule is
 * invalid */
static int resolve(W_CSSCascade *c, const char *name, Style *s, int depth)
{
	/* decimal: its definition (3) */
	if (strcmp(name, "decimal") == 0) {
		memset(s, 0, sizeof(*s));
		decimalStyle(s);
		return 1;
	}
	const W_CSSAtRuleBlock *b = W_CSSCascadeNamedAtRule(c, "counter-style", name);
	const W_CSSDescriptorValue *d;
	const W_CSSValue *v[3];
	int extends = 0;

	memset(s, 0, sizeof(*s));
	if (b == NULL) {
		const W_CSSComplexCounterStyle *complex = complexStyle(name);

		if (complex == NULL)
			return 0;
		s->system = SystemComplex;
		s->complex = complex;
		if (complex->fallback)
			s->fallback = SX_Strdup(W_CSSCounterStrings + complex->fallback);
		return 1;
	}
	/* the system (3.1) */
	s->system = SystemSymbolic;
	if ((d = descriptor(b, "system")) != NULL) {
		int n = items(&d->value, v, 3);

		if (n >= 1 && isIdent(v[0], "extends") && n == 2 && v[1]->type == W_CSSIdent) {
			char *base = styleName(v[1]->text);

			extends = 1;
			/* a loop, or what is no style: decimal (3.1.7) */
			if (depth >= MAX_CHAIN || strcmp(base, name) == 0 || !resolve(c, base, s, depth + 1))
				decimalStyle(s);
			SX_Free(base);
		} else if (n >= 1 && isIdent(v[0], "fixed")) {
			s->system = SystemFixed;
			s->first = n == 2 && v[1]->type == W_CSSNumber && v[1]->integer ? (long)v[1]->number : 1;
		} else if (n == 1 && isIdent(v[0], "cyclic"))
			s->system = SystemCyclic;
		else if (n == 1 && isIdent(v[0], "symbolic"))
			s->system = SystemSymbolic;
		else if (n == 1 && isIdent(v[0], "alphabetic"))
			s->system = SystemAlphabetic;
		else if (n == 1 && isIdent(v[0], "numeric"))
			s->system = SystemNumeric;
		else if (n == 1 && isIdent(v[0], "additive"))
			s->system = SystemAdditive;
		else
			return 0;
	}
	if (extends) {
		/* an extends rule gives no symbols (3.1.7) */
		if (descriptor(b, "symbols") || descriptor(b, "additive-symbols")) {
			freeStyle(s);
			return 0;
		}
	} else if (s->system == SystemAdditive) {
		if ((d = descriptor(b, "additive-symbols")) == NULL || !readAdditive(&d->value, s)) {
			freeStyle(s);
			return 0;
		}
	} else {
		int least = s->system == SystemAlphabetic || s->system == SystemNumeric ? 2 : 1;

		if ((d = descriptor(b, "symbols")) == NULL || (s->symbolCount = readSymbols(&d->value, &s->symbols)) < least) {
			freeStyle(s);
			return 0;
		}
	}
	/* the others, over those extended */
	if ((d = descriptor(b, "negative")) != NULL) {
		int n = items(&d->value, v, 3);

		if (n >= 1 && n <= 2) {
			s->negative[0] = v[0];
			s->negative[1] = n == 2 ? v[1] : NULL;
			s->hasNegative = 1;
		}
	}
	if ((d = descriptor(b, "prefix")) != NULL && items(&d->value, v, 3) == 1)
		s->prefix = v[0], s->hasPrefix = 1;
	if ((d = descriptor(b, "suffix")) != NULL && items(&d->value, v, 3) == 1)
		s->suffix = v[0], s->hasSuffix = 1;
	if ((d = descriptor(b, "range")) != NULL)
		s->range = items(&d->value, v, 3) == 1 && isIdent(v[0], "auto") ? NULL : &d->value;
	if ((d = descriptor(b, "pad")) != NULL && items(&d->value, v, 3) == 2) {
		const W_CSSValue *length = v[0]->type == W_CSSNumber ? v[0] : v[1], *symbol = length == v[0] ? v[1] : v[0];

		if (length->type == W_CSSNumber && length->integer && length->number >= 0 && isSymbol(symbol)) {
			s->padLength = length->number > MAX_SYMBOLS ? MAX_SYMBOLS : (long)length->number;
			s->padSymbol = symbol;
		}
	}
	if ((d = descriptor(b, "fallback")) != NULL && items(&d->value, v, 3) == 1 && v[0]->type == W_CSSIdent) {
		SX_Free(s->fallback);
		s->fallback = styleName(v[0]->text);
	}
	return 1;
}

/* ---- the algorithms (3.1) ---- */

/* whether the style's range covers value (3.5) */
static int inRange(const Style *s, long value)
{
	const W_CSSValue *v[2];
	int n = 0;

	if (s->range == NULL) {
		switch (s->system) {
		case SystemAlphabetic:
		case SystemSymbolic:
			return value >= 1;
		case SystemAdditive:
			return value >= 0;
		case SystemComplex:
			return (s->complex->infiniteLow || value >= s->complex->rangeLow)
			    && (s->complex->infiniteHigh || value <= s->complex->rangeHigh);
		default:
			return 1;
		}
	}
	/* pairs of a lower and an upper bound, each an integer or infinite, separated by commas */
	for (int i = 0; i <= s->range->count; i++) {
		const W_CSSValue *x = i < s->range->count ? &s->range->items[i] : NULL;

		if (x && isSpace(x))
			continue;
		if (x == NULL || x->type == W_CSSComma) {
			if (n == 2) {
				int low = isIdent(v[0], "infinite") || (v[0]->type == W_CSSNumber && value >= v[0]->number);
				int high = isIdent(v[1], "infinite") || (v[1]->type == W_CSSNumber && value <= v[1]->number);

				if (low && high)
					return 1;
			}
			n = 0;
			continue;
		}
		if (n < 2)
			v[n] = x;
		n++;
	}
	return 0;
}

/* whether the style writes a negative value with its negative sign (3.2) */
static int usesNegative(const Style *s)
{
	return s->system == SystemSymbolic || s->system == SystemAlphabetic || s->system == SystemNumeric
	    || s->system == SystemAdditive || s->system == SystemComplex;
}

static int chinese(const W_CSSComplexCounterStyle *c, unsigned long value, Text *t)
{
	int digits[4], count = 0, pendingZero = 0;

	if (value == 0) {
		appendCodePoint(t, c->digits[0]);
		return 1;
	}
	if (value > 9999)
		return 0;
	for (unsigned long v = value; v; v /= 10)
		digits[count++] = (int)(v % 10);
	/* from the most significant digit: each but zero with its marker; zeros between them one zero; trailing ones none
	 * (7.1.3) */
	for (int i = count - 1; i >= 0; i--) {
		if (digits[i] == 0) {
			pendingZero = 1;
			continue;
		}
		if (pendingZero)
			appendCodePoint(t, c->digits[0]);
		pendingZero = 0;
		/* the informal styles from ten to nineteen: the tens digit's marker alone */
		if (!(c->informal && i == 1 && count == 2 && digits[i] == 1))
			appendCodePoint(t, c->digits[digits[i]]);
		if (i > 0)
			appendCodePoint(t, c->markers[i - 1]);
	}
	return 1;
}

static int ethiopic(const W_CSSComplexCounterStyle *c, unsigned long value, Text *t)
{
	int groups[16], count = 0;

	if (value == 1) {
		appendCodePoint(t, c->digits[1]);
		return 1;
	}
	for (unsigned long v = value; v && count < 16; v /= 100)
		groups[count++] = (int)(v % 100);
	/* from the most significant group (7.2) */
	for (int i = count - 1; i >= 0; i--) {
		int g = groups[i];
		int drop = g == 0 || (g == 1 && (i == count - 1 || i % 2 == 1));

		if (!drop) {
			if (g / 10)
				appendCodePoint(t, c->tens[g / 10]);
			if (g % 10)
				appendCodePoint(t, c->digits[g % 10]);
		}
		if (i % 2 == 1 && g != 0)
			appendCodePoint(t, c->markers[0]);
		else if (i % 2 == 0 && i != 0)
			appendCodePoint(t, c->markers[1]);
	}
	return 1;
}

/* the representation of a value (not negative where the style uses a negative sign) by the system alone, appended;
 * 0: the system cannot write it */
static int represent(const Style *s, unsigned long value, long signedValue, Text *t)
{
	unsigned long n = (unsigned long)s->symbolCount;

	switch (s->system) {
	case SystemCyclic: {
		long m = signedValue % (long)n;

		/* (value - 1) mod n, never negative */
		m = (m - 1 + (long)n) % (long)n;
		appendSymbol(t, s->symbols[m]);
		return 1;
	}
	case SystemFixed:
		/* the difference in unsigned arithmetic: it may not fit a long */
		if (signedValue < s->first || (unsigned long)signedValue - (unsigned long)s->first >= n)
			return 0;
		appendSymbol(t, s->symbols[(unsigned long)signedValue - (unsigned long)s->first]);
		return 1;
	case SystemSymbolic: {
		unsigned long times = (value - 1) / n + 1;

		if (value < 1 || times > MAX_SYMBOLS)
			return 0;
		for (unsigned long i = 0; i < times; i++)
			appendSymbol(t, s->symbols[(value - 1) % n]);
		return 1;
	}
	case SystemAlphabetic:
	case SystemNumeric: {
		const W_CSSValue *out[64];
		int count = 0;
		int alphabetic = s->system == SystemAlphabetic;

		if (alphabetic && value < 1)
			return 0;
		if (value == 0)
			out[count++] = s->symbols[0];
		while (value > 0) {
			if (alphabetic)
				value--;
			out[count++] = s->symbols[value % n];
			value /= n;
		}
		while (count > 0)
			appendSymbol(t, out[--count]);
		return 1;
	}
	case SystemAdditive: {
		long used = 0;

		if (value == 0) {
			/* a symbol of weight 0, alone */
			if (s->additiveCount > 0 && s->weights[s->additiveCount - 1] == 0) {
				appendSymbol(t, s->additive[s->additiveCount - 1]);
				return 1;
			}
			return 0;
		}
		for (int i = 0; i < s->additiveCount && value > 0; i++) {
			unsigned long w = (unsigned long)s->weights[i], times;

			if (w == 0 || w > value)
				continue;
			times = value / w;
			if ((used += (long)times) > MAX_SYMBOLS)
				return 0;
			for (unsigned long k = 0; k < times; k++)
				appendSymbol(t, s->additive[i]);
			value -= times * w;
		}
		return value == 0;
	}
	case SystemComplex:
		return s->complex->algorithm == W_CSSCounterEthiopic ? ethiopic(s->complex, value, t)
		    : chinese(s->complex, value, t);
	}
	return 0;
}

/* the value in a style, with its negative sign and padding (3.1 to 3.6); NULL when the style cannot write it */
static char *styled(const Style *s, long value)
{
	Text body = { 0 }, out = { 0 };
	int negative = value < 0 && usesNegative(s);
	unsigned long magnitude = negative ? 0UL - (unsigned long)value : (unsigned long)value;
	const char *signBefore = "-", *signAfter = "";
	long length;

	if (!inRange(s, value))
		return NULL;
	if (!represent(s, magnitude, value, &body)) {
		SX_Free(body.text);
		return NULL;
	}
	if (s->hasNegative) {
		signBefore = symbolText(s->negative[0]);
		signAfter = s->negative[1] ? symbolText(s->negative[1]) : "";
	} else if (s->system == SystemComplex && s->complex->negative)
		signBefore = W_CSSCounterStrings + s->complex->negative;
	append(&out, "", 0);
	if (negative)
		append(&out, signBefore, strlen(signBefore));
	/* the padding: up to its length, the negative sign counted (3.6) */
	length = codePoints(body.text ? body.text : "") + (negative ? codePoints(signBefore) + codePoints(signAfter) : 0);
	for (long i = length; i < s->padLength; i++)
		appendSymbol(&out, s->padSymbol);
	if (body.text)
		append(&out, body.text, body.length);
	if (negative)
		append(&out, signAfter, strlen(signAfter));
	SX_Free(body.text);
	return out.text;
}

/* the representation in a resolved style, falling back along its fallbacks (3.7) */
static char *representation(W_CSSCascade *c, Style *s, long value, int depth)
{
	char *text = styled(s, value);

	if (text == NULL && depth < MAX_CHAIN) {
		Style fallback;

		if (!resolve(c, s->fallback ? s->fallback : "decimal", &fallback, 0))
			decimalStyle(&fallback);
		text = representation(c, &fallback, value, depth + 1);
		freeStyle(&fallback);
	}
	if (text == NULL) {
		/* the end of a loop of fallbacks */
		Style decimal;

		memset(&decimal, 0, sizeof(decimal));
		decimalStyle(&decimal);
		text = styled(&decimal, value);
		freeStyle(&decimal);
	}
	return text;
}

/* an anonymous style: symbols() (4) */
static int anonymous(const W_CSSValue *f, Style *s)
{
	const W_CSSValue *first = NULL;
	int start = 0;

	memset(s, 0, sizeof(*s));
	s->system = SystemSymbolic;
	for (int i = 0; i < f->values.count; i++)
		if (!isSpace(&f->values.items[i])) {
			first = &f->values.items[i];
			start = i;
			break;
		}
	if (first && first->type == W_CSSIdent) {
		static const struct {
			const char *name;
			System system;
		} systems[] = {
			{ "cyclic", SystemCyclic }, { "numeric", SystemNumeric }, { "alphabetic", SystemAlphabetic },
			{ "symbolic", SystemSymbolic }, { "fixed", SystemFixed },
		};
		size_t k;

		for (k = 0; k < sizeof(systems) / sizeof(systems[0]); k++)
			if (isIdent(first, systems[k].name))
				break;
		if (k == sizeof(systems) / sizeof(systems[0]))
			return 0;
		s->system = systems[k].system;
		s->first = 1;
		start++;
	}
	{
		W_CSSValueList rest = { f->values.items + start, f->values.count - start, 0 };

		s->symbolCount = readSymbols(&rest, &s->symbols);
	}
	for (int i = 0; i < s->symbolCount; i++)
		if (s->symbols[i]->type == W_CSSIdent) {
			/* symbols() takes strings and images */
			freeStyle(s);
			return 0;
		}
	if (s->symbolCount < (s->system == SystemAlphabetic || s->system == SystemNumeric ? 2 : 1)) {
		freeStyle(s);
		return 0;
	}
	/* its prefix nothing, its suffix a space (4) */
	s->hasPrefix = s->hasSuffix = 1;
	return 1;
}

char *W_CSSCounterRepresentation(W_CSSCascade *c, const W_CSSValue *style, long value, int marker)
{
	Style s;
	char *text, *name = NULL;
	int anonymousStyle = 0;

	if (style && style->type == W_CSSFunction && strcasecmp(style->text, "symbols") == 0)
		anonymousStyle = anonymous(style, &s);
	if (!anonymousStyle) {
		name = styleName(style && style->type == W_CSSIdent ? style->text : "decimal");
		if (!resolve(c, name, &s, 0))
			decimalStyle(&s);
	}
	text = representation(c, &s, value, 0);
	if (marker) {
		Text out = { 0 };
		const char *prefix = s.hasPrefix ? symbolText(s.prefix) : "";
		const char *suffix = s.hasSuffix ? (anonymousStyle ? " " : symbolText(s.suffix))
		    : s.system == SystemComplex && s.complex->suffix ? W_CSSCounterStrings + s.complex->suffix : ". ";

		append(&out, prefix, strlen(prefix));
		append(&out, text, strlen(text));
		append(&out, suffix, strlen(suffix));
		SX_Free(text);
		text = out.text;
	}
	freeStyle(&s);
	SX_Free(name);
	return text;
}
