/*
 * jsparser.c -- the syntactic grammar of ECMAScript (ECMA-262, 13 to 16)
 * into a syntax tree
 *
 * Recursive descent, one token ahead (two where the grammar asks: an
 * arrow, async, let). The grammar's parameters ([In], [Yield], [Await],
 * [Return]) are the context the parser carries; a "/" where an
 * expression begins is read again as a regular expression, the "}" that
 * ends a substitution as the rest of its template. Semicolons are
 * inserted as 12.10 says.
 *
 * The cover grammars (13.2.5.1, 15.3, 15.8) are parsed as expressions and
 * read again as patterns when a "=" or "=>" follows; what may only be a
 * pattern ({a = 1}) waits as a pending error, reported when the
 * expression stays one (the way of V8's expression scopes).
 *
 * The early errors of one pass are found here (strict mode and its
 * words, labels, break and continue, return, super, new.target,
 * import.meta, private names, duplicate parameters and __proto__,
 * directives); those of the declared names (let and const declared again)
 * are the scope analysis's.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "jsP.h"
#include "webbaseP.h"

#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#define MAX_DEPTH 1024		/* nesting of expressions and statements: a hostile source stops here */

/* ---- the words ---- */

#define WORDS(X) \
	X(await) X(break) X(case) X(catch) X(class) X(const) X(continue) X(debugger) X(default) X(delete) \
	X(do) X(else) X(enum) X(export) X(extends) X(false) X(finally) X(for) X(function) X(if) X(import) \
	X(in) X(instanceof) X(new) X(null) X(return) X(super) X(switch) X(this) X(throw) X(true) X(try) \
	X(typeof) X(var) X(void) X(while) X(with) X(yield) \
	X(let) X(static) X(implements) X(interface) X(package) X(private) X(protected) X(public) \
	X(async) X(get) X(set) X(of) X(target) X(meta) X(from) X(as) X(eval) X(arguments) X(constructor) \
	X(prototype) X(__proto__)

#define WORD_ENUM(w) W_##w,
enum { WORDS(WORD_ENUM) WordCount };
#undef WORD_ENUM

#define WORD_TEXT(w) #w,
static const char *const wordTexts[] = { WORDS(WORD_TEXT) };
#undef WORD_TEXT

/* ---- the parser ---- */

typedef struct {
	W_JSTokenType type;
	W_JSPunctuator punct;
	unsigned flags;
	int newlineBefore;
	size_t start, end;
	int line, column;
	const char *name;		/* an identifier's, a private name's (interned); a BigInt's digits; a RegExp's flags */
	double number;
	const uint16_t *units, *raw;
	size_t length, rawLength;
	W_JSTemplatePart part;
	int radix;
} Tok;

typedef struct {
	size_t start;
	int line, column;
} Mark;

typedef struct Label {
	const char *name;
	int iteration;			/* it labels an iteration statement: continue may name it */
	struct Label *next;
} Label;

/* a class body: the private names it declares, those used before it ends */
typedef struct PrivateName {
	const char *name;
	int kind;			/* 0 field or method, 1 getter, 2 setter, 3 getter and setter */
	int isStatic;
	Mark where;
	struct PrivateName *next;
} PrivateName;

typedef struct ClassScope {
	PrivateName *declared, *used;
	struct ClassScope *outer;
} ClassScope;

/* the context of what is being parsed: the grammar's parameters and what the function allows */
typedef struct {
	unsigned strict : 1;
	unsigned yield : 1;		/* [Yield]: in a generator, yield is an expression */
	unsigned await : 1;		/* [Await]: in an async function or a module, await is one */
	unsigned inFunction : 1;	/* return is allowed */
	unsigned inParameters : 1;	/* a yield or await expression here is an error */
	unsigned superCall : 1;		/* super() is allowed: a derived constructor */
	unsigned superProperty : 1;	/* super.x is: a method */
	unsigned newTarget : 1;		/* new.target is: a function that is not an arrow */
	unsigned noArguments : 1;	/* arguments may not be named: a field initializer, a static block */
	unsigned staticBlock : 1;	/* await may not be named or used */
	unsigned iteration : 1;		/* continue is allowed */
	unsigned breakable : 1;		/* break is: an iteration or a switch */
	Label *labels;
} Context;

/* an error that waits for what an expression becomes */
typedef struct {
	int set;
	Mark where;
	const char *message;
} Pending;

typedef struct {
	W_JSLexer lexer;
	W_JSArena *arena;
	W_JSSyntaxError *error;
	jmp_buf fail;
	Tok tok;
	size_t prevEnd;
	int depth;
	int module;
	Context ctx;
	Pending cover;			/* valid only as a pattern: {a = 1}, an object's __proto__ twice */
	int yieldAwaitCount;		/* the yield and await expressions parsed: none may be in arrow parameters */
	ClassScope *classes;
	const char **exported;		/* a module's exported names, for those exported twice (16.2.1.1) */
	int exportCount, exportCapacity;
	const char *words[WordCount];
} Parser;

/* ---- errors ---- */

static void failAt(Parser *p, size_t offset, int line, int column, const char *message)
{
	p->error->message = message;
	p->error->offset = offset;
	p->error->line = line;
	p->error->column = column;
	longjmp(p->fail, 1);
}

static void failTok(Parser *p, const char *message)
{
	failAt(p, p->tok.start, p->tok.line, p->tok.column, message);
}

static void failMark(Parser *p, Mark m, const char *message)
{
	failAt(p, m.start, m.line, m.column, message);
}

static void failNode(Parser *p, const W_JSNode *n, const char *message)
{
	failAt(p, n->start, n->line, n->column, message);
}

static void enter(Parser *p)
{
	if (++p->depth > MAX_DEPTH)
		failTok(p, "too deeply nested");
}

static void leave(Parser *p)
{
	p->depth--;
}

/* ---- tokens ---- */

static const uint16_t *copyUnits(Parser *p, const W_JSUnits *u)
{
	uint16_t *copy = W_JSArenaAlloc(p->arena, (u->length ? u->length : 1) * sizeof(uint16_t));

	if (u->length)
		memcpy(copy, u->units, u->length * sizeof(uint16_t));
	return copy;
}

/* the lexer's token into the parser's, what it holds copied into the arena */
static void take(Parser *p, const W_JSToken *t)
{
	Tok *k = &p->tok;

	if (t->type == W_JSTokenError)
		failAt(p, t->start, t->line, t->column, t->message);
	memset(k, 0, sizeof(*k));
	k->type = t->type;
	k->punct = t->punctuator;
	k->flags = t->flags;
	k->newlineBefore = t->newlineBefore;
	k->start = t->start;
	k->end = t->end;
	k->line = t->line;
	k->column = t->column;
	k->number = t->number;
	k->part = t->part;
	k->radix = t->radix;
	switch (t->type) {
	case W_JSTokenIdentifier:
	case W_JSTokenPrivateName:
		k->name = W_JSIntern(p->arena, t->name, strlen(t->name));
		break;
	case W_JSTokenBigInt:
		k->name = W_JSIntern(p->arena, t->digits, strlen(t->digits));
		break;
	case W_JSTokenString:
		k->units = copyUnits(p, &t->text);
		k->length = t->text.length;
		break;
	case W_JSTokenTemplate:
		k->units = copyUnits(p, &t->text);
		k->length = t->text.length;
		k->raw = copyUnits(p, &t->raw);
		k->rawLength = t->raw.length;
		break;
	case W_JSTokenRegExp:
		k->units = copyUnits(p, &t->pattern);
		k->length = t->pattern.length;
		k->name = W_JSIntern(p->arena, t->regexpFlags, strlen(t->regexpFlags));
		break;
	default:
		break;
	}
}

static void next(Parser *p)
{
	p->prevEnd = p->tok.end;
	take(p, W_JSNextToken(&p->lexer, W_JSGoalDiv));
}

/* the current token read again on another goal: a "/" as a regular expression, a "}" as a template's rest */
static void rescan(Parser *p, W_JSGoal goal)
{
	p->lexer.pos = p->tok.start;
	p->lexer.line = p->tok.line;
	p->lexer.column = p->tok.column;
	p->lexer.sawNewline = p->tok.newlineBefore;
	take(p, W_JSNextToken(&p->lexer, goal));
}

/* the token after the current one, what the lexer was left as it was */
typedef struct {
	W_JSTokenType type;
	W_JSPunctuator punct;
	const char *name;
	unsigned flags;
	int newlineBefore;
} Peek;

static Peek peek(Parser *p)
{
	size_t pos = p->lexer.pos;
	int line = p->lexer.line, column = p->lexer.column, saw = p->lexer.sawNewline;
	const W_JSToken *t = W_JSNextToken(&p->lexer, W_JSGoalDiv);
	Peek k;

	k.type = t->type;
	k.punct = t->punctuator;
	k.flags = t->flags;
	k.newlineBefore = t->newlineBefore;
	k.name = t->type == W_JSTokenIdentifier ? W_JSIntern(p->arena, t->name, strlen(t->name)) : NULL;
	p->lexer.pos = pos;
	p->lexer.line = line;
	p->lexer.column = column;
	p->lexer.sawNewline = saw;
	return k;
}

static int isPunct(const Parser *p, W_JSPunctuator punct)
{
	return p->tok.type == W_JSTokenPunctuator && p->tok.punct == punct;
}

static int eat(Parser *p, W_JSPunctuator punct)
{
	if (!isPunct(p, punct))
		return 0;
	next(p);
	return 1;
}

/* "expected ..." kept in the arena: the error outlives the parser, and parsers may run in threads */
static void failExpected(Parser *p, const char *what)
{
	char message[64];

	snprintf(message, sizeof(message), "expected %s", what);
	failTok(p, W_JSIntern(p->arena, message, strlen(message)));
}

static void expect(Parser *p, W_JSPunctuator punct)
{
	if (!eat(p, punct))
		failExpected(p, W_JSPunctuatorText(punct));
}

/* a word as a keyword: written as it is, without escapes */
static int isWord(const Parser *p, int word)
{
	return p->tok.type == W_JSTokenIdentifier && p->tok.name == p->words[word] && !(p->tok.flags & W_JS_ESCAPED);
}

static int peekIsWord(const Parser *p, const Peek *k, int word)
{
	return k->type == W_JSTokenIdentifier && k->name == p->words[word] && !(k->flags & W_JS_ESCAPED);
}

static int eatWord(Parser *p, int word)
{
	if (!isWord(p, word))
		return 0;
	next(p);
	return 1;
}

static void expectWord(Parser *p, int word)
{
	if (!eatWord(p, word))
		failExpected(p, wordTexts[word]);
}

/* 12.10: a ";", or one inserted before a "}", at the end, or after a line terminator */
static void semicolon(Parser *p)
{
	if (eat(p, W_JSPunctSemicolon))
		return;
	if (isPunct(p, W_JSPunctRightBrace) || p->tok.type == W_JSTokenEnd || p->tok.newlineBefore)
		return;
	failTok(p, "unexpected token");
}

/* ---- nodes ---- */

static Mark mark(const Parser *p)
{
	Mark m = { p->tok.start, p->tok.line, p->tok.column };

	return m;
}

static W_JSNode *node(Parser *p, W_JSNodeKind kind, Mark m)
{
	W_JSNode *n = W_JSArenaAlloc(p->arena, sizeof(W_JSNode));

	n->kind = (unsigned short)kind;
	n->start = m.start;
	n->line = m.line;
	n->column = m.column;
	n->end = m.start;
	return n;
}

static W_JSNode *finish(Parser *p, W_JSNode *n)
{
	n->end = p->prevEnd > n->start ? p->prevEnd : n->start;
	return n;
}

static Mark markOf(const W_JSNode *n)
{
	Mark m = { n->start, n->line, n->column };

	return m;
}

/* a list being made: its first node and where the next one goes */
typedef struct {
	W_JSNode *first, **tail;
} List;

static void listInit(List *l)
{
	l->first = NULL;
	l->tail = &l->first;
}

static void listAdd(List *l, W_JSNode *n)
{
	*l->tail = n;
	l->tail = &n->next;
}

/* ---- identifiers and words (12.7.2, 13.1) ---- */

static int isReserved(const Parser *p, const char *name)
{
	for (int w = W_await; w <= W_yield; w++)
		if (name == p->words[w] && w != W_await && w != W_yield)
			return 1;
	return 0;
}

static int isStrictReserved(const Parser *p, const char *name)
{
	for (int w = W_let; w <= W_public; w++)
		if (name == p->words[w])
			return 1;
	return name == p->words[W_yield];
}

/*
 * Whether a name may be an IdentifierReference, BindingIdentifier or
 * LabelIdentifier here (13.1.1): not a reserved word, not one in strict
 * code, yield and await as the context says. binding: eval and arguments
 * may not be bound in strict code.
 */
static void checkIdentifier(Parser *p, const char *name, Mark m, int binding)
{
	if (isReserved(p, name))
		failMark(p, m, "a reserved word as an identifier");
	if (p->ctx.strict && isStrictReserved(p, name))
		failMark(p, m, "a reserved word of strict mode as an identifier");
	if (name == p->words[W_yield] && (p->ctx.yield || p->ctx.strict))
		failMark(p, m, "yield as an identifier");
	if (name == p->words[W_await] && (p->ctx.await || p->module || p->ctx.staticBlock))
		failMark(p, m, "await as an identifier");
	if (binding && p->ctx.strict && (name == p->words[W_eval] || name == p->words[W_arguments]))
		failMark(p, m, "eval or arguments bound in strict mode");
	if (name == p->words[W_arguments] && p->ctx.noArguments)
		failMark(p, m, "arguments in a class field or static block");
}

/* an identifier token as a node, checked */
static W_JSNode *identifier(Parser *p, int binding)
{
	W_JSNode *n;
	Mark m = mark(p);

	if (p->tok.type != W_JSTokenIdentifier)
		failTok(p, "expected an identifier");
	checkIdentifier(p, p->tok.name, m, binding);
	n = node(p, W_JSNodeIdentifier, m);
	n->name = p->tok.name;
	next(p);
	return finish(p, n);
}

