/*
 * cssgrammar.c -- the grammars of CSS values: the value definition syntax
 * read and matched
 *
 * A grammar is read once into a tree of nodes and kept (the specifications'
 * ones by their place in the tables). Matching is a search with
 * continuations: each node is matched at a position in the component
 * values, and the rest of the grammar (the continuation) asked to match
 * from where it ended; when it cannot, the next way the node matches is
 * tried. A grammar matches when some way reaches the end of the values.
 * Whitespace is left out of the values first: the grammar does not see
 * it, but for the "+" and "-" of math functions, which are read apart.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "cssgrammarP.h"
#include "csscolorP.h"

#include "webbaseP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* steps of one matching, and how deep its continuations go: past them the value is refused (a hostile file) */
#define MAX_STEPS 400000
#define MAX_DEPTH 6000
#define NAME_MAX 128

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define LAST_CODE_POINT 0x10FFFF	/* Unicode's last: a unicode-range past it is invalid (Fonts 4, 4.5) */

/* ------------------------------------------------------------------ */
/* Names                                                              */
/* ------------------------------------------------------------------ */

static int lowerASCII(int c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

/* a and the n bytes of b equal, ASCII case-insensitively */
static int sameLetters(const char *a, const char *b, size_t n)
{
	size_t i;

	for (i = 0; i < n && a[i]; i++)
		if (lowerASCII((unsigned char)a[i]) != lowerASCII((unsigned char)b[i]))
			return 0;
	return i == n && a[i] == 0;
}

static int sameName(const char *a, const char *b)
{
	return sameLetters(a, b, strlen(b));
}

/* a lowercased key against a name, ASCII case-insensitively (the order of the tables) */
static int compareLower(const char *key, const char *name)
{
	for (;; key++, name++) {
		int x = (unsigned char)*key, y = lowerASCII((unsigned char)*name);

		if (x != y || x == 0)
			return x - y;
	}
}

/* binary search of name (n bytes) in a table sorted ASCII case-insensitively */
static int findIndex(const void *table, int count, size_t size, size_t nameField, const char *name, size_t n)
{
	char key[NAME_MAX];
	int lo = 0, hi = count - 1;

	if (n >= sizeof(key))
		return -1;
	for (size_t i = 0; i < n; i++)
		key[i] = (char)lowerASCII((unsigned char)name[i]);
	key[n] = 0;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		unsigned offset = *(const unsigned *)((const char *)table + (size_t)mid * size + nameField);
		int c = compareLower(key, W_CSS_STRING(offset));

		if (c == 0)
			return mid;
		if (c < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	return -1;
}

const W_CSSPropertyDefinition *W_CSSFindProperty(const char *name, size_t n)
{
	int i = findIndex(W_CSSProperties, W_CSSPropertyCount, sizeof(W_CSSPropertyDefinition),
			  offsetof(W_CSSPropertyDefinition, name), name, n);

	return i < 0 ? NULL : &W_CSSProperties[i];
}

const W_CSSTypeDefinition *W_CSSFindType(const char *name, size_t n)
{
	int i = findIndex(W_CSSTypes, W_CSSTypeCount, sizeof(W_CSSTypeDefinition), offsetof(W_CSSTypeDefinition, name),
			  name, n);

	return i < 0 ? NULL : &W_CSSTypes[i];
}

const W_CSSTypeDefinition *W_CSSFindFunction(const char *name, size_t n)
{
	int i = findIndex(W_CSSFunctions, W_CSSFunctionCount, sizeof(W_CSSTypeDefinition),
			  offsetof(W_CSSTypeDefinition, name), name, n);

	return i < 0 ? NULL : &W_CSSFunctions[i];
}

const W_CSSDescriptorDefinition *W_CSSFindDescriptor(const char *atRule, const char *name, size_t n)
{
	for (int i = 0; i < W_CSSDescriptorCount; i++)
		if (sameName(W_CSS_STRING(W_CSSDescriptors[i].atRule), atRule)
		    && sameLetters(W_CSS_STRING(W_CSSDescriptors[i].name), name, n))
			return &W_CSSDescriptors[i];
	return NULL;
}

/* ------------------------------------------------------------------ */
/* Units (Values 4, 6 and 7; Values 5)                                */
/* ------------------------------------------------------------------ */

/* the base types of Values 4 (10.9.1), percent last */
typedef enum {
	BaseLength,
	BaseAngle,
	BaseTime,
	BaseFrequency,
	BaseResolution,
	BaseFlex,
	BasePercent,
	BaseCount,
	BaseNone = -1,
	/* dimensions of no base type of Values 4: of their own specifications */
	BaseDecibel = BaseCount,
	BaseSemitones
} Base;

static const struct {
	const char *unit;
	int base;
	double factor;			/* to the canonical unit (px, deg, s, Hz, dppx); 1 for the relative ones */
} units[] = {
	/* lengths: font-relative, viewport-percentage, container, absolute */
	{ "em", BaseLength, 1 }, { "rem", BaseLength, 1 }, { "ex", BaseLength, 1 }, { "rex", BaseLength, 1 },
	{ "cap", BaseLength, 1 }, { "rcap", BaseLength, 1 }, { "ch", BaseLength, 1 }, { "rch", BaseLength, 1 },
	{ "ic", BaseLength, 1 }, { "ric", BaseLength, 1 }, { "lh", BaseLength, 1 }, { "rlh", BaseLength, 1 },
	{ "vw", BaseLength, 1 }, { "svw", BaseLength, 1 }, { "lvw", BaseLength, 1 }, { "dvw", BaseLength, 1 },
	{ "vh", BaseLength, 1 }, { "svh", BaseLength, 1 }, { "lvh", BaseLength, 1 }, { "dvh", BaseLength, 1 },
	{ "vi", BaseLength, 1 }, { "svi", BaseLength, 1 }, { "lvi", BaseLength, 1 }, { "dvi", BaseLength, 1 },
	{ "vb", BaseLength, 1 }, { "svb", BaseLength, 1 }, { "lvb", BaseLength, 1 }, { "dvb", BaseLength, 1 },
	{ "vmin", BaseLength, 1 }, { "svmin", BaseLength, 1 }, { "lvmin", BaseLength, 1 }, { "dvmin", BaseLength, 1 },
	{ "vmax", BaseLength, 1 }, { "svmax", BaseLength, 1 }, { "lvmax", BaseLength, 1 }, { "dvmax", BaseLength, 1 },
	{ "cqw", BaseLength, 1 }, { "cqh", BaseLength, 1 }, { "cqi", BaseLength, 1 }, { "cqb", BaseLength, 1 },
	{ "cqmin", BaseLength, 1 }, { "cqmax", BaseLength, 1 },
	{ "px", BaseLength, 1 }, { "cm", BaseLength, 96 / 2.54 }, { "mm", BaseLength, 96 / 25.4 },
	{ "q", BaseLength, 96 / 101.6 }, { "in", BaseLength, 96 }, { "pt", BaseLength, 96.0 / 72 },
	{ "pc", BaseLength, 16 },
	/* angles, times, frequencies, resolutions, flexible lengths */
	{ "deg", BaseAngle, 1 }, { "grad", BaseAngle, 0.9 }, { "rad", BaseAngle, 180 / M_PI }, { "turn", BaseAngle, 360 },
	{ "s", BaseTime, 1 }, { "ms", BaseTime, 0.001 },
	{ "hz", BaseFrequency, 1 }, { "khz", BaseFrequency, 1000 },
	{ "dppx", BaseResolution, 1 }, { "x", BaseResolution, 1 }, { "dpi", BaseResolution, 1 / 96.0 },
	{ "dpcm", BaseResolution, 2.54 / 96 },
	{ "fr", BaseFlex, 1 },
	/* CSS Speech */
	{ "db", BaseDecibel, 1 }, { "st", BaseSemitones, 1 },
};

/* the unit's index in units (ASCII case-insensitive), -1: none */
static int unitIndex(const char *unit)
{
	for (size_t i = 0; i < COUNT(units); i++)
		if (sameName(unit, units[i].unit))
			return (int)i;
	return -1;
}

/* ------------------------------------------------------------------ */
/* Grammars read (Values 4, 2)                                        */
/* ------------------------------------------------------------------ */

typedef enum {
	NodeKeyword,
	NodeLiteral,		/* a delim, ",", "/", ":", ";" */
	NodeType,		/* <name>, <name [min,max]> */
	NodeProperty,		/* <'name'> */
	NodeFunctionRef,	/* <name()> */
	NodeFunction,		/* name( ... ) */
	NodeBlock,		/* ( ... ), '[' ... ']', '{' ... '}' */
	NodeSequence,		/* juxtaposition */
	NodeAll,		/* && */
	NodeAny,		/* || */
	NodeOne			/* | */
} NodeKind;

typedef struct Node {
	NodeKind kind;
	char *name;
	int min, max;		/* the multiplier: {1,1} without one; max -1: no bound */
	int hash;		/* "#": the repetitions separated by commas */
	int required;		/* "!": the group may not match nothing */
	int hasRange;
	double low, high;	/* a range, in the canonical unit */
	W_CSSValueType bracket;	/* a block's: W_CSSOpenParen, ...Square, ...Curly */
	struct Node **children;
	int count;
	int bad;		/* something the reader did not know: the node matches nothing */
	const struct Node *scope;	/* a <custom-ident>: the grammar it is in, whose keywords it is not */
	/* a reference (<'property'>, <type>, <function()>): the grammar it names, looked up the first time it is
	 * matched (resolved), NULL when there is none */
	struct Node *target;
	int resolved;
	/* a <type>: what its name is, told the first time it is matched (TypeUnknown until then), and its numeric
	 * type when it is one */
	int typeClass;
	const void *numeric;
} Node;

typedef struct {
	const char *s;
	size_t i;
	int failed;
	int depth;		/* groups, functions and blocks open */
} SyntaxReader;

static Node *newNode(NodeKind kind)
{
	Node *n = SX_Alloc(sizeof(Node));

	n->kind = kind;
	n->min = n->max = 1;
	return n;
}

static void addChild(Node *parent, Node *child)
{
	parent->children = SX_Realloc(parent->children, sizeof(Node *) * (size_t)(parent->count + 1));
	parent->children[parent->count++] = child;
}

static void freeNode(Node *n)
{
	if (n == NULL)
		return;
	for (int i = 0; i < n->count; i++)
		freeNode(n->children[i]);
	SX_Free(n->children);
	SX_Free(n->name);
	SX_Free(n);
}

static void skipBlanks(SyntaxReader *r)
{
	while (r->s[r->i] == ' ' || r->s[r->i] == '\t' || r->s[r->i] == '\n')
		r->i++;
}

static int isNameChar(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'
	       || c >= 0x80;
}

static char *copyText(const char *s, size_t n)
{
	char *d = SX_Alloc(n + 1);

	memcpy(d, s, n);
	d[n] = 0;
	return d;
}

/* a bound of a range at the reader: a number with its unit, or ∞ (−∞) */
static double rangeBound(SyntaxReader *r)
{
	const char *s = r->s + r->i;
	int negative = 0;
	double v;
	char *end;
	size_t n;

	while (*s == ' ')
		s++;
	if (*s == '-' || *s == '+') {
		negative = *s == '-';
		s++;
	}
	if (strncmp(s, "\xe2\x88\x9e", 3) == 0) {
		r->i = (size_t)(s + 3 - r->s);
		return negative ? -HUGE_VAL : HUGE_VAL;
	}
	v = strtod(s, &end);
	if (end == s) {
		r->failed = 1;
		return 0;
	}
	for (n = 0; isNameChar((unsigned char)end[n]) && end[n] != '-'; n++)
		;
	if (n) {
		char unit[16];
		int u;

		if (n >= sizeof(unit)) {
			r->failed = 1;
			return 0;
		}
		memcpy(unit, end, n);
		unit[n] = 0;
		u = unitIndex(unit);
		if (u < 0)
			r->failed = 1;
		else
			v *= units[u].factor;
	}
	r->i = (size_t)(end + n - r->s);
	return negative ? -v : v;
}

static Node *readAlternatives(SyntaxReader *r);

/* <...> at the reader, past its "<" */
static Node *readAngled(SyntaxReader *r)
{
	const char *s = r->s;
	size_t start;
	Node *n;

	if (s[r->i] == '\'') {
		size_t end;

		start = ++r->i;
		while (s[r->i] && s[r->i] != '\'')
			r->i++;
		end = r->i;
		if (s[r->i] != '\'' || s[r->i + 1] != '>') {
			r->failed = 1;
			return NULL;
		}
		r->i += 2;
		n = newNode(NodeProperty);
		n->name = copyText(s + start, end - start);
		return n;
	}
	start = r->i;
	while (isNameChar((unsigned char)s[r->i]))
		r->i++;
	if (s[r->i] == '(' && s[r->i + 1] == ')') {
		n = newNode(NodeFunctionRef);
		n->name = copyText(s + start, r->i - start);
		r->i += 2;
	} else {
		n = newNode(NodeType);
		n->name = copyText(s + start, r->i - start);
	}
	skipBlanks(r);
	if (s[r->i] == '[') {
		/* a range: [min,max]; a generic type's argument (<boolean-expr[ ... ]>) is not read */
		r->i++;
		if (s[r->i] == ' ' || s[r->i] == '<') {
			int depth = 1;

			while (s[r->i] && depth) {
				depth += s[r->i] == '[' ? 1 : s[r->i] == ']' ? -1 : 0;
				r->i++;
			}
			n->bad = 1;
		} else {
			n->hasRange = 1;
			n->low = rangeBound(r);
			skipBlanks(r);
			if (s[r->i] != ',') {
				r->failed = 1;
				return n;
			}
			r->i++;
			n->high = rangeBound(r);
			skipBlanks(r);
			if (s[r->i] != ']') {
				r->failed = 1;
				return n;
			}
			r->i++;
		}
		skipBlanks(r);
	}
	if (s[r->i] != '>') {
		r->failed = 1;
		return n;
	}
	r->i++;
	return n;
}

/* what may follow a term: * + ? {A} {A,} {A,B} # #{A,B} ! */
static void readMultipliers(SyntaxReader *r, Node *n)
{
	const char *s = r->s;

	for (;;) {
		char c = s[r->i];

		if (c == '*' || c == '+' || c == '?') {
			/* a multiplier on one already there makes the term a group of its own */
			if (n->min != 1 || n->max != 1 || n->hash) {
				Node *inner = newNode(NodeSequence);

				*inner = *n;
				memset(n, 0, sizeof(Node));
				n->kind = NodeSequence;
				addChild(n, inner);
			}
			n->min = c == '+' ? 1 : 0;
			n->max = c == '?' ? 1 : -1;
			r->i++;
		} else if (c == '#') {
			if (n->hash || n->min != 1 || n->max != 1) {
				Node *inner = newNode(NodeSequence);

				*inner = *n;
				memset(n, 0, sizeof(Node));
				n->kind = NodeSequence;
				addChild(n, inner);
			}
			n->hash = 1;
			n->min = 1;
			n->max = -1;
			r->i++;
			if (s[r->i] == '{')
				continue;
		} else if (c == '{' && s[r->i + 1] >= '0' && s[r->i + 1] <= '9') {
			char *end;

			n->min = (int)strtol(s + r->i + 1, &end, 10);
			n->max = n->min;
			if (*end == ',') {
				end++;
				n->max = *end == '}' ? -1 : (int)strtol(end, &end, 10);
			}
			if (*end != '}') {
				r->failed = 1;
				return;
			}
			r->i = (size_t)(end + 1 - s);
		} else if (c == '!') {
			n->required = 1;
			r->i++;
		} else {
			return;
		}
	}
}

/* the terms of a block between literal brackets ('[' ... ']'): a block node */
static Node *readBracketed(SyntaxReader *r, char open, char close)
{
	Node *b = newNode(NodeBlock), *inner;

	b->bracket = open == '(' ? W_CSSOpenParen : open == '[' ? W_CSSOpenSquare : W_CSSOpenCurly;
	inner = readAlternatives(r);
	if (inner)
		addChild(b, inner);
	skipBlanks(r);
	if (open == '(') {
		if (r->s[r->i] != ')')
			r->failed = 1;
		else
			r->i++;
	} else {
		char quoted[4] = { '\'', close, '\'', 0 };

		if (strncmp(r->s + r->i, quoted, 3) != 0)
			r->failed = 1;
		else
			r->i += 3;
	}
	return b;
}

/* one term at the reader, with its multipliers; NULL at the end of a group */
static Node *readTerm(SyntaxReader *r)
{
	const char *s = r->s;
	Node *n = NULL;
	char c;

	skipBlanks(r);
	c = s[r->i];
	if (c == 0 || c == ']' || c == ')' || c == '|' || (c == '&' && s[r->i + 1] == '&')
	    || (c == '\'' && (s[r->i + 1] == ']' || s[r->i + 1] == '}') && s[r->i + 2] == '\''))
		return NULL;
	if (c == '<' && (s[r->i + 1] == '\'' || isNameChar((unsigned char)s[r->i + 1]))) {
		r->i++;
		n = readAngled(r);
	} else if (c == '[') {
		r->i++;
		n = readAlternatives(r);
		skipBlanks(r);
		if (s[r->i] != ']')
			r->failed = 1;
		else
			r->i++;
		if (n == NULL)
			n = newNode(NodeSequence);
		/* a group: its own node, so that a multiplier on it is the group's */
		if (n->min != 1 || n->max != 1 || n->hash || n->required || n->kind != NodeSequence) {
			Node *group = newNode(NodeSequence);

			addChild(group, n);
			n = group;
		}
	} else if (c == '(') {
		r->i++;
		n = readBracketed(r, '(', ')');
	} else if (c == '\'') {
		size_t start = ++r->i;

		while (s[r->i] && s[r->i] != '\'')
			r->i++;
		if (s[r->i] != '\'' || r->i == start) {
			r->failed = 1;
			return NULL;
		}
		if (r->i - start == 1 && (s[start] == '[' || s[start] == '{')) {
			r->i++;
			n = readBracketed(r, s[start], s[start] == '[' ? ']' : '}');
		} else {
			n = newNode(NodeLiteral);
			n->name = copyText(s + start, r->i - start);
			r->i++;
		}
	} else if (isNameChar((unsigned char)c) && !(c >= '0' && c <= '9')) {
		size_t start = r->i;

		while (isNameChar((unsigned char)s[r->i]))
			r->i++;
		if (s[r->i] == '(') {
			Node *inner;

			n = newNode(NodeFunction);
			n->name = copyText(s + start, r->i - start);
			r->i++;
			inner = readAlternatives(r);
			if (inner)
				addChild(n, inner);
			skipBlanks(r);
			if (s[r->i] != ')')
				r->failed = 1;
			else
				r->i++;
		} else {
			n = newNode(NodeKeyword);
			n->name = copyText(s + start, r->i - start);
		}
	} else if (c == ',' || c == '/' || c == ':' || c == ';' || c == '=' || c == '*' || c == '+' || c == '-'
		   || c == '.' || c == '%' || c == '@' || c == '<' || c == '>' || c == '~' || c == '^' || c == '$'
		   || c == '{' || c == '}') {
		n = newNode(NodeLiteral);
		n->name = copyText(s + r->i, 1);
		r->i++;
		return n;	/* a bare character takes no multiplier */
	} else {
		r->failed = 1;
		r->i++;
		return NULL;
	}
	if (n)
		readMultipliers(r, n);
	return n;
}

/* juxtaposed terms */
static Node *readSequence(SyntaxReader *r)
{
	Node *seq = newNode(NodeSequence), *t;

	while (!r->failed && (t = readTerm(r)) != NULL)
		addChild(seq, t);
	if (seq->count == 1 && !r->failed) {
		Node *only = seq->children[0];

		seq->count = 0;
		freeNode(seq);
		return only;
	}
	return seq;
}

/* terms joined by op (&&, ||): a node of kind, or the one term */
static Node *readJoined(SyntaxReader *r, const char *op, NodeKind kind, Node *(*readPart)(SyntaxReader *))
{
	Node *first = readPart(r), *joined = NULL;
	size_t n = strlen(op);

	for (;;) {
		skipBlanks(r);
		if (r->failed || strncmp(r->s + r->i, op, n) != 0 || (n == 1 && r->s[r->i + 1] == op[0]))
			break;
		r->i += n;
		if (joined == NULL) {
			joined = newNode(kind);
			addChild(joined, first);
		}
		addChild(joined, readPart(r));
	}
	return joined ? joined : first;
}

static Node *readAll(SyntaxReader *r)
{
	return readJoined(r, "&&", NodeAll, readSequence);
}

static Node *readAny(SyntaxReader *r)
{
	return readJoined(r, "||", NodeAny, readAll);
}

#define MAX_SYNTAX_DEPTH 64

static Node *readAlternatives(SyntaxReader *r)
{
	Node *n;

	if (++r->depth > MAX_SYNTAX_DEPTH) {
		r->failed = 1;
		r->depth--;
		return NULL;
	}
	n = readJoined(r, "|", NodeOne, readAny);
	r->depth--;
	return n;
}

/* the <custom-ident>s of the grammar told which it is */
static void setScopes(Node *n, const Node *root)
{
	if (n->kind == NodeType && strcmp(n->name, "custom-ident") == 0)
		n->scope = root;
	for (int i = 0; i < n->count; i++)
		setScopes(n->children[i], root);
}

/* a grammar read; NULL when it is not one */
static Node *readSyntax(const char *syntax)
{
	SyntaxReader r = { syntax, 0, 0, 0 };
	Node *n = readAlternatives(&r);

	skipBlanks(&r);
	if (r.failed || syntax[r.i] != 0) {
		freeNode(n);
		return NULL;
	}
	setScopes(n, n);
	return n;
}

/* the grammars of the tables, read the first time they are needed */
static Node **propertyNodes, **typeNodes, **functionNodes, **descriptorNodes;
static char *propertyRead, *typeRead, *functionRead, *descriptorRead;

static Node *cachedSyntax(Node ***nodes, char **read, int count, int index, unsigned syntax)
{
	if (*nodes == NULL) {
		*nodes = SX_Alloc(sizeof(Node *) * (size_t)count);
		*read = SX_Alloc((size_t)count);
	}
	if (!(*read)[index]) {
		(*read)[index] = 1;
		(*nodes)[index] = syntax ? readSyntax(W_CSS_STRING(syntax)) : NULL;
	}
	return (*nodes)[index];
}

/* the grammar of a property, an alias's being the property's */
static Node *propertySyntax(const W_CSSPropertyDefinition *p)
{
	if (p->syntax == 0 && p->aliasOf) {
		const char *of = W_CSS_STRING(p->aliasOf);

		p = W_CSSFindProperty(of, strlen(of));
		if (p == NULL)
			return NULL;
	}
	return cachedSyntax(&propertyNodes, &propertyRead, W_CSSPropertyCount, (int)(p - W_CSSProperties), p->syntax);
}

static Node *typeSyntax(const W_CSSTypeDefinition *t)
{
	return cachedSyntax(&typeNodes, &typeRead, W_CSSTypeCount, (int)(t - W_CSSTypes), t->syntax);
}

/*
 * The functions whose grammar their specification's text widens: the
 * grammar the definitions give, as it reads with the text. circle()
 * takes <radial-size>, which in CSS Images 4 is no lone percentage;
 * Shapes 1, 3.1 lets circle() have one, of the reference box's
 * diagonal over the square root of two.
 */
static const struct {
	const char *function, *syntax;
} widenedFunctions[] = {
	{ "circle", "circle( [ <radial-extent> | <length-percentage [0,\xE2\x88\x9E]> ]? [ at <position> ]? )" },
};

static Node *functionSyntax(const W_CSSTypeDefinition *f)
{
	static Node *widened[COUNT(widenedFunctions)];
	static char read[COUNT(widenedFunctions)];

	for (size_t i = 0; i < COUNT(widenedFunctions); i++)
		if (strcmp(W_CSS_STRING(f->name), widenedFunctions[i].function) == 0) {
			if (!read[i]) {
				widened[i] = readSyntax(widenedFunctions[i].syntax);
				read[i] = 1;
			}
			return widened[i];
		}
	return cachedSyntax(&functionNodes, &functionRead, W_CSSFunctionCount, (int)(f - W_CSSFunctions), f->syntax);
}

static Node *descriptorSyntax(const W_CSSDescriptorDefinition *d)
{
	return cachedSyntax(&descriptorNodes, &descriptorRead, W_CSSDescriptorCount, (int)(d - W_CSSDescriptors),
			    d->syntax);
}

/* ------------------------------------------------------------------ */
/* The values matched                                                 */
/* ------------------------------------------------------------------ */

/* component values without their whitespace */
typedef struct {
	const W_CSSValue **items;
	int count;
} Values;

static void stripWhitespace(const W_CSSValueList *list, Values *out)
{
	out->items = SX_Alloc(sizeof(W_CSSValue *) * (size_t)(list->count + 1));
	out->count = 0;
	for (int i = 0; i < list->count; i++)
		if (list->items[i].type != W_CSSWhitespace)
			out->items[out->count++] = &list->items[i];
}

static int isIdent(const W_CSSValue *v, const char *name)
{
	return v->type == W_CSSIdent && sameName(v->text, name);
}

static int isDelim(const W_CSSValue *v, unsigned c)
{
	return v->type == W_CSSDelim && v->delim == c;
}

static const char *const wideKeywords[] = { "initial", "inherit", "unset", "revert", "revert-layer" };

static int isWideKeyword(const W_CSSValue *v)
{
	for (size_t i = 0; i < COUNT(wideKeywords); i++)
		if (isIdent(v, wideKeywords[i]))
			return 1;
	return 0;
}

/* the arbitrary substitution functions (Values 5, 6.1; CSS Conditional 5, if()) */
static int isSubstitution(const W_CSSValue *v)
{
	static const char *const names[] = { "var", "env", "attr", "if", "inherit" };

	if (v->type != W_CSSFunction)
		return 0;
	for (size_t i = 0; i < COUNT(names); i++)
		if (sameName(v->text, names[i]))
			return 1;
	return 0;
}

/* a substitution function in the values, at any depth */
static int holdsSubstitution(const W_CSSValueList *list, int depth)
{
	if (depth > W_CSS_MAX_NESTING)
		return 0;
	for (int i = 0; i < list->count; i++) {
		const W_CSSValue *v = &list->items[i];

		if (isSubstitution(v))
			return 1;
		if ((v->type == W_CSSFunction || v->type == W_CSSBlock) && holdsSubstitution(&v->values, depth + 1))
			return 1;
	}
	return 0;
}

/* a <declaration-value> (5.4.9 of Syntax): no bad token, no unbalanced bracket, no top-level ";" or "!"; anyValue:
 * <any-value>, where ";" and "!" may be */
static int isDeclarationValue(const W_CSSValue *const *items, int count, int anyValue)
{
	for (int i = 0; i < count; i++) {
		W_CSSValueType t = items[i]->type;

		if (t == W_CSSBadString || t == W_CSSBadURL || t == W_CSSCloseParen || t == W_CSSCloseSquare
		    || t == W_CSSCloseCurly)
			return 0;
		if (!anyValue && (t == W_CSSSemicolon || isDelim(items[i], '!')))
			return 0;
	}
	return count > 0;
}

/* ------------------------------------------------------------------ */
/* Math functions (Values 4, 10)                                      */
/* ------------------------------------------------------------------ */

/* a type of Values 4 (10.9): the exponent of each base type, and the percent hint (BaseNone: none) */
typedef struct {
	int exponent[BaseCount];
	int hint;
	int failed;
} CalcType;

/* what percentages are where the math function is: BaseNone (not allowed), BasePercent (percentages themselves) or
 * the base type they resolve against */
typedef struct {
	int percentAs;
	int depth;
} CalcContext;

static CalcType failedType(void)
{
	CalcType t = { { 0 }, BaseNone, 1 };

	return t;
}

static CalcType numberType(void)
{
	CalcType t = { { 0 }, BaseNone, 0 };

	return t;
}

static CalcType baseType(int base)
{
	CalcType t = numberType();

	t.exponent[base] = 1;
	return t;
}

/* the percent hint applied (10.9.1): percent's exponent moved to hint's */
static void applyHint(CalcType *t, int hint)
{
	if (t->hint != BaseNone && t->hint != hint) {
		t->failed = 1;
		return;
	}
	if (hint != BasePercent) {
		t->exponent[hint] += t->exponent[BasePercent];
		t->exponent[BasePercent] = 0;
	}
	t->hint = hint;
}

static int sameExponents(const CalcType *a, const CalcType *b)
{
	return memcmp(a->exponent, b->exponent, sizeof(a->exponent)) == 0;
}

static int otherThanPercent(const CalcType *t)
{
	for (int i = 0; i < BasePercent; i++)
		if (t->exponent[i])
			return 1;
	return 0;
}

/* "add two types" (10.9.1.1) */
static CalcType addTypes(CalcType a, CalcType b, const CalcContext *c)
{
	if (a.failed || b.failed)
		return failedType();
	if (a.hint != BaseNone && b.hint == BaseNone)
		applyHint(&b, a.hint);
	else if (b.hint != BaseNone && a.hint == BaseNone)
		applyHint(&a, b.hint);
	else if (a.hint != b.hint)
		return failedType();
	if (sameExponents(&a, &b))
		return a;
	/* a percent and another base: added when percentages resolve against it there */
	if ((a.exponent[BasePercent] || b.exponent[BasePercent]) && (otherThanPercent(&a) || otherThanPercent(&b))
	    && c->percentAs != BaseNone && c->percentAs != BasePercent) {
		applyHint(&a, c->percentAs);
		applyHint(&b, c->percentAs);
		if (!a.failed && !b.failed && sameExponents(&a, &b))
			return a;
	}
	return failedType();
}

/* "multiply two types" (10.9.1.2) */
static CalcType multiplyTypes(CalcType a, CalcType b)
{
	if (a.failed || b.failed)
		return failedType();
	if (a.hint != BaseNone && b.hint == BaseNone)
		applyHint(&b, a.hint);
	else if (b.hint != BaseNone && a.hint == BaseNone)
		applyHint(&a, b.hint);
	else if (a.hint != b.hint)
		return failedType();
	for (int i = 0; i < BaseCount; i++)
		a.exponent[i] += b.exponent[i];
	return a;
}

static CalcType invertType(CalcType t)
{
	for (int i = 0; i < BaseCount; i++)
		t.exponent[i] = -t.exponent[i];
	return t;
}

static int isNumberType(const CalcType *t)
{
	for (int i = 0; i < BaseCount; i++)
		if (t->exponent[i])
			return 0;
	return !t->failed;
}

/* the type matches base (BaseNone: <number>) as Values 4 says a math function does (10.9.2) */
static int typeMatches(const CalcType *type, int base, int percentAs)
{
	CalcType t = *type;

	if (t.failed)
		return 0;
	/* where percentages resolve against base, they are of it (the percent hint applied) */
	if (base != BaseNone && base != BasePercent && percentAs == base && t.exponent[BasePercent])
		applyHint(&t, base);
	if (t.failed)
		return 0;
	for (int i = 0; i < BaseCount; i++)
		if (t.exponent[i] != (i == base ? 1 : 0))
			return 0;
	return t.hint == BaseNone || t.hint == base || (base != BaseNone && percentAs == t.hint);
}

static CalcType calcSum(const W_CSSValueList *list, int start, int end, const CalcContext *c);

/* the type of a math function (NULL name: a parenthesized calc-sum), invalid when it is not one */
static CalcType mathFunction(const W_CSSValue *f, const CalcContext *c);

static int isMathFunction(const W_CSSValue *v)
{
	static const char *const names[] = {
		"calc", "min", "max", "clamp", "round", "mod", "rem", "sin", "cos", "tan", "asin", "acos", "atan",
		"atan2", "pow", "sqrt", "hypot", "log", "exp", "abs", "sign",
	};

	if (v->type != W_CSSFunction)
		return 0;
	for (size_t i = 0; i < COUNT(names); i++)
		if (sameName(v->text, names[i]))
			return 1;
	return 0;
}

/* sibling-index(), sibling-count() (Values 5, 9): integers, wherever an integer may be */
static int isTreeCounting(const W_CSSValue *v)
{
	if (v->type != W_CSSFunction || !(sameName(v->text, "sibling-index") || sameName(v->text, "sibling-count")))
		return 0;
	for (int i = 0; i < v->values.count; i++)
		if (v->values.items[i].type != W_CSSWhitespace)
			return 0;
	return 1;
}

/* a <calc-value> (10.1): its type */
static CalcType calcValue(const W_CSSValue *v, const CalcContext *c)
{
	static const char *const constants[] = { "e", "pi", "infinity", "-infinity", "nan" };

	switch (v->type) {
	case W_CSSNumber:
		return numberType();
	case W_CSSPercentage:
		return c->percentAs == BaseNone ? failedType() : baseType(BasePercent);
	case W_CSSDimension: {
		int u = unitIndex(v->text);

		if (u < 0 || units[u].base >= BaseCount)
			return failedType();
		return baseType(units[u].base);
	}
	case W_CSSIdent:
		for (size_t i = 0; i < COUNT(constants); i++)
			if (sameName(v->text, constants[i]))
				return numberType();
		return failedType();
	case W_CSSBlock:
		if (v->bracket != W_CSSOpenParen)
			return failedType();
		return mathFunction(v, c);
	case W_CSSFunction:
		if (isTreeCounting(v))
			return numberType();
		return isMathFunction(v) ? mathFunction(v, c) : failedType();
	default:
		return failedType();
	}
}

static int isSpace(const W_CSSValueList *l, int i)
{
	return i >= 0 && i < l->count && l->items[i].type == W_CSSWhitespace;
}

/* the next value that is not whitespace, from i; end when none */
static int skipSpace(const W_CSSValueList *l, int i, int end)
{
	while (i < end && l->items[i].type == W_CSSWhitespace)
		i++;
	return i;
}

/* <calc-product> from start to end (whitespace around allowed): values joined by * and / */
static CalcType calcProduct(const W_CSSValueList *l, int start, int end, const CalcContext *c)
{
	int i = skipSpace(l, start, end);
	CalcType t;

	if (i >= end)
		return failedType();
	t = calcValue(&l->items[i], c);
	i = skipSpace(l, i + 1, end);
	while (i < end && !t.failed) {
		const W_CSSValue *op = &l->items[i];
		CalcType next;

		if (!isDelim(op, '*') && !isDelim(op, '/'))
			return failedType();
		i = skipSpace(l, i + 1, end);
		if (i >= end)
			return failedType();
		next = calcValue(&l->items[i], c);
		t = multiplyTypes(t, isDelim(op, '/') ? invertType(next) : next);
		i = skipSpace(l, i + 1, end);
	}
	return t;
}

/* <calc-sum> from start to end: products joined by + and -, which need whitespace on both sides */
static CalcType calcSum(const W_CSSValueList *l, int start, int end, const CalcContext *c)
{
	CalcType t = { { 0 }, BaseNone, 0 };
	int first = 1, from = start;

	if (c->depth > W_CSS_MAX_NESTING)
		return failedType();
	for (int i = start; i <= end; i++) {
		if (i < end && !((isDelim(&l->items[i], '+') || isDelim(&l->items[i], '-')) && i > start))
			continue;
		if (i < end) {
			if (!isSpace(l, i - 1) || !isSpace(l, i + 1))
				return failedType();
		}
		{
			CalcType p = calcProduct(l, from, i, c);

			t = first ? p : addTypes(t, p, c);
			first = 0;
			if (t.failed)
				return t;
		}
		from = i + 1;
	}
	return t;
}

/* the arguments of a function, split at their commas: *count ranges in starts/ends */
static int splitArguments(const W_CSSValueList *l, int *starts, int *ends, int max)
{
	int n = 0, from = 0;

	for (int i = 0; i <= l->count; i++) {
		if (i < l->count && l->items[i].type != W_CSSComma)
			continue;
		if (n == max)
			return -1;
		starts[n] = from;
		ends[n] = i;
		n++;
		from = i + 1;
	}
	return n;
}

/* the argument is nothing but the ident */
static int argumentIs(const W_CSSValueList *l, int start, int end, const char *ident)
{
	int i = skipSpace(l, start, end);

	return i < end && isIdent(&l->items[i], ident) && skipSpace(l, i + 1, end) == end;
}

#define MAX_ARGUMENTS 64

static CalcType mathFunction(const W_CSSValue *f, const CalcContext *outer)
{
	static const char *const strategies[] = { "nearest", "up", "down", "to-zero", "line-width" };
	const W_CSSValueList *l = &f->values;
	int starts[MAX_ARGUMENTS], ends[MAX_ARGUMENTS], n, first = 0;
	CalcContext c = *outer;
	CalcType t;
	const char *name = f->type == W_CSSFunction ? f->text : "calc";

	c.depth++;
	if (c.depth > W_CSS_MAX_NESTING)
		return failedType();
	n = splitArguments(l, starts, ends, MAX_ARGUMENTS);
	if (n < 1)
		return failedType();
	if (sameName(name, "calc"))
		return n == 1 ? calcSum(l, starts[0], ends[0], &c) : failedType();
	if (sameName(name, "min") || sameName(name, "max") || sameName(name, "hypot")) {
		t = calcSum(l, starts[0], ends[0], &c);
		for (int i = 1; i < n; i++)
			t = addTypes(t, calcSum(l, starts[i], ends[i], &c), &c);
		return t;
	}
	if (sameName(name, "clamp")) {
		if (n != 3)
			return failedType();
		t = calcSum(l, starts[1], ends[1], &c);
		for (int i = 0; i < 3; i += 2)
			if (!argumentIs(l, starts[i], ends[i], "none"))
				t = addTypes(t, calcSum(l, starts[i], ends[i], &c), &c);
		return t;
	}
	if (sameName(name, "round")) {
		for (size_t s = 0; s < COUNT(strategies); s++)
			if (argumentIs(l, starts[0], ends[0], strategies[s]))
				first = 1;
		if (n - first < 1 || n - first > 2)
			return failedType();
		t = calcSum(l, starts[first], ends[first], &c);
		if (n - first == 2)
			t = addTypes(t, calcSum(l, starts[first + 1], ends[first + 1], &c), &c);
		return t;
	}
	if (sameName(name, "mod") || sameName(name, "rem") || sameName(name, "atan2")) {
		if (n != 2)
			return failedType();
		t = addTypes(calcSum(l, starts[0], ends[0], &c), calcSum(l, starts[1], ends[1], &c), &c);
		if (t.failed || !sameName(name, "atan2"))
			return t;
		return baseType(BaseAngle);
	}
	if (sameName(name, "sin") || sameName(name, "cos") || sameName(name, "tan")) {
		if (n != 1)
			return failedType();
		t = calcSum(l, starts[0], ends[0], &c);
		return isNumberType(&t) || typeMatches(&t, BaseAngle, BaseNone) ? numberType() : failedType();
	}
	if (sameName(name, "asin") || sameName(name, "acos") || sameName(name, "atan")) {
		if (n != 1)
			return failedType();
		t = calcSum(l, starts[0], ends[0], &c);
		return isNumberType(&t) ? baseType(BaseAngle) : failedType();
	}
	if (sameName(name, "pow") || sameName(name, "log")) {
		int most = sameName(name, "log") ? 2 : 2, least = sameName(name, "log") ? 1 : 2;

		if (n < least || n > most)
			return failedType();
		for (int i = 0; i < n; i++) {
			t = calcSum(l, starts[i], ends[i], &c);
			if (!isNumberType(&t))
				return failedType();
		}
		return numberType();
	}
	if (sameName(name, "sqrt") || sameName(name, "exp")) {
		if (n != 1)
			return failedType();
		t = calcSum(l, starts[0], ends[0], &c);
		return isNumberType(&t) ? numberType() : failedType();
	}
	if (sameName(name, "abs")) {
		return n == 1 ? calcSum(l, starts[0], ends[0], &c) : failedType();
	}
	if (sameName(name, "sign")) {
		if (n != 1)
			return failedType();
		t = calcSum(l, starts[0], ends[0], &c);
		return t.failed ? t : numberType();
	}
	return failedType();
}

/* ------------------------------------------------------------------ */
/* The types of prose                                                 */
/* ------------------------------------------------------------------ */

/* a numeric type: its base (BaseNone: <number>), whether percentages may stand for it, whether it is an integer */
typedef struct {
	const char *name;
	int base;
	int percentages;
	int integer;
} NumericType;

static const NumericType numericTypes[] = {
	{ "number", BaseNone, 0, 0 },
	{ "integer", BaseNone, 0, 1 },
	{ "length", BaseLength, 0, 0 },
	{ "percentage", BasePercent, 0, 0 },
	{ "length-percentage", BaseLength, 1, 0 },
	{ "angle", BaseAngle, 0, 0 },
	{ "angle-percentage", BaseAngle, 1, 0 },
	{ "time", BaseTime, 0, 0 },
	{ "time-percentage", BaseTime, 1, 0 },
	{ "frequency", BaseFrequency, 0, 0 },
	{ "frequency-percentage", BaseFrequency, 1, 0 },
	{ "resolution", BaseResolution, 0, 0 },
	{ "flex", BaseFlex, 0, 0 },
	{ "decibel", BaseDecibel, 0, 0 },
	{ "semitones", BaseSemitones, 0, 0 },
};

static const NumericType *numericType(const char *name)
{
	for (size_t i = 0; i < COUNT(numericTypes); i++)
		if (strcmp(numericTypes[i].name, name) == 0)
			return &numericTypes[i];
	return NULL;
}

static int inRange(const Node *type, double v)
{
	return !type->hasRange || (v >= type->low && v <= type->high);
}

/* one value of a numeric type: a token of it (in the type's range) or a math function of its type */
static int matchesNumeric(const NumericType *t, const Node *type, const W_CSSValue *v)
{
	if (isTreeCounting(v))
		return t->base == BaseNone;
	if (isMathFunction(v)) {
		CalcContext c = { t->percentages ? t->base : t->base == BasePercent ? BasePercent : BaseNone, 0 };
		CalcType ct = mathFunction(v, &c);

		if (t->base >= BaseCount)
			return 0;
		return typeMatches(&ct, t->base, c.percentAs);
	}
	switch (v->type) {
	case W_CSSNumber:
		if (t->base == BaseNone)
			return (!t->integer || v->integer) && inRange(type, v->number);
		/* a length of zero may be written without its unit (Values 4, 6.1) */
		return t->base == BaseLength && v->number == 0 && inRange(type, 0);
	case W_CSSPercentage:
		return (t->base == BasePercent || t->percentages) && inRange(type, v->number);
	case W_CSSDimension: {
		int u = unitIndex(v->text);

		return u >= 0 && units[u].base == t->base && t->base != BaseNone
		       && inRange(type, v->number * units[u].factor);
	}
	default:
		return 0;
	}
}

/* <timeline-range-name> (Scroll-driven Animations, 4.1) */
static const char *const timelineRangeNames[] = { "cover", "contain", "entry", "exit", "entry-crossing",
						   "exit-crossing" };

static int isCustomIdent(const W_CSSValue *v)
{
	return v->type == W_CSSIdent && !isWideKeyword(v) && !isIdent(v, "default");
}

/*
 * A type of prose that is one value: 1 it matches, 0 it does not, -1 the
 * type is not one of these
 */
/* what a <type>'s name is: matchType reads it once, then only what it says */
enum { TypeUnknown, TypeDeclarationValue, TypeProse, TypeGrammar };

/* the names matchesProseType knows besides the numeric types: the types given in prose */
static const char *const proseTypes[] = { "zero", "opentype-tag", "dimension", "string", "string-token", "ident",
	"ident-token", "unicode-range-token", "urange", "custom-ident", "dashed-ident", "custom-property-name", "url",
	"hex-color", "color", "number-token", "dimension-token", "hash-token", "id", "url-token", "general-enclosed",
	"timeline-range-name", "top", "right", "bottom", "left" };

/* a type node's class and numeric type, worked out once */
static void classifyType(const Node *type)
{
	Node *n = (Node *)type;

	n->numeric = numericType(n->name);
	if (strcmp(n->name, "declaration-value") == 0 || strcmp(n->name, "any-value") == 0)
		n->typeClass = TypeDeclarationValue;
	else
		n->typeClass = n->numeric ? TypeProse : TypeGrammar;
	for (size_t i = 0; i < COUNT(proseTypes) && n->typeClass == TypeGrammar; i++)
		if (strcmp(n->name, proseTypes[i]) == 0)
			n->typeClass = TypeProse;
}

static int matchesProseType(const Node *type, const W_CSSValue *v)
{
	const char *name = type->name;
	const NumericType *numeric = type->numeric;

	if (numeric)
		return matchesNumeric(numeric, type, v);
	if (strcmp(name, "zero") == 0)
		return (v->type == W_CSSNumber && v->number == 0)
		       || (isMathFunction(v) && matchesNumeric(numericType("number"), type, v));
	if (strcmp(name, "opentype-tag") == 0) {
		/* four characters of U+0020 to U+007E (Fonts 4, 6.12) */
		size_t n;

		if (v->type != W_CSSString)
			return 0;
		for (n = 0; v->text[n]; n++)
			if ((unsigned char)v->text[n] < 0x20 || (unsigned char)v->text[n] > 0x7E)
				return 0;
		return n == 4;
	}
	if (strcmp(name, "dimension") == 0)
		return v->type == W_CSSDimension;
	if (strcmp(name, "string") == 0 || strcmp(name, "string-token") == 0)
		return v->type == W_CSSString;
	if (strcmp(name, "ident") == 0 || strcmp(name, "ident-token") == 0)
		return v->type == W_CSSIdent;
	/* a unicode-range descriptor's value, read again as such tokens (Syntax 3, 5.5.11); a range of Unicode only */
	if (strcmp(name, "unicode-range-token") == 0 || strcmp(name, "urange") == 0)
		return v->type == W_CSSUnicodeRange && v->rangeStart <= v->rangeEnd && v->rangeEnd <= LAST_CODE_POINT;
	if (strcmp(name, "custom-ident") == 0)
		return isCustomIdent(v);
	if (strcmp(name, "dashed-ident") == 0 || strcmp(name, "custom-property-name") == 0)
		return v->type == W_CSSIdent && strncmp(v->text, "--", 2) == 0;
	if (strcmp(name, "url") == 0) {
		if (v->type == W_CSSURL)
			return 1;
		if (v->type == W_CSSFunction && (sameName(v->text, "url") || sameName(v->text, "src"))) {
			Values args;
			int ok;

			stripWhitespace(&v->values, &args);
			ok = args.count >= 1 && args.items[0]->type == W_CSSString;
			SX_Free(args.items);
			return ok;
		}
		return 0;
	}
	if (strcmp(name, "hex-color") == 0) {
		size_t n;

		if (v->type != W_CSSHash)
			return 0;
		n = strlen(v->text);
		for (size_t i = 0; i < n; i++)
			if (!((v->text[i] >= '0' && v->text[i] <= '9') || (lowerASCII((unsigned char)v->text[i]) >= 'a'
									   && lowerASCII((unsigned char)v->text[i]) <= 'f')))
				return 0;
		return n == 3 || n == 4 || n == 6 || n == 8;
	}
	if (strcmp(name, "color") == 0) {
		W_CSSColor color;

		if (!W_ParseCSSColorValue(v, &color))
			return -1;	/* not one csscolor.c knows: the specification's grammar then */
		W_FreeCSSColor(&color);
		return 1;
	}
	if (strcmp(name, "number-token") == 0)
		return v->type == W_CSSNumber;
	if (strcmp(name, "dimension-token") == 0)
		return v->type == W_CSSDimension;
	if (strcmp(name, "hash-token") == 0 || strcmp(name, "id") == 0)
		return v->type == W_CSSHash;
	if (strcmp(name, "url-token") == 0)
		return v->type == W_CSSURL;
	if (strcmp(name, "general-enclosed") == 0)
		return v->type == W_CSSFunction || (v->type == W_CSSBlock && v->bracket == W_CSSOpenParen);
	if (strcmp(name, "timeline-range-name") == 0) {
		for (size_t i = 0; i < COUNT(timelineRangeNames); i++)
			if (isIdent(v, timelineRangeNames[i]))
				return 1;
		return 0;
	}
	if (strcmp(name, "top") == 0 || strcmp(name, "right") == 0 || strcmp(name, "bottom") == 0
	    || strcmp(name, "left") == 0)
		return isIdent(v, "auto") || matchesNumeric(numericType("length"), type, v);
	return -1;
}

/* ------------------------------------------------------------------ */
/* Matching                                                           */
/* ------------------------------------------------------------------ */

typedef struct Matcher Matcher;
typedef struct Cont Cont;

/* what follows: called with where the node ended, 1 when the whole grammar matched */
struct Cont {
	int (*fn)(Matcher *m, int pos, const Cont *self);
	const Cont *next;
	const Node *node;
	int a, b, c, d;
};

struct Matcher {
	const W_CSSValue **items;
	int count;
	long *steps;
	int depth;
	const Node *root;	/* the property's grammar */
	struct Captures *captures;	/* where the nodes asked for matched; NULL: not asked */
};

static int match(Matcher *m, const Node *n, int pos, const Cont *k);

/* a span of the values a node matched */
typedef struct {
	const Node *node;
	int start, end;
} Span;

struct Captures {
	const Node **nodes;	/* the nodes whose spans are wanted */
	int nodeCount;
	Span *spans;		/* of the way that matched, in the order they ended */
	int count, capacity;
};

static int isCaptureNode(const struct Captures *c, const Node *n)
{
	for (int i = 0; i < c->nodeCount; i++)
		if (c->nodes[i] == n)
			return 1;
	return 0;
}

static int callCont(Matcher *m, int pos, const Cont *k);

/* the node matched from self->a to pos: kept while the rest matches */
static int captureEnd(Matcher *m, int pos, const Cont *self)
{
	struct Captures *c = m->captures;
	int count = c->count;

	if (c->count == c->capacity) {
		c->capacity = c->capacity ? c->capacity * 2 : 16;
		c->spans = SX_Realloc(c->spans, sizeof(Span) * (size_t)c->capacity);
	}
	c->spans[c->count].node = self->node;
	c->spans[c->count].start = self->a;
	c->spans[c->count].end = pos;
	c->count++;
	if (callCont(m, pos, self->next))
		return 1;
	c->count = count;
	return 0;
}

static int callCont(Matcher *m, int pos, const Cont *k)
{
	int r;

	if (m->depth > MAX_DEPTH)
		return 0;
	m->depth++;
	r = k->fn(m, pos, k);
	m->depth--;
	return r;
}

static int atEnd(Matcher *m, int pos, const Cont *self)
{
	(void)self;
	return pos == m->count;
}

/* the whole of values matched by n (a function's arguments, a block's contents) */
static int matchWhole(Matcher *outer, const Node *n, const W_CSSValueList *values)
{
	Values v;
	Matcher m;
	Cont end = { atEnd, NULL, NULL, 0, 0, 0, 0 };
	int r;

	stripWhitespace(values, &v);
	m.items = v.items;
	m.count = v.count;
	m.steps = outer->steps;
	m.depth = outer->depth;
	m.root = outer->root;
	m.captures = NULL;
	r = n ? match(&m, n, 0, &end) : v.count == 0;
	SX_Free(v.items);
	return r;
}

/* the keyword is one of the grammar's (not of the grammars it refers to) */
static int hasKeyword(const Node *n, const char *ident, int depth)
{
	if (n == NULL || depth > 64)
		return 0;
	if (n->kind == NodeKeyword && sameName(ident, n->name))
		return 1;
	for (int i = 0; i < n->count; i++)
		if (hasKeyword(n->children[i], ident, depth + 1))
			return 1;
	return 0;
}

/* a type: of prose, defined by a specification, or <declaration-value> and its kin, which take many values */
static int matchType(Matcher *m, const Node *n, int pos, const Cont *k)
{
	const W_CSSTypeDefinition *def;

	if (n->typeClass == TypeUnknown)
		classifyType(n);
	if (n->typeClass == TypeDeclarationValue) {
		int any = n->name[0] == 'a';

		for (int end = m->count; end > pos; end--)
			if (isDeclarationValue(m->items + pos, end - pos, any) && callCont(m, end, k))
				return 1;
		return 0;
	}
	if (pos < m->count && n->typeClass == TypeProse) {
		int r = matchesProseType(n, m->items[pos]);

		/* a <custom-ident> is none of the keywords of where it is (Values 4, 4.2: the specifications exclude them) */
		if (r == 1 && n->scope
		    && (hasKeyword(n->scope, m->items[pos]->text, 0) || hasKeyword(m->root, m->items[pos]->text, 0)))
			return 0;
		if (r == 1)
			return callCont(m, pos + 1, k);
		if (r == 0)
			return 0;
	}
	if (!n->resolved) {
		def = W_CSSFindType(n->name, strlen(n->name));
		((Node *)n)->target = def && def->syntax ? typeSyntax(def) : NULL;
		((Node *)n)->resolved = 1 + (def && def->syntax);	/* 2: a type of a grammar */
	}
	if (strcmp(n->name, "paint") == 0) {
		/*
		 * SVG 2, 13.2: the <paint> of fill and stroke, given in its prose (Fill
		 * and Stroke 3 names its own <paint>, of images, alike): a color, a
		 * paint server's url with a color to fall back on, the context's paint
		 */
		static Node *svgPaint;

		if (svgPaint == NULL)
			svgPaint = readSyntax("none | <color> | <url> [ none | <color> ]? | context-fill | context-stroke");
		if (svgPaint && match(m, svgPaint, pos, k))
			return 1;
	}
	if (n->resolved == 2)
		return n->target ? match(m, n->target, pos, k) : 0;
	if (strcmp(n->name, "font-src-list") == 0) {
		/* Fonts 4, 4.3: given in prose as a list of <font-src> */
		static Node *list;

		if (list == NULL)
			list = readSyntax("<font-src>#");
		return list ? match(m, list, pos, k) : 0;
	}
	return 0;
}

static int matchLiteral(const Node *n, const W_CSSValue *v)
{
	unsigned c = (unsigned char)n->name[0];

	if (n->name[1] != 0)
		return 0;
	switch (c) {
	case ',':
		return v->type == W_CSSComma;
	case ':':
		return v->type == W_CSSColon;
	case ';':
		return v->type == W_CSSSemicolon;
	default:
		return isDelim(v, c);
	}
}

/* one occurrence of n (its multiplier left to matchRepeat) */
static int matchOnce(Matcher *m, const Node *n, int pos, const Cont *k);

/* the repetitions of n: done so far, the last one ended at pos (started at from) */
static int repeatNext(Matcher *m, int pos, const Cont *self);

static int matchRepeat(Matcher *m, const Node *n, int done, int pos, const Cont *k)
{
	Cont next = { repeatNext, k, n, done + 1, pos, 0, 0 };
	int start = pos;

	if (n->max < 0 || done < n->max) {
		if (n->hash && done > 0) {
			if (pos >= m->count || m->items[pos]->type != W_CSSComma)
				goto stop;
			start = pos + 1;
			next.b = start;
		}
		if (matchOnce(m, n, start, &next))
			return 1;
	}
stop:
	return done >= n->min && callCont(m, pos, k);
}

static int repeatNext(Matcher *m, int pos, const Cont *self)
{
	/* a repetition that took nothing: once is enough */
	if (pos == self->b && self->a > self->node->min)
		return 0;
	return matchRepeat(m, self->node, self->a, pos, self->next);
}

/* "!": the group took something */
static int tookSomething(Matcher *m, int pos, const Cont *self)
{
	return pos > self->a && callCont(m, pos, self->next);
}

/* the children of a sequence from i, with the rules of the commas (Values 4, 2.6) */
static int sequenceNext(Matcher *m, int pos, const Cont *self);

static int matchSequence(Matcher *m, const Node *n, int i, int pos, int start, int commaEnd, int restEmpty,
			 const Cont *k)
{
	Cont next = { sequenceNext, k, n, i + 1, start, commaEnd, restEmpty };

	if (i == n->count) {
		if (commaEnd >= 0 && pos == commaEnd)
			return 0;	/* a comma with nothing after it */
		if (restEmpty >= 0 && pos != restEmpty)
			return 0;
		return callCont(m, pos, k);
	}
	if (n->children[i]->kind == NodeLiteral && strcmp(n->children[i]->name, ",") == 0
	    && n->children[i]->min == 1 && n->children[i]->max == 1) {
		if (commaEnd >= 0 && pos == commaEnd)
			return 0;	/* two commas with nothing between */
		if (pos == start)
			return matchSequence(m, n, i + 1, pos, start, commaEnd, restEmpty, k);	/* nothing before */
		if (restEmpty < 0 && pos < m->count && m->items[pos]->type == W_CSSComma
		    && matchSequence(m, n, i + 1, pos + 1, start, pos + 1, restEmpty, k))
			return 1;
		/* left out: only when nothing follows */
		return matchSequence(m, n, i + 1, pos, start, -1, pos, k);
	}
	return match(m, n->children[i], pos, &next);
}

static int sequenceNext(Matcher *m, int pos, const Cont *self)
{
	return matchSequence(m, self->node, self->a, pos, self->b, self->c, self->d, self->next);
}

/* && and ||: the children in any order, each at most once (&&: all of them; ||: one at least) */
static int setNext(Matcher *m, int pos, const Cont *self);

static int matchSet(Matcher *m, const Node *n, unsigned used, int pos, const Cont *k)
{
	int all = n->kind == NodeAll;
	unsigned full = n->count >= 32 ? 0xFFFFFFFFu : (1u << n->count) - 1;

	for (int i = 0; i < n->count && i < 32; i++) {
		Cont next = { setNext, k, n, (int)(used | (1u << i)), pos, 0, 0 };

		if (used & (1u << i))
			continue;
		if (match(m, n->children[i], pos, &next))
			return 1;
	}
	if (all ? used == full : used != 0)
		return callCont(m, pos, k);
	return 0;
}

static int setNext(Matcher *m, int pos, const Cont *self)
{
	/* a child that took nothing does not count, but in a && */
	if (pos == self->b && self->node->kind == NodeAny)
		return 0;
	return matchSet(m, self->node, (unsigned)self->a, pos, self->next);
}

static int matchOnce(Matcher *m, const Node *n, int pos, const Cont *k)
{
	if (++*m->steps > MAX_STEPS || n->bad)
		return 0;
	switch (n->kind) {
	case NodeKeyword:
		return pos < m->count && isIdent(m->items[pos], n->name) && callCont(m, pos + 1, k);
	case NodeLiteral:
		return pos < m->count && matchLiteral(n, m->items[pos]) && callCont(m, pos + 1, k);
	case NodeType:
		return matchType(m, n, pos, k);
	case NodeProperty: {
		if (!n->resolved) {
			const W_CSSPropertyDefinition *p = W_CSSFindProperty(n->name, strlen(n->name));

			((Node *)n)->target = p ? propertySyntax(p) : NULL;
			((Node *)n)->resolved = 1;
		}
		return n->target && match(m, n->target, pos, k);
	}
	case NodeFunctionRef: {
		if (!n->resolved) {
			const W_CSSTypeDefinition *f = W_CSSFindFunction(n->name, strlen(n->name));

			((Node *)n)->target = f ? functionSyntax(f) : NULL;
			((Node *)n)->resolved = 1;
		}
		if (n->target)
			return match(m, n->target, pos, k);
		/* the math functions are code: one where a number goes */
		if (pos < m->count && isMathFunction(m->items[pos]) && sameName(m->items[pos]->text, n->name))
			return callCont(m, pos + 1, k);
		return 0;
	}
	case NodeFunction:
		return pos < m->count && m->items[pos]->type == W_CSSFunction && sameName(m->items[pos]->text, n->name)
		       && matchWhole(m, n->count ? n->children[0] : NULL, &m->items[pos]->values)
		       && callCont(m, pos + 1, k);
	case NodeBlock:
		return pos < m->count && m->items[pos]->type == W_CSSBlock && m->items[pos]->bracket == n->bracket
		       && matchWhole(m, n->count ? n->children[0] : NULL, &m->items[pos]->values)
		       && callCont(m, pos + 1, k);
	case NodeSequence:
		return matchSequence(m, n, 0, pos, pos, -1, -1, k);
	case NodeAll:
	case NodeAny:
		return matchSet(m, n, 0, pos, k);
	case NodeOne:
		for (int i = 0; i < n->count; i++)
			if (match(m, n->children[i], pos, k))
				return 1;
		return 0;
	}
	return 0;
}

static int match(Matcher *m, const Node *n, int pos, const Cont *k)
{
	int r;
	Cont captured;

	if (m->depth > MAX_DEPTH)
		return 0;
	if (m->captures && isCaptureNode(m->captures, n)) {
		Cont c = { captureEnd, k, n, pos, 0, 0, 0 };

		captured = c;
		k = &captured;
	}
	m->depth++;
	if (n->min != 1 || n->max != 1 || n->hash) {
		r = matchRepeat(m, n, 0, pos, k);
	} else if (n->required) {
		Cont took = { tookSomething, k, n, pos, 0, 0, 0 };

		r = matchOnce(m, n, pos, &took);
	} else {
		r = matchOnce(m, n, pos, k);
	}
	m->depth--;
	return r;
}

/* ------------------------------------------------------------------ */
/* Declarations                                                       */
/* ------------------------------------------------------------------ */

static int matchesNode(const Node *n, const W_CSSValueList *value)
{
	Values v;
	long steps = 0;
	Matcher m;
	Cont end = { atEnd, NULL, NULL, 0, 0, 0, 0 };
	int r;

	if (n == NULL)
		return 0;
	stripWhitespace(value, &v);
	m.items = v.items;
	m.count = v.count;
	m.steps = &steps;
	m.depth = 0;
	m.captures = NULL;
	m.root = n;
	r = v.count > 0 && match(&m, n, 0, &end);
	SX_Free(v.items);
	return r;
}

/* a value of a declaration as CSS-wide keyword or substitution makes it: -1 when it is neither */
static int wideOrPending(const W_CSSValueList *value)
{
	Values v;
	int r = -1;

	stripWhitespace(value, &v);
	if (v.count == 1 && isWideKeyword(v.items[0]))
		r = W_CSSValueWideKeyword;
	else if (holdsSubstitution(value, 0))
		r = isDeclarationValue(v.items, v.count, 0) ? W_CSSValuePending : W_CSSValueInvalid;
	SX_Free(v.items);
	return r;
}

static int hasValidityProse(int property);

W_CSSValueValidity W_CSSPropertyValueValidity(const char *property, const W_CSSValueList *value)
{
	const W_CSSPropertyDefinition *p;
	int r;

	if (strncmp(property, "--", 2) == 0) {
		Values v;
		int ok;

		/* any value (one may be empty), as a <declaration-value> */
		stripWhitespace(value, &v);
		ok = v.count == 0 || isDeclarationValue(v.items, v.count, 0);
		SX_Free(v.items);
		return ok ? W_CSSValueCustom : W_CSSValueInvalid;
	}
	p = W_CSSFindProperty(property, strlen(property));
	if (p == NULL)
		return W_CSSValueInvalid;
	r = wideOrPending(value);
	if (r >= 0)
		return (W_CSSValueValidity)r;
	if (!matchesNode(propertySyntax(p), value))
		return W_CSSValueInvalid;
	if (hasValidityProse((int)(p - W_CSSProperties))) {
		/* what its prose refuses (a unitless zero as flex-basis) */
		W_CSSLonghandValue *longhands;
		int n, ok = W_CSSExpandShorthand((int)(p - W_CSSProperties), value, &longhands, &n);

		W_FreeCSSLonghandValues(longhands, n);
		if (!ok)
			return W_CSSValueInvalid;
	}
	return W_CSSValueValid;
}

int W_CSSIsProperty(const char *property)
{
	return strncmp(property, "--", 2) == 0 || W_CSSFindProperty(property, strlen(property)) != NULL;
}

int W_CSSDescriptorValueValid(const char *atRule, const char *descriptor, const W_CSSValueList *value)
{
	const W_CSSDescriptorDefinition *d = W_CSSFindDescriptor(atRule, descriptor, strlen(descriptor));

	return d && matchesNode(descriptorSyntax(d), value);
}

int W_CSSValueMatchesSyntax(const char *syntax, const W_CSSValueList *value)
{
	Node *n = readSyntax(syntax);
	int r = matchesNode(n, value);

	freeNode(n);
	return r;
}

/* ------------------------------------------------------------------ */
/* Shorthands                                                         */
/* ------------------------------------------------------------------ */

int W_CSSPropertyIndex(const char *name)
{
	const W_CSSPropertyDefinition *p = W_CSSFindProperty(name, strlen(name));

	if (p == NULL)
		return -1;
	if (p->aliasOf) {
		const char *of = W_CSS_STRING(p->aliasOf);

		p = W_CSSFindProperty(of, strlen(of));
		if (p == NULL)
			return -1;
	}
	return (int)(p - W_CSSProperties);
}

/*
 * The legacy shorthands of Fragmentation 3 (3.4), defined as properties of
 * their own: each sets one longhand, a keyword of its own mapped
 */
static const struct {
	const char *name, *longhand;
	const char *keyword, *as;	/* the keyword that is another of the longhand; NULL none */
} legacyShorthands[] = {
	{ "page-break-before", "break-before", "always", "page" },
	{ "page-break-after", "break-after", "always", "page" },
	{ "page-break-inside", "break-inside", NULL, NULL },
};

/* the legacy shorthand a property is; -1 none */
static int legacyShorthand(int property)
{
	const char *name = W_CSS_STRING(W_CSSProperties[property].name);

	if (strncmp(name, "page-break-", 11) != 0)
		return -1;
	for (size_t i = 0; i < sizeof(legacyShorthands) / sizeof(legacyShorthands[0]); i++)
		if (strcmp(name, legacyShorthands[i].name) == 0)
			return (int)i;
	return -1;
}

int W_CSSIsShorthand(int property)
{
	return W_CSSProperties[property].longhands != 0 || legacyShorthand(property) >= 0;
}

/* the properties a shorthand names (its longhands, which may be shorthands): the count put in out */
static int longhandsOf(int property, int *out, int max)
{
	const char *s = W_CSS_STRING(W_CSSProperties[property].longhands);
	int n = 0;
	int legacy = legacyShorthand(property);

	if (legacy >= 0) {
		out[0] = W_CSSPropertyIndex(legacyShorthands[legacy].longhand);
		return out[0] >= 0 && max > 0;
	}

	while (*s && n < max) {
		size_t length = 0;
		int index;

		while (*s == ' ' || *s == ',')
			s++;
		while (s[length] && s[length] != ' ' && s[length] != ',')
			length++;
		if (length == 0)
			break;
		{
			const W_CSSPropertyDefinition *p = W_CSSFindProperty(s, length);

			index = p ? (int)(p - W_CSSProperties) : -1;
		}
		if (index >= 0 && index != property)
			out[n++] = index;
		s += length;
	}
	return n;
}

#define MAX_LONGHANDS 64
#define MAX_SHORTHAND_DEPTH 8

static int addResets(int property, int *out, int n, int max);

static int leaves(int property, int *out, int n, int max, int depth)
{
	int longhands[MAX_LONGHANDS], count;

	if (!W_CSSIsShorthand(property) || depth > MAX_SHORTHAND_DEPTH) {
		for (int i = 0; i < n; i++)
			if (out[i] == property)
				return n;
		if (n < max)
			out[n++] = property;
		return n;
	}
	count = longhandsOf(property, longhands, MAX_LONGHANDS);
	for (int i = 0; i < count; i++)
		n = leaves(longhands[i], out, n, max, depth + 1);
	n = addResets(property, out, n, max);
	return n;
}

int W_CSSLonghands(int property, int *out, int max)
{
	return leaves(property, out, 0, max, 0);
}

typedef struct {
	W_CSSLonghandValue *items;
	int count, capacity;
} Expansion;

static void addLonghand(Expansion *e, int property, W_CSSValueList *value)
{
	/* a longhand set twice (a shorthand's longhands that overlap): the later wins */
	for (int i = 0; i < e->count; i++) {
		if (e->items[i].property == property) {
			W_FreeCSSValues(&e->items[i].value);
			e->items[i].value = *value;
			return;
		}
	}
	if (e->count == e->capacity) {
		e->capacity = e->capacity ? e->capacity * 2 : 16;
		e->items = SX_Realloc(e->items, sizeof(W_CSSLonghandValue) * (size_t)e->capacity);
	}
	e->items[e->count].property = property;
	e->items[e->count].value = *value;
	e->count++;
}

static void appendCopy(W_CSSValueList *list, const W_CSSValue *v)
{
	if (list->count == list->capacity) {
		list->capacity = list->capacity ? list->capacity * 2 : 8;
		list->items = SX_Realloc(list->items, sizeof(W_CSSValue) * (size_t)list->capacity);
	}
	W_CopyCSSValue(&list->items[list->count++], v);
}

static void appendToken(W_CSSValueList *list, W_CSSValueType type)
{
	W_CSSValue v;

	memset(&v, 0, sizeof(v));
	v.type = type;
	appendCopy(list, &v);
}

/* text read as values */
static void parseList(const char *text, W_CSSValueList *list)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));

	memset(list, 0, sizeof(*list));
	W_ParseCSSComponentValues(source, list);
	W_FreeCSSSource(source);
}

