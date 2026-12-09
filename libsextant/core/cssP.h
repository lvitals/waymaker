/*
 * cssP.h -- the syntax of CSS (private; csssyntax.c)
 *
 * CSS Syntax Module Level 3, the one parser of style sheets of every
 * level: the bytes of a style sheet decoded (3.2: its byte order mark,
 * the transport's label, an "@charset" at its start, the referring
 * document's encoding, else UTF-8), the code points filtered (3.3), cut
 * into tokens (4), and the tokens put together into rules, declarations
 * and component values (5) by the entry points of 5.4. The An+B
 * microsyntax of :nth-child() is here too (6).
 *
 * What it gives is generic: what a rule or a declaration means, and
 * whether it is valid where it stands, is for the style that reads it.
 * The block of a rule is kept as its component values, as written;
 * W_ParseCSSBlockContents reads it into declarations and nested rules
 * (5.5.5) when the rule is one whose block holds them. Every piece keeps
 * where it was in the text (start and end, in code points of the
 * filtered text), so that what the parser drops can still be written
 * back by an editor.
 *
 * Memory is the engine's (webbaseP.h): the C library's, freed with free();
 * running out of it aborts.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSP_H
#define WINGS_CSSP_H

#include <stddef.h>

#include "encodingP.h"

/* ------------------------------------------------------------------ */
/* The text                                                           */
/* ------------------------------------------------------------------ */

/* a style sheet's text, its code points filtered (3.3): CR LF, CR and FF as LF; U+0000 and surrogates as U+FFFD */
typedef struct {
	unsigned *codePoints;
	size_t length;
} W_CSSSource;

/* text: UTF-8 (a byte that is not is read as U+FFFD), length bytes; it may hold U+0000 */
W_CSSSource *W_NewCSSSource(const char *text, size_t length);
void W_FreeCSSSource(W_CSSSource *source);
/* the code points from start to end as a new UTF-8 string */
char *W_CSSSourceText(const W_CSSSource *source, size_t start, size_t end);

/*
 * The bytes of a style sheet decoded (3.2) to a new UTF-8 string (malloc)
 * of *length bytes. protocolLabel is the encoding a transport gives
 * (HTTP's charset), environmentLabel the one of the document that refers
 * to the style sheet; either may be NULL. *encoding, when not NULL, gets
 * the encoding used. NULL when memory runs out or the encoding is one
 * not decoded yet.
 */
char *W_DecodeCSSStylesheet(const unsigned char *bytes, size_t size, const char *protocolLabel,
			    const char *environmentLabel, const W_Encoding **encoding, size_t *length);

/* ------------------------------------------------------------------ */
/* Tokens and component values (4, 5.2)                               */
/* ------------------------------------------------------------------ */

/*
 * How deep functions and blocks are read into one another. A text nested
 * deeper (no style sheet is; a hostile file may be) has its deeper
 * function tokens and opening brackets kept as tokens, so that neither
 * the parser nor what walks its values recurses without a bound.
 */
#define W_CSS_MAX_NESTING 256

typedef enum {
	/* the tokens (4) */
	W_CSSIdent,
	W_CSSFunctionToken,
	W_CSSAtKeyword,
	W_CSSHash,
	W_CSSString,
	W_CSSBadString,
	W_CSSURL,
	W_CSSBadURL,
	W_CSSDelim,
	W_CSSNumber,
	W_CSSPercentage,
	W_CSSDimension,
	W_CSSUnicodeRange,
	W_CSSWhitespace,
	W_CSSCDO,
	W_CSSCDC,
	W_CSSColon,
	W_CSSSemicolon,
	W_CSSComma,
	W_CSSOpenSquare,
	W_CSSCloseSquare,
	W_CSSOpenParen,
	W_CSSCloseParen,
	W_CSSOpenCurly,
	W_CSSCloseCurly,
	W_CSSEndOfFile,
	/* what the parser makes of them: a function's tokens and a block's (a function token or an opening bracket
	 * stands alone in what the parser gives only past W_CSS_MAX_NESTING) */
	W_CSSFunction,
	W_CSSBlock
} W_CSSValueType;

typedef struct W_CSSValue W_CSSValue;

typedef struct {
	W_CSSValue *items;
	int count, capacity;
} W_CSSValueList;

struct W_CSSValue {
	W_CSSValueType type;
	char *text;			/* UTF-8, escapes resolved: the value of an ident, function, at-keyword, hash, string
					 * or url, a dimension's unit; NULL for the others */
	char *representation;		/* a number, percentage or dimension: its number as written ("+.50") */
	double number;			/* a number, percentage or dimension: its value */
	int integer;			/* ... whose type flag is "integer" */
	char sign;			/* ... its sign character: '+', '-' or 0 */
	int hashID;			/* a hash whose type flag is "id" */
	unsigned delim;			/* a delim: its code point */
	unsigned rangeStart, rangeEnd;	/* a unicode-range, inclusive */
	int unclosed;			/* a string or url the end of the text ended, without its closing quote or parenthesis (a
					 * parse error) */
	W_CSSValueType bracket;		/* a block: the token it opened with (W_CSSOpenCurly, ...Square, ...Paren) */
	W_CSSValueList values;		/* a function's arguments, a block's contents */
	size_t start, end;		/* where it is in the filtered text, in code points */
};

