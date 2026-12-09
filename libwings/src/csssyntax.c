/*
 * csssyntax.c -- the syntax of CSS: CSS Syntax Module Level 3
 *
 * The sections cited are the module's (Editor's Draft): 3.2 the input
 * byte stream, 3.3 its preprocessing, 4 the tokenizer, 5 the parser, 6
 * the An+B microsyntax. The tokenizer reads a whole text into a list of
 * tokens; the parser goes through such a list (or through the component
 * values of a block) as the "token stream" of 5.3.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "cssP.h"

#include "webbaseP.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define END_OF_INPUT 0x110000u		/* the EOF code point of 4.2: one past the greatest code point */
#define REPLACEMENT_CHARACTER 0xFFFDu
#define MAXIMUM_CODE_POINT 0x10FFFFu
#define ESCAPE_HEX_DIGITS 6		/* 4.3.7: one to six hex digits */
#define UNICODE_RANGE_DIGITS 6		/* 4.3.14: hex digits and "?" of a segment, together */
#define CHARSET_RULE_BYTES 1024		/* 3.2: how far into the bytes an "@charset" is looked for */
#define LIST_FIRST_CAPACITY 4

/* ------------------------------------------------------------------ */
/* Strings                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
	char *s;
	size_t n, capacity;
} Text;

static void textAdd(Text *t, unsigned c)
{
	char bytes[4];
	size_t k;

	if (c < 0x80) {
		bytes[0] = (char)c;
		k = 1;
	} else if (c < 0x800) {
		bytes[0] = (char)(0xC0 | c >> 6);
		bytes[1] = (char)(0x80 | (c & 0x3F));
		k = 2;
	} else if (c < 0x10000) {
		bytes[0] = (char)(0xE0 | c >> 12);
		bytes[1] = (char)(0x80 | (c >> 6 & 0x3F));
		bytes[2] = (char)(0x80 | (c & 0x3F));
		k = 3;
	} else {
		bytes[0] = (char)(0xF0 | c >> 18);
		bytes[1] = (char)(0x80 | (c >> 12 & 0x3F));
		bytes[2] = (char)(0x80 | (c >> 6 & 0x3F));
		bytes[3] = (char)(0x80 | (c & 0x3F));
		k = 4;
	}
	if (t->n + k + 1 > t->capacity) {
		t->capacity = t->capacity ? t->capacity * 2 : 16;
		t->s = SX_Realloc(t->s, t->capacity);
	}
	memcpy(t->s + t->n, bytes, k);
	t->n += k;
	t->s[t->n] = 0;
}

/* the string made, never NULL */
static char *textTake(Text *t)
{
	if (t->s == NULL)
		return SX_Strdup("");
	return t->s;
}

/* ------------------------------------------------------------------ */
/* The text (3.3)                                                     */
/* ------------------------------------------------------------------ */

static int isSurrogate(unsigned c)
{
	return c >= 0xD800 && c <= 0xDFFF;
}

/* the code point at *i of UTF-8 text, *i moved past it; a byte that does not begin a well-formed sequence is one U+FFFD */
static unsigned nextUTF8(const unsigned char *s, size_t n, size_t *i)
{
	unsigned c = s[*i], min;
	int more;

	if (c < 0x80) {
		(*i)++;
		return c;
	}
	if (c >= 0xC2 && c <= 0xDF) {
		more = 1;
		c &= 0x1F;
		min = 0x80;
	} else if (c >= 0xE0 && c <= 0xEF) {
		more = 2;
		c &= 0x0F;
		min = 0x800;
	} else if (c >= 0xF0 && c <= 0xF4) {
		more = 3;
		c &= 0x07;
		min = 0x10000;
	} else {
		(*i)++;
		return REPLACEMENT_CHARACTER;
	}
	for (int k = 1; k <= more; k++) {
		if (*i + (size_t)k >= n || (s[*i + (size_t)k] & 0xC0) != 0x80) {
			(*i)++;
			return REPLACEMENT_CHARACTER;
		}
		c = c << 6 | (s[*i + (size_t)k] & 0x3F);
	}
	if (c < min || c > MAXIMUM_CODE_POINT) {
		(*i)++;
		return REPLACEMENT_CHARACTER;
	}
	*i += (size_t)more + 1;
	return c;
}

W_CSSSource *W_NewCSSSource(const char *text, size_t length)
{
	W_CSSSource *source = SX_Alloc(sizeof(W_CSSSource));
	const unsigned char *s = (const unsigned char *)text;
	size_t i = 0, n = 0;

	source->codePoints = SX_Alloc((length + 1) * sizeof(unsigned));
	while (i < length) {
		unsigned c = nextUTF8(s, length, &i);

		if (c == '\r') {
			if (i < length && s[i] == '\n')
				i++;
			c = '\n';
		} else if (c == '\f') {
			c = '\n';
		} else if (c == 0 || isSurrogate(c)) {
			c = REPLACEMENT_CHARACTER;
		}
		source->codePoints[n++] = c;
	}
	source->length = n;
	return source;
}

void W_FreeCSSSource(W_CSSSource *source)
{
	if (source == NULL)
		return;
	SX_Free(source->codePoints);
	SX_Free(source);
}

char *W_CSSSourceText(const W_CSSSource *source, size_t start, size_t end)
{
	Text t = { 0 };

	for (size_t i = start; i < end && i < source->length; i++)
		textAdd(&t, source->codePoints[i]);
	return textTake(&t);
}

/* ------------------------------------------------------------------ */
/* The input byte stream (3.2)                                        */
/* ------------------------------------------------------------------ */

/* the encoding an "@charset "...";" at the start of the bytes names (3.2); NULL when there is none or no such encoding */
static const W_Encoding *charsetRuleEncoding(const unsigned char *bytes, size_t size)
{
	static const char opening[] = "@charset \"";
	size_t open = sizeof(opening) - 1, limit = size < CHARSET_RULE_BYTES ? size : CHARSET_RULE_BYTES;

	if (limit < open || memcmp(bytes, opening, open) != 0)
		return NULL;
	for (size_t i = open; i + 1 < limit; i++) {
		if (bytes[i] == '"')
			return bytes[i + 1] == ';' ? W_EncodingForLabel((const char *)bytes + open, i - open) : NULL;
		if (bytes[i] > 0x7F)
			return NULL;
	}
	return NULL;
}

/* the fallback encoding of a style sheet (3.2) */
static const W_Encoding *fallbackEncoding(const unsigned char *bytes, size_t size, const char *protocolLabel,
					  const char *environmentLabel)
{
	const W_Encoding *e;

	if (protocolLabel && (e = W_EncodingForLabel(protocolLabel, strlen(protocolLabel))) != NULL)
		return e;
	if ((e = charsetRuleEncoding(bytes, size)) != NULL) {
		/* the declaration is ASCII, so a UTF-16 it names cannot be what the bytes are in */
		if (e->kind == W_EncodingKindUTF16LE || e->kind == W_EncodingKindUTF16BE)
			return W_EncodingUTF8();
		return e;
	}
	if (environmentLabel && (e = W_EncodingForLabel(environmentLabel, strlen(environmentLabel))) != NULL)
		return e;
	return W_EncodingUTF8();
}

char *W_DecodeCSSStylesheet(const unsigned char *bytes, size_t size, const char *protocolLabel,
			    const char *environmentLabel, const W_Encoding **encoding, size_t *length)
{
	size_t bom = 0;
	const W_Encoding *e = W_EncodingFromBOM(bytes, size, &bom);

	/* "decode" of the Encoding Standard: the byte order mark first, the fallback without one */
	if (e == NULL)
		e = fallbackEncoding(bytes, size, protocolLabel, environmentLabel);
	if (encoding)
		*encoding = e;
	return W_DecodeText(e, bytes + bom, size - bom, length);
}