/* an IdentifierName, reserved or not: a property's, a label's after the checks */
static W_JSNode *identifierName(Parser *p)
{
	W_JSNode *n;

	if (p->tok.type != W_JSTokenIdentifier)
		failTok(p, "expected a name");
	n = node(p, W_JSNodeIdentifier, mark(p));
	n->name = p->tok.name;
	next(p);
	return finish(p, n);
}

/* whether the current token may begin an identifier reference here: an identifier that is no reserved word */
static int atIdentifier(const Parser *p)
{
	const char *name = p->tok.name;

	if (p->tok.type != W_JSTokenIdentifier || isReserved(p, name))
		return 0;
	if (name == p->words[W_yield] && (p->ctx.yield || p->ctx.strict))
		return 0;
	if (name == p->words[W_await] && (p->ctx.await || p->module))
		return 0;
	return 1;
}

/* ---- forward ---- */

static W_JSNode *parseAssignment(Parser *p, int in);
static W_JSNode *parseExpression(Parser *p, int in);
static W_JSNode *parseStatement(Parser *p);
static W_JSNode *parseStatementListItem(Parser *p);
static W_JSNode *parseFunction(Parser *p, Mark m, unsigned flags, int declaration, int defaultExport);
static W_JSNode *parseClass(Parser *p, int declaration, int defaultExport);
static W_JSNode *parseBindingTarget(Parser *p);
static W_JSNode *parseLeftHandSide(Parser *p);
static W_JSNode *parseTemplate(Parser *p, int tagged);

/* ---- the pending errors of the cover grammars ---- */

static void pend(Parser *p, Mark m, const char *message)
{
	if (!p->cover.set) {
		p->cover.set = 1;
		p->cover.where = m;
		p->cover.message = message;
	}
}

static void reportPending(Parser *p)
{
	if (p->cover.set)
		failMark(p, p->cover.where, p->cover.message);
}

/* an expression whatever it holds: a pending error is one now */
static W_JSNode *parseAssignmentChecked(Parser *p, int in)
{
	Pending saved = p->cover;
	W_JSNode *n;

	p->cover.set = 0;
	n = parseAssignment(p, in);
	reportPending(p);
	p->cover = saved;
	return n;
}

static W_JSNode *parseExpressionChecked(Parser *p, int in)
{
	Pending saved = p->cover;
	W_JSNode *n;

	p->cover.set = 0;
	n = parseExpression(p, in);
	reportPending(p);
	p->cover = saved;
	return n;
}

/* ---- patterns from expressions (13.15.5, 15.3.1: the cover grammars read again) ---- */

static int isLiteralPattern(const W_JSNode *n)
{
	return (n->kind == W_JSNodeObjectExpression || n->kind == W_JSNodeArrayExpression) && !(n->flags & W_JS_PARENTHESIZED);
}

/* an identifier or a property access that a value may be put in: what = and ++ take (13.15.1, AssignmentTargetType) */
static void checkSimpleTarget(Parser *p, const W_JSNode *n)
{
	if (n->kind == W_JSNodeIdentifier) {
		if (p->ctx.strict && (n->name == p->words[W_eval] || n->name == p->words[W_arguments]))
			failNode(p, n, "eval or arguments assigned in strict mode");
		return;
	}
	if (n->kind == W_JSNodeMemberExpression)
		return;
	failNode(p, n, "invalid assignment target");
}

static W_JSNode *toPattern(Parser *p, W_JSNode *n, int binding);

/* a Property or SpreadElement of an object literal as one of an ObjectPattern */
static void toPropertyPattern(Parser *p, W_JSNode *prop, int binding, int last)
{
	if (prop->kind == W_JSNodeSpreadElement || prop->kind == W_JSNodeRestElement) {
		if (!last || prop->op)
			failNode(p, prop, "a rest element that is not last");
		prop->kind = W_JSNodeRestElement;
		/* the rest of an object pattern is an identifier when bound, a simple target when assigned */
		if (binding) {
			if (prop->a->kind != W_JSNodeIdentifier || (prop->a->flags & W_JS_PARENTHESIZED))
				failNode(p, prop->a, "invalid rest element");
			checkIdentifier(p, prop->a->name, markOf(prop->a), 1);
		} else {
			if (isLiteralPattern(prop->a))
				failNode(p, prop->a, "invalid rest element");
			checkSimpleTarget(p, prop->a);
		}
		return;
	}
	if (prop->op != W_JSPropInit || (prop->flags & W_JS_METHOD))
		failNode(p, prop, "a method in a pattern");
	if (prop->flags & W_JS_SHORTHAND) {
		/* a, or a = default: the cover's initializer is the default now */
		W_JSNode *target = prop->b->kind == W_JSNodeAssignmentPattern ? prop->b->a : prop->b;

		if (prop->b->kind == W_JSNodeAssignmentPattern)
			prop->b->op = 0;

		checkIdentifier(p, target->name, markOf(target), 1);
		if (!binding && p->ctx.strict && (target->name == p->words[W_eval] || target->name == p->words[W_arguments]))
			failNode(p, target, "eval or arguments assigned in strict mode");
		return;
	}
	prop->b = toPattern(p, prop->b, binding);
}

/*
 * An expression read as a pattern: a binding one (arrow parameters) or an
 * assignment one (the left of =, of for-in and for-of). Its nodes become
 * those of patterns in place.
 */
static W_JSNode *toPattern(Parser *p, W_JSNode *n, int binding)
{
	switch (n->kind) {
	case W_JSNodeIdentifier:
		if (binding && (n->flags & W_JS_PARENTHESIZED))
			failNode(p, n, "a parenthesized binding");
		checkIdentifier(p, n->name, markOf(n), 1);
		if (!binding)
			checkSimpleTarget(p, n);
		return n;
	case W_JSNodeMemberExpression:
		if (binding)
			failNode(p, n, "invalid binding");
		if (n->flags & W_JS_OPTIONAL)
			failNode(p, n, "an optional chain as an assignment target");
		return n;
	case W_JSNodeArrayExpression:
	case W_JSNodeArrayPattern:
		if (n->flags & W_JS_PARENTHESIZED)
			failNode(p, n, "a parenthesized pattern");
		n->kind = W_JSNodeArrayPattern;
		for (W_JSNode *e = n->a; e; e = e->next) {
			W_JSNode *converted;

			if (e->kind == W_JSNodeElision)
				continue;
			if (e->kind == W_JSNodeSpreadElement || e->kind == W_JSNodeRestElement) {
				if (e->next || e->op)
					failNode(p, e, "a rest element that is not last");
				if (e->a->kind == W_JSNodeAssignmentExpression || e->a->kind == W_JSNodeAssignmentPattern)
					failNode(p, e, "a rest element with a default");
				e->kind = W_JSNodeRestElement;
				e->a = toPattern(p, e->a, binding);
				continue;
			}
			converted = toPattern(p, e, binding);
			/* in place: the list keeps its order */
			if (converted != e) {
				W_JSNode *after = e->next;

				*e = *converted;
				e->next = after;
			}
		}
		return n;
	case W_JSNodeObjectExpression:
	case W_JSNodeObjectPattern:
		if (n->flags & W_JS_PARENTHESIZED)
			failNode(p, n, "a parenthesized pattern");
		n->kind = W_JSNodeObjectPattern;
		for (W_JSNode *prop = n->a; prop; prop = prop->next)
			toPropertyPattern(p, prop, binding, prop->next == NULL);
		return n;
	case W_JSNodeAssignmentExpression:
		if (n->op != W_JSPunctAssign || (n->flags & W_JS_PARENTHESIZED))
			failNode(p, n, "invalid destructuring target");
		n->kind = W_JSNodeAssignmentPattern;
		n->op = 0;
		/* the target was read as one already when it was assigned to; a binding reads it again */
		if (binding)
			n->a = toPattern(p, n->a, 1);
		return n;
	case W_JSNodeAssignmentPattern:
		n->a = toPattern(p, n->a, binding);
		return n;
	case W_JSNodeRestElement:
		/* (a, ...b) => 1: the rest was read as a binding already */
		n->a = toPattern(p, n->a, binding);
		return n;
	default:
		failNode(p, n, binding ? "invalid binding" : "invalid assignment target");
		return n;
	}
}

/* ---- the names a pattern binds (8.2.1, BoundNames) ---- */

typedef struct {
	const char **names;
	int count, capacity;
} Names;

static void boundNames(Parser *p, const W_JSNode *n, Names *out)
{
	if (n == NULL)
		return;
	switch (n->kind) {
	case W_JSNodeIdentifier:
		if (out->count == out->capacity) {
			const char **grown = W_JSArenaAlloc(p->arena, sizeof(char *) * (size_t)(out->capacity * 2 + 8));

			if (out->count)
				memcpy(grown, out->names, sizeof(char *) * (size_t)out->count);
			out->names = grown;
			out->capacity = out->capacity * 2 + 8;
		}
		out->names[out->count++] = n->name;
		break;
	case W_JSNodeArrayPattern:
		for (const W_JSNode *e = n->a; e; e = e->next)
			boundNames(p, e, out);
		break;
	case W_JSNodeObjectPattern:
		for (const W_JSNode *e = n->a; e; e = e->next)
			boundNames(p, e->kind == W_JSNodeProperty ? e->b : e, out);
		break;
	case W_JSNodeAssignmentPattern:
	case W_JSNodeRestElement:
		boundNames(p, n->a, out);
		break;
	default:
		break;
	}
}

/* ---- literals and primary expressions (13.2) ---- */

static void checkLegacyOctal(Parser *p)
{
	if (p->ctx.strict && (p->tok.flags & (W_JS_LEGACY_OCTAL | W_JS_NON_OCTAL_ESCAPE)))
		failTok(p, "a legacy octal literal or escape in strict mode");
}

static W_JSNode *literal(Parser *p)
{
	W_JSNode *n = NULL;
	Mark m = mark(p);

	switch (p->tok.type) {
	case W_JSTokenNumber:
		checkLegacyOctal(p);
		n = node(p, W_JSNodeNumberLiteral, m);
		n->number = p->tok.number;
		break;
	case W_JSTokenBigInt:
		n = node(p, W_JSNodeBigIntLiteral, m);
		n->name = p->tok.name;
		n->op = (unsigned short)p->tok.radix;
		break;
	case W_JSTokenString:
		checkLegacyOctal(p);
		n = node(p, W_JSNodeStringLiteral, m);
		n->units = p->tok.units;
		n->length = p->tok.length;
		n->flags = p->tok.flags & W_JS_ESCAPED;
		break;
	default:
		failTok(p, "expected a literal");
	}
	next(p);
	return finish(p, n);
}

/* PropertyName (13.2.5): a name, a string, a number, [computed]; ClassElementName adds #private */
static W_JSNode *propertyName(Parser *p, unsigned *flags, int allowPrivate)
{
	if (p->tok.type == W_JSTokenIdentifier)
		return identifierName(p);
	if (p->tok.type == W_JSTokenString || p->tok.type == W_JSTokenNumber || p->tok.type == W_JSTokenBigInt)
		return literal(p);
	if (p->tok.type == W_JSTokenPrivateName && allowPrivate) {
		W_JSNode *n = node(p, W_JSNodePrivateIdentifier, mark(p));

		if (p->tok.name == p->words[W_constructor])
			failTok(p, "#constructor");
		n->name = p->tok.name;
		next(p);
		return finish(p, n);
	}
	if (eat(p, W_JSPunctLeftBracket)) {
		W_JSNode *key = parseAssignmentChecked(p, 1);

		expect(p, W_JSPunctRightBracket);
		*flags |= W_JS_COMPUTED;
		return key;
	}
	failTok(p, "expected a property name");
	return NULL;
}

/* whether a key is the name given, not computed: an identifier or a string of it (PropName) */
static int keyIs(const Parser *p, const W_JSNode *key, unsigned flags, int word)
{
	const char *w = p->words[word];
	size_t n = strlen(w);

	if (flags & W_JS_COMPUTED)
		return 0;
	if (key->kind == W_JSNodeIdentifier)
		return key->name == w;
	if (key->kind == W_JSNodeStringLiteral && key->length == n) {
		for (size_t i = 0; i < n; i++)
			if (key->units[i] != (unsigned char)w[i])
				return 0;
		return 1;
	}
	return 0;
}

/* ---- functions (15.1 to 15.8) ---- */

static void checkParameters(Parser *p, W_JSNode *fn, int allowDuplicates, Mark nameMark)
{
	Names names = { 0 };

	for (W_JSNode *param = fn->b; param; param = param->next)
		boundNames(p, param, &names);
	for (int i = 0; i < names.count; i++) {
		if (p->ctx.strict && (names.names[i] == p->words[W_eval] || names.names[i] == p->words[W_arguments]))
			failMark(p, nameMark, "eval or arguments as a parameter in strict mode");
		if (p->ctx.strict && isStrictReserved(p, names.names[i]))
			failMark(p, nameMark, "a reserved word of strict mode as a parameter");
		if (!allowDuplicates || p->ctx.strict)
			for (int j = 0; j < i; j++)
				if (names.names[i] == names.names[j])
					failMark(p, nameMark, "a parameter named twice");
	}
}

/* FormalParameters: a list of binding elements, a rest one last; *simple when all are identifiers */
static W_JSNode *parseParameters(Parser *p, int *simple)
{
	List l;

	listInit(&l);
	*simple = 1;
	expect(p, W_JSPunctLeftParen);
	p->ctx.inParameters = 1;
	while (!isPunct(p, W_JSPunctRightParen)) {
		Mark m = mark(p);
		W_JSNode *param;

		if (eat(p, W_JSPunctEllipsis)) {
			param = node(p, W_JSNodeRestElement, m);
			param->a = parseBindingTarget(p);
			finish(p, param);
			*simple = 0;
			listAdd(&l, param);
			if (!isPunct(p, W_JSPunctRightParen))
				failTok(p, "a rest parameter that is not last");
			break;
		}
		param = parseBindingTarget(p);
		if (param->kind != W_JSNodeIdentifier)
			*simple = 0;
		if (isPunct(p, W_JSPunctAssign)) {
			W_JSNode *withDefault = node(p, W_JSNodeAssignmentPattern, m);

			next(p);
			withDefault->a = param;
			withDefault->b = parseAssignmentChecked(p, 1);
			param = finish(p, withDefault);
			*simple = 0;
		}
		listAdd(&l, param);
		if (!eat(p, W_JSPunctComma))
			break;
	}
	expect(p, W_JSPunctRightParen);
	p->ctx.inParameters = 0;
	return l.first;
}

