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

/* ---- the syntax tree (jsast.c) ---- */

/*
 * The memory of a tree: blocks given out in order, all freed at once. Its
 * names are interned, one copy of each.
 */
typedef struct W_JSArenaBlock W_JSArenaBlock;

typedef struct {
	W_JSArenaBlock *blocks;
	char *free;
	size_t left;
	struct W_JSName **names;	/* the interned names, open addressing */
	size_t nameSlots, nameCount;
} W_JSArena;

void W_JSInitArena(W_JSArena *arena);
void W_JSFreeArena(W_JSArena *arena);
void *W_JSArenaAlloc(W_JSArena *arena, size_t size);
/* the one copy of a name (UTF-8, length bytes) in the arena, NUL-ended */
const char *W_JSIntern(W_JSArena *arena, const char *name, size_t length);

/*
 * The kinds of node, and what their fields hold (a, b, c, d; a list is
 * its first node, the rest by next). The names are those of ESTree, the
 * tree the tools of the language share.
 */
#define W_JS_NODE_KINDS(X) \
	X(Program)		/* a: the statements; flags W_JS_MODULE, W_JS_STRICT */ \
	X(Identifier)		/* name */ \
	X(PrivateIdentifier)	/* name, without the # */ \
	X(NumberLiteral)	/* number */ \
	X(StringLiteral)	/* units */ \
	X(BigIntLiteral)	/* name: the digits; op: the radix */ \
	X(RegExpLiteral)	/* units: the body; name: the flags */ \
	X(NullLiteral) X(TrueLiteral) X(FalseLiteral) \
	X(TemplateLiteral)	/* a: the TemplateElements, b: the expressions between them */ \
	X(TemplateElement)	/* units: cooked (W_JS_COOKED_INVALID: none), raw: raw */ \
	X(TaggedTemplate)	/* a: the tag, b: the TemplateLiteral */ \
	X(ThisExpression) X(Super) \
	X(ArrayExpression)	/* a: the elements, an Elision for a hole */ \
	X(Elision) \
	X(ObjectExpression)	/* a: the Properties and SpreadElements */ \
	X(Property)		/* a: key, b: value; op: W_JSPropInit, Get, Set; flags COMPUTED, SHORTHAND, METHOD */ \
	X(SpreadElement)	/* a */ \
	X(FunctionExpression)	/* a: id, b: params, c: body (a list of statements); flags ASYNC, GENERATOR, ... */ \
	X(ArrowFunction)	/* b: params, c: body (statements; or an expression with EXPRESSION_BODY) */ \
	X(ClassExpression)	/* a: id, b: superclass, c: the members */ \
	X(MethodDefinition)	/* a: key, b: the FunctionExpression; op: W_JSMethod*; flags STATIC, COMPUTED */ \
	X(PropertyDefinition)	/* a: key, b: the value; flags STATIC, COMPUTED */ \
	X(StaticBlock)		/* a: the statements */ \
	X(UnaryExpression)	/* op: a W_JSUnary*, a */ \
	X(UpdateExpression)	/* op: ++ or -- (a W_JSPunctuator), a; flags PREFIX */ \
	X(BinaryExpression)	/* op: a W_JSPunctuator (or W_JSOpIn, W_JSOpInstanceof), a, b */ \
	X(LogicalExpression)	/* op: &&, || or ??, a, b */ \
	X(AssignmentExpression)	/* op: = or a compound one, a: the target (a pattern for =), b */ \
	X(ConditionalExpression) /* a ? b : c */ \
	X(CallExpression)	/* a: callee, b: arguments; flags OPTIONAL */ \
	X(NewExpression)	/* a: callee, b: arguments */ \
	X(MemberExpression)	/* a: object, b: property; flags COMPUTED, OPTIONAL */ \
	X(ChainExpression)	/* a: the chain an optional ?. begins */ \
	X(SequenceExpression)	/* a: the expressions */ \
	X(YieldExpression)	/* a: argument or none; flags DELEGATE */ \
	X(AwaitExpression)	/* a */ \
	X(MetaProperty)		/* name: "new.target" or "import.meta" */ \
	X(ImportExpression)	/* a: the specifier, b: the options */ \
	X(ArrayPattern)		/* a: the elements, Elisions for holes, a RestElement last */ \
	X(ObjectPattern)	/* a: Properties (value a pattern), a RestElement last */ \
	X(AssignmentPattern)	/* a: target, b: the default */ \
	X(RestElement)		/* a */ \
	X(VariableDeclaration)	/* op: W_JSVar, W_JSLet, W_JSConst; a: the VariableDeclarators */ \
	X(VariableDeclarator)	/* a: the target, b: init */ \
	X(FunctionDeclaration)	/* as FunctionExpression */ \
	X(ClassDeclaration)	/* as ClassExpression */ \
	X(ExpressionStatement)	/* a; name: the directive ("use strict") when it is one */ \
	X(BlockStatement)	/* a: the statements */ \
	X(EmptyStatement) X(DebuggerStatement) \
	X(IfStatement)		/* a: test, b: consequent, c: alternate */ \
	X(ForStatement)		/* a: init, b: test, c: update, d: body */ \
	X(ForInStatement)	/* a: left, b: right, c: body */ \
	X(ForOfStatement)	/* a: left, b: right, c: body; flags AWAIT */ \
	X(WhileStatement)	/* a: test, b: body */ \
	X(DoWhileStatement)	/* a: body, b: test */ \
	X(ContinueStatement)	/* name: the label */ \
	X(BreakStatement)	/* name: the label */ \
	X(ReturnStatement)	/* a */ \
	X(WithStatement)	/* a: object, b: body */ \
	X(SwitchStatement)	/* a: discriminant, b: the SwitchCases */ \
	X(SwitchCase)		/* a: test (none: default), b: the statements */ \
	X(LabeledStatement)	/* name, a: body */ \
	X(ThrowStatement)	/* a */ \
	X(TryStatement)		/* a: block, b: the CatchClause, c: finalizer */ \
	X(CatchClause)		/* a: param, b: body */ \
	X(ImportDeclaration)	/* a: the specifiers, b: source (StringLiteral), c: the attributes */ \
	X(ImportSpecifier)	/* a: imported (an Identifier or a StringLiteral), b: local */ \
	X(ImportDefaultSpecifier) /* b: local */ \
	X(ImportNamespaceSpecifier) /* b: local */ \
	X(ImportAttribute)	/* a: key, b: value */ \
	X(ExportNamedDeclaration) /* a: declaration, b: the specifiers, c: source, d: the attributes */ \
	X(ExportSpecifier)	/* a: local, b: exported */ \
	X(ExportDefaultDeclaration) /* a: a declaration or an expression */ \
	X(ExportAllDeclaration)	/* a: exported (none: *), c: source, d: the attributes */

