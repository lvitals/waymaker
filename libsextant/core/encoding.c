/*
 * encoding.c -- text encodings: labels, byte order marks, decoders, and
 * the prescan of HTML
 *
 * The decoders are those of the WHATWG Encoding Standard, written as it
 * writes them: UTF-8 (an error is each maximal part of a sequence that
 * cannot be completed, as browsers count them), UTF-16 (a lone surrogate
 * is an error), the single-byte encodings by their indexes
 * (encodingdata.c), x-user-defined and replacement. Every error becomes
 * U+FFFD. The output is UTF-8.
 *
 * The prescan is the HTML Standard's (13.2.3.2): <!-- --> skipped, other
 * tags read past by its own way of reading attributes, and a <meta>
 * charset, or http-equiv="content-type" with a content that names one,
 * taken.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "encodingP.h"

#include <Sextant/SXUnicode.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPLACEMENT_CHARACTER 0xFFFD
#define ASCII_LIMIT 0x80
#define USER_DEFINED_BASE 0xF780	/* x-user-defined: byte 0x80 + n is U+F780 + n */
#define LEAD_SURROGATE_FIRST 0xD800
#define TRAIL_SURROGATE_FIRST 0xDC00
#define TRAIL_SURROGATE_LAST 0xDFFF
#define SUPPLEMENTARY_FIRST 0x10000
#define SURROGATE_BITS 10
#define UTF8_MAX_BYTES 4
#define ATTRIBUTE_MAX 256	/* the prescan keeps this much of an attribute's name or value */