/* the values from start to end, a space between each two */
static W_CSSValueList spanList(const W_CSSValue *const *items, int start, int end)
{
	W_CSSValueList list = { 0 };

	for (int i = start; i < end; i++) {
		if (i > start && items[i]->type != W_CSSComma)
			appendToken(&list, W_CSSWhitespace);
		appendCopy(&list, items[i]);
	}
	return list;
}

static int matchesItems(const Node *n, const W_CSSValue *const *items, int count, struct Captures *captures)
{
	long steps = 0;
	Matcher m;
	Cont end = { atEnd, NULL, NULL, 0, 0, 0, 0 };

	if (n == NULL || count == 0)
		return 0;
	m.items = (const W_CSSValue **)items;
	m.count = count;
	m.steps = &steps;
	m.depth = 0;
	m.root = n;
	m.captures = captures;
	return match(&m, n, 0, &end);
}

static int expand(int property, const W_CSSValue *const *items, int count, Expansion *out, int depth);

/* the leaves of property all set to the keyword */
static void setLeaves(int property, const char *keyword, Expansion *out)
{
	int all[MAX_LONGHANDS * 4], n = W_CSSLonghands(property, all, MAX_LONGHANDS * 4);

	for (int i = 0; i < n; i++) {
		W_CSSValueList list = { 0 };
		W_CSSValue v;

		memset(&v, 0, sizeof(v));
		v.type = W_CSSIdent;
		v.text = (char *)keyword;
		appendCopy(&list, &v);
		addLonghand(out, all[i], &list);
	}
}