/* "use strict" written as it is (11.2.1: the exact code units, no escapes or line continuations) */
static int isUseStrict(const W_JSNode *s)
{
	static const char text[] = "use strict";
	const W_JSNode *e = s->a;

	if (s->kind != W_JSNodeExpressionStatement || e->kind != W_JSNodeStringLiteral || (e->flags & W_JS_ESCAPED)
	    || (e->flags & W_JS_PARENTHESIZED) || e->length != sizeof(text) - 1)
		return 0;
	for (size_t i = 0; i < e->length; i++)
		if (e->units[i] != (unsigned char)text[i])
			return 0;
	return 1;
}

/*
 * A directive prologue then the statements, up to end (a "}" or the end of
 * the source). "use strict" makes what follows strict, and what was in
 * the prologue before it must have been strict code too (no legacy
 * octal). *useStrict when the prologue has it.
 */
static W_JSNode *parseBody(Parser *p, W_JSTokenType endType, int *useStrict)
{
	List l;
	int prologue = 1;
	Mark octal = { 0, 0, 0 };
	int sawOctal = 0;

	listInit(&l);
	*useStrict = 0;
	while (!(endType == W_JSTokenEnd ? p->tok.type == W_JSTokenEnd : isPunct(p, W_JSPunctRightBrace))) {
		W_JSNode *s;

		if (prologue && p->tok.type == W_JSTokenString) {
			if (!sawOctal && (p->tok.flags & (W_JS_LEGACY_OCTAL | W_JS_NON_OCTAL_ESCAPE))) {
				sawOctal = 1;
				octal = mark(p);
			}
		} else {
			prologue = 0;
		}
		s = parseStatementListItem(p);
		if (prologue) {
			if (s->kind == W_JSNodeExpressionStatement && s->a->kind == W_JSNodeStringLiteral
			    && !(s->a->flags & W_JS_PARENTHESIZED)) {
				if (isUseStrict(s)) {
					s->name = "use strict";
					*useStrict = 1;
					if (sawOctal)
						failMark(p, octal, "a legacy octal escape before \"use strict\"");
					p->ctx.strict = 1;
				}
			} else {
				prologue = 0;
			}
		}
		listAdd(&l, s);
	}
	return l.first;
}

/*
 * The parameters and body of a function, method or accessor, in a context
 * of its own: flags its W_JS_ASYNC and W_JS_GENERATOR, method what super
 * and new.target may be.
 */
static void parseFunctionRest(Parser *p, W_JSNode *fn, Mark nameMark, int method, int derivedConstructor,
			      int allowDuplicates)
{
	Context outer = p->ctx;
	int simple, useStrict;
	Label *labels = NULL;

	p->ctx.yield = (fn->flags & W_JS_GENERATOR) != 0;
	p->ctx.await = (fn->flags & W_JS_ASYNC) != 0;
	p->ctx.inFunction = 1;
	p->ctx.newTarget = 1;
	p->ctx.superProperty = method || (fn->flags & W_JS_METHOD) ? 1 : 0;
	p->ctx.superCall = derivedConstructor;
	p->ctx.noArguments = 0;
	p->ctx.staticBlock = 0;
	p->ctx.iteration = p->ctx.breakable = 0;
	p->ctx.labels = labels;
	fn->b = parseParameters(p, &simple);
	if (simple)
		fn->flags |= W_JS_SIMPLE_PARAMS;
	expect(p, W_JSPunctLeftBrace);
	fn->c = parseBody(p, W_JSTokenPunctuator, &useStrict);
	expect(p, W_JSPunctRightBrace);
	if (useStrict && !simple)
		failMark(p, markOf(fn), "\"use strict\" in a function with parameters that are not simple");
	if (p->ctx.strict)
		fn->flags |= W_JS_STRICT;
	/* the name and parameters as the body's strictness says (15.2.1) */
	if (fn->a && p->ctx.strict && !outer.strict) {
		if (fn->a->name == p->words[W_eval] || fn->a->name == p->words[W_arguments])
			failNode(p, fn->a, "eval or arguments as the name of a strict function");
		if (isStrictReserved(p, fn->a->name))
			failNode(p, fn->a, "a reserved word of strict mode as a function name");
	}
	checkParameters(p, fn, allowDuplicates && simple, nameMark);
	finish(p, fn);
	p->ctx = outer;
}

/*
 * function, function*, async function, async function* (15.2, 15.5, 15.6,
 * 15.8), at the word function: a declaration or an expression. The name
 * of an expression is bound in its own context (its yield and await).
 */
static W_JSNode *parseFunction(Parser *p, Mark m, unsigned flags, int declaration, int defaultExport)
{
	W_JSNode *fn = node(p, declaration ? W_JSNodeFunctionDeclaration : W_JSNodeFunctionExpression, m);
	Mark nameMark;

	expectWord(p, W_function);
	if (eat(p, W_JSPunctStar))
		flags |= W_JS_GENERATOR;
	fn->flags = flags;
	nameMark = mark(p);
	if (p->tok.type == W_JSTokenIdentifier && !isPunct(p, W_JSPunctLeftParen)) {
		Context outer = p->ctx;

		/* an expression's own name: yield and await are its own generator's and async's */
		if (!declaration) {
			p->ctx.yield = (flags & W_JS_GENERATOR) != 0;
			p->ctx.await = (flags & W_JS_ASYNC) != 0;
		}
		fn->a = identifier(p, 1);
		p->ctx = outer;
	} else if (declaration && !defaultExport) {
		failTok(p, "a function declaration without a name");
	}
	parseFunctionRest(p, fn, nameMark, 0, 0, 1);
	return fn;
}

/* an arrow's body after =>, its parameters given (15.3, 15.9) */
static W_JSNode *parseArrowBody(Parser *p, W_JSNode *arrow, int in)
{
	Context outer = p->ctx;
	Mark m = markOf(arrow);
	int simple = 1;

	for (W_JSNode *param = arrow->b; param; param = param->next)
		if (param->kind != W_JSNodeIdentifier)
			simple = 0;
	if (simple)
		arrow->flags |= W_JS_SIMPLE_PARAMS;
	if (p->tok.newlineBefore)
		failTok(p, "a line terminator before =>");
	expect(p, W_JSPunctArrow);
	/* an arrow keeps this, super, new.target and arguments of where it is; yield is not its */
	p->ctx.yield = 0;
	p->ctx.await = (arrow->flags & W_JS_ASYNC) != 0;
	p->ctx.inFunction = 1;
	/* a function boundary: the await a static block forbids is not the arrow's */
	p->ctx.staticBlock = 0;
	p->ctx.inParameters = 0;
	p->ctx.iteration = p->ctx.breakable = 0;
	p->ctx.labels = NULL;
	if (isPunct(p, W_JSPunctLeftBrace)) {
		int useStrict;

		next(p);
		arrow->c = parseBody(p, W_JSTokenPunctuator, &useStrict);
		expect(p, W_JSPunctRightBrace);
		if (useStrict && !simple)
			failMark(p, m, "\"use strict\" in a function with parameters that are not simple");
	} else {
		arrow->flags |= W_JS_EXPRESSION_BODY;
		arrow->c = parseAssignmentChecked(p, in);
	}
	if (p->ctx.strict)
		arrow->flags |= W_JS_STRICT;
	checkParameters(p, arrow, 0, m);
	finish(p, arrow);
	p->ctx = outer;
	return arrow;
}

/* the expressions of a cover read as the parameters of an arrow */
static W_JSNode *arrowFromCover(Parser *p, Mark m, W_JSNode *items, unsigned flags, int in)
{
	W_JSNode *arrow = node(p, W_JSNodeArrowFunction, m);
	Context outer = p->ctx;

	arrow->flags = flags;
	/* async arrow parameters: await is the arrow's */
	if (flags & W_JS_ASYNC)
		p->ctx.await = 1;
	for (W_JSNode *item = items; item; item = item->next) {
		W_JSNode *after = item->next, *converted = toPattern(p, item, 1);

		if (converted != item) {
			*item = *converted;
			item->next = after;
		}
	}
	p->ctx = outer;
	arrow->b = items;
	return parseArrowBody(p, arrow, in);
}

/* ---- classes (15.7) ---- */

static void declarePrivate(Parser *p, const char *name, int kind, int isStatic, Mark m)
{
	ClassScope *scope = p->classes;

	for (PrivateName *d = scope->declared; d; d = d->next)
		if (d->name == name) {
			/* a getter and a setter may share a name, both static or neither (15.7.1) */
			if (((d->kind == 1 && kind == 2) || (d->kind == 2 && kind == 1)) && d->isStatic == isStatic) {
				d->kind = 3;
				return;
			}
			failMark(p, m, "a private name declared twice");
		}
	{
		PrivateName *d = W_JSArenaAlloc(p->arena, sizeof(PrivateName));

		d->name = name;
		d->kind = kind;
		d->isStatic = isStatic;
		d->where = m;
		d->next = scope->declared;
		scope->declared = d;
	}
}

static void usePrivate(Parser *p, const char *name, Mark m)
{
	PrivateName *u;

	if (p->classes == NULL)
		failMark(p, m, "a private name outside a class");
	u = W_JSArenaAlloc(p->arena, sizeof(PrivateName));
	u->name = name;
	u->where = m;
	u->next = p->classes->used;
	p->classes->used = u;
}

/* at a class's end: its names used are declared in it, or go on to the class around (AllPrivateIdentifiersValid) */
static void closeClassScope(Parser *p)
{
	ClassScope *scope = p->classes;

	p->classes = scope->outer;
	for (PrivateName *u = scope->used, *next; u; u = next) {
		int found = 0;

		next = u->next;
		for (PrivateName *d = scope->declared; d && !found; d = d->next)
			found = d->name == u->name;
		if (found)
			continue;
		if (p->classes == NULL)
			failMark(p, u->where, "a private name no class declares");
		u->next = p->classes->used;
		p->classes->used = u;
	}
}

/* a field's initializer or a static block: a function of its own, with this, super.x and new.target */
static void enterClassCode(Parser *p, Context *outer, int staticBlock)
{
	*outer = p->ctx;
	p->ctx.yield = 0;
	p->ctx.await = staticBlock;
	p->ctx.inFunction = 0;
	p->ctx.superProperty = 1;
	p->ctx.superCall = 0;
	p->ctx.newTarget = 1;
	p->ctx.noArguments = 1;
	p->ctx.staticBlock = staticBlock;
	p->ctx.iteration = p->ctx.breakable = 0;
	p->ctx.labels = NULL;
}

static W_JSNode *parseClassElement(Parser *p, int derived, int *sawConstructor)
{
	Mark m = mark(p);
	unsigned flags = 0, fnFlags = 0;
	int kind = W_JSMethodMethod;
	W_JSNode *key = NULL, *element;
	Peek k;

	/* static, then static { block } */
	if (isWord(p, W_static)) {
		k = peek(p);
		if (k.type == W_JSTokenPunctuator && k.punct == W_JSPunctLeftBrace) {
			Context outer;

			next(p);
			next(p);
			element = node(p, W_JSNodeStaticBlock, m);
			enterClassCode(p, &outer, 1);
			{
				List l;

				listInit(&l);
				while (!isPunct(p, W_JSPunctRightBrace))
					listAdd(&l, parseStatementListItem(p));
				element->a = l.first;
			}
			p->ctx = outer;
			expect(p, W_JSPunctRightBrace);
			return finish(p, element);
		}
		if (!(k.type == W_JSTokenPunctuator && (k.punct == W_JSPunctLeftParen || k.punct == W_JSPunctAssign
							|| k.punct == W_JSPunctSemicolon || k.punct == W_JSPunctRightBrace))) {
			next(p);
			flags |= W_JS_STATIC;
		}
	}
	/* async, get, set: words before a name, not the name itself */
	if (isWord(p, W_async)) {
		k = peek(p);
		if (!k.newlineBefore && !(k.type == W_JSTokenPunctuator && (k.punct == W_JSPunctLeftParen
					      || k.punct == W_JSPunctAssign || k.punct == W_JSPunctSemicolon
					      || k.punct == W_JSPunctRightBrace))) {
			next(p);
			fnFlags |= W_JS_ASYNC;
		}
	}
	if (eat(p, W_JSPunctStar))
		fnFlags |= W_JS_GENERATOR;
	if (!fnFlags && (isWord(p, W_get) || isWord(p, W_set))) {
		int setter = isWord(p, W_set);

		k = peek(p);
		if (!(k.type == W_JSTokenPunctuator && (k.punct == W_JSPunctLeftParen || k.punct == W_JSPunctAssign
							|| k.punct == W_JSPunctSemicolon || k.punct == W_JSPunctRightBrace))
		    && k.type != W_JSTokenEnd) {
			next(p);
			kind = setter ? W_JSMethodSet : W_JSMethodGet;
		}
	}
	key = propertyName(p, &flags, 1);
	if (key->kind == W_JSNodePrivateIdentifier)
		declarePrivate(p, key->name, isPunct(p, W_JSPunctLeftParen) && kind != W_JSMethodMethod ? (kind == W_JSMethodGet ? 1 : 2) : 0,
			       (flags & W_JS_STATIC) != 0, markOf(key));
	if (isPunct(p, W_JSPunctLeftParen)) {
		W_JSNode *fn = node(p, W_JSNodeFunctionExpression, mark(p));
		int isConstructor = !(flags & W_JS_STATIC) && keyIs(p, key, flags, W_constructor);
		Context outer = p->ctx;

		element = node(p, W_JSNodeMethodDefinition, m);
		if (isConstructor) {
			if (kind != W_JSMethodMethod || fnFlags)
				failNode(p, key, "a constructor that is an accessor, a generator or async");
			if (*sawConstructor)
				failNode(p, key, "a class with two constructors");
			*sawConstructor = 1;
			kind = W_JSMethodConstructor;
		}
		if ((flags & W_JS_STATIC) && keyIs(p, key, flags, W_prototype))
			failNode(p, key, "a static method named prototype");
		fn->flags = fnFlags | W_JS_METHOD;
		p->ctx.strict = 1;
		parseFunctionRest(p, fn, mark(p), 1, isConstructor && derived, 0);
		p->ctx = outer;
		if (kind == W_JSMethodGet && fn->b)
			failNode(p, fn, "a getter with parameters");
		if (kind == W_JSMethodSet && (fn->b == NULL || fn->b->next || fn->b->kind == W_JSNodeRestElement))
			failNode(p, fn, "a setter without exactly one parameter");
		element->a = key;
		element->b = fn;
		element->op = (unsigned short)kind;
		element->flags = flags;
		return finish(p, element);
	}
	if (fnFlags || kind != W_JSMethodMethod)
		failTok(p, "expected (");
	/* a field (15.7.1: not named constructor; a static one not prototype either) */
	if (keyIs(p, key, flags, W_constructor))
		failNode(p, key, "a field named constructor");
	if ((flags & W_JS_STATIC) && keyIs(p, key, flags, W_prototype))
		failNode(p, key, "a static field named prototype");
	element = node(p, W_JSNodePropertyDefinition, m);
	element->a = key;
	element->flags = flags;
	if (eat(p, W_JSPunctAssign)) {
		Context outer;

		enterClassCode(p, &outer, 0);
		element->b = parseAssignmentChecked(p, 1);
		p->ctx = outer;
	}
	semicolon(p);
	return finish(p, element);
}

