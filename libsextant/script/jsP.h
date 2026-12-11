/*
 * jsP.h -- ECMAScript, private: the lexical grammar (jslexer.c), the
 * numbers of its literals (jsnumber.c)
 *
 * ECMA-262, the current edition: the source text read as code points
 * (UTF-8 in, as the documents give it), cut into tokens on the goal the
 * parser asks for (12: a division or a regular expression where a "/"
 * is; the rest of a template after a substitution). Strings and
 * templates are kept as the language holds them, UTF-16 code units.
 * Annex B's comments of HTML in scripts, not in modules.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_JSP_H
#define WINGS_JSP_H

#include <stddef.h>
#include <stdint.h>

/* ---- the code points (jsidentdata.c, made by tools/genjsidentifiers) ---- */

#define W_JS_ID_START 1		/* ID_Start: UnicodeIDStart (12.7) */
#define W_JS_ID_CONTINUE 2	/* ID_Continue: UnicodeIDContinue */
#define W_JS_SPACE 4		/* General_Category Zs: USP (12.2) */

typedef struct {
	unsigned lo, hi;
	unsigned char flags;
} W_JSCharRange;

extern const W_JSCharRange W_JSCharRanges[];
extern const int W_JSCharRangeCount;

/* the W_JS_* flags of a code point */
unsigned W_JSCharFlags(unsigned cp);

/* ---- tokens ---- */

typedef enum {
	W_JSTokenEnd,			/* the end of the source */
	W_JSTokenError,			/* what cannot be a token: message says why */
	W_JSTokenIdentifier,		/* an IdentifierName (a reserved word too: the parser tells) */
	W_JSTokenPrivateName,		/* #name */
	W_JSTokenPunctuator,
	W_JSTokenNumber,
	W_JSTokenBigInt,
	W_JSTokenString,
	W_JSTokenTemplate,		/* NoSubstitutionTemplate, TemplateHead, TemplateMiddle, TemplateTail */
	W_JSTokenRegExp
} W_JSTokenType;

/* the punctuators (12.8), longest first where one begins another */
typedef enum {
	W_JSPunctNone,
	W_JSPunctLeftBrace, W_JSPunctRightBrace, W_JSPunctLeftParen, W_JSPunctRightParen,
	W_JSPunctLeftBracket, W_JSPunctRightBracket, W_JSPunctDot, W_JSPunctEllipsis, W_JSPunctSemicolon,
	W_JSPunctComma, W_JSPunctLess, W_JSPunctGreater, W_JSPunctLessEqual, W_JSPunctGreaterEqual,
	W_JSPunctEqual, W_JSPunctNotEqual, W_JSPunctStrictEqual, W_JSPunctStrictNotEqual,
	W_JSPunctPlus, W_JSPunctMinus, W_JSPunctStar, W_JSPunctPercent, W_JSPunctStarStar,
	W_JSPunctPlusPlus, W_JSPunctMinusMinus, W_JSPunctShiftLeft, W_JSPunctShiftRight,
	W_JSPunctShiftRightUnsigned, W_JSPunctAmpersand, W_JSPunctBar, W_JSPunctCaret, W_JSPunctBang,
	W_JSPunctTilde, W_JSPunctAndAnd, W_JSPunctOrOr, W_JSPunctQuestionQuestion, W_JSPunctQuestion,
	W_JSPunctQuestionDot, W_JSPunctColon, W_JSPunctAssign, W_JSPunctPlusAssign, W_JSPunctMinusAssign,
	W_JSPunctStarAssign, W_JSPunctPercentAssign, W_JSPunctStarStarAssign, W_JSPunctShiftLeftAssign,
	W_JSPunctShiftRightAssign, W_JSPunctShiftRightUnsignedAssign, W_JSPunctAmpersandAssign,
	W_JSPunctBarAssign, W_JSPunctCaretAssign, W_JSPunctAndAndAssign, W_JSPunctOrOrAssign,
	W_JSPunctQuestionQuestionAssign, W_JSPunctArrow, W_JSPunctSlash, W_JSPunctSlashAssign,
	W_JSPunctCount
} W_JSPunctuator;