/*
 * What the specifications say of their shorthands in prose alone: a
 * longhand left out that is not its initial value, copied from another,
 * set by a keyword of another; the properties a shorthand resets though
 * no value of it sets them; the shorthands that are a keyword for others.
 */
typedef enum {
	ProseOmitted,		/* left out: arg */
	ProseCopy,		/* left out: the value of the longhand arg */
	ProseCopyIdent,		/* left out: arg's value when it is a <custom-ident>, else "auto" */
	ProseNone,		/* left out, with "none" in the value: "none" */
	ProseResets,		/* reset to its initial value, never set by a value */
	ProseKeyword,		/* the shorthand's value "longhand" (a keyword) is the value arg */
	ProseZeroIsFactor	/* a unitless zero is not the longhand, unless two numbers are before it */
} ProseKind;

static const struct {
	const char *shorthand;
	ProseKind kind;
	const char *longhand;
	const char *arg;
} prose[] = {
	/* Flexbox 1, 7.2 */
	{ "flex", ProseKeyword, "none", "0 0 auto" },
	{ "flex", ProseOmitted, "flex-grow", "1" },
	{ "flex", ProseOmitted, "flex-shrink", "1" },
	{ "flex", ProseOmitted, "flex-basis", "0" },
	{ "flex", ProseZeroIsFactor, "flex-basis", NULL },
	/* Values 4, 9.2 (<position>): one value, the other is center */
	{ "background-position", ProseOmitted, "background-position-x", "center" },
	{ "background-position", ProseOmitted, "background-position-y", "center" },
	/* Backgrounds 3, 3.10; Masking 1, 7.1: one <visual-box> sets both */
	{ "background", ProseCopy, "background-clip", "background-origin" },
	{ "mask", ProseCopy, "mask-clip", "mask-origin" },
	/* Grid 2, 8.4 */
	{ "grid-area", ProseCopyIdent, "grid-column-start", "grid-row-start" },
	{ "grid-area", ProseCopyIdent, "grid-row-end", "grid-row-start" },
	{ "grid-area", ProseCopyIdent, "grid-column-end", "grid-column-start" },
	{ "grid-row", ProseCopyIdent, "grid-row-end", "grid-row-start" },
	{ "grid-column", ProseCopyIdent, "grid-column-end", "grid-column-start" },
	/* Box Alignment 3, 5.4, 6.4, 7.4: the second value left out is the first */
	{ "place-content", ProseCopy, "justify-content", "align-content" },
	{ "place-items", ProseCopy, "justify-items", "align-items" },
	{ "place-self", ProseCopy, "justify-self", "align-self" },
	/* Box Alignment 3, 8.3: the column gap left out is the row gap */
	{ "gap", ProseCopy, "column-gap", "row-gap" },
	/* Lists 3, 3.5: "none" is whichever of list-style-type and list-style-image is left out */
	{ "list-style", ProseNone, "list-style-type", NULL },
	{ "list-style", ProseNone, "list-style-image", NULL },
	/* Text 4, 3: the white-space keywords that are not the longhands' values */
	{ "white-space", ProseKeyword, "normal", "collapse wrap none" },
	{ "white-space", ProseKeyword, "pre", "preserve nowrap none" },
	{ "white-space", ProseKeyword, "pre-wrap", "preserve wrap none" },
	{ "white-space", ProseKeyword, "pre-line", "preserve-breaks wrap none" },
	/* Fonts 4, 2.8 */
	{ "font", ProseResets, "font-size-adjust", NULL },
	{ "font", ProseResets, "font-kerning", NULL },
	{ "font", ProseResets, "font-feature-settings", NULL },
	{ "font", ProseResets, "font-variation-settings", NULL },
	{ "font", ProseResets, "font-language-override", NULL },
	{ "font", ProseResets, "font-optical-sizing", NULL },
	{ "font", ProseResets, "font-palette", NULL },
	/* Backgrounds 3, 4.4 */
	{ "border", ProseResets, "border-image", NULL },
};