/* class, at the word class: a declaration or an expression; its code strict (11.2.2) */
static W_JSNode *parseClass(Parser *p, int declaration, int defaultExport)
{
	W_JSNode *cls = node(p, declaration ? W_JSNodeClassDeclaration : W_JSNodeClassExpression, mark(p));
	Context outer = p->ctx;
	ClassScope scope = { NULL, NULL, p->classes };
	int sawConstructor = 0;
	List l;

	expectWord(p, W_class);
	p->ctx.strict = 1;
	if (p->tok.type == W_JSTokenIdentifier && !isWord(p, W_extends))
		cls->a = identifier(p, 1);
	else if (declaration && !defaultExport)
		failTok(p, "a class declaration without a name");
	if (eatWord(p, W_extends))
		cls->b = parseLeftHandSide(p);
	expect(p, W_JSPunctLeftBrace);
	p->classes = &scope;
	listInit(&l);
	while (!eat(p, W_JSPunctRightBrace)) {
		if (eat(p, W_JSPunctSemicolon))
			continue;
		listAdd(&l, parseClassElement(p, cls->b != NULL, &sawConstructor));
	}
	cls->c = l.first;
	closeClassScope(p);
	p->ctx = outer;
	return finish(p, cls);
}

/* ---- primary expressions ---- */

static W_JSNode *parseArrayLiteral(Parser *p)
{
	W_JSNode *array = node(p, W_JSNodeArrayExpression, mark(p));
	List l;

	listInit(&l);
	expect(p, W_JSPunctLeftBracket);
	while (!eat(p, W_JSPunctRightBracket)) {
		W_JSNode *element;

		if (isPunct(p, W_JSPunctComma)) {
			element = finish(p, node(p, W_JSNodeElision, mark(p)));
			next(p);
			listAdd(&l, element);
			continue;
		}
		if (isPunct(p, W_JSPunctEllipsis)) {
			element = node(p, W_JSNodeSpreadElement, mark(p));
			next(p);
			element->a = parseAssignment(p, 1);
			finish(p, element);
		} else {
			element = parseAssignment(p, 1);
		}
		listAdd(&l, element);
		if (!isPunct(p, W_JSPunctRightBracket)) {
			expect(p, W_JSPunctComma);
			/* a comma after a spread: it cannot be a rest element then */
			if (element->kind == W_JSNodeSpreadElement)
				element->op = 1;
		}
	}
	array->a = l.first;
	return finish(p, array);
}

static W_JSNode *parseObjectLiteral(Parser *p)
{
	W_JSNode *object = node(p, W_JSNodeObjectExpression, mark(p));
	int sawProto = 0;
	List l;

	listInit(&l);
	expect(p, W_JSPunctLeftBrace);
	while (!eat(p, W_JSPunctRightBrace)) {
		Mark m = mark(p);
		W_JSNode *prop;
		unsigned flags = 0, fnFlags = 0;
		int kind = W_JSPropInit;
		Peek k;

		if (eat(p, W_JSPunctEllipsis)) {
			prop = node(p, W_JSNodeSpreadElement, m);
			prop->a = parseAssignment(p, 1);
			listAdd(&l, finish(p, prop));
			if (!isPunct(p, W_JSPunctRightBrace)) {
				expect(p, W_JSPunctComma);
				prop->op = 1;
			}
			continue;
		}
		prop = node(p, W_JSNodeProperty, m);
		k = peek(p);
		if (isWord(p, W_async) && !k.newlineBefore
		    && !(k.type == W_JSTokenPunctuator && (k.punct == W_JSPunctLeftParen || k.punct == W_JSPunctColon
						       || k.punct == W_JSPunctComma || k.punct == W_JSPunctRightBrace
						       || k.punct == W_JSPunctAssign))) {
			next(p);
			fnFlags |= W_JS_ASYNC;
		}
		if (eat(p, W_JSPunctStar))
			fnFlags |= W_JS_GENERATOR;
		if (!fnFlags && (isWord(p, W_get) || isWord(p, W_set))) {
			k = peek(p);
			if (!(k.type == W_JSTokenPunctuator && (k.punct == W_JSPunctLeftParen || k.punct == W_JSPunctColon
								|| k.punct == W_JSPunctComma || k.punct == W_JSPunctRightBrace
								|| k.punct == W_JSPunctAssign))) {
				kind = isWord(p, W_get) ? W_JSPropGet : W_JSPropSet;
				next(p);
			}
		}
		{
			int shorthandable = p->tok.type == W_JSTokenIdentifier && !fnFlags && kind == W_JSPropInit;
			Tok keyTok = p->tok;

			prop->a = propertyName(p, &flags, 0);
			if (isPunct(p, W_JSPunctLeftParen)) {
				/* a method, getter or setter */
				W_JSNode *fn = node(p, W_JSNodeFunctionExpression, mark(p));

				fn->flags = fnFlags | W_JS_METHOD;
				parseFunctionRest(p, fn, mark(p), 1, 0, 0);
				if (kind == W_JSPropGet && fn->b)
					failNode(p, fn, "a getter with parameters");
				if (kind == W_JSPropSet && (fn->b == NULL || fn->b->next || fn->b->kind == W_JSNodeRestElement))
					failNode(p, fn, "a setter without exactly one parameter");
				prop->b = fn;
				prop->op = (unsigned short)kind;
				if (kind == W_JSPropInit)
					flags |= W_JS_METHOD;
			} else if (fnFlags || kind != W_JSPropInit) {
				failTok(p, "expected (");
			} else if (eat(p, W_JSPunctColon)) {
				prop->b = parseAssignment(p, 1);
				/* __proto__: twice is an error of the literal, not of a pattern (B.3.1) */
				if (keyIs(p, prop->a, flags, W___proto__)) {
					if (sawProto)
						pend(p, m, "__proto__ twice in an object literal");
					sawProto = 1;
				}
			} else if (shorthandable) {
				/* a, or the cover's a = 1 that only a pattern may hold */
				W_JSNode *ref = node(p, W_JSNodeIdentifier, m);

				if (keyTok.flags & W_JS_ESCAPED && isReserved(p, keyTok.name))
					failMark(p, m, "an escaped reserved word");
				checkIdentifier(p, keyTok.name, m, 0);
				ref->name = keyTok.name;
				finish(p, ref);
				flags |= W_JS_SHORTHAND;
				if (isPunct(p, W_JSPunctAssign)) {
					W_JSNode *withDefault = node(p, W_JSNodeAssignmentPattern, m);

					pend(p, mark(p), "an initializer in an object literal");
					next(p);
					withDefault->a = ref;
					withDefault->b = parseAssignmentChecked(p, 1);
					ref = finish(p, withDefault);
				}
				prop->b = ref;
			} else {
				failTok(p, "expected :");
			}
		}
		prop->flags = flags;
		listAdd(&l, finish(p, prop));
		if (!isPunct(p, W_JSPunctRightBrace))
			expect(p, W_JSPunctComma);
	}
	object->a = l.first;
	return finish(p, object);
}

/* a template from its first token: the elements, the expressions between them (13.2.8); tagged ones may have
 * elements with no cooked value */
static W_JSNode *parseTemplate(Parser *p, int tagged)
{
	W_JSNode *t = node(p, W_JSNodeTemplateLiteral, mark(p));
	List quasis, expressions;

	listInit(&quasis);
	listInit(&expressions);
	for (;;) {
		W_JSNode *element = node(p, W_JSNodeTemplateElement, mark(p));
		W_JSTemplatePart part = p->tok.part;

		if (p->tok.type != W_JSTokenTemplate)
			failTok(p, "expected a template");
		if (p->tok.flags & W_JS_COOKED_INVALID) {
			if (!tagged)
				failTok(p, "an invalid escape in a template");
			element->flags |= W_JS_TEMPLATE_INVALID;
		} else {
			element->units = p->tok.units;
			element->length = p->tok.length;
		}
		element->raw = p->tok.raw;
		element->rawLength = p->tok.rawLength;
		next(p);
		listAdd(&quasis, finish(p, element));
		if (part == W_JSTemplateWhole || part == W_JSTemplateTail)
			break;
		listAdd(&expressions, parseExpressionChecked(p, 1));
		if (!isPunct(p, W_JSPunctRightBrace))
			failTok(p, "expected } after a substitution");
		rescan(p, W_JSGoalTemplateTail);
	}
	t->a = quasis.first;
	t->b = expressions.first;
	return finish(p, t);
}

/* (...): a parenthesized expression, or the parameters of an arrow (13.2.10, CoverParenthesizedExpressionAndArrowParameterList) */
static W_JSNode *parseParenthesized(Parser *p, int in)
{
	Mark m = mark(p);
	Pending saved = p->cover;
	int count = p->yieldAwaitCount, trailing = 0, rest = 0;
	List l;
	W_JSNode *result;

	p->cover.set = 0;
	listInit(&l);
	expect(p, W_JSPunctLeftParen);
	while (!isPunct(p, W_JSPunctRightParen)) {
		if (isPunct(p, W_JSPunctEllipsis)) {
			W_JSNode *r = node(p, W_JSNodeRestElement, mark(p));

			next(p);
			r->a = parseBindingTarget(p);
			listAdd(&l, finish(p, r));
			rest = 1;
			break;
		}
		listAdd(&l, parseAssignment(p, 1));
		if (!eat(p, W_JSPunctComma))
			break;
		trailing = isPunct(p, W_JSPunctRightParen);
	}
	expect(p, W_JSPunctRightParen);
	if (isPunct(p, W_JSPunctArrow) && !p->tok.newlineBefore) {
		if (p->yieldAwaitCount != count)
			failMark(p, m, "yield or await in the parameters of an arrow");
		p->cover = saved;
		return arrowFromCover(p, m, l.first, 0, in);
	}
	if (l.first == NULL || trailing || rest)
		failMark(p, m, "an arrow's parameters without =>");
	reportPending(p);
	p->cover = saved;
	if (l.first->next == NULL) {
		result = l.first;
	} else {
		result = node(p, W_JSNodeSequenceExpression, markOf(l.first));
		result->a = l.first;
		finish(p, result);
		/* the parentheses around it are not the sequence's: it ends at the last expression */
		{
			W_JSNode *last = l.first;

			while (last->next)
				last = last->next;
			result->end = last->end;
		}
	}
	result->flags |= W_JS_PARENTHESIZED;
	return result;
}

/* arguments: ( a, ...b, ) */
static W_JSNode *parseArguments(Parser *p)
{
	List l;

	listInit(&l);
	expect(p, W_JSPunctLeftParen);
	while (!isPunct(p, W_JSPunctRightParen)) {
		W_JSNode *arg;

		if (isPunct(p, W_JSPunctEllipsis)) {
			arg = node(p, W_JSNodeSpreadElement, mark(p));
			next(p);
			arg->a = parseAssignment(p, 1);
			finish(p, arg);
		} else {
			arg = parseAssignment(p, 1);
		}
		listAdd(&l, arg);
		if (!eat(p, W_JSPunctComma))
			break;
	}
	expect(p, W_JSPunctRightParen);
	return l.first;
}