/* the text of a punctuator */
const char *W_JSPunctuatorText(W_JSPunctuator punctuator);

/* what part of a template a template token is (12.9.6) */
typedef enum {
	W_JSTemplateWhole,		/* `...`: no substitution */
	W_JSTemplateHead,		/* `...${ */
	W_JSTemplateMiddle,		/* }...${ */
	W_JSTemplateTail		/* }...` */
} W_JSTemplatePart;

/* a run of UTF-16 code units */
typedef struct {
	uint16_t *units;
	size_t length, capacity;
} W_JSUnits;

/* what was there besides the plain token: for the early errors of the parser */
#define W_JS_ESCAPED 1		/* an identifier or a string with escapes in it (a keyword or "use strict" no longer) */
#define W_JS_LEGACY_OCTAL 2	/* 017, 08, or a string's \0n, \1 to \7 (not in strict code, B.1) */
#define W_JS_NON_OCTAL_ESCAPE 4	/* a string's \8 or \9 (not in strict code) */
#define W_JS_COOKED_INVALID 8	/* a template's escape that has no value: its cooked value undefined (tagged only) */

typedef struct {
	W_JSTokenType type;
	size_t start, end;		/* bytes of the source */
	int line, column;		/* where it starts: from 1; the column in code points */
	int newlineBefore;		/* a line terminator between it and the token before (12.10: ASI) */
	unsigned flags;			/* W_JS_ESCAPED... */
	W_JSPunctuator punctuator;
	double number;			/* a number's value */
	char *name;			/* an identifier's or private name's (without #), UTF-8, its escapes read */
	W_JSUnits text;			/* a string's value; a template's cooked value */
	W_JSUnits raw;			/* a template's raw value */
	W_JSTemplatePart part;
	char *digits;			/* a BigInt's: its digits, without separators, after 0x, 0o or 0b as written */
	int radix;			/* ... in this radix */
	W_JSUnits pattern;		/* a regular expression's body */
	char *regexpFlags;		/* ... and flags */
	const char *message;		/* an error's */
} W_JSToken;

/* the goals of the lexical grammar (12) */
typedef enum {
	W_JSGoalDiv,			/* InputElementDiv: a "/" divides */
	W_JSGoalRegExp,			/* InputElementRegExp: a "/" begins a regular expression */
	W_JSGoalTemplateTail		/* at the "}" that ends a substitution: the template goes on */
} W_JSGoal;

/* a growing UTF-8 text, NUL-ended */
typedef struct {
	char *text;
	size_t length, capacity;
} W_JSChars;

typedef struct {
	const char *source;
	size_t length, pos;
	int line, column;
	int module;			/* the Module goal: no comments of HTML */
	int sawNewline;			/* a line terminator since the last token */
	W_JSToken token;		/* the last one read; its buffers kept until the next */
	W_JSChars nameChars, numberChars, flagChars;	/* the buffers of its name, number and flags */
} W_JSLexer;

/* a lexer over source (length bytes of UTF-8), at its start; module: the source is a module */
void W_JSInitLexer(W_JSLexer *lexer, const char *source, size_t length, int module);
void W_JSFreeLexer(W_JSLexer *lexer);
/* the next token on goal: lexer->token, valid until the next call */
const W_JSToken *W_JSNextToken(W_JSLexer *lexer, W_JSGoal goal);
/* back to where a token began (what the parser looked ahead at, read again on another goal) */
void W_JSRewind(W_JSLexer *lexer, const W_JSToken *token);

/* ---- numbers (jsnumber.c) ---- */

/* the double nearest a decimal (digits with one optional "." and exponent "e+12", no separators), ties to even;
 * what a NumericLiteral and StringToNumber give (6.1.6.1) */
double W_JSDecimalToDouble(const char *text, size_t length);
/* the double nearest the digits of a power-of-two radix (2, 8, 16), ties to even */
double W_JSRadixToDouble(const char *digits, size_t length, int radix);

#endif