static int isProperty(int property, const char *name)
{
	return strcmp(W_CSS_STRING(W_CSSProperties[property].name), name) == 0;
}

static int expandedIndex(const Expansion *e, int property)
{
	for (int i = 0; i < e->count; i++)
		if (e->items[i].property == property)
			return i;
	return -1;
}

/* the rules of prose for what the values of a shorthand (or of a layer of it) left out */
static void applyProse(int property, Expansion *e, const W_CSSValue *const *items, int count)
{
	for (size_t r = 0; r < COUNT(prose); r++) {
		int target, source, has = 0;
		W_CSSValueList value = { 0 };

		if (!isProperty(property, prose[r].shorthand) || prose[r].kind == ProseKeyword
		    || prose[r].kind == ProseZeroIsFactor || prose[r].kind == ProseResets)
			continue;
		target = W_CSSPropertyIndex(prose[r].longhand);
		if (target < 0 || expandedIndex(e, target) >= 0)
			continue;
		switch (prose[r].kind) {
		case ProseOmitted:
			parseList(prose[r].arg, &value);
			has = 1;
			break;
		case ProseCopy:
		case ProseCopyIdent:
			source = W_CSSPropertyIndex(prose[r].arg);
			if (source < 0 || (source = expandedIndex(e, source)) < 0)
				break;
			{
				const W_CSSValueList *from = &e->items[source].value;
				int ident = from->count == 1 && from->items[0].type == W_CSSIdent
					    && !sameName(from->items[0].text, "auto");

				if (prose[r].kind == ProseCopy || ident) {
					for (int i = 0; i < from->count; i++)
						appendCopy(&value, &from->items[i]);
				} else {
					parseList("auto", &value);
				}
			}
			has = 1;
			break;
		case ProseNone:
			for (int i = 0; i < count && !has; i++)
				has = items[i]->type == W_CSSIdent && sameName(items[i]->text, "none");
			if (has)
				parseList("none", &value);
			break;
		default:
			break;
		}
		if (has)
			addLonghand(e, target, &value);
	}
}