static W_JSNode *parsePrimary(Parser *p, int in)
{
	Mark m = mark(p);
	W_JSNode *n;

	switch (p->tok.type) {
	case W_JSTokenNumber:
	case W_JSTokenString:
	case W_JSTokenBigInt:
		return literal(p);
	case W_JSTokenTemplate:
		return parseTemplate(p, 0);
	case W_JSTokenRegExp:
		n = node(p, W_JSNodeRegExpLiteral, m);
		n->units = p->tok.units;
		n->length = p->tok.length;
		n->name = p->tok.name;
		next(p);
		return finish(p, n);
	case W_JSTokenPrivateName: {
		/* #x in o (13.10) */
		const char *name = p->tok.name;

		next(p);
		if (!isWord(p, W_in) || !in)
			failMark(p, m, "a private name not before in");
		usePrivate(p, name, m);
		n = node(p, W_JSNodePrivateIdentifier, m);
		n->name = name;
		return finish(p, n);
	}
	case W_JSTokenPunctuator:
		switch (p->tok.punct) {
		case W_JSPunctLeftParen:
			return parseParenthesized(p, in);
		case W_JSPunctLeftBracket:
			return parseArrayLiteral(p);
		case W_JSPunctLeftBrace:
			return parseObjectLiteral(p);
		case W_JSPunctSlash:
		case W_JSPunctSlashAssign:
			rescan(p, W_JSGoalRegExp);
			return parsePrimary(p, in);
		default:
			failTok(p, "unexpected token");
		}
		break;
	case W_JSTokenIdentifier:
		break;
	default:
		failTok(p, "unexpected end of the source");
	}
	/* the words that begin expressions */
	if (p->tok.flags & W_JS_ESCAPED && (isReserved(p, p->tok.name) || (p->ctx.strict && isStrictReserved(p, p->tok.name))))
		failTok(p, "an escaped reserved word");
	if (isWord(p, W_this)) {
		next(p);
		return finish(p, node(p, W_JSNodeThisExpression, m));
	}
	if (isWord(p, W_null) || isWord(p, W_true) || isWord(p, W_false)) {
		W_JSNodeKind kind = isWord(p, W_null) ? W_JSNodeNullLiteral : isWord(p, W_true) ? W_JSNodeTrueLiteral
		    : W_JSNodeFalseLiteral;

		next(p);
		return finish(p, node(p, kind, m));
	}
	if (isWord(p, W_function))
		return parseFunction(p, m, 0, 0, 0);
	if (isWord(p, W_class))
		return parseClass(p, 0, 0);
	if (isWord(p, W_async)) {
		Peek k = peek(p);

		if (!k.newlineBefore && peekIsWord(p, &k, W_function)) {
			next(p);
			return parseFunction(p, m, W_JS_ASYNC, 0, 0);
		}
		if (!k.newlineBefore && k.type == W_JSTokenIdentifier) {
			/* async x => ... */
			W_JSNode *arrow = node(p, W_JSNodeArrowFunction, m), *param;
			Context outer = p->ctx;

			next(p);
			p->ctx.await = 1;
			param = identifier(p, 1);
			p->ctx = outer;
			arrow->flags = W_JS_ASYNC;
			arrow->b = param;
			if (!isPunct(p, W_JSPunctArrow))
				failTok(p, "expected =>");
			return parseArrowBody(p, arrow, in);
		}
		if (!k.newlineBefore && k.type == W_JSTokenPunctuator && k.punct == W_JSPunctLeftParen) {
			/* async ( ... ): a call, or the parameters of an async arrow (CoverCallExpressionAndAsyncArrowHead) */
			W_JSNode *callee = identifier(p, 0), *call;
			Pending saved = p->cover;
			int count = p->yieldAwaitCount;

			p->cover.set = 0;
			call = node(p, W_JSNodeCallExpression, m);
			call->a = callee;
			call->b = parseArguments(p);
			if (isPunct(p, W_JSPunctArrow) && !p->tok.newlineBefore) {
				if (p->yieldAwaitCount != count)
					failMark(p, m, "yield or await in the parameters of an arrow");
				for (W_JSNode *arg = call->b; arg; arg = arg->next) {
					Names names = { 0 };

					if (arg->kind == W_JSNodeSpreadElement) {
						if (arg->next || arg->op)
							failNode(p, arg, "a rest parameter that is not last");
						if (arg->a->kind == W_JSNodeAssignmentExpression)
							failNode(p, arg->a, "a rest parameter with a default");
						arg->kind = W_JSNodeRestElement;
						arg->a = toPattern(p, arg->a, 1);
						boundNames(p, arg->a, &names);
					} else {
						W_JSNode *after = arg->next, *converted = toPattern(p, arg, 1);

						if (converted != arg) {
							*arg = *converted;
							arg->next = after;
						}
						boundNames(p, arg, &names);
					}
					for (int i = 0; i < names.count; i++)
						if (names.names[i] == p->words[W_await])
							failNode(p, arg, "await as a parameter of an async arrow");
				}
				p->cover = saved;
				{
					W_JSNode *arrow = node(p, W_JSNodeArrowFunction, m);

					arrow->flags = W_JS_ASYNC;
					arrow->b = call->b;
					return parseArrowBody(p, arrow, in);
				}
			}
			reportPending(p);
			p->cover = saved;
			return finish(p, call);
		}
	}
	if (isWord(p, W_new) || isWord(p, W_super) || isWord(p, W_import))
		return parseLeftHandSide(p);
	if (isWord(p, W_let) && p->ctx.strict)
		failTok(p, "let as an identifier in strict mode");
	n = identifier(p, 0);
	/* x => ... */
	if (isPunct(p, W_JSPunctArrow) && !p->tok.newlineBefore) {
		W_JSNode *arrow = node(p, W_JSNodeArrowFunction, m);

		checkIdentifier(p, n->name, m, 1);
		arrow->b = n;
		return parseArrowBody(p, arrow, in);
	}
	return n;
}

/* ---- left-hand side expressions (13.3) ---- */

static int bareArrow(const W_JSNode *n)
{
	return n->kind == W_JSNodeArrowFunction && !(n->flags & W_JS_PARENTHESIZED);
}

/* .name, .#private, [expression] after an object */
static W_JSNode *member(Parser *p, W_JSNode *object, int computed, unsigned optional)
{
	W_JSNode *n = node(p, W_JSNodeMemberExpression, markOf(object));

	n->a = object;
	n->flags = optional;
	if (computed) {
		n->b = parseExpressionChecked(p, 1);
		n->flags |= W_JS_COMPUTED;
		expect(p, W_JSPunctRightBracket);
	} else if (p->tok.type == W_JSTokenPrivateName) {
		W_JSNode *name = node(p, W_JSNodePrivateIdentifier, mark(p));

		name->name = p->tok.name;
		usePrivate(p, name->name, mark(p));
		next(p);
		n->b = finish(p, name);
		if (object->kind == W_JSNodeSuper)
			failNode(p, n->b, "super.#private");
	} else {
		n->b = identifierName(p);
	}
	return finish(p, n);
}

/*
 * The calls and property accesses after a primary expression or a new,
 * optional chains among them (13.3). calls: whether calls may come (not
 * in the callee of a new).
 */
static W_JSNode *parseCallTail(Parser *p, W_JSNode *n, int calls)
{
	int chain = 0;

	for (;;) {
		if (bareArrow(n))
			return n;
		if (eat(p, W_JSPunctDot)) {
			n = member(p, n, 0, 0);
		} else if (eat(p, W_JSPunctLeftBracket)) {
			n = member(p, n, 1, 0);
		} else if (p->tok.type == W_JSTokenTemplate) {
			W_JSNode *tagged = node(p, W_JSNodeTaggedTemplate, markOf(n));

			if (chain)
				failTok(p, "a tagged template in an optional chain");
			tagged->a = n;
			tagged->b = parseTemplate(p, 1);
			n = finish(p, tagged);
		} else if (calls && isPunct(p, W_JSPunctQuestionDot)) {
			next(p);
			chain = 1;
			if (isPunct(p, W_JSPunctLeftParen)) {
				W_JSNode *call = node(p, W_JSNodeCallExpression, markOf(n));

				call->a = n;
				call->flags = W_JS_OPTIONAL;
				call->b = parseArguments(p);
				n = finish(p, call);
			} else if (eat(p, W_JSPunctLeftBracket)) {
				n = member(p, n, 1, W_JS_OPTIONAL);
			} else if (p->tok.type == W_JSTokenTemplate) {
				failTok(p, "a tagged template in an optional chain");
			} else {
				n = member(p, n, 0, W_JS_OPTIONAL);
			}
		} else if (calls && isPunct(p, W_JSPunctLeftParen)) {
			W_JSNode *call = node(p, W_JSNodeCallExpression, markOf(n));

			call->a = n;
			call->b = parseArguments(p);
			n = finish(p, call);
		} else {
			break;
		}
	}
	if (chain) {
		W_JSNode *wrapped = node(p, W_JSNodeChainExpression, markOf(n));

		wrapped->a = n;
		wrapped->end = n->end;
		return wrapped;
	}
	return n;
}

/* new X(args), new X, new.target */
static W_JSNode *parseNew(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *n, *callee = NULL;

	expectWord(p, W_new);
	if (eat(p, W_JSPunctDot)) {
		if (!(p->tok.type == W_JSTokenIdentifier && p->tok.name == p->words[W_target]) || (p->tok.flags & W_JS_ESCAPED))
			failTok(p, "expected new.target");
		if (!p->ctx.newTarget)
			failMark(p, m, "new.target outside a function");
		next(p);
		n = node(p, W_JSNodeMetaProperty, m);
		n->name = "new.target";
		return finish(p, n);
	}
	if (isWord(p, W_new))
		callee = parseNew(p);
	else if (isWord(p, W_import))
		failTok(p, "new import(...)");
	else
		callee = parsePrimary(p, 1);
	if (bareArrow(callee))
		failNode(p, callee, "new of an arrow function");
	callee = parseCallTail(p, callee, 0);
	if (isPunct(p, W_JSPunctQuestionDot))
		failTok(p, "an optional chain in new");
	n = node(p, W_JSNodeNewExpression, m);
	n->a = callee;
	if (isPunct(p, W_JSPunctLeftParen))
		n->b = parseArguments(p);
	return finish(p, n);
}

static W_JSNode *parseLeftHandSide(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *n;

	enter(p);
	if (isWord(p, W_new)) {
		n = parseNew(p);
	} else if (isWord(p, W_super)) {
		next(p);
		n = finish(p, node(p, W_JSNodeSuper, m));
		if (isPunct(p, W_JSPunctLeftParen)) {
			if (!p->ctx.superCall)
				failMark(p, m, "super() outside a derived constructor");
		} else if (isPunct(p, W_JSPunctDot) || isPunct(p, W_JSPunctLeftBracket)) {
			if (!p->ctx.superProperty)
				failMark(p, m, "super outside a method");
		} else {
			failMark(p, m, "super without a call or a property");
		}
	} else if (isWord(p, W_import)) {
		next(p);
		if (eat(p, W_JSPunctDot)) {
			if (!(p->tok.type == W_JSTokenIdentifier && p->tok.name == p->words[W_meta]) || (p->tok.flags & W_JS_ESCAPED))
				failTok(p, "expected import.meta");
			if (!p->module)
				failMark(p, m, "import.meta outside a module");
			next(p);
			n = node(p, W_JSNodeMetaProperty, m);
			n->name = "import.meta";
			finish(p, n);
		} else {
			/* import(specifier, options) (13.3.10) */
			n = node(p, W_JSNodeImportExpression, m);
			expect(p, W_JSPunctLeftParen);
			n->a = parseAssignmentChecked(p, 1);
			if (eat(p, W_JSPunctComma) && !isPunct(p, W_JSPunctRightParen)) {
				n->b = parseAssignmentChecked(p, 1);
				eat(p, W_JSPunctComma);
			}
			expect(p, W_JSPunctRightParen);
			finish(p, n);
		}
	} else {
		n = parsePrimary(p, 1);
	}
	n = parseCallTail(p, n, 1);
	leave(p);
	return n;
}

/* ---- operators (13.4 to 13.14) ---- */

static W_JSNode *parseUnary(Parser *p);

static W_JSNode *parseUpdate(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *n;

	if (isPunct(p, W_JSPunctPlusPlus) || isPunct(p, W_JSPunctMinusMinus)) {
		W_JSPunctuator op = p->tok.punct;

		next(p);
		n = node(p, W_JSNodeUpdateExpression, m);
		n->op = (unsigned short)op;
		n->flags = W_JS_PREFIX;
		n->a = parseUnary(p);
		if (n->a->kind == W_JSNodeChainExpression)
			failNode(p, n->a, "an optional chain as an update target");
		checkSimpleTarget(p, n->a);
		return finish(p, n);
	}
	n = parseLeftHandSide(p);
	if (bareArrow(n))
		return n;
	/* no line terminator before a postfix ++ or -- (12.10) */
	if ((isPunct(p, W_JSPunctPlusPlus) || isPunct(p, W_JSPunctMinusMinus)) && !p->tok.newlineBefore) {
		W_JSNode *update = node(p, W_JSNodeUpdateExpression, markOf(n));

		if (n->kind == W_JSNodeChainExpression)
			failNode(p, n, "an optional chain as an update target");
		checkSimpleTarget(p, n);
		update->op = (unsigned short)p->tok.punct;
		update->a = n;
		next(p);
		return finish(p, update);
	}
	return n;
}

static W_JSNode *parseUnary(Parser *p)
{
	Mark m = mark(p);
	int op = -1;
	W_JSNode *n;

	enter(p);
	if (p->tok.type == W_JSTokenPunctuator) {
		switch (p->tok.punct) {
		case W_JSPunctPlus: case W_JSPunctMinus: case W_JSPunctTilde: case W_JSPunctBang:
			op = p->tok.punct;
			break;
		default:
			break;
		}
	} else if (isWord(p, W_typeof)) {
		op = W_JSOpTypeof;
	} else if (isWord(p, W_void)) {
		op = W_JSOpVoid;
	} else if (isWord(p, W_delete)) {
		op = W_JSOpDelete;
	} else if (isWord(p, W_await) && (p->ctx.await || p->ctx.staticBlock)) {
		/* await (15.8), at the top of a module too */
		if (p->ctx.inParameters)
			failTok(p, "await in parameters");
		if (p->ctx.staticBlock)
			failTok(p, "await in a static block");
		next(p);
		n = node(p, W_JSNodeAwaitExpression, m);
		n->a = parseUnary(p);
		p->yieldAwaitCount++;
		leave(p);
		return finish(p, n);
	}
	if (op < 0) {
		n = parseUpdate(p);
		leave(p);
		return n;
	}
	next(p);
	n = node(p, W_JSNodeUnaryExpression, m);
	n->op = (unsigned short)op;
	n->a = parseUnary(p);
	if (op == W_JSOpDelete) {
		const W_JSNode *target = n->a;

		if (p->ctx.strict && target->kind == W_JSNodeIdentifier)
			failNode(p, n, "delete of an identifier in strict mode");
		/* delete this.#x, delete a?.#x (13.5.1.1) */
		while (target->kind == W_JSNodeChainExpression)
			target = target->a;
		if (target->kind == W_JSNodeMemberExpression && target->b->kind == W_JSNodePrivateIdentifier)
			failNode(p, n, "delete of a private name");
	}
	leave(p);
	return finish(p, n);
}

