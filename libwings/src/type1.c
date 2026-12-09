/*
 * type1.c -- Type 1 fonts
 *
 * As the Adobe Type 1 Font Format (version 1.1, 1990) describes them, in
 * the three shapes they come in: PFA (text, the private part encrypted
 * as hexadecimal or as binary, which is also how PDF embeds them) and
 * PFB (the same parts in segments of a small binary header).
 *
 * The clear text gives the FontMatrix, FontBBox and Encoding. The
 * private part, decrypted with the eexec key, gives lenIV, the Subrs and
 * the CharStrings, each decrypted with the charstring key. A charstring
 * is run by an interpreter of its commands: hints are skipped, the flex
 * and hint replacement OtherSubrs (0 to 3) are done as the specification
 * defines them, and seac draws an accented character from the base and
 * accent glyphs its StandardEncoding codes name.
 *
 * Every read is bounds checked: a broken font gives empty glyphs or no
 * font, never a crash.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "type1.h"
#include <WINGs/WFontFile.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* encryption (chapter 7) */
#define EEXEC_KEY 55665
#define CHARSTRING_KEY 4330
#define CRYPT_C1 52845u
#define CRYPT_C2 22719u
#define EEXEC_LEAD 4		/* the random bytes the private part begins with */
#define DEFAULT_LEN_IV 4	/* the same, for each charstring, unless lenIV says otherwise */
#define HEX_PROBE 4		/* hexadecimal when the private part's first bytes are all hex digits */

/* PFB segments: a marker, a type and a little endian length */
#define PFB_MARKER 0x80
#define PFB_ASCII 1
#define PFB_BINARY 2
#define PFB_END 3
#define PFB_HEADER 6

/* the interpreter (chapter 6) */
#define STACK_MAX 48		/* the specification's limit is 24 */
#define SUBR_DEPTH_MAX 10
#define FLEX_POINTS 7		/* the reference point and the six of the two curves */
#define OTHERSUBR_ARGS_MAX 16
#define SEAC_DEPTH_MAX 1	/* the parts of an accented character are not accented themselves */
#define FONT_UNITS_DEFAULT 1000	/* the FontMatrix of nearly every font: 0.001 */
#define TOKEN_MAX 128		/* the longest token read as a number */

enum {
	OTHERSUBR_FLEX_END = 0,
	OTHERSUBR_FLEX_BEGIN = 1,
	OTHERSUBR_FLEX_POINT = 2,
	OTHERSUBR_HINT_REPLACEMENT = 3
};

typedef struct {
	size_t offset, length;	/* into the font's private bytes, lenIV bytes already left out */
} Span;

typedef struct {
	Span name;		/* into the private bytes */
	Span charString;
} Glyph;

struct W_Type1Font {
	unsigned char *clear;		/* the clear text */
	size_t clearSize;
	unsigned char *private;		/* the private part, decrypted */
	size_t privateSize;
	Glyph *glyphs;
	unsigned glyphCount, glyphCapacity;
	Span *subrs;
	unsigned subrCount;
	double matrix, bbox[4];
	Span encoding[W_ENCODING_CODES];	/* names, into the clear text; length 0: none */
	int standardEncoding;
};

/* ------------------------------------------------------------------ */
/* Bytes                                                              */
/* ------------------------------------------------------------------ */

static void decrypt(unsigned char *p, size_t n, unsigned short key)
{
	unsigned short r = key;

	for (size_t i = 0; i < n; i++) {
		unsigned char c = p[i];

		p[i] = (unsigned char)(c ^ (r >> 8));
		r = (unsigned short)(((unsigned)c + r) * CRYPT_C1 + CRYPT_C2);
	}
}

static int isSpace(int c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0;
}