/* the unitless zero at start, a span given to longhand: refused by ProseZeroIsFactor */
static int zeroRefused(int property, int longhand, const W_CSSValue *const *items, int start, int end)
{
	for (size_t r = 0; r < COUNT(prose); r++) {
		if (prose[r].kind != ProseZeroIsFactor || !isProperty(property, prose[r].shorthand)
		    || W_CSSPropertyIndex(prose[r].longhand) != longhand)
			continue;
		if (end - start == 1 && items[start]->type == W_CSSNumber && items[start]->number == 0 && start < 2)
			return 1;
	}
	return 0;
}

/* a shorthand's value that is a keyword standing for another value: that value (W_FreeCSSValues), 0 when none */
static int keywordValue(int property, const W_CSSValue *const *items, int count, W_CSSValueList *value)
{
	if (count != 1 || items[0]->type != W_CSSIdent)
		return 0;
	for (size_t r = 0; r < COUNT(prose); r++) {
		if (prose[r].kind == ProseKeyword && isProperty(property, prose[r].shorthand)
		    && sameName(items[0]->text, prose[r].longhand)) {
			parseList(prose[r].arg, value);
			return 1;
		}
	}
	return 0;
}

/* the properties the shorthand resets without setting them (ProseResets), added to out */
static int addResets(int property, int *out, int n, int max)
{
	for (size_t r = 0; r < COUNT(prose); r++) {
		int target, known = 0;

		if (prose[r].kind != ProseResets || !isProperty(property, prose[r].shorthand))
			continue;
		target = W_CSSPropertyIndex(prose[r].longhand);
		if (target < 0)
			continue;
		if (W_CSSIsShorthand(target)) {
			n = leaves(target, out, n, max, MAX_SHORTHAND_DEPTH);
			continue;
		}
		for (int i = 0; i < n; i++)
			known |= out[i] == target;
		if (!known && n < max)
			out[n++] = target;
	}
	return n;
}