void W_FreeCSSValue(W_CSSValue *value);
/* the values freed and the list emptied */
void W_FreeCSSValues(W_CSSValueList *list);
/* a deep copy */
void W_CopyCSSValue(W_CSSValue *to, const W_CSSValue *from);

/* the tokens of the text from start to end (4), with the end of file token last; unicodeRanges: "U+..." read as
 * unicode-range tokens, which only the value of a unicode-range descriptor is (5.5.11) */
void W_TokenizeCSS(const W_CSSSource *source, size_t start, size_t end, int unicodeRanges, W_CSSValueList *tokens);
/* a non-ASCII code point an ident may hold unescaped (4.2: those of HTML's valid custom element names) */
int W_IsCSSNonASCIIIdent(unsigned c);

/* ------------------------------------------------------------------ */
/* Rules and declarations (5.2)                                       */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name;			/* UTF-8, as written */
	W_CSSValueList value;		/* without the !important and the whitespace around */
	int important;
	char *originalText;		/* a custom property's ("--name"): its value as written; NULL for the others */
} W_CSSDeclaration;

typedef enum {
	W_CSSAtRule,
	W_CSSQualifiedRule
} W_CSSRuleType;

typedef struct {
	W_CSSRuleType type;
	char *name;			/* an at-rule's, without the "@" */
	W_CSSValueList prelude;
	int hasBlock;			/* an at-rule may end in a ";" instead; a qualified rule always has its block */
	W_CSSValueList block;		/* the block's component values, as written (W_ParseCSSBlockContents reads them) */
} W_CSSRule;

typedef enum {
	W_CSSItemRule,
	W_CSSItemDeclaration,
	/* what the parser read and dropped, a parse error (an unfinished rule, a declaration without its colon...): only
	 * its place, so that an editor can keep it; declarations around it are still one list of declarations */
	W_CSSItemInvalid
} W_CSSItemType;

typedef struct {
	W_CSSItemType type;
	W_CSSRule rule;
	W_CSSDeclaration declaration;
	size_t start, end;		/* where it is in the filtered text, in code points */
} W_CSSItem;

typedef struct {
	W_CSSItem *items;
	int count, capacity;
} W_CSSItemList;

void W_FreeCSSDeclaration(W_CSSDeclaration *declaration);
void W_FreeCSSRule(W_CSSRule *rule);
void W_FreeCSSItems(W_CSSItemList *list);

/* ------------------------------------------------------------------ */
/* The entry points (5.4)                                             */
/* ------------------------------------------------------------------ */

/* why parsing one thing failed: the syntax errors of 5.4.6 to 5.4.8 */
typedef enum {
	W_CSSParsed,
	W_CSSEmpty,			/* nothing but whitespace and comments */
	W_CSSInvalid,			/* not one of what was asked */
	W_CSSExtraInput			/* more after it */
} W_CSSParseResult;

/* the rules of a style sheet (5.4.3, 5.4.4), appended to rules */
void W_ParseCSSStylesheet(const W_CSSSource *source, W_CSSItemList *rules);
/* a list of declarations (5.4.5), as a style attribute is: the declarations appended (at-rules read and dropped) */
void W_ParseCSSDeclarationList(const W_CSSSource *source, W_CSSItemList *declarations);
/* one rule (5.4.6) */
W_CSSParseResult W_ParseCSSRule(const W_CSSSource *source, W_CSSRule *rule);
/* one declaration (5.4.7), as @supports reads one */
W_CSSParseResult W_ParseCSSDeclaration(const W_CSSSource *source, W_CSSDeclaration *declaration);
/* one component value (5.4.8) */
W_CSSParseResult W_ParseCSSComponentValue(const W_CSSSource *source, W_CSSValue *value);
/* the whole text as component values (5.4.9), appended to values */
void W_ParseCSSComponentValues(const W_CSSSource *source, W_CSSValueList *values);
/* the value of a unicode-range descriptor (5.5.11): the text from start to end read again, "U+..." as unicode-range
 * tokens, into component values appended to values */
void W_ParseCSSUnicodeRangeValue(const W_CSSSource *source, size_t start, size_t end, W_CSSValueList *values);
/*
 * values written back as text that reads back as the same values (9):
 * a comment between two tokens that would otherwise run together, idents
 * and strings escaped where they must be, numbers as written; a new
 * string (SX_Free)
 */
char *W_CSSValuesText(const W_CSSValueList *values);
/* the component values between the commas at the top (5.4.10): *groups a new array (SX_Free) of *count lists */
void W_ParseCSSCommaSeparated(const W_CSSSource *source, W_CSSValueList **groups, int *count);

/*
 * The contents of a block (5.5.5): the block of a rule of source, as
 * W_CSSRule keeps it, read into declarations, nested at-rules and
 * qualified rules, appended to items in their order. Declarations next
 * to one another (W_CSSItemInvalid between them included) are one list
 * of declarations.
 */
void W_ParseCSSBlockContents(const W_CSSSource *source, const W_CSSValueList *block, W_CSSItemList *items);

/* ------------------------------------------------------------------ */
/* The An+B microsyntax (6)                                           */
/* ------------------------------------------------------------------ */

/* values (whitespace around allowed) read as <an-plus-b>; 0 when they are not one */
int W_ParseCSSAnPlusB(const W_CSSValueList *values, long *a, long *b);

#endif
