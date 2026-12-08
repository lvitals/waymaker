/*
 * htmltokenizer.c -- the HTML tokenizer of the HTML Living Standard (13.2.5)
 *
 * Every state of the standard, by its name and in its order, each step
 * written as the standard writes it: what the current input character
 * does in that state, which parse error it is, what is emitted. The
 * input is the text decoded already, preprocessed (13.2.3.5: CR LF and
 * lone CR become LF) into code points; the controls and noncharacters in
 * it are parse errors the first time they are read.
 *
 * Characters are given to the sink in runs (what lies between two other
 * tokens); the other tokens as they are emitted. A named character
 * reference is the longest name of the table (htmlentities.c) the input
 * begins with, as the standard's "maximum number of characters" asks.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "htmlP.h"

#include <stdlib.h>
#include <string.h>

#define END_OF_FILE 0xFFFFFFFFu
#define REPLACEMENT_CHARACTER 0xFFFD
#define CODE_POINT_LIMIT 0x10FFFF
#define BUFFER_FIRST_CAPACITY 32
#define ATTRIBUTES_FIRST_CAPACITY 8

/* the windows-1252 code points numeric references to 0x80-0x9F mean (13.2.5.80); 0: none */
static const unsigned c1Replacements[32] = {
	0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
	0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178
};
#define C1_FIRST 0x80
#define C1_LAST 0x9F

typedef enum {
	Data, RCDATA, RAWTEXT, ScriptData, PLAINTEXT, TagOpen, EndTagOpen, TagName,
	RCDATALessThanSign, RCDATAEndTagOpen, RCDATAEndTagName,
	RAWTEXTLessThanSign, RAWTEXTEndTagOpen, RAWTEXTEndTagName,
	ScriptDataLessThanSign, ScriptDataEndTagOpen, ScriptDataEndTagName,
	ScriptDataEscapeStart, ScriptDataEscapeStartDash, ScriptDataEscaped, ScriptDataEscapedDash,
	ScriptDataEscapedDashDash, ScriptDataEscapedLessThanSign, ScriptDataEscapedEndTagOpen,
	ScriptDataEscapedEndTagName, ScriptDataDoubleEscapeStart, ScriptDataDoubleEscaped,
	ScriptDataDoubleEscapedDash, ScriptDataDoubleEscapedDashDash, ScriptDataDoubleEscapedLessThanSign,
	ScriptDataDoubleEscapeEnd,
	BeforeAttributeName, AttributeName, AfterAttributeName, BeforeAttributeValue,
	AttributeValueDoubleQuoted, AttributeValueSingleQuoted, AttributeValueUnquoted, AfterAttributeValueQuoted,
	SelfClosingStartTag, BogusComment, MarkupDeclarationOpen,
	CommentStart, CommentStartDash, Comment, CommentLessThanSign, CommentLessThanSignBang,
	CommentLessThanSignBangDash, CommentLessThanSignBangDashDash, CommentEndDash, CommentEnd, CommentEndBang,
	DOCTYPE, BeforeDOCTYPEName, DOCTYPEName, AfterDOCTYPEName, AfterDOCTYPEPublicKeyword,
	BeforeDOCTYPEPublicIdentifier, DOCTYPEPublicIdentifierDoubleQuoted, DOCTYPEPublicIdentifierSingleQuoted,
	AfterDOCTYPEPublicIdentifier, BetweenDOCTYPEPublicAndSystemIdentifiers, AfterDOCTYPESystemKeyword,
	BeforeDOCTYPESystemIdentifier, DOCTYPESystemIdentifierDoubleQuoted, DOCTYPESystemIdentifierSingleQuoted,
	AfterDOCTYPESystemIdentifier, BogusDOCTYPE,
	CDATASection, CDATASectionBracket, CDATASectionEnd,
	ProcessingInstructionOpen, ProcessingInstructionTarget, AfterProcessingInstructionTarget,
	ProcessingInstructionData, ProcessingInstructionQuestionable,
	CharacterReference, NamedCharacterReference, AmbiguousAmpersand, NumericCharacterReference,
	HexadecimalCharacterReferenceStart, DecimalCharacterReferenceStart, HexadecimalCharacterReference,
	DecimalCharacterReference, NumericCharacterReferenceEnd
} State;

typedef struct {
	char *s;
	size_t n, capacity;
} Buffer;

typedef struct {
	Buffer name, value;
	int duplicate;		/* a name the tag has already: dropped */
} Attribute;

struct W_HTMLTokenizer {
	W_HTMLTokenSink sink;
	unsigned *input;
	size_t length, pos, checkedUpTo;
	State state, returnState;
	int done, failed, foreign;

	/* the token being made */
	W_HTMLTokenType type;
	Buffer tagName;
	int selfClosing;
	Attribute *attributes;
	int attributeCount, attributeCapacity;
	Buffer comment;		/* a comment's data, a processing instruction's */
	Buffer doctypeName, publicId, systemId;
	int hasDoctypeName, hasPublicId, hasSystemId, forceQuirks;

	Buffer characters;	/* the run of characters not given yet */
	Buffer temporary;	/* the temporary buffer, UTF-8 */
	unsigned temporaryCode[W_HTML_ENTITY_NAME_MAX + 2];	/* and as code points (character references) */
	int temporaryCount;
	unsigned long characterReferenceCode;
	char *lastStartTag;

	/* where an error is: the line and column of a position, kept to count on from */
	size_t countedPos;
	int countedLine, countedColumn;
};

/* ------------------------------------------------------------------ */
/* Buffers                                                            */
/* ------------------------------------------------------------------ */

static void put(W_HTMLTokenizer *t, Buffer *b, const char *bytes, size_t n)
{
	if (t->failed)
		return;
	if (b->n + n + 1 > b->capacity) {
		size_t capacity = b->capacity ? b->capacity : BUFFER_FIRST_CAPACITY;
		char *grown;

		while (b->n + n + 1 > capacity)
			capacity *= 2;
		if ((grown = realloc(b->s, capacity)) == NULL) {
			t->failed = 1;
			return;
		}
		b->s = grown;
		b->capacity = capacity;
	}
	memcpy(b->s + b->n, bytes, n);
	b->n += n;
	b->s[b->n] = 0;
}

static void putCodePoint(W_HTMLTokenizer *t, Buffer *b, unsigned c)
{
	unsigned char u[4];
	size_t n;

	if (c < 0x80) {
		u[0] = (unsigned char)c;
		n = 1;
	} else if (c < 0x800) {
		u[0] = (unsigned char)(0xC0 | c >> 6);
		u[1] = (unsigned char)(0x80 | (c & 0x3F));
		n = 2;
	} else if (c < 0x10000) {
		u[0] = (unsigned char)(0xE0 | c >> 12);
		u[1] = (unsigned char)(0x80 | (c >> 6 & 0x3F));
		u[2] = (unsigned char)(0x80 | (c & 0x3F));
		n = 3;
	} else {
		u[0] = (unsigned char)(0xF0 | c >> 18);
		u[1] = (unsigned char)(0x80 | (c >> 12 & 0x3F));
		u[2] = (unsigned char)(0x80 | (c >> 6 & 0x3F));
		u[3] = (unsigned char)(0x80 | (c & 0x3F));
		n = 4;
	}
	put(t, b, (const char *)u, n);
}

static void clear(Buffer *b)
{
	b->n = 0;
	if (b->s)
		b->s[0] = 0;
}