/* a shorthand whose validity the prose narrows */
static int hasValidityProse(int property)
{
	for (size_t r = 0; r < COUNT(prose); r++)
		if (prose[r].kind == ProseZeroIsFactor && isProperty(property, prose[r].shorthand))
			return 1;
	return 0;
}

/* a longhand (or a shorthand among the longhands) given the values */
static void assign(int property, const W_CSSValue *const *items, int count, Expansion *out, int depth)
{
	if (W_CSSIsShorthand(property)) {
		expand(property, items, count, out, depth + 1);
	} else {
		W_CSSValueList list = spanList(items, 0, count);

		addLonghand(out, property, &list);
	}
}

static int validFor(int property, const W_CSSValue *const *items, int count)
{
	return matchesItems(propertySyntax(&W_CSSProperties[property]), items, count, NULL);
}

/* the nodes whose spans go to the longhands: under the root, down through the groups and combinators taken once */
static void captureNodes(const Node *n, struct Captures *c, int depth)
{
	int group = (n->kind == NodeSequence || n->kind == NodeOne || n->kind == NodeAll || n->kind == NodeAny)
		    && !n->hash && !n->required && depth < 16;

	if (!group) {
		c->nodes = SX_Realloc(c->nodes, sizeof(Node *) * (size_t)(c->nodeCount + 1));
		c->nodes[c->nodeCount++] = n;
		return;
	}
	for (int i = 0; i < n->count; i++)
		captureNodes(n->children[i], c, depth + 1);
}

