/*
 * jslexer.c -- the lexical grammar of ECMAScript (ECMA-262, 12)
 *
 * The source as code points: white space and line terminators (12.2,
 * 12.3), comments (12.4; a hashbang at the very start, 12.5; Annex B's
 * <!-- and --> in scripts, B.1.1), identifier names with their escapes
 * (12.7), punctuators (12.8), and the literals (12.9): numbers with their
 * separators, legacy octal and BigInt; strings; templates, cooked and
 * raw; regular expressions, their body and flags (the pattern itself is
 * the RegExp's to read). What the parser decides is left to it: reserved
 * words, the early errors of strict code (the flags say what was there).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "jsP.h"
#include "webbaseP.h"

#include <Sextant/SXUnicode.h>

#include <string.h>

#define END_OF_SOURCE 0xFFFFFFFFu
#define LS 0x2028
#define PS 0x2029
#define ZWNJ 0x200C
#define ZWJ 0x200D
#define ZWNBSP 0xFEFF
#define MAX_CODE_POINT 0x10FFFF

/* ---- the code points ---- */

unsigned W_JSCharFlags(unsigned cp)
{
	int lo = 0, hi = W_JSCharRangeCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (cp < W_JSCharRanges[mid].lo)
			hi = mid - 1;
		else if (cp > W_JSCharRanges[mid].hi)
			lo = mid + 1;
		else
			return W_JSCharRanges[mid].flags;
	}
	return 0;
}

static int isLineTerminator(unsigned c)
{
	return c == '\n' || c == '\r' || c == LS || c == PS;
}

/* WhiteSpace (12.2): TAB, VT, FF, ZWNBSP and the space separators */
static int isWhiteSpace(unsigned c)
{
	if (c < 0x80)
		return c == '\t' || c == 0x0B || c == 0x0C || c == ' ';
	return c == ZWNBSP || (c != END_OF_SOURCE && (W_JSCharFlags(c) & W_JS_SPACE));
}

static int isDecimalDigit(unsigned c)
{
	return c >= '0' && c <= '9';
}