static void freeBuffer(Buffer *b)
{
	free(b->s);
	memset(b, 0, sizeof(*b));
}

/* the buffer's text, "" when it has none */
static const char *text(const Buffer *b)
{
	return b->s ? b->s : "";
}

/* ------------------------------------------------------------------ */
/* Input                                                              */
/* ------------------------------------------------------------------ */

static int isASCIIWhitespace(unsigned c)
{
	return c == '\t' || c == '\n' || c == '\f' || c == ' ';
}

static int isASCIIUpper(unsigned c)
{
	return c >= 'A' && c <= 'Z';
}

static int isASCIILower(unsigned c)
{
	return c >= 'a' && c <= 'z';
}

static int isASCIIAlpha(unsigned c)
{
	return isASCIIUpper(c) || isASCIILower(c);
}

static int isASCIIDigit(unsigned c)
{
	return c >= '0' && c <= '9';
}

static int isASCIIAlphanumeric(unsigned c)
{
	return isASCIIAlpha(c) || isASCIIDigit(c);
}

static int isASCIIHexDigit(unsigned c)
{
	return isASCIIDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static unsigned lower(unsigned c)
{
	return isASCIIUpper(c) ? c + ('a' - 'A') : c;
}

static int isSurrogate(unsigned long c)
{
	return c >= 0xD800 && c <= 0xDFFF;
}

static int isNoncharacter(unsigned long c)
{
	return (c >= 0xFDD0 && c <= 0xFDEF) || (c & 0xFFFE) == 0xFFFE;
}

static int isControl(unsigned long c)
{
	return c <= 0x1F || (c >= 0x7F && c <= 0x9F);
}

/* the text as code points, preprocessed: CR LF and CR become LF; malformed UTF-8 is U+FFFD */
static int decodeInput(W_HTMLTokenizer *t, const char *text, size_t length)
{
	const unsigned char *s = (const unsigned char *)text;
	size_t i = 0;

	t->input = malloc(sizeof(unsigned) * (length ? length : 1));
	if (t->input == NULL)
		return 0;
	while (i < length) {
		unsigned c = s[i], need = 0, cp;

		if (c < 0x80)
			cp = c, need = 0;
		else if (c >= 0xC2 && c <= 0xDF)
			cp = c & 0x1F, need = 1;
		else if (c >= 0xE0 && c <= 0xEF)
			cp = c & 0x0F, need = 2;
		else if (c >= 0xF0 && c <= 0xF4)
			cp = c & 0x07, need = 3;
		else
			cp = REPLACEMENT_CHARACTER, need = 0;
		i++;
		for (unsigned k = 0; k < need; k++, i++) {
			if (i >= length || (s[i] & 0xC0) != 0x80) {
				cp = REPLACEMENT_CHARACTER;
				break;
			}
			cp = cp << 6 | (s[i] & 0x3F);
		}
		if (cp == '\r') {
			if (i < length && s[i] == '\n')
				i++;
			cp = '\n';
		}
		t->input[t->length++] = cp;
	}
	return 1;
}

/* a parse error at the character at, in the input */
static void errorAt(W_HTMLTokenizer *t, size_t at, const char *code)
{
	if (t->sink.error == NULL)
		return;
	if (at < t->countedPos) {
		t->countedPos = 0;
		t->countedLine = 1;
		t->countedColumn = 0;
	}
	/* counted on from the last error: errors come in order of the input but for the few read back */
	for (; t->countedPos <= at && t->countedPos < t->length; t->countedPos++) {
		if (t->input[t->countedPos] == '\n') {
			t->countedLine++;
			t->countedColumn = 0;
		} else {
			t->countedColumn++;
		}
	}
	t->sink.error(t->sink.context, code, t->countedLine, t->countedColumn);
}

/* a parse error at the current input character */
static void error(W_HTMLTokenizer *t, const char *code)
{
	errorAt(t, t->pos ? t->pos - 1 : 0, code);
}

/* the input character at reached the first time, by reading or looking ahead: a control or a noncharacter is an
 * error then (13.2.3.5) */
static void checkInput(W_HTMLTokenizer *t, size_t at)
{
	unsigned c;

	if (at >= t->length || at < t->checkedUpTo)
		return;
	t->checkedUpTo = at + 1;
	c = t->input[at];
	if (isSurrogate(c))
		errorAt(t, at, "surrogate-in-input-stream");
	else if (isNoncharacter(c))
		errorAt(t, at, "noncharacter-in-input-stream");
	else if (isControl(c) && !isASCIIWhitespace(c) && c != 0)
		errorAt(t, at, "control-character-in-input-stream");
}

/* the next input character; END_OF_FILE past the end. Controls and noncharacters are errors when first read. */
static unsigned consume(W_HTMLTokenizer *t)
{
	unsigned c;

	if (t->pos >= t->length) {
		t->pos++;
		return END_OF_FILE;
	}
	checkInput(t, t->pos);
	c = t->input[t->pos++];
	return c;
}

/* the current input character read again by the next state */
static void reconsume(W_HTMLTokenizer *t)
{
	t->pos--;
}

/* the next characters are these, from the position (ASCII case ignored when asked); consumed when they are */
static int nextAre(W_HTMLTokenizer *t, const char *s, int ignoreCase)
{
	size_t n = strlen(s);

	for (size_t i = 0; i < n; i++) {
		unsigned c;

		if (t->pos + i >= t->length)
			return 0;
		/* the next input character, looked at, is read: its errors come now; the ones after it, further
		 * ahead, when they are consumed */
		if (i == 0)
			checkInput(t, t->pos);
		c = t->input[t->pos + i];

		if (ignoreCase ? lower(c) != lower((unsigned char)s[i]) : c != (unsigned char)s[i])
			return 0;
	}
	for (size_t i = 0; i < n; i++)
		consume(t);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Tokens                                                             */
/* ------------------------------------------------------------------ */

static void give(W_HTMLTokenizer *t, const W_HTMLToken *token)
{
	if (!t->failed && t->sink.token)
		t->sink.token(t->sink.context, token);
}

/* the characters waiting given as one token */
static void flushCharacters(W_HTMLTokenizer *t)
{
	W_HTMLToken token;

	if (t->characters.n == 0)
		return;
	memset(&token, 0, sizeof(token));
	token.type = W_HTMLTokenCharacters;
	token.data = t->characters.s;
	token.length = t->characters.n;
	give(t, &token);
	clear(&t->characters);
}

static void emitCharacter(W_HTMLTokenizer *t, unsigned c)
{
	putCodePoint(t, &t->characters, c);
}

static void emitString(W_HTMLTokenizer *t, const char *s)
{
	put(t, &t->characters, s, strlen(s));
}

static void emitEndOfFile(W_HTMLTokenizer *t)
{
	W_HTMLToken token;

	flushCharacters(t);
	memset(&token, 0, sizeof(token));
	token.type = W_HTMLTokenEndOfFile;
	give(t, &token);
	t->done = 1;
}

static void newTag(W_HTMLTokenizer *t, W_HTMLTokenType type)
{
	t->type = type;
	clear(&t->tagName);
	t->selfClosing = 0;
	for (int i = 0; i < t->attributeCount; i++) {
		clear(&t->attributes[i].name);
		clear(&t->attributes[i].value);
	}
	t->attributeCount = 0;
}

static void newAttribute(W_HTMLTokenizer *t)
{
	if (t->attributeCount == t->attributeCapacity) {
		int capacity = t->attributeCapacity ? t->attributeCapacity * 2 : ATTRIBUTES_FIRST_CAPACITY;
		Attribute *grown = realloc(t->attributes, sizeof(Attribute) * (size_t)capacity);

		if (grown == NULL) {
			t->failed = 1;
			return;
		}
		memset(grown + t->attributeCapacity, 0, sizeof(Attribute) * (size_t)(capacity - t->attributeCapacity));
		t->attributes = grown;
		t->attributeCapacity = capacity;
	}
	t->attributes[t->attributeCount].duplicate = 0;
	clear(&t->attributes[t->attributeCount].name);
	clear(&t->attributes[t->attributeCount].value);
	t->attributeCount++;
}

static Attribute *currentAttribute(W_HTMLTokenizer *t)
{
	return t->attributeCount ? &t->attributes[t->attributeCount - 1] : NULL;
}

static void appendToAttributeName(W_HTMLTokenizer *t, unsigned c)
{
	if (currentAttribute(t))
		putCodePoint(t, &currentAttribute(t)->name, c);
}

static void appendToAttributeValue(W_HTMLTokenizer *t, unsigned c)
{
	if (currentAttribute(t))
		putCodePoint(t, &currentAttribute(t)->value, c);
}

/* leaving the attribute name state: a name the tag has already is an error, and that attribute is dropped */
static void attributeNameDone(W_HTMLTokenizer *t)
{
	Attribute *a = currentAttribute(t);

	if (a == NULL)
		return;
	for (int i = 0; i < t->attributeCount - 1; i++) {
		if (!t->attributes[i].duplicate && strcmp(text(&t->attributes[i].name), text(&a->name)) == 0) {
			error(t, "duplicate-attribute");
			a->duplicate = 1;
			return;
		}
	}
}

static void emitTag(W_HTMLTokenizer *t)
{
	W_HTMLAttribute stack[ATTRIBUTES_FIRST_CAPACITY], *list = stack;
	W_HTMLToken token;
	int n = 0;

	if (t->type == W_HTMLTokenEndTag) {
		if (t->attributeCount)
			error(t, "end-tag-with-attributes");
		if (t->selfClosing)
			error(t, "end-tag-with-trailing-solidus");
	}
	flushCharacters(t);
	if (t->attributeCount > ATTRIBUTES_FIRST_CAPACITY
	    && (list = malloc(sizeof(W_HTMLAttribute) * (size_t)t->attributeCount)) == NULL) {
		t->failed = 1;
		return;
	}
	for (int i = 0; i < t->attributeCount; i++) {
		if (t->attributes[i].duplicate)
			continue;
		list[n].name = text(&t->attributes[i].name);
		list[n].value = text(&t->attributes[i].value);
		n++;
	}
	memset(&token, 0, sizeof(token));
	token.type = t->type;
	token.name = text(&t->tagName);
	token.selfClosing = t->selfClosing;
	token.attributes = t->type == W_HTMLTokenStartTag ? list : NULL;
	token.attributeCount = t->type == W_HTMLTokenStartTag ? n : 0;
	if (t->type == W_HTMLTokenStartTag) {
		free(t->lastStartTag);
		if ((t->lastStartTag = strdup(token.name)) == NULL)
			t->failed = 1;
	}
	give(t, &token);
	if (list != stack)
		free(list);
}

static void newComment(W_HTMLTokenizer *t)
{
	clear(&t->comment);
}

static void emitComment(W_HTMLTokenizer *t)
{
	W_HTMLToken token;

	flushCharacters(t);
	memset(&token, 0, sizeof(token));
	token.type = W_HTMLTokenComment;
	token.data = text(&t->comment);
	token.length = t->comment.n;
	give(t, &token);
}

static void newDoctype(W_HTMLTokenizer *t)
{
	clear(&t->doctypeName);
	clear(&t->publicId);
	clear(&t->systemId);
	t->hasDoctypeName = t->hasPublicId = t->hasSystemId = t->forceQuirks = 0;
}

static void emitDoctype(W_HTMLTokenizer *t)
{
	W_HTMLToken token;

	flushCharacters(t);
	memset(&token, 0, sizeof(token));
	token.type = W_HTMLTokenDoctype;
	token.name = t->hasDoctypeName ? text(&t->doctypeName) : NULL;
	token.publicId = t->hasPublicId ? text(&t->publicId) : NULL;
	token.systemId = t->hasSystemId ? text(&t->systemId) : NULL;
	token.forceQuirks = t->forceQuirks;
	give(t, &token);
}

/* "convert the temporary buffer to a comment": a processing instruction that is not one, "?" and what it had */
static void temporaryToComment(W_HTMLTokenizer *t)
{
	newComment(t);
	putCodePoint(t, &t->comment, '?');
	put(t, &t->comment, text(&t->temporary), t->temporary.n);
}

static void emitProcessingInstruction(W_HTMLTokenizer *t)
{
	W_HTMLToken token;

	flushCharacters(t);
	memset(&token, 0, sizeof(token));
	token.type = W_HTMLTokenProcessingInstruction;
	token.name = text(&t->temporary);
	token.data = text(&t->comment);
	token.length = t->comment.n;
	give(t, &token);
}

static int asciiCaseInsensitive(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (lower((unsigned char)*a) != lower((unsigned char)*b))
			return 0;
	return *a == *b;
}

/* an end of file in a DOCTYPE: an error, the DOCTYPE in quirks mode, then the end */
static void eofInDoctype(W_HTMLTokenizer *t)
{
	error(t, "eof-in-doctype");
	t->forceQuirks = 1;
	emitDoctype(t);
	emitEndOfFile(t);
}

/* an end tag token is appropriate: its name is that of the last start tag emitted */
static int appropriateEndTag(const W_HTMLTokenizer *t)
{
	return t->lastStartTag && strcmp(t->lastStartTag, text(&t->tagName)) == 0;
}

static void clearTemporary(W_HTMLTokenizer *t)
{
	clear(&t->temporary);
	t->temporaryCount = 0;
}

static void appendTemporary(W_HTMLTokenizer *t, unsigned c)
{
	putCodePoint(t, &t->temporary, c);
	if (t->temporaryCount < (int)(sizeof(t->temporaryCode) / sizeof(t->temporaryCode[0])))
		t->temporaryCode[t->temporaryCount++] = c;
}

/* ------------------------------------------------------------------ */
/* Character references                                               */
/* ------------------------------------------------------------------ */

static int inAttribute(const W_HTMLTokenizer *t)
{
	return t->returnState == AttributeValueDoubleQuoted || t->returnState == AttributeValueSingleQuoted
	       || t->returnState == AttributeValueUnquoted;
}

/* "flush code points consumed as a character reference": to the attribute's value, or as characters */
static void flushTemporary(W_HTMLTokenizer *t)
{
	if (inAttribute(t)) {
		if (currentAttribute(t))
			put(t, &currentAttribute(t)->value, t->temporary.s ? t->temporary.s : "", t->temporary.n);
	} else {
		put(t, &t->characters, t->temporary.s ? t->temporary.s : "", t->temporary.n);
	}
}

static const W_HTMLEntity *findEntity(const char *name)
{
	int lo = 0, hi = W_HTMLEntityCount;

	while (lo < hi) {
		int mid = (lo + hi) / 2, c = strcmp(name, W_HTMLEntityNames + W_HTMLEntities[mid].name);

		if (c == 0)
			return &W_HTMLEntities[mid];
		if (c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return NULL;
}

/* the named character reference state: the longest name of the table the input begins with */
static void namedCharacterReference(W_HTMLTokenizer *t)
{
	char name[W_HTML_ENTITY_NAME_MAX + 1];
	const W_HTMLEntity *match = NULL;
	size_t n = 0, matched = 0;

	/* the names are letters and digits, ending in ';' or not */
	while (n < W_HTML_ENTITY_NAME_MAX && t->pos + n < t->length) {
		unsigned c = t->input[t->pos + n];

		if (!isASCIIAlphanumeric(c) && c != ';')
			break;
		name[n++] = (char)c;
		name[n] = 0;
		{
			const W_HTMLEntity *e = findEntity(name);

			if (e) {
				match = e;
				matched = n;
			}
		}
		if (c == ';')
			break;
	}
	if (match == NULL) {
		flushTemporary(t);
		t->state = AmbiguousAmpersand;
		return;
	}
	for (size_t i = 0; i < matched; i++)
		appendTemporary(t, consume(t));
	if (inAttribute(t) && name[matched - 1] != ';' && t->pos < t->length
	    && (t->input[t->pos] == '=' || isASCIIAlphanumeric(t->input[t->pos]))) {
		/* "&amp=" and "&ampx" in an attribute stay as they are, for the URLs of old pages */
		flushTemporary(t);
		t->state = t->returnState;
		return;
	}
	if (name[matched - 1] != ';')
		error(t, "missing-semicolon-after-character-reference");
	clearTemporary(t);
	appendTemporary(t, match->codePoints[0]);
	if (match->codePoints[1])
		appendTemporary(t, match->codePoints[1]);
	flushTemporary(t);
	t->state = t->returnState;
}

/* the numeric character reference end state */
static void numericCharacterReferenceEnd(W_HTMLTokenizer *t)
{
	unsigned long code = t->characterReferenceCode;

	if (code == 0) {
		error(t, "null-character-reference");
		code = REPLACEMENT_CHARACTER;
	} else if (code > CODE_POINT_LIMIT) {
		error(t, "character-reference-outside-unicode-range");
		code = REPLACEMENT_CHARACTER;
	} else if (isSurrogate(code)) {
		error(t, "surrogate-character-reference");
		code = REPLACEMENT_CHARACTER;
	} else if (isNoncharacter(code)) {
		error(t, "noncharacter-character-reference");
	} else if (code == '\r' || (isControl(code) && !isASCIIWhitespace((unsigned)code))) {
		error(t, "control-character-reference");
		if (code >= C1_FIRST && code <= C1_LAST && c1Replacements[code - C1_FIRST])
			code = c1Replacements[code - C1_FIRST];
	}
	clearTemporary(t);
	appendTemporary(t, (unsigned)code);
	flushTemporary(t);
	t->state = t->returnState;
}

/* a digit added to the reference's code, which stays past the limit once there */
static void addDigit(W_HTMLTokenizer *t, unsigned base, unsigned digit)
{
	if (t->characterReferenceCode <= CODE_POINT_LIMIT)
		t->characterReferenceCode = t->characterReferenceCode * base + digit;
}

static unsigned hexValue(unsigned c)
{
	return isASCIIDigit(c) ? c - '0' : lower(c) - 'a' + 10;
}

/* ------------------------------------------------------------------ */
/* The states                                                         */
/* ------------------------------------------------------------------ */

/* the RCDATA, RAWTEXT and script data end tag name states: back is the state they return to */
static void endTagName(W_HTMLTokenizer *t, unsigned c, State back)
{
	if (isASCIIWhitespace(c) && appropriateEndTag(t)) {
		t->state = BeforeAttributeName;
	} else if (c == '/' && appropriateEndTag(t)) {
		t->state = SelfClosingStartTag;
	} else if (c == '>' && appropriateEndTag(t)) {
		t->state = Data;
		emitTag(t);
	} else if (isASCIIAlpha(c)) {
		putCodePoint(t, &t->tagName, lower(c));
		appendTemporary(t, c);
	} else {
		emitString(t, "</");
		put(t, &t->characters, text(&t->temporary), t->temporary.n);
		reconsume(t);
		t->state = back;
	}
}

/* the states of a less-than sign and an end tag open in RCDATA and RAWTEXT */
static void lessThanSign(W_HTMLTokenizer *t, unsigned c, State endTagOpen, State back)
{
	if (c == '/') {
		clearTemporary(t);
		t->state = endTagOpen;
	} else {
		emitCharacter(t, '<');
		reconsume(t);
		t->state = back;
	}
}

static void endTagOpen(W_HTMLTokenizer *t, unsigned c, State name, State back)
{
	if (isASCIIAlpha(c)) {
		newTag(t, W_HTMLTokenEndTag);
		reconsume(t);
		t->state = name;
	} else {
		emitString(t, "</");
		reconsume(t);
		t->state = back;
	}
}

/* the DOCTYPE public and system identifier states, double or single quoted */
static void doctypeIdentifier(W_HTMLTokenizer *t, unsigned c, unsigned quote, Buffer *id, State after,
			      const char *abrupt)
{
	if (c == quote) {
		t->state = after;
	} else if (c == 0) {
		error(t, "unexpected-null-character");
		putCodePoint(t, id, REPLACEMENT_CHARACTER);
	} else if (c == '>') {
		error(t, abrupt);
		t->forceQuirks = 1;
		t->state = Data;
		emitDoctype(t);
	} else if (c == END_OF_FILE) {
		eofInDoctype(t);
	} else {
		putCodePoint(t, id, c);
	}
}

/* the attribute value states, double or single quoted */
static void attributeValueQuoted(W_HTMLTokenizer *t, unsigned c, unsigned quote, State self)
{
	if (c == quote) {
		t->state = AfterAttributeValueQuoted;
	} else if (c == '&') {
		t->returnState = self;
		t->state = CharacterReference;
	} else if (c == 0) {
		error(t, "unexpected-null-character");
		appendToAttributeValue(t, REPLACEMENT_CHARACTER);
	} else if (c == END_OF_FILE) {
		error(t, "eof-in-tag");
		emitEndOfFile(t);
	} else {
		appendToAttributeValue(t, c);
	}
}

static void step(W_HTMLTokenizer *t)
{
	unsigned c;

	/* the states that read nothing first */
	if (t->state == NumericCharacterReferenceEnd) {
		numericCharacterReferenceEnd(t);
		return;
	}
	if (t->state == NamedCharacterReference) {
		namedCharacterReference(t);
		return;
	}
	if (t->state == MarkupDeclarationOpen) {
		if (nextAre(t, "--", 0)) {
			newComment(t);
			t->state = CommentStart;
		} else if (nextAre(t, "DOCTYPE", 1)) {
			t->state = DOCTYPE;
		} else if (nextAre(t, "[CDATA[", 0)) {
			if (t->foreign) {
				t->state = CDATASection;
			} else {
				error(t, "cdata-in-html-content");
				newComment(t);
				put(t, &t->comment, "[CDATA[", strlen("[CDATA["));
				t->state = BogusComment;
			}
		} else {
			error(t, "incorrectly-opened-comment");
			newComment(t);
			t->state = BogusComment;
		}
		return;
	}
	c = consume(t);
	switch (t->state) {
	case Data:
		if (c == '&') {
			t->returnState = Data;
			t->state = CharacterReference;
		} else if (c == '<') {
			t->state = TagOpen;
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			emitCharacter(t, c);
		} else if (c == END_OF_FILE) {
			emitEndOfFile(t);
		} else {
			emitCharacter(t, c);
		}
		break;
	case RCDATA:
		if (c == '&') {
			t->returnState = RCDATA;
			t->state = CharacterReference;
		} else if (c == '<') {
			t->state = RCDATALessThanSign;
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			emitCharacter(t, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			emitEndOfFile(t);
		} else {
			emitCharacter(t, c);
		}
		break;
	case RAWTEXT:
	case ScriptData:
	case PLAINTEXT:
		if (c == '<' && t->state != PLAINTEXT) {
			t->state = t->state == RAWTEXT ? RAWTEXTLessThanSign : ScriptDataLessThanSign;
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			emitCharacter(t, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			emitEndOfFile(t);
		} else {
			emitCharacter(t, c);
		}
		break;
	case TagOpen:
		if (c == '!') {
			t->state = MarkupDeclarationOpen;
		} else if (c == '/') {
			t->state = EndTagOpen;
		} else if (isASCIIAlpha(c)) {
			newTag(t, W_HTMLTokenStartTag);
			reconsume(t);
			t->state = TagName;
		} else if (c == '?') {
			clearTemporary(t);
			t->state = ProcessingInstructionOpen;
		} else if (c == END_OF_FILE) {
			error(t, "eof-before-tag-name");
			emitCharacter(t, '<');
			emitEndOfFile(t);
		} else {
			error(t, "invalid-first-character-of-tag-name");
			emitCharacter(t, '<');
			reconsume(t);
			t->state = Data;
		}
		break;
	case EndTagOpen:
		if (isASCIIAlpha(c)) {
			newTag(t, W_HTMLTokenEndTag);
			reconsume(t);
			t->state = TagName;
		} else if (c == '>') {
			error(t, "missing-end-tag-name");
			t->state = Data;
		} else if (c == END_OF_FILE) {
			error(t, "eof-before-tag-name");
			emitString(t, "</");
			emitEndOfFile(t);
		} else {
			error(t, "invalid-first-character-of-tag-name");
			newComment(t);
			reconsume(t);
			t->state = BogusComment;
		}
		break;
	case TagName:
		if (isASCIIWhitespace(c)) {
			t->state = BeforeAttributeName;
		} else if (c == '/') {
			t->state = SelfClosingStartTag;
		} else if (c == '>') {
			t->state = Data;
			emitTag(t);
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			putCodePoint(t, &t->tagName, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-tag");
			emitEndOfFile(t);
		} else {
			putCodePoint(t, &t->tagName, lower(c));
		}
		break;
	case RCDATALessThanSign:
		lessThanSign(t, c, RCDATAEndTagOpen, RCDATA);
		break;
	case RCDATAEndTagOpen:
		endTagOpen(t, c, RCDATAEndTagName, RCDATA);
		break;
	case RCDATAEndTagName:
		endTagName(t, c, RCDATA);
		break;
	case RAWTEXTLessThanSign:
		lessThanSign(t, c, RAWTEXTEndTagOpen, RAWTEXT);
		break;
	case RAWTEXTEndTagOpen:
		endTagOpen(t, c, RAWTEXTEndTagName, RAWTEXT);
		break;
	case RAWTEXTEndTagName:
		endTagName(t, c, RAWTEXT);
		break;
	case ScriptDataLessThanSign:
		if (c == '/') {
			clearTemporary(t);
			t->state = ScriptDataEndTagOpen;
		} else if (c == '!') {
			t->state = ScriptDataEscapeStart;
			emitString(t, "<!");
		} else {
			emitCharacter(t, '<');
			reconsume(t);
			t->state = ScriptData;
		}
		break;
	case ScriptDataEndTagOpen:
		endTagOpen(t, c, ScriptDataEndTagName, ScriptData);
		break;
	case ScriptDataEndTagName:
		endTagName(t, c, ScriptData);
		break;
	case ScriptDataEscapeStart:
	case ScriptDataEscapeStartDash:
		if (c == '-') {
			t->state = t->state == ScriptDataEscapeStart ? ScriptDataEscapeStartDash : ScriptDataEscapedDashDash;
			emitCharacter(t, '-');
		} else {
			reconsume(t);
			t->state = ScriptData;
		}
		break;
	case ScriptDataEscaped:
	case ScriptDataEscapedDash:
	case ScriptDataEscapedDashDash:
		if (c == '-') {
			t->state = t->state == ScriptDataEscaped ? ScriptDataEscapedDash : ScriptDataEscapedDashDash;
			emitCharacter(t, '-');
		} else if (c == '<') {
			t->state = ScriptDataEscapedLessThanSign;
		} else if (c == '>' && t->state == ScriptDataEscapedDashDash) {
			t->state = ScriptData;
			emitCharacter(t, '>');
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			t->state = ScriptDataEscaped;
			emitCharacter(t, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-script-html-comment-like-text");
			emitEndOfFile(t);
		} else {
			t->state = ScriptDataEscaped;
			emitCharacter(t, c);
		}
		break;
	case ScriptDataEscapedLessThanSign:
		if (c == '/') {
			clearTemporary(t);
			t->state = ScriptDataEscapedEndTagOpen;
		} else if (isASCIIAlpha(c)) {
			clearTemporary(t);
			emitCharacter(t, '<');
			reconsume(t);
			t->state = ScriptDataDoubleEscapeStart;
		} else {
			emitCharacter(t, '<');
			reconsume(t);
			t->state = ScriptDataEscaped;
		}
		break;
	case ScriptDataEscapedEndTagOpen:
		endTagOpen(t, c, ScriptDataEscapedEndTagName, ScriptDataEscaped);
		break;
	case ScriptDataEscapedEndTagName:
		endTagName(t, c, ScriptDataEscaped);
		break;
	case ScriptDataDoubleEscapeStart:
	case ScriptDataDoubleEscapeEnd:
		if (isASCIIWhitespace(c) || c == '/' || c == '>') {
			int script = strcmp(text(&t->temporary), "script") == 0;

			if (t->state == ScriptDataDoubleEscapeStart)
				t->state = script ? ScriptDataDoubleEscaped : ScriptDataEscaped;
			else
				t->state = script ? ScriptDataEscaped : ScriptDataDoubleEscaped;
			emitCharacter(t, c);
		} else if (isASCIIAlpha(c)) {
			appendTemporary(t, lower(c));
			emitCharacter(t, c);
		} else {
			reconsume(t);
			t->state = t->state == ScriptDataDoubleEscapeStart ? ScriptDataEscaped : ScriptDataDoubleEscaped;
		}
		break;
	case ScriptDataDoubleEscaped:
	case ScriptDataDoubleEscapedDash:
	case ScriptDataDoubleEscapedDashDash:
		if (c == '-') {
			t->state = t->state == ScriptDataDoubleEscaped ? ScriptDataDoubleEscapedDash
								      : ScriptDataDoubleEscapedDashDash;
			emitCharacter(t, '-');
		} else if (c == '<') {
			t->state = ScriptDataDoubleEscapedLessThanSign;
			emitCharacter(t, '<');
		} else if (c == '>' && t->state == ScriptDataDoubleEscapedDashDash) {
			t->state = ScriptData;
			emitCharacter(t, '>');
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			t->state = ScriptDataDoubleEscaped;
			emitCharacter(t, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-script-html-comment-like-text");
			emitEndOfFile(t);
		} else {
			t->state = ScriptDataDoubleEscaped;
			emitCharacter(t, c);
		}
		break;
	case ScriptDataDoubleEscapedLessThanSign:
		if (c == '/') {
			clearTemporary(t);
			t->state = ScriptDataDoubleEscapeEnd;
			emitCharacter(t, '/');
		} else {
			reconsume(t);
			t->state = ScriptDataDoubleEscaped;
		}
		break;
	case BeforeAttributeName:
		if (isASCIIWhitespace(c)) {
			break;
		} else if (c == '/' || c == '>' || c == END_OF_FILE) {
			reconsume(t);
			t->state = AfterAttributeName;
		} else if (c == '=') {
			error(t, "unexpected-equals-sign-before-attribute-name");
			newAttribute(t);
			appendToAttributeName(t, c);
			t->state = AttributeName;
		} else {
			newAttribute(t);
			reconsume(t);
			t->state = AttributeName;
		}
		break;
	case AttributeName:
		if (isASCIIWhitespace(c) || c == '/' || c == '>' || c == END_OF_FILE) {
			attributeNameDone(t);
			reconsume(t);
			t->state = AfterAttributeName;
		} else if (c == '=') {
			attributeNameDone(t);
			t->state = BeforeAttributeValue;
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			appendToAttributeName(t, REPLACEMENT_CHARACTER);
		} else {
			if (c == '"' || c == '\'' || c == '<')
				error(t, "unexpected-character-in-attribute-name");
			appendToAttributeName(t, lower(c));
		}
		break;
	case AfterAttributeName:
		if (isASCIIWhitespace(c)) {
			break;
		} else if (c == '/') {
			t->state = SelfClosingStartTag;
		} else if (c == '=') {
			t->state = BeforeAttributeValue;
		} else if (c == '>') {
			t->state = Data;
			emitTag(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-tag");
			emitEndOfFile(t);
		} else {
			newAttribute(t);
			reconsume(t);
			t->state = AttributeName;
		}
		break;
	case BeforeAttributeValue:
		if (isASCIIWhitespace(c)) {
			break;
		} else if (c == '"') {
			t->state = AttributeValueDoubleQuoted;
		} else if (c == '\'') {
			t->state = AttributeValueSingleQuoted;
		} else if (c == '>') {
			error(t, "missing-attribute-value");
			t->state = Data;
			emitTag(t);
		} else {
			reconsume(t);
			t->state = AttributeValueUnquoted;
		}
		break;
	case AttributeValueDoubleQuoted:
		attributeValueQuoted(t, c, '"', AttributeValueDoubleQuoted);
		break;
	case AttributeValueSingleQuoted:
		attributeValueQuoted(t, c, '\'', AttributeValueSingleQuoted);
		break;
	case AttributeValueUnquoted:
		if (isASCIIWhitespace(c)) {
			t->state = BeforeAttributeName;
		} else if (c == '&') {
			t->returnState = AttributeValueUnquoted;
			t->state = CharacterReference;
		} else if (c == '>') {
			t->state = Data;
			emitTag(t);
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			appendToAttributeValue(t, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-tag");
			emitEndOfFile(t);
		} else {
			if (c == '"' || c == '\'' || c == '<' || c == '=' || c == '`')
				error(t, "unexpected-character-in-unquoted-attribute-value");
			appendToAttributeValue(t, c);
		}
		break;
	case AfterAttributeValueQuoted:
		if (isASCIIWhitespace(c)) {
			t->state = BeforeAttributeName;
		} else if (c == '/') {
			t->state = SelfClosingStartTag;
		} else if (c == '>') {
			t->state = Data;
			emitTag(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-tag");
			emitEndOfFile(t);
		} else {
			error(t, "missing-whitespace-between-attributes");
			reconsume(t);
			t->state = BeforeAttributeName;
		}
		break;
	case SelfClosingStartTag:
		if (c == '>') {
			t->selfClosing = 1;
			t->state = Data;
			emitTag(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-tag");
			emitEndOfFile(t);
		} else {
			error(t, "unexpected-solidus-in-tag");
			reconsume(t);
			t->state = BeforeAttributeName;
		}
		break;
	case BogusComment:
		if (c == '>') {
			t->state = Data;
			emitComment(t);
		} else if (c == END_OF_FILE) {
			emitComment(t);
			emitEndOfFile(t);
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			putCodePoint(t, &t->comment, REPLACEMENT_CHARACTER);
		} else {
			putCodePoint(t, &t->comment, c);
		}
		break;
	case CommentStart:
		if (c == '-') {
			t->state = CommentStartDash;
		} else if (c == '>') {
			error(t, "abrupt-closing-of-empty-comment");
			t->state = Data;
			emitComment(t);
		} else {
			reconsume(t);
			t->state = Comment;
		}
		break;
	case CommentStartDash:
		if (c == '-') {
			t->state = CommentEnd;
		} else if (c == '>') {
			error(t, "abrupt-closing-of-empty-comment");
			t->state = Data;
			emitComment(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-comment");
			emitComment(t);
			emitEndOfFile(t);
		} else {
			putCodePoint(t, &t->comment, '-');
			reconsume(t);
			t->state = Comment;
		}
		break;
	case Comment:
		if (c == '<') {
			putCodePoint(t, &t->comment, c);
			t->state = CommentLessThanSign;
		} else if (c == '-') {
			t->state = CommentEndDash;
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			putCodePoint(t, &t->comment, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-comment");
			emitComment(t);
			emitEndOfFile(t);
		} else {
			putCodePoint(t, &t->comment, c);
		}
		break;
	case CommentLessThanSign:
		if (c == '!') {
			putCodePoint(t, &t->comment, c);
			t->state = CommentLessThanSignBang;
		} else if (c == '<') {
			putCodePoint(t, &t->comment, c);
		} else {
			reconsume(t);
			t->state = Comment;
		}
		break;
	case CommentLessThanSignBang:
		if (c == '-') {
			t->state = CommentLessThanSignBangDash;
		} else {
			reconsume(t);
			t->state = Comment;
		}
		break;
	case CommentLessThanSignBangDash:
		if (c == '-') {
			t->state = CommentLessThanSignBangDashDash;
		} else {
			reconsume(t);
			t->state = CommentEndDash;
		}
		break;
	case CommentLessThanSignBangDashDash:
		if (c != '>' && c != END_OF_FILE)
			error(t, "nested-comment");
		reconsume(t);
		t->state = CommentEnd;
		break;
	case CommentEndDash:
		if (c == '-') {
			t->state = CommentEnd;
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-comment");
			emitComment(t);
			emitEndOfFile(t);
		} else {
			putCodePoint(t, &t->comment, '-');
			reconsume(t);
			t->state = Comment;
		}
		break;
	case CommentEnd:
		if (c == '>') {
			t->state = Data;
			emitComment(t);
		} else if (c == '!') {
			t->state = CommentEndBang;
		} else if (c == '-') {
			putCodePoint(t, &t->comment, '-');
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-comment");
			emitComment(t);
			emitEndOfFile(t);
		} else {
			put(t, &t->comment, "--", 2);
			reconsume(t);
			t->state = Comment;
		}
		break;
	case CommentEndBang:
		if (c == '-') {
			put(t, &t->comment, "--!", 3);
			t->state = CommentEndDash;
		} else if (c == '>') {
			error(t, "incorrectly-closed-comment");
			t->state = Data;
			emitComment(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-comment");
			emitComment(t);
			emitEndOfFile(t);
		} else {
			put(t, &t->comment, "--!", 3);
			reconsume(t);
			t->state = Comment;
		}
		break;
	case DOCTYPE:
		if (isASCIIWhitespace(c)) {
			t->state = BeforeDOCTYPEName;
		} else if (c == '>') {
			reconsume(t);
			t->state = BeforeDOCTYPEName;
		} else if (c == END_OF_FILE) {
			newDoctype(t);
			eofInDoctype(t);
		} else {
			error(t, "missing-whitespace-before-doctype-name");
			reconsume(t);
			t->state = BeforeDOCTYPEName;
		}
		break;
	case BeforeDOCTYPEName:
		if (isASCIIWhitespace(c)) {
			break;
		} else if (c == '>') {
			error(t, "missing-doctype-name");
			newDoctype(t);
			t->forceQuirks = 1;
			t->state = Data;
			emitDoctype(t);
		} else if (c == END_OF_FILE) {
			newDoctype(t);
			eofInDoctype(t);
		} else {
			newDoctype(t);
			t->hasDoctypeName = 1;
			if (c == 0) {
				error(t, "unexpected-null-character");
				c = REPLACEMENT_CHARACTER;
			}
			putCodePoint(t, &t->doctypeName, lower(c));
			t->state = DOCTYPEName;
		}
		break;
	case DOCTYPEName:
		if (isASCIIWhitespace(c)) {
			t->state = AfterDOCTYPEName;
		} else if (c == '>') {
			t->state = Data;
			emitDoctype(t);
		} else if (c == 0) {
			error(t, "unexpected-null-character");
			putCodePoint(t, &t->doctypeName, REPLACEMENT_CHARACTER);
		} else if (c == END_OF_FILE) {
			eofInDoctype(t);
		} else {
			putCodePoint(t, &t->doctypeName, lower(c));
		}
		break;
	case AfterDOCTYPEName:
		if (isASCIIWhitespace(c)) {
			break;
		} else if (c == '>') {
			t->state = Data;
			emitDoctype(t);
		} else if (c == END_OF_FILE) {
			eofInDoctype(t);
		} else {
			reconsume(t);
			if (nextAre(t, "PUBLIC", 1)) {
				t->state = AfterDOCTYPEPublicKeyword;
			} else if (nextAre(t, "SYSTEM", 1)) {
				t->state = AfterDOCTYPESystemKeyword;
			} else {
				consume(t);
				error(t, "invalid-character-sequence-after-doctype-name");
				t->forceQuirks = 1;
				reconsume(t);
				t->state = BogusDOCTYPE;
			}
		}
		break;
	case AfterDOCTYPEPublicKeyword:
	case BeforeDOCTYPEPublicIdentifier:
		if (isASCIIWhitespace(c)) {
			if (t->state == AfterDOCTYPEPublicKeyword)
				t->state = BeforeDOCTYPEPublicIdentifier;
		} else if (c == '"' || c == '\'') {
			if (t->state == AfterDOCTYPEPublicKeyword)
				error(t, "missing-whitespace-after-doctype-public-keyword");
			clear(&t->publicId);
			t->hasPublicId = 1;
			t->state = c == '"' ? DOCTYPEPublicIdentifierDoubleQuoted : DOCTYPEPublicIdentifierSingleQuoted;
		} else if (c == '>') {
			error(t, "missing-doctype-public-identifier");
			t->forceQuirks = 1;
			t->state = Data;
			emitDoctype(t);
		} else if (c == END_OF_FILE) {
			eofInDoctype(t);
		} else {
			error(t, "missing-quote-before-doctype-public-identifier");
			t->forceQuirks = 1;
			reconsume(t);
			t->state = BogusDOCTYPE;
		}
		break;
	case DOCTYPEPublicIdentifierDoubleQuoted:
	case DOCTYPEPublicIdentifierSingleQuoted:
		doctypeIdentifier(t, c, t->state == DOCTYPEPublicIdentifierDoubleQuoted ? '"' : '\'', &t->publicId,
				  AfterDOCTYPEPublicIdentifier, "abrupt-doctype-public-identifier");
		break;
	case AfterDOCTYPEPublicIdentifier:
	case BetweenDOCTYPEPublicAndSystemIdentifiers:
		if (isASCIIWhitespace(c)) {
			t->state = BetweenDOCTYPEPublicAndSystemIdentifiers;
		} else if (c == '>') {
			t->state = Data;
			emitDoctype(t);
		} else if (c == '"' || c == '\'') {
			if (t->state == AfterDOCTYPEPublicIdentifier)
				error(t, "missing-whitespace-between-doctype-public-and-system-identifiers");
			clear(&t->systemId);
			t->hasSystemId = 1;
			t->state = c == '"' ? DOCTYPESystemIdentifierDoubleQuoted : DOCTYPESystemIdentifierSingleQuoted;
		} else if (c == END_OF_FILE) {
			eofInDoctype(t);
		} else {
			error(t, "missing-quote-before-doctype-system-identifier");
			t->forceQuirks = 1;
			reconsume(t);
			t->state = BogusDOCTYPE;
		}
		break;
	case AfterDOCTYPESystemKeyword:
	case BeforeDOCTYPESystemIdentifier:
		if (isASCIIWhitespace(c)) {
			if (t->state == AfterDOCTYPESystemKeyword)
				t->state = BeforeDOCTYPESystemIdentifier;
		} else if (c == '"' || c == '\'') {
			if (t->state == AfterDOCTYPESystemKeyword)
				error(t, "missing-whitespace-after-doctype-system-keyword");
			clear(&t->systemId);
			t->hasSystemId = 1;
			t->state = c == '"' ? DOCTYPESystemIdentifierDoubleQuoted : DOCTYPESystemIdentifierSingleQuoted;
		} else if (c == '>') {
			error(t, "missing-doctype-system-identifier");
			t->forceQuirks = 1;
			t->state = Data;
			emitDoctype(t);
		} else if (c == END_OF_FILE) {
			eofInDoctype(t);
		} else {
			error(t, "missing-quote-before-doctype-system-identifier");
			t->forceQuirks = 1;
			reconsume(t);
			t->state = BogusDOCTYPE;
		}
		break;
	case DOCTYPESystemIdentifierDoubleQuoted:
	case DOCTYPESystemIdentifierSingleQuoted:
		doctypeIdentifier(t, c, t->state == DOCTYPESystemIdentifierDoubleQuoted ? '"' : '\'', &t->systemId,
				  AfterDOCTYPESystemIdentifier, "abrupt-doctype-system-identifier");
		break;
	case AfterDOCTYPESystemIdentifier:
		if (isASCIIWhitespace(c)) {
			break;
		} else if (c == '>') {
			t->state = Data;
			emitDoctype(t);
		} else if (c == END_OF_FILE) {
			eofInDoctype(t);
		} else {
			error(t, "unexpected-character-after-doctype-system-identifier");
			reconsume(t);
			t->state = BogusDOCTYPE;
		}
		break;
	case BogusDOCTYPE:
		if (c == '>') {
			t->state = Data;
			emitDoctype(t);
		} else if (c == 0) {
			error(t, "unexpected-null-character");
		} else if (c == END_OF_FILE) {
			emitDoctype(t);
			emitEndOfFile(t);
		}
		break;
	case CDATASection:
		if (c == ']') {
			t->state = CDATASectionBracket;
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-cdata");
			emitEndOfFile(t);
		} else {
			emitCharacter(t, c);
		}
		break;
	case CDATASectionBracket:
		if (c == ']') {
			t->state = CDATASectionEnd;
		} else {
			emitCharacter(t, ']');
			reconsume(t);
			t->state = CDATASection;
		}
		break;
	case CDATASectionEnd:
		if (c == ']') {
			emitCharacter(t, ']');
		} else if (c == '>') {
			t->state = Data;
		} else {
			emitString(t, "]]");
			reconsume(t);
			t->state = CDATASection;
		}
		break;
	case ProcessingInstructionOpen:
		if (isASCIIAlpha(c) || c == '_') {
			reconsume(t);
			t->state = ProcessingInstructionTarget;
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-processing-instruction");
			emitEndOfFile(t);
		} else {
			error(t, "invalid-first-character-of-processing-instruction-target");
			temporaryToComment(t);
			reconsume(t);
			t->state = BogusComment;
		}
		break;
	case ProcessingInstructionTarget:
		if (isASCIIWhitespace(c) || c == '?' || c == '>') {
			if (asciiCaseInsensitive(text(&t->temporary), "xml")
			    || asciiCaseInsensitive(text(&t->temporary), "xml-stylesheet")) {
				error(t, "disallowed-processing-instruction-target");
				temporaryToComment(t);
				reconsume(t);
				t->state = BogusComment;
			} else {
				/* the target stays in the temporary buffer, the data goes to the comment's */
				newComment(t);
				reconsume(t);
				t->state = AfterProcessingInstructionTarget;
			}
		} else if (isASCIIAlphanumeric(c) || c == '-' || c == '_') {
			appendTemporary(t, c);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-processing-instruction");
			emitEndOfFile(t);
		} else {
			error(t, "invalid-processing-instruction-target");
			temporaryToComment(t);
			reconsume(t);
			t->state = BogusComment;
		}
		break;
	case AfterProcessingInstructionTarget:
		if (!isASCIIWhitespace(c)) {
			reconsume(t);
			t->state = ProcessingInstructionData;
		}
		break;
	case ProcessingInstructionData:
		if (c == '?') {
			t->state = ProcessingInstructionQuestionable;
		} else if (c == '>') {
			t->state = Data;
			emitProcessingInstruction(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-processing-instruction");
			emitEndOfFile(t);
		} else {
			putCodePoint(t, &t->comment, c);
		}
		break;
	case ProcessingInstructionQuestionable:
		if (c == '>') {
			t->state = Data;
			emitProcessingInstruction(t);
		} else if (c == END_OF_FILE) {
			error(t, "eof-in-processing-instruction");
			emitEndOfFile(t);
		} else {
			putCodePoint(t, &t->comment, '?');
			reconsume(t);
			t->state = ProcessingInstructionData;
		}
		break;
	case CharacterReference:
		clearTemporary(t);
		appendTemporary(t, '&');
		if (isASCIIAlphanumeric(c)) {
			reconsume(t);
			t->state = NamedCharacterReference;
		} else if (c == '#') {
			appendTemporary(t, c);
			t->state = NumericCharacterReference;
		} else {
			flushTemporary(t);
			reconsume(t);
			t->state = t->returnState;
		}
		break;
	case AmbiguousAmpersand:
		if (isASCIIAlphanumeric(c)) {
			if (inAttribute(t))
				appendToAttributeValue(t, c);
			else
				emitCharacter(t, c);
		} else {
			if (c == ';')
				error(t, "unknown-named-character-reference");
			reconsume(t);
			t->state = t->returnState;
		}
		break;
	case NumericCharacterReference:
		t->characterReferenceCode = 0;
		if (c == 'x' || c == 'X') {
			appendTemporary(t, c);
			t->state = HexadecimalCharacterReferenceStart;
		} else {
			reconsume(t);
			t->state = DecimalCharacterReferenceStart;
		}
		break;
	case HexadecimalCharacterReferenceStart:
	case DecimalCharacterReferenceStart:
		if (t->state == HexadecimalCharacterReferenceStart ? isASCIIHexDigit(c) : isASCIIDigit(c)) {
			reconsume(t);
			t->state = t->state == HexadecimalCharacterReferenceStart ? HexadecimalCharacterReference
										    : DecimalCharacterReference;
		} else {
			error(t, "absence-of-digits-in-numeric-character-reference");
			flushTemporary(t);
			reconsume(t);
			t->state = t->returnState;
		}
		break;
	case HexadecimalCharacterReference:
	case DecimalCharacterReference:
		if (t->state == HexadecimalCharacterReference ? isASCIIHexDigit(c) : isASCIIDigit(c)) {
			addDigit(t, t->state == HexadecimalCharacterReference ? 16 : 10, hexValue(c));
		} else if (c == ';') {
			t->state = NumericCharacterReferenceEnd;
		} else {
			error(t, "missing-semicolon-after-character-reference");
			reconsume(t);
			t->state = NumericCharacterReferenceEnd;
		}
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ */
/* The tokenizer                                                      */
/* ------------------------------------------------------------------ */

W_HTMLTokenizer *W_NewHTMLTokenizer(const char *text, size_t length, const W_HTMLTokenSink *sink)
{
	W_HTMLTokenizer *t = calloc(1, sizeof(W_HTMLTokenizer));

	if (t == NULL)
		return NULL;
	t->sink = *sink;
	t->state = Data;
	t->countedLine = 1;
	if (!decodeInput(t, text, length)) {
		free(t);
		return NULL;
	}
	return t;
}

void W_FreeHTMLTokenizer(W_HTMLTokenizer *t)
{
	if (t == NULL)
		return;
	for (int i = 0; i < t->attributeCapacity; i++) {
		freeBuffer(&t->attributes[i].name);
		freeBuffer(&t->attributes[i].value);
	}
	free(t->attributes);
	freeBuffer(&t->tagName);
	freeBuffer(&t->comment);
	freeBuffer(&t->doctypeName);
	freeBuffer(&t->publicId);
	freeBuffer(&t->systemId);
	freeBuffer(&t->characters);
	freeBuffer(&t->temporary);
	free(t->lastStartTag);
	free(t->input);
	free(t);
}

void W_SetHTMLTokenizerState(W_HTMLTokenizer *t, W_HTMLTokenizerState state)
{
	static const State states[] = {
		[W_HTMLStateData] = Data,
		[W_HTMLStateRCDATA] = RCDATA,
		[W_HTMLStateRAWTEXT] = RAWTEXT,
		[W_HTMLStateScriptData] = ScriptData,
		[W_HTMLStatePLAINTEXT] = PLAINTEXT,
		[W_HTMLStateCDATASection] = CDATASection,
	};

	t->state = states[state];
}

void W_SetHTMLTokenizerLastStartTag(W_HTMLTokenizer *t, const char *name)
{
	free(t->lastStartTag);
	t->lastStartTag = name ? strdup(name) : NULL;
	if (name && t->lastStartTag == NULL)
		t->failed = 1;
}

void W_SetHTMLTokenizerForeignContent(W_HTMLTokenizer *t, int foreign)
{
	t->foreign = foreign;
}

int W_RunHTMLTokenizer(W_HTMLTokenizer *t)
{
	while (!t->done && !t->failed)
		step(t);
	return !t->failed;
}