/* ------------------------------------------------------------------ */
/* Values                                                             */
/* ------------------------------------------------------------------ */

static W_CSSValue *pushValue(W_CSSValueList *list)
{
	if (list->count == list->capacity) {
		list->capacity = list->capacity ? list->capacity * 2 : LIST_FIRST_CAPACITY;
		list->items = SX_Realloc(list->items, (size_t)list->capacity * sizeof(W_CSSValue));
	}
	memset(&list->items[list->count], 0, sizeof(W_CSSValue));
	return &list->items[list->count++];
}

static W_CSSItem *pushItem(W_CSSItemList *list)
{
	if (list->count == list->capacity) {
		list->capacity = list->capacity ? list->capacity * 2 : LIST_FIRST_CAPACITY;
		list->items = SX_Realloc(list->items, (size_t)list->capacity * sizeof(W_CSSItem));
	}
	memset(&list->items[list->count], 0, sizeof(W_CSSItem));
	return &list->items[list->count++];
}

void W_FreeCSSValue(W_CSSValue *value)
{
	SX_Free(value->text);
	SX_Free(value->representation);
	W_FreeCSSValues(&value->values);
	memset(value, 0, sizeof(W_CSSValue));
}

void W_FreeCSSValues(W_CSSValueList *list)
{
	for (int i = 0; i < list->count; i++)
		W_FreeCSSValue(&list->items[i]);
	SX_Free(list->items);
	memset(list, 0, sizeof(W_CSSValueList));
}

void W_CopyCSSValue(W_CSSValue *to, const W_CSSValue *from)
{
	*to = *from;
	to->text = from->text ? SX_Strdup(from->text) : NULL;
	to->representation = from->representation ? SX_Strdup(from->representation) : NULL;
	memset(&to->values, 0, sizeof(W_CSSValueList));
	for (int i = 0; i < from->values.count; i++)
		W_CopyCSSValue(pushValue(&to->values), &from->values.items[i]);
}

void W_FreeCSSDeclaration(W_CSSDeclaration *declaration)
{
	SX_Free(declaration->name);
	SX_Free(declaration->originalText);
	W_FreeCSSValues(&declaration->value);
	memset(declaration, 0, sizeof(W_CSSDeclaration));
}

void W_FreeCSSRule(W_CSSRule *rule)
{
	SX_Free(rule->name);
	W_FreeCSSValues(&rule->prelude);
	W_FreeCSSValues(&rule->block);
	memset(rule, 0, sizeof(W_CSSRule));
}

void W_FreeCSSItems(W_CSSItemList *list)
{
	for (int i = 0; i < list->count; i++) {
		W_FreeCSSRule(&list->items[i].rule);
		W_FreeCSSDeclaration(&list->items[i].declaration);
	}
	SX_Free(list->items);
	memset(list, 0, sizeof(W_CSSItemList));
}

/* ------------------------------------------------------------------ */
/* Code points (4.2)                                                  */
/* ------------------------------------------------------------------ */

static int isDigit(unsigned c)
{
	return c >= '0' && c <= '9';
}