static int isHexDigit(unsigned c)
{
	return isDecimalDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int hexValue(unsigned c)
{
	return isDecimalDigit(c) ? (int)c - '0' : c >= 'a' ? (int)c - 'a' + 10 : (int)c - 'A' + 10;
}

/* IdentifierStartChar and IdentifierPartChar, without the escapes (12.7) */
static int isIdentifierStart(unsigned c)
{
	if (c < 0x80)
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '$' || c == '_';
	return c != END_OF_SOURCE && (W_JSCharFlags(c) & W_JS_ID_START);
}

static int isIdentifierPart(unsigned c)
{
	if (c < 0x80)
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '$' || c == '_';
	return c == ZWNJ || c == ZWJ || (c != END_OF_SOURCE && (W_JSCharFlags(c) & W_JS_ID_CONTINUE));
}

/* ---- buffers ---- */

static void unitsAdd(W_JSUnits *u, unsigned unit)
{
	if (u->length == u->capacity) {
		u->capacity = u->capacity ? u->capacity * 2 : 64;
		u->units = SX_Realloc(u->units, u->capacity * sizeof(uint16_t));
	}
	u->units[u->length++] = (uint16_t)unit;
}

/* a code point as UTF-16: a surrogate pair past the BMP */
static void unitsAddCodePoint(W_JSUnits *u, unsigned cp)
{
	if (cp >= 0x10000) {
		cp -= 0x10000;
		unitsAdd(u, 0xD800 + (cp >> 10));
		unitsAdd(u, 0xDC00 + (cp & 0x3FF));
	} else {
		unitsAdd(u, cp);
	}
}

static void charsAdd(W_JSChars *c, char byte)
{
	if (c->length + 1 >= c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : 64;
		c->text = SX_Realloc(c->text, c->capacity);
	}
	c->text[c->length++] = byte;
	c->text[c->length] = 0;
}

static void charsAddCodePoint(W_JSChars *c, unsigned cp)
{
	char bytes[SX_UTF8_MAX];
	int n = SXUtf8Encode(cp, bytes);

	for (int i = 0; i < n; i++)
		charsAdd(c, bytes[i]);
}

static void charsClear(W_JSChars *c)
{
	c->length = 0;
	if (c->text)
		c->text[0] = 0;
}

/* ---- reading the source ---- */

static unsigned codePointAt(const W_JSLexer *l, size_t pos, int *bytes)
{
	unsigned cp;

	if (pos >= l->length) {
		*bytes = 0;
		return END_OF_SOURCE;
	}
	if ((unsigned char)l->source[pos] < 0x80) {
		*bytes = 1;
		return (unsigned char)l->source[pos];
	}
	*bytes = SXUtf8Decode(l->source + pos, l->length - pos, &cp);
	return cp;
}

static unsigned peek(const W_JSLexer *l)
{
	int n;

	return codePointAt(l, l->pos, &n);
}

/* the code point after the next one */
static unsigned peekNext(const W_JSLexer *l)
{
	int n;

	codePointAt(l, l->pos, &n);
	return n ? codePointAt(l, l->pos + (size_t)n, &n) : END_OF_SOURCE;
}

static unsigned advance(W_JSLexer *l)
{
	int n;
	unsigned c = codePointAt(l, l->pos, &n);

	if (n == 0)
		return END_OF_SOURCE;
	l->pos += (size_t)n;
	/* a CR LF is one line terminator: the line counted at the LF */
	if (c == '\n' || c == LS || c == PS || (c == '\r' && peek(l) != '\n')) {
		l->line++;
		l->column = 1;
	} else {
		l->column++;
	}
	return c;
}

static int startsWith(const W_JSLexer *l, const char *text)
{
	size_t n = strlen(text);

	return l->pos + n <= l->length && memcmp(l->source + l->pos, text, n) == 0;
}

/* ---- the token ---- */

static const W_JSToken *fail(W_JSLexer *l, const char *message)
{
	l->token.type = W_JSTokenError;
	l->token.message = message;
	l->token.end = l->pos;
	return &l->token;
}

static const W_JSToken *finish(W_JSLexer *l, W_JSTokenType type)
{
	l->token.type = type;
	l->token.end = l->pos;
	l->sawNewline = 0;
	return &l->token;
}

/* to the end of the line, not past its terminator */
static void skipLine(W_JSLexer *l)
{
	while (peek(l) != END_OF_SOURCE && !isLineTerminator(peek(l)))
		advance(l);
}

/* white space, line terminators and comments before a token; NULL, or the error of a comment never closed */
static const char *skipTrivia(W_JSLexer *l)
{
	/* a hashbang comment: only where the source begins (12.5) */
	if (l->pos == 0 && startsWith(l, "#!"))
		skipLine(l);
	for (;;) {
		unsigned c = peek(l);

		if (isLineTerminator(c)) {
			advance(l);
			l->sawNewline = 1;
		} else if (isWhiteSpace(c)) {
			advance(l);
		} else if (startsWith(l, "//")) {
			skipLine(l);
		} else if (startsWith(l, "/*")) {
			advance(l);
			advance(l);
			for (;;) {
				if (peek(l) == END_OF_SOURCE)
					return "a comment is not closed";
				if (startsWith(l, "*/")) {
					advance(l);
					advance(l);
					break;
				}
				/* a comment with a line terminator in it is one for ASI (12.4) */
				if (isLineTerminator(advance(l)))
					l->sawNewline = 1;
			}
		} else if (!l->module && startsWith(l, "<!--")) {
			/* B.1.1: SingleLineHTMLOpenComment */
			skipLine(l);
		} else if (!l->module && l->sawNewline && startsWith(l, "-->")) {
			/* B.1.1: an HTMLCloseComment after a line terminator */
			skipLine(l);
		} else {
			return NULL;
		}
	}
}

/*
 * After "\u": the code point of a UnicodeEscapeSequence (12.9.4), four
 * hex digits (a surrogate too) or {CodePoint}; -1 when it is not one,
 * what was read of it consumed
 */
static long readUnicodeEscape(W_JSLexer *l)
{
	long value = 0;

	if (peek(l) == '{') {
		int digits = 0;

		advance(l);
		while (isHexDigit(peek(l))) {
			value = value * 16 + hexValue(advance(l));
			digits++;
			if (value > MAX_CODE_POINT)
				return -1;
		}
		if (digits == 0 || peek(l) != '}')
			return -1;
		advance(l);
		return value;
	}
	for (int i = 0; i < 4; i++) {
		if (!isHexDigit(peek(l)))
			return -1;
		value = value * 16 + hexValue(advance(l));
	}
	return value;
}

/* ---- identifiers (12.7) ---- */

static const W_JSToken *readIdentifier(W_JSLexer *l, W_JSTokenType type)
{
	int first = 1;

	charsClear(&l->nameChars);
	for (;;) {
		unsigned c = peek(l);

		if (c == '\\') {
			long escaped;

			advance(l);
			if (peek(l) != 'u')
				return fail(l, "an escape in an identifier is not \\u");
			advance(l);
			escaped = readUnicodeEscape(l);
			if (escaped < 0)
				return fail(l, "an invalid \\u escape");
			if (first ? !isIdentifierStart((unsigned)escaped) : !isIdentifierPart((unsigned)escaped))
				return fail(l, "an escape that is no identifier character");
			l->token.flags |= W_JS_ESCAPED;
			charsAddCodePoint(&l->nameChars, (unsigned)escaped);
		} else if (first ? isIdentifierStart(c) : isIdentifierPart(c)) {
			if (c < 0x80) {
				/* ASCII: one byte, on the same line */
				charsAdd(&l->nameChars, (char)c);
				l->pos++;
				l->column++;
			} else {
				charsAddCodePoint(&l->nameChars, advance(l));
			}
		} else {
			break;
		}
		first = 0;
	}
	if (first)
		return fail(l, "a # without a name");
	l->token.name = l->nameChars.text;
	return finish(l, type);
}

/* ---- numbers (12.9.3) ---- */

/*
 * Digits of a radix into the number's text: NumericLiteralSeparator
 * between two of them only (with separators); how many were read, -1
 * when a separator is out of place
 */
static int readDigits(W_JSLexer *l, int radix, int separators)
{
	int count = 0;

	for (;;) {
		unsigned c = peek(l);

		if (c == '_' && separators) {
			unsigned after = peekNext(l);

			if (count == 0 || !(radix == 16 ? isHexDigit(after) : after >= '0' && after < (unsigned)'0' + (radix < 10 ? radix : 10)))
				return -1;
			advance(l);
			continue;
		}
		if (radix == 16 ? !isHexDigit(c) : !(c >= '0' && c < (unsigned)'0' + radix))
			break;
		charsAdd(&l->numberChars, (char)advance(l));
		count++;
	}
	return count;
}

static const W_JSToken *readNumber(W_JSLexer *l)
{
	unsigned c = peek(l), next = peekNext(l);
	int bigint = 0, integer = 1;

	charsClear(&l->numberChars);
	if (c == '0' && (next == 'x' || next == 'X' || next == 'o' || next == 'O' || next == 'b' || next == 'B')) {
		/* NonDecimalIntegerLiteral */
		int radix = next == 'x' || next == 'X' ? 16 : next == 'o' || next == 'O' ? 8 : 2;
		int n;

		advance(l);
		advance(l);
		n = readDigits(l, radix, 1);
		if (n < 0)
			return fail(l, "a numeric separator out of place");
		if (n == 0)
			return fail(l, "a number with no digits after its prefix");
		if (peek(l) == 'n') {
			advance(l);
			bigint = 1;
		}
		l->token.radix = radix;
		l->token.number = W_JSRadixToDouble(l->numberChars.text, l->numberChars.length, radix);
	} else if (c == '0' && isDecimalDigit(next)) {
		/* LegacyOctalIntegerLiteral, or NonOctalDecimalIntegerLiteral and what may follow it (B.1, 12.9.3) */
		int octal = 1;

		while (isDecimalDigit(peek(l))) {
			if (peek(l) >= '8')
				octal = 0;
			charsAdd(&l->numberChars, (char)advance(l));
		}
		l->token.flags |= W_JS_LEGACY_OCTAL;
		l->token.radix = 10;
		if (octal) {
			l->token.number = W_JSRadixToDouble(l->numberChars.text, l->numberChars.length, 8);
		} else {
			if (peek(l) == '.') {
				charsAdd(&l->numberChars, (char)advance(l));
				if (readDigits(l, 10, 1) < 0)
					return fail(l, "a numeric separator out of place");
			}
			if (peek(l) == 'e' || peek(l) == 'E')
				goto exponent;
			l->token.number = W_JSDecimalToDouble(l->numberChars.text, l->numberChars.length);
		}
	} else {
		/* DecimalLiteral, DecimalBigIntegerLiteral */
		int n = 0;

		if (c != '.') {
			/* a lone 0 takes no separator after it */
			n = c == '0' ? (charsAdd(&l->numberChars, (char)advance(l)), 1) : readDigits(l, 10, 1);
			if (n < 0 || (c == '0' && peek(l) == '_'))
				return fail(l, "a numeric separator out of place");
		}
		if (peek(l) == '.') {
			integer = 0;
			charsAdd(&l->numberChars, (char)advance(l));
			if (peek(l) == '_')
				return fail(l, "a numeric separator out of place");
			n = readDigits(l, 10, 1);
			if (n < 0)
				return fail(l, "a numeric separator out of place");
		}
		if (peek(l) == 'e' || peek(l) == 'E') {
exponent:
			integer = 0;
			charsAdd(&l->numberChars, 'e');
			advance(l);
			if (peek(l) == '+' || peek(l) == '-')
				charsAdd(&l->numberChars, (char)advance(l));
			if (peek(l) == '_')
				return fail(l, "a numeric separator out of place");
			n = readDigits(l, 10, 1);
			if (n < 0)
				return fail(l, "a numeric separator out of place");
			if (n == 0)
				return fail(l, "an exponent with no digits");
		}
		if (peek(l) == 'n') {
			if (!integer || (l->token.flags & W_JS_LEGACY_OCTAL))
				return fail(l, "a BigInt that is not an integer");
			advance(l);
			bigint = 1;
		}
		l->token.radix = 10;
		l->token.number = W_JSDecimalToDouble(l->numberChars.text, l->numberChars.length);
	}
	/* "The SourceCharacter immediately following a NumericLiteral must not be an IdentifierStart or DecimalDigit" */
	c = peek(l);
	if (isIdentifierStart(c) || isDecimalDigit(c) || c == '\\')
		return fail(l, "an identifier or digit right after a number");
	if (bigint) {
		l->token.digits = l->numberChars.text;
		return finish(l, W_JSTokenBigInt);
	}
	return finish(l, W_JSTokenNumber);
}

/* ---- strings (12.9.4) and templates (12.9.6) ---- */

/*
 * After a "\": the escape into the value. In a template (template set)
 * the escapes that have no value (legacy octal, \8, a broken \x or \u)
 * make the cooked value undefined; in a string a broken \x or \u is an
 * error, the legacy ones are flagged. 0 when the source ends.
 */
static int readEscape(W_JSLexer *l, W_JSUnits *value, int template, const char **error)
{
	unsigned c = peek(l);

	*error = NULL;
	if (c == END_OF_SOURCE)
		return 0;
	if (isLineTerminator(c)) {
		/* LineContinuation: nothing */
		advance(l);
		if (c == '\r' && peek(l) == '\n')
			advance(l);
		return 1;
	}
	advance(l);
	switch (c) {
	case 'b': unitsAdd(value, 0x08); return 1;
	case 'f': unitsAdd(value, 0x0C); return 1;
	case 'n': unitsAdd(value, 0x0A); return 1;
	case 'r': unitsAdd(value, 0x0D); return 1;
	case 't': unitsAdd(value, 0x09); return 1;
	case 'v': unitsAdd(value, 0x0B); return 1;
	case 'x':
		if (!isHexDigit(peek(l))) {
			*error = "an \\x escape without two hex digits";
			return 1;
		}
		{
			int high = hexValue(advance(l));

			if (!isHexDigit(peek(l))) {
				*error = "an \\x escape without two hex digits";
				return 1;
			}
			unitsAdd(value, (unsigned)(high * 16 + hexValue(advance(l))));
		}
		return 1;
	case 'u': {
		long cp = readUnicodeEscape(l);

		if (cp < 0)
			*error = "an invalid \\u escape";
		else if (cp >= 0x10000)
			unitsAddCodePoint(value, (unsigned)cp);
		else
			unitsAdd(value, (unsigned)cp);	/* a lone surrogate as it is */
		return 1;
	}
	default:
		break;
	}
	if (c == '0' && !isDecimalDigit(peek(l))) {
		unitsAdd(value, 0);
		return 1;
	}
	if (c >= '0' && c <= '7') {
		/* LegacyOctalEscapeSequence (B.1.2): up to \377 */
		unsigned v = c - '0';

		if (template) {
			*error = "a legacy octal escape in a template";
			return 1;
		}
		if (peek(l) >= '0' && peek(l) <= '7') {
			v = v * 8 + (advance(l) - '0');
			if (c <= '3' && peek(l) >= '0' && peek(l) <= '7')
				v = v * 8 + (advance(l) - '0');
		}
		l->token.flags |= W_JS_LEGACY_OCTAL;
		unitsAdd(value, v);
		return 1;
	}
	if (c == '8' || c == '9') {
		/* NonOctalDecimalEscapeSequence */
		if (template) {
			*error = "a \\8 or \\9 in a template";
			return 1;
		}
		l->token.flags |= W_JS_NON_OCTAL_ESCAPE;
		unitsAdd(value, c);
		return 1;
	}
	/* a NonEscapeCharacter: itself */
	unitsAddCodePoint(value, c);
	return 1;
}

static const W_JSToken *readString(W_JSLexer *l)
{
	unsigned quote = advance(l);

	l->token.text.length = 0;
	for (;;) {
		unsigned c = peek(l);

		if (c == END_OF_SOURCE)
			return fail(l, "a string is not closed");
		if (c == quote) {
			advance(l);
			return finish(l, W_JSTokenString);
		}
		/* LS and PS may be in a string; LF and CR may not (12.9.4) */
		if (c == '\n' || c == '\r')
			return fail(l, "a line ends in a string");
		advance(l);
		if (c == '\\') {
			const char *error;

			l->token.flags |= W_JS_ESCAPED;
			if (!readEscape(l, &l->token.text, 0, &error))
				return fail(l, "a string is not closed");
			if (error)
				return fail(l, error);
		} else {
			unitsAddCodePoint(&l->token.text, c);
		}
	}
}

/* after the ` or the } that ends a substitution: the characters up to the next ` or ${ */
static const W_JSToken *readTemplate(W_JSLexer *l, int head)
{
	l->token.text.length = 0;
	l->token.raw.length = 0;
	for (;;) {
		unsigned c = peek(l);

		if (c == END_OF_SOURCE)
			return fail(l, "a template is not closed");
		if (c == '`') {
			advance(l);
			l->token.part = head ? W_JSTemplateWhole : W_JSTemplateTail;
			return finish(l, W_JSTokenTemplate);
		}
		if (c == '$' && peekNext(l) == '{') {
			advance(l);
			advance(l);
			l->token.part = head ? W_JSTemplateHead : W_JSTemplateMiddle;
			return finish(l, W_JSTokenTemplate);
		}
		advance(l);
		if (c == '\\') {
			size_t from = l->pos;
			const char *error;

			unitsAdd(&l->token.raw, '\\');
			if (!readEscape(l, &l->token.text, 1, &error))
				return fail(l, "a template is not closed");
			if (error)
				l->token.flags |= W_JS_COOKED_INVALID;
			/* the raw value: what the escape was in the source, its CR and CR LF as LF (12.9.6.1, TRV) */
			for (size_t p = from; p < l->pos;) {
				int n;
				unsigned r = codePointAt(l, p, &n);

				p += (size_t)n;
				if (r == '\r') {
					if (p < l->pos && l->source[p] == '\n')
						p++;
					r = '\n';
				}
				unitsAddCodePoint(&l->token.raw, r);
			}
		} else if (c == '\r') {
			/* CR and CR LF are LF in both values (12.9.6.1) */
			if (peek(l) == '\n')
				advance(l);
			unitsAdd(&l->token.text, '\n');
			unitsAdd(&l->token.raw, '\n');
		} else {
			unitsAddCodePoint(&l->token.text, c);
			unitsAddCodePoint(&l->token.raw, c);
		}
	}
}

/* ---- regular expressions (12.9.5) ---- */

static const W_JSToken *readRegExp(W_JSLexer *l)
{
	int inClass = 0;
	const char *known = "dgimsuvy";

	advance(l);
	l->token.pattern.length = 0;
	if (peek(l) == '*')
		return fail(l, "a regular expression begins with *");
	for (;;) {
		unsigned c = peek(l);

		if (c == END_OF_SOURCE || isLineTerminator(c))
			return fail(l, "a regular expression is not closed");
		advance(l);
		if (c == '/' && !inClass)
			break;
		unitsAddCodePoint(&l->token.pattern, c);
		if (c == '\\') {
			c = peek(l);
			if (c == END_OF_SOURCE || isLineTerminator(c))
				return fail(l, "a regular expression is not closed");
			unitsAddCodePoint(&l->token.pattern, advance(l));
		} else if (c == '[') {
			inClass = 1;
		} else if (c == ']') {
			inClass = 0;
		}
	}
	/* the flags: IdentifierPartChars, no escapes, each of the known ones once, u and v not both (22.2.3.1) */
	charsClear(&l->flagChars);
	for (;;) {
		unsigned c = peek(l);

		if (c == '\\')
			return fail(l, "an escape in the flags of a regular expression");
		if (!isIdentifierPart(c))
			break;
		advance(l);
		if (c >= 0x80 || strchr(known, (int)c) == NULL || (l->flagChars.text && strchr(l->flagChars.text, (int)c)))
			return fail(l, "an invalid flag of a regular expression");
		charsAdd(&l->flagChars, (char)c);
	}
	if (l->flagChars.text && strchr(l->flagChars.text, 'u') && strchr(l->flagChars.text, 'v'))
		return fail(l, "the flags u and v together");
	l->token.regexpFlags = l->flagChars.text ? l->flagChars.text : "";
	return finish(l, W_JSTokenRegExp);
}

/* ---- punctuators (12.8) ---- */

static const char *const punctuatorTexts[W_JSPunctCount] = {
	"", "{", "}", "(", ")", "[", "]", ".", "...", ";", ",", "<", ">", "<=", ">=", "==", "!=", "===", "!==",
	"+", "-", "*", "%", "**", "++", "--", "<<", ">>", ">>>", "&", "|", "^", "!", "~", "&&", "||", "??", "?",
	"?.", ":", "=", "+=", "-=", "*=", "%=", "**=", "<<=", ">>=", ">>>=", "&=", "|=", "^=", "&&=", "||=",
	"?\?=", "=>", "/", "/="
};

const char *W_JSPunctuatorText(W_JSPunctuator punctuator)
{
	return punctuator > W_JSPunctNone && punctuator < W_JSPunctCount ? punctuatorTexts[punctuator] : "";
}

/* the longest punctuator at the position ("/" and "/=" too: the goal has been seen to) */
static const W_JSToken *readPunctuator(W_JSLexer *l)
{
	W_JSPunctuator best = W_JSPunctNone;
	size_t bestLength = 0;

	char first = l->source[l->pos];

	for (int p = W_JSPunctNone + 1; p < W_JSPunctCount; p++) {
		const char *text = punctuatorTexts[p];
		size_t n;

		/* only those that begin with its character are compared */
		if (text[0] != first)
			continue;
		n = strlen(text);
		if (n > bestLength && startsWith(l, text))
			best = (W_JSPunctuator)p, bestLength = n;
	}
	/* ?. is not one before a digit: a ? b ?.5 : c (12.8, OptionalChainingPunctuator) */
	if (best == W_JSPunctQuestionDot && l->pos + 2 < l->length && isDecimalDigit((unsigned char)l->source[l->pos + 2]))
		best = W_JSPunctQuestion, bestLength = 1;
	if (best == W_JSPunctNone)
		return fail(l, "a character that begins no token");
	for (size_t i = 0; i < bestLength; i++)
		advance(l);
	l->token.punctuator = best;
	return finish(l, W_JSTokenPunctuator);
}

/* ---- the lexer ---- */

void W_JSInitLexer(W_JSLexer *lexer, const char *source, size_t length, int module)
{
	memset(lexer, 0, sizeof(*lexer));
	lexer->source = source;
	lexer->length = length;
	lexer->line = lexer->column = 1;
	lexer->module = module;
}

void W_JSFreeLexer(W_JSLexer *lexer)
{
	SX_Free(lexer->token.text.units);
	SX_Free(lexer->token.raw.units);
	SX_Free(lexer->token.pattern.units);
	SX_Free(lexer->nameChars.text);
	SX_Free(lexer->numberChars.text);
	SX_Free(lexer->flagChars.text);
	memset(lexer, 0, sizeof(*lexer));
}

void W_JSRewind(W_JSLexer *lexer, const W_JSToken *token)
{
	lexer->pos = token->start;
	lexer->line = token->line;
	lexer->column = token->column;
	lexer->sawNewline = token->newlineBefore;
}

const W_JSToken *W_JSNextToken(W_JSLexer *l, W_JSGoal goal)
{
	W_JSToken *t = &l->token;
	const char *error;
	unsigned c;

	/* the buffers kept, the rest cleared */
	t->flags = 0;
	t->punctuator = W_JSPunctNone;
	t->number = 0;
	t->name = NULL;
	t->digits = NULL;
	t->regexpFlags = NULL;
	t->message = NULL;
	t->radix = 0;
	t->text.length = t->raw.length = t->pattern.length = 0;
	if (goal == W_JSGoalTemplateTail) {
		t->start = l->pos;
		t->line = l->line;
		t->column = l->column;
		t->newlineBefore = 0;
		if (peek(l) != '}')
			return fail(l, "a substitution of a template is not closed");
		advance(l);
		return readTemplate(l, 0);
	}
	error = skipTrivia(l);
	t->start = l->pos;
	t->line = l->line;
	t->column = l->column;
	t->newlineBefore = l->sawNewline;
	if (error)
		return fail(l, error);
	c = peek(l);
	if (c == END_OF_SOURCE)
		return finish(l, W_JSTokenEnd);
	if (isIdentifierStart(c) || c == '\\')
		return readIdentifier(l, W_JSTokenIdentifier);
	if (c == '#') {
		advance(l);
		return readIdentifier(l, W_JSTokenPrivateName);
	}
	if (isDecimalDigit(c) || (c == '.' && isDecimalDigit(peekNext(l))))
		return readNumber(l);
	if (c == '"' || c == '\'')
		return readString(l);
	if (c == '`') {
		advance(l);
		return readTemplate(l, 1);
	}
	if (c == '/' && goal == W_JSGoalRegExp)
		return readRegExp(l);
	return readPunctuator(l);
}