/* per layer of a layered shorthand (background, transition...): the values of each longhand */
typedef struct {
	Expansion *layers;
	int count;
} Layers;

/*
 * The values of a shorthand given to its longhands: each span its
 * grammar's parts matched goes to the longhand it names, else to the
 * first longhand left whose grammar takes it; a span no longhand takes,
 * of a type of its own, is a list of layers, each given out by that
 * type's grammar; the longhands given nothing are "initial"
 */
static int expandSpans(int property, const Node *grammar, const int *longhands, int longhandCount,
		       const W_CSSValue *const *items, int count, Expansion *out, Layers *layers, char *given, int depth)
{
	struct Captures c = { 0 };
	int ok;

	captureNodes(grammar, &c, 0);
	ok = matchesItems(grammar, items, count, &c);
	for (int s = 0; ok && s < c.count; s++) {
		const Span *span = &c.spans[s];
		const Node *n = span->node;
		/* a layer of a layered shorthand (background: <bg-layer>#? , <final-bg-layer>), never one longhand's
		 * whole value, though a layer of only an image would be background-image's */
		int done = 0, layer = layers && n->kind == NodeType && (n->hash || layers->count);

		if (span->end == span->start || n->kind == NodeLiteral)
			continue;
		if (n->kind == NodeProperty) {
			int named = W_CSSPropertyIndex(n->name);

			for (int i = 0; i < longhandCount && !done; i++) {
				if (longhands[i] == named && !given[i]
				    && zeroRefused(property, longhands[i], items, span->start, span->end)) {
					ok = 0;
					done = 1;
					break;
				}
				if (longhands[i] == named && !given[i]) {
					assign(longhands[i], items + span->start, span->end - span->start, out, depth);
					given[i] = done = 1;
				}
			}
		}
		for (int i = 0; i < longhandCount && !done && !layer; i++) {
			if (!given[i] && zeroRefused(property, longhands[i], items, span->start, span->end)) {
				ok = 0;
				done = 1;
				break;
			}
			if (!given[i] && validFor(longhands[i], items + span->start, span->end - span->start)) {
				assign(longhands[i], items + span->start, span->end - span->start, out, depth);
				given[i] = done = 1;
			}
		}
		if (!done && n->kind == NodeType && !(layers && (n->hash || layers->count)) && depth < MAX_SHORTHAND_DEPTH * 2) {
			/* a type that refers to others (<bg-position> is <position> | ...): its parts given out */
			const W_CSSTypeDefinition *t = W_CSSFindType(n->name, strlen(n->name));
			Node *typeGrammar = t ? typeSyntax(t) : NULL;

			if (typeGrammar)
				expandSpans(property, typeGrammar, longhands, longhandCount, items + span->start,
					    span->end - span->start, out, layers, given, depth + 1);
			done = 1;
		}
		if (!done && layers && n->kind == NodeType) {
			const W_CSSTypeDefinition *t = W_CSSFindType(n->name, strlen(n->name));
			Node *layerGrammar = t ? typeSyntax(t) : NULL;
			int from = span->start;

			for (int i = span->start; layerGrammar && i <= span->end; i++) {
				char *layerGiven;

				if (i < span->end && items[i]->type != W_CSSComma)
					continue;
				layers->layers = SX_Realloc(layers->layers, sizeof(Expansion) * (size_t)(layers->count + 1));
				memset(&layers->layers[layers->count], 0, sizeof(Expansion));
				layerGiven = SX_Alloc((size_t)longhandCount + 1);
				for (int k = 0; k < longhandCount; k++)
					layerGiven[k] = given[k];
				expandSpans(property, layerGrammar, longhands, longhandCount, items + from, i - from,
					    &layers->layers[layers->count], NULL, layerGiven, depth);
				applyProse(property, &layers->layers[layers->count], items + from, i - from);
				SX_Free(layerGiven);
				layers->count++;
				from = i + 1;
			}
		}
	}
	SX_Free(c.nodes);
	SX_Free(c.spans);
	return ok;
}

/* the initial value of a longhand as values, when the table's is one (not prose) */
static int initialValue(int property, W_CSSValueList *list)
{
	const char *text = W_CSS_STRING(W_CSSProperties[property].initial);
	W_CSSSource *source;
	Values v;
	int ok;

	memset(list, 0, sizeof(*list));
	if (*text == 0)
		return 0;
	source = W_NewCSSSource(text, strlen(text));
	W_ParseCSSComponentValues(source, list);
	W_FreeCSSSource(source);
	stripWhitespace(list, &v);
	ok = matchesItems(propertySyntax(&W_CSSProperties[property]), v.items, v.count, NULL);
	SX_Free(v.items);
	if (!ok)
		W_FreeCSSValues(list);
	return ok;
}

/* what the layers gave a longhand: one list, a layer that gave nothing its initial value */
static void joinLayers(int property, const Layers *layers, Expansion *out)
{
	W_CSSValueList joined = { 0 }, initial;
	const W_CSSValueList *last = NULL;
	int haveInitial = initialValue(property, &initial), complete = 1, any = 0;

	for (int l = 0; l < layers->count; l++) {
		const W_CSSValueList *value = NULL;

		for (int i = 0; i < layers->layers[l].count; i++)
			if (layers->layers[l].items[i].property == property)
				value = &layers->layers[l].items[i].value;
		if (value) {
			last = value;
			any = 1;
		} else if (haveInitial) {
			value = &initial;
		} else {
			complete = 0;
			continue;
		}
		if (l > 0) {
			appendToken(&joined, W_CSSComma);
			appendToken(&joined, W_CSSWhitespace);
		}
		for (int i = 0; i < value->count; i++)
			appendCopy(&joined, &value->items[i]);
	}
	if (any) {
		Values v;
		int ok;

		stripWhitespace(&joined, &v);
		ok = complete && matchesItems(propertySyntax(&W_CSSProperties[property]), v.items, v.count, NULL);
		SX_Free(v.items);
		if (!ok) {
			/* a longhand of one value (background-color): the last layer's */
			W_FreeCSSValues(&joined);
			for (int i = 0; i < last->count; i++)
				appendCopy(&joined, &last->items[i]);
		}
		addLonghand(out, property, &joined);
	} else {
		W_FreeCSSValues(&joined);
	}
	if (haveInitial)
		W_FreeCSSValues(&initial);
}

static void freeExpansion(Expansion *e)
{
	for (int i = 0; i < e->count; i++)
		W_FreeCSSValues(&e->items[i].value);
	SX_Free(e->items);
	memset(e, 0, sizeof(*e));
}

/* whether a shorthand's two longhands are the x and y of a position (background-position-x, ...-y) */
static int positionAxes(const int *longhands, int count)
{
	const char *x, *y;
	size_t nx, ny;

	if (count != 2)
		return 0;
	x = W_CSS_STRING(W_CSSProperties[longhands[0]].name);
	y = W_CSS_STRING(W_CSSProperties[longhands[1]].name);
	nx = strlen(x);
	ny = strlen(y);
	return nx > 11 && ny > 11 && strcmp(x + nx - 11, "-position-x") == 0 && strcmp(y + ny - 11, "-position-y") == 0;
}

static int horizontalKeyword(const W_CSSValue *v)
{
	return isIdent(v, "left") || isIdent(v, "right") || isIdent(v, "x-start") || isIdent(v, "x-end");
}

static int verticalKeyword(const W_CSSValue *v)
{
	return isIdent(v, "top") || isIdent(v, "bottom") || isIdent(v, "y-start") || isIdent(v, "y-end");
}

/*
 * A layer of a position given to its axes (Values 4, 9.2; Backgrounds 3,
 * 3.6): one value, the other axis center (a vertical keyword is y); two,
 * x then y unless a keyword says otherwise; three or four, each keyword
 * with the offset after it, center the axis the others leave. from and
 * to index items; *x and *y get the start and count of each axis's part
 * (at most two items), or a count 0 for center.
 */
static int splitPosition(const W_CSSValue *const *items, int from, int to, int x[2], int y[2])
{
	int n = to - from;

	x[1] = y[1] = 0;
	if (n == 1) {
		if (verticalKeyword(items[from]))
			y[0] = from, y[1] = 1;
		else if (!isIdent(items[from], "center"))
			x[0] = from, x[1] = 1;
		return 1;
	}
	if (n == 2) {
		int swap = verticalKeyword(items[from]) || horizontalKeyword(items[from + 1]);

		x[0] = from + swap, x[1] = 1;
		y[0] = from + !swap, y[1] = 1;
		if (isIdent(items[x[0]], "center"))
			x[1] = 0;
		if (isIdent(items[y[0]], "center"))
			y[1] = 0;
		return 1;
	}
	if (n == 3 || n == 4) {
		for (int i = from; i < to;) {
			int length = i + 1 < to && items[i + 1]->type != W_CSSIdent ? 2 : 1;

			if (horizontalKeyword(items[i]))
				x[0] = i, x[1] = length;
			else if (verticalKeyword(items[i]))
				y[0] = i, y[1] = length;
			else if (!isIdent(items[i], "center") || length != 1)
				return 0;
			i += length;
		}
		return 1;
	}
	return 0;
}

/* a list of <position>s given to the -x and -y longhands, layer by layer */
static int expandPosition(const int *longhands, const W_CSSValue *const *items, int count, Expansion *out)
{
	W_CSSValueList axes[2] = { { 0 }, { 0 } };
	int from = 0, ok = 1;

	for (int i = 0; i <= count && ok; i++) {
		int parts[2][2];

		if (i < count && items[i]->type != W_CSSComma)
			continue;
		ok = from < i && splitPosition(items, from, i, parts[0], parts[1]);
		for (int a = 0; a < 2 && ok; a++) {
			W_CSSValue center;

			if (from > 0) {
				appendToken(&axes[a], W_CSSComma);
				appendToken(&axes[a], W_CSSWhitespace);
			}
			if (parts[a][1] == 0) {
				memset(&center, 0, sizeof(center));
				center.type = W_CSSIdent;
				center.text = "center";
				appendCopy(&axes[a], &center);
				continue;
			}
			ok = validFor(longhands[a], items + parts[a][0], parts[a][1]);
			for (int k = 0; k < parts[a][1] && ok; k++) {
				if (k)
					appendToken(&axes[a], W_CSSWhitespace);
				appendCopy(&axes[a], items[parts[a][0] + k]);
			}
		}
		from = i + 1;
	}
	if (!ok) {
		W_FreeCSSValues(&axes[0]);
		W_FreeCSSValues(&axes[1]);
		return 0;
	}
	addLonghand(out, longhands[0], &axes[0]);
	addLonghand(out, longhands[1], &axes[1]);
	return 1;
}