/* the precedence of a binary operator here (0: none), its node kind */
static int binaryPrecedence(const Parser *p, int in, int *op, W_JSNodeKind *kind)
{
	*kind = W_JSNodeBinaryExpression;
	if (p->tok.type == W_JSTokenIdentifier) {
		if (isWord(p, W_instanceof)) {
			*op = W_JSOpInstanceof;
			return 10;
		}
		if (isWord(p, W_in) && in) {
			*op = W_JSOpIn;
			return 10;
		}
		return 0;
	}
	if (p->tok.type != W_JSTokenPunctuator)
		return 0;
	*op = p->tok.punct;
	switch (p->tok.punct) {
	case W_JSPunctQuestionQuestion: *kind = W_JSNodeLogicalExpression; return 1;
	case W_JSPunctOrOr: *kind = W_JSNodeLogicalExpression; return 2;
	case W_JSPunctAndAnd: *kind = W_JSNodeLogicalExpression; return 3;
	case W_JSPunctBar: return 4;
	case W_JSPunctCaret: return 5;
	case W_JSPunctAmpersand: return 6;
	case W_JSPunctEqual: case W_JSPunctNotEqual: case W_JSPunctStrictEqual: case W_JSPunctStrictNotEqual: return 7;
	case W_JSPunctLess: case W_JSPunctGreater: case W_JSPunctLessEqual: case W_JSPunctGreaterEqual: return 10;
	case W_JSPunctShiftLeft: case W_JSPunctShiftRight: case W_JSPunctShiftRightUnsigned: return 11;
	case W_JSPunctPlus: case W_JSPunctMinus: return 12;
	case W_JSPunctStar: case W_JSPunctSlash: case W_JSPunctPercent: return 13;
	case W_JSPunctStarStar: return 14;
	default: return 0;
	}
}

/*
 * The binary operators by precedence climbing; ** to the right, and no
 * unary expression on its left (13.6); ?? not mixed with && or ||
 * without parentheses (13.13).
 */
static W_JSNode *parseBinary(Parser *p, int minPrecedence, int in)
{
	W_JSNode *left;
	int op, precedence;
	W_JSNodeKind kind;

	left = parseUnary(p);
	if (bareArrow(left))
		return left;
	while ((precedence = binaryPrecedence(p, in, &op, &kind)) >= minPrecedence && precedence > 0) {
		W_JSNode *n = node(p, kind, markOf(left)), *right;

		if (op == W_JSPunctStarStar && left->kind == W_JSNodeUnaryExpression && !(left->flags & W_JS_PARENTHESIZED))
			failTok(p, "a unary expression before ** without parentheses");
		if (op == W_JSPunctStarStar && left->kind == W_JSNodeAwaitExpression && !(left->flags & W_JS_PARENTHESIZED))
			failTok(p, "await before ** without parentheses");
		if (left->kind == W_JSNodePrivateIdentifier && op != W_JSOpIn)
			failNode(p, left, "a private name not before in");
		next(p);
		right = parseBinary(p, op == W_JSPunctStarStar ? precedence : precedence + 1, in);
		if (right->kind == W_JSNodePrivateIdentifier)
			failNode(p, right, "a private name not before in");
		if (kind == W_JSNodeLogicalExpression) {
			/* ?? with && or ||, either side, not parenthesized */
			int nullish = op == W_JSPunctQuestionQuestion;
			const W_JSNode *sides[2] = { left, right };

			for (int i = 0; i < 2; i++)
				if (sides[i]->kind == W_JSNodeLogicalExpression && !(sides[i]->flags & W_JS_PARENTHESIZED)
				    && (sides[i]->op == W_JSPunctQuestionQuestion) != nullish)
					failNode(p, sides[i], "?? mixed with && or || without parentheses");
		}
		n->op = (unsigned short)op;
		n->a = left;
		n->b = right;
		left = finish(p, n);
	}
	if (left->kind == W_JSNodePrivateIdentifier)
		failNode(p, left, "a private name not before in");
	return left;
}

static W_JSNode *parseConditional(Parser *p, int in)
{
	W_JSNode *test = parseBinary(p, 1, in), *n;

	if (bareArrow(test) || !isPunct(p, W_JSPunctQuestion))
		return test;
	next(p);
	n = node(p, W_JSNodeConditionalExpression, markOf(test));
	n->a = test;
	n->b = parseAssignmentChecked(p, 1);
	expect(p, W_JSPunctColon);
	n->c = parseAssignmentChecked(p, in);
	return finish(p, n);
}

static int isAssignmentOperator(W_JSPunctuator punct)
{
	switch (punct) {
	case W_JSPunctAssign: case W_JSPunctPlusAssign: case W_JSPunctMinusAssign: case W_JSPunctStarAssign:
	case W_JSPunctPercentAssign: case W_JSPunctStarStarAssign: case W_JSPunctShiftLeftAssign:
	case W_JSPunctShiftRightAssign: case W_JSPunctShiftRightUnsignedAssign: case W_JSPunctAmpersandAssign:
	case W_JSPunctBarAssign: case W_JSPunctCaretAssign: case W_JSPunctAndAndAssign: case W_JSPunctOrOrAssign:
	case W_JSPunctQuestionQuestionAssign: case W_JSPunctSlashAssign:
		return 1;
	default:
		return 0;
	}
}

static W_JSNode *parseYield(Parser *p, int in)
{
	W_JSNode *n = node(p, W_JSNodeYieldExpression, mark(p));

	if (p->ctx.inParameters)
		failTok(p, "yield in parameters");
	next(p);
	p->yieldAwaitCount++;
	/* yield, yield expression, yield* expression; nothing after a line terminator (12.10) */
	if (!p->tok.newlineBefore) {
		if (eat(p, W_JSPunctStar)) {
			n->flags |= W_JS_DELEGATE;
			n->a = parseAssignmentChecked(p, in);
		} else if (!(p->tok.type == W_JSTokenEnd
			     || (p->tok.type == W_JSTokenPunctuator
				 && (p->tok.punct == W_JSPunctRightParen || p->tok.punct == W_JSPunctRightBracket
				     || p->tok.punct == W_JSPunctRightBrace || p->tok.punct == W_JSPunctComma
				     || p->tok.punct == W_JSPunctSemicolon || p->tok.punct == W_JSPunctColon
				     || p->tok.punct == W_JSPunctQuestion || (isAssignmentOperator(p->tok.punct)
									      && p->tok.punct != W_JSPunctSlashAssign)))
			     || (isWord(p, W_in) && in))) {
			n->a = parseAssignmentChecked(p, in);
		}
	}
	return finish(p, n);
}

/* AssignmentExpression (13.15): its pending error kept when it is an object or array literal a pattern may be */
static W_JSNode *parseAssignment(Parser *p, int in)
{
	Pending saved = p->cover;
	W_JSNode *left, *n;

	enter(p);
	if (isWord(p, W_yield) && p->ctx.yield) {
		n = parseYield(p, in);
		leave(p);
		return n;
	}
	p->cover.set = 0;
	left = parseConditional(p, in);
	if (p->tok.type == W_JSTokenPunctuator && isAssignmentOperator(p->tok.punct) && !bareArrow(left)) {
		W_JSPunctuator op = p->tok.punct;

		if (op == W_JSPunctAssign && isLiteralPattern(left)) {
			left = toPattern(p, left, 0);
			p->cover.set = 0;
		} else {
			if (left->kind == W_JSNodeChainExpression)
				failNode(p, left, "an optional chain as an assignment target");
			checkSimpleTarget(p, left);
			reportPending(p);
		}
		next(p);
		n = node(p, W_JSNodeAssignmentExpression, markOf(left));
		n->op = (unsigned short)op;
		n->a = left;
		n->b = parseAssignmentChecked(p, in);
		p->cover = saved;
		leave(p);
		return finish(p, n);
	}
	if (p->cover.set) {
		if (!isLiteralPattern(left))
			reportPending(p);
		/* the outer one first: errors in order */
		if (saved.set)
			p->cover = saved;
	} else {
		p->cover = saved;
	}
	leave(p);
	return left;
}

static W_JSNode *parseExpression(Parser *p, int in)
{
	W_JSNode *first = parseAssignment(p, in), *seq;
	List l;

	if (!isPunct(p, W_JSPunctComma))
		return first;
	reportPending(p);
	seq = node(p, W_JSNodeSequenceExpression, markOf(first));
	listInit(&l);
	listAdd(&l, first);
	while (eat(p, W_JSPunctComma))
		listAdd(&l, parseAssignmentChecked(p, in));
	seq->a = l.first;
	return finish(p, seq);
}

/* ---- binding patterns (14.3.3) ---- */

static W_JSNode *parseBindingElement(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *target = parseBindingTarget(p);

	if (isPunct(p, W_JSPunctAssign)) {
		W_JSNode *n = node(p, W_JSNodeAssignmentPattern, m);

		next(p);
		n->a = target;
		n->b = parseAssignmentChecked(p, 1);
		return finish(p, n);
	}
	return target;
}

/* a BindingIdentifier or a BindingPattern */
static W_JSNode *parseBindingTarget(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *n;
	List l;

	enter(p);
	listInit(&l);
	if (eat(p, W_JSPunctLeftBracket)) {
		n = node(p, W_JSNodeArrayPattern, m);
		while (!eat(p, W_JSPunctRightBracket)) {
			if (isPunct(p, W_JSPunctComma)) {
				listAdd(&l, finish(p, node(p, W_JSNodeElision, mark(p))));
				next(p);
				continue;
			}
			if (isPunct(p, W_JSPunctEllipsis)) {
				W_JSNode *rest = node(p, W_JSNodeRestElement, mark(p));

				next(p);
				rest->a = parseBindingTarget(p);
				listAdd(&l, finish(p, rest));
				expect(p, W_JSPunctRightBracket);
				break;
			}
			listAdd(&l, parseBindingElement(p));
			if (!isPunct(p, W_JSPunctRightBracket))
				expect(p, W_JSPunctComma);
		}
		n->a = l.first;
	} else if (eat(p, W_JSPunctLeftBrace)) {
		n = node(p, W_JSNodeObjectPattern, m);
		while (!eat(p, W_JSPunctRightBrace)) {
			Mark pm = mark(p);
			W_JSNode *prop;
			unsigned flags = 0;

			if (eat(p, W_JSPunctEllipsis)) {
				prop = node(p, W_JSNodeRestElement, pm);
				prop->a = identifier(p, 1);
				listAdd(&l, finish(p, prop));
				expect(p, W_JSPunctRightBrace);
				break;
			}
			prop = node(p, W_JSNodeProperty, pm);
			if (p->tok.type == W_JSTokenIdentifier) {
				Tok keyTok = p->tok;

				prop->a = identifierName(p);
				if (eat(p, W_JSPunctColon)) {
					prop->b = parseBindingElement(p);
				} else {
					/* a, a = default: the key is the binding */
					W_JSNode *ref = node(p, W_JSNodeIdentifier, pm);

					checkIdentifier(p, keyTok.name, pm, 1);
					ref->name = keyTok.name;
					finish(p, ref);
					flags |= W_JS_SHORTHAND;
					if (isPunct(p, W_JSPunctAssign)) {
						W_JSNode *withDefault = node(p, W_JSNodeAssignmentPattern, pm);

						next(p);
						withDefault->a = ref;
						withDefault->b = parseAssignmentChecked(p, 1);
						ref = finish(p, withDefault);
					}
					prop->b = ref;
				}
			} else {
				prop->a = propertyName(p, &flags, 0);
				expect(p, W_JSPunctColon);
				prop->b = parseBindingElement(p);
			}
			prop->flags = flags;
			listAdd(&l, finish(p, prop));
			if (!isPunct(p, W_JSPunctRightBrace))
				expect(p, W_JSPunctComma);
		}
		n->a = l.first;
	} else {
		n = identifier(p, 1);
	}
	leave(p);
	return finish(p, n);
}

/* ---- declarations and statements (14) ---- */

/* var, let or const declarators; in: [In]; forHead: in a for, where in and of may follow and initializers wait */
static W_JSNode *parseVariableDeclaration(Parser *p, int kind, int in, int forHead)
{
	W_JSNode *decl = node(p, W_JSNodeVariableDeclaration, mark(p));
	List l;

	next(p);
	decl->op = (unsigned short)kind;
	listInit(&l);
	for (;;) {
		W_JSNode *d = node(p, W_JSNodeVariableDeclarator, mark(p));

		if (kind != W_JSVar && isWord(p, W_let))
			failTok(p, "let as a lexically bound name");
		d->a = parseBindingTarget(p);
		if (eat(p, W_JSPunctAssign))
			d->b = parseAssignmentChecked(p, in);
		else if (!forHead && (kind == W_JSConst || d->a->kind != W_JSNodeIdentifier))
			failTok(p, kind == W_JSConst ? "a const without an initializer" : "a pattern without an initializer");
		listAdd(&l, finish(p, d));
		if (!eat(p, W_JSPunctComma))
			break;
	}
	decl->a = l.first;
	return finish(p, decl);
}

/* whether let here begins a lexical declaration: let followed by a name, [ or { (14.3.1, and the lookahead of 14.5) */
static int letDeclaration(Parser *p)
{
	Peek k;

	if (!isWord(p, W_let))
		return 0;
	k = peek(p);
	if (k.type == W_JSTokenPunctuator)
		return k.punct == W_JSPunctLeftBracket || k.punct == W_JSPunctLeftBrace;
	return k.type == W_JSTokenIdentifier && !isReserved(p, k.name);
}