static int isHexDigit(unsigned c)
{
	return isDigit(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

static unsigned hexValue(unsigned c)
{
	return isDigit(c) ? c - '0' : (c | 0x20) - 'a' + 10;
}

static int isLetter(unsigned c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

int W_IsCSSNonASCIIIdent(unsigned c)
{
	/* the code points of HTML's valid custom element names */
	static const struct {
		unsigned first, last;
	} ranges[] = {
		{ 0xB7, 0xB7 }, { 0xC0, 0xD6 }, { 0xD8, 0xF6 }, { 0xF8, 0x37D }, { 0x37F, 0x1FFF }, { 0x200C, 0x200D },
		{ 0x203F, 0x2040 }, { 0x2070, 0x218F }, { 0x2C00, 0x2FEF }, { 0x3001, 0xD7FF }, { 0xF900, 0xFDCF },
		{ 0xFDF0, 0xFFFD }, { 0x10000, END_OF_INPUT - 1 },
	};

	for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
		if (c >= ranges[i].first && c <= ranges[i].last)
			return 1;
	return 0;
}

static int isIdentStart(unsigned c)
{
	return isLetter(c) || c == '_' || W_IsCSSNonASCIIIdent(c);
}

static int isIdent(unsigned c)
{
	return isIdentStart(c) || isDigit(c) || c == '-';
}

static int isNonPrintable(unsigned c)
{
	return c <= 0x08 || c == 0x0B || (c >= 0x0E && c <= 0x1F) || c == 0x7F;
}

static int isWhitespace(unsigned c)
{
	return c == '\n' || c == '\t' || c == ' ';
}

/* 4.3.8 */
static int validEscape(unsigned first, unsigned second)
{
	return first == '\\' && second != '\n';
}

/* 4.3.9 */
static int startsIdent(unsigned first, unsigned second, unsigned third)
{
	if (first == '-')
		return isIdentStart(second) || second == '-' || validEscape(second, third);
	if (first == '\\')
		return validEscape(first, second);
	return isIdentStart(first);
}

/* 4.3.10 */
static int startsNumber(unsigned first, unsigned second, unsigned third)
{
	if (first == '+' || first == '-')
		return isDigit(second) || (second == '.' && isDigit(third));
	if (first == '.')
		return isDigit(second);
	return isDigit(first);
}

/* 4.3.11 */
static int startsUnicodeRange(unsigned first, unsigned second, unsigned third)
{
	return (first == 'U' || first == 'u') && second == '+' && (third == '?' || isHexDigit(third));
}

/* ------------------------------------------------------------------ */
/* The tokenizer (4.3)                                                */
/* ------------------------------------------------------------------ */

typedef struct {
	const unsigned *s;
	size_t pos, end;		/* the next input code point, the end of the input */
	int unicodeRanges;
} Tokenizer;

/* the code point k after the next input code point (0: the next one) */
static unsigned peek(const Tokenizer *t, size_t k)
{
	return t->pos + k < t->end ? t->s[t->pos + k] : END_OF_INPUT;
}

static unsigned consume(Tokenizer *t)
{
	unsigned c = peek(t, 0);

	if (t->pos < t->end)
		t->pos++;
	return c;
}

/* 4.3.2 */
static void consumeComments(Tokenizer *t)
{
	while (peek(t, 0) == '/' && peek(t, 1) == '*') {
		t->pos += 2;
		while (t->pos < t->end && !(peek(t, 0) == '*' && peek(t, 1) == '/'))
			t->pos++;
		if (t->pos < t->end)
			t->pos += 2;
	}
}

/* 4.3.7: the backslash consumed already, the escape checked valid */
static unsigned consumeEscaped(Tokenizer *t)
{
	unsigned c = consume(t), value;

	if (c == END_OF_INPUT)
		return REPLACEMENT_CHARACTER;
	if (!isHexDigit(c))
		return c;
	value = hexValue(c);
	for (int k = 1; k < ESCAPE_HEX_DIGITS && isHexDigit(peek(t, 0)); k++)
		value = value << 4 | hexValue(consume(t));
	if (isWhitespace(peek(t, 0)))
		t->pos++;
	if (value == 0 || isSurrogate(value) || value > MAXIMUM_CODE_POINT)
		return REPLACEMENT_CHARACTER;
	return value;
}

/* 4.3.12 */
static char *consumeIdentSequence(Tokenizer *t)
{
	Text result = { 0 };

	for (;;) {
		unsigned c = peek(t, 0);

		if (isIdent(c)) {
			textAdd(&result, consume(t));
		} else if (validEscape(c, peek(t, 1))) {
			t->pos++;
			textAdd(&result, consumeEscaped(t));
		} else {
			return textTake(&result);
		}
	}
}

/*
 * A number's value from its digits, without strtod, whose decimal point
 * is the locale's: the significant digits as an integer, then scaled by
 * a power of ten, which is exact (and the result rounded once) while
 * both fit in a double's mantissa.
 */
#define EXACT_POWER_OF_TEN 22		/* 10^22 is the greatest power of ten a double holds exactly */
#define EXACT_MANTISSA 9007199254740992.0	/* 2^53 */
#define SIGNIFICANT_DIGITS 19		/* what a uint64_t holds of any number of digits */

static double decimalValue(const char *digits, size_t n, long exponent)
{
	uint64_t mantissa = 0;
	int kept = 0;
	double value;

	for (size_t i = 0; i < n; i++) {
		if (kept == 0 && digits[i] == '0') {
			continue;
		}
		if (kept < SIGNIFICANT_DIGITS) {
			mantissa = mantissa * 10 + (uint64_t)(digits[i] - '0');
			kept++;
		} else {
			exponent++;	/* a digit past what is kept only scales the rest */
		}
	}
	value = (double)mantissa;
	if (mantissa == 0)
		return 0;
	if ((double)mantissa <= EXACT_MANTISSA && exponent >= -EXACT_POWER_OF_TEN && exponent <= EXACT_POWER_OF_TEN)
		return exponent < 0 ? value / pow(10, (double)-exponent) : value * pow(10, (double)exponent);
	return value * pow(10, (double)exponent);
}

/* 4.3.13: the stream starts with a number */
static void consumeNumber(Tokenizer *t, W_CSSValue *v)
{
	Text representation = { 0 }, digits = { 0 };
	long exponent = 0, written = 0;
	int exponentSign = 1;

	v->integer = 1;
	if (peek(t, 0) == '+' || peek(t, 0) == '-') {
		v->sign = (char)peek(t, 0);
		textAdd(&representation, consume(t));
	}
	while (isDigit(peek(t, 0))) {
		textAdd(&digits, peek(t, 0));
		textAdd(&representation, consume(t));
	}
	if (peek(t, 0) == '.' && isDigit(peek(t, 1))) {
		textAdd(&representation, consume(t));
		while (isDigit(peek(t, 0))) {
			textAdd(&digits, peek(t, 0));
			textAdd(&representation, consume(t));
			exponent--;
		}
		v->integer = 0;
	}
	if ((peek(t, 0) == 'E' || peek(t, 0) == 'e') &&
	    (isDigit(peek(t, 1)) || ((peek(t, 1) == '+' || peek(t, 1) == '-') && isDigit(peek(t, 2))))) {
		textAdd(&representation, consume(t));
		if (peek(t, 0) == '+' || peek(t, 0) == '-') {
			exponentSign = peek(t, 0) == '-' ? -1 : 1;
			textAdd(&representation, consume(t));
		}
		while (isDigit(peek(t, 0))) {
			unsigned d = consume(t);

			textAdd(&representation, d);
			/* past what a double can scale to, more digits change nothing */
			if (written < 100000)
				written = written * 10 + (long)(d - '0');
		}
		exponent += exponentSign * written;
		v->integer = 0;
	}
	v->number = decimalValue(digits.s ? digits.s : "", digits.n, exponent);
	if (v->sign == '-')
		v->number = -v->number;
	v->representation = textTake(&representation);
	SX_Free(digits.s);
}

/* 4.3.3 */
static void consumeNumeric(Tokenizer *t, W_CSSValue *v)
{
	consumeNumber(t, v);
	if (startsIdent(peek(t, 0), peek(t, 1), peek(t, 2))) {
		v->type = W_CSSDimension;
		v->text = consumeIdentSequence(t);
	} else if (peek(t, 0) == '%') {
		t->pos++;
		v->type = W_CSSPercentage;
	} else {
		v->type = W_CSSNumber;
	}
}

/* 4.3.15 */
static void consumeBadURLRemnants(Tokenizer *t)
{
	for (;;) {
		unsigned c = consume(t);

		if (c == ')' || c == END_OF_INPUT)
			return;
		if (validEscape(c, peek(t, 0)))
			consumeEscaped(t);
	}
}

/* 4.3.6: "url(" consumed already */
static void consumeURL(Tokenizer *t, W_CSSValue *v)
{
	Text value = { 0 };

	v->type = W_CSSURL;
	while (isWhitespace(peek(t, 0)))
		t->pos++;
	for (;;) {
		unsigned c = consume(t);

		if (c == ')' || c == END_OF_INPUT) {
			v->unclosed = c == END_OF_INPUT;
			break;
		}
		if (isWhitespace(c)) {
			while (isWhitespace(peek(t, 0)))
				t->pos++;
			if (peek(t, 0) == ')' || peek(t, 0) == END_OF_INPUT) {
				v->unclosed = consume(t) == END_OF_INPUT;
				break;
			}
			consumeBadURLRemnants(t);
			v->type = W_CSSBadURL;
			break;
		}
		if (c == '"' || c == '\'' || c == '(' || isNonPrintable(c)) {
			consumeBadURLRemnants(t);
			v->type = W_CSSBadURL;
			break;
		}
		if (c == '\\') {
			if (validEscape(c, peek(t, 0))) {
				textAdd(&value, consumeEscaped(t));
				continue;
			}
			consumeBadURLRemnants(t);
			v->type = W_CSSBadURL;
			break;
		}
		textAdd(&value, c);
	}
	if (v->type == W_CSSURL)
		v->text = textTake(&value);
	else
		SX_Free(value.s);
}

static int isASCIICaseInsensitive(const char *s, const char *lowercase)
{
	for (; *s && *lowercase; s++, lowercase++) {
		char c = *s >= 'A' && *s <= 'Z' ? (char)(*s - 'A' + 'a') : *s;

		if (c != *lowercase)
			return 0;
	}
	return *s == 0 && *lowercase == 0;
}

/* 4.3.4 */
static void consumeIdentLike(Tokenizer *t, W_CSSValue *v)
{
	char *string = consumeIdentSequence(t);

	if (isASCIICaseInsensitive(string, "url") && peek(t, 0) == '(') {
		unsigned next;

		t->pos++;
		while (isWhitespace(peek(t, 0)) && isWhitespace(peek(t, 1)))
			t->pos++;
		next = isWhitespace(peek(t, 0)) ? peek(t, 1) : peek(t, 0);
		if (next == '"' || next == '\'') {
			v->type = W_CSSFunctionToken;
			v->text = string;
			return;
		}
		SX_Free(string);
		consumeURL(t, v);
		return;
	}
	if (peek(t, 0) == '(') {
		t->pos++;
		v->type = W_CSSFunctionToken;
	} else {
		v->type = W_CSSIdent;
	}
	v->text = string;
}

/* 4.3.5: the opening quote consumed already */
static void consumeString(Tokenizer *t, W_CSSValue *v, unsigned ending)
{
	Text value = { 0 };

	for (;;) {
		unsigned c = consume(t);

		if (c == ending || c == END_OF_INPUT) {
			v->unclosed = c == END_OF_INPUT;
			break;
		}
		if (c == '\n') {
			t->pos--;
			v->type = W_CSSBadString;
			SX_Free(value.s);
			return;
		}
		if (c == '\\') {
			if (peek(t, 0) == END_OF_INPUT)
				continue;
			if (peek(t, 0) == '\n') {
				t->pos++;
				continue;
			}
			textAdd(&value, consumeEscaped(t));
			continue;
		}
		textAdd(&value, c);
	}
	v->type = W_CSSString;
	v->text = textTake(&value);
}

/* 4.3.14: the stream starts a unicode-range */
static void consumeUnicodeRange(Tokenizer *t, W_CSSValue *v)
{
	unsigned start = 0, end = 0;
	int digits = 0, questions = 0;

	t->pos += 2;
	while (digits < UNICODE_RANGE_DIGITS && isHexDigit(peek(t, 0))) {
		start = start << 4 | hexValue(consume(t));
		digits++;
	}
	while (digits + questions < UNICODE_RANGE_DIGITS && peek(t, 0) == '?') {
		t->pos++;
		questions++;
	}
	v->type = W_CSSUnicodeRange;
	if (questions) {
		/* each "?" a hex digit: 0 for the start of the range, F for its end */
		v->rangeStart = start << (4 * questions);
		v->rangeEnd = v->rangeStart | ((1u << (4 * questions)) - 1);
		return;
	}
	end = start;
	if (peek(t, 0) == '-' && isHexDigit(peek(t, 1))) {
		t->pos++;
		end = 0;
		for (digits = 0; digits < UNICODE_RANGE_DIGITS && isHexDigit(peek(t, 0)); digits++)
			end = end << 4 | hexValue(consume(t));
	}
	v->rangeStart = start;
	v->rangeEnd = end;
}

/* 4.3.1 */
static void consumeToken(Tokenizer *t, W_CSSValue *v)
{
	unsigned c;

	consumeComments(t);
	v->start = t->pos;
	c = consume(t);
	switch (c) {
	case END_OF_INPUT:
		v->type = W_CSSEndOfFile;
		break;
	case '"':
	case '\'':
		consumeString(t, v, c);
		break;
	case '#':
		if (isIdent(peek(t, 0)) || validEscape(peek(t, 0), peek(t, 1))) {
			v->type = W_CSSHash;
			v->hashID = startsIdent(peek(t, 0), peek(t, 1), peek(t, 2));
			v->text = consumeIdentSequence(t);
		} else {
			v->type = W_CSSDelim;
			v->delim = c;
		}
		break;
	case '(':
		v->type = W_CSSOpenParen;
		break;
	case ')':
		v->type = W_CSSCloseParen;
		break;
	case '+':
	case '.':
		if (startsNumber(c, peek(t, 0), peek(t, 1))) {
			t->pos--;
			consumeNumeric(t, v);
		} else {
			v->type = W_CSSDelim;
			v->delim = c;
		}
		break;
	case ',':
		v->type = W_CSSComma;
		break;
	case '-':
		if (startsNumber(c, peek(t, 0), peek(t, 1))) {
			t->pos--;
			consumeNumeric(t, v);
		} else if (peek(t, 0) == '-' && peek(t, 1) == '>') {
			t->pos += 2;
			v->type = W_CSSCDC;
		} else if (startsIdent(c, peek(t, 0), peek(t, 1))) {
			t->pos--;
			consumeIdentLike(t, v);
		} else {
			v->type = W_CSSDelim;
			v->delim = c;
		}
		break;
	case ':':
		v->type = W_CSSColon;
		break;
	case ';':
		v->type = W_CSSSemicolon;
		break;
	case '<':
		if (peek(t, 0) == '!' && peek(t, 1) == '-' && peek(t, 2) == '-') {
			t->pos += 3;
			v->type = W_CSSCDO;
		} else {
			v->type = W_CSSDelim;
			v->delim = c;
		}
		break;
	case '@':
		if (startsIdent(peek(t, 0), peek(t, 1), peek(t, 2))) {
			v->type = W_CSSAtKeyword;
			v->text = consumeIdentSequence(t);
		} else {
			v->type = W_CSSDelim;
			v->delim = c;
		}
		break;
	case '[':
		v->type = W_CSSOpenSquare;
		break;
	case '\\':
		if (validEscape(c, peek(t, 0))) {
			t->pos--;
			consumeIdentLike(t, v);
		} else {
			v->type = W_CSSDelim;	/* a parse error */
			v->delim = c;
		}
		break;
	case ']':
		v->type = W_CSSCloseSquare;
		break;
	case '{':
		v->type = W_CSSOpenCurly;
		break;
	case '}':
		v->type = W_CSSCloseCurly;
		break;
	default:
		if (isWhitespace(c)) {
			while (isWhitespace(peek(t, 0)))
				t->pos++;
			v->type = W_CSSWhitespace;
		} else if (isDigit(c)) {
			t->pos--;
			consumeNumeric(t, v);
		} else if ((c == 'U' || c == 'u') && t->unicodeRanges && startsUnicodeRange(c, peek(t, 0), peek(t, 1))) {
			t->pos--;
			consumeUnicodeRange(t, v);
		} else if (isIdentStart(c)) {
			t->pos--;
			consumeIdentLike(t, v);
		} else {
			v->type = W_CSSDelim;
			v->delim = c;
		}
		break;
	}
	v->end = t->pos;
}

void W_TokenizeCSS(const W_CSSSource *source, size_t start, size_t end, int unicodeRanges, W_CSSValueList *tokens)
{
	Tokenizer t = { source->codePoints, start, end < source->length ? end : source->length, unicodeRanges };
	W_CSSValue token;

	do {
		memset(&token, 0, sizeof(token));
		consumeToken(&t, &token);
		*pushValue(tokens) = token;
	} while (token.type != W_CSSEndOfFile);
}

/* ------------------------------------------------------------------ */
/* Token streams (5.3)                                                */
/* ------------------------------------------------------------------ */

typedef struct {
	const W_CSSSource *source;
	const W_CSSValue *items;
	int count, index;
	int depth;			/* of the functions and blocks being read */
} Stream;

static const W_CSSValue endOfFile = { .type = W_CSSEndOfFile };

static const W_CSSValue *nextToken(const Stream *s)
{
	return s->index < s->count ? &s->items[s->index] : &endOfFile;
}

static W_CSSValueType nextType(const Stream *s)
{
	return nextToken(s)->type;
}

static void discardToken(Stream *s)
{
	if (s->index < s->count)
		s->index++;
}

static void discardWhitespace(Stream *s)
{
	while (nextType(s) == W_CSSWhitespace)
		discardToken(s);
}

static int atEnd(const Stream *s)
{
	return nextType(s) == W_CSSEndOfFile;
}

/* where the items from first to the one before the next token are in the text */
static void spanFrom(const Stream *s, int first, size_t *start, size_t *end)
{
	int last = s->index - 1;

	if (first >= s->count || last < first) {
		*start = *end = first < s->count ? s->items[first].start : s->count ? s->items[s->count - 1].end : 0;
		return;
	}
	*start = s->items[first].start;
	*end = s->items[last].end;
}

/* an opening of a {}-block: its token, or (in the values of a block given) the block made of it already */
static int opensCurly(const W_CSSValue *v)
{
	return v->type == W_CSSOpenCurly || (v->type == W_CSSBlock && v->bracket == W_CSSOpenCurly);
}

/* ------------------------------------------------------------------ */
/* The parser (5.5)                                                   */
/* ------------------------------------------------------------------ */

static void consumeComponent(Stream *s, W_CSSValue *out);

static W_CSSValueType closingOf(W_CSSValueType opening)
{
	return opening == W_CSSOpenCurly ? W_CSSCloseCurly : opening == W_CSSOpenSquare ? W_CSSCloseSquare : W_CSSCloseParen;
}

/* 5.5.9 and 5.5.10: the contents up to the closing token, which is consumed */
static void consumeUntilClosing(Stream *s, W_CSSValue *out, W_CSSValueType closing)
{
	for (;;) {
		const W_CSSValue *n = nextToken(s);

		if (n->type == W_CSSEndOfFile) {
			out->end = s->index ? s->items[s->index - 1].end : out->end;
			return;
		}
		if (n->type == closing) {
			out->end = n->end;
			discardToken(s);
			return;
		}
		consumeComponent(s, pushValue(&out->values));
	}
}

/* 5.5.8 */
static void consumeComponent(Stream *s, W_CSSValue *out)
{
	const W_CSSValue *n = nextToken(s);

	memset(out, 0, sizeof(W_CSSValue));
	out->start = n->start;
	out->end = n->end;
	switch (s->depth < W_CSS_MAX_NESTING ? n->type : W_CSSEndOfFile) {
	case W_CSSOpenCurly:
	case W_CSSOpenSquare:
	case W_CSSOpenParen:
		out->type = W_CSSBlock;
		out->bracket = n->type;
		discardToken(s);
		s->depth++;
		consumeUntilClosing(s, out, closingOf(out->bracket));
		s->depth--;
		break;
	case W_CSSFunctionToken:
		out->type = W_CSSFunction;
		out->text = SX_Strdup(n->text);
		discardToken(s);
		s->depth++;
		consumeUntilClosing(s, out, W_CSSCloseParen);
		s->depth--;
		break;
	default:
		/* past W_CSS_MAX_NESTING, an opening token too */
		W_CopyCSSValue(out, n);
		discardToken(s);
		break;
	}
}

#define NO_STOP W_CSSEndOfFile	/* a stop token not passed: the end of file stops anyway */

/* 5.5.7 */
static void consumeComponents(Stream *s, W_CSSValueType stop, int nested, W_CSSValueList *values)
{
	for (;;) {
		W_CSSValueType type = nextType(s);

		if (type == W_CSSEndOfFile || type == stop)
			return;
		if (type == W_CSSCloseCurly && nested)
			return;
		consumeComponent(s, pushValue(values));	/* a "}" not nested is a parse error, kept as a token */
	}
}

/* the remnants of a bad declaration (5.5.6) */
static void consumeBadDeclaration(Stream *s, int nested)
{
	for (;;) {
		W_CSSValueType type = nextType(s);
		W_CSSValue dropped;

		if (type == W_CSSEndOfFile || type == W_CSSSemicolon) {
			discardToken(s);
			return;
		}
		if (type == W_CSSCloseCurly) {
			if (nested)
				return;
			discardToken(s);
			continue;
		}
		consumeComponent(s, &dropped);
		W_FreeCSSValue(&dropped);
	}
}

/* the {}-block that opens next, its component values given to block */
static void consumeBlock(Stream *s, W_CSSValueList *block)
{
	W_CSSValue v;

	consumeComponent(s, &v);
	*block = v.values;
	v.values.items = NULL;
	v.values.count = v.values.capacity = 0;
	W_FreeCSSValue(&v);
}

/* 5.5.2 */
static void consumeAtRule(Stream *s, int nested, W_CSSRule *rule)
{
	memset(rule, 0, sizeof(W_CSSRule));
	rule->type = W_CSSAtRule;
	rule->name = SX_Strdup(nextToken(s)->text);
	discardToken(s);
	for (;;) {
		const W_CSSValue *n = nextToken(s);

		if (n->type == W_CSSSemicolon || n->type == W_CSSEndOfFile) {
			discardToken(s);
			return;
		}
		if (n->type == W_CSSCloseCurly && nested)
			return;
		if (opensCurly(n)) {
			consumeBlock(s, &rule->block);
			rule->hasBlock = 1;
			return;
		}
		consumeComponent(s, pushValue(&rule->prelude));
	}
}

static int isCustomPropertyName(const char *name)
{
	return name[0] == '-' && name[1] == '-';
}

/* the prelude begins as a custom property does: an ident "--..." and a colon (5.5.3) */
static int looksLikeCustomProperty(const W_CSSValueList *prelude)
{
	int seen = 0;

	for (int i = 0; i < prelude->count && seen < 2; i++) {
		const W_CSSValue *v = &prelude->items[i];

		if (v->type == W_CSSWhitespace)
			continue;
		if (seen == 0 && !(v->type == W_CSSIdent && isCustomPropertyName(v->text)))
			return 0;
		if (seen == 1)
			return v->type == W_CSSColon;
		seen++;
	}
	return 0;
}

/* 5.5.3: 1 with a rule, 0 when nothing is returned (a parse error) */
static int consumeQualifiedRule(Stream *s, W_CSSValueType stop, int nested, W_CSSRule *rule)
{
	memset(rule, 0, sizeof(W_CSSRule));
	rule->type = W_CSSQualifiedRule;
	for (;;) {
		const W_CSSValue *n = nextToken(s);

		if (n->type == W_CSSEndOfFile || n->type == stop) {
			W_FreeCSSRule(rule);
			return 0;
		}
		if (n->type == W_CSSCloseCurly && nested) {
			W_FreeCSSRule(rule);
			return 0;
		}
		if (opensCurly(n)) {
			if (looksLikeCustomProperty(&rule->prelude)) {
				W_CSSValueList dropped = { 0 };

				if (nested) {
					consumeBadDeclaration(s, 1);
				} else {
					consumeBlock(s, &dropped);
					W_FreeCSSValues(&dropped);
				}
				W_FreeCSSRule(rule);
				return 0;
			}
			consumeBlock(s, &rule->block);
			rule->hasBlock = 1;
			return 1;
		}
		consumeComponent(s, pushValue(&rule->prelude));
	}
}

static int isNonWhitespace(const W_CSSValue *v)
{
	return v->type != W_CSSWhitespace;
}

/* the place of the last value before index that is not whitespace; -1 when there is none */
static int lastNonWhitespace(const W_CSSValueList *values, int before)
{
	for (int i = before - 1; i >= 0; i--)
		if (isNonWhitespace(&values->items[i]))
			return i;
	return -1;
}

static void truncateValues(W_CSSValueList *values, int count)
{
	while (values->count > count)
		W_FreeCSSValue(&values->items[--values->count]);
}

/* 5.5.6: 1 with a declaration, 0 when nothing is returned */
static int consumeDeclaration(Stream *s, int nested, W_CSSDeclaration *decl)
{
	int bang, important, curly = 0, other = 0;

	memset(decl, 0, sizeof(W_CSSDeclaration));
	if (nextType(s) != W_CSSIdent) {
		consumeBadDeclaration(s, nested);
		return 0;
	}
	decl->name = SX_Strdup(nextToken(s)->text);
	discardToken(s);
	discardWhitespace(s);
	if (nextType(s) != W_CSSColon) {
		consumeBadDeclaration(s, nested);
		W_FreeCSSDeclaration(decl);
		return 0;
	}
	discardToken(s);
	discardWhitespace(s);
	consumeComponents(s, W_CSSSemicolon, nested, &decl->value);

	important = lastNonWhitespace(&decl->value, decl->value.count);
	bang = important >= 0 ? lastNonWhitespace(&decl->value, important) : -1;
	if (bang >= 0 && decl->value.items[bang].type == W_CSSDelim && decl->value.items[bang].delim == '!' &&
	    decl->value.items[important].type == W_CSSIdent &&
	    isASCIICaseInsensitive(decl->value.items[important].text, "important")) {
		truncateValues(&decl->value, bang);
		decl->important = 1;
	}
	while (decl->value.count && decl->value.items[decl->value.count - 1].type == W_CSSWhitespace)
		truncateValues(&decl->value, decl->value.count - 1);

	if (isCustomPropertyName(decl->name)) {
		decl->originalText = decl->value.count ? W_CSSSourceText(s->source, decl->value.items[0].start,
									  decl->value.items[decl->value.count - 1].end)
						       : SX_Strdup("");
		return 1;
	}
	for (int i = 0; i < decl->value.count; i++) {
		const W_CSSValue *v = &decl->value.items[i];

		if (v->type == W_CSSBlock && v->bracket == W_CSSOpenCurly)
			curly = 1;
		else if (isNonWhitespace(v))
			other = 1;
	}
	if (curly && other) {
		/* a {}-block is a whole value or none of it */
		W_FreeCSSDeclaration(decl);
		return 0;
	}
	if (isASCIICaseInsensitive(decl->name, "unicode-range") && decl->value.count) {
		/* 5.5.11: the value read again from its text, "U+..." as unicode-range tokens */
		size_t start = decl->value.items[0].start, end = decl->value.items[decl->value.count - 1].end;
		W_FreeCSSValues(&decl->value);
		W_ParseCSSUnicodeRangeValue(s->source, start, end, &decl->value);
	}
	return 1;
}

/* an item for what was dropped from first to the next token */
static void addInvalid(const Stream *s, int first, W_CSSItemList *items)
{
	W_CSSItem *item = pushItem(items);

	item->type = W_CSSItemInvalid;
	spanFrom(s, first, &item->start, &item->end);
}

static void addRule(const Stream *s, int first, W_CSSRule *rule, W_CSSItemList *items)
{
	W_CSSItem *item = pushItem(items);

	item->type = W_CSSItemRule;
	item->rule = *rule;
	spanFrom(s, first, &item->start, &item->end);
}

static void addDeclaration(const Stream *s, int first, W_CSSDeclaration *decl, W_CSSItemList *items)
{
	W_CSSItem *item = pushItem(items);

	item->type = W_CSSItemDeclaration;
	item->declaration = *decl;
	spanFrom(s, first, &item->start, &item->end);
}

/* 5.5.1 */
static void consumeStylesheetContents(Stream *s, W_CSSItemList *rules)
{
	for (;;) {
		W_CSSValueType type = nextType(s);
		int first = s->index;
		W_CSSRule rule;

		switch (type) {
		case W_CSSEndOfFile:
			return;
		case W_CSSWhitespace:
		case W_CSSCDO:
		case W_CSSCDC:
			/* CDO and CDC: the HTML comment old browsers needed around a <style>'s text */
			discardToken(s);
			break;
		case W_CSSAtKeyword:
			consumeAtRule(s, 0, &rule);
			addRule(s, first, &rule, rules);
			break;
		default:
			if (consumeQualifiedRule(s, NO_STOP, 0, &rule))
				addRule(s, first, &rule, rules);
			else
				addInvalid(s, first, rules);
			break;
		}
	}
}

/* 5.5.5 */
static void consumeBlockContents(Stream *s, W_CSSItemList *items)
{
	for (;;) {
		W_CSSValueType type = nextType(s);
		int first = s->index;
		W_CSSDeclaration decl;
		W_CSSRule rule;

		switch (type) {
		case W_CSSWhitespace:
		case W_CSSSemicolon:
			discardToken(s);
			break;
		case W_CSSEndOfFile:
		case W_CSSCloseCurly:
			return;
		case W_CSSAtKeyword:
			consumeAtRule(s, 1, &rule);
			addRule(s, first, &rule, items);
			break;
		default:
			if (consumeDeclaration(s, 1, &decl)) {
				addDeclaration(s, first, &decl, items);
				break;
			}
			s->index = first;	/* the mark restored: the same tokens read as a rule */
			if (consumeQualifiedRule(s, W_CSSSemicolon, 1, &rule))
				addRule(s, first, &rule, items);
			else
				addInvalid(s, first, items);
			break;
		}
	}
}

/* ------------------------------------------------------------------ */
/* The entry points (5.4)                                             */
/* ------------------------------------------------------------------ */

/* a string normalized into a token stream (5.4): its tokens, which the caller frees */
static void tokenStream(const W_CSSSource *source, W_CSSValueList *tokens, Stream *s)
{
	memset(tokens, 0, sizeof(W_CSSValueList));
	W_TokenizeCSS(source, 0, source->length, 0, tokens);
	s->source = source;
	s->items = tokens->items;
	s->count = tokens->count;
	s->index = 0;
	s->depth = 0;
}

void W_ParseCSSStylesheet(const W_CSSSource *source, W_CSSItemList *rules)
{
	W_CSSValueList tokens;
	Stream s;

	tokenStream(source, &tokens, &s);
	consumeStylesheetContents(&s, rules);
	W_FreeCSSValues(&tokens);
}

void W_ParseCSSDeclarationList(const W_CSSSource *source, W_CSSItemList *declarations)
{
	W_CSSValueList tokens;
	Stream s;

	tokenStream(source, &tokens, &s);
	while (!atEnd(&s)) {
		int first;
		W_CSSDeclaration decl;

		discardWhitespace(&s);
		first = s.index;
		if (nextType(&s) == W_CSSSemicolon) {
			discardToken(&s);
		} else if (nextType(&s) == W_CSSAtKeyword) {
			W_CSSRule rule;

			consumeAtRule(&s, 0, &rule);
			W_FreeCSSRule(&rule);
		} else if (!atEnd(&s)) {
			if (consumeDeclaration(&s, 0, &decl))
				addDeclaration(&s, first, &decl, declarations);
			else
				addInvalid(&s, first, declarations);
		}
	}
	W_FreeCSSValues(&tokens);
}

W_CSSParseResult W_ParseCSSRule(const W_CSSSource *source, W_CSSRule *rule)
{
	W_CSSValueList tokens;
	Stream s;
	W_CSSParseResult result = W_CSSParsed;

	memset(rule, 0, sizeof(W_CSSRule));
	tokenStream(source, &tokens, &s);
	discardWhitespace(&s);
	if (atEnd(&s)) {
		result = W_CSSEmpty;
	} else if (nextType(&s) == W_CSSAtKeyword) {
		consumeAtRule(&s, 0, rule);
	} else if (!consumeQualifiedRule(&s, NO_STOP, 0, rule)) {
		result = W_CSSInvalid;
	}
	if (result == W_CSSParsed) {
		discardWhitespace(&s);
		if (!atEnd(&s)) {
			W_FreeCSSRule(rule);
			result = W_CSSExtraInput;
		}
	}
	W_FreeCSSValues(&tokens);
	return result;
}

W_CSSParseResult W_ParseCSSDeclaration(const W_CSSSource *source, W_CSSDeclaration *declaration)
{
	W_CSSValueList tokens;
	Stream s;
	W_CSSParseResult result = W_CSSParsed;

	memset(declaration, 0, sizeof(W_CSSDeclaration));
	tokenStream(source, &tokens, &s);
	discardWhitespace(&s);
	if (atEnd(&s)) {
		result = W_CSSEmpty;
	} else if (!consumeDeclaration(&s, 0, declaration)) {
		result = W_CSSInvalid;
	} else {
		discardWhitespace(&s);
		if (!atEnd(&s)) {
			W_FreeCSSDeclaration(declaration);
			result = W_CSSExtraInput;
		}
	}
	W_FreeCSSValues(&tokens);
	return result;
}

W_CSSParseResult W_ParseCSSComponentValue(const W_CSSSource *source, W_CSSValue *value)
{
	W_CSSValueList tokens;
	Stream s;
	W_CSSParseResult result = W_CSSParsed;

	memset(value, 0, sizeof(W_CSSValue));
	tokenStream(source, &tokens, &s);
	discardWhitespace(&s);
	if (atEnd(&s)) {
		result = W_CSSEmpty;
	} else {
		consumeComponent(&s, value);
		discardWhitespace(&s);
		if (!atEnd(&s)) {
			W_FreeCSSValue(value);
			result = W_CSSExtraInput;
		}
	}
	W_FreeCSSValues(&tokens);
	return result;
}

void W_ParseCSSComponentValues(const W_CSSSource *source, W_CSSValueList *values)
{
	W_CSSValueList tokens;
	Stream s;

	tokenStream(source, &tokens, &s);
	consumeComponents(&s, NO_STOP, 0, values);
	W_FreeCSSValues(&tokens);
}

void W_ParseCSSUnicodeRangeValue(const W_CSSSource *source, size_t start, size_t end, W_CSSValueList *values)
{
	W_CSSValueList tokens = { 0 };
	Stream s = { source, NULL, 0, 0, 0 };

	W_TokenizeCSS(source, start, end, 1, &tokens);
	s.items = tokens.items;
	s.count = tokens.count;
	consumeComponents(&s, NO_STOP, 0, values);
	W_FreeCSSValues(&tokens);
}

void W_ParseCSSCommaSeparated(const W_CSSSource *source, W_CSSValueList **groups, int *count)
{
	W_CSSValueList tokens;
	Stream s;
	int capacity = 0;

	*groups = NULL;
	*count = 0;
	tokenStream(source, &tokens, &s);
	while (!atEnd(&s)) {
		if (*count == capacity) {
			capacity = capacity ? capacity * 2 : LIST_FIRST_CAPACITY;
			*groups = SX_Realloc(*groups, (size_t)capacity * sizeof(W_CSSValueList));
		}
		memset(&(*groups)[*count], 0, sizeof(W_CSSValueList));
		consumeComponents(&s, W_CSSComma, 0, &(*groups)[(*count)++]);
		discardToken(&s);
	}
	W_FreeCSSValues(&tokens);
}

void W_ParseCSSBlockContents(const W_CSSSource *source, const W_CSSValueList *block, W_CSSItemList *items)
{
	Stream s = { source, block->items, block->count, 0, 0 };

	consumeBlockContents(&s, items);
}

/* ------------------------------------------------------------------ */
/* The An+B microsyntax (6.2)                                         */
/* ------------------------------------------------------------------ */

typedef struct {
	const W_CSSValueList *values;
	int i;
} Reader;

static const W_CSSValue *readerNext(Reader *r)
{
	while (r->i < r->values->count && r->values->items[r->i].type == W_CSSWhitespace)
		r->i++;
	return r->i < r->values->count ? &r->values->items[r->i] : NULL;
}

static int isInteger(const W_CSSValue *v)
{
	return v && v->type == W_CSSNumber && v->integer;
}

/* an integer token's value as a long, held to its range */
static long integerValue(const W_CSSValue *v)
{
	if (v->number >= (double)LONG_MAX)
		return LONG_MAX;
	if (v->number <= (double)LONG_MIN)
		return LONG_MIN;
	return (long)v->number;
}

/* "*" of "n-*": one or more digits, read as a number held to LONG_MAX; 0 when they are not */
static int digitsValue(const char *s, long *value)
{
	if (*s == 0)
		return 0;
	*value = 0;
	for (; *s; s++) {
		if (!isDigit((unsigned char)*s))
			return 0;
		*value = *value > (LONG_MAX - 9) / 10 ? LONG_MAX : *value * 10 + (*s - '0');
	}
	return 1;
}

/* the part after An: nothing, a signed integer, or "+"/"-" and a signless one */
static int readB(Reader *r, long *b)
{
	const W_CSSValue *v = readerNext(r);

	if (v == NULL) {
		*b = 0;
		return 1;
	}
	if (isInteger(v) && v->sign) {
		*b = integerValue(v);
		r->i++;
		return 1;
	}
	if (v->type == W_CSSDelim && (v->delim == '+' || v->delim == '-')) {
		int negative = v->delim == '-';

		r->i++;
		v = readerNext(r);
		if (!isInteger(v) || v->sign)
			return 0;
		*b = negative ? -integerValue(v) : integerValue(v);
		r->i++;
		return 1;
	}
	return 0;
}

/* a signless integer, negated: the B of "n- 3" */
static int readNegatedSignless(Reader *r, long *b)
{
	const W_CSSValue *v = readerNext(r);

	if (!isInteger(v) || v->sign)
		return 0;
	*b = -integerValue(v);
	r->i++;
	return 1;
}

/* text read as the n part with a given A: "n", "n-", "n-<digits>" (lowercase already) */
static int readNForms(Reader *r, const char *text, long *b)
{
	long digits;

	if (strcmp(text, "n") == 0)
		return readB(r, b);
	if (strcmp(text, "n-") == 0)
		return readNegatedSignless(r, b);
	if (strncmp(text, "n-", 2) == 0 && digitsValue(text + 2, &digits)) {
		*b = -digits;
		return 1;
	}
	return 0;
}

static char *lowercaseASCII(const char *s)
{
	char *l = SX_Strdup(s);

	for (char *p = l; *p; p++)
		if (*p >= 'A' && *p <= 'Z')
			*p = (char)(*p - 'A' + 'a');
	return l;
}

int W_ParseCSSAnPlusB(const W_CSSValueList *values, long *a, long *b)
{
	Reader r = { values, 0 };
	const W_CSSValue *v = readerNext(&r);
	char *text;
	int ok = 0;

	if (v == NULL)
		return 0;
	r.i++;
	if (isInteger(v)) {
		*a = 0;
		*b = integerValue(v);
		ok = 1;
	} else if (v->type == W_CSSDimension && v->integer) {
		*a = integerValue(v);
		text = lowercaseASCII(v->text);
		ok = readNForms(&r, text, b);
		SX_Free(text);
	} else if (v->type == W_CSSIdent) {
		text = lowercaseASCII(v->text);
		if (strcmp(text, "odd") == 0 || strcmp(text, "even") == 0) {
			*a = 2;
			*b = text[0] == 'o';
			ok = 1;
		} else if (text[0] == '-') {
			*a = -1;
			ok = readNForms(&r, text + 1, b);
		} else {
			*a = 1;
			ok = readNForms(&r, text, b);
		}
		SX_Free(text);
	} else if (v->type == W_CSSDelim && v->delim == '+' && r.i < values->count &&
		   values->items[r.i].type == W_CSSIdent && values->items[r.i].text[0] != '-') {
		/* '+'? before an n with nothing between them */
		text = lowercaseASCII(values->items[r.i].text);
		r.i++;
		*a = 1;
		ok = readNForms(&r, text, b);
		SX_Free(text);
	}
	return ok && readerNext(&r) == NULL;
}

/* ------------------------------------------------------------------ */
/* Serialization (9)                                                  */
/* ------------------------------------------------------------------ */

static void textAddASCII(Text *t, const char *s)
{
	while (*s)
		textAdd(t, (unsigned char)*s++);
}

static void textAddEscape(Text *t, unsigned c)
{
	char hex[16];

	snprintf(hex, sizeof(hex), "\\%x ", c);
	textAddASCII(t, hex);
}

/* an ident's name (or a hash's, a dimension's unit) escaped where it would not read back the same (CSSOM 2.1);
 * start: it begins the token (a hash's name or a unit does not) */
static void textAddName(Text *t, const char *name, int start)
{
	size_t length = strlen(name), i = 0;
	int index = 0;
	unsigned first = 0;

	while (i < length) {
		unsigned c = nextUTF8((const unsigned char *)name, length, &i);

		if (index == 0)
			first = c;
		if (c == 0)
			textAdd(t, 0xFFFD);
		else if ((c >= 0x1 && c <= 0x1F) || c == 0x7F)
			textAddEscape(t, c);
		else if (start && ((index == 0 && isDigit(c)) || (index == 1 && isDigit(c) && first == '-')))
			textAddEscape(t, c);
		else if (start && index == 0 && c == '-' && i == length)
			textAddASCII(t, "\\-");
		else if (isIdent(c))
			textAdd(t, c);
		else {
			textAdd(t, '\\');
			textAdd(t, c);
		}
		index++;
	}
}

/* a dimension's unit: escaped too where it would read as the number's exponent ("1e3" is a number) */
static void textAddUnit(Text *t, const char *unit)
{
	if ((unit[0] == 'e' || unit[0] == 'E')
	    && (isDigit((unsigned char)unit[1])
		|| ((unit[1] == '-' || unit[1] == '+') && isDigit((unsigned char)unit[2])))) {
		textAddEscape(t, (unsigned char)unit[0]);
		textAddName(t, unit + 1, 0);
		return;
	}
	textAddName(t, unit, 1);
}

static void textAddQuoted(Text *t, const char *s)
{
	size_t length = strlen(s), i = 0;

	textAdd(t, '"');
	while (i < length) {
		unsigned c = nextUTF8((const unsigned char *)s, length, &i);

		if (c == 0)
			textAdd(t, 0xFFFD);
		else if ((c >= 0x1 && c <= 0x1F) || c == 0x7F)
			textAddEscape(t, c);
		else if (c == '"' || c == '\\') {
			textAdd(t, '\\');
			textAdd(t, c);
		} else
			textAdd(t, c);
	}
	textAdd(t, '"');
}

static void textAddNumber(Text *t, const W_CSSValue *v)
{
	char number[48];

	if (v->representation) {
		textAddASCII(t, v->representation);
		return;
	}
	snprintf(number, sizeof(number), "%.6g", v->number);
	textAddASCII(t, number);
}

/* what a token starts and ends as, for the comments of the table of 9 */
typedef enum {
	EdgeOther,
	EdgeIdent,		/* an ident */
	EdgeFunction,		/* a function or a url */
	EdgeNumber,
	EdgePercentage,
	EdgeDimension,
	EdgeAtKeyword,
	EdgeHash,
	EdgeUnicodeRange,
	EdgeCDC,
	EdgeOpenParen,
	EdgeDelim
} Edge;

static Edge edgeOf(const W_CSSValue *v)
{
	switch (v->type) {
	case W_CSSIdent:
		return EdgeIdent;
	case W_CSSFunction:
	case W_CSSFunctionToken:
	case W_CSSURL:
	case W_CSSBadURL:
		return EdgeFunction;
	case W_CSSNumber:
		return EdgeNumber;
	case W_CSSPercentage:
		return EdgePercentage;
	case W_CSSDimension:
		return EdgeDimension;
	case W_CSSAtKeyword:
		return EdgeAtKeyword;
	case W_CSSHash:
		return EdgeHash;
	case W_CSSUnicodeRange:
		return EdgeUnicodeRange;
	case W_CSSCDC:
		return EdgeCDC;
	case W_CSSOpenParen:
		return EdgeOpenParen;
	case W_CSSBlock:
		return v->bracket == W_CSSOpenParen ? EdgeOpenParen : EdgeOther;
	case W_CSSDelim:
		return EdgeDelim;
	default:
		return EdgeOther;
	}
}

/* the two tokens, written one after the other, would read as other tokens: a comment goes between (9) */
static int needsComment(const W_CSSValue *a, const W_CSSValue *b)
{
	Edge x = edgeOf(a), y = edgeOf(b);
	unsigned da = x == EdgeDelim ? a->delim : 0, db = y == EdgeDelim ? b->delim : 0;
	int identish = y == EdgeIdent || y == EdgeFunction;
	int numeric = y == EdgeNumber || y == EdgePercentage || y == EdgeDimension;

	switch (x) {
	case EdgeIdent:
		return identish || db == '-' || numeric || y == EdgeCDC || y == EdgeOpenParen;
	case EdgeAtKeyword:
	case EdgeHash:
	case EdgeDimension:
		return identish || db == '-' || numeric || y == EdgeCDC;
	case EdgeNumber:
		return identish || numeric || db == '%';
	case EdgeUnicodeRange:
		return identish || numeric || db == '?';
	case EdgeDelim:
		if (da == '#' || da == '-')
			return identish || numeric || (da == '#' && db == '-');
		if (da == '@')
			return identish || db == '-';
		if (da == '.' || da == '+')
			return numeric;
		if (da == '/')
			return db == '*';
		return 0;
	default:
		return 0;
	}
}

static void writeValues(Text *t, const W_CSSValueList *values);

static void writeValue(Text *t, const W_CSSValue *v)
{
	char buffer[48];

	switch (v->type) {
	case W_CSSIdent:
		textAddName(t, v->text, 1);
		break;
	case W_CSSFunction:
		textAddName(t, v->text, 1);
		textAdd(t, '(');
		writeValues(t, &v->values);
		textAdd(t, ')');
		break;
	case W_CSSFunctionToken:
		textAddName(t, v->text, 1);
		textAdd(t, '(');
		break;
	case W_CSSAtKeyword:
		textAdd(t, '@');
		textAddName(t, v->text, 1);
		break;
	case W_CSSHash:
		textAdd(t, '#');
		textAddName(t, v->text, v->hashID);
		break;
	case W_CSSString:
		textAddQuoted(t, v->text);
		break;
	case W_CSSURL:
		textAddASCII(t, "url(");
		textAddQuoted(t, v->text);
		textAdd(t, ')');
		break;
	case W_CSSDelim:
		textAdd(t, v->delim);
		break;
	case W_CSSNumber:
		textAddNumber(t, v);
		break;
	case W_CSSPercentage:
		textAddNumber(t, v);
		textAdd(t, '%');
		break;
	case W_CSSDimension:
		textAddNumber(t, v);
		textAddUnit(t, v->text);
		break;
	case W_CSSUnicodeRange:
		if (v->rangeStart == v->rangeEnd)
			snprintf(buffer, sizeof(buffer), "U+%X", v->rangeStart);
		else
			snprintf(buffer, sizeof(buffer), "U+%X-%X", v->rangeStart, v->rangeEnd);
		textAddASCII(t, buffer);
		break;
	case W_CSSWhitespace:
		textAdd(t, ' ');
		break;
	case W_CSSCDO:
		textAddASCII(t, "<!--");
		break;
	case W_CSSCDC:
		textAddASCII(t, "-->");
		break;
	case W_CSSColon:
		textAdd(t, ':');
		break;
	case W_CSSSemicolon:
		textAdd(t, ';');
		break;
	case W_CSSComma:
		textAdd(t, ',');
		break;
	case W_CSSOpenSquare:
		textAdd(t, '[');
		break;
	case W_CSSCloseSquare:
		textAdd(t, ']');
		break;
	case W_CSSOpenParen:
		textAdd(t, '(');
		break;
	case W_CSSCloseParen:
		textAdd(t, ')');
		break;
	case W_CSSOpenCurly:
		textAdd(t, '{');
		break;
	case W_CSSCloseCurly:
		textAdd(t, '}');
		break;
	case W_CSSBlock:
		textAdd(t, v->bracket == W_CSSOpenParen ? '(' : v->bracket == W_CSSOpenSquare ? '[' : '{');
		writeValues(t, &v->values);
		textAdd(t, v->bracket == W_CSSOpenParen ? ')' : v->bracket == W_CSSOpenSquare ? ']' : '}');
		break;
	default:
		/* a bad string or url, the end of the file: nothing that reads back */
		break;
	}
}

static void writeValues(Text *t, const W_CSSValueList *values)
{
	for (int i = 0; i < values->count; i++) {
		if (i > 0 && needsComment(&values->items[i - 1], &values->items[i]))
			textAddASCII(t, "/**/");
		writeValue(t, &values->items[i]);
	}
}

char *W_CSSValuesText(const W_CSSValueList *values)
{
	Text t = { 0 };

	writeValues(&t, values);
	return textTake(&t);
}