#define W_JS_NODE_KIND(name) W_JSNode##name,
typedef enum { W_JS_NODE_KINDS(W_JS_NODE_KIND) W_JSNodeKindCount } W_JSNodeKind;
#undef W_JS_NODE_KIND

/* the flags of a node */
#define W_JS_STRICT 0x1		/* a program, a function: strict code */
#define W_JS_MODULE 0x2
#define W_JS_ASYNC 0x4
#define W_JS_GENERATOR 0x8
#define W_JS_EXPRESSION_BODY 0x10	/* an arrow whose body is an expression */
#define W_JS_COMPUTED 0x20
#define W_JS_SHORTHAND 0x40
#define W_JS_METHOD 0x80
#define W_JS_STATIC 0x100
#define W_JS_PREFIX 0x200
#define W_JS_OPTIONAL 0x400
#define W_JS_DELEGATE 0x800
#define W_JS_AWAIT 0x1000
#define W_JS_PARENTHESIZED 0x2000	/* written in parentheses */
#define W_JS_SIMPLE_PARAMS 0x4000	/* a function's parameters are identifiers only */
#define W_JS_TEMPLATE_INVALID 0x8000	/* a template element with no cooked value */

/* a Property's op, a MethodDefinition's */
enum { W_JSPropInit, W_JSPropGet, W_JSPropSet };
enum { W_JSMethodMethod, W_JSMethodGet, W_JSMethodSet, W_JSMethodConstructor };
/* a VariableDeclaration's op */
enum { W_JSVar, W_JSLet, W_JSConst };
/* the operators that are words: a BinaryExpression's or UnaryExpression's op past the punctuators */
enum { W_JSOpIn = W_JSPunctCount, W_JSOpInstanceof, W_JSOpTypeof, W_JSOpVoid, W_JSOpDelete };

typedef struct W_JSNode W_JSNode;
struct W_JSNode {
	unsigned short kind;		/* W_JSNodeKind */
	unsigned short op;
	unsigned flags;
	int line, column;
	size_t start, end;		/* bytes of the source */
	W_JSNode *a, *b, *c, *d;
	W_JSNode *next;			/* in a list */
	const char *name;
	double number;
	const uint16_t *units;		/* a string's value, a template's cooked one */
	const uint16_t *raw;		/* a template's raw value */
	size_t length, rawLength;	/* ... in code units */
};

/* the name of a kind ("BinaryExpression") */
const char *W_JSNodeKindName(W_JSNodeKind kind);
/* the tree as text, for tests: (Kind fields children...), a new string (SX_Free) */
char *W_JSNodeText(const W_JSNode *node);

/* ---- the parser (jsparser.c) ---- */

typedef struct {
	const char *message;		/* NULL: none */
	int line, column;
	size_t offset;
} W_JSSyntaxError;

/*
 * A source parsed as a Script (module 0) or a Module: its Program in the
 * arena, or NULL and the first early or syntax error (16.1.6, 16.2.1.1).
 */
W_JSNode *W_JSParse(W_JSArena *arena, const char *source, size_t length, int module, W_JSSyntaxError *error);

#endif