static W_JSNode *parseBlock(Parser *p)
{
	W_JSNode *block = node(p, W_JSNodeBlockStatement, mark(p));
	List l;

	listInit(&l);
	expect(p, W_JSPunctLeftBrace);
	while (!eat(p, W_JSPunctRightBrace))
		listAdd(&l, parseStatementListItem(p));
	block->a = l.first;
	return finish(p, block);
}

/* the body of an if, a loop, a label: a statement; in sloppy code an if's may be a plain function (B.3.3) */
static W_JSNode *parseSubStatement(Parser *p, int ifBody)
{
	if (isWord(p, W_function)) {
		Mark m = mark(p);
		Peek k = peek(p);

		if (p->ctx.strict || !ifBody || (k.type == W_JSTokenPunctuator && k.punct == W_JSPunctStar))
			failTok(p, "a function declaration as the body of a statement");
		return parseFunction(p, m, 0, 1, 0);
	}
	if (isWord(p, W_class) || isWord(p, W_const) || (isWord(p, W_let) && (peek(p).type == W_JSTokenPunctuator && peek(p).punct == W_JSPunctLeftBracket)))
		failTok(p, "a declaration as the body of a statement");
	if (isWord(p, W_let) && letDeclaration(p) && !peek(p).newlineBefore)
		failTok(p, "a declaration as the body of a statement");
	if (isWord(p, W_async)) {
		Peek k = peek(p);

		if (!k.newlineBefore && peekIsWord(p, &k, W_function))
			failTok(p, "a declaration as the body of a statement");
	}
	return parseStatement(p);
}

/* the body of a loop: continue and break may name it, and a function is not one */
static W_JSNode *parseLoopBody(Parser *p)
{
	Context outer = p->ctx;
	W_JSNode *body;

	p->ctx.iteration = p->ctx.breakable = 1;
	/* the labels right before the loop label an iteration */
	body = parseSubStatement(p, 0);
	p->ctx.iteration = outer.iteration;
	p->ctx.breakable = outer.breakable;
	return body;
}

/* the labels that end at this loop: continue may name them */
static void markIteration(Parser *p, Label *upTo)
{
	for (Label *l = p->ctx.labels; l && l != upTo; l = l->next)
		l->iteration = 1;
}

static W_JSNode *parseFor(Parser *p, Label *pendingLabels)
{
	Mark m = mark(p);
	W_JSNode *init = NULL, *n;
	int isAwait = 0, kind = -1;

	expectWord(p, W_for);
	if (isWord(p, W_await)) {
		if (!p->ctx.await || p->ctx.staticBlock)
			failTok(p, "for await outside an async function");
		next(p);
		isAwait = 1;
	}
	expect(p, W_JSPunctLeftParen);
	markIteration(p, pendingLabels);
	if (isWord(p, W_var))
		kind = W_JSVar;
	else if (isWord(p, W_const))
		kind = W_JSConst;
	else if (letDeclaration(p))
		kind = W_JSLet;
	if (kind >= 0) {
		init = parseVariableDeclaration(p, kind, 0, 1);
	} else if (!isPunct(p, W_JSPunctSemicolon)) {
		Pending saved = p->cover;
		Peek k = peek(p);
		int startsLet = isWord(p, W_let), startsAsync = isWord(p, W_async) && peekIsWord(p, &k, W_of);

		p->cover.set = 0;
		init = parseExpression(p, 0);
		if (isWord(p, W_of) || isWord(p, W_in)) {
			int of = isWord(p, W_of);

			/* for (let of ...), for (async of ...) are not for-of (14.7.5) */
			if (of && (startsLet || (startsAsync && !isAwait && init->kind == W_JSNodeIdentifier)))
				failMark(p, markOf(init), "for (let of or for (async of");
			if (init->kind == W_JSNodeChainExpression)
				failNode(p, init, "an optional chain as an assignment target");
			init = toPattern(p, init, 0);
			p->cover.set = 0;
		} else {
			reportPending(p);
		}
		p->cover = saved;
	}
	if (init && (isWord(p, W_of) || isWord(p, W_in))) {
		int of = isWord(p, W_of);

		if (init->kind == W_JSNodeVariableDeclaration) {
			W_JSNode *d = init->a;

			if (d->next)
				failNode(p, init, "more than one binding in a for-in or for-of");
			/* B.3.5: for (var x = 1 in o), sloppy only */
			if (d->b && !(!of && kind == W_JSVar && !p->ctx.strict && d->a->kind == W_JSNodeIdentifier))
				failNode(p, d, "an initializer in a for-in or for-of");
		}
		if (!of && isAwait)
			failTok(p, "for await with in");
		next(p);
		n = node(p, of ? W_JSNodeForOfStatement : W_JSNodeForInStatement, m);
		n->a = init;
		n->b = of ? parseAssignmentChecked(p, 1) : parseExpressionChecked(p, 1);
		if (isAwait)
			n->flags |= W_JS_AWAIT;
		expect(p, W_JSPunctRightParen);
		n->c = parseLoopBody(p);
		return finish(p, n);
	}
	if (isAwait)
		failTok(p, "for await without of");
	if (init && init->kind == W_JSNodeVariableDeclaration) {
		/* the initializers the for-in check let wait */
		for (W_JSNode *d = init->a; d; d = d->next)
			if (!d->b && (kind == W_JSConst || d->a->kind != W_JSNodeIdentifier))
				failNode(p, d, kind == W_JSConst ? "a const without an initializer" : "a pattern without an initializer");
	}
	n = node(p, W_JSNodeForStatement, m);
	n->a = init;
	expect(p, W_JSPunctSemicolon);
	if (!isPunct(p, W_JSPunctSemicolon))
		n->b = parseExpressionChecked(p, 1);
	expect(p, W_JSPunctSemicolon);
	if (!isPunct(p, W_JSPunctRightParen))
		n->c = parseExpressionChecked(p, 1);
	expect(p, W_JSPunctRightParen);
	n->d = parseLoopBody(p);
	return finish(p, n);
}

static W_JSNode *parseSwitch(Parser *p)
{
	W_JSNode *n = node(p, W_JSNodeSwitchStatement, mark(p));
	Context outer = p->ctx;
	int sawDefault = 0;
	List cases;

	next(p);
	expect(p, W_JSPunctLeftParen);
	n->a = parseExpressionChecked(p, 1);
	expect(p, W_JSPunctRightParen);
	expect(p, W_JSPunctLeftBrace);
	p->ctx.breakable = 1;
	listInit(&cases);
	while (!eat(p, W_JSPunctRightBrace)) {
		W_JSNode *c = node(p, W_JSNodeSwitchCase, mark(p));
		List body;

		if (eatWord(p, W_case)) {
			c->a = parseExpressionChecked(p, 1);
		} else {
			if (sawDefault)
				failTok(p, "two defaults in a switch");
			expectWord(p, W_default);
			sawDefault = 1;
		}
		expect(p, W_JSPunctColon);
		listInit(&body);
		while (!isWord(p, W_case) && !isWord(p, W_default) && !isPunct(p, W_JSPunctRightBrace))
			listAdd(&body, parseStatementListItem(p));
		c->b = body.first;
		listAdd(&cases, finish(p, c));
	}
	p->ctx.breakable = outer.breakable;
	n->b = cases.first;
	return finish(p, n);
}

static W_JSNode *parseTry(Parser *p)
{
	W_JSNode *n = node(p, W_JSNodeTryStatement, mark(p));

	next(p);
	n->a = parseBlock(p);
	if (isWord(p, W_catch)) {
		W_JSNode *c = node(p, W_JSNodeCatchClause, mark(p));

		next(p);
		if (eat(p, W_JSPunctLeftParen)) {
			Names names = { 0 };

			c->a = parseBindingTarget(p);
			boundNames(p, c->a, &names);
			for (int i = 0; i < names.count; i++)
				for (int j = 0; j < i; j++)
					if (names.names[i] == names.names[j])
						failNode(p, c->a, "a catch parameter bound twice");
			expect(p, W_JSPunctRightParen);
		}
		c->b = parseBlock(p);
		n->b = finish(p, c);
	}
	if (eatWord(p, W_finally))
		n->c = parseBlock(p);
	if (!n->b && !n->c)
		failTok(p, "a try without catch or finally");
	return finish(p, n);
}

/* continue and break, and the label they may name */
static W_JSNode *parseJump(Parser *p, int isContinue)
{
	W_JSNode *n = node(p, isContinue ? W_JSNodeContinueStatement : W_JSNodeBreakStatement, mark(p));

	next(p);
	if (p->tok.type == W_JSTokenIdentifier && !p->tok.newlineBefore && !isReserved(p, p->tok.name)) {
		Label *l;

		checkIdentifier(p, p->tok.name, mark(p), 0);
		for (l = p->ctx.labels; l && l->name != p->tok.name; l = l->next)
			;
		if (l == NULL)
			failTok(p, "a label that is not around it");
		if (isContinue && !l->iteration)
			failTok(p, "continue to a label that is not a loop's");
		n->name = p->tok.name;
		next(p);
	} else if (isContinue ? !p->ctx.iteration : !p->ctx.breakable) {
		failMark(p, markOf(n), isContinue ? "continue outside a loop" : "break outside a loop or switch");
	}
	semicolon(p);
	return finish(p, n);
}

static W_JSNode *parseStatement(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *n;

	enter(p);
	if (p->tok.type == W_JSTokenPunctuator) {
		if (isPunct(p, W_JSPunctLeftBrace)) {
			n = parseBlock(p);
			goto done;
		}
		if (eat(p, W_JSPunctSemicolon)) {
			n = finish(p, node(p, W_JSNodeEmptyStatement, m));
			goto done;
		}
	}
	if (p->tok.type == W_JSTokenIdentifier && !(p->tok.flags & W_JS_ESCAPED)) {
		const char *w = p->tok.name;

		if (w == p->words[W_var]) {
			n = parseVariableDeclaration(p, W_JSVar, 1, 0);
			semicolon(p);
			goto done;
		}
		if (w == p->words[W_if]) {
			n = node(p, W_JSNodeIfStatement, m);
			next(p);
			expect(p, W_JSPunctLeftParen);
			n->a = parseExpressionChecked(p, 1);
			expect(p, W_JSPunctRightParen);
			n->b = parseSubStatement(p, 1);
			if (eatWord(p, W_else))
				n->c = parseSubStatement(p, 1);
			goto finished;
		}
		if (w == p->words[W_for]) {
			n = parseFor(p, NULL);
			goto done;
		}
		if (w == p->words[W_while]) {
			n = node(p, W_JSNodeWhileStatement, m);
			next(p);
			markIteration(p, NULL);
			expect(p, W_JSPunctLeftParen);
			n->a = parseExpressionChecked(p, 1);
			expect(p, W_JSPunctRightParen);
			n->b = parseLoopBody(p);
			goto finished;
		}
		if (w == p->words[W_do]) {
			n = node(p, W_JSNodeDoWhileStatement, m);
			next(p);
			markIteration(p, NULL);
			n->a = parseLoopBody(p);
			expectWord(p, W_while);
			expect(p, W_JSPunctLeftParen);
			n->b = parseExpressionChecked(p, 1);
			expect(p, W_JSPunctRightParen);
			/* a ; may always be inserted after do-while (12.10) */
			eat(p, W_JSPunctSemicolon);
			goto finished;
		}
		if (w == p->words[W_continue] || w == p->words[W_break]) {
			n = parseJump(p, w == p->words[W_continue]);
			goto done;
		}
		if (w == p->words[W_return]) {
			if (!p->ctx.inFunction)
				failTok(p, "return outside a function");
			n = node(p, W_JSNodeReturnStatement, m);
			next(p);
			if (!isPunct(p, W_JSPunctSemicolon) && !isPunct(p, W_JSPunctRightBrace) && p->tok.type != W_JSTokenEnd
			    && !p->tok.newlineBefore)
				n->a = parseExpressionChecked(p, 1);
			semicolon(p);
			goto finished;
		}
		if (w == p->words[W_with]) {
			if (p->ctx.strict)
				failTok(p, "with in strict mode");
			n = node(p, W_JSNodeWithStatement, m);
			next(p);
			expect(p, W_JSPunctLeftParen);
			n->a = parseExpressionChecked(p, 1);
			expect(p, W_JSPunctRightParen);
			n->b = parseSubStatement(p, 0);
			goto finished;
		}
		if (w == p->words[W_switch]) {
			n = parseSwitch(p);
			goto done;
		}
		if (w == p->words[W_throw]) {
			n = node(p, W_JSNodeThrowStatement, m);
			next(p);
			if (p->tok.newlineBefore)
				failTok(p, "a line terminator after throw");
			n->a = parseExpressionChecked(p, 1);
			semicolon(p);
			goto finished;
		}
		if (w == p->words[W_try]) {
			n = parseTry(p);
			goto done;
		}
		if (w == p->words[W_debugger]) {
			next(p);
			semicolon(p);
			n = finish(p, node(p, W_JSNodeDebuggerStatement, m));
			goto done;
		}
		if (w == p->words[W_function])
			failTok(p, "a function declaration where a statement is");
		if (w == p->words[W_class])
			failTok(p, "a class declaration where a statement is");
	}
	/* a label: an identifier and ":" */
	if (p->tok.type == W_JSTokenIdentifier) {
		Peek k = peek(p);

		if (k.type == W_JSTokenPunctuator && k.punct == W_JSPunctColon && atIdentifier(p)) {
			Label label;
			Context outer = p->ctx;

			checkIdentifier(p, p->tok.name, m, 0);
			for (Label *l = p->ctx.labels; l; l = l->next)
				if (l->name == p->tok.name)
					failTok(p, "a label inside a label of its name");
			label.name = p->tok.name;
			label.iteration = 0;
			label.next = p->ctx.labels;
			n = node(p, W_JSNodeLabeledStatement, m);
			n->name = p->tok.name;
			next(p);
			next(p);
			p->ctx.labels = &label;
			if (isWord(p, W_function)) {
				/* B.3.1: a labelled function, sloppy only */
				Peek after = peek(p);

				if (p->ctx.strict || (after.type == W_JSTokenPunctuator && after.punct == W_JSPunctStar))
					failTok(p, "a labelled function");
				n->a = parseFunction(p, mark(p), 0, 1, 0);
			} else if (isWord(p, W_for)) {
				n->a = parseFor(p, outer.labels);
			} else {
				n->a = parseSubStatement(p, 0);
			}
			p->ctx.labels = outer.labels;
			goto finished;
		}
	}
	/* an expression statement: not one that begins with {, function, class, let [ or async function (14.5) */
	if (isWord(p, W_let)) {
		Peek k = peek(p);

		if (k.type == W_JSTokenPunctuator && k.punct == W_JSPunctLeftBracket)
			failTok(p, "let [ where a statement is");
	}
	n = node(p, W_JSNodeExpressionStatement, m);
	n->a = parseExpressionChecked(p, 1);
	semicolon(p);
finished:
	finish(p, n);
done:
	leave(p);
	return n;
}