static int isASCIIWhitespace(int c)
{
	return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

static int lowerASCII(int c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

/* ------------------------------------------------------------------ */
/* Labels                                                             */
/* ------------------------------------------------------------------ */

const W_Encoding *W_EncodingForLabel(const char *label, size_t length)
{
	char lower[ATTRIBUTE_MAX];
	int lo = 0, hi = W_EncodingLabelCount;

	if (label == NULL)
		return NULL;
	while (length > 0 && isASCIIWhitespace((unsigned char)*label)) {
		label++;
		length--;
	}
	while (length > 0 && isASCIIWhitespace((unsigned char)label[length - 1]))
		length--;
	if (length == 0 || length >= sizeof(lower))
		return NULL;
	for (size_t i = 0; i < length; i++)
		lower[i] = (char)lowerASCII((unsigned char)label[i]);
	lower[length] = 0;
	while (lo < hi) {
		int mid = (lo + hi) / 2, c = strcmp(lower, W_EncodingLabels[mid].label);

		if (c == 0)
			return &W_Encodings[W_EncodingLabels[mid].encoding];
		if (c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return NULL;
}

static const W_Encoding *named(const char *name)
{
	return W_EncodingForLabel(name, strlen(name));
}

const W_Encoding *W_EncodingUTF8(void)
{
	return named("utf-8");
}

const W_Encoding *W_EncodingFromBOM(const unsigned char *bytes, size_t size, size_t *bomLength)
{
	static const struct {
		unsigned char bytes[3];
		size_t length;
		const char *encoding;
	} boms[] = {
		{ { 0xEF, 0xBB, 0xBF }, 3, "utf-8" },
		{ { 0xFE, 0xFF }, 2, "utf-16be" },
		{ { 0xFF, 0xFE }, 2, "utf-16le" },
	};

	for (size_t i = 0; i < sizeof(boms) / sizeof(boms[0]); i++) {
		if (size >= boms[i].length && memcmp(bytes, boms[i].bytes, boms[i].length) == 0) {
			if (bomLength)
				*bomLength = boms[i].length;
			return named(boms[i].encoding);
		}
	}
	if (bomLength)
		*bomLength = 0;
	return NULL;
}

int W_EncodingDecodes(const W_Encoding *encoding)
{
	return encoding && encoding->kind != W_EncodingKindUnsupported;
}

/* ------------------------------------------------------------------ */
/* Decoders                                                           */
/* ------------------------------------------------------------------ */

static size_t putUTF8(char *out, unsigned c)
{
	return (size_t)SXUtf8Encode(c, out);
}

/* the UTF-8 decoder of the Encoding Standard */
static size_t decodeUTF8(const unsigned char *in, size_t size, char *out)
{
	size_t n = 0, i = 0;
	unsigned codePoint = 0, needed = 0, seen = 0, lower = 0x80, upper = 0xBF;

	while (i < size) {
		unsigned b = in[i];

		if (needed == 0) {
			i++;
			if (b < 0x80) {
				n += putUTF8(out + n, b);
			} else if (b >= 0xC2 && b <= 0xDF) {
				needed = 1;
				codePoint = b & 0x1F;
			} else if (b >= 0xE0 && b <= 0xEF) {
				if (b == 0xE0)
					lower = 0xA0;	/* no overlong forms */
				if (b == 0xED)
					upper = 0x9F;	/* no surrogates */
				needed = 2;
				codePoint = b & 0xF;
			} else if (b >= 0xF0 && b <= 0xF4) {
				if (b == 0xF0)
					lower = 0x90;
				if (b == 0xF4)
					upper = 0x8F;	/* nothing past U+10FFFF */
				needed = 3;
				codePoint = b & 0x7;
			} else {
				n += putUTF8(out + n, REPLACEMENT_CHARACTER);
			}
			continue;
		}
		if (b < lower || b > upper) {
			/* the sequence so far is one error; the byte is read again as a start */
			codePoint = needed = seen = 0;
			lower = 0x80;
			upper = 0xBF;
			n += putUTF8(out + n, REPLACEMENT_CHARACTER);
			continue;
		}
		i++;
		lower = 0x80;
		upper = 0xBF;
		codePoint = codePoint << 6 | (b & 0x3F);
		if (++seen == needed) {
			n += putUTF8(out + n, codePoint);
			codePoint = needed = seen = 0;
		}
	}
	if (needed)
		n += putUTF8(out + n, REPLACEMENT_CHARACTER);
	return n;
}

/* the UTF-16 decoder of the Encoding Standard */
static size_t decodeUTF16(const unsigned char *in, size_t size, int bigEndian, char *out)
{
	size_t n = 0, i = 0;
	long leadSurrogate = -1;

	while (i + 1 < size) {
		unsigned unit = bigEndian ? (unsigned)in[i] << 8 | in[i + 1] : (unsigned)in[i + 1] << 8 | in[i];

		if (leadSurrogate >= 0) {
			unsigned lead = (unsigned)leadSurrogate;

			leadSurrogate = -1;
			if (unit >= TRAIL_SURROGATE_FIRST && unit <= TRAIL_SURROGATE_LAST) {
				n += putUTF8(out + n, SUPPLEMENTARY_FIRST + ((lead - LEAD_SURROGATE_FIRST) << SURROGATE_BITS)
					     + (unit - TRAIL_SURROGATE_FIRST));
				i += 2;
				continue;
			}
			n += putUTF8(out + n, REPLACEMENT_CHARACTER);	/* the lead alone; the unit read again */
			continue;
		}
		i += 2;
		if (unit >= LEAD_SURROGATE_FIRST && unit < TRAIL_SURROGATE_FIRST)
			leadSurrogate = unit;
		else if (unit >= TRAIL_SURROGATE_FIRST && unit <= TRAIL_SURROGATE_LAST)
			n += putUTF8(out + n, REPLACEMENT_CHARACTER);
		else
			n += putUTF8(out + n, unit);
	}
	if (leadSurrogate >= 0 || i < size)
		n += putUTF8(out + n, REPLACEMENT_CHARACTER);	/* a surrogate or a byte left over */
	return n;
}

char *W_DecodeText(const W_Encoding *encoding, const unsigned char *bytes, size_t size, size_t *length)
{
	/* the most UTF-8 a byte can become: three (U+FFFD, or a code point of the BMP) */
	char *out;
	size_t n = 0;

	if (!W_EncodingDecodes(encoding) || size > (((size_t)-1) - UTF8_MAX_BYTES) / 3)
		return NULL;
	if ((out = malloc(size * 3 + UTF8_MAX_BYTES)) == NULL)
		return NULL;
	switch (encoding->kind) {
	case W_EncodingKindUTF8:
		n = decodeUTF8(bytes, size, out);
		break;
	case W_EncodingKindUTF16LE:
	case W_EncodingKindUTF16BE:
		n = decodeUTF16(bytes, size, encoding->kind == W_EncodingKindUTF16BE, out);
		break;
	case W_EncodingKindSingleByte: {
		const unsigned short *index = W_EncodingIndexes[encoding->index];

		for (size_t i = 0; i < size; i++)
			n += putUTF8(out + n, bytes[i] < ASCII_LIMIT ? bytes[i] : index[bytes[i] - ASCII_LIMIT]);
		break;
	}
	case W_EncodingKindUserDefined:
		for (size_t i = 0; i < size; i++)
			n += putUTF8(out + n, bytes[i] < ASCII_LIMIT ? bytes[i] : USER_DEFINED_BASE + bytes[i] - ASCII_LIMIT);
		break;
	case W_EncodingKindReplacement:
		if (size > 0)
			n = putUTF8(out, REPLACEMENT_CHARACTER);
		break;
	case W_EncodingKindUnsupported:
		break;
	}
	out[n] = 0;
	if (length)
		*length = n;
	return out;
}

/* ------------------------------------------------------------------ */
/* The prescan of HTML                                                */
/* ------------------------------------------------------------------ */

typedef struct {
	const unsigned char *bytes;
	size_t end, pos;
} Prescan;

typedef struct {
	char name[ATTRIBUTE_MAX], value[ATTRIBUTE_MAX];
	size_t nameLength, valueLength;
} Attribute;

static void append(char *s, size_t *length, int c)
{
	if (*length + 1 < ATTRIBUTE_MAX)
		s[(*length)++] = (char)c;
	s[*length] = 0;
}

/* "get an attribute": 1 with one read, 0 when there is none more (a '>', or the end) */
static int getAttribute(Prescan *p, Attribute *a)
{
	const unsigned char *b = p->bytes;

	a->nameLength = a->valueLength = 0;
	a->name[0] = a->value[0] = 0;
	while (p->pos < p->end && (isASCIIWhitespace(b[p->pos]) || b[p->pos] == '/'))
		p->pos++;
	if (p->pos >= p->end || b[p->pos] == '>')
		return 0;
	/* the name */
	for (;; p->pos++) {
		if (p->pos >= p->end)
			return 0;
		if (b[p->pos] == '=' && a->nameLength > 0) {
			p->pos++;
			goto value;
		}
		if (isASCIIWhitespace(b[p->pos]))
			break;
		if (b[p->pos] == '/' || b[p->pos] == '>')
			return 1;
		append(a->name, &a->nameLength, lowerASCII(b[p->pos]));
	}
	/* spaces, then maybe '=' */
	while (p->pos < p->end && isASCIIWhitespace(b[p->pos]))
		p->pos++;
	if (p->pos >= p->end || b[p->pos] != '=')
		return p->pos < p->end;
	p->pos++;
value:
	while (p->pos < p->end && isASCIIWhitespace(b[p->pos]))
		p->pos++;
	if (p->pos >= p->end)
		return 0;
	if (b[p->pos] == '"' || b[p->pos] == '\'') {
		int quote = b[p->pos];

		for (p->pos++; p->pos < p->end; p->pos++) {
			if (b[p->pos] == quote) {
				p->pos++;
				return 1;
			}
			append(a->value, &a->valueLength, lowerASCII(b[p->pos]));
		}
		return 0;
	}
	if (b[p->pos] == '>')
		return 1;
	for (; p->pos < p->end; p->pos++) {
		if (isASCIIWhitespace(b[p->pos]) || b[p->pos] == '>')
			return 1;
		append(a->value, &a->valueLength, lowerASCII(b[p->pos]));
	}
	return 0;
}

/* the encoding the content of a <meta http-equiv="content-type"> names ("text/html; charset=koi8-r"); NULL: none */
static const W_Encoding *encodingInContent(const char *s, size_t length)
{
	static const char word[] = "charset";
	size_t pos = 0, wordLength = sizeof(word) - 1;

	for (;;) {
		size_t at;

		for (at = pos; at + wordLength <= length; at++) {
			size_t k;

			for (k = 0; k < wordLength && lowerASCII((unsigned char)s[at + k]) == word[k]; k++)
				;
			if (k == wordLength)
				break;
		}
		if (at + wordLength > length)
			return NULL;
		pos = at + wordLength;
		while (pos < length && isASCIIWhitespace((unsigned char)s[pos]))
			pos++;
		if (pos < length && s[pos] == '=')
			break;
		/* "charset" not followed by '=': looked for again after it */
	}
	pos++;
	while (pos < length && isASCIIWhitespace((unsigned char)s[pos]))
		pos++;
	if (pos >= length)
		return NULL;
	if (s[pos] == '"' || s[pos] == '\'') {
		const char *close = memchr(s + pos + 1, s[pos], length - pos - 1);

		return close ? W_EncodingForLabel(s + pos + 1, (size_t)(close - (s + pos + 1))) : NULL;
	}
	{
		size_t start = pos;

		while (pos < length && !isASCIIWhitespace((unsigned char)s[pos]) && s[pos] != ';')
			pos++;
		return W_EncodingForLabel(s + start, pos - start);
	}
}

/* the bytes at the position begin so, ASCII case ignored */
static int startsWith(const Prescan *p, const char *s)
{
	size_t n = strlen(s);

	if (p->pos + n > p->end)
		return 0;
	for (size_t i = 0; i < n; i++)
		if (lowerASCII(p->bytes[p->pos + i]) != s[i])
			return 0;
	return 1;
}

static int isASCIIAlpha(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* a <meta>'s attributes, the position after its name: the encoding it declares, or NULL */
static const W_Encoding *metaEncoding(Prescan *p)
{
	enum { NAME_HTTP_EQUIV, NAME_CONTENT, NAME_CHARSET, NAMES };
	static const char *const names[NAMES] = { "http-equiv", "content", "charset" };
	int seen[NAMES] = { 0 }, gotPragma = 0, needPragma = -1;	/* -1: not known */
	const W_Encoding *charset = NULL;
	Attribute a;

	while (getAttribute(p, &a)) {
		int which = -1;

		for (int i = 0; i < NAMES; i++)
			if (strcmp(a.name, names[i]) == 0)
				which = i;
		if (which < 0 || seen[which])
			continue;	/* another attribute, or one already seen: only the first counts */
		seen[which] = 1;
		if (which == NAME_HTTP_EQUIV) {
			gotPragma = gotPragma || strcmp(a.value, "content-type") == 0;
		} else if (which == NAME_CONTENT && charset == NULL) {
			const W_Encoding *found = encodingInContent(a.value, a.valueLength);

			if (found) {
				charset = found;
				needPragma = 1;
			}
		} else if (which == NAME_CHARSET) {
			charset = W_EncodingForLabel(a.value, a.valueLength);
			needPragma = 0;
		}
	}
	if (needPragma < 0 || (needPragma && !gotPragma) || charset == NULL)
		return NULL;
	/* a page that says UTF-16 in its own text is not UTF-16: it could not have been read so far */
	if (charset->kind == W_EncodingKindUTF16BE || charset->kind == W_EncodingKindUTF16LE)
		return W_EncodingUTF8();
	if (charset->kind == W_EncodingKindUserDefined)
		return named("windows-1252");
	return charset;
}

/* the prescan: the encoding a <meta> in the first bytes declares; NULL when none does */
static const W_Encoding *prescan(const unsigned char *bytes, size_t size)
{
	Prescan p = { bytes, size < W_HTML_PRESCAN_BYTES ? size : W_HTML_PRESCAN_BYTES, 0 };
	Attribute a;

	for (; p.pos < p.end; p.pos++) {
		if (startsWith(&p, "<!--")) {
			/* to the '>' of the first "-->" after the '<': "<!-->" ends at once */
			size_t at;

			for (at = p.pos + 2; at + 3 <= p.end && memcmp(bytes + at, "-->", 3) != 0; at++)
				;
			if (at + 3 > p.end)
				return NULL;
			p.pos = at + 2;
		} else if (startsWith(&p, "<meta") && p.pos + 5 < p.end
			   && (isASCIIWhitespace(bytes[p.pos + 5]) || bytes[p.pos + 5] == '/')) {
			const W_Encoding *found;

			p.pos += 5;
			if ((found = metaEncoding(&p)) != NULL)
				return found;
		} else if (p.pos + 1 < p.end && bytes[p.pos] == '<'
			   && (isASCIIAlpha(bytes[p.pos + 1])
			       || (bytes[p.pos + 1] == '/' && p.pos + 2 < p.end && isASCIIAlpha(bytes[p.pos + 2])))) {
			/* another tag: its name, then its attributes, read past */
			while (p.pos < p.end && !isASCIIWhitespace(bytes[p.pos]) && bytes[p.pos] != '>')
				p.pos++;
			while (getAttribute(&p, &a))
				;
		} else if (startsWith(&p, "<!") || startsWith(&p, "</") || startsWith(&p, "<?")) {
			const unsigned char *close = memchr(bytes + p.pos, '>', p.end - p.pos);

			if (close == NULL)
				return NULL;
			p.pos = (size_t)(close - bytes);
		}
	}
	return NULL;
}

const W_Encoding *W_SniffHTMLEncoding(const unsigned char *bytes, size_t size, const char *transportLabel,
				      W_EncodingConfidence *confidence)
{
	const W_Encoding *found = W_EncodingFromBOM(bytes, size, NULL);
	W_EncodingConfidence how = W_EncodingCertain;

	if (found == NULL && transportLabel)
		found = W_EncodingForLabel(transportLabel, strlen(transportLabel));
	if (found == NULL) {
		how = W_EncodingTentative;
		found = prescan(bytes, size);
	}
	if (found == NULL)
		found = named("windows-1252");
	if (confidence)
		*confidence = how;
	return found;
}

/* ------------------------------------------------------------------ */
/* Encoding                                                           */
/* ------------------------------------------------------------------ */

#define REFERENCE_MAX 10	/* "&#1114111;" */

unsigned char *W_EncodeText(const W_Encoding *encoding, const char *text, size_t length, size_t *size)
{
	int asUTF8 = encoding->kind != W_EncodingKindSingleByte && encoding->kind != W_EncodingKindUserDefined;
	unsigned char *out;
	size_t n = 0;

	if (length > ((size_t)-1 - 1) / REFERENCE_MAX || (out = malloc(length * REFERENCE_MAX + 1)) == NULL)
		return NULL;
	if (asUTF8) {
		/* UTF-8, and those whose output encoding is UTF-8 (UTF-16, replacement), or not encoded yet */
		memcpy(out, text, length);
		n = length;
	}
	for (size_t i = 0; !asUTF8 && i < length;) {
		unsigned c;
		int byte = -1;

		i += (size_t)SXUtf8Decode(text + i, length - i, &c);
		if (c < ASCII_LIMIT)
			byte = (int)c;
		else if (encoding->kind == W_EncodingKindUserDefined && c >= USER_DEFINED_BASE
			 && c < USER_DEFINED_BASE + W_ENCODING_HIGH_BYTES)
			byte = (int)(c - USER_DEFINED_BASE + ASCII_LIMIT);
		else if (encoding->kind == W_EncodingKindSingleByte)
			for (int k = 0; k < W_ENCODING_HIGH_BYTES && byte < 0; k++)
				if (W_EncodingIndexes[encoding->index][k] == c)
					byte = k + ASCII_LIMIT;
		if (byte >= 0)
			out[n++] = (unsigned char)byte;
		else
			n += (size_t)sprintf((char *)out + n, "&#%u;", c);
	}
	out[n] = 0;
	if (size)
		*size = n;
	return out;
}