/* a block of line names, "[a b]" */
static int isLineNames(const W_CSSValue *v)
{
	return v->type == W_CSSBlock && v->bracket == W_CSSOpenSquare;
}

/* line names put at the end of a track list: into the block that ends it, when one does ("[a] [b]" is "[a b]") */
static void appendLineNames(W_CSSValueList *list, const W_CSSValue *names)
{
	W_CSSValue *last = list->count ? &list->items[list->count - 1] : NULL;

	if (last == NULL || !isLineNames(last)) {
		if (list->count)
			appendToken(list, W_CSSWhitespace);
		appendCopy(list, names);
		return;
	}
	for (int i = 0; i < names->values.count; i++) {
		if (i == 0 && last->values.count)
			appendToken(&last->values, W_CSSWhitespace);
		appendCopy(&last->values, &names->values.items[i]);
	}
}

/*
 * grid-template as areas (Grid 2, 7.4), and grid in that form (7.8): "[ <line-names>? <string>
 * <track-size>? <line-names>? ]+ [ / <explicit-track-list> ]?". The
 * strings are grid-template-areas; the size after each string (auto
 * when there is none), with the line names around it, grid-template-rows;
 * what follows the slash grid-template-columns, none without one. 0 when
 * the value is not of that form.
 */
static int expandGridAreas(int property, const W_CSSValue *const *items, int count, Expansion *out)
{
	W_CSSValueList areas = { 0 }, rows = { 0 }, columns = { 0 };
	int slash = count, strings = 0, i;

	if (!isProperty(property, "grid-template") && !isProperty(property, "grid"))
		return 0;
	for (i = 0; i < count && !isDelim(items[i], '/'); i++)
		strings += items[i]->type == W_CSSString;
	slash = i;
	if (strings == 0 || !matchesItems(propertySyntax(&W_CSSProperties[property]), items, count, NULL))
		return 0;
	for (i = 0; i < slash; i++) {
		if (isLineNames(items[i])) {
			appendLineNames(&rows, items[i]);
			continue;
		}
		if (items[i]->type != W_CSSString)
			continue;	/* a size: taken with its string */
		if (areas.count)
			appendToken(&areas, W_CSSWhitespace);
		appendCopy(&areas, items[i]);
		if (rows.count)
			appendToken(&rows, W_CSSWhitespace);
		if (i + 1 < slash && items[i + 1]->type != W_CSSString && !isLineNames(items[i + 1])) {
			appendCopy(&rows, items[i + 1]);
		} else {
			W_CSSValue v;

			memset(&v, 0, sizeof(v));
			v.type = W_CSSIdent;
			v.text = "auto";
			appendCopy(&rows, &v);
		}
	}
	if (slash < count) {
		columns = spanList(items, slash + 1, count);
	} else {
		W_CSSValue v;

		memset(&v, 0, sizeof(v));
		v.type = W_CSSIdent;
		v.text = "none";
		appendCopy(&columns, &v);
	}
	addLonghand(out, W_CSSPropertyIndex("grid-template-areas"), &areas);
	addLonghand(out, W_CSSPropertyIndex("grid-template-rows"), &rows);
	addLonghand(out, W_CSSPropertyIndex("grid-template-columns"), &columns);
	if (isProperty(property, "grid")) {
		/* the grid-template form of grid (7.8): the implicit grid's properties their initial values */
		static const char *const implicit[] = { "grid-auto-flow", "grid-auto-rows", "grid-auto-columns" };

		for (size_t k = 0; k < sizeof(implicit) / sizeof(implicit[0]); k++) {
			W_CSSValueList initial = { 0 };
			W_CSSValue v;

			memset(&v, 0, sizeof(v));
			v.type = W_CSSIdent;
			v.text = "initial";
			appendCopy(&initial, &v);
			addLonghand(out, W_CSSPropertyIndex(implicit[k]), &initial);
		}
	}
	return 1;
}

static int expand(int property, const W_CSSValue *const *items, int count, Expansion *out, int depth)
{
	const Node *grammar = propertySyntax(&W_CSSProperties[property]);
	int longhands[MAX_LONGHANDS], longhandCount = longhandsOf(property, longhands, MAX_LONGHANDS);
	char given[MAX_LONGHANDS] = { 0 };
	Layers layers = { NULL, 0 };
	int ok;

	if (depth > MAX_SHORTHAND_DEPTH || grammar == NULL || count == 0)
		return 0;
	if (count == 1 && isWideKeyword(items[0])) {
		setLeaves(property, items[0]->text, out);
		return 1;
	}
	if (legacyShorthand(property) >= 0) {
		/* its own grammar, its keyword mapped to the longhand's */
		int legacy = legacyShorthand(property);
		W_CSSValueList list;

		if (longhandCount != 1 || !matchesItems(grammar, items, count, NULL))
			return 0;
		list = spanList(items, 0, count);
		if (legacyShorthands[legacy].keyword && count == 1 && isIdent(items[0], legacyShorthands[legacy].keyword)) {
			SX_Free(list.items[0].text);
			list.items[0].text = SX_Strdup(legacyShorthands[legacy].as);
		}
		addLonghand(out, longhands[0], &list);
		return 1;
	}
	if (positionAxes(longhands, longhandCount))
		return expandPosition(longhands, items, count, out);
	if (expandGridAreas(property, items, count, out))
		return 1;
	{
		W_CSSValueList stand = { 0 };

		if (keywordValue(property, items, count, &stand)) {
			Values v;

			stripWhitespace(&stand, &v);
			ok = expand(property, v.items, v.count, out, depth + 1);
			SX_Free(v.items);
			W_FreeCSSValues(&stand);
			return ok;
		}
	}
	/* the corners of a box, "X{1,4} [ / X{1,4} ]?" (Backgrounds 3, 5.1): four longhands that each take a pair, the
	 * values across before the slash and those down after it (the same when it is left out), each set given to the
	 * corners by the rule of the sides */
	if (longhandCount == 4 && grammar->kind == NodeSequence && grammar->count >= 1 && grammar->children[0]->min == 1
	    && grammar->children[0]->max == 4) {
		static const int box[4][4] = { { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
		int slash = -1, across, down, fits = 1;

		for (int i = 0; i < count; i++)
			if (isDelim(items[i], '/'))
				fits = slash < 0, slash = i;
		across = slash < 0 ? count : slash;
		down = slash < 0 ? count : count - slash - 1;
		fits = fits && across >= 1 && across <= 4 && down >= 1 && down <= 4;
		for (int i = 0; i < 4 && fits; i++) {
			const W_CSSValue *pair[2];

			pair[0] = items[box[across - 1][i]];
			pair[1] = items[(slash < 0 ? 0 : slash + 1) + box[down - 1][i]];
			fits = validFor(longhands[i], pair, 2);
		}
		if (fits && matchesItems(grammar, items, count, NULL)) {
			for (int i = 0; i < 4; i++) {
				const W_CSSValue *pair[2];

				pair[0] = items[box[across - 1][i]];
				pair[1] = items[(slash < 0 ? 0 : slash + 1) + box[down - 1][i]];
				assign(longhands[i], pair, 2, out, depth);
			}
			return 1;
		}
	}
	/* the sides of a box, "<'margin-top'>{1,4}" (alone or one of the alternatives): one value for all, top and
	 * bottom then the sides, ... (CSS 2.1, 8.3); two of two, "{1,2}": the second the first when left out */
	for (int a = 0; a < (grammar->kind == NodeOne ? grammar->count : 1); a++) {
		static const int box[4][4] = { { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
		const Node *sides = grammar->kind == NodeOne ? grammar->children[a] : grammar;
		int fits = sides->min == 1 && (sides->max == 4 || sides->max == 2) && !sides->hash
			   && longhandCount == sides->max && count <= sides->max;

		for (int i = 0; i < count && fits; i++)
			fits = validFor(longhands[i], items + i, 1);
		if (!fits || !matchesItems(sides, items, count, NULL))
			continue;
		for (int i = 0; i < longhandCount; i++) {
			int from = sides->max == 4 ? box[count - 1][i] : (i < count ? i : 0);

			assign(longhands[i], items + from, 1, out, depth);
		}
		return 1;
	}
	ok = expandSpans(
property, grammar, longhands, longhandCount, items, count, out, &layers, given, depth);
	if (ok) {
		int resets[MAX_LONGHANDS], resetCount = addResets(property, resets, 0, MAX_LONGHANDS);

		applyProse(property, out, items, count);
		for (int i = 0; i < longhandCount; i++) {
			int all[MAX_LONGHANDS * 4], n;

			if (given[i])
				continue;
			n = W_CSSLonghands(longhands[i], all, MAX_LONGHANDS * 4);
			for (int k = 0; k < n; k++) {
				int before = out->count;

				if (expandedIndex(out, all[k]) >= 0)
					continue;
				if (layers.count)
					joinLayers(all[k], &layers, out);
				if (out->count == before) {
					/* left out: its initial value (Values 4, 2.2; the specifications' shorthands) */
					Expansion one = { 0 };

					setLeaves(all[k], "initial", &one);
					for (int j = 0; j < one.count; j++)
						addLonghand(out, one.items[j].property, &one.items[j].value);
					SX_Free(one.items);
				}
			}
		}
		for (int i = 0; i < resetCount; i++) {
			if (expandedIndex(out, resets[i]) < 0) {
				Expansion one = { 0 };

				setLeaves(resets[i], "initial", &one);
				for (int j = 0; j < one.count; j++)
					addLonghand(out, one.items[j].property, &one.items[j].value);
				SX_Free(one.items);
			}
		}
	}
	for (int l = 0; l < layers.count; l++)
		freeExpansion(&layers.layers[l]);
	SX_Free(layers.layers);
	return ok;
}

int W_CSSExpandShorthand(int property, const W_CSSValueList *value, W_CSSLonghandValue **longhands, int *count)
{
	Expansion e = { 0 };
	Values v;
	int ok;

	stripWhitespace(value, &v);
	ok = W_CSSIsShorthand(property) && expand(property, v.items, v.count, &e, 0);
	SX_Free(v.items);
	if (!ok)
		freeExpansion(&e);
	*longhands = e.items;
	*count = e.count;
	return ok;
}

void W_FreeCSSLonghandValues(W_CSSLonghandValue *longhands, int count)
{
	for (int i = 0; i < count; i++)
		W_FreeCSSValues(&longhands[i].value);
	SX_Free(longhands);
}

/* ------------------------------------------------------------------ */
/* What a grammar takes                                               */
/* ------------------------------------------------------------------ */

/* whether the grammar holds the type somewhere, through the types, properties and functions it refers to */
static int takesType(const Node *n, const char *type, int depth)
{
	if (n == NULL || depth > 12)
		return 0;
	switch (n->kind) {
	case NodeType: {
		const W_CSSTypeDefinition *t;

		if (strcmp(n->name, type) == 0)
			return 1;
		t = W_CSSFindType(n->name, strlen(n->name));
		return t && t->syntax && takesType(typeSyntax(t), type, depth + 1);
	}
	case NodeProperty: {
		const W_CSSPropertyDefinition *p = W_CSSFindProperty(n->name, strlen(n->name));

		return p && takesType(propertySyntax(p), type, depth + 1);
	}
	case NodeFunctionRef: {
		const W_CSSTypeDefinition *t = W_CSSFindFunction(n->name, strlen(n->name));

		return t && takesType(functionSyntax(t), type, depth + 1);
	}
	default:
		for (int i = 0; i < n->count; i++)
			if (takesType(n->children[i], type, depth))
				return 1;
		return 0;
	}
}

int W_CSSPropertyTakesType(int property, const char *type)
{
	return takesType(propertySyntax(&W_CSSProperties[property]), type, 0);
}

int W_CSSSyntaxTakesType(const char *syntax, const char *type)
{
	Node *n = readSyntax(syntax);
	int r = takesType(n, type, 0);

	freeNode(n);
	return r;
}

int W_CSSUnitInfo(const char *unit, const char **canonical, double *factor)
{
	int u = unitIndex(unit);

	if (u < 0 || units[u].base < 0 || units[u].base == BasePercent)
		return 0;
	*canonical = units[u].base == BaseLength ? "px" : units[u].base == BaseAngle ? "deg"
		     : units[u].base == BaseTime ? "s" : units[u].base == BaseFrequency ? "hz"
		     : units[u].base == BaseResolution ? "dppx" : units[u].base == BaseFlex ? "fr"
		     : units[u].base == BaseDecibel ? "db" : "st";
	*factor = units[u].factor;
	/* the lengths before px are relative: their factor is not one */
	return units[u].base == BaseLength && u < unitIndex("px") ? 2 : 1;
}