/* ---- modules (16.2) ---- */

/* a ModuleExportName: an identifier name, or a string that is well-formed UTF-16 (16.2.1.1) */
static W_JSNode *moduleExportName(Parser *p)
{
	if (p->tok.type == W_JSTokenString) {
		W_JSNode *s = literal(p);

		for (size_t i = 0; i < s->length; i++) {
			uint16_t u = s->units[i];

			if (u >= 0xD800 && u <= 0xDBFF && i + 1 < s->length && s->units[i + 1] >= 0xDC00 && s->units[i + 1] <= 0xDFFF)
				i++;
			else if (u >= 0xD800 && u <= 0xDFFF)
				failNode(p, s, "a lone surrogate in a module export name");
		}
		return s;
	}
	return identifierName(p);
}

/* from 'specifier', with { type: 'json' } */
static void moduleSource(Parser *p, W_JSNode *n, int sourceField)
{
	W_JSNode **source = sourceField == 'b' ? &n->b : &n->c, **attributes = sourceField == 'b' ? &n->c : &n->d;

	if (p->tok.type != W_JSTokenString)
		failTok(p, "expected a module specifier");
	*source = literal(p);
	if (isWord(p, W_with) && !p->tok.newlineBefore) {
		List l;

		next(p);
		expect(p, W_JSPunctLeftBrace);
		listInit(&l);
		while (!eat(p, W_JSPunctRightBrace)) {
			W_JSNode *a = node(p, W_JSNodeImportAttribute, mark(p));

			a->a = p->tok.type == W_JSTokenString ? literal(p) : identifierName(p);
			expect(p, W_JSPunctColon);
			if (p->tok.type != W_JSTokenString)
				failTok(p, "an import attribute that is not a string");
			a->b = literal(p);
			listAdd(&l, finish(p, a));
			if (!isPunct(p, W_JSPunctRightBrace))
				expect(p, W_JSPunctComma);
		}
		*attributes = l.first;
	}
}

static W_JSNode *parseImport(Parser *p)
{
	W_JSNode *n = node(p, W_JSNodeImportDeclaration, mark(p));
	List l;

	next(p);
	listInit(&l);
	if (p->tok.type != W_JSTokenString) {
		if (p->tok.type == W_JSTokenIdentifier) {
			W_JSNode *s = node(p, W_JSNodeImportDefaultSpecifier, mark(p));

			s->b = identifier(p, 1);
			listAdd(&l, finish(p, s));
			if (!eat(p, W_JSPunctComma))
				goto from;
		}
		if (isPunct(p, W_JSPunctStar)) {
			W_JSNode *s = node(p, W_JSNodeImportNamespaceSpecifier, mark(p));

			next(p);
			expectWord(p, W_as);
			s->b = identifier(p, 1);
			listAdd(&l, finish(p, s));
		} else {
			expect(p, W_JSPunctLeftBrace);
			while (!eat(p, W_JSPunctRightBrace)) {
				W_JSNode *s = node(p, W_JSNodeImportSpecifier, mark(p));
				int string = p->tok.type == W_JSTokenString;

				s->a = moduleExportName(p);
				if (eatWord(p, W_as)) {
					s->b = identifier(p, 1);
				} else {
					/* import { a }: a is bound, so it is an identifier that may be */
					if (string)
						failNode(p, s->a, "a string import without as");
					checkIdentifier(p, s->a->name, markOf(s->a), 1);
					s->b = s->a;
				}
				listAdd(&l, finish(p, s));
				if (!isPunct(p, W_JSPunctRightBrace))
					expect(p, W_JSPunctComma);
			}
		}
from:
		expectWord(p, W_from);
	}
	n->a = l.first;
	moduleSource(p, n, 'b');
	semicolon(p);
	return finish(p, n);
}

/* async function, no line terminator between */
static int asyncFunctionAhead(Parser *p)
{
	Peek k = peek(p);

	return !k.newlineBefore && peekIsWord(p, &k, W_function);
}


/* a name as UTF-8 interned: an identifier's, or a string's of well-formed UTF-16 */
static const char *nameText(Parser *p, const W_JSNode *n)
{
	char *text, *o;

	if (n->kind == W_JSNodeIdentifier)
		return n->name;
	o = text = W_JSArenaAlloc(p->arena, n->length * 3 + 1);
	for (size_t i = 0; i < n->length; i++) {
		unsigned c = n->units[i];

		if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n->length)
			c = 0x10000 + ((c - 0xD800) << 10) + (n->units[++i] - 0xDC00);
		if (c < 0x80) {
			*o++ = (char)c;
		} else if (c < 0x800) {
			*o++ = (char)(0xC0 | c >> 6);
			*o++ = (char)(0x80 | (c & 0x3F));
		} else if (c < 0x10000) {
			*o++ = (char)(0xE0 | c >> 12);
			*o++ = (char)(0x80 | (c >> 6 & 0x3F));
			*o++ = (char)(0x80 | (c & 0x3F));
		} else {
			*o++ = (char)(0xF0 | c >> 18);
			*o++ = (char)(0x80 | (c >> 12 & 0x3F));
			*o++ = (char)(0x80 | (c >> 6 & 0x3F));
			*o++ = (char)(0x80 | (c & 0x3F));
		}
	}
	return W_JSIntern(p->arena, text, (size_t)(o - text));
}

/* a name the module exports: twice is an error (16.2.1.1, ExportedNames) */
static void addExport(Parser *p, const char *name, const W_JSNode *where)
{
	for (int i = 0; i < p->exportCount; i++)
		if (p->exported[i] == name)
			failNode(p, where, "a name exported twice");
	if (p->exportCount == p->exportCapacity) {
		int capacity = p->exportCapacity * 2 + 16;
		const char **grown = W_JSArenaAlloc(p->arena, sizeof(char *) * (size_t)capacity);

		if (p->exportCount)
			memcpy(grown, p->exported, sizeof(char *) * (size_t)p->exportCount);
		p->exported = grown;
		p->exportCapacity = capacity;
	}
	p->exported[p->exportCount++] = name;
}

/* the names a declaration exports: those it binds */
static void addDeclarationExports(Parser *p, const W_JSNode *decl)
{
	Names names = { 0 };

	if (decl->kind == W_JSNodeVariableDeclaration) {
		for (const W_JSNode *d = decl->a; d; d = d->next)
			boundNames(p, d->a, &names);
	} else if (decl->a) {
		names.names = &decl->a->name;
		names.count = 1;
	}
	for (int i = 0; i < names.count; i++)
		addExport(p, names.names[i], decl);
}

static W_JSNode *parseExport(Parser *p)
{
	Mark m = mark(p);
	W_JSNode *n;

	next(p);
	if (eatWord(p, W_default)) {
		n = node(p, W_JSNodeExportDefaultDeclaration, m);
		addExport(p, p->words[W_default], n);
		if (isWord(p, W_function)) {
			n->a = parseFunction(p, mark(p), 0, 1, 1);
		} else if (isWord(p, W_async) && asyncFunctionAhead(p)) {
			Mark fm = mark(p);

			next(p);
			n->a = parseFunction(p, fm, W_JS_ASYNC, 1, 1);
		} else if (isWord(p, W_class)) {
			n->a = parseClass(p, 1, 1);
		} else {
			n->a = parseAssignmentChecked(p, 1);
			semicolon(p);
		}
		return finish(p, n);
	}
	if (isPunct(p, W_JSPunctStar)) {
		n = node(p, W_JSNodeExportAllDeclaration, m);
		next(p);
		if (eatWord(p, W_as)) {
			n->a = moduleExportName(p);
			addExport(p, nameText(p, n->a), n->a);
		}
		expectWord(p, W_from);
		moduleSource(p, n, 'c');
		semicolon(p);
		return finish(p, n);
	}
	n = node(p, W_JSNodeExportNamedDeclaration, m);
	if (eat(p, W_JSPunctLeftBrace)) {
		List l;
		W_JSNode *firstString = NULL;

		listInit(&l);
		while (!eat(p, W_JSPunctRightBrace)) {
			W_JSNode *s = node(p, W_JSNodeExportSpecifier, mark(p));

			s->a = moduleExportName(p);
			if (s->a->kind == W_JSNodeStringLiteral && !firstString)
				firstString = s->a;
			s->b = eatWord(p, W_as) ? moduleExportName(p) : s->a;
			addExport(p, nameText(p, s->b), s->b);
			listAdd(&l, finish(p, s));
			if (!isPunct(p, W_JSPunctRightBrace))
				expect(p, W_JSPunctComma);
		}
		n->b = l.first;
		if (isWord(p, W_from)) {
			next(p);
			moduleSource(p, n, 'c');
		} else {
			/* export { a }: local names are references, not strings or reserved words */
			if (firstString)
				failNode(p, firstString, "a string as a local export name");
			for (W_JSNode *s = n->b; s; s = s->next)
				if (isReserved(p, s->a->name) || isStrictReserved(p, s->a->name)
				    || s->a->name == p->words[W_await])
					failNode(p, s->a, "a reserved word as a local export name");
		}
		semicolon(p);
		return finish(p, n);
	}
	if (isWord(p, W_var)) {
		n->a = parseVariableDeclaration(p, W_JSVar, 1, 0);
		semicolon(p);
	} else if (isWord(p, W_const)) {
		n->a = parseVariableDeclaration(p, W_JSConst, 1, 0);
		semicolon(p);
	} else if (isWord(p, W_let)) {
		n->a = parseVariableDeclaration(p, W_JSLet, 1, 0);
		semicolon(p);
	} else if (isWord(p, W_function)) {
		n->a = parseFunction(p, mark(p), 0, 1, 0);
	} else if (isWord(p, W_async)) {
		Mark fm = mark(p);

		next(p);
		if (p->tok.newlineBefore)
			failTok(p, "a line terminator after async");
		n->a = parseFunction(p, fm, W_JS_ASYNC, 1, 0);
	} else if (isWord(p, W_class)) {
		n->a = parseClass(p, 1, 0);
	} else {
		failTok(p, "expected a declaration to export");
	}
	addDeclarationExports(p, n->a);
	return finish(p, n);
}

/* StatementListItem: a declaration or a statement */
static W_JSNode *parseStatementListItem(Parser *p)
{
	Mark m = mark(p);

	if (p->tok.type == W_JSTokenIdentifier && !(p->tok.flags & W_JS_ESCAPED)) {
		if (isWord(p, W_function))
			return parseFunction(p, m, 0, 1, 0);
		if (isWord(p, W_class))
			return parseClass(p, 1, 0);
		if (isWord(p, W_const)) {
			W_JSNode *n = parseVariableDeclaration(p, W_JSConst, 1, 0);

			semicolon(p);
			return n;
		}
		if (letDeclaration(p)) {
			W_JSNode *n = parseVariableDeclaration(p, W_JSLet, 1, 0);

			semicolon(p);
			return n;
		}
		if (isWord(p, W_async)) {
			Peek k = peek(p);

			if (!k.newlineBefore && peekIsWord(p, &k, W_function)) {
				next(p);
				return parseFunction(p, m, W_JS_ASYNC, 1, 0);
			}
		}
		if (isWord(p, W_import)) {
			Peek k = peek(p);

			if (!(k.type == W_JSTokenPunctuator && (k.punct == W_JSPunctLeftParen || k.punct == W_JSPunctDot))) {
				if (!p->module || p->ctx.inFunction || p->depth > 0)
					failTok(p, "import outside the top of a module");
				return parseImport(p);
			}
		}
		if (isWord(p, W_export)) {
			if (!p->module || p->ctx.inFunction || p->depth > 0)
				failTok(p, "export outside the top of a module");
			return parseExport(p);
		}
	}
	return parseStatement(p);
}

/* ---- the program ---- */

W_JSNode *W_JSParse(W_JSArena *arena, const char *source, size_t length, int module, W_JSSyntaxError *error)
{
	Parser *p = SX_Alloc(sizeof(Parser));
	W_JSNode *program = NULL;

	memset(p, 0, sizeof(*p));
	memset(error, 0, sizeof(*error));
	p->arena = arena;
	p->error = error;
	p->module = module;
	for (int w = 0; w < WordCount; w++)
		p->words[w] = W_JSIntern(arena, wordTexts[w], strlen(wordTexts[w]));
	W_JSInitLexer(&p->lexer, source, length, module);
	/* module code is strict, and its top may await (16.2.1) */
	p->ctx.strict = module;
	p->ctx.await = module;
	if (setjmp(p->fail) == 0) {
		Mark m;
		int useStrict;

		next(p);
		m = mark(p);
		program = node(p, W_JSNodeProgram, m);
		program->start = 0;
		program->line = program->column = 1;
		program->a = parseBody(p, W_JSTokenEnd, &useStrict);
		program->flags = (module ? W_JS_MODULE : 0) | (p->ctx.strict ? W_JS_STRICT : 0);
		program->end = length;
	} else {
		program = NULL;
	}
	W_JSFreeLexer(&p->lexer);
	SX_Free(p);
	return program;
}