static int hexValue(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static unsigned long littleEndian32(const unsigned char *p)
{
	return (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24;
}

/* PFB segments joined: the text then the binary, as PFA with a binary private part; NULL when broken */
static unsigned char *unwrapPFB(const unsigned char *data, size_t size, size_t *outSize)
{
	unsigned char *out = malloc(size);
	size_t at = 0, n = 0;

	if (out == NULL)
		return NULL;
	while (at + 2 <= size && data[at] == PFB_MARKER && data[at + 1] != PFB_END) {
		unsigned long length;

		if (at + PFB_HEADER > size || (data[at + 1] != PFB_ASCII && data[at + 1] != PFB_BINARY))
			break;
		length = littleEndian32(data + at + 2);
		at += PFB_HEADER;
		if (length > size - at)
			length = size - at;
		memcpy(out + n, data + at, length);
		n += length;
		at += length;
	}
	*outSize = n;
	return out;
}

int W_IsType1Font(const unsigned char *data, size_t size)
{
	static const char *const signatures[] = { "%!PS-AdobeFont", "%!FontType1" };

	if (size >= PFB_HEADER && data[0] == PFB_MARKER && data[1] == PFB_ASCII) {
		data += PFB_HEADER;
		size -= PFB_HEADER;
	}
	for (size_t i = 0; i < sizeof(signatures) / sizeof(signatures[0]); i++) {
		size_t n = strlen(signatures[i]);

		if (size >= n && memcmp(data, signatures[i], n) == 0)
			return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Tokens                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
	const unsigned char *data;
	size_t size, at;
} Lexer;

typedef struct {
	const unsigned char *text;
	size_t length;
} Token;

static int isDelimiter(int c)
{
	return strchr("()<>[]{}/%", c) != NULL && c != 0;
}

/* the next token; 0 at the end. A literal name keeps its slash; strings and procedures' brackets are tokens. */
static int nextToken(Lexer *lx, Token *t)
{
	const unsigned char *d = lx->data;

	for (;;) {
		while (lx->at < lx->size && isSpace(d[lx->at]))
			lx->at++;
		if (lx->at < lx->size && d[lx->at] == '%') {
			while (lx->at < lx->size && d[lx->at] != '\n' && d[lx->at] != '\r')
				lx->at++;
			continue;
		}
		break;
	}
	if (lx->at >= lx->size)
		return 0;
	t->text = d + lx->at;
	if (d[lx->at] == '(') {
		int depth = 0;

		/* a string, nested parentheses and escapes included */
		do {
			if (d[lx->at] == '\\')
				lx->at++;
			else if (d[lx->at] == '(')
				depth++;
			else if (d[lx->at] == ')')
				depth--;
			lx->at++;
		} while (lx->at < lx->size && depth > 0);
	} else if (strchr("[]{}", d[lx->at])) {
		lx->at++;
	} else {
		if (d[lx->at] == '/' || d[lx->at] == '<' || d[lx->at] == '>')
			lx->at++;
		while (lx->at < lx->size && !isSpace(d[lx->at]) && !isDelimiter(d[lx->at]))
			lx->at++;
		if (d + lx->at == t->text)
			lx->at++;	/* a delimiter out of place, such as a lone ')': a token of its own */
	}
	if (lx->at > lx->size)
		lx->at = lx->size;
	t->length = (size_t)(d + lx->at - t->text);
	return 1;
}

static int tokenIs(const Token *t, const char *word)
{
	return t->length == strlen(word) && memcmp(t->text, word, t->length) == 0;
}

/* the token as a number; 0 when it is none */
static int tokenNumber(const Token *t, double *value)
{
	char text[TOKEN_MAX];
	char *end;

	if (t->length == 0 || t->length >= sizeof(text))
		return 0;
	memcpy(text, t->text, t->length);
	text[t->length] = 0;
	*value = strtod(text, &end);
	return *end == 0;
}

static int numberToken(Lexer *lx, double *value)
{
	Token t;

	return nextToken(lx, &t) && tokenNumber(&t, value);
}

/* the numbers of an array or procedure, [ ... ] or { ... }: up to max; how many */
static int readNumbers(Lexer *lx, double *values, int max)
{
	Token t;
	int n = 0;

	if (!nextToken(lx, &t) || !(tokenIs(&t, "[") || tokenIs(&t, "{")))
		return 0;
	while (nextToken(lx, &t) && !tokenIs(&t, "]") && !tokenIs(&t, "}"))
		if (n < max && tokenNumber(&t, &values[n]))
			n++;
	return n;
}

/* ------------------------------------------------------------------ */
/* The clear text                                                     */
/* ------------------------------------------------------------------ */

static void readEncoding(W_Type1Font *font, Lexer *lx)
{
	Token t;

	if (!nextToken(lx, &t))
		return;
	if (tokenIs(&t, "StandardEncoding")) {
		font->standardEncoding = 1;
		return;
	}
	/* 256 array 0 1 255 {1 index exch /.notdef put} for, then dup code /name put ..., to def */
	while (nextToken(lx, &t) && !tokenIs(&t, "def")) {
		double code;
		Token name;

		if (!tokenIs(&t, "dup"))
			continue;
		if (!numberToken(lx, &code) || !nextToken(lx, &name))
			return;
		if (code >= 0 && code < W_ENCODING_CODES && name.length > 1 && name.text[0] == '/') {
			font->encoding[(int)code].offset = (size_t)(name.text + 1 - font->clear);
			font->encoding[(int)code].length = name.length - 1;
		}
	}
}

/* the clear text's entries; where the encrypted part begins, 0 when there is no eexec */
static size_t readClearText(W_Type1Font *font)
{
	Lexer lx = { font->clear, font->clearSize, 0 };
	Token t;

	while (nextToken(&lx, &t)) {
		if (tokenIs(&t, "/FontMatrix")) {
			double m[6];

			if (readNumbers(&lx, m, 6) == 6 && m[0] > 0)
				font->matrix = m[0];
		} else if (tokenIs(&t, "/FontBBox")) {
			readNumbers(&lx, font->bbox, 4);
		} else if (tokenIs(&t, "/Encoding")) {
			readEncoding(font, &lx);
		} else if (tokenIs(&t, "eexec")) {
			/* the encrypted part begins after the one end of line (or space) that follows: its first
			 * byte may itself look like white space */
			if (lx.at < lx.size && font->clear[lx.at] == '\r')
				lx.at++;
			if (lx.at < lx.size && (font->clear[lx.at] == '\n' || font->clear[lx.at] == ' '
						|| font->clear[lx.at] == '\t'))
				lx.at++;
			return lx.at < lx.size ? lx.at : 0;
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* The private part                                                   */
/* ------------------------------------------------------------------ */

/* the encrypted part as bytes: hexadecimal decoded, or as it is; then decrypted */
static int readPrivatePart(W_Type1Font *font, size_t start)
{
	const unsigned char *p = font->clear + start;
	size_t n = font->clearSize - start, hex = 0;

	for (size_t i = 0; i < n && i < HEX_PROBE; i++)
		if (hexValue(p[i]) >= 0)
			hex++;
	font->private = malloc(n + 1);
	if (font->private == NULL)
		return 0;
	if (hex == HEX_PROBE) {
		int high = -1;

		font->privateSize = 0;
		for (size_t i = 0; i < n; i++) {
			int v = hexValue(p[i]);

			if (v < 0) {
				if (isSpace(p[i]))
					continue;
				break;	/* the clear text after it: zeros and cleartomark */
			}
			if (high < 0) {
				high = v;
			} else {
				font->private[font->privateSize++] = (unsigned char)(high << 4 | v);
				high = -1;
			}
		}
	} else {
		memcpy(font->private, p, n);
		font->privateSize = n;
	}
	decrypt(font->private, font->privateSize, EEXEC_KEY);
	font->clearSize = start;	/* what follows eexec is not clear text */
	return font->privateSize > EEXEC_LEAD;
}

/* n binary bytes after the token that announces them (RD or -|) and one space; 0 when they do not fit */
static int binaryAfter(Lexer *lx, double n, Span *span)
{
	Token rd;

	if (!nextToken(lx, &rd) || n < 0 || lx->at + 1 > lx->size || (double)(lx->size - lx->at - 1) < n)
		return 0;
	span->offset = lx->at + 1;
	span->length = (size_t)n;
	lx->at = span->offset + span->length;
	return 1;
}

static int addGlyph(W_Type1Font *font, const Glyph *glyph)
{
	if (font->glyphCount == font->glyphCapacity) {
		unsigned capacity = font->glyphCapacity ? font->glyphCapacity * 2 : 256;
		Glyph *grown = realloc(font->glyphs, sizeof(Glyph) * capacity);

		if (grown == NULL)
			return 0;
		font->glyphs = grown;
		font->glyphCapacity = capacity;
	}
	font->glyphs[font->glyphCount++] = *glyph;
	return 1;
}

static void readSubrs(W_Type1Font *font, Lexer *lx)
{
	double count;
	Token t;

	if (!numberToken(lx, &count) || count < 0 || count > (double)lx->size)
		return;
	free(font->subrs);
	font->subrCount = (unsigned)count;
	font->subrs = calloc(font->subrCount ? font->subrCount : 1, sizeof(Span));
	if (font->subrs == NULL) {
		font->subrCount = 0;
		return;
	}
	/* dup index length RD <bytes> NP, until the array is put in the dictionary */
	for (;;) {
		size_t before = lx->at;
		double index, length;
		Span span;

		if (!nextToken(lx, &t))
			return;
		if (t.text[0] == '/') {
			lx->at = before;	/* the next entry of the dictionary */
			return;
		}
		if (!tokenIs(&t, "dup"))
			continue;
		if (!numberToken(lx, &index) || !numberToken(lx, &length) || !binaryAfter(lx, length, &span))
			return;
		if (index >= 0 && index < font->subrCount)
			font->subrs[(unsigned)index] = span;
	}
}

static int readCharStrings(W_Type1Font *font, Lexer *lx)
{
	Token t;

	/* count dict dup begin */
	while (nextToken(lx, &t) && !tokenIs(&t, "begin"))
		;
	/* /name length RD <bytes> ND, until end */
	while (nextToken(lx, &t) && !tokenIs(&t, "end")) {
		Glyph glyph;
		double length;

		if (t.text[0] != '/' || t.length < 2)
			continue;
		glyph.name.offset = (size_t)(t.text + 1 - font->private);
		glyph.name.length = t.length - 1;
		if (!numberToken(lx, &length) || !binaryAfter(lx, length, &glyph.charString))
			return 0;
		if (!addGlyph(font, &glyph))
			return 0;
	}
	return font->glyphCount > 0;
}

/* a charstring decrypted, its first lenIV bytes left out; a negative lenIV: not encrypted */
static void decryptCharString(W_Type1Font *font, Span *s, double lenIV)
{
	if (lenIV < 0)
		return;
	decrypt(font->private + s->offset, s->length, CHARSTRING_KEY);
	if (s->length < (size_t)lenIV) {
		s->length = 0;
	} else {
		s->offset += (size_t)lenIV;
		s->length -= (size_t)lenIV;
	}
}

static int readPrivateDict(W_Type1Font *font)
{
	Lexer lx = { font->private, font->privateSize, EEXEC_LEAD };
	double lenIV = DEFAULT_LEN_IV;
	Token t;
	int haveCharStrings = 0;

	while (!haveCharStrings && nextToken(&lx, &t)) {
		if (tokenIs(&t, "/lenIV"))
			numberToken(&lx, &lenIV);
		else if (tokenIs(&t, "/Subrs"))
			readSubrs(font, &lx);
		else if (tokenIs(&t, "/CharStrings"))
			haveCharStrings = readCharStrings(font, &lx);
	}
	if (!haveCharStrings)
		return 0;
	for (unsigned i = 0; i < font->glyphCount; i++)
		decryptCharString(font, &font->glyphs[i].charString, lenIV);
	for (unsigned i = 0; i < font->subrCount; i++)
		decryptCharString(font, &font->subrs[i], lenIV);
	return 1;
}

/* .notdef first, as glyph 0 of every font is; an empty one when the font has none */
static int notdefFirst(W_Type1Font *font)
{
	for (unsigned i = 0; i < font->glyphCount; i++) {
		const Span *n = &font->glyphs[i].name;

		if (n->length == 7 && memcmp(font->private + n->offset, ".notdef", 7) == 0) {
			Glyph g = font->glyphs[i];

			memmove(font->glyphs + 1, font->glyphs, sizeof(Glyph) * i);
			font->glyphs[0] = g;
			return 1;
		}
	}
	{
		Glyph empty;

		memset(&empty, 0, sizeof(empty));
		if (!addGlyph(font, &empty))
			return 0;
		memmove(font->glyphs + 1, font->glyphs, sizeof(Glyph) * (font->glyphCount - 1));
		font->glyphs[0] = empty;
	}
	return 1;
}

W_Type1Font *W_OpenType1Font(const unsigned char *data, size_t size)
{
	W_Type1Font *font;
	size_t start;

	if (!W_IsType1Font(data, size))
		return NULL;
	font = calloc(1, sizeof(W_Type1Font));
	if (font == NULL)
		return NULL;
	if (data[0] == PFB_MARKER) {
		font->clear = unwrapPFB(data, size, &font->clearSize);
	} else if ((font->clear = malloc(size)) != NULL) {
		memcpy(font->clear, data, size);
		font->clearSize = size;
	}
	font->matrix = 1.0 / FONT_UNITS_DEFAULT;
	if (font->clear == NULL || (start = readClearText(font)) == 0 || !readPrivatePart(font, start)
	    || !readPrivateDict(font) || !notdefFirst(font)) {
		W_CloseType1Font(font);
		return NULL;
	}
	return font;
}

void W_CloseType1Font(W_Type1Font *font)
{
	if (font == NULL)
		return;
	free(font->clear);
	free(font->private);
	free(font->glyphs);
	free(font->subrs);
	free(font);
}

/* ------------------------------------------------------------------ */
/* Glyphs and names                                                   */
/* ------------------------------------------------------------------ */

unsigned W_Type1GlyphCount(const W_Type1Font *font)
{
	return font->glyphCount;
}

unsigned W_Type1UnitsPerEm(const W_Type1Font *font)
{
	return (unsigned)lround(1 / font->matrix);
}

void W_Type1BoundingBox(const W_Type1Font *font, double bbox[4])
{
	memcpy(bbox, font->bbox, sizeof(font->bbox));
}

static unsigned glyphNamed(const W_Type1Font *font, const char *name, size_t length)
{
	for (unsigned i = 1; i < font->glyphCount; i++) {
		const Span *n = &font->glyphs[i].name;

		if (n->length == length && memcmp(font->private + n->offset, name, length) == 0)
			return i;
	}
	return 0;
}

unsigned W_Type1GlyphByName(const W_Type1Font *font, const char *name)
{
	return name ? glyphNamed(font, name, strlen(name)) : 0;
}

int W_Type1GlyphName(const W_Type1Font *font, unsigned glyph, char *name, size_t size)
{
	const Span *n;

	if (size == 0)
		return 0;
	name[0] = 0;
	if (glyph >= font->glyphCount)
		return 0;
	if (glyph == 0) {
		if (size <= strlen(".notdef"))
			return 0;
		strcpy(name, ".notdef");
		return 1;
	}
	n = &font->glyphs[glyph].name;
	if (n->length >= size)
		return 0;
	memcpy(name, font->private + n->offset, n->length);
	name[n->length] = 0;
	return 1;
}

/* the glyph a StandardEncoding code names; 0: none */
static unsigned standardGlyph(const W_Type1Font *font, int code)
{
	const char *name;

	if (code < 0 || code >= W_ENCODING_CODES || W_CFFStandardEncoding[code] == 0)
		return 0;
	name = W_CFFStandardStrings[W_CFFStandardEncoding[code]];
	return glyphNamed(font, name, strlen(name));
}

void W_Type1Encoding(const W_Type1Font *font, unsigned glyphs[W_ENCODING_CODES])
{
	for (int code = 0; code < W_ENCODING_CODES; code++) {
		const Span *n = &font->encoding[code];

		if (font->standardEncoding)
			glyphs[code] = standardGlyph(font, code);
		else
			glyphs[code] = n->length ? glyphNamed(font, (const char *)font->clear + n->offset, n->length) : 0;
	}
}

/* ------------------------------------------------------------------ */
/* Charstrings                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
	const W_Type1Font *font;
	const W_OutlineSink *sink;
	double stack[STACK_MAX];
	int sp;
	double results[OTHERSUBR_ARGS_MAX];	/* what OtherSubrs leave for pop: the last first */
	int resultCount;
	double x, y;		/* the current point, in the glyph's space */
	double originX, originY;	/* where the glyph's origin is: an accent's is moved */
	double sideBearing, width;
	int open;		/* a contour is begun */
	int flexing;
	double flex[2 * FLEX_POINTS];
	int flexCount;
	int depth, seacDepth, ended, failed;
} Run;

static void emitMove(Run *r)
{
	r->sink->moveTo(r->sink->context, r->originX + r->x, r->originY + r->y);
	r->open = 1;
}

/* a segment needs a contour: one begins at the current point if none is open */
static void beginContour(Run *r)
{
	if (!r->open)
		emitMove(r);
}

static void moveBy(Run *r, double dx, double dy)
{
	r->x += dx;
	r->y += dy;
	if (r->flexing) {
		/* the points of a flex are gathered, then drawn as two curves */
		if (r->flexCount < FLEX_POINTS) {
			r->flex[2 * r->flexCount] = r->x;
			r->flex[2 * r->flexCount + 1] = r->y;
			r->flexCount++;
		}
		return;
	}
	emitMove(r);
}

static void lineBy(Run *r, double dx, double dy)
{
	beginContour(r);
	r->x += dx;
	r->y += dy;
	r->sink->lineTo(r->sink->context, r->originX + r->x, r->originY + r->y);
}

static void curveTo(Run *r, double x1, double y1, double x2, double y2, double x3, double y3)
{
	beginContour(r);
	r->sink->curveTo(r->sink->context, r->originX + x1, r->originY + y1, r->originX + x2, r->originY + y2,
			 r->originX + x3, r->originY + y3);
	r->x = x3;
	r->y = y3;
}

static void curveBy(Run *r, double dx1, double dy1, double dx2, double dy2, double dx3, double dy3)
{
	double x1 = r->x + dx1, y1 = r->y + dy1, x2 = x1 + dx2, y2 = y1 + dy2;

	curveTo(r, x1, y1, x2, y2, x2 + dx3, y2 + dy3);
}

static void runGlyph(Run *r, unsigned glyph);
static void runCharString(Run *r, const Span *s);

/* seac: the base character at the origin, the accent moved by (adx - asb, ady) from the side bearing */
static void accented(Run *r, double asb, double adx, double ady, int base, int accent)
{
	unsigned baseGlyph = standardGlyph(r->font, base), accentGlyph = standardGlyph(r->font, accent);
	Run part;

	if (r->seacDepth >= SEAC_DEPTH_MAX || baseGlyph == 0 || accentGlyph == 0) {
		r->failed = 1;
		return;
	}
	part = *r;
	part.seacDepth++;
	runGlyph(&part, baseGlyph);
	part = *r;
	part.seacDepth++;
	part.originX = r->originX + r->sideBearing + adx - asb;
	part.originY = r->originY + ady;
	runGlyph(&part, accentGlyph);
	r->failed |= part.failed;
}

static void callOtherSubr(Run *r)
{
	int number, count;

	if (r->sp < 2) {
		r->failed = 1;
		return;
	}
	number = (int)r->stack[--r->sp];
	count = (int)r->stack[--r->sp];
	if (count < 0 || count > r->sp || count > OTHERSUBR_ARGS_MAX) {
		r->failed = 1;
		return;
	}
	r->sp -= count;		/* the arguments: stack[sp] to stack[sp + count - 1], as they were pushed */
	r->resultCount = 0;
	switch (number) {
	case OTHERSUBR_FLEX_BEGIN:
		r->flexing = 1;
		r->flexCount = 0;
		break;
	case OTHERSUBR_FLEX_POINT:
		break;		/* the point was taken by the rmoveto before it */
	case OTHERSUBR_FLEX_END:
		r->flexing = 0;
		if (r->flexCount == FLEX_POINTS) {
			const double *f = r->flex;

			curveTo(r, f[2], f[3], f[4], f[5], f[6], f[7]);
			curveTo(r, f[8], f[9], f[10], f[11], f[12], f[13]);
		}
		/* pop pop setcurrentpoint: the end point, x popped first */
		r->results[0] = r->y;
		r->results[1] = r->x;
		r->resultCount = 2;
		break;
	default:
		/* hint replacement (its argument, a subroutine, given back) and the others: their arguments left
		 * as they are on the PostScript stack, the last popped first */
		memcpy(r->results, r->stack + r->sp, sizeof(double) * (size_t)count);
		r->resultCount = count;
		break;
	}
}

static void runCharString(Run *r, const Span *s)
{
	const unsigned char *p = r->font->private + s->offset, *end = p + s->length;
	double *st = r->stack;

	while (p < end && !r->ended && !r->failed) {
		unsigned v = *p++;

		if (v >= 32) {
			double n;

			if (v <= 246) {
				n = (double)v - 139;
			} else if (v <= 250) {
				if (p >= end)
					break;
				n = (double)((int)(v - 247) * 256 + *p++ + 108);
			} else if (v <= 254) {
				if (p >= end)
					break;
				n = (double)(-(int)(v - 251) * 256 - *p++ - 108);
			} else {
				unsigned long u;

				if (end - p < 4)
					break;
				u = (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
				p += 4;
				n = u >= 0x80000000UL ? (double)u - 4294967296.0 : (double)u;
			}
			if (r->sp >= STACK_MAX) {
				r->failed = 1;
				return;
			}
			st[r->sp++] = n;
			continue;
		}
		switch (v) {
		case 13:	/* hsbw: side bearing, width */
			if (r->sp >= 2) {
				r->sideBearing = st[0];
				r->width = st[1];
				r->x = st[0];
				r->y = 0;
			}
			break;
		case 21:	/* rmoveto */
			if (r->sp >= 2)
				moveBy(r, st[r->sp - 2], st[r->sp - 1]);
			break;
		case 22:	/* hmoveto */
			if (r->sp >= 1)
				moveBy(r, st[r->sp - 1], 0);
			break;
		case 4:		/* vmoveto */
			if (r->sp >= 1)
				moveBy(r, 0, st[r->sp - 1]);
			break;
		case 5:		/* rlineto */
			if (r->sp >= 2)
				lineBy(r, st[0], st[1]);
			break;
		case 6:		/* hlineto */
			if (r->sp >= 1)
				lineBy(r, st[0], 0);
			break;
		case 7:		/* vlineto */
			if (r->sp >= 1)
				lineBy(r, 0, st[0]);
			break;
		case 8:		/* rrcurveto */
			if (r->sp >= 6)
				curveBy(r, st[0], st[1], st[2], st[3], st[4], st[5]);
			break;
		case 30:	/* vhcurveto */
			if (r->sp >= 4)
				curveBy(r, 0, st[0], st[1], st[2], st[3], 0);
			break;
		case 31:	/* hvcurveto */
			if (r->sp >= 4)
				curveBy(r, st[0], 0, st[1], st[2], 0, st[3]);
			break;
		case 9:		/* closepath: the next segment begins a contour */
			r->open = 0;
			break;
		case 10: {	/* callsubr */
			int n;

			if (r->sp < 1 || r->depth >= SUBR_DEPTH_MAX) {
				r->failed = 1;
				return;
			}
			n = (int)st[--r->sp];
			if (n < 0 || (unsigned)n >= r->font->subrCount) {
				r->failed = 1;
				return;
			}
			r->depth++;
			runCharString(r, &r->font->subrs[n]);
			r->depth--;
			continue;	/* the stack holds what the subroutine left */
		}
		case 11:	/* return */
			return;
		case 14:	/* endchar */
			r->ended = 1;
			break;
		case 1:		/* hstem */
		case 3:		/* vstem */
			break;
		case 12: {
			unsigned op;

			if (p >= end) {
				r->failed = 1;
				return;
			}
			op = *p++;
			switch (op) {
			case 6:	/* seac */
				if (r->sp >= 5)
					accented(r, st[0], st[1], st[2], (int)st[3], (int)st[4]);
				r->ended = 1;
				break;
			case 7:	/* sbw: side bearing x, y, width x, y */
				if (r->sp >= 4) {
					r->sideBearing = st[0];
					r->width = st[2];
					r->x = st[0];
					r->y = st[1];
				}
				break;
			case 12:	/* div */
				if (r->sp >= 2 && st[r->sp - 1] != 0) {
					st[r->sp - 2] /= st[r->sp - 1];
					r->sp--;
				}
				continue;
			case 16:	/* callothersubr */
				callOtherSubr(r);
				continue;
			case 17:	/* pop: a result of the OtherSubr */
				if (r->resultCount > 0 && r->sp < STACK_MAX)
					st[r->sp++] = r->results[--r->resultCount];
				continue;
			case 33:	/* setcurrentpoint */
				if (r->sp >= 2) {
					r->x = st[r->sp - 2];
					r->y = st[r->sp - 1];
				}
				break;
			default:	/* dotsection, vstem3, hstem3: hints */
				break;
			}
			break;
		}
		default:
			break;
		}
		r->sp = 0;
	}
}

static void runGlyph(Run *r, unsigned glyph)
{
	r->sp = 0;
	r->resultCount = 0;
	r->x = r->y = 0;
	r->open = 0;
	r->flexing = 0;
	r->depth = 0;
	r->ended = 0;
	runCharString(r, &r->font->glyphs[glyph].charString);
}

int W_Type1Outline(const W_Type1Font *font, unsigned glyph, const W_OutlineSink *sink, double *advance)
{
	Run r;

	*advance = 0;
	if (glyph >= font->glyphCount)
		return 0;
	memset(&r, 0, sizeof(r));
	r.font = font;
	r.sink = sink;
	runGlyph(&r, glyph);
	*advance = r.width;
	return !r.failed;
}
